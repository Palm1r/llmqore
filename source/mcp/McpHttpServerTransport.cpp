// Copyright (C) 2026 Petr Mironychev
// SPDX-License-Identifier: MIT

#include <LLMQore/McpHttpServerTransport.hpp>

#include <LLMQore/HttpRequestParser.hpp>
#include <LLMQore/JsonRpcSession.hpp>
#include <LLMQore/Log.hpp>
#include <LLMQore/McpTypes.hpp>
#include <LLMQore/SSEParser.hpp>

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
#include <QTimer>
#include <QUrl>
#include <QUuid>

namespace LLMQore::Mcp {

namespace {

struct PendingRequestEntry
{
    QPointer<QTcpSocket> socket;
    QTimer *timeoutTimer = nullptr;
    QByteArray allowedOrigin;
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
    QSet<QString> endedSessions;

    QHash<QTcpSocket *, HttpRequestParser> connections;

    QHash<QString, PendingRequestEntry> pendingByRequestId;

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
            QObject::connect(client, &QTcpSocket::readyRead, q, [this, client]() {
                onReadyRead(client);
            });
            QObject::connect(client, &QTcpSocket::disconnected, q, [this, client]() {
                onDisconnected(client);
            });
        }
    }

    void onDisconnected(QTcpSocket *client)
    {
        connections.remove(client);
        for (auto it = pendingByRequestId.begin(); it != pendingByRequestId.end();) {
            if (it.value().socket.isNull() || it.value().socket.data() == client) {
                if (it.value().timeoutTimer) {
                    it.value().timeoutTimer->stop();
                    it.value().timeoutTimer->deleteLater();
                }
                it = pendingByRequestId.erase(it);
            } else {
                ++it;
            }
        }
        client->deleteLater();
    }

