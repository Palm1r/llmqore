// Copyright (C) 2026 Petr Mironychev
// SPDX-License-Identifier: MIT

#include <gtest/gtest.h>

#include <chrono>
#include <functional>
#include <memory>
#include <utility>
#include <vector>

#include <QCoreApplication>
#include <QEventLoop>
#include <QFutureWatcher>
#include <QJsonArray>
#include <QJsonObject>
#include <QSignalSpy>
#include <QTimer>
#include <QtConcurrent/QtConcurrent>

#include <LLMQore/BaseTool.hpp>
#include <LLMQore/FutureUtils.hpp>
#include <LLMQore/JsonRpcSession.hpp>
#include <LLMQore/McpClient.hpp>
#include <LLMQore/McpProvisioning.hpp>
#include <LLMQore/McpServer.hpp>
#include <LLMQore/McpToolBinder.hpp>
#include <LLMQore/RpcPipeTransport.hpp>
#include <LLMQore/ToolRegistry.hpp>
#include <LLMQore/ToolsManager.hpp>

#include "clients/openai/OpenAIMessage.hpp"

#include "ControlledTool.hpp"
#include "ScriptedUpstream.hpp"
#include "TestHelpers.hpp"

using namespace LLMQore;
using namespace LLMQore::Mcp;
using LLMQoreTest::BoundUpstream;
using LLMQoreTest::ControlledTool;
using LLMQoreTest::outcomeOf;
using LLMQoreTest::ScriptedUpstream;

namespace {

class CannedTool : public BaseTool
{
    Q_OBJECT
public:
    CannedTool(QString id, QString reply, QObject *parent = nullptr)
        : BaseTool(parent)
        , m_id(std::move(id))
        , m_reply(std::move(reply))
    {}
    QString id() const override { return m_id; }
    QString displayName() const override { return m_id; }
    QString description() const override { return QString("Replies with %1").arg(m_reply); }
    QJsonObject parametersSchema() const override
    {
        return QJsonObject{{"type", "object"}};
    }
    QFuture<LLMQore::ToolResult> executeAsync(const QJsonObject &) override
    {
        const QString reply = m_reply;
        return QtConcurrent::run(
            [reply]() -> LLMQore::ToolResult { return LLMQore::ToolResult::text(reply); });
    }

private:
    QString m_id;
    QString m_reply;
};

struct Loopback
{
    Rpc::PipeTransport *serverTransport = nullptr;
    Rpc::PipeTransport *clientTransport = nullptr;
    McpServer *server = nullptr;
    McpClient *client = nullptr;

    explicit Loopback(const QString &serverName)
    {
        auto [st, ct] = Rpc::PipeTransport::createPair();
        serverTransport = st;
        clientTransport = ct;
        server = new McpServer(serverTransport, McpServerConfig{{serverName, "0.0.1"}});
        client = new McpClient(clientTransport);
        server->start();
    }

    ~Loopback()
    {
        delete client;
        delete server;
        delete serverTransport;
        delete clientTransport;
    }

    void initialize() { waitForFuture(client->connectAndInitialize()); }
};

struct ToollessUpstream
{
    Rpc::PipeTransport *serverTransport = nullptr;
    Rpc::PipeTransport *clientTransport = nullptr;
    McpClient *client = nullptr;
    int toolListings = 0;

    ToollessUpstream()
    {
        auto [st, ct] = Rpc::PipeTransport::createPair();
        serverTransport = st;
        clientTransport = ct;
        QObject::connect(
            serverTransport,
            &Rpc::Transport::messageReceived,
            serverTransport,
            [this](const QJsonObject &message) { answer(message); });
        serverTransport->start();
        client = new McpClient(clientTransport);
    }
    ~ToollessUpstream()
    {
        delete client;
        delete serverTransport;
        delete clientTransport;
    }

    void answer(const QJsonObject &message)
    {
        if (!message.contains("id"))
            return;
        const QString method = message.value("method").toString();
        QJsonObject reply{{"jsonrpc", "2.0"}, {"id", message.value("id")}};
        if (method == "initialize") {
            reply.insert(
                "result",
                QJsonObject{
                    {"protocolVersion", "2025-06-18"},
                    {"capabilities", QJsonObject{}},
                    {"serverInfo", QJsonObject{{"name", "quiet"}, {"version", "0.0.1"}}},
                });
        } else {
            if (method == "tools/list")
                ++toolListings;
            reply.insert(
                "error", QJsonObject{{"code", -32601}, {"message", "Method not found"}});
        }
        serverTransport->send(reply);
    }

    void initialize() { waitForFuture(client->connectAndInitialize()); }
};

struct BoundToollessUpstream
{
    int reports = 0;
    ToolRegistry registry;
    McpToolBinder binder{&registry};
    ToollessUpstream upstream;

    BoundToollessUpstream()
    {
        const auto count = [this]() { ++reports; };
        QObject::connect(&binder, &McpToolBinder::toolsSynced, &registry, count);
        QObject::connect(&binder, &McpToolBinder::serverInitialized, &registry, count);
        QObject::connect(&binder, &McpToolBinder::serverInitFailed, &registry, count);
        EXPECT_TRUE(endsWithOneResult(upstream.client->connectAndInitialize()));
    }

