// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Neil Klingensmith
// emu86 - the emulator / debugger main window.
#include "mainwindow.h"

#include <QAction>
#include <QApplication>
#include <QCloseEvent>
#include <QComboBox>
#include <QDialog>
#include <QDialogButtonBox>
#include <QDockWidget>
#include <QFileDialog>
#include <QFileInfo>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QLabel>
#include <QLocalServer>
#include <QLocalSocket>
#include <QMenuBar>
#include <QMessageBox>
#include <QPlainTextEdit>
#include <QScrollBar>
#include <QSettings>
#include <QStatusBar>
#include <QTabWidget>
#include <QTextBrowser>
#include <QToolBar>
#include <QVBoxLayout>

#include "asmhighlighter.h"
#include "codeeditor.h"
#include "disasm.h"
#include "paths.h"
#include "screenwidget.h"
#include "views.h"

using namespace emu86;

MainWindow::MainWindow()
{
    setWindowTitle("emu86");
    setWindowIcon(QIcon::fromTheme("cpu", QIcon::fromTheme("applications-system")));
    buildUi();
    buildActions();
    QSettings set;
    restoreGeometry(set.value("emu/geometry").toByteArray());
    restoreState(set.value("emu/state").toByteArray());
    speedBox->setCurrentIndex(set.value("emu/speed", speedBox->findData(0.0)).toInt());
    cpuBox->setCurrentIndex(set.value("emu/cpu", 1).toInt());
    actStepIrq->setChecked(set.value("emu/stepIrq", false).toBool());
    actStopAtEntry->setChecked(set.value("emu/stopAtEntry", true).toBool());
    actBreakInt3->setChecked(set.value("emu/breakInt3", true).toBool());
    s.m.setCpuModel(cpuBox->currentIndex() == 0 ? CpuModel::I8086 : CpuModel::I80186);
    applySpeed();

    connect(&s, &Session::serialOutput, this, [this](const QString &t) {
        console->moveCursor(QTextCursor::End);
        console->insertPlainText(t);
        console->verticalScrollBar()->setValue(console->verticalScrollBar()->maximum());
    });
    tick.setInterval(16);
    connect(&tick, &QTimer::timeout, this, &MainWindow::onTick);
    tick.start();
    wall.start();

    rebuildSourceTabs();
    s.restart(false);
    refreshAll(false);
    setStatus(tr("No program loaded - use File > Open, or run a program from the emu86 IDE"));
    updateActions();
}

MainWindow::~MainWindow() = default;

// ------------------------------------------------------------------ UI

void MainWindow::buildUi()
{
    setDockNestingEnabled(true);
    sourceTabs = new QTabWidget;
    sourceTabs->setDocumentMode(true);
    setCentralWidget(sourceTabs);

    auto dock = [this](const QString &title, const QString &name, QWidget *w, Qt::DockWidgetArea area) {
        auto *d = new QDockWidget(title, this);
        d->setObjectName(name);
        d->setWidget(w);
        addDockWidget(area, d);
        return d;
    };
    regs = new RegistersView(&s);
    auto *regsDock = dock(tr("Registers"), "regs", regs, Qt::LeftDockWidgetArea);
    screen = new ScreenWidget(&s.m);
    auto *screenDock = dock(tr("Screen"), "screen", screen, Qt::RightDockWidgetArea);
    disasm = new DisasmView(&s);
    auto *disDock = dock(tr("Disassembly"), "disasm", disasm, Qt::RightDockWidgetArea);
    memory = new MemoryView(&s);
    auto *memDock = dock(tr("Memory"), "memory", memory, Qt::BottomDockWidgetArea);
    stack = new StackView(&s);
    auto *stackDock = dock(tr("Stack"), "stack", stack, Qt::BottomDockWidgetArea);
    symbols = new SymbolsView(&s);
    auto *symDock = dock(tr("Variables"), "symbols", symbols, Qt::BottomDockWidgetArea);
    devices = new DevicesView(&s);
    auto *devDock = dock(tr("Devices"), "devices", devices, Qt::LeftDockWidgetArea);
    iolog = new IoLogView(&s);
    auto *ioDock = dock(tr("I/O Ports"), "iolog", iolog, Qt::BottomDockWidgetArea);
    console = new QPlainTextEdit;
    console->setReadOnly(true);
    console->setFont(QFont("Monospace", 10));
    console->setPlaceholderText(tr("Output written to COM1 (port 3F8h) or the debug port E9h"));
    auto *conDock = dock(tr("Serial / Debug Console"), "console", console, Qt::BottomDockWidgetArea);

    splitDockWidget(screenDock, disDock, Qt::Vertical);
    splitDockWidget(memDock, stackDock, Qt::Horizontal);
    tabifyDockWidget(memDock, symDock);
    tabifyDockWidget(symDock, ioDock);
    tabifyDockWidget(ioDock, conDock);
    tabifyDockWidget(regsDock, devDock);
    memDock->raise();
    regsDock->raise();
    resizeDocks({memDock, stackDock}, {900, 300}, Qt::Horizontal);
    resize(1500, 950);

    statusState = new QLabel;
    statusState->setMinimumWidth(110);
    statusInfo = new QLabel;
    statusBar()->addWidget(statusState);
    statusBar()->addWidget(statusInfo, 1);

    connect(regs, &RegistersView::edited, this, [this] { refreshAll(false); });
    connect(disasm, &DisasmView::breakpointToggled, this, &MainWindow::refreshBreakpointMarkers);
    connect(symbols, &SymbolsView::showMemory, this, [this, memDock](const QString &e) {
        memDock->raise();
        memory->goTo(e);
    });
}

