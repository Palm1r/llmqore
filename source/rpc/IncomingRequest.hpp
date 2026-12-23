// Copyright (C) 2026 Petr Mironychev
// SPDX-License-Identifier: MIT

#pragma once

#include <functional>
#include <memory>

#include <QString>

namespace LLMQore::Rpc {

class JsonRpcSession;

class IncomingRequest
{
public:
    static std::shared_ptr<IncomingRequest> beingHandledBy(const JsonRpcSession &session);

    bool isCancelled() const { return m_cancelled; }
    void cancel();
    void whenCancelled(std::function<void()> reaction);

private:
    bool m_cancelled = false;
    std::function<void()> m_reaction;
};

class IncomingNotifications
{
public:
    static quint64 countOf(const JsonRpcSession &session, const QString &method);
};

}
