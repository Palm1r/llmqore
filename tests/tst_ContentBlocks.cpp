// Copyright (C) 2026 Petr Mironychev
// SPDX-License-Identifier: MIT

#include <gtest/gtest.h>

#include <QJsonDocument>
#include <QJsonObject>

#include <LLMQore/ContentBlocks.hpp>

using namespace LLMQore;

TEST(TurnContent, DefaultsToText)
{
    TurnContent block;
    EXPECT_TRUE(std::holds_alternative<TextContent>(block));
    EXPECT_TRUE(std::get<TextContent>(block).text.isEmpty());
}

TEST(ImageContent, InlineBytesRoundTripThroughBase64)
{
    const QByteArray raw = QByteArray::fromHex("deadbeef");
    const ImageContent image = ImageContent::fromBytes(raw, "image/png");

    EXPECT_FALSE(image.isUrl());
    EXPECT_EQ(image.bytes(), raw);
    EXPECT_EQ(image.mimeType, "image/png");
    EXPECT_EQ(ImageContent::fromBase64(image.base64(), "image/png").bytes(), raw);
    EXPECT_TRUE(image.url().isEmpty());
}

TEST(ImageContent, UrlSourceCarriesNoBytes)
{
    const ImageContent image = ImageContent::fromUrl(QUrl("https://example.com/img.png"));

    EXPECT_TRUE(image.isUrl());
    EXPECT_EQ(image.url().toString(), "https://example.com/img.png");
    EXPECT_TRUE(image.bytes().isEmpty());
    EXPECT_TRUE(image.base64().isEmpty());
}

TEST(ImageContent, Base64FactoryDecodes)
{
    const ImageContent image = ImageContent::fromBase64("aGVsbG8=", "image/jpeg");

    EXPECT_EQ(image.bytes(), QByteArray("hello"));
    EXPECT_EQ(image.mimeType, "image/jpeg");
}

TEST(ResourceContent, TextAndBlobAreDistinct)
{
    const ResourceContent text = ResourceContent::fromText("file:///a", "body", "text/plain");
    EXPECT_FALSE(text.isBlob());
    EXPECT_EQ(text.text(), "body");
    EXPECT_TRUE(text.blob().isEmpty());

    const ResourceContent blob
        = ResourceContent::fromBlob("file:///b", QByteArray("raw"), "application/octet-stream");
    EXPECT_TRUE(blob.isBlob());
    EXPECT_EQ(blob.blob(), QByteArray("raw"));
    EXPECT_TRUE(blob.text().isEmpty());
}