void MainWindow::buildActions()
{
    auto mk = [this](const QString &text, const QString &icon, const QKeySequence &key, const QString &tip) {
        auto *a = new QAction(QIcon::fromTheme(icon), text, this);
        if (!key.isEmpty()) a->setShortcut(key);
        a->setToolTip(tip + (key.isEmpty() ? QString() : QString(" (%1)").arg(key.toString())));
        a->setStatusTip(tip);
        return a;
    };
    actOpen = mk(tr("&Open..."), "document-open", QKeySequence::Open, tr("Open an .asm, .com or disk image"));
    actReload = mk(tr("Re&load"), "view-refresh", QKeySequence("Ctrl+L"), tr("Reassemble and reload the program"));
    actRun = mk(tr("&Run"), "media-playback-start", QKeySequence("F5"), tr("Run until a breakpoint or the end"));
    actPause = mk(tr("&Pause"), "media-playback-pause", QKeySequence("F6"), tr("Pause execution"));
    actStepInto = mk(tr("Step &Into"), "debug-step-into", QKeySequence("F7"),
                     tr("Execute one source line, entering procedures and interrupts"));
    actStepOver = mk(tr("Step &Over"), "debug-step-over", QKeySequence("F8"),
                     tr("Execute one source line; CALL and INT run to completion"));
    actStepOut = mk(tr("Step O&ut"), "debug-step-out", QKeySequence("Shift+F8"),
                    tr("Run until the current procedure or interrupt handler returns"));
    actStepInstr = mk(tr("Step I&nstruction"), "debug-step-instruction", QKeySequence("Alt+F7"),
                      tr("Execute exactly one machine instruction"));
    actStepBack = mk(tr("Step &Back"), "edit-undo", QKeySequence("Shift+F7"),
                     tr("Undo the last instruction (registers and memory; devices are not rewound)"));
    actRunToCursor = mk(tr("Run to &Cursor"), "debug-run-cursor", QKeySequence("F4"),
                        tr("Run until the line under the cursor (or selected disassembly row)"));
    actReset = mk(tr("R&eset"), "system-reboot", QKeySequence("Ctrl+R"), tr("Restart the computer and the program"));
    actToggleBp = mk(tr("Toggle &Breakpoint"), "", QKeySequence("F9"), tr("Toggle a breakpoint on the current line"));
    actClearBps = mk(tr("Clear All Breakpoints"), "", QKeySequence(), tr("Remove all breakpoints"));
    actStepIrq = mk(tr("Step Into Hardware Interrupts"), "", QKeySequence(),
                    tr("When stepping, stop in timer/keyboard interrupt handlers instead of running them silently"));
    actStepIrq->setCheckable(true);
    actStopAtEntry = mk(tr("Stop at Program Start"), "", QKeySequence(),
                        tr("After reset, run the BIOS and stop at the first instruction of the program"));
    actStopAtEntry->setCheckable(true);
    actBreakInt3 = mk(tr("Stop at INT3 Instructions"), "", QKeySequence(), tr("Treat INT3 in the program as a breakpoint"));
    actBreakInt3->setCheckable(true);

    connect(actOpen, &QAction::triggered, this, [this] {
        QSettings set;
        QString f = QFileDialog::getOpenFileName(this, tr("Open program"), set.value("emu/lastDir", paths::examplesDir()).toString(),
                                                 tr("Programs (*.asm *.com *.img *.bin);;All files (*)"));
        if (f.isEmpty()) return;
        set.setValue("emu/lastDir", QFileInfo(f).absolutePath());
        openFile(f);
    });
    connect(actReload, &QAction::triggered, this, [this] {
        pause();
        if (!s.reload()) {
            QMessageBox::warning(this, tr("Reload"), s.lastError);
            return;
        }
        rebuildSourceTabs();
        reset();
    });
    connect(actRun, &QAction::triggered, this, [this] { startRun(RunMode::Continue); });
    connect(actPause, &QAction::triggered, this, &MainWindow::pause);
    connect(actStepInto, &QAction::triggered, this, [this] { startRun(RunMode::StepLine); });
    connect(actStepOver, &QAction::triggered, this, [this] { startRun(RunMode::StepOverLine); });
    connect(actStepOut, &QAction::triggered, this, [this] { startRun(RunMode::StepOut); });
    connect(actStepInstr, &QAction::triggered, this, [this] { startRun(RunMode::StepInstruction); });
    connect(actStepBack, &QAction::triggered, this, &MainWindow::stepBack);
    connect(actRunToCursor, &QAction::triggered, this, &MainWindow::runToCursor);
    connect(actReset, &QAction::triggered, this, &MainWindow::reset);
    connect(actToggleBp, &QAction::triggered, this, &MainWindow::toggleBreakpointAtCursor);
    connect(actClearBps, &QAction::triggered, this, [this] {
        s.clearBreakpoints();
        refreshBreakpointMarkers();
    });
    connect(actStepIrq, &QAction::toggled, this, [this](bool on) { s.dbg.stepIntoHardwareInterrupts = on; });
    connect(actBreakInt3, &QAction::toggled, this, [this](bool on) { s.dbg.breakOnInt3 = on; });

    auto *file = menuBar()->addMenu(tr("&File"));
    file->addAction(actOpen);
    file->addAction(actReload);
    auto *examples = file->addMenu(tr("&Examples"));
    connect(examples, &QMenu::aboutToShow, this, [this, examples] {
        examples->clear();
        QDir d(paths::examplesDir());
        for (const QString &f : d.entryList({"*.asm"}, QDir::Files, QDir::Name))
            examples->addAction(f, this, [this, p = d.filePath(f)] { openFile(p); });
        if (examples->isEmpty()) examples->addAction(tr("(no examples found)"))->setEnabled(false);
    });
    file->addSeparator();
    file->addAction(QIcon::fromTheme("application-exit"), tr("E&xit"), QKeySequence::Quit, this, &QWidget::close);

    auto *dbgMenu = menuBar()->addMenu(tr("&Debug"));
    for (QAction *a : {actRun, actPause, actStepInto, actStepOver, actStepOut, actStepInstr, actStepBack, actRunToCursor})
        dbgMenu->addAction(a);
    dbgMenu->addSeparator();
    dbgMenu->addAction(actToggleBp);
    dbgMenu->addAction(actClearBps);
    dbgMenu->addSeparator();
    dbgMenu->addAction(actReset);
    dbgMenu->addSeparator();
    dbgMenu->addAction(actStepIrq);
    dbgMenu->addAction(actStopAtEntry);
    dbgMenu->addAction(actBreakInt3);

    auto *view = menuBar()->addMenu(tr("&View"));
    for (QDockWidget *d : findChildren<QDockWidget *>()) view->addAction(d->toggleViewAction());

    auto *help = menuBar()->addMenu(tr("&Help"));
    help->addAction(tr("&Quick Reference"), QKeySequence::HelpContents, this, &MainWindow::showQuickReference);
    help->addAction(tr("&About emu86"), this, [this] {
        QMessageBox::about(this, tr("About emu86"),
                           tr("<h3>emu86 1.0</h3><p>An 8086/80186 PC emulator and debugger for teaching "
                              "assembly language and operating systems.</p>"));
    });

    auto *tb = addToolBar(tr("Debug"));
    tb->setObjectName("debugToolbar");
    tb->setToolButtonStyle(Qt::ToolButtonTextBesideIcon);
    for (QAction *a : {actReset, actRun, actPause, actStepInto, actStepOver, actStepOut, actStepInstr, actStepBack})
        tb->addAction(a);
    tb->addSeparator();
    tb->addWidget(new QLabel(tr(" Speed: ")));
    speedBox = new QComboBox;
    speedBox->addItem(tr("1 instruction/s"), 1.0);
    speedBox->addItem(tr("4 instructions/s"), 4.0);
    speedBox->addItem(tr("20 instructions/s"), 20.0);
    speedBox->addItem(tr("200 instructions/s"), 200.0);
    speedBox->addItem(tr("5000 instructions/s"), 5000.0);
    speedBox->addItem(tr("Real time (1 MIPS)"), 0.0);
    speedBox->addItem(tr("Maximum"), -1.0);
    speedBox->setToolTip(tr("Execution speed. Slow speeds animate the program line by line."));
    tb->addWidget(speedBox);
    connect(speedBox, &QComboBox::currentIndexChanged, this, &MainWindow::applySpeed);
    tb->addWidget(new QLabel(tr("  CPU: ")));
    cpuBox = new QComboBox;
    cpuBox->addItem("8086", int(CpuModel::I8086));
    cpuBox->addItem("80186", int(CpuModel::I80186));
    cpuBox->setToolTip(tr("8086: 80186 instructions (PUSH imm, PUSHA, ENTER, SHL r,imm...) stop with an error.\n"
                          "80186: those instructions are allowed. Takes effect immediately."));
    tb->addWidget(cpuBox);
    connect(cpuBox, &QComboBox::currentIndexChanged, this, [this](int i) {
        s.m.setCpuModel(i == 0 ? CpuModel::I8086 : CpuModel::I80186);
        devices->refresh();
    });
}

