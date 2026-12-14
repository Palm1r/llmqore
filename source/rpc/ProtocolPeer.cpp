// Copyright (C) 2026 Petr Mironychev
// SPDX-License-Identifier: MIT

#include <LLMQore/ProtocolPeer.hpp>

#include <QLoggingCategory>

#include <LLMQore/Log.hpp>

namespace LLMQore::Rpc {

namespace {

constexpr const char *kPing = "ping";

} // namespace

ProtocolPeer::ProtocolPeer(Transport *transport, QObject *parent)
    : QObject(parent)
    , m_transport(transport)
    , m_session(new JsonRpcSession(transport, this))
{
    if (m_transport) {
        connect(m_transport, &Transport::closed, this, [this]() {
            m_initialized = false;
            emit closed();
        });
        connect(m_transport, &Transport::errorOccurred, this, &ProtocolPeer::errorOccurred);
    }

    m_session->setRequestHandler(
        QLatin1String(kPing), [](const QJsonObject &) -> QFuture<QJsonValue> {
            return LLMQore::readyFuture<QJsonValue>(QJsonObject{});
        });
}

ProtocolPeer::~ProtocolPeer() = default;

void ProtocolPeer::open()
{
    if (m_transport && !m_transport->isOpen())
        m_transport->start();
}

void ProtocolPeer::close()
{
    if (m_transport && m_transport->isOpen())
        m_transport->stop();
}

QFuture<QJsonValue> ProtocolPeer::handshake(
    const QString &method, const QJsonObject &params, std::chrono::milliseconds timeout)
{
    return handshakeAs<QJsonValue>(
        method,
        params,
        timeout,
        [](const QJsonValue &result) { return result; },
        [](const QJsonValue &) {});
}

QJsonValue ProtocolPeer::handshakeResult(
    quint64 generation, const QFuture<QJsonValue> &response)
{
    if (generation != m_session->m_connectionGeneration)
        throw TransportError(QStringLiteral("Connection closed or handshake superseded"));

    try {
        const QJsonValue result = LLMQore::detail::futureResultOrRethrow(response);
        if (!m_transport || !m_transport->isOpen())
            throw TransportError(QStringLiteral("Transport closed during handshake"));
        return result;
    } catch (const JsonRpcException &e) {
        emit errorOccurred(e.message());
        throw;
    } catch (const std::exception &e) {
        const QString message = QString::fromUtf8(e.what());
        emit errorOccurred(message);
        throw JsonRpcException(message);
    }
}

QFuture<QJsonValue> ProtocolPeer::request(
    const QString &method, const QJsonObject &params, std::chrono::milliseconds timeout)
{
    if (!m_initialized) {
        return LLMQore::failedFuture<QJsonValue>(
            ProtocolError(QStringLiteral("Client not initialized")));
    }
    return m_session->sendRequest(method, params, timeout);
}

QFuture<QJsonValue> ProtocolPeer::requestUngated(
    const QString &method, const QJsonObject &params, std::chrono::milliseconds timeout)
{
    if (!m_transport || !m_transport->isOpen()) {
        return LLMQore::failedFuture<QJsonValue>(
            TransportError(QStringLiteral("Transport is not open")));
    }
    return m_session->sendRequest(method, params, timeout);
}

void ProtocolPeer::notify(const QString &method, const QJsonObject &params)
{
    m_session->sendNotification(method, params);
}

void ProtocolPeer::bindNotification(
    const QString &method, std::function<void(const QJsonObject &)> handler)
{
    m_session->setNotificationHandler(method, std::move(handler));
}

void ProtocolPeer::warnOnUnknownVersion(
    const QString &negotiated, const QStringList &known, const QLoggingCategory &log)
{
    if (known.contains(negotiated))
        return;

    qCWarning(log).noquote()
        << QString("Unexpected protocol version from peer: %1 (known: %2)")
               .arg(negotiated, known.join(QLatin1String(", ")));
}

void ProtocolPeer::requireKnownVersion(const QString &negotiated, const QStringList &known)
{
    if (known.contains(negotiated))
        return;

    const QString message = QString("Unsupported protocol version from peer: %1 (supported: %2)")
                                .arg(negotiated, known.join(QLatin1String(", ")));
    const QPointer<ProtocolPeer> alive(this);
    m_initialized = false;
    close();
    if (alive)
        emit errorOccurred(message);
    throw ProtocolError(message);
}

} // namespace LLMQore::Rpc
