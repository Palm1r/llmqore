// Copyright (C) 2026 Petr Mironychev
// SPDX-License-Identifier: MIT

#include <LLMQore/McpHttpServerTransport.hpp>

#include <LLMQore/HttpRequestParser.hpp>
#include <LLMQore/JsonRpcSession.hpp>
#include <LLMQore/Log.hpp>
#include <LLMQore/McpTypes.hpp>
#include <LLMQore/RpcExceptions.hpp>
#include <LLMQore/SSEParser.hpp>

#include <algorithm>
#include <optional>
#include <utility>

#include <QAbstractEventDispatcher>
#include <QAbstractSocket>
#include <QHash>
#include <QHostAddress>
#include <QJsonDocument>
#include <QJsonObject>
#include <QList>
#include <QPointer>
#include <QRandomGenerator>
#include <QSet>
#include <QTcpServer>
#include <QTcpSocket>
#include <QThread>
#include <QTimer>
#include <QUrl>
#include <QUuid>

namespace LLMQore::Mcp {

namespace {

struct RequestDispatch
{
    QJsonValue requestId;
    quint64 arrival = 0;
    int loopLevel = 0;
};

struct PendingRequestEntry
{
    QPointer<QTcpSocket> socket;
    QTimer *timeoutTimer = nullptr;
    QByteArray allowedOrigin;
    QJsonValue progressToken;
    quint64 arrival = 0;
    bool streaming = false;
    bool chunked = false;

    QByteArray encodeEvents(const QByteArray &events) const
    {
        if (!chunked || events.isEmpty())
            return events;
        return QByteArray::number(events.size(), 16) + "\r\n" + events + "\r\n";
    }

    void finishStream(const QByteArray &events = {}) const
    {
        QByteArray out = encodeEvents(events);
        if (chunked)
            out.append("0\r\n\r\n");
        if (!out.isEmpty()) {
            socket->write(out);
            socket->flush();
        }
    }
};

struct UnansweredServerRequest
{
    QJsonObject message;
    quint64 carrier = 0;
    QSet<quint64> possibleOwners;

    void addOwner(const PendingRequestEntry &entry)
    {
        possibleOwners.insert(entry.arrival);
        entry.timeoutTimer->stop();
    }
};

QByteArray sseEventForMessage(const QJsonObject &msg)
{
    return SSEParser::format(QJsonDocument(msg).toJson(QJsonDocument::Compact));
}

bool hasHeader(const HttpRequest &req, QByteArrayView name)
{
    for (auto it = req.headers.constBegin(); it != req.headers.constEnd(); ++it) {
        if (QByteArrayView(it.key()).compare(name, Qt::CaseInsensitive) == 0)
            return true;
    }
    return false;
}

bool isLoopbackOrigin(const QByteArray &origin)
{
    const QUrl url(QString::fromUtf8(origin), QUrl::StrictMode);
    if (!url.isValid() || !url.userInfo().isEmpty() || !url.path().isEmpty() || url.hasQuery()
        || url.hasFragment())
        return false;
    if (url.scheme() != QLatin1String("http") && url.scheme() != QLatin1String("https"))
        return false;
    const QString host = url.host();
    return host == QLatin1String("localhost") || QHostAddress(host).isLoopback();
}

} // namespace

struct McpHttpServerTransport::Impl
{
    McpHttpServerTransport *q = nullptr;
    HttpServerConfig config;
    QTcpServer *server = nullptr;
    bool open = false;
    QString sessionId;
    quint64 sessionGeneration = 0;
    QSet<QString> endedSessions;

    QHash<QTcpSocket *, std::optional<HttpRequestParser>> connections;

    QHash<QJsonValue, PendingRequestEntry> pendingByRequestId;
    quint64 arrivals = 0;
    RequestDispatch dispatch;
    QHash<QJsonValue, UnansweredServerRequest> unansweredServerRequests;

    QList<QJsonObject> queuedServerMessages;

    using HeaderList = QList<QPair<QByteArray, QByteArray>>;
    static QPair<QByteArray, QByteArray> h(const char *k, const char *v)
    {
        return {QByteArray(k), QByteArray(v)};
    }