void MainWindow::applySpeed()
{
    double v = speedBox->currentData().toDouble();
    slowIps = v > 0 ? v : 0;
    maxSpeed = v < 0;
    runStartWallNs = wall.nsecsElapsed();
    runStartVtime = s.m.vtimeNs;
}

void MainWindow::rebuildSourceTabs()
{
    sourceTabs->clear();
    qDeleteAll(editors);
    editors.clear();
    for (size_t i = 0; i < s.map.modules.size(); i++) {
        const SourceModule &mod = s.map.modules[i];
        auto *ed = new CodeEditor;
        ed->setReadOnly(true);
        ed->setBreakpointsEnabled(true);
        new AsmHighlighter(ed->document());
        QStringList lines;
        for (auto &l : mod.lines) lines << QString::fromStdString(l);
        ed->setPlainText(lines.join('\n'));
        ed->setCodeLines(s.codeLines(int(i)));
        bool bios = int(i) == s.biosModule();
        sourceTabs->addTab(ed, bios ? tr("bios.asm (built-in BIOS)") : QFileInfo(QString::fromStdString(mod.name)).fileName());
        connect(ed, &CodeEditor::breakpointToggled, this, [this, i](int line) {
            s.toggleBreakpointLine(int(i), line);
            refreshBreakpointMarkers();
        });
        editors.append(ed);
    }
    if (s.programModule() < 0 && s.hasProgram) {
        auto *note = new QLabel(tr("This program has no source listing - use the Disassembly view."));
        note->setAlignment(Qt::AlignCenter);
        sourceTabs->insertTab(0, note, s.title);
        editors.prepend(nullptr);
    }
    sourceTabs->setCurrentIndex(0);
    symbols->rebuild();
    refreshBreakpointMarkers();
}

