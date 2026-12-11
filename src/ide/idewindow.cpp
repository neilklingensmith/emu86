// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Neil Klingensmith
// emu86 IDE.
#include "idewindow.h"

#include <QAction>
#include <QApplication>
#include <QCloseEvent>
#include <QComboBox>
#include <QDir>
#include <QDockWidget>
#include <QFile>
#include <QFileDialog>
#include <QFileInfo>
#include <QHBoxLayout>
#include <QInputDialog>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QLabel>
#include <QLineEdit>
#include <QListWidget>
#include <QLocalSocket>
#include <QMenuBar>
#include <QMessageBox>
#include <QProcess>
#include <QPushButton>
#include <QRegularExpression>
#include <QSaveFile>
#include <QSettings>
#include <QStatusBar>
#include <QTabWidget>
#include <QTextBlock>
#include <QToolBar>
#include <QToolButton>
#include <QVBoxLayout>

#include "asmhighlighter.h"
#include "assembler.h"
#include "codeeditor.h"
#include "paths.h"

static const char *kComTemplate = R"(; %1 - describe what your program does here
;
; A .COM program: the emulator loads it at 0700:0100 with CS=DS=ES=SS.

        org 100h

start:
        mov ah, 09h             ; DOS: print the $-terminated string at DS:DX
        mov dx, message
        int 21h

        mov ax, 4C00h           ; DOS: exit with return code 0
        int 21h

message db 'Hello, world!', 13, 10, '$'
)";

static const char *kBootTemplate = R"(; %1 - a boot sector
;
; The BIOS loads the first sector of the disk (512 bytes) to 0000:7C00 and
; jumps to it with DL = boot drive.  Only BIOS services are available.

        org 7C00h
        bits 16

start:
        cli
        xor ax, ax
        mov ds, ax
        mov es, ax
        mov ss, ax
        mov sp, 7C00h           ; stack just below the boot sector
        sti

        mov si, message
.next:  lodsb                   ; AL = [DS:SI], SI = SI + 1
        or al, al
        jz .done
        mov ah, 0Eh             ; BIOS teletype output
        int 10h
        jmp .next

.done:  hlt
        jmp .done

message db 'Hello from my boot sector!', 13, 10, 0

        times 510-($-$$) db 0   ; pad to 510 bytes
        dw 0AA55h               ; boot signature
)";

