// Copyright (C) 2026 Petr Mironychev
// SPDX-License-Identifier: MIT

#pragma once

#include <chrono>
#include <functional>
#include <memory>

#include <QAtomicInteger>
#include <QFuture>
#include <QHash>
#include <QJsonObject>
#include <QJsonValue>
#include <QObject>
#include <QPointer>
#include <QPromise>
#include <QString>

#include <LLMQore/LLMQore_global.h>
#include <LLMQore/RpcTransport.hpp>

QT_FORWARD_DECLARE_CLASS(QTimer)

namespace LLMQore::Rpc {

namespace Method {
inline constexpr const char *Cancelled = "notifications/cancelled";
inline constexpr const char *Progress  = "notifications/progress";
} // namespace Method

enum class MessageKind { Request, Notification, Response, Invalid };

[[nodiscard]] LLMQORE_EXPORT MessageKind classify(const QJsonObject &message);

[[nodiscard]] LLMQORE_EXPORT QString idToString(const QJsonValue &id);

class LLMQORE_EXPORT JsonRpcSession : public QObject
{
    Q_OBJECT
public:
    explicit JsonRpcSession(Transport *transport, QObject *parent = nullptr);
    ~JsonRpcSession() override;

    QFuture<QJsonValue> sendRequest(
        const QString &method,
        const QJsonObject &params = {},
        std::chrono::milliseconds timeout = std::chrono::seconds(30));

    struct CancellableRequest
    {
        QFuture<QJsonValue> future;
        QString requestId;
    };
    CancellableRequest sendCancellableRequest(
        const QString &method,
        const QJsonObject &params = {},
        std::chrono::milliseconds timeout = std::chrono::seconds(30));

    void cancelRequest(const QString &id, const QString &reason = {});

    void sendNotification(const QString &method, const QJsonObject &params = {});

    using RequestHandler = std::function<QFuture<QJsonValue>(const QJsonObject &params)>;
    using NotifyHandler = std::function<void(const QJsonObject &params)>;

    void setRequestHandler(const QString &method, RequestHandler handler);
    void setNotificationHandler(const QString &method, NotifyHandler handler);

    using ProgressHandler
        = std::function<void(double progress, double total, const QString &message)>;
    void setProgressHandler(const QString &progressToken, ProgressHandler handler);
    void clearProgressHandler(const QString &progressToken);

    void sendProgress(
        const QString &progressToken,
        double progress,
        double total = 0.0,
        const QString &message = {});

    QString currentProgressToken() const noexcept { return m_currentProgressToken; }

    bool isRequestCancelled(const QString &requestId) const;
    bool isIncomingRequestCancelled(const QJsonValue &requestId) const;

    Transport *transport() const noexcept { return m_transport; }

    void abortPending(const QString &reason);

signals:
    void notificationReceived(const QString &method, const QJsonObject &params);
    void protocolError(const QString &reason);
    void incomingRequest(const QString &method);
    void progressReceived(
        const QString &progressToken, double progress, double total, const QString &message);
    void sessionEnding(QPrivateSignal);

private slots:
    void onMessageReceived(const QJsonObject &message);
    void onSendFailed(const QJsonObject &message, const QString &reason);
    void onTransportClosed();

private:
    friend class ProtocolPeer;

    quint64 resetConnection();
    QString allocateId();

    CancellableRequest sendRequestImpl(
        const QString &method,
        const QJsonObject &params,
        std::chrono::milliseconds timeout,
        bool trackProgressToken);

    void abandonRequest(const QString &id, const QString &method, const QString &reason);
    void abortPendingImpl(const QString &reason, bool endingSession);

    void dispatchRequest(const QJsonObject &message);
    void dispatchResponse(const QJsonObject &message);
    void dispatchNotification(const QJsonObject &message);

    void sendResponse(const QJsonValue &id, const QJsonValue &result);
    void sendError(const QJsonValue &id, int code, const QString &message, const QJsonValue &data = QJsonValue());

    struct Pending
    {
        std::shared_ptr<QPromise<QJsonValue>> promise;
        QTimer *timer = nullptr;
        QString progressToken;
        QString method;
    };

    QPointer<Transport> m_transport;
    QAtomicInteger<quint64> m_nextId{1};
    QHash<QString, Pending> m_pending;
    QHash<QString, RequestHandler> m_requestHandlers;
    QHash<QString, NotifyHandler> m_notifyHandlers;
    QHash<QString, ProgressHandler> m_progressHandlers;

    struct IncomingRequest
    {
        QJsonValue progressToken;
        QString progressHandle;
        bool cancelled = false;
    };
    QHash<QJsonValue, std::shared_ptr<IncomingRequest>> m_incoming;
    quint64 m_connectionGeneration = 0;
    QString m_currentProgressToken;
};

} // namespace LLMQore::Rpc