// ------------------------------------------------------------------ loading

bool MainWindow::openFile(const QString &path, int kind)
{
    pause();
    QString ext = QFileInfo(path).suffix().toLower();
    bool ok;
    if (ext == "asm" || ext == "s" || ext == "nasm" || ext == "inc") {
        ok = s.loadAsm(path, kind);
    } else {
        ProgramKind k = kind >= 0 ? ProgramKind(kind) : (ext == "com" ? ProgramKind::Com : ProgramKind::Boot);
        ok = s.loadBinary(path, k);
    }
    if (!ok) {
        QMessageBox::warning(this, tr("Cannot load program"), s.lastError);
        return false;
    }
    rebuildSourceTabs();
    console->clear();
    reset();
    return true;
}

bool MainWindow::openFromArgs(const QStringList &args, QString *error)
{
    QString file, source, listing, mapFile;
    int kind = -1;
    for (int i = 0; i < args.size(); i++) {
        const QString &a = args[i];
        auto next = [&]() { return i + 1 < args.size() ? args[++i] : QString(); };
        if (a == "--kind" || a == "--type") {
            QString k = next();
            kind = k == "boot" ? int(ProgramKind::Boot) : int(ProgramKind::Com);
        } else if (a == "--com") kind = int(ProgramKind::Com);
        else if (a == "--boot") kind = int(ProgramKind::Boot);
        else if (a == "--source") source = next();
        else if (a == "--listing") listing = next();
        else if (a == "--map") mapFile = next();
        else if (a == "--cpu") cpuBox->setCurrentIndex(next() == "8086" ? 0 : 1);
        else if (!a.startsWith("--")) file = a;
    }
    if (file.isEmpty()) return true;
    pause();
    bool ok;
    if (!listing.isEmpty()) {
        ProgramKind k = kind >= 0 ? ProgramKind(kind) : ProgramKind::Com;
        ok = s.loadBinary(file, k, source, listing, mapFile);
        if (ok) {
            rebuildSourceTabs();
            console->clear();
            reset();
        } else {
            QMessageBox::warning(this, tr("Cannot load program"), s.lastError);
        }
    } else {
        ok = openFile(file, kind);
    }
    if (!ok && error) *error = s.lastError;
    return ok;
}