// One-line descriptions shown in the status bar for the instruction under the cursor.
static QString instructionHint(const QString &m)
{
    static const QHash<QString, QString> h = {
        {"mov", "MOV dst, src - copy src into dst"},
        {"add", "ADD dst, src - dst = dst + src (sets CF OF SF ZF AF PF)"},
        {"adc", "ADC dst, src - dst = dst + src + CF"},
        {"sub", "SUB dst, src - dst = dst - src"},
        {"sbb", "SBB dst, src - dst = dst - src - CF"},
        {"cmp", "CMP a, b - compute a - b and set flags only (use before Jcc)"},
        {"and", "AND dst, src - bitwise AND (CF=OF=0)"},
        {"or", "OR dst, src - bitwise OR (CF=OF=0)"},
        {"xor", "XOR dst, src - bitwise exclusive OR; XOR AX,AX clears AX"},
        {"test", "TEST a, b - bitwise AND that only sets flags"},
        {"not", "NOT x - invert all bits"},
        {"neg", "NEG x - two's complement negation, x = 0 - x"},
        {"inc", "INC x - x = x + 1 (CF unchanged)"},
        {"dec", "DEC x - x = x - 1 (CF unchanged)"},
        {"mul", "MUL src - unsigned multiply: AX = AL*src8, or DX:AX = AX*src16"},
        {"imul", "IMUL src - signed multiply (80186: IMUL reg, src, imm)"},
        {"div", "DIV src - unsigned divide: AL=AX/src8 AH=rem, or AX=DX:AX/src16 DX=rem"},
        {"idiv", "IDIV src - signed divide (like DIV)"},
        {"shl", "SHL x, count - shift left (count = 1 or CL; 80186: immediate)"},
        {"sal", "SAL x, count - same as SHL"},
        {"shr", "SHR x, count - logical shift right (zero fill)"},
        {"sar", "SAR x, count - arithmetic shift right (sign fill)"},
        {"rol", "ROL x, count - rotate left"},
        {"ror", "ROR x, count - rotate right"},
        {"rcl", "RCL x, count - rotate left through carry"},
        {"rcr", "RCR x, count - rotate right through carry"},
        {"push", "PUSH src - SP = SP - 2, [SS:SP] = src"},
        {"pop", "POP dst - dst = [SS:SP], SP = SP + 2"},
        {"pushf", "PUSHF - push the FLAGS register"},
        {"popf", "POPF - pop into the FLAGS register"},
        {"pusha", "PUSHA (80186) - push AX CX DX BX SP BP SI DI"},
        {"popa", "POPA (80186) - pop DI SI BP (SP) BX DX CX AX"},
        {"call", "CALL target - push the return address and jump"},
        {"ret", "RET [n] - pop the return address (and discard n bytes of arguments)"},
        {"retf", "RETF [n] - far return: pop IP and CS"},
        {"jmp", "JMP target - jump unconditionally"},
        {"je", "JE/JZ - jump if equal (ZF=1)"}, {"jz", "JZ/JE - jump if zero (ZF=1)"},
        {"jne", "JNE/JNZ - jump if not equal (ZF=0)"}, {"jnz", "JNZ/JNE - jump if not zero (ZF=0)"},
        {"ja", "JA - jump if above (unsigned >): CF=0 and ZF=0"},
        {"jae", "JAE/JNC - jump if above or equal (unsigned >=): CF=0"},
        {"jb", "JB/JC - jump if below (unsigned <): CF=1"},
        {"jbe", "JBE - jump if below or equal (unsigned <=)"},
        {"jg", "JG - jump if greater (signed >)"}, {"jge", "JGE - jump if greater or equal (signed >=)"},
        {"jl", "JL - jump if less (signed <): SF != OF"}, {"jle", "JLE - jump if less or equal (signed <=)"},
        {"jc", "JC - jump if carry (CF=1)"}, {"jnc", "JNC - jump if no carry (CF=0)"},
        {"js", "JS - jump if sign (negative)"}, {"jns", "JNS - jump if not sign"},
        {"jo", "JO - jump if overflow"}, {"jno", "JNO - jump if no overflow"},
        {"jcxz", "JCXZ target - jump if CX = 0"},
        {"loop", "LOOP target - CX = CX - 1; jump if CX != 0"},
        {"loope", "LOOPE target - CX = CX - 1; jump if CX != 0 and ZF=1"},
        {"loopne", "LOOPNE target - CX = CX - 1; jump if CX != 0 and ZF=0"},
        {"int", "INT n - call interrupt handler n (push FLAGS, CS, IP; clear IF)"},
        {"iret", "IRET - return from an interrupt handler (pop IP, CS, FLAGS)"},
        {"cli", "CLI - disable hardware interrupts (IF=0)"},
        {"sti", "STI - enable hardware interrupts (IF=1)"},
        {"hlt", "HLT - halt until the next hardware interrupt"},
        {"nop", "NOP - no operation"},
        {"clc", "CLC - clear carry flag"}, {"stc", "STC - set carry flag"}, {"cmc", "CMC - complement carry"},
        {"cld", "CLD - clear direction flag: string instructions count up"},
        {"std", "STD - set direction flag: string instructions count down"},
        {"lea", "LEA reg, [mem] - load the address (offset) of mem, not its contents"},
        {"lds", "LDS reg, [mem] - load a far pointer into DS:reg"},
        {"les", "LES reg, [mem] - load a far pointer into ES:reg"},
        {"xchg", "XCHG a, b - swap a and b"},
        {"xlat", "XLAT - AL = [DS:BX + AL]"}, {"xlatb", "XLATB - AL = [DS:BX + AL]"},
        {"in", "IN AL/AX, port - read from an I/O port (port is an imm8 or DX)"},
        {"out", "OUT port, AL/AX - write to an I/O port (port is an imm8 or DX)"},
        {"cbw", "CBW - sign-extend AL into AX"}, {"cwd", "CWD - sign-extend AX into DX:AX"},
        {"lahf", "LAHF - AH = low byte of FLAGS"}, {"sahf", "SAHF - low byte of FLAGS = AH"},
        {"movsb", "MOVSB - [ES:DI] = [DS:SI]; SI, DI += 1 (or -1 if DF=1). REP repeats CX times"},
        {"movsw", "MOVSW - copy a word from DS:SI to ES:DI"},
        {"stosb", "STOSB - [ES:DI] = AL; DI += 1"}, {"stosw", "STOSW - [ES:DI] = AX; DI += 2"},
        {"lodsb", "LODSB - AL = [DS:SI]; SI += 1"}, {"lodsw", "LODSW - AX = [DS:SI]; SI += 2"},
        {"cmpsb", "CMPSB - compare [DS:SI] with [ES:DI]; use with REPE/REPNE"},
        {"scasb", "SCASB - compare AL with [ES:DI]; use with REPE/REPNE"},
        {"rep", "REP - repeat the string instruction CX times"},
        {"repe", "REPE - repeat while equal (ZF=1) and CX != 0"},
        {"repne", "REPNE - repeat while not equal (ZF=0) and CX != 0"},
        {"enter", "ENTER size, 0 (80186) - push BP; BP = SP; SP -= size"},
        {"leave", "LEAVE (80186) - SP = BP; pop BP"},
        {"org", "ORG addr - the address where this code will be loaded (100h for .COM, 7C00h for a boot sector)"},
        {"db", "DB - define bytes: db 1, 2, 'text', 0"}, {"dw", "DW - define 16-bit words"},
        {"dd", "DD - define 32-bit double words"}, {"times", "TIMES n ... - repeat a line n times"},
        {"equ", "EQU - define a constant: NAME equ 10"}, {"resb", "RESB n - reserve n bytes"},
        {"bits", "BITS 16 - generate 16-bit code"}, {"section", "SECTION name - switch to another section"},
    };
    return h.value(m.toLower());
}

