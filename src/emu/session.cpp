// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Neil Klingensmith
// emu86 - debugging session.
#include "session.h"

#include <QCryptographicHash>
#include <QDir>
#include <QFile>
#include <QFileInfo>

#include "paths.h"

using namespace emu86;

Session::Session()
{
    m.onSerialOut = [this](uint8_t c) { emit serialOutput(QString(QChar(c))); };
    m.onDebugOut = [this](uint8_t c) { emit serialOutput(QString(QChar(c))); };
    m.setHistoryEnabled(true);
    dbg.locate = [this](uint32_t lin) { return map.locate(lin); };
    setupModules();
}

void Session::setupModules()
{
    map.clear();
    if (prog.hasSource) map.add(prog.module);
    map.add(emu86::biosModule());
}

bool Session::loadAsm(const QString &path, int kindOverride)
{
    QFileInfo fi(path);
    QString src;
    {
        QFile f(path);
        if (!f.open(QIODevice::ReadOnly)) {
            lastError = tr("Cannot open %1").arg(path);
            return false;
        }
        src = QString::fromUtf8(f.readAll());
    }
    ProgramKind k = kindOverride >= 0 ? ProgramKind(kindOverride) : detectProgramKind(src.toStdString());
    // one output directory per source file
    QString hash = QCryptographicHash::hash(fi.absoluteFilePath().toUtf8(), QCryptographicHash::Md5).toHex().left(10);
    QString out = paths::buildDir() + "/" + fi.completeBaseName() + "-" + hash;
    QDir().mkpath(out);
    AsmResult r = assembleFile(fi.absoluteFilePath().toStdString(), out.toStdString(), paths::nasmExe().toStdString());
    assemblerOutput = QString::fromStdString(r.output);
    if (!r.ok) {
        lastError = tr("Assembly failed:\n%1").arg(assemblerOutput);
        return false;
    }
    if (!loadBinary(QString::fromStdString(r.binPath), k, fi.absoluteFilePath(), QString::fromStdString(r.lstPath),
                    QString::fromStdString(r.mapPath)))
        return false;
    asmPath = fi.absoluteFilePath();
    return true;
}

bool Session::loadBinary(const QString &bin, ProgramKind k, const QString &src, const QString &lst,
                         const QString &mapFile)
{
    std::string err;
    Program p;
    if (!loadProgram(p, k, bin.toStdString(), src.toStdString(), lst.toStdString(), mapFile.toStdString(), &err)) {
        lastError = QString::fromStdString(err);
        return false;
    }
    bool sameSource = prog.hasSource && p.hasSource && prog.sourcePath == p.sourcePath;
    if (sameSource) savedProgramLines = breakpointLines(0);
    else savedProgramLines.clear();
    QSet<int> biosLines = breakpointLines(biosModule());
    prog = std::move(p);
    hasProgram = true;
    kind = k;
    binPath = bin;
    asmPath.clear();
    title = QFileInfo(src.isEmpty() ? bin : src).fileName();
    dbg.breakpoints.clear();
    setupModules();
    for (int l : biosLines) toggleBreakpointLine(biosModule(), l);
    restoreBreakpoints();
    emit programLoaded();
    return true;
}

bool Session::reload()
{
    if (!asmPath.isEmpty()) {
        QString p = asmPath;
        return loadAsm(p, int(kind));
    }
    if (!binPath.isEmpty()) {
        QString lst, mp;
        return loadBinary(binPath, kind, QString::fromStdString(prog.sourcePath), lst, mp);
    }
    return false;
}

void Session::restoreBreakpoints()
{
    if (!prog.hasSource) return;
    for (int l : savedProgramLines) toggleBreakpointLine(0, l);
}

void Session::restart(bool stopAtEntry)
{
    if (hasProgram) installProgram(m, prog);
    else m.powerOn();
    if (!stopAtEntry || !hasProgram) return;
    // run through the BIOS POST at full speed (breakpoints are not checked here)
    bool hist = m.historyEnabled();
    m.setHistoryEnabled(false);
    Debugger fast(m);
    fast.breakOnInt3 = false;
    fast.begin(RunMode::RunTo, entry());
    for (int i = 0; i < 2000 && fast.isRunning(); i++) {
        StopReason r = fast.run(100000);
        if (r != StopReason::None) break;
    }
    m.setHistoryEnabled(hist);
}

QSet<int> Session::breakpointLines(int module) const
{
    QSet<int> lines;
    if (module < 0 || module >= int(map.modules.size())) return lines;
    for (uint32_t a : dbg.breakpoints) {
        int l = map.modules[size_t(module)].lineAt(a);
        if (l > 0 && map.modules[size_t(module)].addressOfLine(l) == a) lines.insert(l);
    }
    return lines;
}

bool Session::toggleBreakpointLine(int module, int line)
{
    if (module < 0 || module >= int(map.modules.size())) return false;
    const SourceModule &mod = map.modules[size_t(module)];
    int l = mod.nearestLineWithCode(line);
    if (l < 0) return false;
    uint32_t a = mod.addressOfLine(l);
    toggleBreakpointAddress(a);
    return true;
}

void Session::toggleBreakpointAddress(uint32_t linear)
{
    if (dbg.breakpoints.count(linear)) dbg.breakpoints.erase(linear);
    else dbg.breakpoints.insert(linear);
}

void Session::clearBreakpoints() { dbg.breakpoints.clear(); }

QSet<int> Session::codeLines(int module) const
{
    QSet<int> lines;
    if (module < 0 || module >= int(map.modules.size())) return lines;
    const SourceModule &mod = map.modules[size_t(module)];
    for (int i = 1; i <= int(mod.lines.size()); i++)
        if (mod.addressOfLine(i) != UINT32_MAX) lines.insert(i);
    return lines;
}