    void bind() { binder.addClient(upstream.client, "srv", true); }

    void disconnect() { upstream.clientTransport->stop(); }

    void after(int queuedEvents, const std::function<void()> &act)
    {
        if (queuedEvents == 0) {
            act();
            return;
        }
        QMetaObject::invokeMethod(
            &registry,
            [this, queuedEvents, act]() { after(queuedEvents - 1, act); },
            Qt::QueuedConnection);
    }
};

class McpToolBinderTest : public ::testing::Test
{
protected:
    void SetUp() override
    {
        if (!QCoreApplication::instance()) {
            static int argc = 1;
            static char arg0[] = "tst_McpToolBinder";
            static char *argv[] = {arg0};
            m_app = new QCoreApplication(argc, argv);
        }
    }
    void TearDown() override
    {
        delete m_app;
        m_app = nullptr;
    }
    QCoreApplication *m_app = nullptr;
};

} // namespace

TEST_F(McpToolBinderTest, PrefixesToolIdsWithServerName)
{
    Loopback loop("upstream");
    loop.server->addTool(new CannedTool("echo", "hi", loop.server));
    loop.initialize();

    ToolRegistry registry;
    McpToolBinder binder(&registry);
    QSignalSpy synced(&binder, &McpToolBinder::toolsSynced);

    binder.addClient(loop.client, "alpha");
    ASSERT_TRUE(waitForSignal(synced, 1));

    ASSERT_EQ(registry.registeredTools().size(), 1);
    BaseTool *tool = registry.tool("alpha_echo");
    ASSERT_NE(tool, nullptr);
    EXPECT_EQ(tool->id(), "alpha_echo");
    EXPECT_EQ(registry.tool("echo"), nullptr);
}

TEST_F(McpToolBinderTest, TwoUpstreamsWithSameToolNameDoNotCollide)
{
    Loopback a("upstream-a");
    Loopback b("upstream-b");
    a.server->addTool(new CannedTool("read_file", "from-a", a.server));
    b.server->addTool(new CannedTool("read_file", "from-b", b.server));
    a.initialize();
    b.initialize();

    ToolRegistry registry;
    McpToolBinder binder(&registry);
    QSignalSpy synced(&binder, &McpToolBinder::toolsSynced);

    binder.addClient(a.client, "alpha");
    binder.addClient(b.client, "beta");
    ASSERT_TRUE(waitForSignal(synced, 2));

    ASSERT_EQ(registry.registeredTools().size(), 2);
    BaseTool *toolA = registry.tool("alpha_read_file");
    BaseTool *toolB = registry.tool("beta_read_file");
    ASSERT_NE(toolA, nullptr);
    ASSERT_NE(toolB, nullptr);

    EXPECT_EQ(waitForFuture(toolA->executeAsync(QJsonObject{})).asText(), "from-a");
    EXPECT_EQ(waitForFuture(toolB->executeAsync(QJsonObject{})).asText(), "from-b");
}

TEST_F(McpToolBinderTest, DiffResyncFollowsToolsChanged)
{
    Loopback loop("upstream");
    loop.server->addTool(new CannedTool("echo", "hi", loop.server));
    loop.initialize();

    ToolRegistry registry;
    McpToolBinder binder(&registry);
    QSignalSpy synced(&binder, &McpToolBinder::toolsSynced);

    binder.addClient(loop.client, "srv");
    ASSERT_TRUE(waitForSignal(synced, 1));
    EXPECT_EQ(registry.registeredTools().size(), 1);

    loop.server->addTool(new CannedTool("upper", "HI", loop.server));
    ASSERT_TRUE(waitForSignal(synced, 2));
    EXPECT_NE(registry.tool("srv_echo"), nullptr);
    EXPECT_NE(registry.tool("srv_upper"), nullptr);

    loop.server->removeTool("upper");
    ASSERT_TRUE(waitForSignal(synced, 3));
    EXPECT_NE(registry.tool("srv_echo"), nullptr);
    EXPECT_EQ(registry.tool("srv_upper"), nullptr);
    EXPECT_EQ(registry.registeredTools().size(), 1);
}

TEST_F(McpToolBinderTest, RemovesToolsWhenClientDestroyed)
{
    Loopback loop("upstream");
    loop.server->addTool(new CannedTool("echo", "hi", loop.server));
    loop.initialize();

    ToolRegistry registry;
    McpToolBinder binder(&registry);
    QSignalSpy synced(&binder, &McpToolBinder::toolsSynced);

    binder.addClient(loop.client, "srv");
    ASSERT_TRUE(waitForSignal(synced, 1));
    EXPECT_EQ(registry.registeredTools().size(), 1);

    delete loop.client;
    loop.client = nullptr;
    pumpEventLoop(std::chrono::milliseconds(50));

    EXPECT_EQ(registry.registeredTools().size(), 0);
}

TEST_F(McpToolBinderTest, RemoveClientDetachesWithoutTouchingClient)
{
    Loopback loop("upstream");
    loop.server->addTool(new CannedTool("echo", "hi", loop.server));
    loop.initialize();

    ToolRegistry registry;
    McpToolBinder binder(&registry);
    QSignalSpy synced(&binder, &McpToolBinder::toolsSynced);

    binder.addClient(loop.client, "srv");
    ASSERT_TRUE(waitForSignal(synced, 1));

    binder.removeClient(loop.client);
    pumpEventLoop(std::chrono::milliseconds(50));
    EXPECT_EQ(registry.registeredTools().size(), 0);
    EXPECT_TRUE(loop.client->isInitialized());
}

