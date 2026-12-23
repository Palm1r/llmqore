// Copyright (C) 2026 Petr Mironychev
// SPDX-License-Identifier: MIT

#pragma once

#include <chrono>
#include <functional>
#include <memory>

#include <QFuture>
#include <QJsonObject>
#include <QJsonValue>
#include <QList>
#include <QObject>
#include <QPointer>
#include <QString>

#include <LLMQore/LLMQore_global.h>
#include <LLMQore/McpRemoteTool.hpp>
#include <LLMQore/ToolResult.hpp>

namespace LLMQore::Mcp {

class McpClient;

class LLMQORE_EXPORT McpToolCallRecovery : public QObject
{
    Q_OBJECT
public:
    using IsBound = std::function<bool(const QString &toolName)>;

    McpToolCallRecovery(
        McpClient *client, std::chrono::milliseconds budget, QObject *parent = nullptr);
    ~McpToolCallRecovery() override;

    QFuture<LLMQore::ToolResult> call(const QString &toolName, const QJsonObject &arguments);
    void retryWaiting(QObject *connection, const IsBound &isBound);
    void endWaiting(const QString &reason);
    void endOutdated(const QString &reason);
    void retire(const QString &reason);
    bool isRetired() const { return m_retired; }

private:
    struct Call;
    using CallPtr = std::shared_ptr<Call>;

    void send(const CallPtr &call);
    void onRejected(const QString &requestId);
    void onAttemptFinished(
        const CallPtr &call, const QString &requestId, const QFuture<QJsonValue> &attempt);
    void onCallerCancelled(const CallPtr &call);
    void endCalls(
        const QString &reason, const std::function<bool(const Call &call)> &isConcerned);
    void finish(const CallPtr &call, const LLMQore::ToolResult &result);
    bool isConnected() const;
    bool isOutdated(const Call &call) const;
    quint64 toolListChanges() const;

    QPointer<McpClient> m_client;
    std::chrono::milliseconds m_budget;
    QList<CallPtr> m_calls;
    bool m_retired = false;
};

class RecoverableRemoteTool final : public McpRemoteTool
{
    Q_OBJECT
public:
    RecoverableRemoteTool(
        McpToolCallRecovery *calls, McpClient *client, const QString &serverName, ToolInfo info);

    QFuture<LLMQore::ToolResult> executeAsync(const QJsonObject &input) override;

private:
    QPointer<McpToolCallRecovery> m_calls;
};

}
