// Copyright (C) 2026 Petr Mironychev
// SPDX-License-Identifier: MIT

#include <LLMQore/LLMQore>
#include <LLMQore/Version.hpp>

#include <string_view>

static_assert(std::string_view(LLMQORE_VERSION_STRING) == PACKAGE_VERSION);

int main()
{
    LLMQore::Conversation conversation;
    conversation.addUser(QStringLiteral("Hello"));
    return conversation.turns().first().text() == QStringLiteral("Hello") ? 0 : 1;
}