TEST_F(McpToolBinderTest, ReconnectsAfterTransportLoss)
{
    Loopback loop("upstream");
    loop.server->addTool(new CannedTool("echo", "hi", loop.server));
    loop.initialize();

    ToolRegistry registry;
    McpToolBinder binder(&registry);
    QSignalSpy synced(&binder, &McpToolBinder::toolsSynced);
    QSignalSpy dropped(&binder, &McpToolBinder::serverDisconnected);

    binder.addClient(loop.client, "srv", /*autoReconnect*/ true);
    ASSERT_TRUE(waitForSignal(synced, 1));
    EXPECT_EQ(registry.registeredTools().size(), 1);

    loop.clientTransport->stop();
    ASSERT_TRUE(waitForSignal(dropped, 1));
    EXPECT_EQ(registry.registeredTools().size(), 0);

    ASSERT_TRUE(waitForSignal(synced, 2, std::chrono::seconds(10)));
    EXPECT_NE(registry.tool("srv_echo"), nullptr);
    EXPECT_EQ(waitForFuture(registry.tool("srv_echo")->executeAsync(QJsonObject{})).asText(), "hi");
}

TEST_F(McpToolBinderTest, ACallInFlightWhenTheConnectionDropsEndsWithAnError)
{
    Loopback loop("upstream");
    auto *tool = new ControlledTool("slow");
    tool->setParent(loop.server);
    loop.server->addTool(tool);
    ASSERT_TRUE(endsWithOneResult(loop.client->connectAndInitialize()));
    ToolRegistry registry;
    McpToolBinder binder(&registry);
    QSignalSpy synced(&binder, &McpToolBinder::toolsSynced);
    binder.addClient(loop.client, "srv", true);
    ASSERT_TRUE(waitForSignal(synced, 1));
    ASSERT_NE(registry.tool("srv_slow"), nullptr);
    const auto call = registry.tool("srv_slow")->executeAsync(QJsonObject{});
    ASSERT_TRUE(waitUntil([&]() { return tool->executions() == 1; }));

    loop.clientTransport->stop();

    EXPECT_EQ(outcomeOf(call).toStdString(), "error: Transport closed");
    ASSERT_TRUE(waitForSignal(synced, 2));
    pumpEventLoop(std::chrono::milliseconds(50));
    EXPECT_EQ(tool->executions(), 1) << "it may have run already, so it must not run again";
}

TEST_F(McpToolBinderTest, ACallInFlightWhenItsServerIsRemovedEndsWithItsOwnAnswer)
{
    BoundUpstream upstream;
    const auto call = upstream.callTool();

    upstream.binder->removeClient(upstream.client);
    pumpEventLoop(std::chrono::milliseconds(50));
    EXPECT_FALSE(call.isFinished());
    upstream.http.answerCall(0, "its own answer");

    EXPECT_EQ(outcomeOf(call).toStdString(), "result: its own answer");
}

TEST_F(McpToolBinderTest, ACallInFlightWhenItsClientIsDestroyedEndsWithAnError)
{
    BoundUpstream upstream;
    const auto call = upstream.callTool();

    delete upstream.client.data();

    EXPECT_EQ(outcomeOf(call).toStdString(), "error: Session destroyed");
}

TEST_F(McpToolBinderTest, RemovingAServerWhileItsToolsChangeLeavesNoTools)
{
    enum class Moment { Refresh, CleanupAfterADisconnect };
    enum class Action { RemoveClient, DeleteClient, CloseConnection, DeleteBinder };
    const QJsonArray several{
        ScriptedUpstream::tool("echo"),
        ScriptedUpstream::tool("two"),
        ScriptedUpstream::tool("three")};
    const QJsonArray changed{
        ScriptedUpstream::tool("echo", "changed"),
        ScriptedUpstream::tool("two", "changed"),
        ScriptedUpstream::tool("three", "changed")};
    const QStringList all{"own", "srv_echo", "srv_three", "srv_two"};

    for (const Moment moment : {Moment::Refresh, Moment::CleanupAfterADisconnect}) {
        for (const Action action :
             {Action::RemoveClient,
              Action::DeleteClient,
              Action::CloseConnection,
              Action::DeleteBinder}) {
            SCOPED_TRACE(static_cast<int>(moment));
            SCOPED_TRACE(static_cast<int>(action));
            int changes = 0;
            BoundUpstream upstream;
            upstream.registry.addTool(new CannedTool("own", "hi"));
            upstream.http.tools = several;
            upstream.reportChangedTools();
            ASSERT_TRUE(waitUntil([&]() { return upstream.toolIds() == all; }));

            QObject::connect(
                &upstream.registry, &ToolRegistry::toolsChanged, &upstream.registry, [&]() {
                    if (++changes != 2)
                        return;
                    if (action == Action::RemoveClient)
                        upstream.binder->removeClient(upstream.client);
                    else if (action == Action::DeleteClient)
                        delete upstream.client.data();
                    else if (action == Action::CloseConnection)
                        upstream.transport->stop();
                    else
                        upstream.binder.reset();
                });
            if (moment == Moment::Refresh) {
                upstream.http.tools = changed;
                upstream.reportChangedTools();
            } else {
                upstream.transport->stop();
            }
            ASSERT_TRUE(waitUntil([&]() { return changes >= 2; }));

            EXPECT_EQ(upstream.toolIds(), QStringList{"own"});
            if (action == Action::CloseConnection) {
                ASSERT_TRUE(waitUntil([&]() { return upstream.reconnects == 1; }));
                EXPECT_EQ(upstream.toolIds(), all);
            } else {
                pumpEventLoop(std::chrono::milliseconds(50));
                EXPECT_EQ(upstream.toolIds(), QStringList{"own"});
            }
        }
    }
}

