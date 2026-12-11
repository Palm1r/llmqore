// Copyright (C) 2026 Petr Mironychev
// SPDX-License-Identifier: MIT

#pragma once

#include <QFuture>
#include <QList>
#include <QObject>
#include <QString>

#include <LLMQore/LLMQore_global.h>
#include <LLMQore/McpTypes.hpp>

namespace LLMQore::Mcp {

class LLMQORE_EXPORT BaseResourceProvider : public QObject
{
    Q_OBJECT
public:
    explicit BaseResourceProvider(QObject *parent = nullptr);
    ~BaseResourceProvider() override = default;

    virtual QFuture<QList<ResourceInfo>> listResources() = 0;
    // Every entry the URI resolves to, in order. A provider the URI does not
    // belong to fails the future or returns an empty list; the server then
    // asks the next one. Every entry needs a uri: the server drops one
    // without it.
    virtual QFuture<QList<ResourceContents>> readResource(const QString &uri) = 0;

    virtual QFuture<QList<ResourceTemplate>> listResourceTemplates();

    virtual QFuture<CompletionResult> completeArgument(
        const QString &templateUri,
        const QString &placeholderName,
        const QString &partialValue,
        const QJsonObject &contextArguments);

    virtual bool supportsSubscription() const { return false; }
    virtual void subscribe(const QString & /*uri*/) {}
    virtual void unsubscribe(const QString & /*uri*/) {}

signals:
    void listChanged();
    void resourceUpdated(const QString &uri);
};

} // namespace LLMQore::Mcp