    void onNewConnection()
    {
        while (QTcpSocket *client = server->nextPendingConnection()) {
            HttpRequestParser parser;
            parser.setMaxHeaderBytes(config.maxHeaderBytes);
            parser.setMaxBodyBytes(config.maxBodyBytes);
            connections.insert(client, std::move(parser));
            QObject::connect(
                client,
                &QTcpSocket::readyRead,
                q,
                [this, socket = QPointer<QTcpSocket>(client)]() {
                    if (socket)
                        onReadyRead(socket);
                },
                Qt::QueuedConnection);
            QObject::connect(client, &QTcpSocket::disconnected, q, [this, client]() {
                onDisconnected(client);
            });
        }
    }

    static void disposeSocket(QTcpSocket *client)
    {
        client->setParent(nullptr);
        client->deleteLater();
    }

    void onDisconnected(QTcpSocket *client)
    {
        connections.remove(client);
        QList<QJsonObject> unanswerable;
        for (auto it = pendingByRequestId.begin(); it != pendingByRequestId.end();) {
            if (it.value().socket.isNull() || it.value().socket.data() == client) {
                discardTimer(it.value());
                unanswerable += takeServerRequestsOf(it.value().arrival);
                emit q->incomingRequestExpired(it.key());
                it = pendingByRequestId.erase(it);
            } else {
                ++it;
            }
        }
        disposeSocket(client);
        failServerRequests(
            unanswerable, QStringLiteral("The client dropped the call this request belongs to"));
    }

    static void discardTimer(PendingRequestEntry &entry)
    {
        if (QTimer *timer = std::exchange(entry.timeoutTimer, nullptr)) {
            timer->stop();
            timer->deleteLater();
        }
    }

    QList<QJsonObject> takeServerRequestsOf(quint64 arrival)
    {
        QList<QJsonObject> taken;
        for (auto it = unansweredServerRequests.begin(); it != unansweredServerRequests.end();) {
            auto &owners = it.value().possibleOwners;
            if (owners.remove(arrival) && owners.isEmpty()) {
                taken.append(it.value().message);
                it = unansweredServerRequests.erase(it);
            } else {
                ++it;
            }
        }
        return taken;
    }

    void failServerRequests(const QList<QJsonObject> &messages, const QString &reason)
    {
        const QPointer<McpHttpServerTransport> alive(q);
        for (const QJsonObject &message : messages) {
            if (!alive)
                return;
            emit q->sendFailed(message, reason);
        }
    }

    qsizetype queuedRequestIndex(const QJsonValue &id) const
    {
        for (qsizetype i = 0; i < queuedServerMessages.size(); ++i) {
            const auto &item = queuedServerMessages.at(i);
            if (item.value("id") == id && Rpc::classify(item) == Rpc::MessageKind::Request)
                return i;
        }
        return -1;
    }

    bool removeQueuedRequest(const QJsonValue &id)
    {
        const auto index = queuedRequestIndex(id);
        if (index < 0)
            return false;
        queuedServerMessages.removeAt(index);
        return true;
    }

    QJsonValue settleServerRequest(const QJsonValue &serverRequestId)
    {
        const auto settled = unansweredServerRequests.take(serverRequestId);
        if (!settled.carrier)
            return {};
        QJsonValue carrier;
        for (auto it = pendingByRequestId.cbegin(); it != pendingByRequestId.cend(); ++it) {
            const auto &entry = it.value();
            if (entry.arrival == settled.carrier)
                carrier = it.key();
            if (settled.possibleOwners.contains(entry.arrival)
                && !isWaitingForTheClient(entry.arrival))
                entry.timeoutTimer->start();
        }
        return carrier;
    }

    bool isWaitingForTheClient(quint64 arrival) const
    {
        return std::any_of(
            unansweredServerRequests.cbegin(),
            unansweredServerRequests.cend(),
            [arrival](const UnansweredServerRequest &request) {
                return request.possibleOwners.contains(arrival);
            });
    }

