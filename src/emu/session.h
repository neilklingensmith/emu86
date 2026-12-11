// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Neil Klingensmith
// emu86 - the program being debugged: machine, debugger, source maps.
#pragma once

#include <QObject>
#include <QSet>
#include <QString>

#include "assembler.h"
#include "debugger.h"
#include "machine.h"
#include "sourcemap.h"

class Session : public QObject {
    Q_OBJECT
public:
    Session();

    emu86::Machine m;
    emu86::Debugger dbg{m};
    emu86::SourceMap map;        // module 0 = program (if it has source), last = BIOS
    emu86::Program prog;
    bool hasProgram = false;

    QString title;               // shown in the window title
    QString asmPath;             // set when the program was assembled from source (reloadable)
    QString binPath;
    emu86::ProgramKind kind = emu86::ProgramKind::Com;
    QString lastError;
    QString assemblerOutput;

    bool loadAsm(const QString &path, int kindOverride = -1);
    bool loadBinary(const QString &bin, emu86::ProgramKind kind, const QString &src = {},
                    const QString &lst = {}, const QString &mapFile = {});
    bool reload();
    // Power on and (optionally) run the BIOS until the program's first instruction.
    void restart(bool stopAtEntry = true);
    uint32_t entry() const { return prog.entryLinear(); }

    int programModule() const { return prog.hasSource ? 0 : -1; }
    int biosModule() const { return int(map.modules.size()) - 1; }

    // breakpoints
    QSet<int> breakpointLines(int module) const;
    bool toggleBreakpointLine(int module, int line);
    void toggleBreakpointAddress(uint32_t linear);
    void clearBreakpoints();
    QSet<int> codeLines(int module) const;

signals:
    void serialOutput(const QString &text);
    void programLoaded();

private:
    void setupModules();
    void restoreBreakpoints();
    QSet<int> savedProgramLines;  // program breakpoints kept across reloads
};