IdeWindow::IdeWindow()
{
    setWindowTitle("emu86 IDE");
    tabs = new QTabWidget;
    tabs->setTabsClosable(true);
    tabs->setMovable(true);
    tabs->setDocumentMode(true);
    connect(tabs, &QTabWidget::tabCloseRequested, this, &IdeWindow::closeTab);
    connect(tabs, &QTabWidget::currentChanged, this, &IdeWindow::updateTitle);

    // find bar
    findBar = new QWidget;
    auto *fl = new QHBoxLayout(findBar);
    fl->setContentsMargins(4, 2, 4, 2);
    findEdit = new QLineEdit;
    findEdit->setPlaceholderText(tr("Find"));
    auto *nextBtn = new QPushButton(tr("Next"));
    auto *prevBtn = new QPushButton(tr("Previous"));
    auto *closeBtn = new QToolButton;
    closeBtn->setText(QString::fromUtf8("✕"));
    fl->addWidget(new QLabel(tr("Find:")));
    fl->addWidget(findEdit, 1);
    fl->addWidget(prevBtn);
    fl->addWidget(nextBtn);
    fl->addWidget(closeBtn);
    findBar->hide();
    connect(findEdit, &QLineEdit::returnPressed, this, [this] { findNext(false); });
    connect(nextBtn, &QPushButton::clicked, this, [this] { findNext(false); });
    connect(prevBtn, &QPushButton::clicked, this, [this] { findNext(true); });
    connect(closeBtn, &QToolButton::clicked, findBar, &QWidget::hide);

    auto *central = new QWidget;
    auto *cl = new QVBoxLayout(central);
    cl->setContentsMargins(0, 0, 0, 0);
    cl->setSpacing(0);
    cl->addWidget(tabs, 1);
    cl->addWidget(findBar);
    setCentralWidget(central);

    messages = new QListWidget;
    messages->setFont(QFont("Monospace", 10));
    auto *msgDock = new QDockWidget(tr("Assembler Output"), this);
    msgDock->setObjectName("messages");
    msgDock->setWidget(messages);
    addDockWidget(Qt::BottomDockWidgetArea, msgDock);
    connect(messages, &QListWidget::itemActivated, this, [this](QListWidgetItem *it) {
        int line = it->data(Qt::UserRole).toInt();
        QString file = it->data(Qt::UserRole + 1).toString();
        if (line <= 0) return;
        if (!file.isEmpty() && (!currentDoc() || QFileInfo(currentDoc()->path) != QFileInfo(file))) openFile(file);
        if (CodeEditor *e = currentEditor()) e->gotoLine(line);
    });

    hint = new QLabel;
    statusBar()->addWidget(hint, 1);

    // ---------------------------------------------------------- actions
    auto mk = [this](const QString &text, const QString &icon, const QKeySequence &key, const QString &tip) {
        auto *a = new QAction(QIcon::fromTheme(icon), text, this);
        if (!key.isEmpty()) a->setShortcut(key);
        a->setToolTip(tip + (key.isEmpty() ? QString() : QString(" (%1)").arg(key.toString())));
        a->setStatusTip(tip);
        return a;
    };
    QAction *actNewCom = mk(tr("New .COM Program"), "document-new", QKeySequence::New, tr("New DOS-style .COM program"));
    QAction *actNewBoot = mk(tr("New Boot Sector"), "document-new", QKeySequence("Ctrl+Shift+N"), tr("New boot sector program"));
    QAction *actNewEmpty = mk(tr("New Empty File"), "document-new", QKeySequence(), tr("New empty file"));
    QAction *actOpen = mk(tr("&Open..."), "document-open", QKeySequence::Open, tr("Open a source file"));
    QAction *actSave = mk(tr("&Save"), "document-save", QKeySequence::Save, tr("Save"));
    QAction *actSaveAs = mk(tr("Save &As..."), "document-save-as", QKeySequence::SaveAs, tr("Save under a new name"));
    QAction *actClose = mk(tr("&Close"), "document-close", QKeySequence::Close, tr("Close this file"));
    QAction *actAssemble = mk(tr("&Assemble"), "run-build", QKeySequence("Ctrl+B"), tr("Assemble with NASM and show errors"));
    QAction *actRun = mk(tr("&Run in Emulator"), "media-playback-start", QKeySequence("F5"),
                         tr("Assemble and open the program in the emu86 emulator/debugger"));
    QAction *actFind = mk(tr("&Find..."), "edit-find", QKeySequence::Find, tr("Find text"));
    QAction *actFindNext = mk(tr("Find &Next"), "", QKeySequence::FindNext, tr("Find next"));
    QAction *actGoto = mk(tr("&Go to Line..."), "", QKeySequence("Ctrl+G"), tr("Go to a line number"));
    QAction *actZoomIn = mk(tr("Zoom &In"), "zoom-in", QKeySequence::ZoomIn, tr("Larger font"));
    QAction *actZoomOut = mk(tr("Zoom &Out"), "zoom-out", QKeySequence::ZoomOut, tr("Smaller font"));
    QAction *actNasm = mk(tr("NASM Location..."), "", QKeySequence(), tr("Choose the NASM executable"));

    connect(actNewCom, &QAction::triggered, this, [this] { newFile("com"); });
    connect(actNewBoot, &QAction::triggered, this, [this] { newFile("boot"); });
    connect(actNewEmpty, &QAction::triggered, this, [this] { newFile("empty"); });
    connect(actOpen, &QAction::triggered, this, [this] {
        QSettings set;
        QStringList files = QFileDialog::getOpenFileNames(this, tr("Open"), set.value("ide/lastDir", QDir::homePath()).toString(),
                                                          tr("Assembly (*.asm *.s *.inc *.nasm);;All files (*)"));
        for (const QString &f : files) openFile(f);
        if (!files.isEmpty()) set.setValue("ide/lastDir", QFileInfo(files[0]).absolutePath());
    });
    connect(actSave, &QAction::triggered, this, [this] { if (Doc *d = currentDoc()) save(d); });
    connect(actSaveAs, &QAction::triggered, this, [this] { if (Doc *d = currentDoc()) save(d, true); });
    connect(actClose, &QAction::triggered, this, [this] { closeTab(tabs->currentIndex()); });
    connect(actAssemble, &QAction::triggered, this, [this] { assemble(); });
    connect(actRun, &QAction::triggered, this, &IdeWindow::run);
    connect(actFind, &QAction::triggered, this, &IdeWindow::showFindBar);
    connect(actFindNext, &QAction::triggered, this, [this] { findNext(false); });
    connect(actGoto, &QAction::triggered, this, &IdeWindow::gotoLine);
    connect(actZoomIn, &QAction::triggered, this, [this] { for (auto &d : docs) d.editor->setZoom(1); });
    connect(actZoomOut, &QAction::triggered, this, [this] { for (auto &d : docs) d.editor->setZoom(-1); });
    connect(actNasm, &QAction::triggered, this, [this] {
        QSettings set;
        bool ok;
        QString p = QInputDialog::getText(this, tr("NASM"), tr("Path of the NASM assembler:"), QLineEdit::Normal,
                                          set.value("nasm", "nasm").toString(), &ok);
        if (ok && !p.isEmpty()) set.setValue("nasm", p);
    });

    auto *file = menuBar()->addMenu(tr("&File"));
    file->addAction(actNewCom);
    file->addAction(actNewBoot);
    file->addAction(actNewEmpty);
    file->addAction(actOpen);
    recentMenu = file->addMenu(tr("Open &Recent"));
    rebuildRecentMenu();
    auto *examples = file->addMenu(tr("&Examples"));
    connect(examples, &QMenu::aboutToShow, this, [this, examples] {
        examples->clear();
        QDir d(paths::examplesDir());
        for (const QString &f : d.entryList({"*.asm"}, QDir::Files, QDir::Name))
            examples->addAction(f, this, [this, p = d.filePath(f)] {
                // open a copy so the originals stay intact
                QString dst = QDir::homePath() + "/emu86-programs";
                QDir().mkpath(dst);
                QString target = dst + "/" + QFileInfo(p).fileName();
                if (!QFile::exists(target)) QFile::copy(p, target);
                QFile(target).setPermissions(QFile::ReadOwner | QFile::WriteOwner | QFile::ReadGroup | QFile::ReadOther);
                openFile(target);
                statusBar()->showMessage(tr("Opened a copy of the example in %1").arg(dst), 6000);
            });
        if (examples->isEmpty()) examples->addAction(tr("(no examples found)"))->setEnabled(false);
    });
    file->addSeparator();
    file->addAction(actSave);
    file->addAction(actSaveAs);
    file->addAction(actClose);
    file->addSeparator();
    file->addAction(QIcon::fromTheme("application-exit"), tr("E&xit"), QKeySequence::Quit, this, &QWidget::close);
    auto *edit = menuBar()->addMenu(tr("&Edit"));
    edit->addAction(tr("&Undo"), QKeySequence::Undo, this, [this] { if (auto *e = currentEditor()) e->undo(); });
    edit->addAction(tr("&Redo"), QKeySequence::Redo, this, [this] { if (auto *e = currentEditor()) e->redo(); });
    edit->addSeparator();
    edit->addAction(actFind);
    edit->addAction(actFindNext);
    edit->addAction(actGoto);
    edit->addSeparator();
    edit->addAction(actZoomIn);
    edit->addAction(actZoomOut);
    auto *build = menuBar()->addMenu(tr("&Build"));
    build->addAction(actAssemble);
    build->addAction(actRun);
    build->addSeparator();
    build->addAction(actNasm);
    auto *help = menuBar()->addMenu(tr("&Help"));
    help->addAction(tr("&About"), this, [this] {
        QMessageBox::about(this, tr("About emu86 IDE"),
                           tr("<h3>emu86 IDE 1.0</h3><p>Write 8086 assembly in NASM syntax, assemble it, and run "
                              "it in the emu86 emulator.</p><p>Press F5 to assemble and run.</p>"));
    });

    auto *tb = addToolBar(tr("Main"));
    tb->setObjectName("main");
    tb->setToolButtonStyle(Qt::ToolButtonTextBesideIcon);
    auto *newBtn = new QToolButton;
    newBtn->setDefaultAction(actNewCom);
    auto *newMenu = new QMenu(newBtn);
    newMenu->addAction(actNewCom);
    newMenu->addAction(actNewBoot);
    newMenu->addAction(actNewEmpty);
    newBtn->setMenu(newMenu);
    newBtn->setPopupMode(QToolButton::MenuButtonPopup);
    newBtn->setToolButtonStyle(Qt::ToolButtonTextBesideIcon);
    tb->addWidget(newBtn);
    tb->addAction(actOpen);
    tb->addAction(actSave);
    tb->addSeparator();
    tb->addAction(actAssemble);
    tb->addAction(actRun);
    tb->addSeparator();
    tb->addWidget(new QLabel(tr(" Program type: ")));
    kindBox = new QComboBox;
    kindBox->addItem(tr("Automatic"), -1);
    kindBox->addItem(tr(".COM program"), int(emu86::ProgramKind::Com));
    kindBox->addItem(tr("Boot sector / disk image"), int(emu86::ProgramKind::Boot));
    kindBox->setToolTip(tr("Automatic: 'org 7C00h' or a 0AA55h signature means a boot sector, otherwise a .COM program"));
    tb->addWidget(kindBox);
    tb->addWidget(new QLabel(tr("  CPU: ")));
    cpuBox = new QComboBox;
    cpuBox->addItem("8086");
    cpuBox->addItem("80186");
    cpuBox->setToolTip(tr("CPU model used by the emulator"));
    tb->addWidget(cpuBox);

    QSettings set;
    restoreGeometry(set.value("ide/geometry").toByteArray());
    restoreState(set.value("ide/state").toByteArray());
    cpuBox->setCurrentIndex(set.value("ide/cpu", 1).toInt());
    if (!set.contains("ide/geometry")) resize(1100, 800);
}

