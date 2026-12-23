// Copyright (C) 2026 Petr Mironychev
// SPDX-License-Identifier: MIT

#pragma once

#include <chrono>
#include <functional>
#include <memory>
#include <utility>

#include <gtest/gtest.h>

#include <QByteArray>
#include <QEvent>
#include <QFuture>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QJsonValue>
#include <QList>
#include <QPointer>
#include <QSignalSpy>
#include <QString>
#include <QStringList>
#include <QTimer>
#include <QUrl>

#include <LLMQore/BaseTool.hpp>
#include <LLMQore/McpClient.hpp>
#include <LLMQore/McpHttpTransport.hpp>
#include <LLMQore/McpToolBinder.hpp>
#include <LLMQore/ToolRegistry.hpp>
#include <LLMQore/ToolResult.hpp>

#include "FakeHttpTransport.hpp"
#include "TestHelpers.hpp"

namespace LLMQoreTest {

class ScriptedUpstream : public FakeHttpTransport
{
    Q_OBJECT
public:
    static QJsonObject tool(const QString &name, const QString &description = "scripted")
    {
        return QJsonObject{
            {"name", name},
            {"description", description},
            {"inputSchema", QJsonObject{{"type", "object"}}},
        };
    }

    QJsonArray tools{tool("echo")};
    bool holdListings = false;
    bool acceptListening = false;
    int initializesToRefuse = 0;
    int listingsToFail = 0;
    std::function<void()> onInitialize;
    std::function<void()> onToolCall;
    std::function<void()> onHeldListing;

    LLMQore::HttpStreamHandle *openStream(
        const QNetworkRequest &request, QByteArrayView verb, const QByteArray &body = {}) override
    {
        LLMQore::HttpStreamHandle *stream = FakeHttpTransport::openStream(request, verb, body);
        const int index = streamCount() - 1;
        stream->installEventFilter(this);
        const QString method = streamRequest(index).payload().value("method").toString();
        if (streamRequest(index).verb == "GET") {
            const bool resuming = !streamRequest(index).header("Last-Event-ID").isEmpty();
            m_resumptionCount += resuming ? 1 : 0;
            if (acceptListening && !resuming)
                m_listenStream = streamAt(index);
            else
                answerSoon(index, resuming ? 404 : 405, {});
        } else if (method == QLatin1String("initialize")) {
            answerInitialize(index);
            if (const auto react = std::exchange(onInitialize, nullptr))
                react();
        } else if (method == QLatin1String("tools/list")) {
            m_listings.append(index);
            if (!holdListings)
                answerListingSoon(index);
            else if (const auto react = std::exchange(onHeldListing, nullptr))
                react();
        } else if (method == QLatin1String("tools/call")) {
            m_calls.append(index);
            if (onToolCall)
                onToolCall();
        } else {
            answerSoon(index, 202, {});
        }
        return stream;
    }

    bool eventFilter(QObject *watched, QEvent *event) override
    {
        const auto *stream = qobject_cast<FakeHttpStream *>(watched);
        if (event->type() == QEvent::DeferredDelete && stream && stream->isAborted())
            m_abortedRequests.append(stream->sent().payload().value("id"));
        return FakeHttpTransport::eventFilter(watched, event);
    }

    int initializeCount() const { return m_initializeCount; }
    int resumptionCount() const { return m_resumptionCount; }
    int listingCount() const { return m_listings.size(); }
    int callCount() const { return m_calls.size(); }
    SentRequest call(int index) const { return streamRequest(m_calls.at(index)); }
    bool wasCallAborted(int index) const
    {
        return m_abortedRequests.contains(call(index).payload().value("id"));
    }
    FakeHttpStream *callStream(int index) const { return streamAt(m_calls.at(index)); }
    FakeHttpStream *listingStream(int index) const { return streamAt(m_listings.at(index)); }
    FakeHttpStream *listenStream() const { return m_listenStream; }

    void answerListing(int index, const QJsonArray &offered)
    {
        const int stream = m_listings.at(index);
        respondToStream(stream, 200, resultFor(stream, QJsonObject{{"tools", offered}}));
    }

    void refuseCall(int index) { respondToStream(m_calls.at(index), 404, {}); }

    void answerCall(int index, const QString &text)
    {
        const QJsonArray content{QJsonObject{{"type", "text"}, {"text", text}}};
        const int stream = m_calls.at(index);
        respondToStream(stream, 200, resultFor(stream, QJsonObject{{"content", content}}));
    }

private:
    static QByteArray compact(const QJsonObject &message)
    {
        return QJsonDocument(message).toJson(QJsonDocument::Compact);
    }

    QByteArray replyFor(int stream, const QString &key, const QJsonObject &value) const
    {
        return compact(
            {{"jsonrpc", "2.0"}, {"id", streamRequest(stream).payload().value("id")}, {key, value}});
    }

    QByteArray resultFor(int stream, const QJsonObject &result) const
    {
        return replyFor(stream, QStringLiteral("result"), result);
    }