    void onResponseTimeout(const QJsonValue &requestId)
    {
        const auto it = pendingByRequestId.find(requestId);
        if (it == pendingByRequestId.end())
            return;

        PendingRequestEntry entry = it.value();
        pendingByRequestId.erase(it);
        discardTimer(entry);
        emit q->incomingRequestExpired(requestId);
        qCWarning(llmMcpLog).noquote()
            << QString("Pending JSON-RPC request id=%1 timed out, closing socket")
                   .arg(Rpc::idToString(requestId));

        QTcpSocket *client = entry.socket.data();
        if (!client || client->state() != QAbstractSocket::ConnectedState)
            return;
        if (entry.streaming) {
            const QJsonObject error{
                {"code", Rpc::ErrorCode::InternalError},
                {"message", QStringLiteral("Request timed out")},
            };
            entry.finishStream(sseEventForMessage(
                QJsonObject{{"jsonrpc", "2.0"}, {"id", requestId}, {"error", error}}));
        } else {
            writeStatus(
                client,
                504,
                "Gateway Timeout",
                HeaderList{h("Content-Length", "0"), h("Connection", "close")});
        }
        client->disconnectFromHost();
    }

    static bool isOpen(const PendingRequestEntry &entry)
    {
        return entry.socket && entry.socket->state() == QAbstractSocket::ConnectedState;
    }

    QJsonValue openRequestWithProgressToken(const QJsonValue &token) const
    {
        if (!token.isString() && !token.isDouble())
            return {};
        for (auto it = pendingByRequestId.cbegin(); it != pendingByRequestId.cend(); ++it) {
            if (it.value().progressToken == token && isOpen(it.value()))
                return it.key();
        }
        return {};
    }

    QJsonValue oldestOpenRequest() const
    {
        auto oldest = pendingByRequestId.cend();
        for (auto it = pendingByRequestId.cbegin(); it != pendingByRequestId.cend(); ++it) {
            if (isOpen(it.value())
                && (oldest == pendingByRequestId.cend()
                    || it.value().arrival < oldest.value().arrival))
                oldest = it;
        }
        return oldest == pendingByRequestId.cend() ? QJsonValue() : oldest.key();
    }

    QJsonValue openRequestOr(const QJsonValue &preferred, const QJsonValue &fallback) const
    {
        const auto it = pendingByRequestId.constFind(preferred);
        return it != pendingByRequestId.cend() && isOpen(it.value()) ? preferred : fallback;
    }

    QJsonValue currentRequestId() const
    {
        if (!dispatch.arrival || dispatch.loopLevel != QThread::currentThread()->loopLevel())
            return {};
        const auto it = pendingByRequestId.constFind(dispatch.requestId);
        if (it == pendingByRequestId.cend() || it->arrival != dispatch.arrival || !isOpen(*it))
            return {};
        return dispatch.requestId;
    }

    void sendServerMessage(const QJsonObject &message)
    {
        switch (Rpc::classify(message)) {
        case Rpc::MessageKind::Request:
            sendServerRequest(message);
            return;
        case Rpc::MessageKind::Notification:
            sendServerNotification(message);
            return;
        case Rpc::MessageKind::Response:
        case Rpc::MessageKind::Invalid:
            enqueue(message);
            return;
        }
    }

    void sendServerRequest(const QJsonObject &message)
    {
        const QJsonValue id = message.value("id");
        if (unansweredServerRequests.contains(id) || queuedRequestIndex(id) >= 0) {
            qCWarning(llmMcpLog) << "Dropping duplicate server request with id" << id;
            return;
        }
        const QJsonValue origin = currentRequestId();
        const QJsonValue carrier = origin.isNull() ? oldestOpenRequest() : origin;
        if (carrier.isNull()) {
            enqueue(message);
            return;
        }
        const auto stream = pendingByRequestId.constFind(carrier);
        UnansweredServerRequest request{message, stream->arrival, {}};
        if (!origin.isNull()) {
            request.addOwner(stream.value());
        } else {
            for (const auto &entry : std::as_const(pendingByRequestId)) {
                if (isOpen(entry))
                    request.addOwner(entry);
            }
        }
        unansweredServerRequests.insert(id, std::move(request));
        streamOnResponseTo(carrier, message);
    }

