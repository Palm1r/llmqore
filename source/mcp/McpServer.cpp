// Copyright (C) 2026 Petr Mironychev
// SPDX-License-Identifier: MIT

#include <LLMQore/McpServer.hpp>

#include <LLMQore/BasePromptProvider.hpp>
#include <LLMQore/BaseResourceProvider.hpp>
#include <LLMQore/BaseTool.hpp>
#include <LLMQore/Log.hpp>
#include <LLMQore/RpcExceptions.hpp>
#include <LLMQore/JsonRpcSession.hpp>
#include <LLMQore/RpcTransport.hpp>
#include <LLMQore/ToolResult.hpp>
#include <LLMQore/ToolRegistry.hpp>
#include <LLMQore/FutureUtils.hpp>

#include <QFuture>
#include <QJsonArray>
#include <QFutureWatcher>
#include <QPromise>
#include <QTimer>

#include <optional>

#include "core/ThreadAffinity.hpp"

namespace LLMQore::Mcp {

namespace {

constexpr const char *kLogLevelsBySeverity[] = {
    LogLevel::Debug,
    LogLevel::Info,
    LogLevel::Notice,
    LogLevel::Warning,
    LogLevel::Error,
    LogLevel::Critical,
    LogLevel::Alert,
    LogLevel::Emergency,
};

std::optional<int> logSeverity(const QString &level)
{
    int severity = 0;
    for (const char *known : kLogLevelsBySeverity) {
        if (level == QLatin1String(known))
            return severity;
        ++severity;
    }
    return std::nullopt;
}

template<typename Provider, typename Item, typename Run>
QFuture<QJsonValue> collectListFromProviders(
    QObject *ctx,
    const QList<QPointer<Provider>> &providers,
    Run runFn,
    QLatin1String resultKey)
{
    QList<QFuture<QList<Item>>> futures;
    for (const auto &providerPtr : providers) {
        if (Provider *p = providerPtr.data())
            futures.append(LLMQore::detail::futureFrom([&runFn, p]() { return runFn(p); }));
    }

    if (futures.isEmpty())
        return LLMQore::readyFuture<QJsonValue>(QJsonObject{{resultKey, QJsonArray{}}});

    struct State
    {
        std::shared_ptr<QPromise<QJsonValue>> promise;
        QJsonArray merged;
        int remaining = 0;
    };

    auto state = std::make_shared<State>();
    state->promise = std::make_shared<QPromise<QJsonValue>>();
    state->promise->start();
    state->remaining = futures.size();

    for (const QFuture<QList<Item>> &future : futures) {
        auto *watcher = new QFutureWatcher<QList<Item>>(ctx);
        QObject::connect(watcher, &QFutureWatcher<QList<Item>>::finished, watcher,
                         [state, watcher, resultKey]() {
                             try {
                                 const QList<Item> list = LLMQore::detail::futureResultOrRethrow(
                                     watcher->future());
                                 for (const Item &item : list)
                                     state->merged.append(item.toJson());
                             } catch (...) {
                             }
                             if (--state->remaining == 0) {
                                 state->promise->addResult(QJsonValue(QJsonObject{{resultKey, state->merged}}));
                                 state->promise->finish();
                             }
                             watcher->deleteLater();
                         });
        watcher->setFuture(future);
    }

    return state->promise->future();
}

template<typename Provider, typename T>
struct TryEachState
{
    QPointer<QObject> ctx;
    QList<QPointer<Provider>> providers;
    std::function<QFuture<T>(Provider *)> runFn;
    std::function<std::optional<QJsonValue>(const T &)> extract;
    QString notFoundMsg;
    std::shared_ptr<QPromise<QJsonValue>> promise;
    std::optional<Rpc::RemoteError> firstProviderError;
    int index = 0;
};

template<typename Provider, typename T>
void tryEachAdvance(std::shared_ptr<TryEachState<Provider, T>> s)
{
    while (s->index < s->providers.size() && !s->providers.at(s->index))
        ++s->index;

    if (s->index >= s->providers.size()) {
        s->promise->setException(
            std::make_exception_ptr(s->firstProviderError.value_or(
                Rpc::RemoteError(Rpc::ErrorCode::InvalidParams, s->notFoundMsg))));
        s->promise->finish();
        return;
    }

    Provider *provider = s->providers.at(s->index).data();
    ++s->index;

    const auto future = LLMQore::detail::futureFrom([&s, provider]() { return s->runFn(provider); });
    (void)LLMQore::compat(future)
        .then(s->ctx, [s](const T &value) {
            if (auto json = s->extract(value)) {
                s->promise->addResult(std::move(*json));
                s->promise->finish();
            } else {
                tryEachAdvance(s);
            }
        })
        .onFailed(s->ctx, [s](const std::exception &e) {
            const auto *providerError = dynamic_cast<const Rpc::RemoteError *>(&e);
            if (providerError && !s->firstProviderError)
                s->firstProviderError.emplace(*providerError);
            tryEachAdvance(s);
        });
}

template<typename Provider, typename T, typename Run, typename Extract>
QFuture<QJsonValue> tryEachProvider(
    QObject *ctx,
    QList<QPointer<Provider>> providers,
    Run runFn,
    Extract extract,
    QString notFoundMsg)
{
    auto state = std::make_shared<TryEachState<Provider, T>>();
    state->ctx = ctx;
    state->providers = std::move(providers);
    state->runFn = std::move(runFn);
    state->extract = std::move(extract);
    state->notFoundMsg = std::move(notFoundMsg);
    state->promise = std::make_shared<QPromise<QJsonValue>>();
    state->promise->start();

    tryEachAdvance(state);
    return state->promise->future();
}

} // namespace

McpServer::McpServer(Rpc::Transport *transport, McpServerConfig config, QObject *parent)
    : QObject(parent)
    , m_peer(new Rpc::ProtocolPeer(transport, this))
    , m_config(std::move(config))
{
    installHandlers();
}

McpServer::~McpServer() = default;

void McpServer::installHandlers()
{
    m_peer->session()->setRequestHandler(
        QLatin1String(Method::Initialize),
        [this](const QJsonObject &params) -> QFuture<QJsonValue> {
            const QString clientVersion = params.value("protocolVersion").toString();
            Implementation clientInfo
                = Implementation::fromJson(params.value("clientInfo").toObject());
            m_clientCapabilities
                = ClientCapabilities::fromJson(params.value("capabilities").toObject());

            ServerCapabilities caps;
            caps.tools = ToolsCapability{/*listChanged*/ true};
            if (!m_resourceProviders.isEmpty()) {
                ResourcesCapability rc;
                rc.listChanged = true;
                for (const auto &rp : m_resourceProviders) {
                    if (rp && rp->supportsSubscription()) {
                        rc.subscribe = true;
                        break;
                    }
                }
                caps.resources = rc;
            }
            if (!m_promptProviders.isEmpty()) {
                caps.prompts = PromptsCapability{/*listChanged*/ true};
            }
            if (m_config.advertiseLogging) {
                caps.logging = LoggingCapability{true};
            }
            if (!m_promptProviders.isEmpty() || !m_resourceProviders.isEmpty()) {
                caps.completions = CompletionsCapability{true};
            }

            const QString chosenVersion = knownProtocolVersions().contains(clientVersion)
                ? clientVersion
                : QString::fromLatin1(kSupportedProtocolVersion);

            InitializeResult result;
            result.protocolVersion = chosenVersion;
            result.capabilities = caps;
            result.serverInfo = m_config.serverInfo;
            result.instructions = m_config.instructions;

            m_initialized = true;
            const QPointer<McpServer> guard(this);
            const QString defaultLevel = QString::fromLatin1(LogLevel::Info);
            if (m_logLevel != defaultLevel) {
                m_logLevel = defaultLevel;
                emit logLevelChanged(defaultLevel);
            }
            if (guard && m_initialized)
                emit clientInitialized(clientInfo);

            return LLMQore::readyFuture<QJsonValue>(result.toJson());
        });

    m_peer->session()->setNotificationHandler(
        QLatin1String(Method::Initialized), [](const QJsonObject &) {});

    m_peer->session()->setRequestHandler(
        QLatin1String(Method::ToolsList),
        [this](const QJsonObject &) -> QFuture<QJsonValue> {
            QJsonArray arr;
            for (LLMQore::BaseTool *tool : collectTools()) {
                if (!tool || !tool->isEnabled())
                    continue;
                ToolInfo info;
                info.name = tool->id();
                info.description = tool->description();
                info.inputSchema = tool->parametersSchema();
                if (tool->displayName() != tool->id())
                    info.title = tool->displayName();
                arr.append(info.toJson());
            }
            QJsonObject result{{"tools", arr}};
            return LLMQore::readyFuture<QJsonValue>(result);
        });

    m_peer->session()->setRequestHandler(
        QLatin1String(Method::ToolsCall),
        [this](const QJsonObject &params) -> QFuture<QJsonValue> {
            const QString name = params.value("name").toString();
            const QJsonObject args = params.value("arguments").toObject();

            emit toolCallReceived(name);

            LLMQore::BaseTool *tool = findTool(name);
            if (!tool) {
                return LLMQore::failedFuture<QJsonValue>(Rpc::RemoteError(
                    Rpc::ErrorCode::InvalidParams, QString("Tool not found: %1").arg(name)));
            }

            const auto future = LLMQore::detail::futureFrom(
                [tool, &args]() { return tool->executeAsync(args); });
            return LLMQore::compat(future)
                .then(this, [](const LLMQore::ToolResult &result) {
                    return QJsonValue(result.toJson());
                })
                .onFailed(this, [](const std::exception &e) {
                    return QJsonValue(LLMQore::ToolResult::error(QString::fromUtf8(e.what())).toJson());
                });
        });

    m_peer->session()->setRequestHandler(
        QLatin1String(Method::ResourcesList),
        [this](const QJsonObject &) -> QFuture<QJsonValue> {
            return collectListFromProviders<BaseResourceProvider, ResourceInfo>(
                this,
                m_resourceProviders,
                [](BaseResourceProvider *p) { return p->listResources(); },
                QLatin1String("resources"));
        });

    m_peer->session()->setRequestHandler(
        QLatin1String(Method::ResourcesTemplatesList),
        [this](const QJsonObject &) -> QFuture<QJsonValue> {
            return collectListFromProviders<BaseResourceProvider, ResourceTemplate>(
                this,
                m_resourceProviders,
                [](BaseResourceProvider *p) { return p->listResourceTemplates(); },
                QLatin1String("resourceTemplates"));
        });

    m_peer->session()->setRequestHandler(
        QLatin1String(Method::ResourcesRead),
        [this](const QJsonObject &params) -> QFuture<QJsonValue> {
            const QString uri = params.value("uri").toString();
            emit resourceRead(uri);

            if (m_resourceProviders.isEmpty()) {
                return LLMQore::failedFuture<QJsonValue>(Rpc::RemoteError(
                    Rpc::ErrorCode::InvalidParams, QStringLiteral("No resource providers")));
            }

            return tryEachProvider<BaseResourceProvider, QList<ResourceContents>>(
                this,
                m_resourceProviders,
                [uri](BaseResourceProvider *p) { return p->readResource(uri); },
                [](const QList<ResourceContents> &contents) -> std::optional<QJsonValue> {
                    QJsonArray arr;
                    for (const ResourceContents &c : contents) {
                        if (!c.uri.isEmpty())
                            arr.append(c.toJson());
                    }
                    if (arr.isEmpty())
                        return std::nullopt;
                    return QJsonValue(QJsonObject{{"contents", arr}});
                },
                QString("Resource not found: %1").arg(uri));
        });

    m_peer->session()->setRequestHandler(
        QLatin1String(Method::ResourcesSubscribe),
        [this](const QJsonObject &params) -> QFuture<QJsonValue> {
            const QString uri = params.value("uri").toString();
            for (const auto &providerPtr : m_resourceProviders) {
                BaseResourceProvider *provider = providerPtr.data();
                if (provider && provider->supportsSubscription())
                    provider->subscribe(uri);
            }
            return LLMQore::readyFuture<QJsonValue>(QJsonObject{});
        });

    m_peer->session()->setRequestHandler(
        QLatin1String(Method::ResourcesUnsubscribe),
        [this](const QJsonObject &params) -> QFuture<QJsonValue> {
            const QString uri = params.value("uri").toString();
            for (const auto &providerPtr : m_resourceProviders) {
                BaseResourceProvider *provider = providerPtr.data();
                if (provider && provider->supportsSubscription())
                    provider->unsubscribe(uri);
            }
            return LLMQore::readyFuture<QJsonValue>(QJsonObject{});
        });

    m_peer->session()->setRequestHandler(
        QLatin1String(Method::PromptsList),
        [this](const QJsonObject &) -> QFuture<QJsonValue> {
            return collectListFromProviders<BasePromptProvider, PromptInfo>(
                this,
                m_promptProviders,
                [](BasePromptProvider *p) { return p->listPrompts(); },
                QLatin1String("prompts"));
        });

    m_peer->session()->setRequestHandler(
        QLatin1String(Method::PromptsGet),
        [this](const QJsonObject &params) -> QFuture<QJsonValue> {
            const QString name = params.value("name").toString();
            const QJsonObject args = params.value("arguments").toObject();
            emit promptRequested(name);

            if (m_promptProviders.isEmpty()) {
                return LLMQore::failedFuture<QJsonValue>(Rpc::RemoteError(
                    Rpc::ErrorCode::InvalidParams, QStringLiteral("No prompt providers")));
            }

            return tryEachProvider<BasePromptProvider, PromptGetResult>(
                this,
                m_promptProviders,
                [name, args](BasePromptProvider *p) { return p->getPrompt(name, args); },
                [](const PromptGetResult &r) -> std::optional<QJsonValue> {
                    return QJsonValue(r.toJson());
                },
                QString("Prompt not found: %1").arg(name));
        });

    m_peer->session()->setRequestHandler(
        QLatin1String(Method::CompletionComplete),
        [this](const QJsonObject &params) -> QFuture<QJsonValue> {
            const CompletionReference ref
                = CompletionReference::fromJson(params.value("ref").toObject());
            const CompletionArgument arg
                = CompletionArgument::fromJson(params.value("argument").toObject());
            const QJsonObject ctxArguments
                = params.value("context").toObject().value("arguments").toObject();

            const auto mergeCompletions = [this](auto &providers, auto runFn) -> QFuture<QJsonValue> {
                QList<QFuture<CompletionResult>> futures;
                for (const auto &providerPtr : providers) {
                    if (auto *p = providerPtr.data())
                        futures.append(
                            LLMQore::detail::futureFrom([&runFn, p]() { return runFn(p); }));
                }
                if (futures.isEmpty())
                    return LLMQore::readyFuture<QJsonValue>(CompletionResult{}.toJson());

                struct State
                {
                    std::shared_ptr<QPromise<QJsonValue>> promise;
                    CompletionResult merged;
                    int remaining = 0;
                };

                auto state = std::make_shared<State>();
                state->promise = std::make_shared<QPromise<QJsonValue>>();
                state->promise->start();
                state->remaining = futures.size();

                for (const QFuture<CompletionResult> &future : futures) {
                    auto *watcher = new QFutureWatcher<CompletionResult>(this);
                    QObject::connect(watcher, &QFutureWatcher<CompletionResult>::finished, watcher,
                                     [state, watcher]() {
                                         try {
                                             const CompletionResult r
                                                 = LLMQore::detail::futureResultOrRethrow(
                                                     watcher->future());
                                             for (const QString &v : r.values)
                                                 state->merged.values.append(v);
                                             if (r.hasMore)
                                                 state->merged.hasMore = true;
                                             if (r.total.has_value())
                                                 state->merged.total = state->merged.total.value_or(0) + *r.total;
                                         } catch (...) {
                                         }
                                         if (--state->remaining == 0) {
                                             state->promise->addResult(QJsonValue(state->merged.toJson()));
                                             state->promise->finish();
                                         }
                                         watcher->deleteLater();
                                     });
                    watcher->setFuture(future);
                }

                return state->promise->future();
            };

            if (ref.type == QLatin1String(RefType::Prompt)) {
                if (m_promptProviders.isEmpty() || ref.name.isEmpty())
                    return LLMQore::readyFuture<QJsonValue>(CompletionResult{}.toJson());
                return mergeCompletions(
                    m_promptProviders, [&](BasePromptProvider *p) {
                        return p->completeArgument(ref.name, arg.name, arg.value, ctxArguments);
                    });
            }

            if (ref.type == QLatin1String(RefType::Resource)) {
                if (m_resourceProviders.isEmpty() || ref.uri.isEmpty())
                    return LLMQore::readyFuture<QJsonValue>(CompletionResult{}.toJson());
                return mergeCompletions(
                    m_resourceProviders, [&](BaseResourceProvider *p) {
                        return p->completeArgument(ref.uri, arg.name, arg.value, ctxArguments);
                    });
            }

            return LLMQore::readyFuture<QJsonValue>(CompletionResult{}.toJson());
        });

    m_peer->session()->setRequestHandler(
        QLatin1String(Method::LoggingSetLevel),
        [this](const QJsonObject &params) -> QFuture<QJsonValue> {
            const QString level = params.value("level").toString();
            if (level.isEmpty()) {
                return LLMQore::failedFuture<QJsonValue>(Rpc::RemoteError(
                    Rpc::ErrorCode::InvalidParams, QStringLiteral("Missing 'level'")));
            }
            if (!logSeverity(level)) {
                return LLMQore::failedFuture<QJsonValue>(Rpc::RemoteError(
                    Rpc::ErrorCode::InvalidParams, QString("Invalid log level: %1").arg(level)));
            }
            m_logLevel = level;
            emit logLevelChanged(level);
            return LLMQore::readyFuture<QJsonValue>(QJsonObject{});
        });

}

void McpServer::setToolRegistry(LLMQore::ToolRegistry *registry)
{
    LLMQORE_ASSERT_OWNING_THREAD();
    if (m_toolRegistry) {
        disconnect(m_toolRegistry, nullptr, this, nullptr);
    }
    m_toolRegistry = registry;
    if (registry) {
        connect(
            registry,
            &LLMQore::ToolRegistry::toolsChanged,
            this,
            &McpServer::notifyToolsChanged);
    }
}

void McpServer::notifyResourcesChanged()
{
    if (!m_initialized || m_resourcesNotifyPending)
        return;
    m_resourcesNotifyPending = true;
    QTimer::singleShot(0, this, [this]() {
        m_resourcesNotifyPending = false;
        if (m_initialized)
            m_peer->session()->sendNotification(QLatin1String(Method::ResourcesListChanged));
    });
}

void McpServer::notifyToolsChanged()
{
    if (!m_initialized || m_toolsNotifyPending)
        return;
    m_toolsNotifyPending = true;
    QTimer::singleShot(0, this, [this]() {
        m_toolsNotifyPending = false;
        if (m_initialized)
            m_peer->session()->sendNotification(QLatin1String(Method::ToolsListChanged));
    });
}

void McpServer::addTool(LLMQore::BaseTool *tool)
{
    LLMQORE_ASSERT_OWNING_THREAD();
    if (!tool)
        return;
    m_standaloneTools.insert(tool->id(), tool);
    notifyToolsChanged();
}

void McpServer::removeTool(const QString &name)
{
    LLMQORE_ASSERT_OWNING_THREAD();
    if (m_standaloneTools.remove(name))
        notifyToolsChanged();
}

void McpServer::addResourceProvider(BaseResourceProvider *provider)
{
    LLMQORE_ASSERT_OWNING_THREAD();
    LLMQORE_ASSERT_SAME_THREAD(provider);
    if (!provider)
        return;
    m_resourceProviders.append(provider);
    connect(
        provider, &BaseResourceProvider::listChanged, this, &McpServer::notifyResourcesChanged);
    connect(provider, &BaseResourceProvider::resourceUpdated, this, [this](const QString &uri) {
        if (m_initialized) {
            m_peer->session()->sendNotification(
                QLatin1String(Method::ResourcesUpdated),
                QJsonObject{{"uri", uri}});
        }
    });
}

void McpServer::removeResourceProvider(BaseResourceProvider *provider)
{
    LLMQORE_ASSERT_OWNING_THREAD();
    m_resourceProviders.removeAll(provider);
    if (provider)
        disconnect(provider, nullptr, this, nullptr);
}

void McpServer::addPromptProvider(BasePromptProvider *provider)
{
    LLMQORE_ASSERT_OWNING_THREAD();
    LLMQORE_ASSERT_SAME_THREAD(provider);
    if (!provider)
        return;
    m_promptProviders.append(provider);
    connect(provider, &BasePromptProvider::listChanged, this, [this]() {
        if (m_initialized)
            m_peer->session()->sendNotification(QLatin1String(Method::PromptsListChanged));
    });
}

void McpServer::removePromptProvider(BasePromptProvider *provider)
{
    LLMQORE_ASSERT_OWNING_THREAD();
    m_promptProviders.removeAll(provider);
    if (provider)
        disconnect(provider, nullptr, this, nullptr);
}

QFuture<CreateMessageResult> McpServer::createSamplingMessage(
    const CreateMessageParams &params, std::chrono::milliseconds timeout)
{
    if (!m_initialized) {
        return LLMQore::failedFuture<CreateMessageResult>(
            Rpc::ProtocolError(QStringLiteral("Server not initialized")));
    }
    if (!m_clientCapabilities.sampling.has_value()) {
        return LLMQore::failedFuture<CreateMessageResult>(Rpc::ProtocolError(
            QStringLiteral("Client did not advertise the `sampling` capability")));
    }

    return LLMQore::compat(
               m_peer->session()->sendRequest(QLatin1String(Method::SamplingCreateMessage), params.toJson(), timeout))
        .then(this, [](const QJsonValue &value) { return CreateMessageResult::fromJson(value.toObject()); });
}

QFuture<ElicitResult> McpServer::createElicitation(
    const ElicitRequestParams &params, std::chrono::milliseconds timeout)
{
    if (!m_initialized) {
        return LLMQore::failedFuture<ElicitResult>(
            Rpc::ProtocolError(QStringLiteral("Server not initialized")));
    }
    if (!m_clientCapabilities.elicitation.has_value()) {
        return LLMQore::failedFuture<ElicitResult>(Rpc::ProtocolError(
            QStringLiteral("Client did not advertise the `elicitation` capability")));
    }

    return LLMQore::compat(
               m_peer->session()->sendRequest(QLatin1String(Method::ElicitationCreate), params.toJson(), timeout))
        .then(this, [](const QJsonValue &value) { return ElicitResult::fromJson(value.toObject()); });
}

void McpServer::sendLogMessage(
    const QString &level,
    const QString &logger,
    const QJsonValue &data,
    const QString &message)
{
    LLMQORE_ASSERT_OWNING_THREAD();
    if (!m_initialized)
        return;
    const std::optional<int> severity = logSeverity(level);
    const std::optional<int> threshold = logSeverity(m_logLevel);
    if (!severity || !threshold || *severity < *threshold)
        return;
    QJsonObject params{
        {"level", level},
        {"data", data},
    };
    if (!logger.isEmpty())
        params.insert("logger", logger);
    if (!message.isEmpty())
        params.insert("message", message);
    m_peer->session()->sendNotification(QLatin1String(Method::LoggingMessage), params);
}

void McpServer::start()
{
    LLMQORE_ASSERT_OWNING_THREAD();
    m_peer->open();
}

void McpServer::stop()
{
    LLMQORE_ASSERT_OWNING_THREAD();
    m_peer->close();
    m_initialized = false;
}

QList<LLMQore::BaseTool *> McpServer::collectTools() const
{
    QMap<QString, LLMQore::BaseTool *> merged;
    for (const auto &t : m_standaloneTools) {
        if (t)
            merged.insert(t->id(), t.data());
    }
    if (m_toolRegistry) {
        const QList<LLMQore::BaseTool *> registryTools = m_toolRegistry->registeredTools();
        for (LLMQore::BaseTool *t : registryTools) {
            if (t)
                merged.insert(t->id(), t);
        }
    }
    return merged.values();
}

LLMQore::BaseTool *McpServer::findTool(const QString &name) const
{
    if (m_toolRegistry) {
        if (auto *t = m_toolRegistry->tool(name))
            return t;
    }
    auto it = m_standaloneTools.constFind(name);
    if (it != m_standaloneTools.constEnd())
        return it->data();
    return nullptr;
}

} // namespace LLMQore::Mcp
