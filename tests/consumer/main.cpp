// Copyright (C) 2026 Petr Mironychev
// SPDX-License-Identifier: MIT

#include <LLMQore/Conversation.hpp>

int main()
{
    return LLMQore::Conversation{}.isEmpty() ? 0 : 1;
}