void MainWindow::startIpcServer()
{
    server = new QLocalServer(this);
    if (!server->listen(paths::ipcName())) {
        QLocalSocket probe;
        probe.connectToServer(paths::ipcName());
        if (probe.waitForConnected(200)) return;  // another emulator owns the name
        QLocalServer::removeServer(paths::ipcName());
        server->listen(paths::ipcName());
    }
    connect(server, &QLocalServer::newConnection, this, [this] {
        while (QLocalSocket *c = server->nextPendingConnection()) {
            connect(c, &QLocalSocket::readyRead, this, [this, c] {
                if (!c->canReadLine()) return;
                QJsonObject o = QJsonDocument::fromJson(c->readLine()).object();
                QStringList args;
                for (auto v : o.value("args").toArray()) args << v.toString();
                QString err;
                bool ok = openFromArgs(args, &err);
                c->write(ok ? "ok\n" : ("error " + err.toUtf8() + "\n"));
                c->flush();
                c->disconnectFromServer();
                setWindowState((windowState() & ~Qt::WindowMinimized) | Qt::WindowActive);
                raise();
                activateWindow();
            });
            connect(c, &QLocalSocket::disconnected, c, &QObject::deleteLater);
        }
    });
}

// ------------------------------------------------------------------ execution

void MainWindow::reset()
{
    pause();
    s.restart(actStopAtEntry->isChecked());
    memory->snapshot();
    memory->reapply();
    iolog->clear();
    runStartWallNs = wall.nsecsElapsed();
    runStartVtime = s.m.vtimeNs;
    refreshAll(false);
    setWindowTitle(s.hasProgram ? QString("%1 - emu86").arg(s.title) : QString("emu86"));
    if (s.hasProgram)
        setStatus(actStopAtEntry->isChecked()
                      ? tr("Ready at the first instruction of %1. Press F7 to step or F5 to run.").arg(s.title)
                      : tr("Reset: the CPU will start at the BIOS reset vector F000:FFF0."));
    state = tr("Paused");
    updateActions();
}

void MainWindow::startRun(RunMode mode, uint32_t addr)
{
    if (s.m.stop == MachineStop::Exited || s.m.stop == MachineStop::Unsupported) {
        setStatus(tr("The program has finished. Press Reset (Ctrl+R) to run it again."));
        return;
    }
    if (s.m.stop == MachineStop::HaltedForever) s.m.stop = MachineStop::None;
    memory->snapshot();
    s.dbg.stepIntoHardwareInterrupts = actStepIrq->isChecked();
    s.dbg.breakOnInt3 = actBreakInt3->isChecked();
    s.dbg.begin(mode, addr);
    running = true;
    slowBudget = 0;
    runStartWallNs = wall.nsecsElapsed();
    runStartVtime = s.m.vtimeNs;
    state = mode == RunMode::Continue ? tr("Running") : tr("Stepping");
    updateActions();
    if (mode != RunMode::Continue && mode != RunMode::RunTo) {
        // steps normally finish immediately; do the first slice now for a snappy UI
        bool saveMax = maxSpeed;
        double saveSlow = slowIps;
        maxSpeed = false;
        slowIps = 0;
        onTick();
        maxSpeed = saveMax;
        slowIps = saveSlow;
    }
}

