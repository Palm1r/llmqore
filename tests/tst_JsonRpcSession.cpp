// Copyright (C) 2026 Petr Mironychev
// SPDX-License-Identifier: MIT

#include <gtest/gtest.h>

#include <memory>
#include <optional>
#include <type_traits>
#include <utility>

#include <QCoreApplication>
#include <QDeadlineTimer>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QPromise>
#include <QSignalSpy>

#include <LLMQore/AcpClient.hpp>
#include <LLMQore/FutureUtils.hpp>
#include <LLMQore/JsonRpcSession.hpp>
#include <LLMQore/McpClient.hpp>
#include <LLMQore/ProtocolPeer.hpp>
#include <LLMQore/RpcExceptions.hpp>
#include <LLMQore/RpcPipeTransport.hpp>

#include "LoopbackHarness.hpp"
#include "TestHelpers.hpp"

using namespace LLMQore;
using LLMQoreTest::SessionPair;

namespace {

class JsonRpcSessionTest : public ::testing::Test
{
protected:
    void SetUp() override
    {
        if (!QCoreApplication::instance()) {
            static int argc = 1;
            static char arg0[] = "tst_JsonRpcSession";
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

QString failureOf(QFuture<QJsonValue> future, std::chrono::milliseconds timeout = kDefaultWaitTimeout)
{
    if (!future.isFinished()) {
        QEventLoop loop;
        QFutureWatcher<QJsonValue> watcher;
        QObject::connect(
            &watcher, &QFutureWatcher<QJsonValue>::finished, &loop, &QEventLoop::quit);
        watcher.setFuture(future);
        QTimer::singleShot(timeout, &loop, &QEventLoop::quit);
        loop.exec();
    }

    if (!future.isFinished())
        return QStringLiteral("<never finished>");

    try {
        future.result();
    } catch (const Rpc::JsonRpcException &e) {
        return e.message();
    } catch (const std::exception &e) {
        return QString::fromUtf8(e.what());
    }
    return {};
}

class HeldAnswer
{
public:
    LLMQore::Rpc::JsonRpcSession::RequestHandler handler()
    {
        return [this](const QJsonObject &) -> QFuture<QJsonValue> {
            auto promise = std::make_shared<QPromise<QJsonValue>>();
            promise->start();
            m_promises.append(promise);
            return promise->future();
        };
    }

    void releaseAll()
    {
        for (auto &promise : m_promises) {
            promise->addResult(QJsonValue(QJsonObject{}));
            promise->finish();
        }
        m_promises.clear();
    }

private:
    QList<std::shared_ptr<QPromise<QJsonValue>>> m_promises;
};

class RecordingTransport : public Rpc::Transport
{
public:
    void start() override { m_open = true; }
    void stop() override
    {
        if (!m_open)
            return;
        m_open = false;
        emit closed();
    }
    bool isOpen() const override { return m_open; }
    void send(const QJsonObject &message) override { sent.append(message); }
    void abandon(const QString &requestId) override { abandoned.append(requestId); }

    QList<QJsonObject> notificationsOf(const QString &method) const
    {
        QList<QJsonObject> found;
        for (const QJsonObject &message : sent) {
            if (!message.contains("id") && message.value("method").toString() == method)
                found.append(message);
        }
        return found;
    }

    QList<QJsonObject> sent;
    QStringList abandoned;

private:
    bool m_open = false;
};

template<typename Client>
class ProtocolPeerTest : public JsonRpcSessionTest
{
protected:
    RecordingTransport transport;

    QJsonValue proposedVersion() const
    {
        return transport.sent.last().value("params").toObject().value("protocolVersion");
    }

    void answerInitialize(const QJsonValue &version)
    {
        const QJsonObject reply{
            {"jsonrpc", "2.0"},
            {"id", transport.sent.last().value("id")},
            {"result", QJsonObject{{"protocolVersion", version}}},
        };
        emit transport.messageReceived(reply);
    }

    void rejectVersion()
    {
        answerInitialize(proposedVersion().isString() ? QJsonValue("2099-01-01") : QJsonValue(42));
    }

    template<typename Signal>
    void checkDestruction(Signal signal)
    {
        auto client = std::make_unique<Client>(&transport);
        QObject::connect(client.get(), signal, &transport, [&client]() { client.reset(); });
        const auto init = client->connectAndInitialize();
        rejectVersion();
        EXPECT_THROW(waitForFuture(init), Rpc::ProtocolError);
        EXPECT_FALSE(client);
        EXPECT_FALSE(transport.isOpen());
    }
};

using ProtocolClients = ::testing::Types<Mcp::McpClient, Acp::AcpClient>;
TYPED_TEST_SUITE(ProtocolPeerTest, ProtocolClients);

TYPED_TEST(ProtocolPeerTest, DisconnectedCanDestroyTheClientDuringVersionRejection)
{
    this->checkDestruction(&TypeParam::disconnected);
}

TYPED_TEST(ProtocolPeerTest, ErrorOccurredCanDestroyTheClientDuringVersionRejection)
{
    this->checkDestruction(&TypeParam::errorOccurred);
}

TYPED_TEST(ProtocolPeerTest, ARejectedHandshakeNeverEnablesRequests)
{
    TypeParam client(&this->transport);
    const auto init = client.connectAndInitialize();
    this->rejectVersion();
    const QDeadlineTimer deadline(kDefaultWaitTimeout);
    while (!init.isFinished() && !deadline.hasExpired()) {
        QCoreApplication::sendPostedEvents();
        if constexpr (std::is_same_v<TypeParam, Mcp::McpClient>)
            client.callTool(QStringLiteral("echo"), {});
        else
            client.newSession({});
        ASSERT_EQ(this->transport.sent.size(), 1);
        ASSERT_FALSE(client.isInitialized());
    }
    ASSERT_TRUE(init.isFinished());
    EXPECT_THROW(init.result(), Rpc::ProtocolError);
}

TYPED_TEST(ProtocolPeerTest, APreviousReplyCannotCloseOrInitializeAReconnectedClient)
{
    for (const bool supported : {true, false}) {
        SCOPED_TRACE(supported);
        TypeParam client(&this->transport);
        int initialized = 0;
        QObject::connect(&client, &TypeParam::initialized, &client, [&]() { ++initialized; });
        QSignalSpy errors(&client, &TypeParam::errorOccurred);
        const auto first = client.connectAndInitialize();
        if (supported)
            this->answerInitialize(this->proposedVersion());
        else
            this->rejectVersion();
        this->transport.stop();
        const auto second = client.connectAndInitialize();
        ASSERT_THROW(waitForFuture(first), Rpc::TransportError);
        ASSERT_TRUE(this->transport.isOpen());
        EXPECT_FALSE(client.isInitialized());
        EXPECT_EQ(initialized, 0);
        EXPECT_TRUE(errors.isEmpty());
        ASSERT_EQ(this->transport.sent.last().value("method").toString(), "initialize");
        this->answerInitialize(this->proposedVersion());
        EXPECT_NO_THROW(waitForFuture(second));
        EXPECT_EQ(initialized, 1);
        EXPECT_TRUE(client.isInitialized());
        client.shutdown();
    }
}

TYPED_TEST(ProtocolPeerTest, ANewHandshakeSupersedesAQueuedRejectionOnTheSameTransport)
{
    TypeParam client(&this->transport);
    const auto first = client.connectAndInitialize();
    this->rejectVersion();
    const auto second = client.connectAndInitialize();
    this->answerInitialize(this->proposedVersion());

    EXPECT_THROW(waitForFuture(first), Rpc::TransportError);
    EXPECT_NO_THROW(waitForFuture(second));
    EXPECT_TRUE(this->transport.isOpen());
    EXPECT_TRUE(client.isInitialized());
}

TYPED_TEST(ProtocolPeerTest, ANewHandshakeFinishesTheUnansweredAttempt)
{
    TypeParam client(&this->transport);
    QSignalSpy errors(&client, &TypeParam::errorOccurred);
    auto first = client.connectAndInitialize();
    ASSERT_EQ(this->transport.sent.size(), 1);
    const auto firstId = this->transport.sent.first().value("id").toString();
    const auto second = client.connectAndInitialize();
    QCoreApplication::sendPostedEvents();

    ASSERT_TRUE(first.isFinished());
    EXPECT_THROW(first.waitForFinished(), Rpc::TransportError);
    EXPECT_FALSE(second.isFinished());
    EXPECT_TRUE(errors.isEmpty());
    ASSERT_EQ(this->transport.sent.size(), 2);
    EXPECT_EQ(this->transport.abandoned, QStringList{firstId});
    this->answerInitialize(this->proposedVersion());
    EXPECT_NO_THROW(waitForFuture(second));
    EXPECT_TRUE(client.isInitialized());
}

TYPED_TEST(ProtocolPeerTest, RejectingARetryCanDestroyTheClientWithAnUnansweredAttempt)
{
    auto client = std::make_unique<TypeParam>(&this->transport);
    QObject::connect(client.get(), &TypeParam::disconnected, &this->transport, [&client]() {
        client.reset();
    });
    auto first = client->connectAndInitialize();
    const auto second = client->connectAndInitialize();
    this->rejectVersion();

    EXPECT_THROW(waitForFuture(second), Rpc::ProtocolError);
    EXPECT_FALSE(client);
    ASSERT_TRUE(first.isFinished());
    EXPECT_THROW(first.waitForFinished(), Rpc::TransportError);
}

TYPED_TEST(ProtocolPeerTest, DestroyingTheClientOnDisconnectFinishesThePendingHandshake)
{
    auto client = std::make_unique<TypeParam>(&this->transport);
    QObject::connect(client.get(), &TypeParam::disconnected, &this->transport, [&client]() {
        client.reset();
    });
    auto init = client->connectAndInitialize();
    this->transport.stop();
    QCoreApplication::sendPostedEvents();

    EXPECT_FALSE(client);
    ASSERT_TRUE(init.isFinished());
    EXPECT_THROW(init.waitForFinished(), Rpc::TransportError);
}

TYPED_TEST(ProtocolPeerTest, ClosingDuringHandshakeReportsTheFailureOnce)
{
    TypeParam client(&this->transport);
    QSignalSpy errors(&client, &TypeParam::errorOccurred);
    QSignalSpy disconnected(&client, &TypeParam::disconnected);
    const auto init = client.connectAndInitialize();
    this->transport.stop();

    EXPECT_THROW(waitForFuture(init), Rpc::TransportError);
    EXPECT_EQ(disconnected.size(), 1);
    EXPECT_EQ(errors.size(), 1);
    EXPECT_FALSE(client.isInitialized());
}

TYPED_TEST(ProtocolPeerTest, ClosingAfterATransportErrorDoesNotReportItTwice)
{
    TypeParam client(&this->transport);
    QSignalSpy errors(&client, &TypeParam::errorOccurred);
    const auto init = client.connectAndInitialize();
    const QString reason = QStringLiteral("Connection lost");
    emit this->transport.errorOccurred(reason);
    this->transport.stop();

    EXPECT_THROW(waitForFuture(init), Rpc::TransportError);
    ASSERT_EQ(errors.size(), 1);
    EXPECT_EQ(errors.first().first().toString(), reason);
}

TYPED_TEST(ProtocolPeerTest, DisconnectedCanRestartInitializationAfterVersionRejection)
{
    TypeParam client(&this->transport);
    decltype(client.connectAndInitialize()) retry;
    QObject::connect(&client, &TypeParam::disconnected, &client, [&]() {
        retry = client.connectAndInitialize();
    });
    const auto first = client.connectAndInitialize();
    this->rejectVersion();
    ASSERT_THROW(waitForFuture(first), Rpc::ProtocolError);
    ASSERT_EQ(this->transport.sent.size(), 2);
    ASSERT_TRUE(this->transport.isOpen());
    EXPECT_FALSE(client.isInitialized());
    this->answerInitialize(this->proposedVersion());
    EXPECT_NO_THROW(waitForFuture(retry));
    EXPECT_TRUE(client.isInitialized());
}

TYPED_TEST(ProtocolPeerTest, InitializedCanDestroyTheClientAndStillReturnTheResult)
{
    auto client = std::make_unique<TypeParam>(&this->transport);
    QObject::connect(client.get(), &TypeParam::initialized, &this->transport, [&client]() {
        client.reset();
    });
    const auto init = client->connectAndInitialize();
    const auto proposed = this->proposedVersion();
    this->answerInitialize(proposed);
    const auto reply = waitForFuture(init);
    EXPECT_FALSE(client);
    EXPECT_EQ(reply.toJson().value("protocolVersion"), proposed);
}

} // namespace

TEST_F(JsonRpcSessionTest, ClosingDuringInitializedNotificationReportsTheFailureOnce)
{
    class ClosingTransport : public RecordingTransport
    {
    public:
        void send(const QJsonObject &message) override
        {
            RecordingTransport::send(message);
            if (message.value("method").toString() == "notifications/initialized")
                stop();
        }
    } transport;
    Mcp::McpClient client(&transport);
    QSignalSpy errors(&client, &Mcp::McpClient::errorOccurred);
    QSignalSpy disconnected(&client, &Mcp::McpClient::disconnected);
    const auto init = client.connectAndInitialize();
    ASSERT_EQ(transport.sent.size(), 1);
    const auto request = transport.sent.first();
    const auto version = request.value("params").toObject().value("protocolVersion");
    emit transport.messageReceived({
        {"jsonrpc", "2.0"},
        {"id", request.value("id")},
        {"result", QJsonObject{{"protocolVersion", version}}},
    });

    EXPECT_THROW(waitForFuture(init), Rpc::TransportError);
    EXPECT_EQ(errors.size(), 1);
    EXPECT_EQ(disconnected.size(), 1);
    EXPECT_FALSE(client.isInitialized());
}

TEST_F(JsonRpcSessionTest, HandshakePreservesRemoteErrorDetails)
{
    RecordingTransport transport;
    Rpc::ProtocolPeer peer(&transport);
    QSignalSpy errors(&peer, &Rpc::ProtocolPeer::errorOccurred);
    const auto init = peer.handshake(QStringLiteral("initialize"), {}, kDefaultWaitTimeout);
    ASSERT_EQ(transport.sent.size(), 1);
    const QJsonObject data{{"field", "capabilities"}};
    const QJsonObject error{
        {"code", Rpc::ErrorCode::InvalidParams},
        {"message", "Invalid capabilities"},
        {"data", data},
    };
    emit transport.messageReceived(
        {{"jsonrpc", "2.0"}, {"id", transport.sent.first().value("id")}, {"error", error}});

    try {
        waitForFuture(init);
        FAIL() << "Expected Rpc::RemoteError";
    } catch (const Rpc::RemoteError &e) {
        EXPECT_EQ(e.code(), Rpc::ErrorCode::InvalidParams);
        EXPECT_EQ(e.remoteMessage(), QStringLiteral("Invalid capabilities"));
        EXPECT_EQ(e.data().toObject(), data);
        ASSERT_EQ(errors.size(), 1);
        EXPECT_EQ(errors.first().first().toString(), e.message());
    }
    EXPECT_FALSE(peer.isInitialized());
}

TEST_F(JsonRpcSessionTest, HandshakePreservesTransportError)
{
    RecordingTransport transport;
    Rpc::ProtocolPeer peer(&transport);
    QSignalSpy errors(&peer, &Rpc::ProtocolPeer::errorOccurred);
    const auto init = peer.handshake(QStringLiteral("initialize"), {}, kDefaultWaitTimeout);
    ASSERT_EQ(transport.sent.size(), 1);
    const QString reason = QStringLiteral("Send failed");
    emit transport.sendFailed(transport.sent.first(), reason);

    EXPECT_THROW(waitForFuture(init), Rpc::TransportError);
    ASSERT_EQ(errors.size(), 1);
    EXPECT_EQ(errors.first().first().toString(), reason);
    EXPECT_FALSE(peer.isInitialized());
}

TEST_F(JsonRpcSessionTest, HandshakePreservesTimeoutError)
{
    RecordingTransport transport;
    Rpc::ProtocolPeer peer(&transport);
    QSignalSpy errors(&peer, &Rpc::ProtocolPeer::errorOccurred);
    const auto init
        = peer.handshake(QStringLiteral("initialize"), {}, std::chrono::milliseconds(1));

    EXPECT_THROW(waitForFuture(init), Rpc::TimeoutError);
    EXPECT_EQ(errors.size(), 1);
    EXPECT_FALSE(peer.isInitialized());
}

TYPED_TEST(ProtocolPeerTest, AGatedRequestReportsTheIdItWasSentWith)
{
    const auto timeout = std::chrono::seconds(5);
    const QJsonObject params{{"name", "echo"}};
    TypeParam client(&this->transport);
    const auto init = client.connectAndInitialize();

    auto early = client.peer()->requestWithId(QStringLiteral("tools/call"), params, timeout);
    EXPECT_TRUE(early.requestId.isEmpty());
    ASSERT_TRUE(early.future.isFinished());
    EXPECT_THROW(early.future.waitForFinished(), Rpc::ProtocolError);
    EXPECT_EQ(this->transport.sent.size(), 1) << "only initialize may go out before the handshake";

    this->answerInitialize(this->proposedVersion());
    ASSERT_TRUE(endsWithOneResult(init));
    const auto request = client.peer()->requestWithId(QStringLiteral("tools/call"), params, timeout);
    const QJsonObject sent = this->transport.sent.last();
    EXPECT_EQ(sent.value("method").toString().toStdString(), "tools/call");
    EXPECT_FALSE(request.requestId.isEmpty());
    EXPECT_EQ(sent.value("id"), QJsonValue(request.requestId));
    EXPECT_EQ(sent.value("params").toObject(), params) << "no _meta may be added";
}

TEST_F(JsonRpcSessionTest, ATimedOutRequestIsCancelledAndAbandoned)
{
    RecordingTransport transport;
    transport.start();
    Rpc::JsonRpcSession session(&transport);

    const QString error = failureOf(
        session.sendRequest(QStringLiteral("slow"), {}, std::chrono::milliseconds(50)));
    ASSERT_TRUE(error.contains(QStringLiteral("timed out"), Qt::CaseInsensitive))
        << qPrintable(error);

    ASSERT_FALSE(transport.sent.isEmpty());
    const QString id = transport.sent.first().value("id").toString();
    const QList<QJsonObject> cancelled
        = transport.notificationsOf(QLatin1String(Rpc::Method::Cancelled));
    ASSERT_EQ(cancelled.size(), 1)
        << "the peer must be told to stop working on a timed-out request";
    const QJsonObject params = cancelled.first().value("params").toObject();
    EXPECT_EQ(params.value("requestId").toString().toStdString(), id.toStdString());
    EXPECT_EQ(params.value("reason").toString().toStdString(), "Request timed out");
    EXPECT_EQ(transport.abandoned, QStringList{id}) << "the transport must stop waiting too";
}

TEST_F(JsonRpcSessionTest, ATimedOutInitializeIsAbandonedButNeverCancelled)
{
    RecordingTransport transport;
    transport.start();
    Rpc::JsonRpcSession session(&transport);

    const QString error = failureOf(
        session.sendRequest(QStringLiteral("initialize"), {}, std::chrono::milliseconds(50)));
    ASSERT_TRUE(error.contains(QStringLiteral("timed out"), Qt::CaseInsensitive))
        << qPrintable(error);

    EXPECT_TRUE(transport.notificationsOf(QLatin1String(Rpc::Method::Cancelled)).isEmpty())
        << "initialize must not be cancelled by clients";
    ASSERT_FALSE(transport.sent.isEmpty());
    EXPECT_EQ(transport.abandoned, QStringList{transport.sent.first().value("id").toString()});
}

TEST_F(JsonRpcSessionTest, CancellingAnOutgoingRequestAbandonsIt)
{
    RecordingTransport transport;
    transport.start();
    Rpc::JsonRpcSession session(&transport);

    const auto call = session.sendCancellableRequest(QStringLiteral("slow"));
    session.cancelRequest(call.requestId, QStringLiteral("user pressed stop"));

    EXPECT_FALSE(failureOf(call.future).isEmpty());
    EXPECT_EQ(transport.abandoned, QStringList{call.requestId});
}

TEST_F(JsonRpcSessionTest, ARequestThatIsNeverAnsweredFailsWithATimeout)
{
    SessionPair pair;
    HeldAnswer held;
    pair.remote->setRequestHandler(QStringLiteral("slow"), held.handler());

    const QString error = failureOf(
        pair.local->sendRequest(QStringLiteral("slow"), {}, std::chrono::milliseconds(150)));

    EXPECT_TRUE(error.contains(QStringLiteral("timed out"), Qt::CaseInsensitive))
        << "a request left unanswered must fail on its own timer, not hang: "
        << qPrintable(error);

    held.releaseAll();
}

TEST_F(JsonRpcSessionTest, AbortPendingFailsEveryOutstandingRequest)
{
    SessionPair pair;
    HeldAnswer held;
    pair.remote->setRequestHandler(QStringLiteral("slow"), held.handler());

    QFuture<QJsonValue> first
        = pair.local->sendRequest(QStringLiteral("slow"), {}, std::chrono::seconds(30));
    QFuture<QJsonValue> second
        = pair.local->sendRequest(QStringLiteral("slow"), {}, std::chrono::seconds(30));

    pair.local->abortPending(QStringLiteral("going away"));

    EXPECT_EQ(failureOf(first), QStringLiteral("going away"));
    EXPECT_EQ(failureOf(second), QStringLiteral("going away"))
        << "abortPending must reach every request, not just the first";

    held.releaseAll();
}

TEST_F(JsonRpcSessionTest, ClosingTheTransportFailsPendingRequests)
{
    SessionPair pair;
    HeldAnswer held;
    pair.remote->setRequestHandler(QStringLiteral("slow"), held.handler());

    QFuture<QJsonValue> pending
        = pair.local->sendRequest(QStringLiteral("slow"), {}, std::chrono::seconds(30));

    pair.localTransport->stop();

    EXPECT_FALSE(failureOf(pending).isEmpty())
        << "a request whose transport died must not stay pending forever";

    held.releaseAll();
}

TEST_F(JsonRpcSessionTest, ReusingAnIdAfterReconnectDropsTheOldReply)
{
    RecordingTransport transport;
    transport.start();
    Rpc::JsonRpcSession session(&transport);
    HeldAnswer held;
    session.setRequestHandler("read", held.handler());
    const QJsonObject request{{"jsonrpc", "2.0"}, {"id", 1}, {"method", "read"}};
    emit transport.messageReceived(request);
    transport.stop();

    transport.start();
    session.setRequestHandler("read", [](const QJsonObject &) {
        return readyFuture<QJsonValue>(QStringLiteral("new"));
    });
    emit transport.messageReceived(request);
    held.releaseAll();
    QCoreApplication::processEvents();

    ASSERT_EQ(transport.sent.size(), 1);
    EXPECT_EQ(transport.sent.first().value("result").toString(), QStringLiteral("new"));
}

TEST_F(JsonRpcSessionTest, AFailedSendFailsItsRequestAtOnce)
{
    SessionPair pair;
    HeldAnswer held;
    pair.remote->setRequestHandler(QStringLiteral("slow"), held.handler());

    const auto request = pair.local->sendCancellableRequest(
        QStringLiteral("slow"), {}, std::chrono::seconds(30));
    const QJsonObject sent{{"jsonrpc", "2.0"}, {"id", request.requestId}, {"method", "slow"}};

    emit pair.localTransport->sendFailed(sent, QStringLiteral("HTTP 503: upstream down"));

    const QString failure = failureOf(request.future, std::chrono::milliseconds(500));
    EXPECT_EQ(failure, QStringLiteral("HTTP 503: upstream down"))
        << "the request must fail with the transport's reason, not wait for its timer, got "
        << qPrintable(failure);

    bool isTransportError = false;
    if (request.future.isFinished()) {
        try {
            request.future.result();
        } catch (const Rpc::TransportError &) {
            isTransportError = true;
        } catch (...) {
        }
    }
    EXPECT_TRUE(isTransportError) << "a failed send is the transport's failure, not the peer's";

    held.releaseAll();
}

TEST_F(JsonRpcSessionTest, CancellingAnOutgoingRequestTellsThePeerAndDropsTheAnswer)
{
    SessionPair pair;

    QStringList cancelledIds;
    pair.remote->setNotificationHandler(
        QLatin1String(Rpc::Method::Cancelled), [&cancelledIds](const QJsonObject &params) {
            cancelledIds << params.value(QStringLiteral("requestId")).toString();
        });
    HeldAnswer held;
    pair.remote->setRequestHandler(QStringLiteral("slow"), held.handler());

    Rpc::JsonRpcSession::CancellableRequest call
        = pair.local->sendCancellableRequest(QStringLiteral("slow"));
    ASSERT_FALSE(call.requestId.isEmpty());

    pair.local->cancelRequest(call.requestId, QStringLiteral("user pressed stop"));

    EXPECT_FALSE(failureOf(call.future).isEmpty()) << "the caller's future must not stay open";
    pumpEventLoop(std::chrono::milliseconds(50));
    EXPECT_EQ(cancelledIds, QStringList{call.requestId})
        << "the peer must be told to stop working";

    held.releaseAll();
}

TEST_F(JsonRpcSessionTest, AnIncomingRequestIsReportedAsCancelledToItsHandler)
{
    SessionPair pair;

    auto workPromise = std::make_shared<QPromise<QJsonValue>>();
    pair.remote->setRequestHandler(
        QStringLiteral("slow"), [&](const QJsonObject &) -> QFuture<QJsonValue> {
            workPromise->start();
            return workPromise->future();
        });

    Rpc::JsonRpcSession::CancellableRequest call
        = pair.local->sendCancellableRequest(QStringLiteral("slow"));
    pumpEventLoop(std::chrono::milliseconds(50));

    pair.local->cancelRequest(call.requestId);
    pumpEventLoop(std::chrono::milliseconds(50));

    EXPECT_TRUE(pair.remote->isRequestCancelled(call.requestId))
        << "a handler must be able to notice that its caller walked away";

    workPromise->addResult(QJsonValue(QJsonObject{}));
    workPromise->finish();
    pumpEventLoop(std::chrono::milliseconds(50));

    EXPECT_FALSE(failureOf(call.future).isEmpty());
}

TEST_F(JsonRpcSessionTest, CancellingOneRequestLeavesASharedHandlerFutureAlone)
{
    SessionPair pair;
    QStringList answeredIds;
    QObject::connect(
        pair.localTransport,
        &Rpc::Transport::messageReceived,
        pair.localTransport,
        [&answeredIds](const QJsonObject &message) {
            answeredIds << message.value("id").toString();
        });
    QPromise<QJsonValue> work;
    work.start();
    const QFuture<QJsonValue> shared = work.future();
    int handled = 0;
    pair.remote->setRequestHandler(QStringLiteral("shared"), [&](const QJsonObject &) {
        ++handled;
        return shared;
    });
    const auto first = pair.local->sendCancellableRequest(QStringLiteral("shared"));
    const auto second = pair.local->sendCancellableRequest(QStringLiteral("shared"));
    ASSERT_TRUE(waitUntil([&]() { return handled == 2; }));

    pair.local->cancelRequest(first.requestId);
    ASSERT_TRUE(waitUntil([&]() { return pair.remote->isRequestCancelled(first.requestId); }));
    EXPECT_FALSE(shared.isCanceled()) << "the other request still waits for this future";

    work.addResult(QJsonValue(QStringLiteral("done")));
    work.finish();
    ASSERT_TRUE(endsWithOneResult(second.future));
    EXPECT_EQ(second.future.result().toString().toStdString(), "done");
    ASSERT_TRUE(waitUntil([&]() { return !pair.remote->isRequestCancelled(first.requestId); }));
    EXPECT_EQ(answeredIds, QStringList{second.requestId});
}

TEST_F(JsonRpcSessionTest, ANotificationHandlerMayReplaceItsSession)
{
    bool replaced = false;
    QStringList reportedByTheNewSession;
    const auto [near, far] = Rpc::PipeTransport::createPair();
    const std::unique_ptr<Rpc::PipeTransport> transport(near);
    const std::unique_ptr<Rpc::PipeTransport> peer(far);
    std::optional<Rpc::JsonRpcSession> session(std::in_place, transport.get());
    const auto replaceInPlace = [&]() {
        session.emplace(transport.get());
        QObject::connect(
            &*session,
            &Rpc::JsonRpcSession::notificationReceived,
            &*session,
            [&](const QString &method) { reportedByTheNewSession << method; });
        replaced = true;
    };
    session->setNotificationHandler(
        QStringLiteral("replace"), [&replaceInPlace](const QJsonObject &) { replaceInPlace(); });
    transport->start();
    peer->start();

    peer->send({{"jsonrpc", "2.0"}, {"method", "replace"}});
    ASSERT_TRUE(waitUntil([&]() { return replaced; }));
    peer->send({{"jsonrpc", "2.0"}, {"method", "next"}});
    ASSERT_TRUE(waitUntil([&]() { return !reportedByTheNewSession.isEmpty(); }));
    EXPECT_EQ(reportedByTheNewSession, QStringList{"next"});
}

TEST_F(JsonRpcSessionTest, ARequestCancelledBeforeItsMethodIsLookedUpGetsNoError)
{
    bool cancelledMeanwhile = false;
    SessionPair pair;
    QStringList answeredIds;
    QObject::connect(
        pair.localTransport,
        &Rpc::Transport::messageReceived,
        pair.localTransport,
        [&answeredIds](const QJsonObject &message) {
            answeredIds << message.value("id").toString();
        });
    QObject::connect(
        pair.remote,
        &Rpc::JsonRpcSession::incomingRequest,
        pair.remote,
        [&](const QString &method) {
            if (method == QLatin1String("unknown"))
                cancelledMeanwhile = waitUntil([&]() { return pair.remote->isRequestCancelled("7"); });
        });

    pair.localTransport->send({{"jsonrpc", "2.0"}, {"id", "7"}, {"method", "unknown"}});
    pair.localTransport->send(
        {{"jsonrpc", "2.0"},
         {"method", Rpc::Method::Cancelled},
         {"params", QJsonObject{{"requestId", "7"}}}});
    ASSERT_TRUE(waitUntil([&]() { return cancelledMeanwhile; }));

    pair.localTransport->send({{"jsonrpc", "2.0"}, {"id", "last"}, {"method", "also unknown"}});
    ASSERT_TRUE(waitUntil([&]() { return answeredIds.contains("last"); }));
    EXPECT_EQ(answeredIds, QStringList{"last"});
}

TEST_F(JsonRpcSessionTest, OnlyACancellationWithTheIdOfARequestSuppressesItsReply)
{
    struct Row
    {
        const char *name;
        QJsonValue id;
        QJsonValue cancelledId;
        bool answered;
    };
    const QList<Row> rows{
        {"same number", 1, 1, false},
        {"same text", "1", "1", false},
        {"empty text", "", "", false},
        {"text for a number", 1, "1", true},
        {"number for a text", "1", 1, true},
        {"null for an empty text", "", QJsonValue::Null, true},
    };
    for (const Row &row : rows) {
        SCOPED_TRACE(row.name);
        SessionPair pair;
        QJsonArray answeredIds;
        QObject::connect(
            pair.localTransport,
            &Rpc::Transport::messageReceived,
            pair.localTransport,
            [&answeredIds](const QJsonObject &message) { answeredIds << message.value("id"); });
        QSignalSpy notified(pair.remote, &Rpc::JsonRpcSession::notificationReceived);
        QPromise<QJsonValue> work;
        work.start();
        const QFuture<QJsonValue> running = work.future();
        pair.remote->setRequestHandler(QStringLiteral("slow"), [&running](const QJsonObject &) {
            return running;
        });

        pair.localTransport->send({{"jsonrpc", "2.0"}, {"id", row.id}, {"method", "slow"}});
        pair.localTransport->send(
            {{"jsonrpc", "2.0"},
             {"method", Rpc::Method::Cancelled},
             {"params", QJsonObject{{"requestId", row.cancelledId}}}});
        ASSERT_TRUE(waitForSignal(notified, 1));
        EXPECT_FALSE(running.isCanceled());

        work.addResult(QJsonValue(QStringLiteral("done")));
        work.finish();
        const QJsonValue last = QStringLiteral("last");
        pair.localTransport->send({{"jsonrpc", "2.0"}, {"id", last}, {"method", "unknown"}});
        ASSERT_TRUE(waitUntil([&]() { return answeredIds.contains(last); }));
        const QJsonArray expected = row.answered ? QJsonArray{row.id, last} : QJsonArray{last};
        EXPECT_EQ(
            QJsonDocument(answeredIds).toJson().toStdString(),
            QJsonDocument(expected).toJson().toStdString());
    }
}

TEST_F(JsonRpcSessionTest, AnUnparseableMessageIsAnsweredWithInvalidRequest)
{
    SessionPair pair;

    QJsonObject reply;
    QObject::connect(
        pair.remoteTransport, &Rpc::Transport::messageReceived, [&reply](const QJsonObject &m) {
            if (m.contains(QStringLiteral("error")))
                reply = m;
        });

    pair.remoteTransport->send(QJsonObject{{"jsonrpc", "2.0"}, {"id", "x1"}});
    pumpEventLoop(std::chrono::milliseconds(50));

    ASSERT_FALSE(reply.isEmpty()) << "an unclassifiable message must be answered, not ignored";
    EXPECT_EQ(reply.value("error").toObject().value("code").toInt(),
              Rpc::ErrorCode::InvalidRequest);
    EXPECT_EQ(reply.value("id").toString(), QStringLiteral("x1"));
}

TEST_F(JsonRpcSessionTest, AMessageFromAnotherJsonRpcVersionIsDropped)
{
    SessionPair pair;
    QSignalSpy errors(pair.local, &Rpc::JsonRpcSession::protocolError);

    bool handlerRan = false;
    pair.local->setNotificationHandler(
        QStringLiteral("hello"), [&handlerRan](const QJsonObject &) { handlerRan = true; });

    pair.remoteTransport->send(QJsonObject{{"jsonrpc", "1.0"}, {"method", "hello"}});
    pumpEventLoop(std::chrono::milliseconds(50));

    EXPECT_FALSE(handlerRan) << "a message from another protocol version must not be dispatched";
    EXPECT_GE(errors.size(), 1) << "and the host should be able to see that it happened";
}

TEST_F(JsonRpcSessionTest, AResponseToAnUnknownIdIsIgnoredWithoutCrashing)
{
    SessionPair pair;

    bool handlerRan = false;
    pair.local->setNotificationHandler(
        QStringLiteral("still-alive"), [&handlerRan](const QJsonObject &) { handlerRan = true; });

    pair.remoteTransport->send(
        QJsonObject{{"jsonrpc", "2.0"}, {"id", "no-such-request"}, {"result", QJsonObject{}}});
    pair.remoteTransport->send(QJsonObject{{"jsonrpc", "2.0"}, {"method", "still-alive"}});
    pumpEventLoop(std::chrono::milliseconds(50));

    EXPECT_TRUE(handlerRan) << "a response nobody asked for must not take the session down";
}

TEST_F(JsonRpcSessionTest, AnUnknownMethodIsAnsweredWithMethodNotFound)
{
    SessionPair pair;

    const QString error = failureOf(pair.local->sendRequest(QStringLiteral("nope")));
    EXPECT_TRUE(error.contains(QString::number(Rpc::ErrorCode::MethodNotFound)))
        << qPrintable(error);
}

TEST_F(JsonRpcSessionTest, AThrowingHandlerBecomesAnErrorResponse)
{
    SessionPair pair;
    pair.remote->setRequestHandler(
        QStringLiteral("boom"), [](const QJsonObject &) -> QFuture<QJsonValue> {
            throw Rpc::RemoteError(Rpc::ErrorCode::InvalidParams, QStringLiteral("bad params"));
        });

    const QString error = failureOf(pair.local->sendRequest(QStringLiteral("boom")));
    EXPECT_TRUE(error.contains(QStringLiteral("bad params"))) << qPrintable(error);
    EXPECT_TRUE(error.contains(QString::number(Rpc::ErrorCode::InvalidParams)))
        << "the remote code must survive the trip: " << qPrintable(error);
}

TEST_F(JsonRpcSessionTest, AFailingFutureBecomesAnErrorResponse)
{
    SessionPair pair;
    pair.remote->setRequestHandler(
        QStringLiteral("later"), [](const QJsonObject &) -> QFuture<QJsonValue> {
            return LLMQore::failedFuture<QJsonValue>(
                Rpc::RemoteError(Rpc::ErrorCode::InternalError, QStringLiteral("it broke")));
        });

    const QString error = failureOf(pair.local->sendRequest(QStringLiteral("later")));
    EXPECT_TRUE(error.contains(QStringLiteral("it broke"))) << qPrintable(error);
}

TEST_F(JsonRpcSessionTest, ProgressReachesTheHandlerRegisteredForTheRequest)
{
    SessionPair pair;

    auto work = std::make_shared<QPromise<QJsonValue>>();
    pair.remote->setRequestHandler(
        QStringLiteral("long"), [&](const QJsonObject &) -> QFuture<QJsonValue> {
            work->start();
            pair.remote->sendProgress(pair.remote->currentProgressToken(), 1, 2, "half");
            return work->future();
        });

    QList<double> seen;
    Rpc::JsonRpcSession::CancellableRequest call
        = pair.local->sendCancellableRequest(QStringLiteral("long"));
    pair.local->setProgressHandler(
        call.requestId, [&seen](double progress, double, const QString &) { seen << progress; });

    pumpEventLoop(std::chrono::milliseconds(80));
    work->addResult(QJsonValue(QJsonObject{}));
    work->finish();
    pumpEventLoop(std::chrono::milliseconds(50));

    EXPECT_EQ(seen, QList<double>{1.0});
}