    void sendServerNotification(const QJsonObject &message)
    {
        const QString method = message.value("method").toString();
        const QJsonObject params = message.value("params").toObject();

        QJsonValue carrier;
        if (method == QLatin1String(Rpc::Method::Progress)) {
            carrier = openRequestWithProgressToken(params.value("progressToken"));
            if (carrier.isNull()) {
                qCDebug(llmMcpLog).noquote() << "Dropping progress of a request that is not open";
                return;
            }
        } else if (method == QLatin1String(Rpc::Method::Cancelled)) {
            const QJsonValue requestId = params.value("requestId");
            if (removeQueuedRequest(requestId))
                return;
            const QJsonValue previousCarrier = settleServerRequest(requestId);
            carrier = openRequestOr(previousCarrier, oldestOpenRequest());
        } else {
            carrier = currentRequestId();
            if (carrier.isNull())
                carrier = oldestOpenRequest();
        }

        if (carrier.isNull())
            enqueue(message);
        else
            streamOnResponseTo(carrier, message);
    }

    void enqueue(const QJsonObject &message)
    {
        queuedServerMessages.append(message);
        const int cap = config.maxQueuedServerMessages;
        if (cap > 0 && queuedServerMessages.size() > cap) {
            const QJsonObject dropped = queuedServerMessages.takeFirst();
            const QString reason = QStringLiteral(
                "Queued server-initiated message dropped: queue is full");
            qCWarning(llmMcpLog).noquote() << reason;
            if (Rpc::classify(dropped) == Rpc::MessageKind::Request)
                emit q->sendFailed(dropped, reason);
            return;
        }
        qCDebug(llmMcpLog).noquote()
            << QString("Queued server-initiated message; %1 pending for next flush")
                   .arg(queuedServerMessages.size());
    }

    void streamOnResponseTo(const QJsonValue &requestId, const QJsonObject &message)
    {
        PendingRequestEntry &entry = pendingByRequestId[requestId];
        QTcpSocket *client = entry.socket.data();
        QByteArray out;
        if (!std::exchange(entry.streaming, true)) {
            HeaderList headers = standardResponseHeaders(entry.allowedOrigin);
            headers.append(h("Content-Type", "text/event-stream"));
            if (entry.chunked)
                headers.append(h("Transfer-Encoding", "chunked"));
            out = responseHead(200, "OK", headers);
        }
        const QByteArray events = takeQueuedEvents(entry.arrival) + sseEventForMessage(message);
        out.append(entry.encodeEvents(events));
        client->write(out);
        client->flush();
    }

    QByteArray takeQueuedEvents(quint64 carrier = 0)
    {
        QByteArray events;
        for (const QJsonObject &message : std::as_const(queuedServerMessages)) {
            events.append(sseEventForMessage(message));
            if (Rpc::classify(message) == Rpc::MessageKind::Request)
                unansweredServerRequests.insert(message.value("id"), {message, carrier, {}});
        }
        queuedServerMessages.clear();
        return events;
    }

    void deliver(const QJsonObject &message, RequestDispatch current = {})
    {
        const QPointer<McpHttpServerTransport> alive(q);
        const auto generation = sessionGeneration;
        QJsonValue matchedId;
        if (Rpc::classify(message) == Rpc::MessageKind::Response) {
            const QJsonValue id = message.value("id");
            matchedId = id;
            if (id.isDouble() && !unansweredServerRequests.contains(id)) {
                const QString compatible = Rpc::idToString(id);
                if (!compatible.isEmpty() && unansweredServerRequests.contains(compatible))
                    matchedId = compatible;
            }
            settleServerRequest(matchedId);
        }
        current.loopLevel = QThread::currentThread()->loopLevel();
        const auto outer = std::exchange(dispatch, std::move(current));
        QMetaObject::Connection wakeup;
        if (dispatch.arrival) {
            wakeup = QObject::connect(
                QAbstractEventDispatcher::instance(), &QAbstractEventDispatcher::awake, q, [this]() {
                    if (dispatch.loopLevel == QThread::currentThread()->loopLevel())
                        dispatch = {};
                });
        }
        q->deliverToSession(message, matchedId);
        if (alive && sessionGeneration == generation)
            emit q->messageReceived(message);
        QObject::disconnect(wakeup);
        if (alive && sessionGeneration == generation)
            dispatch = outer;
    }