void MainWindow::pause()
{
    if (!running) return;
    s.dbg.cancel();
    running = false;
    state = tr("Paused");
    refreshAll(true);
    setStatus(tr("Paused at %1:%2").arg(hex4(s.m.cpu.regs.s[CS]), hex4(s.m.cpu.regs.ip)));
    updateActions();
}

void MainWindow::onTick()
{
    if (!running) return;
    QElapsedTimer t;
    t.start();
    StopReason why = StopReason::None;
    const bool stepping = s.dbg.mode() != RunMode::Continue && s.dbg.mode() != RunMode::RunTo;
    if (slowIps > 0 && !stepping) {
        slowBudget += slowIps * tick.interval() / 1000.0;
        uint64_t n = uint64_t(slowBudget);
        slowBudget -= double(n);
        if (n > 0) why = s.dbg.run(n, UINT64_MAX);
        if (why == StopReason::WaitingForInput) why = StopReason::None;
        if (why == StopReason::None) {
            refreshAll(false);
            screen->refresh();
            return;
        }
    } else {
        qint64 nowNs = wall.nsecsElapsed();
        uint64_t limit = UINT64_MAX;
        if (!maxSpeed) {
            limit = runStartVtime + uint64_t(nowNs - runStartWallNs);
            // if the host cannot keep up, do not try to catch up more than 100 ms
            if (limit > s.m.vtimeNs + 100000000ull) {
                runStartVtime = s.m.vtimeNs + 100000000ull - uint64_t(nowNs - runStartWallNs);
                limit = s.m.vtimeNs + 100000000ull;
            }
        }
        do {
            why = s.dbg.run(20000, limit);
            if (why == StopReason::WaitingForInput) {
                why = StopReason::None;
                break;
            }
        } while (why == StopReason::None && t.elapsed() < 14 && s.m.vtimeNs < limit);
    }
    if (why != StopReason::None) {
        stopped(why);
        return;
    }
    screen->refresh();
    qint64 now = wall.elapsed();
    if (now - lastViewRefresh > 300) {
        lastViewRefresh = now;
        regs->refresh(false);
        statusInfo->setText(statusText());
    }
}

void MainWindow::stopped(StopReason why)
{
    running = false;
    state = tr("Paused");
    QString where = QString("%1:%2").arg(hex4(s.m.cpu.regs.s[CS]), hex4(s.m.cpu.regs.ip));
    switch (why) {
    case StopReason::StepComplete: setStatus(tr("Stopped at %1").arg(where)); break;
    case StopReason::Breakpoint: setStatus(tr("Breakpoint hit at %1").arg(where)); break;
    case StopReason::Int3: setStatus(tr("INT3 instruction at %1 (press F7 to step into it, F5 to continue)").arg(where)); break;
    case StopReason::Exited:
        state = tr("Finished");
        setStatus(tr("The program exited with code %1. Press Reset (Ctrl+R) to run it again.").arg(s.m.exitCode));
        break;
    case StopReason::Unsupported:
        state = tr("Error");
        setStatus(QString::fromStdString(s.m.stopMessage));
        QMessageBox::warning(this, tr("Unsupported instruction"), QString::fromStdString(s.m.stopMessage));
        break;
    case StopReason::HaltedForever:
        state = tr("Halted");
        setStatus(tr("The CPU executed HLT with interrupts disabled (CLI) - it will never continue. "
                     "Press Reset to restart."));
        break;
    case StopReason::Reset:
        setStatus(tr("The program reset the computer"));
        break;
    default: break;
    }
    refreshAll(true);
    updateActions();
}

void MainWindow::stepBack()
{
    if (running) return;
    if (!s.m.stepBack()) {
        setStatus(tr("No more history to step back through"));
        return;
    }
    refreshAll(true);
    setStatus(tr("Stepped back to %1:%2 (device state is not rewound)").arg(hex4(s.m.cpu.regs.s[CS]), hex4(s.m.cpu.regs.ip)));
    updateActions();
}

