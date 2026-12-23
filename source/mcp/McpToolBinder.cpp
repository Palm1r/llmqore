// Copyright (C) 2026 Petr Mironychev
// SPDX-License-Identifier: MIT

#include <LLMQore/McpToolBinder.hpp>

#include <LLMQore/FutureUtils.hpp>
#include <LLMQore/Log.hpp>
#include <LLMQore/McpClient.hpp>
#include <LLMQore/McpRemoteTool.hpp>
#include <LLMQore/RpcTransport.hpp>
#include <LLMQore/ToolRegistry.hpp>

#include <QSet>
#include <QTimer>

#include <algorithm>
#include <chrono>
#include <utility>

#include "McpToolCallRecovery.hpp"

namespace LLMQore::Mcp {

namespace {

constexpr int kInitialBackoffMs = 1000;
constexpr int kMaxBackoffMs = 30000;
constexpr auto kInitializeTimeout = std::chrono::seconds(30);
constexpr auto kToolCallBudget = std::chrono::seconds(30);

QFuture<QList<ToolInfo>> listToolsOf(McpClient *client)
{
    if (!client) {
        return failedFuture<QList<ToolInfo>>(
            Rpc::TransportError(QStringLiteral("MCP client is not available")));
    }
    if (client->isInitialized() && !client->serverInfo().capabilities.tools)
        return readyFuture(QList<ToolInfo>{});
    return client->listTools();
}

QPointer<QObject> renew(QPointer<QObject> &context, QObject *parent)
{
    delete context.data();
    context = new QObject(parent);
    return context;
}

bool isConnected(const McpClient *client)
{
    const Rpc::Transport *transport = client ? client->transport() : nullptr;
    return transport && transport->isOpen() && client->isInitialized();
}

McpRemoteTool *registeredTool(
    const LLMQore::ToolRegistry &registry,
    const QList<QPointer<McpRemoteTool>> &toolsOfTheServer,
    const QString &id)
{
    const LLMQore::BaseTool *registered = registry.tool(id);
    for (const QPointer<McpRemoteTool> &tool : toolsOfTheServer) {
        if (registered && tool.data() == registered)
            return tool.data();
    }
    return nullptr;
}

void unregister(LLMQore::ToolRegistry *from, const QList<QPointer<McpRemoteTool>> &tools)
{
    const QPointer<LLMQore::ToolRegistry> registry(from);
    for (const QPointer<McpRemoteTool> &tool : tools) {
        if (registry && tool && registry->tool(tool->id()) == tool.data())
            registry->removeTool(tool->id());
    }
}

} // namespace

struct McpToolBinder::Binding : QObject
{
    using QObject::QObject;