TEST_F(McpToolBinderTest, AHostToolUnderAFreedIdIsKept)
{
    for (const bool disconnect : {false, true}) {
        SCOPED_TRACE(disconnect);
        QPointer<BaseTool> host;
        BoundUpstream upstream;
        QObject::connect(&upstream.registry, &ToolRegistry::toolsChanged, &upstream.registry, [&]() {
            if (host || upstream.registry.tool("srv_echo"))
                return;
            host = new ControlledTool("srv_echo");
            upstream.registry.addTool(host);
        });
        upstream.http.tools
            = {ScriptedUpstream::tool("echo", "changed"), ScriptedUpstream::tool("two")};
        if (disconnect)
            upstream.transport->stop();
        else
            upstream.reportChangedTools();
        ASSERT_TRUE(waitUntil([&]() { return upstream.registry.tool("srv_two") != nullptr; }));

        ASSERT_TRUE(host);
        EXPECT_EQ(upstream.registry.tool("srv_echo"), host.data());
        upstream.binder->removeClient(upstream.client);
        EXPECT_EQ(upstream.toolIds(), QStringList{"srv_echo"});
        EXPECT_EQ(upstream.registry.tool("srv_echo"), host.data());
    }
}

TEST_F(McpToolBinderTest, AnOldRefreshOrTimerDoesNotTouchAReattachedClient)
{
    {
        BoundUpstream upstream;
        QSignalSpy synced(upstream.binder.get(), &McpToolBinder::toolsSynced);
        upstream.http.holdListings = true;
        upstream.reportChangedTools();
        const int old = upstream.http.listingCount() - 1;
        upstream.binder->removeClient(upstream.client);
        upstream.binder->addClient(upstream.client, "again");
        ASSERT_EQ(upstream.http.listingCount(), old + 2);

        upstream.http.answerListing(old, upstream.http.tools);
        pumpEventLoop(std::chrono::milliseconds(50));
        EXPECT_EQ(synced.size(), 0);
        EXPECT_TRUE(upstream.toolIds().isEmpty());

        upstream.http.answerListing(old + 1, upstream.http.tools);
        ASSERT_TRUE(waitForSignal(synced, 1));
        EXPECT_EQ(synced.first().at(0).toString().toStdString(), "again");
        EXPECT_EQ(upstream.toolIds(), QStringList{"again_echo"});
    }

    for (const bool handshakeFails : {false, true}) {
        SCOPED_TRACE(handshakeFails);
        bool removed = false;
        BoundUpstream upstream;
        QSignalSpy failed(upstream.binder.get(), &McpToolBinder::serverInitFailed);
        const auto remove = [&]() {
            upstream.binder->removeClient(upstream.client);
            removed = true;
        };
        if (handshakeFails) {
            upstream.http.initializesToRefuse = 1;
            QObject::connect(upstream.client, &McpClient::errorOccurred, &upstream.http, remove);
        } else {
            upstream.http.listingsToFail = 1;
            QObject::connect(upstream.client, &McpClient::initialized, &upstream.http, remove);
        }
        const int listings = upstream.http.listingCount();
        upstream.transport->stop();
        ASSERT_TRUE(waitUntil([&]() { return removed; }));
        pumpEventLoop(std::chrono::milliseconds(50));
        EXPECT_EQ(upstream.http.initializeCount(), 2);
        EXPECT_EQ(upstream.http.listingCount(), listings);
        EXPECT_EQ(failed.size(), 0);
    }

    BoundUpstream upstream;
    upstream.transport->stop();
    upstream.binder->removeClient(upstream.client);
    upstream.binder->addClient(upstream.client, "again", false);
    pumpEventLoop(std::chrono::milliseconds(1300));
    EXPECT_EQ(upstream.http.initializeCount(), 1);
}

TEST_F(McpToolBinderTest, DestroyingTheBinderSurvivesTheLossOfAnotherClient)
{
    {
        BoundUpstream first;
        BoundUpstream second(first, "two");
        QObject::connect(&first.registry, &ToolRegistry::toolsChanged, &first.registry, [&]() {
            delete (first.registry.tool("srv_echo") ? first : second).client.data();
        });
        first.binder.reset();
        EXPECT_TRUE(first.toolIds().isEmpty());
    }

#if QT_VERSION >= QT_VERSION_CHECK(6, 0, 0)
    int ended = 0;
    BoundUpstream first;
    BoundUpstream second(first, "two");
    auto firstCall = first.callTool();
    auto secondCall = first.callTool("two_echo");
    firstCall.then([&](const ToolResult &) {
        ++ended;
        delete second.client.data();
    });
    secondCall.then([&](const ToolResult &) {
        ++ended;
        delete first.client.data();
    });
    first.http.refuseCall(0);
    second.http.refuseCall(0);
    EXPECT_FALSE(firstCall.isFinished());
    EXPECT_FALSE(secondCall.isFinished());

    first.binder.reset();
    EXPECT_EQ(ended, 2);
    EXPECT_TRUE(first.toolIds().isEmpty());
#endif
}