void MainWindow::runToCursor()
{
    uint32_t addr = UINT32_MAX;
    if (disasm->hasFocus()) addr = disasm->selectedAddress();
    if (addr == UINT32_MAX) {
        int idx = sourceTabs->currentIndex();
        if (idx >= 0 && idx < editors.size() && editors[idx]) {
            int line = editors[idx]->textCursor().blockNumber() + 1;
            const SourceModule &mod = s.map.modules[size_t(idx - (s.programModule() < 0 && s.hasProgram ? 1 : 0))];
            int l = mod.nearestLineWithCode(line);
            if (l > 0) addr = mod.addressOfLine(l);
        }
    }
    if (addr == UINT32_MAX) addr = disasm->selectedAddress();
    if (addr == UINT32_MAX) {
        setStatus(tr("Put the cursor on a source line (or select a disassembly row) first"));
        return;
    }
    startRun(RunMode::RunTo, addr);
}

void MainWindow::toggleBreakpointAtCursor()
{
    if (disasm->hasFocus() && disasm->selectedAddress() != UINT32_MAX) {
        s.toggleBreakpointAddress(disasm->selectedAddress());
    } else {
        int idx = sourceTabs->currentIndex();
        if (idx < 0 || idx >= editors.size() || !editors[idx]) return;
        int module = idx - (s.programModule() < 0 && s.hasProgram ? 1 : 0);
        s.toggleBreakpointLine(module, editors[idx]->textCursor().blockNumber() + 1);
    }
    refreshBreakpointMarkers();
}

// ------------------------------------------------------------------ views

void MainWindow::refreshBreakpointMarkers()
{
    int offset = (s.programModule() < 0 && s.hasProgram) ? 1 : 0;
    for (int i = 0; i < editors.size(); i++)
        if (editors[i]) editors[i]->setBreakpoints(s.breakpointLines(i - offset));
    disasm->refresh();
}

void MainWindow::refreshAll(bool markChanges)
{
    regs->refresh(markChanges);
    regs->setEditable(!running);
    memory->refresh();
    stack->refresh();
    disasm->refresh();
    symbols->refresh();
    devices->refresh();
    iolog->refresh();
    screen->refresh();
    showCurrentLocation();
    statusInfo->setText(statusText());
}

void MainWindow::showCurrentLocation()
{
    int mod = -1, line = -1;
    s.map.locate(s.m.cpu.linearIP(), &mod, &line);
    int offset = (s.programModule() < 0 && s.hasProgram) ? 1 : 0;
    for (int i = 0; i < editors.size(); i++) {
        if (!editors[i]) continue;
        bool here = (i - offset) == mod;
        editors[i]->setExecutionLine(here ? line : -1);
        if (here && sourceTabs->currentIndex() != i) sourceTabs->setCurrentIndex(i);
    }
}

QString MainWindow::statusText() const
{
    return tr("%1 | CS:IP %2:%3 | %4 instructions | %5 ms")
        .arg(cpuModelName(s.m.cpu.model))
        .arg(hex4(s.m.cpu.regs.s[CS]), hex4(s.m.cpu.regs.ip))
        .arg(s.m.cpu.instructionCount)
        .arg(double(s.m.vtimeNs) / 1e6, 0, 'f', 1);
}

void MainWindow::setStatus(const QString &text)
{
    statusState->setText("<b>" + state + "</b>");
    statusBar()->showMessage(text);
}

void MainWindow::updateActions()
{
    const bool finished = s.m.stop == MachineStop::Exited || s.m.stop == MachineStop::Unsupported;
    actRun->setEnabled(!running && !finished);
    actPause->setEnabled(running);
    for (QAction *a : {actStepInto, actStepOver, actStepOut, actStepInstr, actRunToCursor})
        a->setEnabled(!running && !finished);
    actStepBack->setEnabled(!running && s.m.canStepBack());
    actReload->setEnabled(!s.asmPath.isEmpty() || !s.binPath.isEmpty());
    statusState->setText("<b>" + state + "</b>");
}

void MainWindow::closeEvent(QCloseEvent *e)
{
    QSettings set;
    set.setValue("emu/geometry", saveGeometry());
    set.setValue("emu/state", saveState());
    set.setValue("emu/speed", speedBox->currentIndex());
    set.setValue("emu/cpu", cpuBox->currentIndex());
    set.setValue("emu/stepIrq", actStepIrq->isChecked());
    set.setValue("emu/stopAtEntry", actStopAtEntry->isChecked());
    set.setValue("emu/breakInt3", actBreakInt3->isChecked());
    e->accept();
}