    void respondWithStatus(QTcpSocket *client, int status, const QByteArray &reason)
    {
        writeStatus(
            client, status, reason, HeaderList{h("Content-Length", "0"), h("Connection", "close")});
        client->disconnectFromHost();
    }

    void onReadyRead(QTcpSocket *client)
    {
        auto it = connections.find(client);
        if (it == connections.end())
            return;

        const QByteArray bytes = client->readAll();
        auto &parser = it.value();
        if (!parser)
            return;
        parser->feed(bytes);
        switch (parser->parseNext()) {
        case HttpRequestParser::Status::NeedMoreData:
            return;

        case HttpRequestParser::Status::Complete: {
            const HttpRequest req = parser->takeRequest();
            parser.reset();
            processRequest(client, req);
            return;
        }

        case HttpRequestParser::Status::HeaderOverflow:
            qCWarning(llmMcpLog).noquote()
                << QString("Rejecting request: header block exceeds %1 bytes")
                       .arg(config.maxHeaderBytes);
            respondWithStatus(client, 431, "Request Header Fields Too Large");
            return;

        case HttpRequestParser::Status::BodyTooLarge:
            qCWarning(llmMcpLog).noquote()
                << QString("Rejecting request: body exceeds %1 bytes").arg(config.maxBodyBytes);
            respondWithStatus(client, 413, "Payload Too Large");
            return;

        case HttpRequestParser::Status::InvalidContentLength:
            qCWarning(llmMcpLog).noquote() << "Rejecting request: invalid Content-Length";
            respondWithStatus(client, 400, "Bad Request");
            return;

        case HttpRequestParser::Status::InvalidRequestLine:
            qCWarning(llmMcpLog).noquote() << "Rejecting request: malformed request line";
            respondWithStatus(client, 400, "Bad Request");
            return;
        }
    }

