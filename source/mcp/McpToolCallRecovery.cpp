// Copyright (C) 2026 Petr Mironychev
// SPDX-License-Identifier: MIT

#include "McpToolCallRecovery.hpp"

#include <algorithm>
#include <utility>

#include <QDeadlineTimer>
#include <QFutureWatcher>
#include <QPromise>
#include <QTimer>

#include <LLMQore/FutureUtils.hpp>
#include <LLMQore/JsonRpcSession.hpp>
#include <LLMQore/McpClient.hpp>
#include <LLMQore/ProtocolPeer.hpp>
#include <LLMQore/RpcExceptions.hpp>
#include <LLMQore/RpcTransport.hpp>

#include "rpc/IncomingRequest.hpp"

namespace LLMQore::Mcp {

struct McpToolCallRecovery::Call
{
    enum class Stage { FirstAttempt, AwaitingReconnect, Retry };

    QString toolName;
    QJsonObject arguments;
    QPromise<LLMQore::ToolResult> promise;
    QFutureWatcher<LLMQore::ToolResult> *caller = nullptr;
    QDeadlineTimer deadline;
    QTimer *deadlineTimer = nullptr;
    Stage stage = Stage::FirstAttempt;
    QString requestId;
    QFuture<QJsonValue> attempt;
    quint64 toolListChanges = 0;

