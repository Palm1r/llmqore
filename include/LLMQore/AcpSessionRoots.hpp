// Copyright (C) 2026 Petr Mironychev
// SPDX-License-Identifier: MIT

#pragma once

#include <functional>

#include <QString>
#include <QStringList>

#include <LLMQore/LLMQore_global.h>

namespace LLMQore::Acp {

using SessionRootsLookup = std::function<QStringList(const QString &sessionId)>;

LLMQORE_EXPORT bool isInsideSessionRoots(const QString &path, const QStringList &roots);

} // namespace LLMQore::Acp