    void processRequest(QTcpSocket *client, const HttpRequest &req)
    {
        if (req.method != "POST" && req.method != "DELETE") {
            writeStatus(
                client,
                405,
                "Method Not Allowed",
                HeaderList{
                    h("Allow", "POST, DELETE"),
                    h("Content-Length", "0"),
                    h("Connection", "close")});
            client->disconnectFromHost();
            return;
        }

        const QByteArray targetPath = req.target.split('?').first();
        if (targetPath != config.path.toUtf8()) {
            respondWithStatus(client, 404, "Not Found");
            return;
        }

        if (!isOriginAllowed(req)) {
            qCWarning(llmMcpLog).noquote()
                << QString("Rejecting %1 from disallowed Origin: %2")
                       .arg(
                           QString::fromLatin1(req.method),
                           QString::fromUtf8(req.header(QByteArrayView("origin"))));
            respondWithStatus(client, 403, "Forbidden");
            return;
        }
        const QByteArray allowedOrigin = responseOrigin(req);

        if (hasHeader(req, QByteArrayView("mcp-protocol-version"))) {
            const QString version = QString::fromUtf8(
                req.header(QByteArrayView("mcp-protocol-version")));
            if (!knownProtocolVersions().contains(version)) {
                qCWarning(llmMcpLog).noquote()
                    << QString("Rejecting %1 with unsupported MCP-Protocol-Version: %2")
                           .arg(QString::fromLatin1(req.method), version);
                respondWithStatus(client, 400, "Bad Request");
                return;
            }
        }

        const QString incomingSession
            = QString::fromUtf8(req.header(QByteArrayView("mcp-session-id")));
        if (endedSessions.contains(incomingSession)) {
            respondWithStatus(client, 404, "Not Found");
            return;
        }
        if (!incomingSession.isEmpty() && incomingSession != sessionId) {
            respondWithStatus(client, 404, "Not Found");
            return;
        }
        if (req.method == "DELETE") {
            if (incomingSession.isEmpty()) {
                respondWithStatus(client, 400, "Bad Request");
                return;
            }
            const QList<QJsonObject> unanswerable = endSession();
            respondWithStatus(client, 200, "OK");
            const QPointer<McpHttpServerTransport> alive(q);
            emit q->sessionEnded();
            if (alive)
                failServerRequests(unanswerable, QStringLiteral("The client ended the session"));
            return;
        }

        QJsonParseError perr{};
        const QJsonDocument doc = QJsonDocument::fromJson(req.body, &perr);
        if (perr.error != QJsonParseError::NoError || !doc.isObject()) {
            respondWithStatus(client, 400, "Bad Request");
            return;
        }

        const QJsonObject msg = doc.object();
        if (msg.value("jsonrpc").toString() != QLatin1String("2.0")) {
            respondWithStatus(client, 400, "Bad Request");
            return;
        }
        if (Rpc::classify(msg) == Rpc::MessageKind::Request) {
            const QJsonValue id = msg.value("id");
            if (!id.isString() && Rpc::idToString(id).isEmpty()) {
                qCWarning(llmMcpLog).noquote()
                    << "Rejecting JSON-RPC request with non-string/non-number id";
                respondWithStatus(client, 400, "Bad Request");
                return;
            }
            if (pendingByRequestId.contains(id)) {
                qCWarning(llmMcpLog).noquote()
                    << QString("Rejecting JSON-RPC request with duplicate pending id=%1")
                           .arg(Rpc::idToString(id));
                respondWithStatus(client, 400, "Bad Request");
                return;
            }
            PendingRequestEntry entry;
            entry.socket = QPointer<QTcpSocket>(client);
            entry.allowedOrigin = allowedOrigin;
            entry.chunked = req.httpVersion == "HTTP/1.1";
            const auto meta = msg.value("params").toObject().value("_meta").toObject();
            entry.progressToken = meta.value("progressToken");
            entry.arrival = ++arrivals;
            entry.timeoutTimer = new QTimer(q);
            entry.timeoutTimer->setSingleShot(true);
            entry.timeoutTimer->setInterval(config.pendingResponseTimeoutMs);
            QObject::connect(entry.timeoutTimer, &QTimer::timeout, q, [this, id]() {
                onResponseTimeout(id);
            });
            entry.timeoutTimer->start();
            pendingByRequestId.insert(id, entry);
            deliver(msg, {id, entry.arrival});
            return;
        }

        const QString session = sessionId;
        const QPointer<McpHttpServerTransport> alive(q);
        const QPointer<QTcpSocket> socket(client);
        deliver(msg);
        if (!alive || !socket || socket->state() != QAbstractSocket::ConnectedState)
            return;
        if (session != sessionId) {
            respondWithStatus(client, 404, "Not Found");
            return;
        }
        writeAckOrQueuedMessages(client, allowedOrigin);
    }

    bool isOriginAllowed(const HttpRequest &req) const
    {
        if (config.allowAnyOrigin)
            return true;
        const QByteArray origin = req.header(QByteArrayView("origin"));
        if (!config.allowedOrigins.isEmpty())
            return config.allowedOrigins.contains(QString::fromUtf8(origin));
        return !hasHeader(req, QByteArrayView("origin")) || isLoopbackOrigin(origin);
    }

    QByteArray responseOrigin(const HttpRequest &req) const
    {
        if (!hasHeader(req, QByteArrayView("origin")))
            return {};
        if (config.allowAnyOrigin)
            return QByteArrayLiteral("*");
        return req.header(QByteArrayView("origin"));
    }

