// Copyright (C) 2026 Petr Mironychev
// SPDX-License-Identifier: MIT

#include <gtest/gtest.h>

#include <chrono>
#include <functional>
#include <memory>
#include <string>
#include <utility>
#include <vector>

#include <QCoreApplication>
#include <QElapsedTimer>
#include <QFutureWatcher>
#include <QHostAddress>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QPointer>
#include <QSignalSpy>
#include <QThread>
#include <QTimer>
#include <QUrl>

#include <LLMQore/BaseTool.hpp>
#include <LLMQore/JsonRpcSession.hpp>
#include <LLMQore/McpClient.hpp>
#include <LLMQore/McpHttpServerTransport.hpp>
#include <LLMQore/McpHttpTransport.hpp>
#include <LLMQore/McpProvisioning.hpp>
#include <LLMQore/McpServer.hpp>
#include <LLMQore/McpToolBinder.hpp>
#include <LLMQore/ToolDialect.hpp>
#include <LLMQore/ToolRegistry.hpp>
#include <LLMQore/ToolsManager.hpp>

#include "mcp/McpToolCallRecovery.hpp"

#include "ControlledTool.hpp"
#include "LoopbackHarness.hpp"
#include "ScriptedUpstream.hpp"
#include "TestHelpers.hpp"

using namespace LLMQore;
using namespace LLMQore::Mcp;
using namespace std::chrono_literals;
using LLMQoreTest::BoundUpstream;
using LLMQoreTest::ControlledTool;
using LLMQoreTest::FakeHttpStream;
using LLMQoreTest::outcomeOf;
using LLMQoreTest::RawPeer;
using LLMQoreTest::ScriptedUpstream;

