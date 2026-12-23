// Copyright (C) 2026 Petr Mironychev
// SPDX-License-Identifier: MIT

#pragma once

#include <chrono>
#include <functional>
#include <type_traits>
#include <utility>

#include <QFuture>
#include <QJsonObject>
#include <QJsonValue>
#include <QObject>
#include <QPointer>
#include <QString>
#include <QStringList>

#include <LLMQore/FutureUtils.hpp>
#include <LLMQore/JsonRpcSession.hpp>
#include <LLMQore/LLMQore_global.h>
#include <LLMQore/RpcExceptions.hpp>
#include <LLMQore/RpcTransport.hpp>

QT_FORWARD_DECLARE_CLASS(QLoggingCategory)

namespace LLMQore::Rpc {

class LLMQORE_EXPORT ProtocolPeer : public QObject
{
    Q_OBJECT

public:
    explicit ProtocolPeer(Transport *transport, QObject *parent = nullptr);
    ~ProtocolPeer() override;

    Transport *transport() const { return m_transport.data(); }
    JsonRpcSession *session() const;

    bool isInitialized() const { return m_initialized; }

    void open();
    void close();

    QFuture<QJsonValue> handshake(
        const QString &method,
        const QJsonObject &params,
        std::chrono::milliseconds timeout);

    template<typename Result, typename Decode, typename Ready>
    QFuture<Result> handshakeAs(
        const QString &method,
        const QJsonObject &params,
        std::chrono::milliseconds timeout,
        Decode decode,
        Ready ready);

    QFuture<QJsonValue> request(
        const QString &method,
        const QJsonObject &params = {},
        std::chrono::milliseconds timeout = std::chrono::seconds(30));

    JsonRpcSession::CancellableRequest requestWithId(
        const QString &method, const QJsonObject &params, std::chrono::milliseconds timeout);

    QFuture<QJsonValue> requestUngated(
        const QString &method,
        const QJsonObject &params = {},
        std::chrono::milliseconds timeout = std::chrono::seconds(30));

    void notify(const QString &method, const QJsonObject &params = {});

    template<typename Available, typename Call>
    void bindRequest(
        const QString &method, const QString &capability, Available available, Call call);

    void bindNotification(
        const QString &method, std::function<void(const QJsonObject &)> handler);

    void warnOnUnknownVersion(
        const QString &negotiated, const QStringList &known, const QLoggingCategory &log);

    void requireKnownVersion(const QString &negotiated, const QStringList &known);

signals:
    void errorOccurred(const QString &error);
    void closed();

private:
    struct Session;

    QFuture<QJsonValue> sendHandshake(
        quint64 generation,
        const QString &method,
        const QJsonObject &params,
        std::chrono::milliseconds timeout);
    void requireCurrentHandshake(quint64 generation);
    QJsonValue handshakeResult(quint64 generation, const QFuture<QJsonValue> &response);

    template<typename T>
    QFuture<QJsonValue> asJsonFuture(QFuture<T> future);

    QPointer<Transport> m_transport;
    Session *m_session = nullptr;
    bool m_initialized = false;
};

template<typename Result, typename Decode, typename Ready>
QFuture<Result> ProtocolPeer::handshakeAs(
    const QString &method,
    const QJsonObject &params,
    std::chrono::milliseconds timeout,
    Decode decode,
    Ready ready)
{
    if (!m_transport)
        return LLMQore::failedFuture<Result>(TransportError(QStringLiteral("No transport")));
    const QPointer<ProtocolPeer> peer(this);
    m_initialized = false;
    const auto generation = session()->resetConnection();
    const auto response = sendHandshake(generation, method, params, timeout);

    return LLMQore::compat(response).onFinished(
        nullptr,
        [peer, generation, decode = std::move(decode), ready = std::move(ready)](
            const QFuture<QJsonValue> &finished) {
            if (!peer)
                throw TransportError(QStringLiteral("Peer destroyed during handshake"));
            Result result = decode(peer->handshakeResult(generation, finished));
            if (!peer)
                throw TransportError(QStringLiteral("Peer destroyed during handshake"));
            peer->requireCurrentHandshake(generation);
            peer->m_initialized = true;
            ready(result);
            return result;
        });
}

template<typename T>
QFuture<QJsonValue> ProtocolPeer::asJsonFuture(QFuture<T> future)
{
    if constexpr (std::is_same_v<T, QJsonValue>) {
        return future;
    } else if constexpr (std::is_void_v<T>) {
        return LLMQore::compat(future).then(this, []() { return QJsonValue(QJsonObject{}); });
    } else {
        return LLMQore::compat(future).then(
            this, [](const T &result) { return QJsonValue(result.toJson()); });
    }
}

template<typename Available, typename Call>
void ProtocolPeer::bindRequest(
    const QString &method, const QString &capability, Available available, Call call)
{
    session()->setRequestHandler(
        method,
        [this, capability, available, call](const QJsonObject &params) -> QFuture<QJsonValue> {
            if (!available()) {
                return LLMQore::failedFuture<QJsonValue>(RemoteError(
                    ErrorCode::MethodNotFound,
                    QStringLiteral("%1 not supported").arg(capability)));
            }
            return asJsonFuture(call(params));
        });
}

} // namespace LLMQore::Rpc