    void enforceQueueBudget()
    {
        const int cap = config.maxQueuedServerMessages;
        if (cap <= 0)
            return;
        while (queuedServerMessages.size() > cap) {
            queuedServerMessages.removeFirst();
            qCWarning(llmMcpLog).noquote()
                << "Queued server-initiated message dropped: queue is full";
        }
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

        HttpRequestParser &parser = *it;
        parser.feed(client->readAll());

        while (true) {
            switch (parser.parseNext()) {
            case HttpRequestParser::Status::NeedMoreData:
                return;

            case HttpRequestParser::Status::Complete: {
                HttpRequest req = parser.takeRequest();
                processRequest(client, req);
                if (!connections.contains(client)
                    || client->state() != QAbstractSocket::ConnectedState)
                    return;
                continue;
            }

            case HttpRequestParser::Status::HeaderOverflow:
                qCWarning(llmMcpLog).noquote()
                    << QString("Rejecting request: header block exceeds %1 bytes")
                           .arg(config.maxHeaderBytes);
                respondWithStatus(client, 431, "Request Header Fields Too Large");
                return;

            case HttpRequestParser::Status::BodyTooLarge:
                qCWarning(llmMcpLog).noquote()
                    << QString("Rejecting request: body exceeds %1 bytes")
                           .arg(config.maxBodyBytes);
                respondWithStatus(client, 413, "Payload Too Large");
                return;

            case HttpRequestParser::Status::InvalidContentLength:
                qCWarning(llmMcpLog).noquote()
                    << "Rejecting request: invalid Content-Length";
                respondWithStatus(client, 400, "Bad Request");
                return;

            case HttpRequestParser::Status::InvalidRequestLine:
                qCWarning(llmMcpLog).noquote()
                    << "Rejecting request: malformed request line";
                respondWithStatus(client, 400, "Bad Request");
                return;
            }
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
            endSession();
            respondWithStatus(client, 200, "OK");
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
            const QString idStr = Rpc::idToString(msg.value("id"));
            if (idStr.isEmpty()) {
                qCWarning(llmMcpLog).noquote()
                    << "Rejecting JSON-RPC request with non-string/non-number id";
                respondWithStatus(client, 400, "Bad Request");
                return;
            }
            if (pendingByRequestId.contains(idStr)) {
                qCWarning(llmMcpLog).noquote()
                    << QString("Rejecting JSON-RPC request with duplicate pending id=%1")
                           .arg(idStr);
                respondWithStatus(client, 400, "Bad Request");
                return;
            }
            PendingRequestEntry entry;
            entry.socket = QPointer<QTcpSocket>(client);
            entry.allowedOrigin = allowedOrigin;
            entry.timeoutTimer = new QTimer(q);
            entry.timeoutTimer->setSingleShot(true);
            entry.timeoutTimer->setInterval(config.pendingResponseTimeoutMs);
            QObject::connect(entry.timeoutTimer, &QTimer::timeout, q, [this, idStr]() {
                auto it = pendingByRequestId.find(idStr);
                if (it == pendingByRequestId.end())
                    return;
                QTcpSocket *sock = it.value().socket.data();
                if (it.value().timeoutTimer)
                    it.value().timeoutTimer->deleteLater();
                pendingByRequestId.erase(it);
                qCWarning(llmMcpLog).noquote()
                    << QString("Pending JSON-RPC request id=%1 timed out, closing socket")
                           .arg(idStr);
                if (sock && sock->state() == QAbstractSocket::ConnectedState) {
                    writeStatus(
                        sock,
                        504,
                        "Gateway Timeout",
                        HeaderList{h("Content-Length", "0"), h("Connection", "close")});
                    sock->disconnectFromHost();
                }
            });
            entry.timeoutTimer->start();
            pendingByRequestId.insert(idStr, entry);
            emit q->messageReceived(msg);
            return;
        }

        emit q->messageReceived(msg);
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

    void endSession()
    {
        qCDebug(llmMcpLog).noquote() << QString("Client ended MCP session %1").arg(sessionId);
        for (auto &entry : pendingByRequestId) {
            if (entry.timeoutTimer) {
                entry.timeoutTimer->stop();
                entry.timeoutTimer->deleteLater();
            }
            if (QTcpSocket *socket = entry.socket.data())
                socket->disconnectFromHost();
        }
        pendingByRequestId.clear();
        queuedServerMessages.clear();
        endedSessions.insert(sessionId);
        sessionId = QUuid::createUuid().toString(QUuid::WithoutBraces);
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

        QByteArray body;
        for (const QJsonObject &m : queuedServerMessages)
            body.append(sseEventForMessage(m));
        queuedServerMessages.clear();

        writeSseResponse(client, body, allowedOrigin);
        client->disconnectFromHost();
    }

    void writeStatus(
        QTcpSocket *client,
        int status,
        const QByteArray &reason,
        const HeaderList &extraHeaders)
    {
        QByteArray out;
        out.append("HTTP/1.1 ");
        out.append(QByteArray::number(status));
        out.append(' ');
        out.append(reason);
        out.append("\r\n");
        for (const auto &h : extraHeaders) {
            out.append(h.first);
            out.append(": ");
            out.append(h.second);
            out.append("\r\n");
        }
        out.append("\r\n");
        client->write(out);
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
    : Rpc::Transport(parent)
    , m_impl(std::make_unique<Impl>())
{
    m_impl->q = this;
    m_impl->config = std::move(config);
    m_impl->server = new QTcpServer(this);
    m_impl->sessionId = QUuid::createUuid().toString(QUuid::WithoutBraces);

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

    const auto sockets = m_impl->connections.keys();
    for (QTcpSocket *client : sockets) {
        client->disconnect(this);
        client->abort();
        client->deleteLater();
    }
    m_impl->connections.clear();
    for (auto &entry : m_impl->pendingByRequestId) {
        if (entry.timeoutTimer) {
            entry.timeoutTimer->stop();
            entry.timeoutTimer->deleteLater();
        }
    }
    m_impl->pendingByRequestId.clear();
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
        const QString idStr = Rpc::idToString(message.value("id"));
        auto it = m_impl->pendingByRequestId.find(idStr);
        if (it != m_impl->pendingByRequestId.end()) {
            QTcpSocket *client = it.value().socket.data();
            const QByteArray allowedOrigin = it.value().allowedOrigin;
            if (it.value().timeoutTimer) {
                it.value().timeoutTimer->stop();
                it.value().timeoutTimer->deleteLater();
            }
            m_impl->pendingByRequestId.erase(it);
            if (!client || client->state() != QAbstractSocket::ConnectedState) {
                qCWarning(llmMcpLog).noquote()
                    << QString("Dropping response for id=%1: socket gone").arg(idStr);
                return;
            }

            if (m_impl->queuedServerMessages.isEmpty()) {
                m_impl->writeJsonResponse(client, message, allowedOrigin);
            } else {
                QByteArray body;
                for (const QJsonObject &m : m_impl->queuedServerMessages)
                    body.append(sseEventForMessage(m));
                body.append(sseEventForMessage(message));
                m_impl->queuedServerMessages.clear();
                m_impl->writeSseResponse(client, body, allowedOrigin);
            }
            client->disconnectFromHost();
            return;
        }
        qCWarning(llmMcpLog).noquote()
            << QString("send() response for id=%1 has no pending socket — dropping")
                   .arg(idStr);
        return;
    }

    m_impl->queuedServerMessages.append(message);
    m_impl->enforceQueueBudget();
    qCDebug(llmMcpLog).noquote()
        << QString("Queued server-initiated message; %1 pending for next flush")
               .arg(m_impl->queuedServerMessages.size());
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
