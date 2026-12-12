// Copyright (C) 2026 Petr Mironychev
// SPDX-License-Identifier: MIT

#include <gtest/gtest.h>

#include <functional>

#include <QCoreApplication>
#include <QDir>
#include <QEventLoop>
#include <QFile>
#include <QFileInfo>
#include <QFutureWatcher>
#include <QTemporaryDir>
#include <QTimer>

#include <LLMQore/CallbackPermissionProvider.hpp>
#include <LLMQore/DefaultFileSystemProvider.hpp>
#include <LLMQore/RpcExceptions.hpp>
#include <LLMQore/TerminalManager.hpp>

#include "TestHelpers.hpp"

using namespace LLMQore;
using namespace LLMQore::Acp;

namespace {

class AcpProvidersTest : public ::testing::Test
{
protected:
    void SetUp() override
    {
        if (!QCoreApplication::instance()) {
            static int argc = 1;
            static char arg0[] = "tst_AcpProviders";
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

bool writeFile(const QString &path, const QByteArray &content)
{
    if (!QDir().mkpath(QFileInfo(path).absolutePath()))
        return false;
    QFile file(path);
    return file.open(QIODevice::WriteOnly) && file.write(content) == content.size();
}

SessionRootsLookup rootsOfSession(const QString &sessionId, const QStringList &roots)
{
    return [sessionId, roots](const QString &asked) {
        return asked == sessionId ? roots : QStringList();
    };
}

int remoteErrorCode(const std::function<void()> &wait)
{
    try {
        wait();
    } catch (const Rpc::RemoteError &e) {
        return e.code();
    } catch (...) {
        return 0;
    }
    return 0;
}

} // namespace

TEST_F(AcpProvidersTest, DefaultFileSystemWriteThenRead)
{
    QTemporaryDir dir;
    ASSERT_TRUE(dir.isValid());
    const QString path = dir.filePath("note.txt");

    DefaultFileSystemProvider fs;
    waitForVoidFuture(fs.writeTextFile("s", path, "alpha\nbeta\n"));

    const QString content = waitForFuture(fs.readTextFile("s", path, std::nullopt, std::nullopt));
    EXPECT_EQ(content, "alpha\nbeta\n");
}

TEST_F(AcpProvidersTest, DefaultFileSystemReadSlice)
{
    QTemporaryDir dir;
    ASSERT_TRUE(dir.isValid());
    const QString path = dir.filePath("lines.txt");

    DefaultFileSystemProvider fs;
    waitForVoidFuture(fs.writeTextFile("s", path, "l1\nl2\nl3\nl4"));

    // 1-based line 2, limit 2 -> l2, l3
    const QString slice = waitForFuture(fs.readTextFile("s", path, 2, 2));
    EXPECT_EQ(slice, "l2\nl3");
}

TEST_F(AcpProvidersTest, DefaultFileSystemReadMissingRejects)
{
    QTemporaryDir dir;
    ASSERT_TRUE(dir.isValid());

    DefaultFileSystemProvider fs;
    QFuture<QString> f
        = fs.readTextFile("s", dir.filePath("missing.txt"), std::nullopt, std::nullopt);
    EXPECT_EQ(remoteErrorCode([&f]() { waitForFuture(f); }), Acp::ErrorCode::ResourceNotFound);
}

TEST_F(AcpProvidersTest, DefaultFileSystemWriteDisabled)
{
    DefaultFileSystemProvider fs;
    fs.setWritable(false);
    EXPECT_FALSE(fs.supportsWrite());

    QFuture<void> f = fs.writeTextFile("s", "/tmp/should-not-write.txt", "x");
    bool threw = false;
    try {
        waitForVoidFuture(f);
        f.waitForFinished();
    } catch (const Rpc::JsonRpcException &) {
        threw = true;
    } catch (...) {
        threw = true;
    }
    EXPECT_TRUE(threw);
}

TEST_F(AcpProvidersTest, CallbackPermissionReturnsConfiguredOutcome)
{
    CallbackPermissionProvider provider(
        [](const QString &, const ToolCall &, const QList<PermissionOption> &opts) {
            return RequestPermissionResult::selected(opts.first().optionId);
        });

    ToolCall tc;
    tc.toolCallId = "c1";
    QList<PermissionOption> opts{
        PermissionOption{"yes", "Allow", PermissionOptionKind::AllowOnce}};

    const RequestPermissionResult r
        = waitForFuture(provider.requestPermission("s", tc, opts));
    EXPECT_EQ(r.outcome, "selected");
    EXPECT_EQ(r.optionId, "yes");
}

TEST_F(AcpProvidersTest, TerminalRunsCommandAndReportsExit)
{
    TerminalManager tm;

    CreateTerminalParams p;
    p.sessionId = "s";
#ifdef Q_OS_WIN
    p.command = "cmd";
    p.args = QStringList{"/c", "echo hello"};
#else
    p.command = "/bin/echo";
    p.args = QStringList{"hello"};
#endif

    const CreateTerminalResult created = waitForFuture(tm.createTerminal(p));
    ASSERT_FALSE(created.terminalId.isEmpty());

    const WaitForTerminalExitResult exit
        = waitForFuture(tm.waitForExit("s", created.terminalId));
    ASSERT_TRUE(exit.exitCode.has_value());
    EXPECT_EQ(*exit.exitCode, 0);

    const TerminalOutputResult out
        = waitForFuture(tm.terminalOutput("s", created.terminalId));
    EXPECT_TRUE(out.output.contains("hello"));
    ASSERT_TRUE(out.exitStatus.has_value());
    ASSERT_TRUE(out.exitStatus->exitCode.has_value());
    EXPECT_EQ(*out.exitStatus->exitCode, 0);

    waitForVoidFuture(tm.releaseTerminal("s", created.terminalId));
}

TEST_F(AcpProvidersTest, TerminalTruncatesOutputAtACharacterBoundary)
{
#ifdef Q_OS_WIN
    GTEST_SKIP() << "needs a shell that writes raw UTF-8 bytes";
#endif
    TerminalManager tm;

    CreateTerminalParams p;
    p.sessionId = "s";
    p.command = "/bin/sh";
    p.args = QStringList{"-c", "printf 'a\\303\\251\\303\\251'"};
    p.outputByteLimit = 3;

    const CreateTerminalResult created = waitForFuture(tm.createTerminal(p));
    waitForFuture(tm.waitForExit("s", created.terminalId));

    const TerminalOutputResult out = waitForFuture(tm.terminalOutput("s", created.terminalId));
    EXPECT_TRUE(out.truncated);
    EXPECT_EQ(out.output, QString::fromUtf8("\xC3\xA9"));
    EXPECT_FALSE(out.output.contains(QChar::ReplacementCharacter));

    waitForVoidFuture(tm.releaseTerminal("s", created.terminalId));
}

TEST_F(AcpProvidersTest, TerminalKeepsTheTailWhenTheLimitFallsOnABoundary)
{
#ifdef Q_OS_WIN
    GTEST_SKIP() << "needs a shell that writes raw UTF-8 bytes";
#endif
    TerminalManager tm;

    CreateTerminalParams p;
    p.sessionId = "s";
    p.command = "/bin/sh";
    p.args = QStringList{"-c", "printf 'a\\303\\251\\303\\251'"};
    p.outputByteLimit = 4;

    const CreateTerminalResult created = waitForFuture(tm.createTerminal(p));
    waitForFuture(tm.waitForExit("s", created.terminalId));

    const TerminalOutputResult out = waitForFuture(tm.terminalOutput("s", created.terminalId));
    EXPECT_TRUE(out.truncated);
    EXPECT_EQ(out.output, QString::fromUtf8("\xC3\xA9\xC3\xA9"));

    waitForVoidFuture(tm.releaseTerminal("s", created.terminalId));
}

TEST_F(AcpProvidersTest, TerminalUnknownIdRejects)
{
    TerminalManager tm;
    QFuture<TerminalOutputResult> output = tm.terminalOutput("s", "nope");
    QFuture<WaitForTerminalExitResult> exit = tm.waitForExit("s", "nope");
    QFuture<void> kill = tm.killTerminal("s", "nope");
    QFuture<void> release = tm.releaseTerminal("s", "nope");

    EXPECT_EQ(
        remoteErrorCode([&output]() { waitForFuture(output); }), Acp::ErrorCode::ResourceNotFound);
    EXPECT_EQ(remoteErrorCode([&exit]() { waitForFuture(exit); }), Acp::ErrorCode::ResourceNotFound);
    EXPECT_EQ(
        remoteErrorCode([&kill]() { kill.waitForFinished(); }), Acp::ErrorCode::ResourceNotFound);
    EXPECT_EQ(
        remoteErrorCode([&release]() { release.waitForFinished(); }),
        Acp::ErrorCode::ResourceNotFound);
}

TEST_F(AcpProvidersTest, TerminalIdIsUnknownOnceReleased)
{
    TerminalManager tm;

    CreateTerminalParams p;
    p.sessionId = "s";
#ifdef Q_OS_WIN
    p.command = "cmd";
    p.args = QStringList{"/c", "echo hello"};
#else
    p.command = "/bin/echo";
    p.args = QStringList{"hello"};
#endif

    const CreateTerminalResult created = waitForFuture(tm.createTerminal(p));
    waitForFuture(tm.waitForExit("s", created.terminalId));
    QFuture<void> first = tm.releaseTerminal("s", created.terminalId);
    first.waitForFinished();

    QFuture<TerminalOutputResult> output = tm.terminalOutput("s", created.terminalId);
    QFuture<void> second = tm.releaseTerminal("s", created.terminalId);
    EXPECT_EQ(
        remoteErrorCode([&output]() { waitForFuture(output); }), Acp::ErrorCode::ResourceNotFound);
    EXPECT_EQ(
        remoteErrorCode([&second]() { second.waitForFinished(); }),
        Acp::ErrorCode::ResourceNotFound);
}

TEST_F(AcpProvidersTest, DefaultFileSystemReadsOnlyInsideTheSessionRoots)
{
    QTemporaryDir dir;
    ASSERT_TRUE(dir.isValid());
    const QString root = dir.filePath("root");
    ASSERT_TRUE(writeFile(root + "/inside.txt", "inside"));
    ASSERT_TRUE(writeFile(dir.filePath("outside.txt"), "outside"));

    DefaultFileSystemProvider fs;
    fs.setSessionRootsLookup(rootsOfSession("s", {root}));

    EXPECT_EQ(
        waitForFuture(fs.readTextFile("s", root + "/inside.txt", std::nullopt, std::nullopt)),
        "inside");

    const auto readCode = [&fs](const QString &sessionId, const QString &path) {
        QFuture<QString> f = fs.readTextFile(sessionId, path, std::nullopt, std::nullopt);
        return remoteErrorCode([&f]() { waitForFuture(f); });
    };
    EXPECT_EQ(readCode("s", dir.filePath("outside.txt")), Rpc::ErrorCode::InvalidParams);
    EXPECT_EQ(readCode("s", root + "/../outside.txt"), Rpc::ErrorCode::InvalidParams);
    EXPECT_EQ(readCode("s", "inside.txt"), Rpc::ErrorCode::InvalidParams);
    EXPECT_EQ(readCode("other", root + "/inside.txt"), Rpc::ErrorCode::InvalidParams);
    EXPECT_EQ(readCode("s", root + "/missing.txt"), Acp::ErrorCode::ResourceNotFound);
    EXPECT_EQ(readCode("s", dir.filePath("missing.txt")), Rpc::ErrorCode::InvalidParams);
}

TEST_F(AcpProvidersTest, DefaultFileSystemWritesOnlyInsideTheSessionRoots)
{
    QTemporaryDir dir;
    ASSERT_TRUE(dir.isValid());
    const QString root = dir.filePath("root");
    ASSERT_TRUE(QDir().mkpath(root));

    DefaultFileSystemProvider fs;
    fs.setSessionRootsLookup(rootsOfSession("s", {root}));

    QFuture<void> nested = fs.writeTextFile("s", root + "/new/dir/file.txt", "nested");
    nested.waitForFinished();
    EXPECT_TRUE(QFileInfo::exists(root + "/new/dir/file.txt"));

    QFuture<void> outside = fs.writeTextFile("s", dir.filePath("escape.txt"), "x");
    EXPECT_EQ(
        remoteErrorCode([&outside]() { outside.waitForFinished(); }), Rpc::ErrorCode::InvalidParams);
    QFuture<void> dotted = fs.writeTextFile("s", root + "/new/../../dotted.txt", "x");
    EXPECT_EQ(
        remoteErrorCode([&dotted]() { dotted.waitForFinished(); }), Rpc::ErrorCode::InvalidParams);
    EXPECT_FALSE(QFileInfo::exists(dir.filePath("escape.txt")));
    EXPECT_FALSE(QFileInfo::exists(dir.filePath("dotted.txt")));
}

TEST_F(AcpProvidersTest, DefaultFileSystemAcceptsEveryRootOfTheSession)
{
    QTemporaryDir dir;
    ASSERT_TRUE(dir.isValid());
    const QString cwd = dir.filePath("cwd");
    const QString extra = dir.filePath("extra");
    ASSERT_TRUE(QDir().mkpath(cwd));
    ASSERT_TRUE(writeFile(extra + "/lib.txt", "library"));

    DefaultFileSystemProvider fs;
    fs.setSessionRootsLookup(rootsOfSession("s", {cwd, extra}));

    EXPECT_EQ(
        waitForFuture(fs.readTextFile("s", extra + "/lib.txt", std::nullopt, std::nullopt)),
        "library");
}

TEST_F(AcpProvidersTest, DefaultFileSystemDoesNotFollowALinkOutOfTheRoots)
{
#ifdef Q_OS_WIN
    GTEST_SKIP() << "QFile::link makes a shortcut, not a symbolic link, on Windows";
#endif
    QTemporaryDir dir;
    ASSERT_TRUE(dir.isValid());
    const QString root = dir.filePath("root");
    const QString outside = dir.filePath("outside");
    ASSERT_TRUE(QDir().mkpath(root));
    ASSERT_TRUE(writeFile(outside + "/secret.txt", "secret"));
    ASSERT_TRUE(QFile::link(outside, root + "/linked"));
    ASSERT_TRUE(QFile::link(outside + "/planted.txt", root + "/dangling"));

    DefaultFileSystemProvider fs;
    fs.setSessionRootsLookup(rootsOfSession("s", {root}));

    QFuture<QString> read
        = fs.readTextFile("s", root + "/linked/secret.txt", std::nullopt, std::nullopt);
    EXPECT_EQ(remoteErrorCode([&read]() { waitForFuture(read); }), Rpc::ErrorCode::InvalidParams);

    QFuture<void> write = fs.writeTextFile("s", root + "/dangling", "planted");
    EXPECT_EQ(remoteErrorCode([&write]() { write.waitForFinished(); }), Rpc::ErrorCode::InvalidParams);
    EXPECT_FALSE(QFileInfo::exists(outside + "/planted.txt"));
}

TEST_F(AcpProvidersTest, DefaultFileSystemResolvesALinkedRoot)
{
#ifdef Q_OS_WIN
    GTEST_SKIP() << "QFile::link makes a shortcut, not a symbolic link, on Windows";
#endif
    QTemporaryDir dir;
    ASSERT_TRUE(dir.isValid());
    const QString real = dir.filePath("real");
    ASSERT_TRUE(writeFile(real + "/file.txt", "through the link"));
    ASSERT_TRUE(QFile::link(real, dir.filePath("alias")));

    DefaultFileSystemProvider fs;
    fs.setSessionRootsLookup(rootsOfSession("s", {dir.filePath("alias")}));

    EXPECT_EQ(
        waitForFuture(fs.readTextFile("s", real + "/file.txt", std::nullopt, std::nullopt)),
        "through the link");
}

TEST_F(AcpProvidersTest, TerminalRunsOnlyInsideTheSessionRoots)
{
    QTemporaryDir dir;
    ASSERT_TRUE(dir.isValid());
    const QString root = dir.filePath("root");
    ASSERT_TRUE(writeFile(root + "/marker-file.txt", ""));

    TerminalManager tm;
    tm.setSessionRootsLookup(rootsOfSession("s", {root}));

    CreateTerminalParams outside;
    outside.sessionId = "s";
    outside.cwd = dir.path();
#ifdef Q_OS_WIN
    outside.command = "cmd";
    outside.args = QStringList{"/c", "dir", "/b"};
#else
    outside.command = "/bin/ls";
#endif
    QFuture<CreateTerminalResult> refused = tm.createTerminal(outside);
    EXPECT_EQ(
        remoteErrorCode([&refused]() { waitForFuture(refused); }), Rpc::ErrorCode::InvalidParams);

    CreateTerminalParams defaulted = outside;
    defaulted.cwd.clear();
    const CreateTerminalResult created = waitForFuture(tm.createTerminal(defaulted));
    waitForFuture(tm.waitForExit("s", created.terminalId));
    const TerminalOutputResult out = waitForFuture(tm.terminalOutput("s", created.terminalId));
    EXPECT_TRUE(out.output.contains("marker-file.txt")) << out.output.toStdString();

    waitForVoidFuture(tm.releaseTerminal("s", created.terminalId));
}