    QList<QJsonObject> endSession()
    {
        qCDebug(llmMcpLog).noquote() << QString("Client ended MCP session %1").arg(sessionId);
        QList<QJsonObject> unanswerable;
        unanswerable.reserve(unansweredServerRequests.size() + queuedServerMessages.size());
        for (const UnansweredServerRequest &request : std::as_const(unansweredServerRequests))
            unanswerable.append(request.message);
        for (const QJsonObject &message : std::as_const(queuedServerMessages)) {
            if (Rpc::classify(message) == Rpc::MessageKind::Request)
                unanswerable.append(message);
        }
        unansweredServerRequests.clear();
        queuedServerMessages.clear();
        ++sessionGeneration;
        dispatch = {};

        QHash<QJsonValue, PendingRequestEntry> dropped;
        dropped.swap(pendingByRequestId);
        for (PendingRequestEntry &entry : dropped) {
            discardTimer(entry);
            if (QTcpSocket *socket = entry.socket.data()) {
                if (entry.streaming)
                    entry.finishStream();
                socket->disconnectFromHost();
            }
        }
        endedSessions.insert(sessionId);
        sessionId = QUuid::createUuid().toString(QUuid::WithoutBraces);
        return unanswerable;
    }

    void writeAckOrQueuedMessages(QTcpSocket *client, const QByteArray &allowedOrigin)
    {
        if (queuedServerMessages.isEmpty()) {
            writeStatus(
                client,
                202,
                "Accepted",
                standardResponseHeaders(allowedOrigin, HeaderList{h("Content-Length", "0")}));
            client->disconnectFromHost();
            return;
        }

        writeSseResponse(client, takeQueuedEvents(), allowedOrigin);
        client->disconnectFromHost();
    }

    static QByteArray responseHead(int status, const QByteArray &reason, const HeaderList &headers)
    {
        QByteArray out;
        out.append("HTTP/1.1 ");
        out.append(QByteArray::number(status));
        out.append(' ');
        out.append(reason);
        out.append("\r\n");
        for (const auto &h : headers) {
            out.append(h.first);
            out.append(": ");
            out.append(h.second);
            out.append("\r\n");
        }
        out.append("\r\n");
        return out;
    }

    void writeStatus(
        QTcpSocket *client,
        int status,
        const QByteArray &reason,
        const HeaderList &extraHeaders)
    {
        client->write(responseHead(status, reason, extraHeaders));
        client->flush();
    }

    HeaderList standardResponseHeaders(
        const QByteArray &allowedOrigin, const HeaderList &extra = {}) const
    {
        HeaderList headers;
        headers.append({QByteArray("Mcp-Session-Id"), sessionId.toUtf8()});
        if (!allowedOrigin.isEmpty()) {
            headers.append({QByteArray("Access-Control-Allow-Origin"), allowedOrigin});
            headers.append(h("Vary", "Origin"));
        }
        headers.append(h("Cache-Control", "no-store"));
        headers.append(h("Connection", "close"));
        headers.append(extra);
        return headers;
    }

    void writeSseResponse(QTcpSocket *client, const QByteArray &body, const QByteArray &allowedOrigin)
    {
        HeaderList headers = standardResponseHeaders(
            allowedOrigin,
            HeaderList{
                h("Content-Type", "text/event-stream"),
                {QByteArray("Content-Length"), QByteArray::number(body.size())},
            });
        writeStatus(client, 200, "OK", headers);
        client->write(body);
        client->flush();
    }

