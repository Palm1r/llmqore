// Copyright (C) 2026 Petr Mironychev
// SPDX-License-Identifier: MIT

#include <LLMQore/McpClient.hpp>

#include <LLMQore/BaseClient.hpp>
#include <LLMQore/BaseElicitationProvider.hpp>
#include <LLMQore/BaseRootsProvider.hpp>
#include <LLMQore/FutureUtils.hpp>
#include <LLMQore/RpcExceptions.hpp>
#include <LLMQore/JsonRpcSession.hpp>
#include <LLMQore/ProtocolPeer.hpp>
#include <LLMQore/RpcTransport.hpp>

#include <QJsonArray>
#include <QPromise>
#include <QSet>

#include <functional>
#include <memory>

#include "core/ThreadAffinity.hpp"

namespace LLMQore::Mcp {

namespace {

constexpr int kMaxListPages = 1000;

using PageRequest = std::function<QFuture<QJsonValue>(const QJsonObject &params)>;

template<typename Item>
struct PagedListing
{
    QObject *context = nullptr;
    PageRequest requestPage;
    QString method;
    QString itemsKey;
    QList<Item> items;
    QSet<QString> sentCursors;
    int pages = 0;
};

template<typename Item>
QFuture<QList<Item>> requestPagesFrom(
    const std::shared_ptr<PagedListing<Item>> &listing, const QString &cursor)
{
    QJsonObject params;
    if (!cursor.isEmpty())
        params.insert("cursor", cursor);

    return LLMQore::compat(listing->requestPage(params))
        .then(
            listing->context,
            [listing](const QJsonValue &result) -> QFuture<QList<Item>> {
                const QJsonObject page = result.toObject();
                const QJsonArray pageItems = page.value(listing->itemsKey).toArray();
                for (const QJsonValue &item : pageItems)
                    listing->items.append(Item::fromJson(item.toObject()));
                ++listing->pages;

                const QString nextCursor = page.value("nextCursor").toString();
                if (nextCursor.isEmpty())
                    return LLMQore::readyFuture(listing->items);
                if (listing->sentCursors.contains(nextCursor)) {
                    throw Rpc::ProtocolError(
                        QStringLiteral("%1: the server sent a cursor it had already sent")
                            .arg(listing->method));
                }
                if (listing->pages >= kMaxListPages) {
                    throw Rpc::ProtocolError(QStringLiteral("%1: still more pages after %2")
                                                 .arg(listing->method)
                                                 .arg(kMaxListPages));
                }
                listing->sentCursors.insert(nextCursor);
                return requestPagesFrom(listing, nextCursor);
            })
        .unwrap();
}

template<typename Item>
QFuture<QList<Item>> requestEveryPage(
    QObject *context, const QString &method, const QString &itemsKey, PageRequest requestPage)
{
    auto listing = std::make_shared<PagedListing<Item>>();
    listing->context = context;
    listing->requestPage = std::move(requestPage);
    listing->method = method;
    listing->itemsKey = itemsKey;
    return requestPagesFrom(listing, QString());
}

} // namespace

McpClient::McpClient(Rpc::Transport *transport, Implementation clientInfo, QObject *parent)
    : QObject(parent)
    , m_peer(new Rpc::ProtocolPeer(transport, this))
    , m_clientInfo(std::move(clientInfo))
{
    connect(m_peer, &Rpc::ProtocolPeer::closed, this, &McpClient::disconnected);
    connect(m_peer, &Rpc::ProtocolPeer::errorOccurred, this, &McpClient::errorOccurred);

    installHandlers();
}

McpClient::~McpClient() = default;

void McpClient::installHandlers()
{
    m_peer->session()->setNotificationHandler(
        QLatin1String(Method::ToolsListChanged),
        [this](const QJsonObject &) {
            m_cachedTools.clear();
            emit toolsChanged();
        });
    m_peer->session()->setNotificationHandler(
        QLatin1String(Method::ResourcesListChanged),
        [this](const QJsonObject &) { emit resourcesChanged(); });
    m_peer->session()->setNotificationHandler(
        QLatin1String(Method::ResourcesUpdated),
        [this](const QJsonObject &params) {
            emit resourceUpdated(params.value("uri").toString());
        });
    m_peer->session()->setNotificationHandler(
        QLatin1String(Method::PromptsListChanged),
        [this](const QJsonObject &) { emit promptsChanged(); });
    m_peer->session()->setNotificationHandler(
        QLatin1String(Method::LoggingMessage), [this](const QJsonObject &params) {
            emit logMessage(
                params.value("level").toString(),
                params.value("logger").toString(),
                params.value("data"),
                params.value("message").toString());
        });

    m_peer->session()->setRequestHandler(
        QLatin1String(Method::RootsList),
        [this](const QJsonObject &) -> QFuture<QJsonValue> {
            if (!m_rootsProvider)
                return LLMQore::readyFuture<QJsonValue>(QJsonObject{{"roots", QJsonArray{}}});

            return LLMQore::compat(m_rootsProvider->listRoots())
                .then(this, [](const QList<Root> &list) {
                    QJsonArray arr;
                    for (const Root &r : list)
                        arr.append(r.toJson());
                    return QJsonValue(QJsonObject{{"roots", arr}});
                })
                .onFailed(this, [](const std::exception &) {
                    return QJsonValue(QJsonObject{{"roots", QJsonArray{}}});
                });
        });

    m_peer->session()->setRequestHandler(
        QLatin1String(Method::SamplingCreateMessage),
        [this](const QJsonObject &params) -> QFuture<QJsonValue> {
            if (!m_samplingClient || !m_samplingBuilder) {
                throw Rpc::RemoteError(
                    Rpc::ErrorCode::MethodNotFound,
                    QStringLiteral("sampling/createMessage not supported"));
            }

            const CreateMessageParams req = CreateMessageParams::fromJson(params);
            QJsonObject payload;
            try {
                payload = m_samplingBuilder(req);
            } catch (const std::exception &e) {
                throw Rpc::RemoteError(
                    Rpc::ErrorCode::InvalidParams,
                    QString::fromUtf8(e.what()));
            }

            auto promise = std::make_shared<QPromise<QJsonValue>>();
            promise->start();

            Q_ASSERT_X(
                m_samplingClient->thread() == this->thread(),
                "McpClient::sampling",
                "samplingClient must live on the same thread as McpClient");

            struct BridgeState
            {
                LLMQore::RequestID id;
                QMetaObject::Connection finalizedConn;
                QMetaObject::Connection failedConn;
                bool done = false;
            };
            auto state = std::make_shared<BridgeState>();

            auto disconnectBoth = [state]() {
                QObject::disconnect(state->finalizedConn);
                QObject::disconnect(state->failedConn);
            };

            state->finalizedConn = QObject::connect(
                m_samplingClient, &LLMQore::BaseClient::requestFinalized, this,
                [state, promise, disconnectBoth](
                    const LLMQore::RequestID &id, const LLMQore::CompletionInfo &info) {
                    if (state->done || state->id.isEmpty() || id != state->id)
                        return;
                    state->done = true;
                    disconnectBoth();
                    CreateMessageResult r;
                    r.role = QStringLiteral("assistant");
                    r.content = QJsonObject{
                        {"type", "text"},
                        {"text", info.fullText},
                    };
                    r.model = info.model;
                    r.stopReason = info.stopReason;
                    promise->addResult(QJsonValue(r.toJson()));
                    promise->finish();
                });

            state->failedConn = QObject::connect(
                m_samplingClient, &LLMQore::BaseClient::requestFailed, this,
                [state, promise, disconnectBoth](
                    const LLMQore::RequestID &id, const QString &err) {
                    if (state->done || state->id.isEmpty() || id != state->id)
                        return;
                    state->done = true;
                    disconnectBoth();
                    promise->setException(std::make_exception_ptr(
                        Rpc::RemoteError(Rpc::ErrorCode::InternalError, err)));
                    promise->finish();
                });

            state->id = m_samplingClient->sendMessage(payload);

            return promise->future();
        });

    m_peer->session()->setRequestHandler(
        QLatin1String(Method::ElicitationCreate),
        [this](const QJsonObject &params) -> QFuture<QJsonValue> {
            if (!m_elicitationProvider) {
                throw Rpc::RemoteError(
                    Rpc::ErrorCode::MethodNotFound,
                    QStringLiteral("elicitation/create not supported"));
            }
            const ElicitRequestParams req = ElicitRequestParams::fromJson(params);
            return LLMQore::compat(m_elicitationProvider->elicit(req))
                .then(this, [](const ElicitResult &result) { return QJsonValue(result.toJson()); });
        });
}

QFuture<InitializeResult> McpClient::connectAndInitialize(std::chrono::milliseconds timeout)
{
    ClientCapabilities clientCaps;
    if (m_rootsProvider)
        clientCaps.roots = RootsCapability{/*listChanged*/ true};
    if (m_samplingClient && m_samplingBuilder)
        clientCaps.sampling = SamplingCapability{true};
    if (m_elicitationProvider)
        clientCaps.elicitation = ElicitationCapability{true};

    const QJsonObject params{
        {"protocolVersion", QString::fromLatin1(kSupportedProtocolVersion)},
        {"capabilities", clientCaps.toJson()},
        {"clientInfo", m_clientInfo.toJson()},
    };

    return m_peer->handshakeAs<InitializeResult>(
        QLatin1String(Method::Initialize),
        params,
        timeout,
        [this](const QJsonValue &result) {
            const auto reply = result.toObject();
            m_peer->requireKnownVersion(
                reply.value("protocolVersion").toString(), knownProtocolVersions());
            return InitializeResult::fromJson(reply);
        },
        [this](const InitializeResult &result) {
            m_initResult = result;
            const QPointer<McpClient> client(this);
            m_peer->notify(QLatin1String(Method::Initialized));
            if (!client || !m_peer->isInitialized())
                throw Rpc::TransportError(QStringLiteral("Disconnected during initialize"));
            emit initialized(result);
        });
}

QFuture<QJsonValue> McpClient::sendInitialized(
    const QString &method, const QJsonObject &params)
{
    return m_peer->request(method, params);
}

QFuture<void> McpClient::ping(std::chrono::milliseconds timeout)
{
    return LLMQore::compat(
               m_peer->requestUngated(QLatin1String(Method::Ping), QJsonObject{}, timeout))
        .then(this, [](const QJsonValue &) {});
}

QFuture<void> McpClient::setLogLevel(const QString &level)
{
    return LLMQore::compat(
               sendInitialized(QLatin1String(Method::LoggingSetLevel), QJsonObject{{"level", level}}))
        .then(this, [](const QJsonValue &) {});
}

QFuture<QList<ToolInfo>> McpClient::listTools()
{
    const QString method = QLatin1String(Method::ToolsList);
    const QFuture<QList<ToolInfo>> everyPage = requestEveryPage<ToolInfo>(
        this, method, QStringLiteral("tools"), [this, method](const QJsonObject &params) {
            return sendInitialized(method, params);
        });
    return LLMQore::compat(everyPage).then(this, [this](const QList<ToolInfo> &tools) {
        m_cachedTools = tools;
        return tools;
    });
}

QFuture<LLMQore::ToolResult> McpClient::callTool(
    const QString &name, const QJsonObject &arguments)
{
    return LLMQore::compat(
               sendInitialized(QLatin1String(Method::ToolsCall), QJsonObject{{"name", name}, {"arguments", arguments}}))
        .then(this, [](const QJsonValue &result) {
            return LLMQore::ToolResult::fromJson(result.toObject());
        });
}

McpClient::CancellableToolCall McpClient::callToolWithProgress(
    const QString &name, const QJsonObject &arguments, ProgressCallback onProgress)
{
    CancellableToolCall out;

    if (!m_peer->isInitialized()) {
        out.future = LLMQore::failedFuture<LLMQore::ToolResult>(
            Rpc::ProtocolError(QStringLiteral("Client not initialized")));
        return out;
    }

    QJsonObject params{{"name", name}, {"arguments", arguments}};
    auto cancellable
        = m_peer->session()->sendCancellableRequest(QLatin1String(Method::ToolsCall), params);
    out.requestId = cancellable.requestId;
    out.progressToken = cancellable.requestId;

    if (onProgress) {
        m_peer->session()->setProgressHandler(
            cancellable.requestId,
            [onProgress](double progress, double total, const QString &message) {
                onProgress(progress, total, message);
            });
    }

    out.future = LLMQore::compat(cancellable.future)
                     .then(this, [](const QJsonValue &result) {
                         return LLMQore::ToolResult::fromJson(result.toObject());
                     });
    return out;
}

void McpClient::cancel(const QString &requestId, const QString &reason)
{
    m_peer->session()->cancelRequest(requestId, reason);
}

QFuture<QList<ResourceInfo>> McpClient::listResources()
{
    const QString method = QLatin1String(Method::ResourcesList);
    return requestEveryPage<ResourceInfo>(
        this, method, QStringLiteral("resources"), [this, method](const QJsonObject &params) {
            return sendInitialized(method, params);
        });
}

QFuture<QList<ResourceTemplate>> McpClient::listResourceTemplates()
{
    const QString method = QLatin1String(Method::ResourcesTemplatesList);
    return requestEveryPage<ResourceTemplate>(
        this,
        method,
        QStringLiteral("resourceTemplates"),
        [this, method](const QJsonObject &params) { return sendInitialized(method, params); });
}

QFuture<QList<ResourceContents>> McpClient::readResource(const QString &uri)
{
    return LLMQore::compat(sendInitialized(QLatin1String(Method::ResourcesRead), QJsonObject{{"uri", uri}}))
        .then(this, [](const QJsonValue &result) {
            QList<ResourceContents> contents;
            const QJsonArray arr = result.toObject().value("contents").toArray();
            for (const QJsonValue &item : arr)
                contents.append(ResourceContents::fromJson(item.toObject()));
            return contents;
        });
}

QFuture<void> McpClient::subscribeResource(const QString &uri)
{
    return LLMQore::compat(sendInitialized(QLatin1String(Method::ResourcesSubscribe), QJsonObject{{"uri", uri}}))
        .then(this, [](const QJsonValue &) {});
}

QFuture<void> McpClient::unsubscribeResource(const QString &uri)
{
    return LLMQore::compat(sendInitialized(QLatin1String(Method::ResourcesUnsubscribe), QJsonObject{{"uri", uri}}))
        .then(this, [](const QJsonValue &) {});
}

QFuture<QList<PromptInfo>> McpClient::listPrompts()
{
    const QString method = QLatin1String(Method::PromptsList);
    return requestEveryPage<PromptInfo>(
        this, method, QStringLiteral("prompts"), [this, method](const QJsonObject &params) {
            return sendInitialized(method, params);
        });
}

QFuture<PromptGetResult> McpClient::getPrompt(
    const QString &name, const QJsonObject &arguments)
{
    QJsonObject params{{"name", name}};
    if (!arguments.isEmpty())
        params.insert("arguments", arguments);

    return LLMQore::compat(sendInitialized(QLatin1String(Method::PromptsGet), params))
        .then(this, [](const QJsonValue &result) { return PromptGetResult::fromJson(result.toObject()); });
}

QFuture<CompletionResult> McpClient::complete(
    const CompletionReference &ref,
    const QString &argumentName,
    const QString &partialValue,
    const QJsonObject &contextArguments)
{
    QJsonObject params{
        {"ref", ref.toJson()},
        {"argument", QJsonObject{{"name", argumentName}, {"value", partialValue}}},
    };
    if (!contextArguments.isEmpty())
        params.insert("context", QJsonObject{{"arguments", contextArguments}});

    return LLMQore::compat(sendInitialized(QLatin1String(Method::CompletionComplete), params))
        .then(this, [](const QJsonValue &result) { return CompletionResult::fromJson(result.toObject()); });
}

void McpClient::setSamplingClient(
    LLMQore::BaseClient *client, SamplingPayloadBuilder builder)
{
    LLMQORE_ASSERT_SAME_THREAD(client);
    m_samplingClient = client;
    m_samplingBuilder = std::move(builder);
}

void McpClient::setElicitationProvider(BaseElicitationProvider *provider)
{
    LLMQORE_ASSERT_SAME_THREAD(provider);
    m_elicitationProvider = provider;
}

void McpClient::setRootsProvider(BaseRootsProvider *provider)
{
    LLMQORE_ASSERT_SAME_THREAD(provider);
    if (m_rootsProvider) {
        disconnect(m_rootsProvider, nullptr, this, nullptr);
    }
    m_rootsProvider = provider;
    if (provider) {
        connect(provider, &BaseRootsProvider::listChanged, this, [this]() {
            if (m_peer->isInitialized())
                m_peer->notify(QLatin1String(Method::RootsListChanged));
        });
    }
}

void McpClient::shutdown()
{
    m_peer->close();
}

} // namespace LLMQore::Mcp
