// Copyright (C) 2026 Petr Mironychev
// SPDX-License-Identifier: MIT

#include <LLMQore/ProtocolPeer.hpp>

#include <QLoggingCategory>

#include <LLMQore/Log.hpp>

namespace LLMQore::Rpc {

namespace {

constexpr const char *kPing = "ping";

} // namespace

struct ProtocolPeer::Session final : JsonRpcSession
{
    using JsonRpcSession::JsonRpcSession;

    quint64 handshakeGeneration = 0;
    QString handshakeId;
    bool transportErrorReported = false;
};

ProtocolPeer::ProtocolPeer(Transport *transport, QObject *parent)
    : QObject(parent)
    , m_transport(transport)
    , m_session(new Session(transport, this))
{
    if (m_transport) {
        connect(m_transport, &Transport::closed, this, [this]() {
            m_initialized = false;
            emit closed();
        });
        connect(m_transport, &Transport::errorOccurred, this, [this](const QString &reason) {
            m_session->transportErrorReported = true;
            emit errorOccurred(reason);
        });
    }

    m_session->setRequestHandler(
        QLatin1String(kPing), [](const QJsonObject &) -> QFuture<QJsonValue> {
            return LLMQore::readyFuture<QJsonValue>(QJsonObject{});
        });
}

ProtocolPeer::~ProtocolPeer() = default;

JsonRpcSession *ProtocolPeer::session() const
{
    return m_session;
}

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

QFuture<QJsonValue> ProtocolPeer::sendHandshake(
    quint64 generation,
    const QString &method,
    const QJsonObject &params,
    std::chrono::milliseconds timeout)
{
    const QPointer<ProtocolPeer> peer(this);
    m_session->handshakeGeneration = generation;
    m_session->transportErrorReported = false;
    const QString previous = std::exchange(m_session->handshakeId, {});
    if (!previous.isEmpty())
        m_session->cancelRequest(previous);

    if (peer && generation == m_session->m_connectionGeneration)
        open();
    if (!peer || generation != m_session->m_connectionGeneration)
        return LLMQore::failedFuture<QJsonValue>(TransportError(QStringLiteral("Transport closed")));

    auto request = m_session->sendRequestImpl(method, params, timeout, false);
    if (peer) {
        if (generation == m_session->m_connectionGeneration)
            m_session->handshakeId = std::move(request.requestId);
        else
            m_session->cancelRequest(request.requestId);
    }
    return request.future;
}

void ProtocolPeer::requireCurrentHandshake(quint64 generation)
{
    if (generation != m_session->handshakeGeneration)
        throw TransportError(QStringLiteral("Handshake superseded"));
    if (generation == m_session->m_connectionGeneration && m_transport && m_transport->isOpen())
        return;

    const QString message = QStringLiteral("Transport closed during handshake");
    if (!m_session->transportErrorReported)
        emit errorOccurred(message);
    throw TransportError(message);
}

QJsonValue ProtocolPeer::handshakeResult(
    quint64 generation, const QFuture<QJsonValue> &response)
{
    requireCurrentHandshake(generation);
    m_session->handshakeId.clear();
    try {
        return LLMQore::detail::futureResultOrRethrow(response);
    } catch (const TransportError &e) {
        if (!m_session->transportErrorReported)
            emit errorOccurred(e.message());
        throw;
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
    return requestWithId(method, params, timeout).future;
}

JsonRpcSession::CancellableRequest ProtocolPeer::requestWithId(
    const QString &method, const QJsonObject &params, std::chrono::milliseconds timeout)
{
    if (!m_initialized) {
        return {
            LLMQore::failedFuture<QJsonValue>(
                ProtocolError(QStringLiteral("Client not initialized"))),
            QString()};
    }
    return m_session->sendRequestImpl(method, params, timeout, false);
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
