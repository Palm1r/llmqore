// Copyright (C) 2026 Petr Mironychev
// SPDX-License-Identifier: MIT

#pragma once

#include <QFuture>
#include <QObject>
#include <QString>

#include <LLMQore/AcpTypes.hpp>
#include <LLMQore/LLMQore_global.h>

namespace LLMQore::Acp {

class LLMQORE_EXPORT AcpElicitationProvider : public QObject
{
    Q_OBJECT
public:
    explicit AcpElicitationProvider(QObject *parent = nullptr)
        : QObject(parent)
    {}
    ~AcpElicitationProvider() override = default;

    virtual bool supportsForm() const { return true; }
    virtual bool supportsUrl() const { return false; }

    virtual QFuture<CreateElicitationResult> createElicitation(
        const CreateElicitationParams &params) = 0;

    virtual void completeElicitation(const QString &elicitationId) { Q_UNUSED(elicitationId) }
};

} // namespace LLMQore::Acp