namespace {

constexpr auto kPastTheFirstBackoff = 1300ms;
constexpr auto kPastTheSecondBackoff = 2300ms;
const char *const kToolListChanged
    = "error: The MCP server changed its tools while the call was waiting";
const char *const kTimedOut = "error: Timed out waiting for the MCP server to come back";

class PlainToolDialect final : public ToolDialect
{
public:
    QJsonObject wrapDefinition(const BaseTool &tool) const override
    {
        return QJsonObject{{"id", tool.id()}};
    }
};

class McpStaleSessionRetryTest : public ::testing::Test
{
protected:
    void SetUp() override
    {
        if (!QCoreApplication::instance()) {
            static int argc = 1;
            static char arg0[] = "tst_McpStaleSessionRetry";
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

bool waitForReconnect(const BoundUpstream &upstream, int count = 1)
{
    return waitUntil([&]() { return upstream.reconnects == count; });
}

bool waitForToolCalls(const BoundUpstream &upstream, int count)
{
    return waitUntil([&]() { return upstream.http.callCount() == count; });
}

void reactBeforeTheBinder(BoundUpstream &upstream, const std::function<void()> &react)
{
    upstream.binder->removeClient(upstream.client);
    QObject::connect(upstream.client, &McpClient::toolsChanged, &upstream.http, react);
    upstream.binder->addClient(upstream.client, "srv", true);
    EXPECT_TRUE(waitUntil([&]() { return upstream.toolIds() == QStringList{"srv_echo"}; }));
}

QTimer *deadlineTimerOf(const McpToolBinder &binder)
{
    return binder.findChild<QTimer *>(QStringLiteral("toolCallDeadlineTimer"));
}

}

TEST_F(McpStaleSessionRetryTest, CallerGetsTheResultAfterTheServerRestarts)
{
    int oldRuns = 0;
    int newRuns = 0;
    QStringList received;
    HttpServerConfig config;
    config.address = QHostAddress::LocalHost;
    config.path = "/mcp";
    std::unique_ptr<McpHttpServerTransport> serverTransport;
    std::unique_ptr<McpServer> server;
    ControlledTool *tool = nullptr;
    const auto startServer = [&](int &runs) {
        server.reset();
        serverTransport = std::make_unique<McpHttpServerTransport>(config);
        server = std::make_unique<McpServer>(
            serverTransport.get(), McpServerConfig{{"restarted-server", "0.0.1"}});
        tool = new ControlledTool("echo", [&runs]() { ++runs; });
        tool->setParent(server.get());
        server->addTool(tool);
        server->start();
        config.port = serverTransport->serverPort();
        return serverTransport->isOpen();
    };
    ASSERT_TRUE(startServer(oldRuns));
    QSignalSpy announced(server->session(), &Rpc::JsonRpcSession::notificationReceived);

    const PlainToolDialect dialect;
    ToolsManager manager(dialect);
    QSignalSpy synced(&manager, &ToolsManager::mcpToolsSynced);
    ServerEndpoint endpoint;
    endpoint.name = "srv";
    endpoint.url = QUrl(QString("http://127.0.0.1:%1/mcp").arg(config.port));
    ASSERT_TRUE(manager.addMcpServer(endpoint));
    ASSERT_TRUE(waitForSignal(synced, 1));
    ASSERT_TRUE(waitForSignal(announced, 1));
    auto *client = manager.findChild<McpClient *>();
    ASSERT_NE(client, nullptr);
    QSignalSpy errors(client, &McpClient::errorOccurred);

    ASSERT_TRUE(startServer(newRuns));
    const auto record = [&received](const QString &method) { received << method; };
    QObject::connect(server->session(), &Rpc::JsonRpcSession::incomingRequest, server.get(), record);
    QObject::connect(
        server->session(), &Rpc::JsonRpcSession::notificationReceived, server.get(), record);
    ASSERT_NE(manager.tool("srv_echo"), nullptr);
    const auto call = manager.tool("srv_echo")->executeAsync(QJsonObject{{"text", "hello"}});

    ASSERT_TRUE(waitForSignal(synced, 2));
    EXPECT_FALSE(call.isFinished());
    ASSERT_TRUE(waitUntil([&]() { return newRuns == 1; }));
    tool->endRunWith("from the new server");
    EXPECT_EQ(outcomeOf(call).toStdString(), "result: from the new server");

    EXPECT_EQ(oldRuns, 0);
    EXPECT_EQ(newRuns, 1);
    ASSERT_EQ(errors.size(), 1);
    EXPECT_EQ(errors.first().first().toString().toStdString(), "HTTP error 404");
    ASSERT_EQ(received.size(), 4) << received.join(", ").toStdString();
    EXPECT_EQ(received.first().toStdString(), "initialize");
    EXPECT_EQ(received.count("notifications/initialized"), 1);
    EXPECT_EQ(received.count("tools/list"), 1);
    EXPECT_EQ(received.last().toStdString(), "tools/call");
}

TEST_F(McpStaleSessionRetryTest, RetriesOnlyTheRefusedCallInTheNewSession)
{
    BoundUpstream upstream;
    BoundUpstream neighbour(upstream, "two");
    const auto refused = upstream.callTool("srv_echo", {{"text", "refused"}});
    const auto other = upstream.callTool("srv_echo", {{"text", "other"}});
    const auto elsewhere = upstream.callTool("two_echo", {{"text", "elsewhere"}});
    const auto first = upstream.http.call(0);
    ASSERT_EQ(first.payload().value("id"), neighbour.http.call(0).payload().value("id"));

    upstream.http.refuseCall(0);
    ASSERT_TRUE(waitForReconnect(upstream));

    ASSERT_EQ(upstream.http.callCount(), 3);
    const auto retry = upstream.http.call(2);
    EXPECT_EQ(retry.payload().value("params"), first.payload().value("params"));
    EXPECT_NE(retry.payload().value("id"), first.payload().value("id"));
    EXPECT_EQ(first.header("Mcp-Session-Id").toStdString(), "session-1");
    EXPECT_EQ(retry.header("Mcp-Session-Id").toStdString(), "session-2");
    upstream.http.answerCall(2, "retried");
    EXPECT_EQ(outcomeOf(refused).toStdString(), "result: retried");
    EXPECT_EQ(outcomeOf(other).toStdString(), "error: Transport closed");

    EXPECT_FALSE(elsewhere.isFinished());
    neighbour.http.answerCall(0, "untouched");
    EXPECT_EQ(outcomeOf(elsewhere).toStdString(), "result: untouched");
    EXPECT_EQ(neighbour.http.callCount(), 1);
    EXPECT_EQ(neighbour.http.initializeCount(), 1);
}

TEST_F(McpStaleSessionRetryTest, ASecondRefusalEndsTheCall)
{
    BoundUpstream upstream;
    const auto call = upstream.callTool();
    upstream.http.refuseCall(0);
    ASSERT_TRUE(waitForToolCalls(upstream, 2));
    upstream.http.refuseCall(1);

    EXPECT_EQ(outcomeOf(call).toStdString(), "error: HTTP error 404");
    ASSERT_TRUE(waitForReconnect(upstream, 2));
    EXPECT_EQ(upstream.http.callCount(), 2);
}

TEST_F(McpStaleSessionRetryTest, ACancelledCallIsNotRetried)
{
    for (const bool beforeTheRefusal : {true, false}) {
        SCOPED_TRACE(beforeTheRefusal);
        BoundUpstream upstream;
        auto call = upstream.callTool();
        if (beforeTheRefusal)
            call.cancel();
        upstream.http.refuseCall(0);
        if (!beforeTheRefusal) {
            EXPECT_FALSE(call.isFinished());
            call.cancel();
        }
        EXPECT_EQ(outcomeOf(call).toStdString(), "cancelled");
        ASSERT_TRUE(waitForReconnect(upstream));
        EXPECT_EQ(upstream.http.callCount(), 1);
    }

    for (const bool whileTheRetryIsSent : {false, true}) {
        SCOPED_TRACE(whileTheRetryIsSent);
        bool cancellationDelivered = false;
        BoundUpstream upstream;
        auto call = upstream.callTool();
        QFutureWatcher<ToolResult> watcher;
        QObject::connect(&watcher, &QFutureWatcherBase::canceled, &watcher, [&]() {
            cancellationDelivered = true;
        });
        watcher.setFuture(call);
        const auto cancel = [&]() {
            call.cancel();
            EXPECT_TRUE(waitUntil([&]() { return cancellationDelivered; }));
        };
        if (whileTheRetryIsSent)
            upstream.http.onToolCall = cancel;
        upstream.http.refuseCall(0);
        ASSERT_TRUE(waitForToolCalls(upstream, 2));
        if (!whileTheRetryIsSent)
            cancel();

        EXPECT_EQ(outcomeOf(call).toStdString(), "cancelled");
        EXPECT_TRUE(waitUntil([&]() { return !upstream.http.callStream(1); }));
        EXPECT_TRUE(upstream.http.wasCallAborted(1)) << "the connection of the retry stays open";
        const QJsonObject told = upstream.http.lastStreamRequest("POST").payload();
        EXPECT_EQ(told.value("method").toString().toStdString(), Rpc::Method::Cancelled);
        EXPECT_EQ(
            told.value("params").toObject().value("requestId"),
            upstream.http.call(1).payload().value("id"));
        EXPECT_EQ(upstream.http.callCount(), 2);
    }
}

TEST_F(McpStaleSessionRetryTest, RecoveryKeepsTheOriginalDeadline)
{
    constexpr qint64 kBudgetMs = 30000;
    constexpr qint64 kRoundingMs = 2;
    BoundUpstream upstream;
    QElapsedTimer startedBeforeTheCall;
    startedBeforeTheCall.start();
    const auto call = upstream.callTool();
    QElapsedTimer startedAfterTheCall;
    startedAfterTheCall.start();
    pumpEventLoop(1500ms);

    qint64 longest = kBudgetMs - startedAfterTheCall.elapsed() + kRoundingMs;
    upstream.http.refuseCall(0);
    qint64 shortest = kBudgetMs - startedBeforeTheCall.elapsed() - kRoundingMs;
    const QTimer *waiting = deadlineTimerOf(*upstream.binder);
    ASSERT_NE(waiting, nullptr);
    EXPECT_LE(waiting->interval(), longest);
    EXPECT_GE(waiting->interval(), shortest);

    upstream.http.holdListings = true;
    const int refresh = upstream.http.listingCount();
    ASSERT_TRUE(waitUntil([&]() { return upstream.http.listingCount() > refresh; }));
    longest = kBudgetMs - startedAfterTheCall.elapsed() + kRoundingMs;
    upstream.http.answerListing(refresh, upstream.http.tools);
    ASSERT_TRUE(waitForToolCalls(upstream, 2));
    shortest = kBudgetMs - startedBeforeTheCall.elapsed() - kRoundingMs;
    QList<int> running;
    const auto timers = upstream.client->session()->findChildren<QTimer *>();
    for (const QTimer *timer : timers) {
        if (timer->isActive())
            running << timer->interval();
    }
    ASSERT_EQ(running.size(), 1) << "only the retry may still wait for an answer";
    EXPECT_LE(running.first(), longest);
    EXPECT_GE(running.first(), shortest);
    upstream.http.answerCall(1, "in time");
    EXPECT_EQ(outcomeOf(call).toStdString(), "result: in time");

    const auto late = upstream.callTool();
    upstream.http.refuseCall(2);
    QTimer *deadline = deadlineTimerOf(*upstream.binder);
    ASSERT_NE(deadline, nullptr);
    deadline->start(0);
    EXPECT_EQ(outcomeOf(late).toStdString(), kTimedOut);
    upstream.http.holdListings = false;
    ASSERT_TRUE(waitForReconnect(upstream, 2));
    EXPECT_EQ(upstream.http.callCount(), 3);
}

TEST_F(McpStaleSessionRetryTest, ACallIsNotRetriedOnceItsServerIsRemoved)
{
    struct Scene
    {
        std::string name;
        std::string expectedReading;
        QString reading;
        BoundUpstream upstream;
        QFuture<ToolResult> call;
    };
    std::vector<std::unique_ptr<Scene>> scenes;
    const auto addScene = [&scenes](const char *name, const char *expectedReading = "") {
        scenes.push_back(std::make_unique<Scene>());
        scenes.back()->name = name;
        scenes.back()->expectedReading = expectedReading;
        return scenes.back().get();
    };
    const auto connectBoth = [](Scene *scene, auto signal, auto first, auto second) {
        McpToolBinder *binder = scene->upstream.binder.get();
        QObject::connect(binder, signal, binder, first);
        QObject::connect(binder, signal, binder, second);
    };
    const auto removeClient = [](Scene *scene) {
        return [scene]() { scene->upstream.binder->removeClient(scene->upstream.client); };
    };
    const auto deleteClient = [](Scene *scene) {
        return [scene]() { delete scene->upstream.client.data(); };
    };
    const auto readName = [](Scene *scene) {
        return [scene](const QString &name) {
            const QString copy(name);
            scene->reading = copy;
        };
    };

    Scene *scene = addScene("removed from a serverDisconnected slot", "srv");
    connectBoth(scene, &McpToolBinder::serverDisconnected, removeClient(scene), readName(scene));
    scene = addScene("removed from a toolsSynced slot", "srv");
    connectBoth(scene, &McpToolBinder::toolsSynced, removeClient(scene), readName(scene));
    scene = addScene("deleted from a serverInitialized slot", "srv, version 2");
    connectBoth(
        scene,
        &McpToolBinder::serverInitialized,
        deleteClient(scene),
        [scene](const QString &name, const InitializeResult &info) {
            const QString copy(name);
            const QString version(info.serverInfo.version);
            scene->reading = copy + ", version " + version;
        });
    scene = addScene("deleted from a serverInitFailed slot", "srv, HTTP error 503");
    scene->upstream.http.initializesToRefuse = 1;
    connectBoth(
        scene,
        &McpToolBinder::serverInitFailed,
        deleteClient(scene),
        [scene](const QString &name, const QString &error) {
            const QString copy(name);
            const QString reason(error);
            scene->reading = copy + ", " + reason;
        });
    Scene *removedWhileWaiting = addScene("removed while waiting");
    Scene *deletedWhileWaiting = addScene("deleted while waiting");

    for (const auto &each : scenes) {
        each->call = each->upstream.callTool();
        each->upstream.http.refuseCall(0);
    }
    EXPECT_FALSE(removedWhileWaiting->call.isFinished());
    EXPECT_FALSE(deletedWhileWaiting->call.isFinished());
    removeClient(removedWhileWaiting)();
    deleteClient(deletedWhileWaiting)();
    for (const auto &each : scenes) {
        SCOPED_TRACE(each->name);
        const std::string outcome = outcomeOf(each->call).toStdString();
        EXPECT_TRUE(outcome == "error: MCP server removed" || outcome == "error: MCP client destroyed")
            << outcome;
        EXPECT_EQ(each->reading.toStdString(), each->expectedReading);
    }
    pumpEventLoop(kPastTheFirstBackoff);
    for (const auto &each : scenes) {
        SCOPED_TRACE(each->name);
        EXPECT_EQ(each->upstream.http.callCount(), 1);
        EXPECT_TRUE(each->upstream.toolIds().isEmpty());
    }

    scenes.clear();
    const auto deleteBinderOn = [&addScene](const char *name, auto signal) {
        BoundUpstream &upstream = addScene(name)->upstream;
        QObject::connect(upstream.binder.get(), signal, &upstream.http, [&upstream]() {
            upstream.binder.reset();
        });
    };
    deleteBinderOn("binder deleted from serverDisconnected", &McpToolBinder::serverDisconnected);
    deleteBinderOn("binder deleted from toolsSynced", &McpToolBinder::toolsSynced);
    deleteBinderOn("binder deleted from serverInitialized", &McpToolBinder::serverInitialized);
    deleteBinderOn("binder deleted from serverInitFailed", &McpToolBinder::serverInitFailed);
    scenes.back()->upstream.http.initializesToRefuse = 1;
    for (const auto &each : scenes) {
        each->call = each->upstream.callTool();
        each->upstream.http.refuseCall(0);
    }
    for (const auto &each : scenes) {
        SCOPED_TRACE(each->name);
        EXPECT_EQ(outcomeOf(each->call).toStdString(), "error: MCP server is gone");
        EXPECT_FALSE(each->upstream.binder);
    }
    pumpEventLoop(kPastTheSecondBackoff);
    for (const auto &each : scenes) {
        SCOPED_TRACE(each->name);
        const bool deletedAtOnce = each == scenes.front();
        EXPECT_EQ(each->upstream.http.initializeCount(), deletedAtOnce ? 1 : 2);
        EXPECT_EQ(each->upstream.http.callCount(), 1);
        EXPECT_TRUE(each->upstream.toolIds().isEmpty());
    }
}

TEST_F(McpStaleSessionRetryTest, ACallIsNotRetriedOnceItsToolIsGone)
{
    for (const bool removedByTheHost : {false, true}) {
        SCOPED_TRACE(removedByTheHost);
        BoundUpstream upstream;
        if (removedByTheHost) {
            QObject::connect(
                upstream.binder.get(), &McpToolBinder::toolsSynced, &upstream.registry, [&]() {
                    upstream.registry.removeTool("srv_echo");
                });
        } else {
            upstream.http.tools = {ScriptedUpstream::tool("other")};
        }
        const auto call = upstream.callTool();
        upstream.http.refuseCall(0);
        ASSERT_TRUE(waitForReconnect(upstream));

        EXPECT_EQ(
            outcomeOf(call).toStdString(), "error: The MCP tool 'echo' is no longer registered");
        EXPECT_EQ(upstream.http.callCount(), 1);
    }
}

TEST_F(McpStaleSessionRetryTest, ShutdownEndsAWaitingCall)
{
    for (const bool deleteBinder : {false, true}) {
        SCOPED_TRACE(deleteBinder);
        BoundUpstream upstream;
        const auto call = upstream.callTool();
        upstream.http.refuseCall(0);
        EXPECT_FALSE(call.isFinished());
        if (deleteBinder)
            upstream.binder.reset();
        else
            upstream.binder->shutdown();

        EXPECT_EQ(
            outcomeOf(call, 0ms).toStdString(),
            deleteBinder ? "error: MCP server is gone" : "error: Shut down");
        pumpEventLoop(kPastTheFirstBackoff);
        EXPECT_EQ(upstream.http.initializeCount(), 1);
        EXPECT_EQ(upstream.http.callCount(), 1);
    }

#if QT_VERSION >= QT_VERSION_CHECK(6, 0, 0)
    for (const bool changedToolList : {false, true}) {
        SCOPED_TRACE(changedToolList);
        QFuture<ToolResult> second;
        BoundUpstream upstream;
        auto first = upstream.callTool();
        first.then([&upstream](const ToolResult &) { upstream.binder.reset(); });
        QObject::connect(upstream.binder.get(), &McpToolBinder::toolsSynced, &upstream.http, [&]() {
            second = upstream.callTool();
            upstream.http.refuseCall(1);
        });
        upstream.http.refuseCall(0);
        ASSERT_TRUE(waitForToolCalls(upstream, 2));
        EXPECT_FALSE(first.isFinished());
        EXPECT_FALSE(second.isFinished());

        if (changedToolList)
            upstream.reportChangedTools();
        else
            upstream.binder->shutdown();

        EXPECT_FALSE(upstream.binder);
        EXPECT_EQ(
            outcomeOf(first, 0ms).toStdString(),
            changedToolList ? kToolListChanged : "error: Shut down");
        EXPECT_EQ(outcomeOf(second, 0ms).toStdString(), "error: MCP server is gone");
        const int initializes = upstream.http.initializeCount();
        pumpEventLoop(kPastTheFirstBackoff);
        EXPECT_EQ(upstream.http.initializeCount(), initializes);
        EXPECT_EQ(upstream.http.callCount(), 2);
    }

    bool refreshedDuringTheShutdown = false;
    BoundUpstream one;
    BoundUpstream two(one, "two");
    one.http.holdListings = true;
    two.http.holdListings = true;
    auto first = one.callTool();
    auto second = one.callTool("two_echo");
    one.http.refuseCall(0);
    two.http.refuseCall(0);
    ASSERT_TRUE(waitUntil([&]() {
        return one.http.listingCount() == 2 && two.http.listingCount() == 2;
    }));
    const auto refreshBoth = [&](const ToolResult &) {
        if (std::exchange(refreshedDuringTheShutdown, true))
            return;
        one.http.answerListing(1, one.http.tools);
        two.http.answerListing(1, two.http.tools);
        EXPECT_TRUE(waitForReconnect(one));
        EXPECT_TRUE(waitForReconnect(two));
    };
    first.then(refreshBoth);
    second.then(refreshBoth);

    one.binder->shutdown();

    EXPECT_TRUE(refreshedDuringTheShutdown);
    EXPECT_EQ(outcomeOf(first, 0ms).toStdString(), "error: Shut down");
    EXPECT_EQ(outcomeOf(second, 0ms).toStdString(), "error: Shut down");
    EXPECT_EQ(one.http.callCount(), 1);
    EXPECT_EQ(two.http.callCount(), 1);
#endif
}

TEST_F(McpStaleSessionRetryTest, WithoutAutoReconnectARefusedCallFails)
{
    BoundUpstream upstream(false);
    const auto call = upstream.callTool();
    upstream.http.refuseCall(0);

    EXPECT_EQ(outcomeOf(call).toStdString(), "error: HTTP error 404");
    pumpEventLoop(kPastTheFirstBackoff);
    EXPECT_EQ(upstream.http.callCount(), 1);
    EXPECT_EQ(upstream.http.initializeCount(), 1);
}

TEST_F(McpStaleSessionRetryTest, AFailedResumptionIsNotRetried)
{
    QJsonObject mutating = ScriptedUpstream::tool("mutating");
    mutating.insert("annotations", QJsonObject{{"idempotentHint", false}});
    BoundUpstream upstream;
    upstream.http.tools = {mutating};
    upstream.reportChangedTools();
    ASSERT_TRUE(waitUntil([&]() { return upstream.toolIds() == QStringList{"srv_mutating"}; }));

    const auto call = upstream.callTool("srv_mutating");
    FakeHttpStream *stream = upstream.http.callStream(0);
    stream->sendAll("id: 1\ndata: \n\n");
    ASSERT_TRUE(waitForReconnect(upstream));

    EXPECT_EQ(upstream.http.resumptionCount(), 1);
    EXPECT_EQ(outcomeOf(call).toStdString(), "error: HTTP error 404");
    EXPECT_EQ(upstream.http.callCount(), 1);
}

TEST_F(McpStaleSessionRetryTest, ACallThatAlreadyEndedIsNotRetried)
{
    for (const bool cancelledByTheServer : {true, false}) {
        SCOPED_TRACE(cancelledByTheServer);
        BoundUpstream upstream;
        const auto call = upstream.callTool();
        if (cancelledByTheServer) {
            const QJsonObject params{
                {"requestId", upstream.http.call(0).payload().value("id")}, {"reason", "ended"}};
            emit upstream.transport->messageReceived(
                {{"jsonrpc", "2.0"}, {"method", Rpc::Method::Cancelled}, {"params", params}});
        } else {
            upstream.client->session()->abortPending("ended");
        }
        EXPECT_FALSE(call.isFinished()) << "the refusal must arrive before the event loop runs";
        upstream.http.refuseCall(0);

        EXPECT_EQ(outcomeOf(call).toStdString(), "error: ended");
        ASSERT_TRUE(waitForReconnect(upstream));
        EXPECT_EQ(upstream.http.callCount(), 1);
    }
}

TEST_F(McpStaleSessionRetryTest, ARefreshAfterTheDeadlineDoesNotRetry)
{
    constexpr auto kBudget = 1500ms;
    BoundUpstream upstream(false);
    McpToolCallRecovery calls(upstream.client, kBudget);
    const auto call = calls.call("echo", {});
    upstream.http.refuseCall(0);
    upstream.client->connectAndInitialize();
    ASSERT_TRUE(waitUntil([&]() { return upstream.client->isInitialized(); }));
    ASSERT_FALSE(call.isFinished());

    QThread::sleep(2);
    ASSERT_FALSE(call.isFinished()) << "the deadline timer needs the event loop";
    calls.retryWaiting(upstream.client, [](const QString &) { return true; });

    EXPECT_EQ(outcomeOf(call, 0ms).toStdString(), kTimedOut);
    EXPECT_EQ(upstream.http.callCount(), 1);
}

TEST_F(McpStaleSessionRetryTest, AWaitingCallSurvivesAFailedReconnect)
{
    BoundUpstream unavailable;
    BoundUpstream withoutListing(unavailable, "two");
    QSignalSpy failures(unavailable.binder.get(), &McpToolBinder::serverInitFailed);
    unavailable.http.initializesToRefuse = 1;
    withoutListing.http.listingsToFail = 1;
    const auto first = unavailable.callTool("srv_echo");
    const auto second = unavailable.callTool("two_echo");
    unavailable.http.refuseCall(0);
    withoutListing.http.refuseCall(0);
    ASSERT_TRUE(waitForSignal(failures, 2));
    EXPECT_FALSE(first.isFinished());
    EXPECT_FALSE(second.isFinished());

    ASSERT_TRUE(waitForReconnect(unavailable));
    ASSERT_TRUE(waitForReconnect(withoutListing));
    ASSERT_EQ(unavailable.http.callCount(), 2);
    ASSERT_EQ(withoutListing.http.callCount(), 2);
    unavailable.http.answerCall(1, "first");
    withoutListing.http.answerCall(1, "second");
    EXPECT_EQ(outcomeOf(first).toStdString(), "result: first");
    EXPECT_EQ(outcomeOf(second).toStdString(), "result: second");
}

TEST_F(McpStaleSessionRetryTest, ACallThroughAServerIsRetriedUnlessItsCallerCancels)
{
    enum class Cancellation { None, DuringTheBackoff, ObservedByASlotThatWaitsForTheRefresh };
    const QList<std::pair<QJsonValue, Cancellation>> cases{
        {"7", Cancellation::None},
        {"7", Cancellation::DuringTheBackoff},
        {"7", Cancellation::ObservedByASlotThatWaitsForTheRefresh},
        {"", Cancellation::None},
        {"", Cancellation::DuringTheBackoff},
    };
    for (const auto &[id, cancellation] : cases) {
        SCOPED_TRACE(id.toString().toStdString());
        SCOPED_TRACE(static_cast<int>(cancellation));
        bool refreshedInsideTheSlot = false;
        BoundUpstream upstream;
        RawPeer downstream(&upstream.registry);
        if (cancellation == Cancellation::ObservedByASlotThatWaitsForTheRefresh) {
            QObject::connect(
                downstream.server->session(),
                &Rpc::JsonRpcSession::notificationReceived,
                downstream.server,
                [&](const QString &method) {
                    if (method == QLatin1String(Rpc::Method::Cancelled))
                        refreshedInsideTheSlot = waitForReconnect(upstream);
                });
        }
        downstream.callTool(id, "srv_echo");
        ASSERT_TRUE(waitForToolCalls(upstream, 1));
        upstream.http.refuseCall(0);
        if (cancellation != Cancellation::None)
            downstream.cancel(id);
        ASSERT_TRUE(waitForReconnect(upstream));
        EXPECT_EQ(upstream.toolIds(), QStringList{"srv_echo"});

        if (cancellation != Cancellation::None) {
            EXPECT_TRUE(downstream.repliesUpToAPing().isEmpty());
            EXPECT_EQ(upstream.http.callCount(), 1);
            EXPECT_EQ(
                refreshedInsideTheSlot,
                cancellation == Cancellation::ObservedByASlotThatWaitsForTheRefresh);
            continue;
        }
        ASSERT_EQ(upstream.http.callCount(), 2);
        upstream.http.answerCall(1, "retried");
        ASSERT_TRUE(waitUntil([&]() { return !downstream.replies.isEmpty(); }));
        const QList<QJsonObject> replies = downstream.repliesUpToAPing();
        ASSERT_EQ(replies.size(), 1);
        EXPECT_EQ(replies.first().value("id"), id);
        EXPECT_EQ(
            ToolResult::fromJson(replies.first().value("result").toObject()).asText().toStdString(),
            "retried");
    }
}

TEST_F(McpStaleSessionRetryTest, ASecondDisconnectKeepsTheCallWaiting)
{
    enum class Moment {
        ToolsSynced,
        ToolsSyncedUntilTheNextHandshake,
        ServerInitialized,
        ToolsBeingRegistered
    };
    for (const Moment moment :
         {Moment::ToolsSynced,
          Moment::ToolsSyncedUntilTheNextHandshake,
          Moment::ServerInitialized,
          Moment::ToolsBeingRegistered}) {
        SCOPED_TRACE(static_cast<int>(moment));
        bool disconnected = false;
        BoundUpstream upstream;
        const auto call = upstream.callTool();
        upstream.http.refuseCall(0);
        const QTimer *deadline = deadlineTimerOf(*upstream.binder);
        ASSERT_NE(deadline, nullptr);
        const int budget = deadline->interval();
        const auto disconnectOnce = [&]() {
            if (!std::exchange(disconnected, true))
                upstream.transport->stop();
        };
        const int nextListing = upstream.http.listingCount() + 1;
        if (moment == Moment::ToolsSynced) {
            QObject::connect(
                upstream.binder.get(), &McpToolBinder::toolsSynced, &upstream.http, disconnectOnce);
        } else if (moment == Moment::ToolsSyncedUntilTheNextHandshake) {
            QObject::connect(
                upstream.binder.get(), &McpToolBinder::toolsSynced, &upstream.http, [&]() {
                    if (disconnected)
                        return;
                    upstream.http.holdListings = true;
                    disconnectOnce();
                    EXPECT_TRUE(
                        waitUntil([&]() { return upstream.http.listingCount() > nextListing; }));
                });
        } else if (moment == Moment::ServerInitialized) {
            QObject::connect(
                upstream.binder.get(),
                &McpToolBinder::serverInitialized,
                &upstream.http,
                disconnectOnce);
        } else {
            upstream.http.tools
                = {ScriptedUpstream::tool("one"),
                   ScriptedUpstream::tool("echo"),
                   ScriptedUpstream::tool("three")};
            QObject::connect(
                &upstream.registry,
                &ToolRegistry::toolsChanged,
                &upstream.http,
                [&upstream, disconnectOnce]() {
                    if (upstream.registry.tool("srv_echo"))
                        disconnectOnce();
                });
        }

        ASSERT_TRUE(waitUntil([&]() { return disconnected; }));
        EXPECT_FALSE(call.isFinished());
        EXPECT_EQ(upstream.http.callCount(), 1);
        EXPECT_EQ(upstream.reconnects, moment == Moment::ServerInitialized ? 1 : 0);
        EXPECT_TRUE(upstream.toolIds().isEmpty());
        ASSERT_EQ(deadlineTimerOf(*upstream.binder), deadline);
        EXPECT_EQ(deadline->interval(), budget);

        if (moment == Moment::ToolsSyncedUntilTheNextHandshake)
            upstream.http.answerListing(nextListing, upstream.http.tools);
        ASSERT_TRUE(waitForToolCalls(upstream, 2));
        EXPECT_EQ(upstream.http.initializeCount(), 3);
        upstream.http.answerCall(1, "at last");
        EXPECT_EQ(outcomeOf(call).toStdString(), "result: at last");
    }

    for (const bool reconnectedMeanwhile : {false, true}) {
        SCOPED_TRACE(reconnectedMeanwhile);
        bool toolsAreListed = true;
        auto connection = std::make_unique<QObject>();
        BoundUpstream upstream(false);
        McpToolCallRecovery calls(upstream.client, 20s);
        const auto isBound = [&toolsAreListed](const QString &) { return toolsAreListed; };
        const auto reconnect = [&upstream]() {
            upstream.client->connectAndInitialize();
            return waitUntil([&]() { return upstream.client->isInitialized(); });
        };
        const auto first = calls.call("echo", {});
        upstream.http.refuseCall(0);
        ASSERT_TRUE(reconnect());
        const auto second = calls.call("echo", {});
        upstream.http.refuseCall(1);
        ASSERT_TRUE(reconnect());
        upstream.http.onToolCall = [&]() {
            upstream.transport->stop();
            connection.reset();
            toolsAreListed = false;
            if (reconnectedMeanwhile)
                EXPECT_TRUE(reconnect());
        };
        calls.retryWaiting(connection.get(), isBound);
        upstream.http.onToolCall = nullptr;

        EXPECT_EQ(outcomeOf(first).toStdString(), "error: Transport closed");
        EXPECT_FALSE(second.isFinished());
        EXPECT_EQ(upstream.http.callCount(), 3);
        toolsAreListed = true;
        if (!reconnectedMeanwhile) {
            calls.retryWaiting(upstream.client, isBound);
            EXPECT_EQ(upstream.http.callCount(), 3);
            EXPECT_FALSE(second.isFinished()) << "a closed connection must not cost the retry";
            ASSERT_TRUE(reconnect());
        }
        calls.retryWaiting(upstream.client, isBound);
        ASSERT_EQ(upstream.http.callCount(), 4);
        upstream.http.answerCall(3, "second");
        EXPECT_EQ(outcomeOf(second).toStdString(), "result: second");
    }
}

TEST_F(McpStaleSessionRetryTest, AHandshakeTheHostStartsKeepsTheCallWaiting)
{
    enum class Moment { ToolBeingRegistered, ToolsSynced, FirstRetry };
    for (const Moment moment :
         {Moment::ToolBeingRegistered, Moment::ToolsSynced, Moment::FirstRetry}) {
        SCOPED_TRACE(static_cast<int>(moment));
        const int sent = moment == Moment::FirstRetry ? 3 : 1;
        bool started = false;
        BoundUpstream upstream;
        QSignalSpy synced(upstream.binder.get(), &McpToolBinder::toolsSynced);
        const auto handshakeOnce = [&]() {
            if (!std::exchange(started, true))
                upstream.client->connectAndInitialize();
        };
        QFuture<ToolResult> call = upstream.callTool();
        if (moment == Moment::ToolBeingRegistered) {
            QObject::connect(&upstream.registry, &ToolRegistry::toolsChanged, &upstream.http, [&]() {
                if (upstream.registry.tool("srv_echo"))
                    handshakeOnce();
            });
        } else if (moment == Moment::ToolsSynced) {
            QObject::connect(
                upstream.binder.get(), &McpToolBinder::toolsSynced, &upstream.http, handshakeOnce);
        } else {
            QObject::connect(
                upstream.binder.get(), &McpToolBinder::toolsSynced, &upstream.http, [&]() {
                    if (upstream.http.callCount() > 1)
                        return;
                    call = upstream.callTool();
                    upstream.http.refuseCall(1);
                    upstream.http.onToolCall = handshakeOnce;
                });
        }
        upstream.http.refuseCall(0);
        ASSERT_TRUE(waitUntil([&]() { return started && upstream.client->isInitialized(); }));
        pumpEventLoop(50ms);
        EXPECT_EQ(synced.size(), static_cast<int>(moment));
        EXPECT_EQ(upstream.reconnects, moment == Moment::FirstRetry ? 1 : 0);
        EXPECT_EQ(upstream.http.callCount(), sent);
        EXPECT_FALSE(call.isFinished());

        upstream.transport->stop();
        ASSERT_TRUE(waitForToolCalls(upstream, sent + 1));
        upstream.http.answerCall(sent, "at last");
        EXPECT_EQ(outcomeOf(call).toStdString(), "result: at last");
    }
}

TEST_F(McpStaleSessionRetryTest, TheRetryOfACallSendsNoOtherCallThatIsInFlightOrEnded)
{
    enum class Other { InFlight, EndedByAShutdown, EndedWithTheBinder };
    for (const Other other : {Other::InFlight, Other::EndedByAShutdown, Other::EndedWithTheBinder}) {
        SCOPED_TRACE(static_cast<int>(other));
        QFuture<ToolResult> second;
        BoundUpstream upstream;
        const auto first = upstream.callTool();
        QObject::connect(upstream.binder.get(), &McpToolBinder::toolsSynced, &upstream.http, [&]() {
            if (upstream.http.callCount() > 1)
                return;
            second = upstream.callTool();
            if (other == Other::InFlight)
                return;
            upstream.http.refuseCall(1);
            upstream.http.onToolCall = [&]() {
                if (other == Other::EndedByAShutdown)
                    upstream.binder->shutdown();
                else
                    upstream.binder.reset();
            };
        });
        upstream.http.refuseCall(0);
        ASSERT_TRUE(waitForToolCalls(upstream, 3));
        pumpEventLoop(50ms);
        EXPECT_EQ(upstream.http.callCount(), 3);

        upstream.http.answerCall(2, "first");
        if (other == Other::InFlight)
            upstream.http.answerCall(1, "second");
        const bool binderIsGone = other == Other::EndedWithTheBinder;
        EXPECT_EQ(
            outcomeOf(first).toStdString(),
            binderIsGone ? "error: MCP server is gone" : "result: first");
        EXPECT_EQ(
            outcomeOf(second).toStdString(),
            binderIsGone                      ? "error: MCP server is gone"
            : other == Other::EndedByAShutdown ? "error: Shut down"
                                               : "result: second");
    }

    BoundUpstream upstream;
    upstream.http.onToolCall = [&upstream]() { upstream.binder.reset(); };
    EXPECT_EQ(outcomeOf(upstream.callTool()).toStdString(), "error: MCP server is gone");
}

TEST_F(McpStaleSessionRetryTest, AChangedToolListEndsTheWait)
{
    enum class ReconnectAnswered { First, Last, WhileTheOtherIsApplied };
    const QJsonArray withTool{ScriptedUpstream::tool("echo"), ScriptedUpstream::tool("third")};
    const QJsonArray withoutTool{ScriptedUpstream::tool("other")};
    const QJsonArray interrupted{ScriptedUpstream::tool("other"), ScriptedUpstream::tool("echo")};
    const QStringList withToolIds{"srv_echo", "srv_third"};

    for (const ReconnectAnswered order :
         {ReconnectAnswered::First,
          ReconnectAnswered::Last,
          ReconnectAnswered::WhileTheOtherIsApplied}) {
        SCOPED_TRACE(static_cast<int>(order));
        bool answeredInsideTheSlot = false;
        std::function<void()> onNextRegistryChange;
        BoundUpstream upstream;
        QObject::connect(&upstream.registry, &ToolRegistry::toolsChanged, &upstream.http, [&]() {
            if (const auto react = std::exchange(onNextRegistryChange, nullptr))
                react();
        });
        upstream.http.holdListings = true;
        const int ofTheReconnect = upstream.http.listingCount();
        const int ofTheChange = ofTheReconnect + 1;
        const auto call = upstream.callTool();
        upstream.http.refuseCall(0);
        ASSERT_TRUE(waitUntil([&]() { return upstream.http.listingCount() > ofTheReconnect; }));
        EXPECT_FALSE(call.isFinished());

        upstream.reportChangedTools();
        ASSERT_TRUE(waitUntil([&]() { return upstream.http.listingCount() > ofTheChange; }));
        EXPECT_EQ(outcomeOf(call, 0ms).toStdString(), kToolListChanged);

        if (order == ReconnectAnswered::First) {
            upstream.http.answerListing(ofTheReconnect, withTool);
            ASSERT_TRUE(waitUntil([&]() { return upstream.toolIds() == withToolIds; }));
            upstream.http.answerListing(ofTheChange, withoutTool);
            ASSERT_TRUE(waitUntil([&]() { return upstream.toolIds() == QStringList{"srv_other"}; }));
        } else if (order == ReconnectAnswered::Last) {
            upstream.http.answerListing(ofTheChange, withoutTool);
            ASSERT_TRUE(waitUntil([&]() { return upstream.toolIds() == QStringList{"srv_other"}; }));
            upstream.http.answerListing(ofTheReconnect, withTool);
        } else {
            onNextRegistryChange = [&]() {
                upstream.http.answerListing(ofTheReconnect, withTool);
                answeredInsideTheSlot = waitForReconnect(upstream);
            };
            upstream.http.answerListing(ofTheChange, interrupted);
            ASSERT_TRUE(waitUntil([&]() { return answeredInsideTheSlot; }));
        }
        ASSERT_TRUE(waitForReconnect(upstream));
        pumpEventLoop(50ms);
        EXPECT_EQ(
            upstream.toolIds(),
            order == ReconnectAnswered::First ? QStringList{"srv_other"} : withToolIds);
        EXPECT_EQ(upstream.http.callCount(), 1);

        upstream.http.holdListings = false;
        upstream.http.tools = withTool;
        upstream.reportChangedTools();
        ASSERT_TRUE(waitUntil([&]() { return upstream.toolIds() == withToolIds; }));
        const auto later = upstream.callTool();
        upstream.http.refuseCall(1);
        ASSERT_TRUE(waitForToolCalls(upstream, 3));
        upstream.reportChangedTools();
        EXPECT_FALSE(later.isFinished()) << "only waiting calls end, not those in flight";
        upstream.http.answerCall(2, "retried");
        EXPECT_EQ(outcomeOf(later).toStdString(), "result: retried");
    }

#if QT_VERSION >= QT_VERSION_CHECK(6, 0, 0)
    bool refreshedMeanwhile = false;
    QFuture<ToolResult> second;
    BoundUpstream upstream;
    auto first = upstream.callTool();
    QObject::connect(upstream.binder.get(), &McpToolBinder::toolsSynced, &upstream.http, [&]() {
        if (std::exchange(upstream.http.holdListings, true))
            return;
        second = upstream.callTool();
        upstream.http.refuseCall(1);
    });
    upstream.http.refuseCall(0);
    ASSERT_TRUE(waitUntil([&]() { return upstream.http.listingCount() == 3; }));
    EXPECT_FALSE(first.isFinished());
    EXPECT_FALSE(second.isFinished());
    first.then([&](const ToolResult &) {
        upstream.http.answerListing(2, upstream.http.tools);
        refreshedMeanwhile = waitForReconnect(upstream);
    });

    upstream.reportChangedTools();

    EXPECT_TRUE(refreshedMeanwhile);
    EXPECT_EQ(outcomeOf(first, 0ms).toStdString(), kToolListChanged);
    EXPECT_EQ(outcomeOf(second, 0ms).toStdString(), kToolListChanged);
    EXPECT_EQ(upstream.http.callCount(), 2);
#endif
}

TEST_F(McpStaleSessionRetryTest, AReconnectDuringAChangeOfTheToolsDoesNotRetryTheCall)
{
    enum class Reconnect { WhollyInAnEarlierSlot, EndsInAnEarlierSlot, EndsWhileTheChangeIsListed };
    for (const Reconnect reconnect :
         {Reconnect::WhollyInAnEarlierSlot,
          Reconnect::EndsInAnEarlierSlot,
          Reconnect::EndsWhileTheChangeIsListed}) {
        SCOPED_TRACE(static_cast<int>(reconnect));
        int heldListing = 0;
        bool reconnected = false;
        std::function<void()> onNextChange;
        BoundUpstream upstream;
        reactBeforeTheBinder(upstream, [&onNextChange]() {
            if (const auto react = std::exchange(onNextChange, nullptr))
                react();
        });
        const auto endTheReconnect = [&]() {
            if (heldListing > 0)
                upstream.http.answerListing(heldListing, upstream.http.tools);
            reconnected = waitForReconnect(upstream);
        };
        const auto call = upstream.callTool();
        upstream.http.refuseCall(0);
        if (reconnect != Reconnect::WhollyInAnEarlierSlot) {
            const int next = upstream.http.listingCount();
            upstream.http.holdListings = true;
            ASSERT_TRUE(waitUntil([&]() { return upstream.http.listingCount() > next; }));
            heldListing = next;
        }
        if (reconnect == Reconnect::EndsWhileTheChangeIsListed)
            upstream.http.onHeldListing = endTheReconnect;
        else
            onNextChange = endTheReconnect;

        upstream.reportChangedTools();

        EXPECT_TRUE(reconnected);
        EXPECT_EQ(outcomeOf(call, 0ms).toStdString(), kToolListChanged);
        EXPECT_EQ(upstream.http.callCount(), 1);
    }
}

TEST_F(McpStaleSessionRetryTest, ACallRefusedAfterAChangeOfTheToolsIsRetried)
{
    bool refusedMeanwhile = false;
    BoundUpstream upstream;
    reactBeforeTheBinder(upstream, [&]() {
        if (!std::exchange(refusedMeanwhile, true))
            upstream.http.refuseCall(0);
    });
    const auto call = upstream.callTool();
    upstream.reportChangedTools();
    EXPECT_TRUE(refusedMeanwhile);
    ASSERT_TRUE(waitForToolCalls(upstream, 2)) << "the call did not wait when the tools changed";
    upstream.http.answerCall(1, "retried");
    EXPECT_EQ(outcomeOf(call).toStdString(), "result: retried");
}

TEST_F(McpStaleSessionRetryTest, AChangedToolListMayDestroyTheConnectionThatReportsIt)
{
    enum class Route { ListenStream, ReplyStream, ReplyBody };
    const QByteArray notification
        = QJsonDocument(BoundUpstream::changedToolsNotification()).toJson(QJsonDocument::Compact);
    const QByteArray twoEvents = QByteArray("data: " + notification + "\n\n").repeated(2);
#if QT_VERSION >= QT_VERSION_CHECK(6, 0, 0)
    const QList<bool> destroyedByTheCaller{false, true};
#else
    const QList<bool> destroyedByTheCaller{false};
#endif

    for (const Route route : {Route::ListenStream, Route::ReplyStream, Route::ReplyBody}) {
        for (const bool byTheCaller : destroyedByTheCaller) {
            SCOPED_TRACE(static_cast<int>(route));
            SCOPED_TRACE(byTheCaller);
            BoundUpstream upstream;
            upstream.transport->setParent(upstream.binder.get());
            upstream.client->setParent(upstream.binder.get());
            upstream.http.acceptListening = true;
            upstream.http.holdListings = true;
            const int ofTheReconnect = upstream.http.listingCount();
            auto call = upstream.callTool();
            upstream.http.refuseCall(0);
            ASSERT_TRUE(waitUntil([&]() { return upstream.http.listingCount() > ofTheReconnect; }));
            ASSERT_NE(upstream.http.listenStream(), nullptr);
            EXPECT_FALSE(call.isFinished());

            const auto destroyBinder = [&upstream]() { upstream.binder.reset(); };
            if (byTheCaller) {
#if QT_VERSION >= QT_VERSION_CHECK(6, 0, 0)
                call.then([destroyBinder](const ToolResult &) { destroyBinder(); });
#endif
            } else {
                QObject::connect(
                    upstream.client, &McpClient::toolsChanged, &upstream.http, destroyBinder);
            }
            FakeHttpStream *listing = upstream.http.listingStream(ofTheReconnect);
            if (route == Route::ListenStream) {
                upstream.http.listenStream()->sendHeaders();
                upstream.http.listenStream()->sendChunk(twoEvents);
            } else if (route == Route::ReplyStream) {
                listing->sendAll(twoEvents);
            } else {
                listing->sendHeaders(200, {{"Content-Type", "application/json"}});
                listing->sendChunk(notification);
                listing->sendFinished();
            }

            EXPECT_FALSE(upstream.binder);
            EXPECT_FALSE(upstream.client);
            EXPECT_FALSE(upstream.transport);
            EXPECT_EQ(outcomeOf(call, 0ms).toStdString(), kToolListChanged);
            EXPECT_EQ(upstream.http.callCount(), 1);
        }
    }
}