CodeEditor *IdeWindow::currentEditor() const
{
    return qobject_cast<CodeEditor *>(tabs->currentWidget());
}

IdeWindow::Doc *IdeWindow::currentDoc() { return docFor(tabs->currentWidget()); }

IdeWindow::Doc *IdeWindow::docFor(QWidget *w)
{
    for (auto &d : docs)
        if (d.editor == w) return &d;
    return nullptr;
}

static CodeEditor *makeEditor()
{
    auto *ed = new CodeEditor;
    new AsmHighlighter(ed->document());
    return ed;
}

void IdeWindow::newFile(const QString &tmpl)
{
    QString name = QString("untitled%1.asm").arg(untitledCounter++);
    auto *ed = makeEditor();
    if (tmpl == "com") ed->setPlainText(QString(kComTemplate).arg(name));
    else if (tmpl == "boot") ed->setPlainText(QString(kBootTemplate).arg(name));
    ed->document()->setModified(false);
    docs.append(Doc{ed, QString(), name});
    tabs->addTab(ed, name);
    tabs->setCurrentWidget(ed);
    connect(ed->document(), &QTextDocument::modificationChanged, this, &IdeWindow::updateTitle);
    connect(ed, &QPlainTextEdit::cursorPositionChanged, this, &IdeWindow::updateHint);
    ed->setFocus();
    updateTitle();
}

