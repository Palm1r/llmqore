// Copyright (C) 2026 Petr Mironychev
// SPDX-License-Identifier: MIT

#pragma once

#include <QByteArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QString>

#include <LLMQore/Log.hpp>

namespace LLMQore::Rpc {

inline void logWire(const char *direction, const QByteArray &text)
{
    constexpr int kMaxWireLogBytes = 8192;
    const bool truncated = text.size() > kMaxWireLogBytes;
    qCDebug(llmRpcWireLog).noquote()
        << direction
        << QString::fromUtf8(truncated ? text.left(kMaxWireLogBytes) + "... (truncated)" : text);
}

inline void logWire(const char *direction, const QJsonObject &message)
{
    if (llmRpcWireLog().isDebugEnabled())
        logWire(direction, QJsonDocument(message).toJson(QJsonDocument::Compact));
}

}
