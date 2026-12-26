// Copyright (C) 2026 Petr Mironychev
// SPDX-License-Identifier: MIT

#include <gtest/gtest.h>

#include <LLMQore/RpcLineFramer.hpp>

using namespace LLMQore;

TEST(RpcLineFramerTest, HandlesCrLf)
{
    Rpc::LineFramer framer;
    const auto lines = framer.append("{\"a\":1}\r\n{\"b\":2}\r\n");
    ASSERT_EQ(lines.size(), 2);
    EXPECT_EQ(lines.at(0), QByteArray("{\"a\":1}"));
    EXPECT_EQ(lines.at(1), QByteArray("{\"b\":2}"));
}

TEST(RpcLineFramerTest, SkipsEmptyLines)
{
    Rpc::LineFramer framer;
    const auto lines = framer.append("\n\n{\"a\":1}\n\n");
    ASSERT_EQ(lines.size(), 1);
    EXPECT_EQ(lines.first(), QByteArray("{\"a\":1}"));
}

TEST(RpcLineFramerTest, ClearResetsBuffer)
{
    Rpc::LineFramer framer;
    framer.append("{\"partial");
    EXPECT_TRUE(framer.hasIncompleteData());
    framer.clear();
    EXPECT_FALSE(framer.hasIncompleteData());
    EXPECT_EQ(framer.currentBuffer(), QByteArray());
}

TEST(RpcLineFramerTest, InitialState)
{
    Rpc::LineFramer framer;
    EXPECT_FALSE(framer.hasIncompleteData());
    EXPECT_EQ(framer.currentBuffer(), QByteArray());
}

TEST(RpcLineFramerTest, EmptyInputYieldsNoLines)
{
    Rpc::LineFramer framer;
    EXPECT_TRUE(framer.append(QByteArray()).isEmpty());
    EXPECT_FALSE(framer.hasIncompleteData());
}

TEST(RpcLineFramerTest, IncompleteTailIsReadableThroughCurrentBuffer)
{
    Rpc::LineFramer framer;
    const auto lines = framer.append("a\nb\npartial");
    ASSERT_EQ(lines.size(), 2);
    EXPECT_EQ(lines.at(0), QByteArray("a"));
    EXPECT_EQ(lines.at(1), QByteArray("b"));
    EXPECT_TRUE(framer.hasIncompleteData());
    EXPECT_EQ(framer.currentBuffer(), QByteArray("partial"));
}

TEST(RpcLineFramerTest, MultipleChunksAccumulateIntoOneLine)
{
    Rpc::LineFramer framer;
    framer.append("{\"");
    framer.append("key\":");
    const auto lines = framer.append("\"val\"}\n");
    ASSERT_EQ(lines.size(), 1);
    EXPECT_EQ(lines.first(), QByteArray("{\"key\":\"val\"}"));
}

TEST(RpcLineFramerTest, DropsUnterminatedRunawayBuffer)
{
    Rpc::LineFramer framer;
    framer.setMaxBufferBytes(1024);

    EXPECT_TRUE(framer.append(QByteArray(4096, 'x')).isEmpty());
    EXPECT_FALSE(framer.hasIncompleteData()) << "runaway buffer with no newline must be dropped";

    const auto lines = framer.append("a\nb\n");
    EXPECT_EQ(lines, (QByteArrayList{"a", "b"}));
}

TEST(RpcLineFramerTest, MultiByteUtf8SurvivesEverySplitPoint)
{
    const QByteArray whole = QStringLiteral("{\"response\":\"Привет 你好 🙂\"}\n").toUtf8();

    for (int split = 1; split < whole.size(); ++split) {
        Rpc::LineFramer framer;
        framer.append(whole.left(split));
        const QByteArrayList lines = framer.append(whole.mid(split));

        ASSERT_EQ(lines.size(), 1) << "split at byte " << split;
        EXPECT_EQ(QString::fromUtf8(lines[0]), QStringLiteral("{\"response\":\"Привет 你好 🙂\"}"))
            << "split at byte " << split;
    }
}