    QPointer<McpClient> client;
    QString name;
    QList<QPointer<McpRemoteTool>> tools;
    bool owned = false;
    bool autoReconnect = false;
    bool reconnectPending = false;
    int backoffMs = kInitialBackoffMs;
    QPointer<McpToolCallRecovery> calls;
    QPointer<QObject> connection;
    QPointer<QObject> listing;
};

McpToolBinder::McpToolBinder(LLMQore::ToolRegistry *registry, QObject *parent)
    : QObject(parent)
    , m_registry(registry)
{
    Q_ASSERT(registry);
}

McpToolBinder::~McpToolBinder()
{
    m_stopping = true;
    QList<QPointer<McpToolCallRecovery>> calls;
    QList<QPointer<McpRemoteTool>> tools;
    const QHash<McpClient *, Binding *> bindings = std::exchange(m_bindings, {});
    for (auto it = bindings.cbegin(); it != bindings.cend(); ++it) {
        disconnect(it.key(), nullptr, this, nullptr);
        calls.append(it.value()->calls);
        tools.append(it.value()->tools);
        delete it.value();
    }
    unregister(m_registry, tools);
    for (const QPointer<McpToolCallRecovery> &callsOfTheServer : std::as_const(calls))
        delete callsOfTheServer.data();
}

void McpToolBinder::setClientInfo(Implementation info)
{
    m_clientInfo = std::move(info);
}

bool McpToolBinder::addServer(const ServerEndpoint &endpoint)
{
    Rpc::Transport *transport = makeTransport(endpoint, this);
    if (!transport)
        return false;

    auto *client = new McpClient(transport, m_clientInfo, this);
    attach(client, endpoint.name, /*owned*/ true, /*autoReconnect*/ true);
    initializeClient(m_bindings.value(client));
    return true;
}

int McpToolBinder::loadServers(const QJsonObject &config)
{
    int added = 0;
    const QList<ServerEndpoint> endpoints = parseServerMap(config);
    for (const ServerEndpoint &endpoint : endpoints) {
        if (addServer(endpoint))
            ++added;
    }
    return added;
}

void McpToolBinder::addClient(McpClient *client, const QString &serverName, bool autoReconnect)
{
    if (!client) {
        qCWarning(llmMcpLog).noquote() << "Attempted to bind null McpClient";
        return;
    }
    if (m_bindings.contains(client))
        return;

    attach(client, serverName, /*owned*/ false, autoReconnect);
    resyncClient(m_bindings.value(client));
}

void McpToolBinder::removeClient(McpClient *client)
{
    const Binding *binding = m_bindings.take(client);
    if (!binding)
        return;
    disconnect(client, nullptr, this, nullptr);
    release(binding, QStringLiteral("MCP server removed"));
}

void McpToolBinder::release(const Binding *binding, const QString &reason)
{
    const QPointer<McpToolCallRecovery> calls = binding->calls;
    const QList<QPointer<McpRemoteTool>> tools = binding->tools;
    delete binding;
    unregister(m_registry, tools);
    if (calls)
        calls->retire(reason);
}

void McpToolBinder::shutdown()
{
    m_stopping = true;
    QList<QPointer<McpClient>> owned;
    QList<QPointer<McpToolCallRecovery>> calls;
    for (const Binding *binding : std::as_const(m_bindings)) {
        calls.append(binding->calls);
        if (binding->owned)
            owned.append(binding->client);
    }
    for (const QPointer<McpToolCallRecovery> &callsOfTheServer : std::as_const(calls)) {
        if (callsOfTheServer)
            callsOfTheServer->retire(QStringLiteral("Shut down"));
    }
    for (const QPointer<McpClient> &client : std::as_const(owned)) {
        if (client)
            client->shutdown();
    }
}

void McpToolBinder::attach(McpClient *client, const QString &name, bool owned, bool autoReconnect)
{
    auto *binding = new Binding(this);
    binding->client = client;
    binding->name = name;
    binding->owned = owned;
    binding->autoReconnect = autoReconnect;
    if (autoReconnect && !m_stopping)
        binding->calls = new McpToolCallRecovery(client, kToolCallBudget, this);
    m_bindings.insert(client, binding);

    connect(client, &McpClient::toolsChanged, binding, [this, binding]() { resyncClient(binding); });
    connect(client, &QObject::destroyed, binding, [this, client]() {
        release(m_bindings.take(client), QStringLiteral("MCP client destroyed"));
    });
    connect(client, &McpClient::disconnected, binding, [this, binding]() {
        onDisconnected(binding);
    });
}

void McpToolBinder::onDisconnected(Binding *binding)
{
    const QPointer<Binding> alive(binding);
    delete binding->connection.data();
    const QString name = binding->name;
    emit serverDisconnected(name);
    if (!alive || !binding->autoReconnect || m_stopping)
        return;
    delete binding->listing.data();
    unregister(m_registry, std::exchange(binding->tools, {}));
    if (alive)
        scheduleReconnect(binding);
}

void McpToolBinder::initializeClient(Binding *binding)
{
    const QPointer<Binding> alive(binding);
    binding->reconnectPending = true;
    const auto handshake = binding->client->connectAndInitialize(kInitializeTimeout);
    if (!alive)
        return;

    (void)LLMQore::compat(handshake)
        .then(this, [alive](const InitializeResult &) {
            return listToolsOf(alive ? alive->client.data() : nullptr);
        })
        .unwrap()
        .then(binding, [this, binding](const QList<ToolInfo> &tools) {
            if (!isConnected(binding->client))
                throw Rpc::TransportError(QStringLiteral("Disconnected during initialize"));
            binding->reconnectPending = false;
            binding->backoffMs = kInitialBackoffMs;

            const QString name = binding->name;
            const InitializeResult info = binding->client->serverInfo();
            const QPointer<QObject> connection = renew(binding->connection, binding);
            const auto isUp = [&]() { return connection && isConnected(binding->client); };
            const bool applied = applyTools(binding, tools);
            if (applied && isUp())
                emit toolsSynced(name, tools.size());
            if (isUp())
                emit serverInitialized(name, info);
            if (isUp())
                retryWaitingCalls(binding);
        })
        .onFailed(binding, [this, binding](const std::exception &e) {
            if (!binding->client)
                return;
            const QPointer<Binding> alive(binding);
            const QString name = binding->name;
            const QString error = QString::fromUtf8(e.what());
            qCWarning(llmMcpLog).noquote()
                << QString("MCP server '%1': initialize failed: %2").arg(name, error);
            emit serverInitFailed(name, error);
            if (!alive)
                return;
            binding->reconnectPending = false;
            if (binding->autoReconnect) {
                binding->backoffMs = (std::min)(binding->backoffMs * 2, kMaxBackoffMs);
                scheduleReconnect(binding);
            }
        });
}

void McpToolBinder::resyncClient(Binding *binding)
{
    const QPointer<Binding> alive(binding);
    const auto listed = LLMQore::compat(listToolsOf(binding->client));
    if (!alive)
        return;

    const QString name = binding->name;
    (void)listed.then(binding, [this, binding, name](const QList<ToolInfo> &tools) {
        if (applyTools(binding, tools))
            emit toolsSynced(name, tools.size());
    });
    (void)listed.onFailed(this, [name](const std::exception &e) {
        qCWarning(llmMcpLog).noquote() << QString("MCP server '%1': tool listing failed: %2")
                                              .arg(name, QString::fromUtf8(e.what()));
    });
    if (binding->calls) {
        binding->calls->endOutdated(
            QStringLiteral("The MCP server changed its tools while the call was waiting"));
    }
}

bool McpToolBinder::applyTools(Binding *binding, const QList<ToolInfo> &tools)
{
    if (!binding->client || !m_registry)
        return false;
    LLMQore::ToolRegistry *registry = m_registry;
    const QPointer<QObject> listing = renew(binding->listing, binding);
    connect(registry, &QObject::destroyed, listing, [listing]() { delete listing.data(); });

    const auto isTaken = [&](const QString &id) {
        if (!registry->tool(id))
            return false;
        qCWarning(llmMcpLog).noquote()
            << QString("MCP server '%1': tool id '%2' is already registered by another "
                       "provider, skipping")
                   .arg(binding->name, id);
        return true;
    };

    QSet<QString> offered;
    for (const ToolInfo &info : tools) {
        const QString id = McpRemoteTool::composeId(binding->name, info.name);
        offered.insert(id);
        if (McpRemoteTool *mine = registeredTool(*registry, binding->tools, id)) {
            if (mine->info().toJson() == info.toJson())
                continue;
            binding->tools.removeOne(mine);
            registry->removeTool(id);
            if (!listing)
                return false;
        }
        if (isTaken(id))
            continue;
        McpRemoteTool *tool = binding->calls
                                  ? new RecoverableRemoteTool(
                                        binding->calls, binding->client, binding->name, info)
                                  : new McpRemoteTool(binding->client, binding->name, info);
        binding->tools.append(tool);
        registry->addTool(tool);
        if (!listing)
            return false;
    }

    const QList<QPointer<McpRemoteTool>> listed = binding->tools;
    for (const QPointer<McpRemoteTool> &tool : listed) {
        const bool registered = tool && registry->tool(tool->id()) == tool.data();
        if (registered && offered.contains(tool->id()))
            continue;
        binding->tools.removeOne(tool);
        if (registered) {
            registry->removeTool(tool->id());
            if (!listing)
                return false;
        }
    }
    return true;
}

void McpToolBinder::retryWaitingCalls(const Binding *binding)
{
    if (!binding->calls || m_stopping)
        return;
    binding->calls->retryWaiting(binding->connection, [this, binding](const QString &toolName) {
        const QString id = McpRemoteTool::composeId(binding->name, toolName);
        return m_registry && registeredTool(*m_registry, binding->tools, id);
    });
}

void McpToolBinder::scheduleReconnect(Binding *binding)
{
    if (binding->reconnectPending || m_stopping)
        return;
    binding->reconnectPending = true;

    qCInfo(llmMcpLog).noquote()
        << QString("MCP server '%1': disconnected, reconnect in %2 ms")
               .arg(binding->name)
               .arg(binding->backoffMs);

    QTimer::singleShot(binding->backoffMs, binding, [this, binding]() {
        if (!m_stopping && binding->client)
            initializeClient(binding);
    });
}

} // namespace LLMQore::Mcp
