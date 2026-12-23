// Copyright (C) 2026 Petr Mironychev
// SPDX-License-Identifier: MIT

#pragma once

#include <functional>
#include <memory>
#include <utility>

#include <QFuture>
#include <QJsonObject>
#include <QPromise>
#include <QString>

#include <LLMQore/BaseTool.hpp>
#include <LLMQore/ToolResult.hpp>

namespace LLMQoreTest {

class ControlledTool : public LLMQore::BaseTool
{
    Q_OBJECT
public:
    explicit ControlledTool(QString id, std::function<void()> insideExecute = {})
        : m_id(std::move(id))
        , m_insideExecute(std::move(insideExecute))
    {}

    QString id() const override { return m_id; }
    QString displayName() const override { return m_id; }
    QString description() const override { return QStringLiteral("Runs until the test ends it"); }
    QJsonObject parametersSchema() const override { return QJsonObject{{"type", "object"}}; }

    QFuture<LLMQore::ToolResult> executeAsync(const QJsonObject &) override
    {
        ++m_executions;
        m_promise = std::make_shared<QPromise<LLMQore::ToolResult>>();
        m_promise->start();
        m_running = m_promise->future();
        if (m_insideExecute)
            m_insideExecute();
        return m_running;
    }

    int executions() const { return m_executions; }
    bool isRunCancelled() const { return m_executions > 0 && m_running.isCanceled(); }

    void endRunWith(const QString &text)
    {
        m_promise->addResult(LLMQore::ToolResult::text(text));
        m_promise->finish();
    }

private:
    QString m_id;
    std::function<void()> m_insideExecute;
    std::shared_ptr<QPromise<LLMQore::ToolResult>> m_promise;
    QFuture<LLMQore::ToolResult> m_running;
    int m_executions = 0;
};

}
