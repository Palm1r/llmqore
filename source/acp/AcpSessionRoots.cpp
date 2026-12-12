// Copyright (C) 2026 Petr Mironychev
// SPDX-License-Identifier: MIT

#include <LLMQore/AcpSessionRoots.hpp>

#include <QDir>
#include <QFileInfo>

namespace LLMQore::Acp {

namespace {

Qt::CaseSensitivity pathCaseSensitivity()
{
#ifdef Q_OS_WIN
    return Qt::CaseInsensitive;
#else
    return Qt::CaseSensitive;
#endif
}

QString resolvedPath(const QString &path)
{
    if (path.isEmpty() || QDir::isRelativePath(path))
        return {};

    QString existing = QDir::fromNativeSeparators(path);
    QStringList missing;
    while (!QFileInfo::exists(existing)) {
        const QFileInfo info(existing);
        const QString parent = info.path();
        if (info.isSymLink() || parent == existing)
            return {};
        missing.prepend(info.fileName());
        existing = parent;
    }

    const QString canonical = QFileInfo(existing).canonicalFilePath();
    if (canonical.isEmpty())
        return {};
    if (missing.isEmpty())
        return canonical;
    return QDir::cleanPath(canonical + QLatin1Char('/') + missing.join(QLatin1Char('/')));
}

bool isSameOrBelow(const QString &path, const QString &root)
{
    if (path.compare(root, pathCaseSensitivity()) == 0)
        return true;
    const QString prefix = root.endsWith(QLatin1Char('/')) ? root : root + QLatin1Char('/');
    return path.startsWith(prefix, pathCaseSensitivity());
}

} // namespace

bool isInsideSessionRoots(const QString &path, const QStringList &roots)
{
    const QString target = resolvedPath(path);
    if (target.isEmpty())
        return false;

    for (const QString &root : roots) {
        const QString base = resolvedPath(root);
        if (!base.isEmpty() && isSameOrBelow(target, base))
            return true;
    }
    return false;
}

} // namespace LLMQore::Acp