    void writeJsonResponse(
        QTcpSocket *client, const QJsonObject &message, const QByteArray &allowedOrigin)
    {
        const QByteArray body = QJsonDocument(message).toJson(QJsonDocument::Compact);
        HeaderList headers = standardResponseHeaders(
            allowedOrigin,
            HeaderList{
                h("Content-Type", "application/json"),
                {QByteArray("Content-Length"), QByteArray::number(body.size())},
            });
        writeStatus(client, 200, "OK", headers);
        client->write(body);
        client->flush();
    }
};

McpHttpServerTransport::McpHttpServerTransport(HttpServerConfig config, QObject *parent)
    : Rpc::Transport(ResponseRouting::ByTransport, parent)
    , m_impl(std::make_unique<Impl>())
{
    m_impl->q = this;
    m_impl->config = std::move(config);
    m_impl->server = new QTcpServer(this);
    m_impl->sessionId = QUuid::createUuid().toString(QUuid::WithoutBraces);

    connect(
        this,
        &McpHttpServerTransport::sessionRequestAbandoned,
        this,
        &McpHttpServerTransport::abandon);
    QObject::connect(m_impl->server, &QTcpServer::newConnection, this, [this]() {
        m_impl->onNewConnection();
    });
}

McpHttpServerTransport::~McpHttpServerTransport()
{
    stop();
}

void McpHttpServerTransport::start()
{
    if (m_impl->open)
        return;
    if (!m_impl->server->listen(m_impl->config.address, m_impl->config.port)) {
        emit errorOccurred(
            QString("Failed to listen on %1:%2: %3")
                .arg(m_impl->config.address.toString())
                .arg(m_impl->config.port)
                .arg(m_impl->server->errorString()));
        return;
    }
    m_impl->open = true;
    qCDebug(llmMcpLog).noquote()
        << QString("MCP HTTP server listening on %1:%2%3")
               .arg(m_impl->server->serverAddress().toString())
               .arg(m_impl->server->serverPort())
               .arg(m_impl->config.path);
}

void McpHttpServerTransport::stop()
{
    if (!m_impl->open)
        return;
    m_impl->open = false;
    ++m_impl->sessionGeneration;
    m_impl->dispatch = {};

    const auto sockets = m_impl->connections.keys();
    for (QTcpSocket *client : sockets) {
        client->disconnect(this);
        client->abort();
        Impl::disposeSocket(client);
    }
    m_impl->connections.clear();
    for (PendingRequestEntry &entry : m_impl->pendingByRequestId)
        Impl::discardTimer(entry);
    m_impl->pendingByRequestId.clear();
    m_impl->unansweredServerRequests.clear();
    m_impl->queuedServerMessages.clear();

    if (m_impl->server->isListening())
        m_impl->server->close();

    emit closed();
}

bool McpHttpServerTransport::isOpen() const
{
    return m_impl->open;
}

void McpHttpServerTransport::send(const QJsonObject &message)
{
    if (!m_impl->open) {
        emit errorOccurred(QStringLiteral("Transport not open"));
        return;
    }

    if (message.contains("id") && !message.value("id").isNull()
        && (message.contains("result") || message.contains("error"))) {
        const QJsonValue id = message.value("id");
        auto it = m_impl->pendingByRequestId.find(id);
        if (it != m_impl->pendingByRequestId.end()) {
            PendingRequestEntry entry = it.value();
            m_impl->pendingByRequestId.erase(it);
            Impl::discardTimer(entry);
            QTcpSocket *client = entry.socket.data();
            if (!client || client->state() != QAbstractSocket::ConnectedState) {
                qCWarning(llmMcpLog).noquote()
                    << QString("Dropping response for id=%1: socket gone").arg(Rpc::idToString(id));
                return;
            }

            if (!entry.streaming && m_impl->queuedServerMessages.isEmpty()) {
                m_impl->writeJsonResponse(client, message, entry.allowedOrigin);
            } else {
                const QByteArray events = m_impl->takeQueuedEvents() + sseEventForMessage(message);
                if (entry.streaming)
                    entry.finishStream(events);
                else
                    m_impl->writeSseResponse(client, events, entry.allowedOrigin);
            }
            client->disconnectFromHost();
            return;
        }
        qCWarning(llmMcpLog).noquote()
            << QString("send() response for id=%1 has no pending socket — dropping")
                   .arg(Rpc::idToString(id));
        return;
    }

    m_impl->sendServerMessage(message);
}

void McpHttpServerTransport::abandon(const QString &requestId)
{
    if (!m_impl->removeQueuedRequest(requestId))
        m_impl->settleServerRequest(requestId);
}

quint16 McpHttpServerTransport::serverPort() const
{
    return m_impl->server ? m_impl->server->serverPort() : quint16(0);
}

const HttpServerConfig &McpHttpServerTransport::config() const
{
    return m_impl->config;
}

QString McpHttpServerTransport::sessionId() const
{
    return m_impl->sessionId;
}

} // namespace LLMQore::Mcp