TEST_F(McpToolBinderTest, AServerMayGoWhileItsRequestIsBeingSent)
{
    enum class Request { Handshake, ListingAfterAHandshake, ListingAfterAChange };
    enum class Action { RemoveClient, DeleteBinder };
    for (const Request request :
         {Request::Handshake, Request::ListingAfterAHandshake, Request::ListingAfterAChange}) {
        for (const Action action : {Action::RemoveClient, Action::DeleteBinder}) {
            SCOPED_TRACE(static_cast<int>(request));
            SCOPED_TRACE(static_cast<int>(action));
            bool gone = false;
            BoundUpstream upstream;
            QSignalSpy synced(upstream.binder.get(), &McpToolBinder::toolsSynced);
            QSignalSpy initialized(upstream.binder.get(), &McpToolBinder::serverInitialized);
            QSignalSpy failed(upstream.binder.get(), &McpToolBinder::serverInitFailed);
            const auto leave = [&]() {
                if (action == Action::RemoveClient)
                    upstream.binder->removeClient(upstream.client);
                else
                    upstream.binder.reset();
                gone = true;
            };
            const int listing = upstream.http.listingCount();
            upstream.http.holdListings = true;
            if (request == Request::Handshake)
                upstream.http.onInitialize = leave;
            else
                upstream.http.onHeldListing = leave;

            if (request == Request::ListingAfterAChange)
                upstream.reportChangedTools();
            else
                upstream.transport->stop();
            ASSERT_TRUE(waitUntil([&]() { return gone; }));
            if (request != Request::Handshake)
                upstream.http.answerListing(listing, upstream.http.tools);
            pumpEventLoop(std::chrono::milliseconds(50));

            EXPECT_EQ(
                upstream.http.listingCount(), request == Request::Handshake ? listing : listing + 1);
            EXPECT_TRUE(upstream.toolIds().isEmpty());
            EXPECT_EQ(synced.size(), 0);
            EXPECT_EQ(initialized.size(), 0);
            EXPECT_EQ(failed.size(), 0);
        }
    }
}

TEST_F(McpToolBinderTest, AServerMayGoAtEveryChangeOfItsTools)
{
    enum class Action { RemoveClient, DeleteBinder };
    enum class Change {
        ChangedToolRemoved,
        ChangedToolAdded,
        FirstGoneToolRemoved,
        LastGoneToolRemoved
    };
    for (const Action action : {Action::RemoveClient, Action::DeleteBinder}) {
        for (const Change change :
             {Change::ChangedToolRemoved,
              Change::ChangedToolAdded,
              Change::FirstGoneToolRemoved,
              Change::LastGoneToolRemoved}) {
            SCOPED_TRACE(static_cast<int>(action));
            SCOPED_TRACE(static_cast<int>(change));
            const int last = static_cast<int>(change) + 1;
            int changes = 0;
            BoundUpstream upstream;
            upstream.http.tools
                = {ScriptedUpstream::tool("echo"),
                   ScriptedUpstream::tool("two"),
                   ScriptedUpstream::tool("three")};
            upstream.reportChangedTools();
            ASSERT_TRUE(waitUntil([&]() { return upstream.toolIds().size() == 3; }));

            QSignalSpy synced(upstream.binder.get(), &McpToolBinder::toolsSynced);
            QObject::connect(&upstream.registry, &ToolRegistry::toolsChanged, &upstream.http, [&]() {
                if (++changes != last)
                    return;
                if (action == Action::RemoveClient)
                    upstream.binder->removeClient(upstream.client);
                else
                    upstream.binder.reset();
            });
            upstream.http.tools = {ScriptedUpstream::tool("echo", "changed")};
            upstream.reportChangedTools();
            ASSERT_TRUE(waitUntil([&]() { return changes >= last; }));
            pumpEventLoop(std::chrono::milliseconds(50));
            EXPECT_TRUE(upstream.toolIds().isEmpty());
            EXPECT_EQ(synced.size(), 0);
        }
    }

    QString reported;
    BoundUpstream upstream;
    const McpToolBinder *binder = upstream.binder.get();
    QObject::connect(binder, &McpToolBinder::toolsSynced, &upstream.http, [&]() {
        upstream.binder->removeClient(upstream.client);
    });
    QObject::connect(binder, &McpToolBinder::toolsSynced, &upstream.http, [&](const QString &name) {
        const QString copy(name);
        reported = copy;
    });
    upstream.reportChangedTools();
    ASSERT_TRUE(waitUntil([&]() { return !reported.isEmpty(); }));
    EXPECT_EQ(reported.toStdString(), "srv");
    EXPECT_TRUE(upstream.toolIds().isEmpty());
}

