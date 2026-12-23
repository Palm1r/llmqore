// Copyright (C) 2026 Petr Mironychev
// SPDX-License-Identifier: MIT

#pragma once

#include <utility>

#include <gtest/gtest.h>

#include <QJsonObject>
#include <QJsonValue>
#include <QList>

#include <LLMQore/JsonRpcSession.hpp>
#include <LLMQore/McpClient.hpp>
#include <LLMQore/McpServer.hpp>
#include <LLMQore/RpcPipeTransport.hpp>
#include <LLMQore/ToolRegistry.hpp>

#include "TestHelpers.hpp"

namespace LLMQoreTest {

struct SessionPair
{
    LLMQore::Rpc::PipeTransport *localTransport = nullptr;
    LLMQore::Rpc::PipeTransport *remoteTransport = nullptr;
    LLMQore::Rpc::JsonRpcSession *local = nullptr;
    LLMQore::Rpc::JsonRpcSession *remote = nullptr;

    SessionPair()
    {
        auto [a, b] = LLMQore::Rpc::PipeTransport::createPair();
        localTransport = a;
        remoteTransport = b;
        local = new LLMQore::Rpc::JsonRpcSession(localTransport);
        remote = new LLMQore::Rpc::JsonRpcSession(remoteTransport);
        localTransport->start();
        remoteTransport->start();
    }

    ~SessionPair()
    {
        delete local;
        delete remote;
        delete localTransport;
        delete remoteTransport;
    }

    SessionPair(const SessionPair &) = delete;
    SessionPair &operator=(const SessionPair &) = delete;
};

struct McpPair
{
    LLMQore::Rpc::PipeTransport *serverTransport = nullptr;
    LLMQore::Rpc::PipeTransport *clientTransport = nullptr;
    LLMQore::Mcp::McpServer *server = nullptr;
    LLMQore::Mcp::McpClient *client = nullptr;

    explicit McpPair(const QString &serverName = QStringLiteral("test-server"))
    {
        auto [st, ct] = LLMQore::Rpc::PipeTransport::createPair();
        serverTransport = st;
        clientTransport = ct;
        server = new LLMQore::Mcp::McpServer(
            serverTransport, LLMQore::Mcp::McpServerConfig{{serverName, "0.0.1"}});
        client = new LLMQore::Mcp::McpClient(clientTransport);
        server->start();
    }

    ~McpPair()
    {
        delete client;
        delete server;
        delete serverTransport;
        delete clientTransport;
    }

    McpPair(const McpPair &) = delete;
    McpPair &operator=(const McpPair &) = delete;

    LLMQore::Mcp::InitializeResult initialize()
    {
        return waitForFuture(client->connectAndInitialize());
    }
};

struct RawPeer
{
    LLMQore::Rpc::PipeTransport *serverTransport = nullptr;
    LLMQore::Rpc::PipeTransport *peerTransport = nullptr;
    LLMQore::Mcp::McpServer *server = nullptr;
    QList<QJsonObject> replies;

    explicit RawPeer(LLMQore::ToolRegistry *registry)
    {
        auto [st, pt] = LLMQore::Rpc::PipeTransport::createPair();
        serverTransport = st;
        peerTransport = pt;
        server = new LLMQore::Mcp::McpServer(
            serverTransport, LLMQore::Mcp::McpServerConfig{{"test-server", "0.0.1"}});
        server->setToolRegistry(registry);
        QObject::connect(
            peerTransport,
            &LLMQore::Rpc::Transport::messageReceived,
            peerTransport,
            [this](const QJsonObject &message) {
                if (!message.contains("method"))
                    replies.append(message);
            });
        server->start();
        peerTransport->start();
    }

    ~RawPeer()
    {
        delete server;
        delete serverTransport;
        delete peerTransport;
    }

    RawPeer(const RawPeer &) = delete;
    RawPeer &operator=(const RawPeer &) = delete;

    void callTool(const QJsonValue &id, const QString &name)
    {
        peerTransport->send(
            {{"jsonrpc", "2.0"},
             {"id", id},
             {"method", "tools/call"},
             {"params", QJsonObject{{"name", name}, {"arguments", QJsonObject{}}}}});
    }

    void cancel(const QJsonValue &id)
    {
        peerTransport->send(
            {{"jsonrpc", "2.0"},
             {"method", LLMQore::Rpc::Method::Cancelled},
             {"params", QJsonObject{{"requestId", id}}}});
    }

    QList<QJsonObject> repliesUpToAPing()
    {
        const QJsonValue id = QStringLiteral("ping");
        peerTransport->send({{"jsonrpc", "2.0"}, {"id", id}, {"method", "ping"}});
        const bool answered = waitUntil(
            [this, &id]() { return !replies.isEmpty() && replies.last().value("id") == id; });
        EXPECT_TRUE(answered);
        QList<QJsonObject> before = std::exchange(replies, {});
        if (answered)
            before.removeLast();
        return before;
    }
};

} // namespace LLMQoreTest