    bool isCancelled() { return promise.future().isCanceled(); }
};

namespace {

LLMQore::ToolResult resultOf(const QFuture<QJsonValue> &attempt)
{
    try {
        return LLMQore::ToolResult::fromJson(
            LLMQore::detail::futureResultOrRethrow(attempt).toObject());
    } catch (const Rpc::JsonRpcException &e) {
        return LLMQore::ToolResult::error(e.message());
    } catch (const std::exception &e) {
        return LLMQore::ToolResult::error(QString::fromUtf8(e.what()));
    }
}

LLMQore::ToolResult timedOut()
{
    return LLMQore::ToolResult::error(
        QStringLiteral("Timed out waiting for the MCP server to come back"));
}

LLMQore::ToolResult cancelledByCaller()
{
    return LLMQore::ToolResult::error(QStringLiteral("Cancelled by caller"));
}

}

McpToolCallRecovery::McpToolCallRecovery(
    McpClient *client, std::chrono::milliseconds budget, QObject *parent)
    : QObject(parent)
    , m_client(client)
    , m_budget(budget)
{
    if (Rpc::Transport *transport = client ? client->transport() : nullptr) {
        connect(transport, &Rpc::Transport::requestRejected, this, &McpToolCallRecovery::onRejected);
    }
}

McpToolCallRecovery::~McpToolCallRecovery()
{
    m_retired = true;
    const QList<CallPtr> calls = m_calls;
    for (const CallPtr &call : calls)
        finish(call, LLMQore::ToolResult::error(QStringLiteral("MCP server is gone")));
}

QFuture<LLMQore::ToolResult> McpToolCallRecovery::call(
    const QString &toolName, const QJsonObject &arguments)
{
    const auto call = std::make_shared<Call>();
    call->toolName = toolName;
    call->arguments = arguments;
    call->promise.start();
    call->deadline = QDeadlineTimer(m_budget);
    call->caller = new QFutureWatcher<LLMQore::ToolResult>(this);
    connect(call->caller, &QFutureWatcherBase::canceled, this, [this, call]() {
        onCallerCancelled(call);
    });
    const QFuture<LLMQore::ToolResult> future = call->promise.future();
    call->caller->setFuture(future);
    m_calls.append(call);
    send(call);
    return future;
}

void McpToolCallRecovery::send(const CallPtr &call)
{
    if (!m_client) {
        finish(call, LLMQore::ToolResult::error(QStringLiteral("MCP client is not available")));
        return;
    }
    const QPointer<McpToolCallRecovery> alive(this);
    const auto request = m_client->peer()->requestWithId(
        QStringLiteral("tools/call"),
        QJsonObject{{"name", call->toolName}, {"arguments", call->arguments}},
        std::chrono::milliseconds((std::max)(qint64(1), call->deadline.remainingTime())));
    if (!alive || !m_calls.contains(call))
        return;
    call->requestId = request.requestId;
    call->attempt = request.future;
    (void) LLMQore::compat(request.future)
        .onFinished(this, [this, call, id = request.requestId](const QFuture<QJsonValue> &attempt) {
            onAttemptFinished(call, id, attempt);
        });
    if (call->isCancelled())
        onCallerCancelled(call);
}

void McpToolCallRecovery::onRejected(const QString &requestId)
{
    if (m_retired || requestId.isEmpty())
        return;
    for (const CallPtr &call : std::as_const(m_calls)) {
        if (call->stage != Call::Stage::FirstAttempt || call->requestId != requestId)
            continue;
        if (call->attempt.isFinished() || call->isCancelled() || call->deadline.hasExpired())
            return;
        call->stage = Call::Stage::AwaitingReconnect;
        call->requestId.clear();
        call->toolListChanges = toolListChanges();
        call->deadlineTimer = new QTimer(this);
        call->deadlineTimer->setObjectName(QStringLiteral("toolCallDeadlineTimer"));
        call->deadlineTimer->setSingleShot(true);
        connect(call->deadlineTimer, &QTimer::timeout, this, [this, call]() {
            if (call->stage == Call::Stage::AwaitingReconnect)
                finish(call, timedOut());
        });
        call->deadlineTimer->start(static_cast<int>(call->deadline.remainingTime()));
        return;
    }
}

void McpToolCallRecovery::onAttemptFinished(
    const CallPtr &call, const QString &requestId, const QFuture<QJsonValue> &attempt)
{
    if (call->stage == Call::Stage::AwaitingReconnect || call->requestId != requestId)
        return;
    finish(call, resultOf(attempt));
}

void McpToolCallRecovery::onCallerCancelled(const CallPtr &call)
{
    if (call->stage == Call::Stage::AwaitingReconnect) {
        finish(call, cancelledByCaller());
    } else if (call->stage == Call::Stage::Retry && m_client) {
        m_client->session()->cancelRequest(call->requestId);
    }
}

void McpToolCallRecovery::retryWaiting(QObject *connection, const IsBound &isBound)
{
    const QPointer<McpToolCallRecovery> alive(this);
    const QPointer<QObject> currentConnection(connection);
    const QList<CallPtr> calls = m_calls;
    for (const CallPtr &call : calls) {
        if (!alive)
            return;
        if (!m_calls.contains(call) || call->stage != Call::Stage::AwaitingReconnect)
            continue;
        if (call->isCancelled()) {
            finish(call, cancelledByCaller());
        } else if (call->deadline.hasExpired()) {
            finish(call, timedOut());
        } else if (!currentConnection || !isConnected() || isOutdated(*call)) {
            continue;
        } else if (!isBound(call->toolName)) {
            finish(
                call,
                LLMQore::ToolResult::error(
                    QString("The MCP server no longer offers the tool '%1'").arg(call->toolName)));
        } else {
            call->stage = Call::Stage::Retry;
            if (QTimer *timer = std::exchange(call->deadlineTimer, nullptr))
                delete timer;
            send(call);
        }
    }
}

void McpToolCallRecovery::endWaiting(const QString &reason)
{
    endCalls(reason, [](const Call &call) { return call.stage == Call::Stage::AwaitingReconnect; });
}

void McpToolCallRecovery::endOutdated(const QString &reason)
{
    endCalls(reason, [this](const Call &call) { return isOutdated(call); });
}

void McpToolCallRecovery::endCalls(
    const QString &reason, const std::function<bool(const Call &call)> &isConcerned)
{
    const QPointer<McpToolCallRecovery> alive(this);
    const QList<CallPtr> calls = m_calls;
    for (const CallPtr &call : calls) {
        if (!alive)
            return;
        if (isConcerned(*call))
            finish(call, LLMQore::ToolResult::error(reason));
    }
}

void McpToolCallRecovery::retire(const QString &reason)
{
    m_retired = true;
    const QPointer<McpToolCallRecovery> alive(this);
    endWaiting(reason);
    if (alive && m_calls.isEmpty())
        deleteLater();
}

void McpToolCallRecovery::finish(const CallPtr &call, const LLMQore::ToolResult &result)
{
    if (!m_calls.removeOne(call))
        return;
    if (QTimer *timer = std::exchange(call->deadlineTimer, nullptr)) {
        timer->stop();
        timer->deleteLater();
    }
    call->caller->disconnect(this);
    call->caller->deleteLater();
    if (m_retired && m_calls.isEmpty())
        deleteLater();
    const CallPtr held = call;
    held->promise.addResult(result);
    held->promise.finish();
}

bool McpToolCallRecovery::isConnected() const
{
    const Rpc::Transport *transport = m_client ? m_client->transport() : nullptr;
    return transport && transport->isOpen() && m_client->isInitialized();
}

bool McpToolCallRecovery::isOutdated(const Call &call) const
{
    return call.stage == Call::Stage::AwaitingReconnect
           && call.toolListChanges != toolListChanges();
}

quint64 McpToolCallRecovery::toolListChanges() const
{
    if (!m_client)
        return 0;
    return Rpc::IncomingNotifications::countOf(
        *m_client->session(), QLatin1String(Method::ToolsListChanged));
}

RecoverableRemoteTool::RecoverableRemoteTool(
    McpToolCallRecovery *calls, McpClient *client, const QString &serverName, ToolInfo info)
    : McpRemoteTool(client, serverName, std::move(info))
    , m_calls(calls)
{}

QFuture<LLMQore::ToolResult> RecoverableRemoteTool::executeAsync(const QJsonObject &input)
{
    if (!m_calls || m_calls->isRetired() || !client())
        return McpRemoteTool::executeAsync(input);
    return m_calls->call(info().name, input);
}

}