TEST_F(McpToolBinderTest, TheRegistryMayGoWhileItsToolsAreListedOrRegistered)
{
    for (const int registered : {0, 2}) {
        SCOPED_TRACE(registered);
        BoundUpstream upstream(false);
        upstream.http.tools
            = {ScriptedUpstream::tool("one"),
               ScriptedUpstream::tool("two"),
               ScriptedUpstream::tool("three")};
        QPointer<ToolRegistry> registry = new ToolRegistry;
        McpToolBinder binder(registry);
        QSignalSpy synced(&binder, &McpToolBinder::toolsSynced);
        const auto deleteRegistry = [&]() {
            if (registry->registeredTools().size() == registered)
                delete registry.data();
        };
        QObject::connect(registry, &ToolRegistry::toolsChanged, &upstream.http, deleteRegistry);

        binder.addClient(upstream.client, "again");
        deleteRegistry();
        ASSERT_TRUE(waitUntil([&]() { return registry.isNull(); }));
        pumpEventLoop(std::chrono::milliseconds(50));
        EXPECT_EQ(synced.size(), 0);
    }
}

TEST_F(McpToolBinderTest, AServerMayGoBetweenAnyTwoStepsOfAHandshake)
{
    struct Scene
    {
        int reportsAtTheRemoval = -1;
        BoundToollessUpstream upstream;
    };
    constexpr int kEventsUntilAServerIsReported = 8;
    std::vector<std::unique_ptr<Scene>> scenes;
    for (const bool handshakeFails : {false, true}) {
        for (int events = 1; events <= kEventsUntilAServerIsReported; ++events) {
            scenes.push_back(std::make_unique<Scene>());
            Scene *scene = scenes.back().get();
            BoundToollessUpstream &bound = scene->upstream;
            bound.bind();
            ASSERT_TRUE(waitUntil([&]() { return bound.reports == 1; }));
            QObject::connect(bound.upstream.client, &McpClient::initialized, &bound.registry, [=]() {
                if (handshakeFails)
                    scene->upstream.after(1, [scene]() { scene->upstream.disconnect(); });
                scene->upstream.after(events, [scene]() {
                    scene->upstream.binder.removeClient(scene->upstream.upstream.client);
                    scene->reportsAtTheRemoval = scene->upstream.reports;
                });
            });
            bound.disconnect();
        }
    }

    for (const auto &scene : scenes)
        ASSERT_TRUE(waitUntil([&]() { return scene->reportsAtTheRemoval >= 0; }));
    pumpEventLoop(std::chrono::milliseconds(50));
    for (const auto &scene : scenes)
        EXPECT_EQ(scene->upstream.reports, scene->reportsAtTheRemoval);
    EXPECT_EQ(scenes.front()->reportsAtTheRemoval, 1);
    EXPECT_EQ(scenes.at(kEventsUntilAServerIsReported - 1)->reportsAtTheRemoval, 3);
    EXPECT_EQ(scenes.at(kEventsUntilAServerIsReported)->reportsAtTheRemoval, 1);
    EXPECT_EQ(scenes.back()->reportsAtTheRemoval, 2);
}

TEST_F(McpToolBinderTest, AClientThatIsBeingDestroyedIsLeftAlone)
{
    struct Scene
    {
        int reportsMeanwhile = 0;
        BoundToollessUpstream upstream;

        void bind(std::chrono::milliseconds destruction)
        {
            const auto destroySlowly = [this, destruction]() {
                const int before = upstream.reports;
                pumpEventLoop(destruction);
                reportsMeanwhile = upstream.reports - before;
            };
            QObject::connect(
                upstream.upstream.client, &QObject::destroyed, &upstream.registry, destroySlowly);
            upstream.bind();
        }
        void deleteClient() { delete std::exchange(upstream.upstream.client, nullptr); }
    };

    Scene listing;
    listing.bind(std::chrono::milliseconds(50));
    listing.deleteClient();
    EXPECT_EQ(listing.upstream.reports, 0);

    constexpr int kEventsUntilAServerIsReported = 6;
    std::vector<std::unique_ptr<Scene>> handshakes;
    for (int events = 1; events <= kEventsUntilAServerIsReported; ++events) {
        handshakes.push_back(std::make_unique<Scene>());
        Scene *scene = handshakes.back().get();
        scene->bind(std::chrono::milliseconds(50));
        ASSERT_TRUE(waitUntil([scene]() { return scene->upstream.reports == 1; }));
        QObject::connect(
            scene->upstream.upstream.client,
            &McpClient::initialized,
            &scene->upstream.registry,
            [scene, events]() {
                scene->upstream.after(events, [scene]() { scene->deleteClient(); });
            });
        scene->upstream.disconnect();
    }

    Scene reconnectTimer;
    reconnectTimer.bind(std::chrono::milliseconds(1300));
    ASSERT_TRUE(waitUntil([&]() { return reconnectTimer.upstream.reports == 1; }));
    reconnectTimer.upstream.disconnect();
    reconnectTimer.deleteClient();
    EXPECT_EQ(reconnectTimer.upstream.reports, 1);

    for (const auto &scene : handshakes) {
        ASSERT_TRUE(waitUntil([&]() { return scene->upstream.upstream.client == nullptr; }));
        EXPECT_EQ(scene->reportsMeanwhile, 0);
    }
    EXPECT_EQ(handshakes.front()->upstream.reports, 1);
    EXPECT_EQ(handshakes.back()->upstream.reports, 3);
}

