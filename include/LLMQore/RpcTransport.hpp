// Copyright (C) 2026 Petr Mironychev
// SPDX-License-Identifier: MIT

#pragma once

#include <QJsonObject>
#include <QObject>
#include <QString>

#include <LLMQore/LLMQore_global.h>

namespace LLMQore::Rpc {

class LLMQORE_EXPORT Transport : public QObject
{
    Q_OBJECT
public:
    explicit Transport(QObject *parent = nullptr);
    ~Transport() override = default;

    virtual void start() = 0;
    virtual void stop() = 0;
    virtual bool isOpen() const = 0;
    virtual void send(const QJsonObject &message) = 0;
    virtual void abandon(const QString &requestId);

signals:
    void messageReceived(const QJsonObject &message);
    void errorOccurred(const QString &reason);
    void sendFailed(const QJsonObject &message, const QString &reason);
    void closed();
    void sessionEnded();

protected:
    enum class ResponseRouting : quint8 { BySession, ByTransport };
    Transport(ResponseRouting, QObject *parent);
    void deliverToSession(const QJsonObject &message, const QJsonValue &requestId);
    void deliverMessage(const QJsonObject &message, const QJsonValue &requestId);
    Q_SIGNAL void sessionRequestAbandoned(const QString &requestId);
    Q_SIGNAL void incomingRequestExpired(const QJsonValue &requestId);

private:
    friend class JsonRpcSession;
    Q_SIGNAL void sessionMessageReceived(const QJsonObject &message);
    Q_SIGNAL void sessionEnding();
};

} // namespace LLMQore::Rpc