bool IdeWindow::openFile(const QString &path)
{
    QFileInfo fi(path);
    for (auto &d : docs)
        if (!d.path.isEmpty() && QFileInfo(d.path) == fi) {
            tabs->setCurrentWidget(d.editor);
            return true;
        }
    QFile f(path);
    if (!f.open(QIODevice::ReadOnly)) {
        QMessageBox::warning(this, tr("Open"), tr("Cannot open %1").arg(path));
        return false;
    }
    auto *ed = makeEditor();
    ed->setPlainText(QString::fromUtf8(f.readAll()));
    ed->document()->setModified(false);
    docs.append(Doc{ed, fi.absoluteFilePath(), fi.fileName()});
    tabs->addTab(ed, fi.fileName());
    tabs->setCurrentWidget(ed);
    tabs->setTabToolTip(tabs->indexOf(ed), fi.absoluteFilePath());
    connect(ed->document(), &QTextDocument::modificationChanged, this, &IdeWindow::updateTitle);
    connect(ed, &QPlainTextEdit::cursorPositionChanged, this, &IdeWindow::updateHint);
    addRecent(fi.absoluteFilePath());
    updateTitle();
    return true;
}

bool IdeWindow::save(Doc *d, bool saveAs)
{
    QString path = d->path;
    if (path.isEmpty() || saveAs) {
        QSettings set;
        QString dir = set.value("ide/lastDir", QDir::homePath()).toString();
        path = QFileDialog::getSaveFileName(this, tr("Save"), dir + "/" + d->name, tr("Assembly (*.asm);;All files (*)"));
        if (path.isEmpty()) return false;
        if (QFileInfo(path).suffix().isEmpty()) path += ".asm";
        set.setValue("ide/lastDir", QFileInfo(path).absolutePath());
    }
    QSaveFile f(path);
    if (!f.open(QIODevice::WriteOnly)) {
        QMessageBox::warning(this, tr("Save"), tr("Cannot write %1").arg(path));
        return false;
    }
    f.write(d->editor->toPlainText().toUtf8());
    if (!d->editor->toPlainText().endsWith('\n')) f.write("\n");
    if (!f.commit()) {
        QMessageBox::warning(this, tr("Save"), tr("Cannot write %1").arg(path));
        return false;
    }
    d->path = QFileInfo(path).absoluteFilePath();
    d->name = QFileInfo(path).fileName();
    d->editor->document()->setModified(false);
    tabs->setTabToolTip(tabs->indexOf(d->editor), d->path);
    addRecent(d->path);
    updateTitle();
    return true;
}