TEST_F(McpToolBinderTest, ASlotMayActWhileTheToolsOfARemovedServerGo)
{
    enum class Action { AnswerThePendingListing, DeleteBinder };
    for (const Action action : {Action::AnswerThePendingListing, Action::DeleteBinder}) {
        SCOPED_TRACE(static_cast<int>(action));
        bool acted = false;
        BoundUpstream upstream;
        QSignalSpy synced(upstream.binder.get(), &McpToolBinder::toolsSynced);
        upstream.http.holdListings = true;
        upstream.reportChangedTools();
        const int listing = upstream.http.listingCount() - 1;
        QObject::connect(&upstream.registry, &ToolRegistry::toolsChanged, &upstream.http, [&]() {
            if (std::exchange(acted, true))
                return;
            if (action == Action::DeleteBinder) {
                upstream.binder.reset();
            } else {
                upstream.http.answerListing(listing, upstream.http.tools);
                pumpEventLoop(std::chrono::milliseconds(50));
            }
        });

        upstream.binder->removeClient(upstream.client);
        EXPECT_TRUE(acted);
        EXPECT_TRUE(upstream.toolIds().isEmpty());
        EXPECT_EQ(synced.size(), 0);
    }
}

TEST_F(McpToolBinderTest, AToolTheHostPutInPlaceOfOursSurvivesTheServer)
{
    BoundUpstream upstream;
    upstream.registry.removeTool("srv_echo");
    auto *host = new ControlledTool("srv_echo");
    upstream.registry.addTool(host);

    upstream.binder->removeClient(upstream.client);
    EXPECT_EQ(upstream.registry.tool("srv_echo"), host);
}

TEST_F(McpToolBinderTest, TheBinderMayGoDuringItsShutdown)
{
    {
        ToolRegistry registry;
        auto binder = std::make_unique<McpToolBinder>(&registry);
        for (const char *name : {"one", "two"}) {
            ServerEndpoint endpoint;
            endpoint.name = QString::fromLatin1(name);
            endpoint.url = QUrl(QStringLiteral("http://127.0.0.1:1/mcp"));
            ASSERT_TRUE(binder->addServer(endpoint));
        }
        QObject::connect(binder.get(), &McpToolBinder::serverDisconnected, &registry, [&]() {
            binder.reset();
        });
        binder->shutdown();
        EXPECT_FALSE(binder);
    }

#if QT_VERSION >= QT_VERSION_CHECK(6, 0, 0)
    BoundUpstream first;
    BoundUpstream second(first, "two");
    auto firstCall = first.callTool();
    auto secondCall = first.callTool("two_echo");
    first.http.refuseCall(0);
    second.http.refuseCall(0);
    const auto deleteBinder = [&first](const ToolResult &) { first.binder.reset(); };
    firstCall.then(deleteBinder);
    secondCall.then(deleteBinder);

    first.binder->shutdown();
    EXPECT_FALSE(first.binder);
    const QStringList outcomes{outcomeOf(firstCall), outcomeOf(secondCall)};
    EXPECT_TRUE(outcomes.contains("error: Shut down"));
    EXPECT_TRUE(outcomes.contains("error: MCP server is gone"));
#endif
}

TEST_F(McpToolBinderTest, AfterAShutdownALostServerKeepsItsTools)
{
    BoundUpstream upstream;
    upstream.binder->shutdown();
    upstream.transport->stop();
    EXPECT_EQ(upstream.toolIds(), QStringList{"srv_echo"});
}

TEST_F(McpToolBinderTest, TheHostsConnectionsToTheBinderEndWithTheBinding)
{
    for (const bool deleteBinder : {false, true}) {
        SCOPED_TRACE(deleteBinder);
        int reports = 0;
        int removals = 0;
        BoundUpstream upstream;
        QObject::connect(
            upstream.client, &McpClient::toolsChanged, upstream.binder.get(), [&]() { ++reports; });
        upstream.reportChangedTools();
        ASSERT_EQ(reports, 1);

        QObject::connect(&upstream.registry, &ToolRegistry::toolsChanged, &upstream.http, [&]() {
            ++removals;
            upstream.reportChangedTools();
        });
        if (deleteBinder)
            upstream.binder.reset();
        else
            upstream.binder->removeClient(upstream.client);
        EXPECT_EQ(removals, 1);
        EXPECT_EQ(reports, 1);
    }
}

TEST_F(McpToolBinderTest, BindsAServerWithoutToolsWithoutListingThem)
{
    ToollessUpstream upstream;
    upstream.initialize();

    ToolRegistry registry;
    McpToolBinder binder(&registry);
    QSignalSpy synced(&binder, &McpToolBinder::toolsSynced);

    binder.addClient(upstream.client, "quiet", /*autoReconnect*/ true);
    ASSERT_TRUE(waitForSignal(synced, 1));
    EXPECT_EQ(synced.first().at(1).toInt(), 0);
    EXPECT_EQ(upstream.toolListings, 0) << "a server that offers no tools has none to list";

    upstream.clientTransport->stop();
    ASSERT_TRUE(waitForSignal(synced, 2, std::chrono::seconds(10)));
    EXPECT_EQ(upstream.toolListings, 0)
        << "a failed listing would count as a failed initialize and be retried forever";
}

