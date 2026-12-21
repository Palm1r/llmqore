// Copyright (C) 2026 Petr Mironychev
// SPDX-License-Identifier: MIT

#include <LLMQore/RpcTransport.hpp>

#include <QPointer>

namespace LLMQore::Rpc {

Transport::Transport(QObject *parent)
    : Transport(ResponseRouting::BySession, parent)
{}

Transport::Transport(ResponseRouting routing, QObject *parent)
    : QObject(parent)
{
    if (routing == ResponseRouting::BySession) {
        connect(this, &Transport::messageReceived, this, &Transport::sessionMessageReceived);
        connect(this, &Transport::sessionRequestAbandoned, this, &Transport::abandon);
    }
    connect(this, &Transport::sessionEnded, this, &Transport::sessionEnding);
}

void Transport::deliverToSession(const QJsonObject &message, const QJsonValue &requestId)
{
    if (!requestId.isDouble())
        emit sessionMessageReceived(message);
}

void Transport::deliverMessage(const QJsonObject &message, const QJsonValue &requestId)
{
    const QPointer<Transport> alive(this);
    deliverToSession(message, requestId);
    if (alive)
        emit messageReceived(message);
}

void Transport::abandon(const QString &requestId)
{
    Q_UNUSED(requestId)
}

} // namespace LLMQore::Rpc
