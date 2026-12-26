// Copyright (C) 2026 Petr Mironychev
// SPDX-License-Identifier: MIT

#include "ToolHandler.hpp"
#include <LLMQore/FutureUtils.hpp>
#include <LLMQore/ToolExceptions.hpp>

#include <QFutureInterface>
#include <QThread>
#include <QTimer>

#include <LLMQore/Log.hpp>

namespace LLMQore {

namespace {
inline void assertOwningThread(const QObject *self)
{
    Q_ASSERT_X(self->thread() == QThread::currentThread(),
               "LLMQore::ToolHandler",
               "ToolHandler accessed from non-owning thread");
}
} // namespace

ToolHandler::ToolHandler(QObject *parent)
    : QObject(parent)
{}

QFuture<ToolResult> ToolHandler::executeToolAsync(
    const QString &requestId, const QString &toolId, BaseTool *tool, const QJsonObject &input)
{
    assertOwningThread(this);
    if (!tool) {
        QTimer::singleShot(0, this, [this, requestId, toolId]() {
            emit toolFailed(requestId, toolId, QStringLiteral("Tool is null"));
        });
        QFutureInterface<ToolResult> promise;
        return promise.future();
    }

    auto *execution = new ToolExecution();
    execution->requestId = requestId;
    execution->toolId = toolId;
    execution->toolName = tool->id();
    execution->watcher = new QFutureWatcher<ToolResult>(this);

    const ExecutionKey key{requestId, toolId};
    connect(execution->watcher, &QFutureWatcher<ToolResult>::finished, this, [this, key]() {
        onToolExecutionFinished(key);
    });

    qCDebug(llmToolsLog).noquote()
        << QString("Starting tool execution: %1 (ID: %2)").arg(tool->id(), toolId);

    m_activeExecutions.insert(key, execution);

    QJsonObject enrichedInput = input;
    if (!requestId.isEmpty()
        && !enrichedInput.contains(QStringLiteral("_request_id"))) {
        enrichedInput.insert(QStringLiteral("_request_id"), requestId);
    }

    auto future = detail::futureFrom(
        [tool, &enrichedInput]() { return tool->executeAsync(enrichedInput); });
    execution->watcher->setFuture(future);

    return future;
}

void ToolHandler::cleanupRequest(const QString &requestId)
{
    assertOwningThread(this);
    auto it = m_activeExecutions.begin();
    while (it != m_activeExecutions.end()) {
        if (it.value()->requestId == requestId) {
            auto *execution = it.value();
            qCDebug(llmToolsLog).noquote()
                << QString("Canceling tool %1 for request %2").arg(execution->toolName, requestId);

            if (execution->watcher) {
                execution->watcher->disconnect();
                execution->watcher->cancel();
                execution->watcher->deleteLater();
            }
            delete execution;
            it = m_activeExecutions.erase(it);
        } else {
            ++it;
        }
    }
}

void ToolHandler::onToolExecutionFinished(const ExecutionKey &key)
{
    assertOwningThread(this);
    if (!m_activeExecutions.contains(key)) {
        return;
    }

    auto *execution = m_activeExecutions.take(key);

    try {
        const ToolResult result = detail::futureResultOrRethrow(execution->watcher->future());
        if (result.isError) {
            QString errorText = result.asText();
            if (errorText.isEmpty())
                errorText = QStringLiteral("Tool reported an error");
            qCWarning(llmToolsLog).noquote()
                << QString("Tool %1 reported isError: %2")
                       .arg(execution->toolName, errorText);
            emit toolFailed(execution->requestId, execution->toolId, errorText);
        } else {
            qCDebug(llmToolsLog).noquote()
                << QString("Tool %1 completed (%2 content blocks)")
                       .arg(execution->toolName)
                       .arg(result.content.size());
            emit toolCompleted(execution->requestId, execution->toolId, result);
        }
    } catch (const ToolException &e) {
        QString error = e.message();
        if (error.isEmpty())
            error = QStringLiteral("Tool execution failed with empty error message");
        qCWarning(llmToolsLog).noquote()
            << QString("Tool %1 failed: %2").arg(execution->toolName, error);
        emit toolFailed(execution->requestId, execution->toolId, error);
    } catch (const std::exception &e) {
        QString error = QString::fromStdString(e.what());
        if (error.isEmpty())
            error = QStringLiteral("Unknown exception occurred");
        qCWarning(llmToolsLog).noquote()
            << QString("Tool %1 failed: %2").arg(execution->toolName, error);
        emit toolFailed(execution->requestId, execution->toolId, error);
    } catch (...) {
        const QString error = QStringLiteral("Unknown error occurred during tool execution");
        qCWarning(llmToolsLog).noquote()
            << QString("Tool %1 failed: %2").arg(execution->toolName, error);
        emit toolFailed(execution->requestId, execution->toolId, error);
    }

    execution->watcher->deleteLater();
    execution->watcher = nullptr;
    delete execution;
}

} // namespace LLMQore