bool IdeWindow::maybeSave(Doc *d)
{
    if (!d->editor->document()->isModified()) return true;
    auto r = QMessageBox::question(this, tr("Unsaved changes"), tr("Save changes to %1?").arg(d->name),
                                   QMessageBox::Save | QMessageBox::Discard | QMessageBox::Cancel);
    if (r == QMessageBox::Cancel) return false;
    if (r == QMessageBox::Save) return save(d);
    return true;
}

void IdeWindow::closeTab(int index)
{
    QWidget *w = tabs->widget(index);
    Doc *d = docFor(w);
    if (!d || !maybeSave(d)) return;
    tabs->removeTab(index);
    for (int i = 0; i < docs.size(); i++)
        if (docs[i].editor == w) docs.removeAt(i);
    w->deleteLater();
    updateTitle();
}

void IdeWindow::updateTitle()
{
    for (auto &d : docs) {
        int i = tabs->indexOf(d.editor);
        if (i >= 0) tabs->setTabText(i, d.name + (d.editor->document()->isModified() ? " *" : ""));
    }
    Doc *d = currentDoc();
    setWindowTitle(d ? QString("%1%2 - emu86 IDE").arg(d->name, d->editor->document()->isModified() ? " *" : "")
                     : QString("emu86 IDE"));
    updateHint();
}

