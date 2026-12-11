// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Neil Klingensmith
// emu86 - the emulator / debugger main window.
#pragma once

#include <QElapsedTimer>
#include <QMainWindow>
#include <QTimer>

#include "session.h"

class QAction;
class QComboBox;
class QLabel;
class QLocalServer;
class QPlainTextEdit;
class QTabWidget;
class CodeEditor;
class ScreenWidget;
class RegistersView;
class MemoryView;
class DisasmView;
class StackView;
class SymbolsView;
class DevicesView;
class IoLogView;

class MainWindow : public QMainWindow {
    Q_OBJECT
public:
    MainWindow();
    ~MainWindow() override;

    // Command line style arguments (also received from the IDE).
    bool openFromArgs(const QStringList &args, QString *error = nullptr);
    bool openFile(const QString &path, int kind = -1);
    void startIpcServer();

    // for automated tests
    Session &session() { return s; }
    ScreenWidget *screenWidget() const { return screen; }
    bool isRunning() const { return running; }
    void runMode(emu86::RunMode mode, uint32_t addr = 0) { startRun(mode, addr); }
    QString statusText() const;
    void pauseExecution() { pause(); }

protected:
    void closeEvent(QCloseEvent *e) override;

private:
    void buildUi();
    void buildActions();
    void rebuildSourceTabs();
    void startRun(emu86::RunMode mode, uint32_t addr = 0);
    void pause();
    void onTick();
    void stopped(emu86::StopReason why);
    void refreshAll(bool markChanges);
    void refreshBreakpointMarkers();
    void showCurrentLocation();
    void updateActions();
    void reset();
    void stepBack();
    void runToCursor();
    void toggleBreakpointAtCursor();
    void applySpeed();
    void setStatus(const QString &text);
    void showQuickReference();

    Session s;
    ScreenWidget *screen = nullptr;
    QTabWidget *sourceTabs = nullptr;
    QList<CodeEditor *> editors;     // one per source module
    DisasmView *disasm = nullptr;
    RegistersView *regs = nullptr;
    MemoryView *memory = nullptr;
    StackView *stack = nullptr;
    SymbolsView *symbols = nullptr;
    DevicesView *devices = nullptr;
    IoLogView *iolog = nullptr;
    QPlainTextEdit *console = nullptr;
    QLabel *statusState = nullptr;
    QLabel *statusInfo = nullptr;
    QComboBox *speedBox = nullptr;
    QComboBox *cpuBox = nullptr;

    QAction *actOpen, *actReload, *actRun, *actPause, *actStepInto, *actStepOver, *actStepOut, *actStepInstr,
        *actStepBack, *actRunToCursor, *actReset, *actToggleBp, *actClearBps, *actStepIrq, *actStopAtEntry,
        *actBreakInt3;

    QTimer tick;
    QElapsedTimer wall;
    bool running = false;
    qint64 runStartWallNs = 0;
    uint64_t runStartVtime = 0;
    double slowIps = 0;       // > 0: animated execution, instructions per second
    bool maxSpeed = false;
    double slowBudget = 0;
    qint64 lastViewRefresh = 0;
    QString state;
    QLocalServer *server = nullptr;
};