    void answerInitialize(int stream)
    {
        ++m_initializeCount;
        if (initializesToRefuse > 0) {
            --initializesToRefuse;
            answerSoon(stream, 503, {});
            return;
        }
        const QString attempt = QString::number(m_initializeCount);
        const QJsonObject result{
            {"protocolVersion", "2025-06-18"},
            {"capabilities", QJsonObject{{"tools", QJsonObject{}}}},
            {"serverInfo", QJsonObject{{"name", "scripted"}, {"version", attempt}}},
        };
        answerSoon(stream, 200, resultFor(stream, result), "session-" + attempt.toLatin1());
    }

    void answerListingSoon(int stream)
    {
        if (listingsToFail > 0) {
            --listingsToFail;
            const QJsonObject error{{"code", -32603}, {"message", "not ready"}};
            answerSoon(stream, 200, replyFor(stream, QStringLiteral("error"), error));
            return;
        }
        answerSoon(stream, 200, resultFor(stream, QJsonObject{{"tools", tools}}));
    }

    void answerSoon(
        int stream, int statusCode, const QByteArray &body, const QByteArray &session = {})
    {
        QTimer::singleShot(0, this, [this, stream, statusCode, body, session]() {
            respondToStream(
                stream,
                statusCode,
                body,
                {{"Content-Type", "application/json"}, {"Mcp-Session-Id", session}});
        });
    }

    QPointer<FakeHttpStream> m_listenStream;
    QList<int> m_listings;
    QList<int> m_calls;
    QList<QJsonValue> m_abortedRequests;
    int m_initializeCount = 0;
    int m_resumptionCount = 0;
};

inline QString outcomeOf(
    const QFuture<LLMQore::ToolResult> &call,
    std::chrono::milliseconds timeout = kDefaultWaitTimeout)
{
    if (!waitUntil([&call]() { return call.isFinished(); }, timeout))
        return QStringLiteral("pending");
    if (call.isCanceled())
        return QStringLiteral("cancelled");
    if (call.resultCount() != 1)
        return QStringLiteral("%1 results").arg(call.resultCount());
    const LLMQore::ToolResult result = call.result();
    return (result.isError ? QStringLiteral("error: ") : QStringLiteral("result: "))
           + result.asText();
}

struct BoundUpstream
{
    ScriptedUpstream http;
    LLMQore::ToolRegistry registry;
    std::unique_ptr<LLMQore::Mcp::McpToolBinder> binder;
    QPointer<LLMQore::Mcp::McpStreamableHttpTransport> transport;
    QPointer<LLMQore::Mcp::McpClient> client;
    int reconnects = 0;

    explicit BoundUpstream(bool autoReconnect = true)
        : binder(std::make_unique<LLMQore::Mcp::McpToolBinder>(&registry))
    {
        connectAndBind(*binder, QStringLiteral("srv"), autoReconnect);
    }

    BoundUpstream(BoundUpstream &neighbour, const QString &name)
    {
        connectAndBind(*neighbour.binder, name, true);
    }

    ~BoundUpstream()
    {
        binder.reset();
        delete client.data();
        delete transport.data();
    }

    BoundUpstream(const BoundUpstream &) = delete;
    BoundUpstream &operator=(const BoundUpstream &) = delete;

    QFuture<LLMQore::ToolResult> callTool(
        const QString &id = QStringLiteral("srv_echo"),
        const QJsonObject &arguments = {{"text", "hello"}})
    {
        LLMQore::BaseTool *tool = registry.tool(id);
        EXPECT_NE(tool, nullptr) << qPrintable(id);
        return tool ? tool->executeAsync(arguments) : QFuture<LLMQore::ToolResult>();
    }

    static QJsonObject changedToolsNotification()
    {
        return {{"jsonrpc", "2.0"}, {"method", "notifications/tools/list_changed"}};
    }

    void reportChangedTools() { emit transport->messageReceived(changedToolsNotification()); }

    QStringList toolIds() const
    {
        QStringList ids;
        const QList<LLMQore::BaseTool *> tools = registry.registeredTools();
        for (const LLMQore::BaseTool *tool : tools)
            ids.append(tool->id());
        ids.sort();
        return ids;
    }

private:
    void connectAndBind(LLMQore::Mcp::McpToolBinder &owner, const QString &name, bool autoReconnect)
    {
        LLMQore::Mcp::HttpTransportConfig config;
        config.endpoint = QUrl(QStringLiteral("http://mcp.local/mcp"));
        transport = new LLMQore::Mcp::McpStreamableHttpTransport(config, &http);
        client = new LLMQore::Mcp::McpClient(transport);
        client->connectAndInitialize();
        EXPECT_TRUE(waitUntil([this]() { return client->isInitialized(); }));

        QObject::connect(
            &owner,
            &LLMQore::Mcp::McpToolBinder::serverInitialized,
            &http,
            [this, name](const QString &server) { reconnects += server == name ? 1 : 0; });
        QSignalSpy synced(&owner, &LLMQore::Mcp::McpToolBinder::toolsSynced);
        owner.addClient(client, name, autoReconnect);
        EXPECT_TRUE(waitForSignal(synced, 1));
    }
};

}
