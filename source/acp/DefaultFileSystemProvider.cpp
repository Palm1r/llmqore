// Copyright (C) 2026 Petr Mironychev
// SPDX-License-Identifier: MIT

#include <LLMQore/DefaultFileSystemProvider.hpp>

#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QStringList>

#include <LLMQore/AcpTypes.hpp>
#include <LLMQore/FutureUtils.hpp>
#include <LLMQore/RpcExceptions.hpp>

namespace LLMQore::Acp {

namespace {

QString sliceLines(const QString &text, std::optional<int> line, std::optional<int> limit)
{
    if (!line && !limit)
        return text;

    const QStringList lines = text.split(QLatin1Char('\n'));
    int start = line ? qMax(0, *line - 1) : 0;
    if (start >= lines.size())
        return QString();
    int count = limit ? qMax(0, *limit) : (lines.size() - start);
    count = qMin(count, lines.size() - start);
    return lines.mid(start, count).join(QLatin1Char('\n'));
}

Rpc::RemoteError outsideSessionRoots(const QString &path)
{
    return Rpc::RemoteError(
        Rpc::ErrorCode::InvalidParams, QString("Path is outside the session's roots: %1").arg(path));
}

} // namespace

DefaultFileSystemProvider::DefaultFileSystemProvider(QObject *parent)
    : AcpFileSystemProvider(parent)
{}

void DefaultFileSystemProvider::setSessionRootsLookup(SessionRootsLookup lookup)
{
    m_sessionRoots = std::move(lookup);
}

QFuture<QString> DefaultFileSystemProvider::readTextFile(
    const QString &sessionId, const QString &path, std::optional<int> line, std::optional<int> limit)
{
    if (m_sessionRoots && !isInsideSessionRoots(path, m_sessionRoots(sessionId)))
        return LLMQore::failedFuture<QString>(outsideSessionRoots(path));

    if (!QFileInfo::exists(path)) {
        return LLMQore::failedFuture<QString>(
            Rpc::RemoteError(ErrorCode::ResourceNotFound, QString("File not found: %1").arg(path)));
    }

    QFile file(path);
    if (!file.open(QIODevice::ReadOnly | QIODevice::Text)) {
        return LLMQore::failedFuture<QString>(Rpc::RemoteError(
            Rpc::ErrorCode::InvalidParams,
            QString("Cannot open '%1': %2").arg(path, file.errorString())));
    }
    const QString content = QString::fromUtf8(file.readAll());
    return LLMQore::readyFuture(sliceLines(content, line, limit));
}

QFuture<void> DefaultFileSystemProvider::writeTextFile(
    const QString &sessionId, const QString &path, const QString &content)
{
    if (!m_writable) {
        return LLMQore::failedFuture<void>(Rpc::RemoteError(
            Rpc::ErrorCode::MethodNotFound, QStringLiteral("writes disabled")));
    }
    if (m_sessionRoots && !isInsideSessionRoots(path, m_sessionRoots(sessionId)))
        return LLMQore::failedFuture<void>(outsideSessionRoots(path));

    QFileInfo(path).absoluteDir().mkpath(QStringLiteral("."));
    QFile file(path);
    if (!file.open(QIODevice::WriteOnly | QIODevice::Truncate)) {
        return LLMQore::failedFuture<void>(Rpc::RemoteError(
            Rpc::ErrorCode::InvalidParams,
            QString("Cannot write '%1': %2").arg(path, file.errorString())));
    }
    file.write(content.toUtf8());
    file.close();
    return LLMQore::readyFuture();
}

} // namespace LLMQore::Acp