TEST_F(McpToolBinderTest, BindsToolsFromEveryPageOfThePaginatedList)
{
    Loopback loop("upstream");
    loop.server->session()
        ->setRequestHandler(QLatin1String(Method::ToolsList), [](const QJsonObject &params) {
            const auto tool = [](const QString &name) {
                return QJsonObject{{"name", name}, {"inputSchema", QJsonObject{{"type", "object"}}}};
            };
            if (params.value("cursor").toString() == QLatin1String("second-page"))
                return LLMQore::readyFuture<QJsonValue>(
                    QJsonObject{{"tools", QJsonArray{tool("write_file")}}});
            return LLMQore::readyFuture<QJsonValue>(
                QJsonObject{{"tools", QJsonArray{tool("read_file")}}, {"nextCursor", "second-page"}});
        });
    loop.initialize();

    ToolRegistry registry;
    McpToolBinder binder(&registry);
    QSignalSpy synced(&binder, &McpToolBinder::toolsSynced);

    binder.addClient(loop.client, "srv");
    ASSERT_TRUE(waitForSignal(synced, 1));

    EXPECT_EQ(synced.first().at(1).toInt(), 2);
    EXPECT_NE(registry.tool("srv_read_file"), nullptr);
    EXPECT_NE(registry.tool("srv_write_file"), nullptr)
        << "a tool on the second page of tools/list never reached the registry";
}

TEST_F(McpToolBinderTest, ToolsManagerRelaysToolsSyncedAndTheServerName)
{
    Loopback loop("upstream");
    loop.server->addTool(new CannedTool("echo", "hi", loop.server));
    loop.initialize();

    ToolsManager tools(OpenAIMessage::toolDialect());
    QSignalSpy synced(&tools, &ToolsManager::mcpToolsSynced);

    tools.addMcpClient(loop.client, "alpha");
    ASSERT_TRUE(waitForSignal(synced, 1)) << "the facade never re-emitted the binder's signal";

    EXPECT_EQ(synced.first().at(0).toString(), QStringLiteral("alpha"));
    EXPECT_EQ(synced.first().at(1).toInt(), 1);
    EXPECT_NE(tools.tool("alpha_echo"), nullptr)
        << "the facade dropped the server name, so the tool went in unprefixed";
}

TEST_F(McpToolBinderTest, ToolsManagerReportsTheFateOfAnMcpServer)
{
    ToolsManager tools(OpenAIMessage::toolDialect());
    QSignalSpy failed(&tools, &ToolsManager::mcpServerInitFailed);

    ServerEndpoint nothing;
    nothing.name = QStringLiteral("nothing");
    EXPECT_FALSE(tools.addMcpServer(nothing)) << "neither an http url nor a command";

    ServerEndpoint broken;
    broken.name = QStringLiteral("broken");
    broken.command = QStringLiteral("llmqore-no-such-mcp-server");

    EXPECT_TRUE(tools.addMcpServer(broken)) << "a transport was built, so the attempt was made";
    ASSERT_TRUE(waitForSignal(failed, 1))
        << "a consumer of ToolsManager cannot learn that the server never came up";
    EXPECT_EQ(failed.first().at(0).toString(), QStringLiteral("broken"));

    tools.shutdownMcp();
    pumpEventLoop(std::chrono::milliseconds(1500));
    EXPECT_EQ(failed.size(), 1) << "shutdown must stop the reconnect ladder";
}

TEST_F(McpToolBinderTest, AServerThatExitsDuringInitializeIsRetriedOnce)
{
    ToolRegistry registry;
    McpToolBinder binder(&registry);
    QSignalSpy failed(&binder, &McpToolBinder::serverInitFailed);

    ServerEndpoint exiting;
    exiting.name = QStringLiteral("exiting");
#ifdef Q_OS_WIN
    exiting.command = QStringLiteral("cmd");
    exiting.arguments = QStringList{QStringLiteral("/c"), QStringLiteral("exit 0")};
#else
    exiting.command = QStringLiteral("/bin/sh");
    exiting.arguments = QStringList{QStringLiteral("-c"), QStringLiteral("exit 0")};
#endif
    ASSERT_TRUE(binder.addServer(exiting));
    ASSERT_TRUE(waitForSignal(failed, 1));

    pumpEventLoop(std::chrono::milliseconds(3000));
    EXPECT_EQ(failed.size(), 2)
        << "one failed attempt schedules one retry, after the doubled backoff of 2 s";

    binder.shutdown();
}

TEST_F(McpToolBinderTest, ToolsManagerReportsHowManyServersWereLoaded)
{
    ToolsManager tools(OpenAIMessage::toolDialect());

    const QJsonObject config{
        {"mcpServers",
         QJsonObject{
             {"alpha", QJsonObject{{"command", "llmqore-no-such-mcp-server"}}},
             {"beta", QJsonObject{{"enable", false}, {"command", "anything"}}},
             {"gamma", QJsonObject{}},
         }},
    };

    EXPECT_EQ(tools.loadMcpServers(config), 1)
        << "a host cannot tell an empty config from a fully unusable one";

    tools.shutdownMcp();
}

#include "tst_McpToolBinder.moc"
