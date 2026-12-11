// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Neil Klingensmith
// emu86 - resource paths.
#include "paths.h"

#include <QCoreApplication>
#include <QDir>
#include <QFileInfo>
#include <QSettings>
#include <QStandardPaths>

namespace paths {

QString examplesDir()
{
    QStringList candidates;
    QByteArray env = qgetenv("EMU86_EXAMPLES");
    if (!env.isEmpty()) candidates << QString::fromLocal8Bit(env);
    QString app = QCoreApplication::applicationDirPath();
    candidates << app + "/../share/emu86/examples" << app + "/../examples" << app + "/../../examples";
#ifdef EMU86_SOURCE_DIR
    candidates << QString(EMU86_SOURCE_DIR) + "/examples";
#endif
    for (auto &c : candidates)
        if (QFileInfo(c).isDir()) return QDir(c).canonicalPath();
    return QString();
}

QString emulatorExe()
{
    QString p = QCoreApplication::applicationDirPath() + "/emu86";
    if (QFileInfo(p).isExecutable()) return p;
    QString found = QStandardPaths::findExecutable("emu86");
    return found.isEmpty() ? p : found;
}

QString nasmExe()
{
    QSettings s;
    return s.value("nasm", "nasm").toString();
}

QString buildDir()
{
    QString d = QStandardPaths::writableLocation(QStandardPaths::CacheLocation);
    if (d.isEmpty()) d = QDir::tempPath() + "/emu86";
    d += "/build";
    QDir().mkpath(d);
    return d;
}

QString ipcName()
{
    QString user = qEnvironmentVariable("USER", "user");
    return "emu86-debugger-" + user;
}

}  // namespace paths