void IdeWindow::updateHint()
{
    CodeEditor *e = currentEditor();
    if (!e) {
        hint->clear();
        return;
    }
    QTextCursor c = e->textCursor();
    QString line = c.block().text();
    int semi = line.indexOf(';');
    QString code = semi >= 0 ? line.left(semi) : line;
    static const QRegularExpression re(R"(^\s*(?:[A-Za-z_.$?@][\w.$?@#~]*:\s*)?([A-Za-z]+))");
    auto m = re.match(code);
    QString text;
    if (m.hasMatch()) text = instructionHint(m.captured(1));
    hint->setText(QString("Line %1, Col %2   %3").arg(c.blockNumber() + 1).arg(c.positionInBlock() + 1).arg(text));
}

bool IdeWindow::assemble(QString *binOut)
{
    Doc *d = currentDoc();
    if (!d) return false;
    // save first (untitled programs go to the scratch directory)
    if (d->path.isEmpty()) {
        QString dir = QDir::homePath() + "/emu86-programs";
        QDir().mkpath(dir);
        QString p = dir + "/" + d->name;
        QSaveFile f(p);
        if (f.open(QIODevice::WriteOnly)) {
            f.write(d->editor->toPlainText().toUtf8());
            f.commit();
            d->path = p;
            d->editor->document()->setModified(false);
            statusBar()->showMessage(tr("Saved as %1").arg(p), 5000);
        }
    } else if (d->editor->document()->isModified()) {
        if (!save(d)) return false;
    }
    for (auto &o : docs)  // save other modified files (they may be %included)
        if (&o != d && !o.path.isEmpty() && o.editor->document()->isModified()) save(&o);

    messages->clear();
    QString src = d->path;
    QString out = paths::buildDir() + "/" + QFileInfo(src).completeBaseName() + "-ide";
    QDir().mkpath(out);
    messages->addItem(tr("Assembling %1 ...").arg(src));
    QApplication::setOverrideCursor(Qt::WaitCursor);
    emu86::AsmResult r = emu86::assembleFile(src.toStdString(), out.toStdString(), paths::nasmExe().toStdString());
    QApplication::restoreOverrideCursor();
    QMap<int, QString> errs, warns;
    for (const auto &m : r.messages) {
        QString file = QString::fromStdString(m.file);
        QString text = QString("%1%2: %3: %4")
                           .arg(QFileInfo(file).fileName())
                           .arg(m.line ? ":" + QString::number(m.line) : QString())
                           .arg(m.error ? "error" : "warning")
                           .arg(QString::fromStdString(m.text));
        auto *it = new QListWidgetItem(text, messages);
        it->setForeground(m.error ? QColor(210, 40, 40) : QColor(180, 120, 0));
        it->setData(Qt::UserRole, m.line);
        it->setData(Qt::UserRole + 1, file);
        if (QFileInfo(file) == QFileInfo(src)) (m.error ? errs : warns)[m.line] = QString::fromStdString(m.text);
    }
    d->editor->setLineMessages(errs, warns);
    if (!r.ok) {
        if (r.messages.empty()) messages->addItem(QString::fromStdString(r.output));
        messages->addItem(tr("Assembly FAILED - double-click an error to jump to it."));
        statusBar()->showMessage(tr("Assembly failed"), 5000);
        if (!errs.isEmpty()) d->editor->gotoLine(errs.firstKey(), false);
        return false;
    }
    QFile bin(QString::fromStdString(r.binPath));
    qint64 size = bin.size();
    // also put the program next to the source, ready for other tools (QEMU, DOSBox...)
    std::string srcText;
    emu86::readFile(src.toStdString(), srcText);
    int kindSel = kindBox->currentData().toInt();
    auto kind = kindSel >= 0 ? emu86::ProgramKind(kindSel) : emu86::detectProgramKind(srcText);
    QString product = QFileInfo(src).absolutePath() + "/" + QFileInfo(src).completeBaseName() +
                      (kind == emu86::ProgramKind::Com ? ".com" : ".img");
    QFile::remove(product);
    QFile::copy(QString::fromStdString(r.binPath), product);
    messages->addItem(tr("OK: %1 bytes -> %2 (%3)")
                          .arg(size)
                          .arg(QFileInfo(product).fileName())
                          .arg(kind == emu86::ProgramKind::Com ? tr(".COM program") : tr("boot sector disk image")));
    if (kind == emu86::ProgramKind::Boot && size < 512)
        messages->addItem(tr("warning: a boot sector should be 512 bytes and end with dw 0AA55h"));
    if (kind == emu86::ProgramKind::Com && size > 0xFF00)
        messages->addItem(tr("warning: a .COM program must be smaller than 65280 bytes"));
    statusBar()->showMessage(tr("Assembled successfully"), 3000);
    lastBin = QString::fromStdString(r.binPath);
    lastLst = QString::fromStdString(r.lstPath);
    lastMap = QString::fromStdString(r.mapPath);
    if (binOut) *binOut = lastBin;
    // remember the kind for run()
    messages->setProperty("kind", int(kind));
    return true;
}