void MainWindow::showQuickReference()
{
    static const char *html = R"(
<h2>emu86 quick reference</h2>
<h3>Debugger keys</h3>
<table>
<tr><td><b>F5</b></td><td>Run</td><td><b>F6</b></td><td>Pause</td></tr>
<tr><td><b>F7</b></td><td>Step into (one source line)</td><td><b>F8</b></td><td>Step over (CALL/INT run to completion)</td></tr>
<tr><td><b>Shift+F8</b></td><td>Step out of procedure</td><td><b>Alt+F7</b></td><td>Step one instruction</td></tr>
<tr><td><b>Shift+F7</b></td><td>Step back</td><td><b>F4</b></td><td>Run to cursor</td></tr>
<tr><td><b>F9</b></td><td>Toggle breakpoint (or click the margin)</td><td><b>Ctrl+R</b></td><td>Reset</td></tr>
</table>
<h3>Program types</h3>
<p><b>.COM program</b> (<code>org 100h</code>): loaded at 0700:0100 with CS=DS=ES=SS=0700h, SP=FFFEh.
DOS services INT 21h are available. End with <code>mov ax,4C00h / int 21h</code> or <code>ret</code>.</p>
<p><b>Boot sector</b> (<code>org 7C00h</code>, ends with <code>dw 0AA55h</code>): the file becomes a hard disk image.
The BIOS loads sector 0 to 0000:7C00 and jumps there with DL=80h. Later sectors can be read with INT 13h.</p>
<h3>BIOS services</h3>
<table>
<tr><td>INT 10h</td><td>AH=00 set mode (03h text, 13h 320x200x256), 01 cursor shape, 02 set cursor, 03 get cursor,
05 page, 06/07 scroll, 08 read char, 09/0A write char, 0C/0D pixel, 0E teletype, 0F get mode, 10 palette, 13 write string</td></tr>
<tr><td>INT 13h</td><td>Hard disk 80h: AH=00 reset, 02 read CHS, 03 write CHS, 08 parameters, 41/42/43/48 extended (LBA)</td></tr>
<tr><td>INT 16h</td><td>AH=00 wait for key (AH=scan, AL=ASCII), 01 check key (ZF=1: none), 02 shift flags</td></tr>
<tr><td>INT 1Ah</td><td>AH=00 timer ticks (CX:DX, 18.2/s), 02 RTC time (BCD), 04 RTC date</td></tr>
<tr><td>INT 15h</td><td>AH=86h wait CX:DX microseconds</td></tr>
<tr><td>INT 11h/12h</td><td>equipment list / memory size (KB)</td></tr>
</table>
<h3>DOS services (.COM programs only)</h3>
<table>
<tr><td>INT 21h</td><td>AH=01 read char+echo, 02 write DL, 06 direct I/O, 07/08 read char, 09 write $-string DS:DX,
0A buffered input, 0B input status, 25/35 set/get vector, 2A date, 2C time, 30 version, 4C exit (AL=code)</td></tr>
<tr><td>INT 20h</td><td>exit</td></tr>
</table>
<h3>Hardware</h3>
<table>
<tr><td>20h/21h, A0h/A1h</td><td>8259 PICs (IRQ0-7 at vectors 08h-0Fh, IRQ8-15 at 70h-77h)</td></tr>
<tr><td>40h-43h</td><td>8253 timer (channel 0 = IRQ0, 18.2 Hz)</td></tr>
<tr><td>60h/64h</td><td>8042 keyboard controller (IRQ1, scan code set 1)</td></tr>
<tr><td>70h/71h</td><td>CMOS real-time clock</td></tr>
<tr><td>1F0h-1F7h, 3F6h</td><td>ATA hard disk (PIO)</td></tr>
<tr><td>3D4h/3D5h, 3DAh, 3C8h/3C9h</td><td>VGA CRTC (cursor 0Eh/0Fh), status, DAC palette</td></tr>
<tr><td>B8000h / A0000h</td><td>text / mode 13h video memory</td></tr>
<tr><td>3F8h, E9h</td><td>COM1 serial and debug port (shown in the console view)</td></tr>
</table>
)";
    auto *dlg = new QDialog(this);
    dlg->setWindowTitle(tr("emu86 quick reference"));
    dlg->setAttribute(Qt::WA_DeleteOnClose);
    auto *lay = new QVBoxLayout(dlg);
    auto *tb = new QTextBrowser;
    tb->setHtml(html);
    lay->addWidget(tb);
    auto *bb = new QDialogButtonBox(QDialogButtonBox::Close);
    connect(bb, &QDialogButtonBox::rejected, dlg, &QDialog::close);
    lay->addWidget(bb);
    dlg->resize(820, 700);
    dlg->show();
}