void IdeWindow::run()
{
    if (!assemble()) return;
    Doc *d = currentDoc();
    int kind = messages->property("kind").toInt();
    QStringList args = {"--kind", kind == int(emu86::ProgramKind::Com) ? "com" : "boot",
                        "--cpu", cpuBox->currentIndex() == 0 ? "8086" : "186",
                        "--source", d->path, "--listing", lastLst, "--map", lastMap, lastBin};
    sendToEmulator(args);
}

void IdeWindow::sendToEmulator(const QStringList &args)
{
    QLocalSocket sock;
    sock.connectToServer(paths::ipcName());
    if (sock.waitForConnected(300)) {
        QJsonObject o;
        o["args"] = QJsonArray::fromStringList(args);
        sock.write(QJsonDocument(o).toJson(QJsonDocument::Compact) + "\n");
        sock.flush();
        if (sock.waitForReadyRead(5000)) {
            QByteArray reply = sock.readLine().trimmed();
            if (reply.startsWith("error")) messages->addItem(QString::fromUtf8(reply));
            else messages->addItem(tr("Loaded into the running emulator."));
            return;
        }
    }
    QString exe = paths::emulatorExe();
    if (!QProcess::startDetached(exe, args)) {
        QMessageBox::warning(this, tr("Run"), tr("Could not start the emulator (%1)").arg(exe));
        return;
    }
    messages->addItem(tr("Started the emulator."));
}

void IdeWindow::showFindBar()
{
    findBar->show();
    if (CodeEditor *e = currentEditor())
        if (e->textCursor().hasSelection()) findEdit->setText(e->textCursor().selectedText());
    findEdit->setFocus();
    findEdit->selectAll();
}

void IdeWindow::findNext(bool backwards)
{
    CodeEditor *e = currentEditor();
    if (!e || findEdit->text().isEmpty()) return;
    QTextDocument::FindFlags fl;
    if (backwards) fl |= QTextDocument::FindBackward;
    if (!e->find(findEdit->text(), fl)) {
        QTextCursor c = e->textCursor();
        c.movePosition(backwards ? QTextCursor::End : QTextCursor::Start);
        e->setTextCursor(c);
        if (!e->find(findEdit->text(), fl)) statusBar()->showMessage(tr("Not found"), 3000);
    }
}

void IdeWindow::gotoLine()
{
    CodeEditor *e = currentEditor();
    if (!e) return;
    bool ok;
    int line = QInputDialog::getInt(this, tr("Go to line"), tr("Line:"), e->textCursor().blockNumber() + 1, 1,
                                    e->blockCount(), 1, &ok);
    if (ok) e->gotoLine(line, false);
}

void IdeWindow::addRecent(const QString &path)
{
    QSettings set;
    QStringList r = set.value("ide/recent").toStringList();
    r.removeAll(path);
    r.prepend(path);
    while (r.size() > 10) r.removeLast();
    set.setValue("ide/recent", r);
    rebuildRecentMenu();
}

void IdeWindow::rebuildRecentMenu()
{
    recentMenu->clear();
    QSettings set;
    for (const QString &p : set.value("ide/recent").toStringList())
        recentMenu->addAction(p, this, [this, p] { openFile(p); });
    recentMenu->setEnabled(!recentMenu->isEmpty());
}

void IdeWindow::closeEvent(QCloseEvent *e)
{
    for (auto &d : docs)
        if (!maybeSave(&d)) {
            e->ignore();
            return;
        }
    QSettings set;
    set.setValue("ide/geometry", saveGeometry());
    set.setValue("ide/state", saveState());
    set.setValue("ide/cpu", cpuBox->currentIndex());
    e->accept();
}
