// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Neil Klingensmith
// emu86 - debugger views.
#include "views.h"

#include <QFileInfo>
#include <QFontDatabase>
#include <QGridLayout>
#include <QHBoxLayout>
#include <QHeaderView>
#include <QInputDialog>
#include <QMouseEvent>
#include <QPainter>
#include <QRegularExpression>
#include <QScrollBar>
#include <QVBoxLayout>

#include "disasm.h"

using namespace emu86;

QString hex4(unsigned v) { return QString("%1").arg(v & 0xFFFF, 4, 16, QChar('0')).toUpper(); }
QString hex2(unsigned v) { return QString("%1").arg(v & 0xFF, 2, 16, QChar('0')).toUpper(); }

static QFont monoFont()
{
    QFont f = QFontDatabase::systemFont(QFontDatabase::FixedFont);
    f.setPointSize(10);
    return f;
}

static QColor changedColor(const QWidget *w)
{
    return w->palette().color(QPalette::Base).lightness() < 128 ? QColor(255, 110, 110) : QColor(200, 0, 0);
}

static Instruction disasmAt(Session *s, uint16_t cs, uint16_t ip)
{
    return disassemble([&](uint16_t o) { return s->m.peek8((uint32_t(cs) << 4) + o); }, ip);
}

// =================================================================== registers

RegistersView::RegistersView(Session *sess, QWidget *parent) : QWidget(parent), s(sess)
{
    auto *grid = new QGridLayout(this);
    grid->setContentsMargins(6, 6, 6, 6);
    grid->setHorizontalSpacing(6);
    grid->setVerticalSpacing(3);
    const QFont mono = monoFont();
    struct Def {
        const char *name;
        int kind, index;
        const char *tip;
    };
    static const Def defs[] = {
        {"AX", 0, AX, "Accumulator: arithmetic, I/O, return values"},
        {"BX", 0, BX, "Base: memory addressing [bx]"},
        {"CX", 0, CX, "Count: LOOP, REP, shift counts (CL)"},
        {"DX", 0, DX, "Data: MUL/DIV high word, I/O port numbers"},
        {"SI", 0, SI, "Source index: string source DS:SI"},
        {"DI", 0, DI, "Destination index: string destination ES:DI"},
        {"BP", 0, BP, "Base pointer: stack frames [bp+n] (uses SS)"},
        {"SP", 0, SP, "Stack pointer: top of stack SS:SP"},
        {"CS", 1, CS, "Code segment"},
        {"DS", 1, DS, "Data segment"},
        {"ES", 1, ES, "Extra segment"},
        {"SS", 1, SS, "Stack segment"},
        {"IP", 2, 0, "Instruction pointer (next instruction is at CS:IP)"},
        {"FLAGS", 3, 0, "Flags register"},
    };
    int row = 0;
    for (const Def &d : defs) {
        if (d.kind == 1 && d.index == CS) {
            auto *sep = new QFrame;
            sep->setFrameShape(QFrame::HLine);
            grid->addWidget(sep, row++, 0, 1, 3);
        }
        auto *lbl = new QLabel(d.name);
        lbl->setFont(mono);
        lbl->setToolTip(d.tip);
        auto *ed = new QLineEdit;
        ed->setFont(mono);
        ed->setMaxLength(4);
        ed->setFixedWidth(QFontMetrics(mono).horizontalAdvance("00000") + 12);
        ed->setInputMask(">HHHH");
        ed->setToolTip(d.tip);
        grid->addWidget(lbl, row, 0);
        grid->addWidget(ed, row, 1);
        fields.append(Field{ed, d.kind, d.index, 0});
        int fi = fields.size() - 1;
        connect(ed, &QLineEdit::editingFinished, this, [this, fi] { commit(fields[fi]); });
        if (d.kind == 0 && d.index <= BX) {
            auto *bytes = new QLabel;
            bytes->setFont(mono);
            bytes->setToolTip(tr("high and low bytes"));
            grid->addWidget(bytes, row, 2);
            byteLabels.append(bytes);
        }
        row++;
    }
    linearIp = new QLabel;
    linearIp->setFont(mono);
    linearIp->setToolTip(tr("Physical address of the next instruction = CS*16 + IP"));
    grid->addWidget(linearIp, row++, 0, 1, 3);

    auto *flagRow = new QGridLayout;
    static const struct {
        const char *n;
        uint16_t bit;
        const char *tip;
    } fl[] = {{"O", Flag::OF, "Overflow: signed result did not fit"},
              {"D", Flag::DF, "Direction: string instructions count down when set"},
              {"I", Flag::IF, "Interrupt enable: hardware interrupts are accepted when set"},
              {"T", Flag::TF, "Trap: single-step interrupt after each instruction"},
              {"S", Flag::SF, "Sign: copy of the result's top bit"},
              {"Z", Flag::ZF, "Zero: result was zero"},
              {"A", Flag::AF, "Auxiliary carry: carry out of bit 3 (for BCD)"},
              {"P", Flag::PF, "Parity: low byte has an even number of 1 bits"},
              {"C", Flag::CF, "Carry: unsigned overflow / borrow"}};
    int c = 0;
    for (auto &f : fl) {
        auto *cb = new QCheckBox(f.n);
        cb->setFont(mono);
        cb->setToolTip(QString("%1F - %2").arg(f.n).arg(f.tip));
        cb->setProperty("bit", f.bit);
        flagRow->addWidget(cb, c / 5, c % 5);
        connect(cb, &QCheckBox::clicked, this, [this, cb](bool on) {
            uint16_t bit = uint16_t(cb->property("bit").toUInt());
            if (on) s->m.cpu.regs.flags |= bit;
            else s->m.cpu.regs.flags &= ~bit;
            emit edited();
        });
        flagBoxes.append(cb);
        c++;
    }
    grid->addLayout(flagRow, row++, 0, 1, 3);
    instr = new QLabel;
    instr->setFont(mono);
    instr->setWordWrap(true);
    grid->addWidget(instr, row++, 0, 1, 3);
    grid->setRowStretch(row, 1);
    grid->setColumnStretch(2, 1);
}

void RegistersView::setEditable(bool on)
{
    editable = on;
    for (auto &f : fields) f.edit->setReadOnly(!on);
    for (auto *cb : flagBoxes) cb->setEnabled(on);
}

void RegistersView::commit(Field &f)
{
    if (!editable) return;
    bool ok;
    uint16_t v = uint16_t(f.edit->text().toUInt(&ok, 16));
    if (!ok) return;
    CpuRegs &r = s->m.cpu.regs;
    uint16_t *p = f.kind == 0 ? &r.r[f.index] : f.kind == 1 ? &r.s[f.index] : f.kind == 2 ? &r.ip : &r.flags;
    if (*p == v) return;
    *p = (f.kind == 3) ? uint16_t((v & 0x0FD5) | 0xF002) : v;
    emit edited();
}

void RegistersView::refresh(bool markChanges)
{
    const CpuRegs &r = s->m.cpu.regs;
    const QColor red = changedColor(this);
    for (auto &f : fields) {
        uint16_t v = f.kind == 0 ? r.r[f.index] : f.kind == 1 ? r.s[f.index] : f.kind == 2 ? r.ip : r.flags;
        if (!f.edit->hasFocus()) f.edit->setText(hex4(v));
        QPalette p = f.edit->palette();
        p.setColor(QPalette::Text, markChanges && v != f.last ? red : palette().color(QPalette::Text));
        f.edit->setPalette(p);
        f.last = v;
    }
    for (int i = 0; i < byteLabels.size(); i++) {
        static const char *hn[] = {"AH", "CH", "DH", "BH"};
        static const char *ln[] = {"AL", "CL", "DL", "BL"};
        static const int idx[] = {AX, BX, CX, DX};
        int reg = idx[i];
        int k = reg == AX ? 0 : reg == CX ? 1 : reg == DX ? 2 : 3;
        uint16_t v = r.r[reg];
        byteLabels[i]->setText(QString("%1=%2 %3=%4").arg(hn[k], hex2(v >> 8), ln[k], hex2(v)));
    }
    for (auto *cb : flagBoxes) {
        uint16_t bit = uint16_t(cb->property("bit").toUInt());
        cb->setChecked(r.flags & bit);
    }
    linearIp->setText(QString("CS:IP = %1:%2 = %3h").arg(hex4(r.s[CS]), hex4(r.ip))
                          .arg(s->m.cpu.linearIP(), 5, 16, QChar('0')).toUpper());
    Instruction ins = disasmAt(s, r.s[CS], r.ip);
    instr->setText(r.halted ? tr("CPU halted (HLT) - waiting for an interrupt")
                            : tr("Next: %1").arg(QString::fromStdString(ins.text)));
}

// =================================================================== hex view

HexView::HexView(Session *sess, QWidget *parent) : QAbstractScrollArea(parent), s(sess)
{
    setFont(monoFont());
    verticalScrollBar()->setRange(0, 0x10000 - 1);
    verticalScrollBar()->setSingleStep(1);
    connect(verticalScrollBar(), &QScrollBar::valueChanged, viewport(), qOverload<>(&QWidget::update));
    snapshot();
}

int HexView::rowHeight() const { return fontMetrics().height(); }
int HexView::charWidth() const { return fontMetrics().horizontalAdvance('0'); }

void HexView::resizeEvent(QResizeEvent *e)
{
    QAbstractScrollArea::resizeEvent(e);
    verticalScrollBar()->setPageStep(qMax(1, viewport()->height() / rowHeight()));
}

void HexView::snapshot()
{
    before = QByteArray(reinterpret_cast<const char *>(s->m.mem.data()), 0x100000);
}

void HexView::showAddress(uint32_t linear)
{
    highlight = linear;
    int row = int(linear / 16);
    int rows = viewport()->height() / rowHeight();
    int top = verticalScrollBar()->value();
    if (row < top || row >= top + rows - 1) verticalScrollBar()->setValue(qMax(0, row - 2));
    viewport()->update();
}

void HexView::paintEvent(QPaintEvent *)
{
    QPainter p(viewport());
    const int rh = rowHeight(), cw = charWidth();
    const int rows = viewport()->height() / rh + 1;
    const uint32_t top = topAddress();
    const QColor red = changedColor(this);
    const QColor text = palette().color(QPalette::Text);
    const QColor dim = palette().color(QPalette::PlaceholderText);
    const QColor hlBg = palette().color(QPalette::Highlight);
    for (int r = 0; r < rows; r++) {
        uint32_t base = top + uint32_t(r) * 16;
        if (base >= 0x100000) break;
        int y = r * rh;
        // segment:offset relative to the chosen segment when in range, else linear
        uint32_t segBase = uint32_t(segment) << 4;
        QString addr;
        if (base >= segBase && base - segBase <= 0xFFF0)
            addr = hex4(segment) + ":" + hex4(base - segBase);
        else
            addr = QString("%1").arg(base, 5, 16, QChar('0')).toUpper() + "    ";
        p.setPen(dim);
        p.drawText(4, y, cw * 10, rh, Qt::AlignVCenter, addr);
        int hx = 4 + cw * 11;
        int ax = hx + cw * (16 * 3 + 1);
        for (int i = 0; i < 16; i++) {
            uint32_t a = base + uint32_t(i);
            uint8_t v = s->m.peek8(a);
            bool changed = a < uint32_t(before.size()) && uint8_t(before[int(a)]) != v;
            int x = hx + cw * (i * 3 + (i >= 8 ? 1 : 0));
            if (a == highlight) p.fillRect(x - 1, y, cw * 2 + 2, rh, hlBg);
            p.setPen(changed ? red : text);
            p.drawText(x, y, cw * 2, rh, Qt::AlignVCenter, hex2(v));
            QChar ch = (v >= 32 && v < 127) ? QChar(v) : QChar('.');
            p.drawText(ax + cw * i, y, cw, rh, Qt::AlignVCenter, QString(ch));
        }
    }
}

void HexView::mouseDoubleClickEvent(QMouseEvent *e)
{
    const int rh = rowHeight(), cw = charWidth();
    int r = int(e->position().y()) / rh;
    int hx = 4 + cw * 11;
    int x = int(e->position().x()) - hx;
    if (x < 0) return;
    int col = x / cw;
    int i = col >= 25 ? (col - 1) / 3 : col / 3;
    if (i < 0 || i > 15) return;
    uint32_t a = topAddress() + uint32_t(r) * 16 + uint32_t(i);
    if (a >= 0x100000) return;
    bool ok;
    QString cur = hex2(s->m.peek8(a));
    QString t = QInputDialog::getText(this, tr("Edit memory"), tr("New value (hex) for %1h:").arg(a, 5, 16, QChar('0')),
                                      QLineEdit::Normal, cur, &ok);
    if (!ok) return;
    uint v = t.toUInt(&ok, 16);
    if (ok && v < 256) {
        s->m.poke8(a, uint8_t(v));
        viewport()->update();
    }
}

// =================================================================== memory view

MemoryView::MemoryView(Session *sess, QWidget *parent) : QWidget(parent), s(sess)
{
    auto *lay = new QVBoxLayout(this);
    lay->setContentsMargins(2, 2, 2, 2);
    auto *bar = new QHBoxLayout;
    addr = new QComboBox;
    addr->setEditable(true);
    addr->addItems({"DS:0000", "DS:SI", "ES:DI", "SS:SP", "CS:IP", "B800:0000", "0000:0000", "0040:0000",
                    "0000:7C00", "0700:0100", "A000:0000"});
    addr->setToolTip(tr("Address: SEG:OFF with numbers or register names (DS:SI, B800:0000), a linear "
                        "address (7C00), or a label from your program"));
    addr->setMinimumWidth(160);
    follow = new QCheckBox(tr("Follow"));
    follow->setToolTip(tr("Re-evaluate the address (e.g. DS:SI) every time the program stops"));
    auto *label = new QLabel(tr("Address:"));
    bar->addWidget(label);
    bar->addWidget(addr, 1);
    bar->addWidget(follow);
    lay->addLayout(bar);
    hex = new HexView(s);
    lay->addWidget(hex, 1);
    connect(addr, &QComboBox::textActivated, this, &MemoryView::goTo);
}

bool MemoryView::parseAddress(const QString &textIn, uint16_t &seg, uint32_t &linear) const
{
    QString text = textIn.trimmed().toUpper();
    const CpuRegs &r = s->m.cpu.regs;
    auto value = [&](QString t, bool *ok) -> uint32_t {
        t = t.trimmed();
        static const QStringList regs = {"AX", "CX", "DX", "BX", "SP", "BP", "SI", "DI"};
        static const QStringList segs = {"ES", "CS", "SS", "DS"};
        if (regs.contains(t)) { *ok = true; return r.r[regs.indexOf(t)]; }
        if (segs.contains(t)) { *ok = true; return r.s[segs.indexOf(t)]; }
        if (t == "IP") { *ok = true; return r.ip; }
        if (t.endsWith('H')) t.chop(1);
        if (t.startsWith("0X")) t = t.mid(2);
        return t.toUInt(ok, 16);
    };
    bool ok1 = false, ok2 = false;
    int colon = text.indexOf(':');
    if (colon > 0) {
        uint32_t sv = value(text.left(colon), &ok1);
        uint32_t ov = value(text.mid(colon + 1), &ok2);
        if (!ok1 || !ok2) return false;
        seg = uint16_t(sv);
        linear = (sv << 4) + (ov & 0xFFFF);
        return true;
    }
    // a label?
    for (auto &mod : s->map.modules)
        for (auto &sym : mod.symbols)
            if (QString::fromStdString(sym.name).compare(textIn.trimmed(), Qt::CaseInsensitive) == 0) {
                linear = sym.linear;
                seg = (mod.name == "bios.asm") ? 0xF000 : (s->kind == ProgramKind::Com ? kComSegment : 0);
                return true;
            }
    uint32_t v = value(text, &ok1);
    if (!ok1) return false;
    linear = v;
    seg = uint16_t((v >> 4) & 0xF000);
    return true;
}

void MemoryView::goTo(const QString &expr)
{
    uint16_t seg;
    uint32_t lin;
    if (!parseAddress(expr, seg, lin)) {
        addr->setStyleSheet("color: red");
        return;
    }
    addr->setStyleSheet("");
    followExpr = expr;
    if (addr->currentText() != expr) addr->setCurrentText(expr);
    hex->setSegment(seg);
    hex->showAddress(lin & 0xFFFFF);
}

void MemoryView::refresh()
{
    if (follow->isChecked() && !followExpr.isEmpty()) goTo(followExpr);
    hex->refresh();
}

// =================================================================== disassembly

DisasmView::DisasmView(Session *sess, QWidget *parent) : QTableWidget(parent), s(sess)
{
    setColumnCount(5);
    setHorizontalHeaderLabels({"", tr("Address"), tr("Bytes"), tr("Instruction"), tr("Source")});
    verticalHeader()->hide();
    setFont(monoFont());
    setSelectionBehavior(QAbstractItemView::SelectRows);
    setSelectionMode(QAbstractItemView::SingleSelection);
    setEditTriggers(QAbstractItemView::NoEditTriggers);
    setShowGrid(false);
    setWordWrap(false);
    verticalHeader()->setDefaultSectionSize(fontMetrics().height() + 2);
    horizontalHeader()->setSectionResizeMode(0, QHeaderView::Fixed);
    setColumnWidth(0, 22);
    setColumnWidth(1, 90);
    setColumnWidth(2, 110);
    setColumnWidth(3, 220);
    horizontalHeader()->setStretchLastSection(true);
    setToolTip(tr("Double-click a row to toggle a breakpoint"));
    connect(this, &QTableWidget::cellDoubleClicked, this, [this](int row, int) {
        if (row < 0 || row >= rowAddr.size()) return;
        s->toggleBreakpointAddress(rowAddr[row]);
        emit breakpointToggled();
    });
}

uint32_t DisasmView::selectedAddress() const
{
    int r = currentRow();
    return (r >= 0 && r < rowAddr.size()) ? rowAddr[r] : UINT32_MAX;
}

void DisasmView::refresh()
{
    const CpuRegs &r = s->m.cpu.regs;
    uint16_t cs = r.s[CS], ip = r.ip;
    // find a start a little before IP whose instruction stream lands exactly on IP
    uint16_t start = ip;
    for (int back = 24; back > 0; back--) {
        uint16_t cand = uint16_t(ip - back);
        if (cand > ip) continue;
        uint16_t p = cand;
        int n = 0;
        while (p < ip && n < 16) {
            p = uint16_t(p + disasmAt(s, cs, p).length);
            n++;
        }
        if (p == ip && n >= 3) {
            start = cand;
            break;
        }
    }
    const int rows = 48;
    setRowCount(rows);
    rowAddr.clear();
    const QColor curBg = palette().color(QPalette::Base).lightness() < 128 ? QColor(110, 95, 0) : QColor(255, 240, 110);
    uint16_t p = start;
    int curRow = -1;
    for (int i = 0; i < rows; i++) {
        Instruction ins = disasmAt(s, cs, p);
        uint32_t lin = (uint32_t(cs) << 4) + p;
        rowAddr.append(lin);
        QString bytes;
        for (int b = 0; b < ins.length && b < 6; b++) bytes += hex2(s->m.peek8(lin + uint32_t(b)));
        if (ins.length > 6) bytes += "..";
        QString text = QString::fromStdString(ins.text);
        if (ins.hasTarget) {
            uint32_t t = ins.farTarget ? (uint32_t(ins.targetSeg) << 4) + ins.targetOff : (uint32_t(cs) << 4) + ins.targetOff;
            if (const Symbol *sym = s->map.symbolAt(t)) text += "  <" + QString::fromStdString(sym->name) + ">";
        }
        QString src;
        int mod, line;
        if (s->map.locate(lin, &mod, &line) >= 0) {
            const auto &m = s->map.modules[size_t(mod)];
            if (m.addressOfLine(line) == lin && line <= int(m.lines.size()))
                src = QString::number(line) + ": " + QString::fromStdString(m.lines[size_t(line - 1)]).trimmed();
        }
        if (const Symbol *sym = s->map.symbolAt(lin)) src = QString::fromStdString(sym->name) + ":  " + src;
        auto set = [&](int c, const QString &t) {
            auto *it = item(i, c);
            if (!it) {
                it = new QTableWidgetItem;
                setItem(i, c, it);
            }
            it->setText(t);
            it->setBackground(QBrush());
            return it;
        };
        bool bp = s->dbg.breakpoints.count(lin);
        set(0, bp ? QString::fromUtf8("●") : (p == ip ? QString::fromUtf8("▶") : QString()))
            ->setForeground(bp ? QColor(210, 40, 40) : QColor(200, 150, 0));
        set(1, hex4(cs) + ":" + hex4(p));
        set(2, bytes);
        set(3, text);
        set(4, src);
        if (p == ip) {
            curRow = i;
            for (int c = 0; c < 5; c++) item(i, c)->setBackground(curBg);
        }
        p = uint16_t(p + ins.length);
    }
    if (curRow >= 0) scrollToItem(item(qMax(0, curRow - 3), 1), QAbstractItemView::PositionAtTop);
}

// =================================================================== stack

StackView::StackView(Session *sess, QWidget *parent) : QTableWidget(parent), s(sess)
{
    setColumnCount(3);
    setHorizontalHeaderLabels({tr("SS:Offset"), tr("Value"), tr("Note")});
    verticalHeader()->hide();
    setFont(monoFont());
    setEditTriggers(QAbstractItemView::NoEditTriggers);
    setShowGrid(false);
    verticalHeader()->setDefaultSectionSize(fontMetrics().height() + 2);
    setColumnWidth(0, 90);
    setColumnWidth(1, 60);
    horizontalHeader()->setStretchLastSection(true);
    setToolTip(tr("The stack grows down: the top of the stack (SS:SP) is the first row"));
}

void StackView::refresh()
{
    const CpuRegs &r = s->m.cpu.regs;
    const int rows = 24;
    setRowCount(rows);
    for (int i = 0; i < rows; i++) {
        uint16_t off = uint16_t(r.r[SP] + i * 2);
        uint32_t lin = (uint32_t(r.s[SS]) << 4) + off;
        uint16_t v = s->m.peek16(lin);
        QStringList notes;
        if (off == r.r[SP]) notes << "<- SP";
        if (off == r.r[BP]) notes << "<- BP";
        // looks like a return address into known code?
        uint32_t asNear = (uint32_t(r.s[CS]) << 4) + v;
        int mod, line;
        if (s->map.locate(asNear, &mod, &line) >= 0 && asNear != 0) {
            notes << QString("ret to %1:%2").arg(QFileInfo(QString::fromStdString(s->map.modules[size_t(mod)].name)).fileName()).arg(line);
        }
        auto set = [&](int c, const QString &t) {
            auto *it = item(i, c);
            if (!it) {
                it = new QTableWidgetItem;
                setItem(i, c, it);
            }
            it->setText(t);
        };
        set(0, hex4(r.s[SS]) + ":" + hex4(off));
        set(1, hex4(v));
        set(2, notes.join("  "));
    }
}

// =================================================================== symbols

SymbolsView::SymbolsView(Session *sess, QWidget *parent) : QTableWidget(parent), s(sess)
{
    setColumnCount(5);
    setHorizontalHeaderLabels({tr("Label"), tr("Address"), tr("Byte"), tr("Word"), tr("Text")});
    verticalHeader()->hide();
    setFont(monoFont());
    setEditTriggers(QAbstractItemView::NoEditTriggers);
    setSelectionBehavior(QAbstractItemView::SelectRows);
    verticalHeader()->setDefaultSectionSize(fontMetrics().height() + 2);
    horizontalHeader()->setStretchLastSection(true);
    setToolTip(tr("Labels of your program and the memory at each one. Double-click to show it in the memory view."));
    connect(this, &QTableWidget::cellDoubleClicked, this, [this](int row, int) {
        if (row >= 0 && row < syms.size()) emit showMemory(QString::fromStdString(syms[row].name));
    });
}

void SymbolsView::rebuild()
{
    syms.clear();
    if (s->programModule() >= 0)
        for (auto &sym : s->map.modules[0].symbols)
            if (sym.name.find("..@") == std::string::npos) syms.append(sym);
    setRowCount(syms.size());
    lastValues.clear();
    for (int i = 0; i < syms.size(); i++) {
        setItem(i, 0, new QTableWidgetItem(QString::fromStdString(syms[i].name)));
        uint16_t seg = s->kind == ProgramKind::Com ? kComSegment : 0;
        uint32_t off = syms[i].linear - (uint32_t(seg) << 4);
        setItem(i, 1, new QTableWidgetItem(hex4(seg) + ":" + hex4(off)));
        for (int c = 2; c < 5; c++) setItem(i, c, new QTableWidgetItem);
        lastValues.append(0xFFFFFFFF);
    }
    resizeColumnToContents(0);
    refresh();
}

void SymbolsView::refresh()
{
    const QColor red = changedColor(this);
    for (int i = 0; i < syms.size(); i++) {
        uint32_t a = syms[i].linear;
        uint8_t b = s->m.peek8(a);
        uint16_t w = s->m.peek16(a);
        QString txt;
        for (int k = 0; k < 12; k++) {
            uint8_t c = s->m.peek8(a + uint32_t(k));
            txt += (c >= 32 && c < 127) ? QChar(c) : QChar('.');
        }
        bool changed = lastValues[i] != 0xFFFFFFFF && lastValues[i] != w;
        item(i, 2)->setText(QString("%1h %2").arg(hex2(b)).arg(b));
        item(i, 3)->setText(QString("%1h %2").arg(hex4(w)).arg(w));
        item(i, 4)->setText(txt);
        for (int c = 2; c < 5; c++) item(i, c)->setForeground(changed ? red : palette().color(QPalette::Text));
        lastValues[i] = w;
    }
}

// =================================================================== devices

DevicesView::DevicesView(Session *sess, QWidget *parent) : QTreeWidget(parent), s(sess)
{
    setColumnCount(2);
    setHeaderLabels({tr("Device"), tr("State")});
    setFont(monoFont());
    setColumnWidth(0, 200);
}

static QString bits8(uint8_t v)
{
    return QString("%1").arg(v, 8, 2, QChar('0'));
}

void DevicesView::refresh()
{
    QSet<QString> expanded;
    for (int i = 0; i < topLevelItemCount(); i++)
        if (topLevelItem(i)->isExpanded()) expanded.insert(topLevelItem(i)->text(0));
    bool first = topLevelItemCount() == 0;
    clear();
    Machine &m = s->m;
    auto group = [&](const QString &name) {
        auto *g = new QTreeWidgetItem(this, {name});
        g->setExpanded(first || expanded.contains(name));
        return g;
    };
    auto add = [](QTreeWidgetItem *g, const QString &k, const QString &v) { new QTreeWidgetItem(g, {k, v}); };

    auto *cpu = group("CPU");
    add(cpu, "model", cpuModelName(m.cpu.model));
    add(cpu, "instructions", QString::number(m.cpu.instructionCount));
    add(cpu, "virtual time", QString("%1 ms").arg(double(m.vtimeNs) / 1e6, 0, 'f', 3));
    add(cpu, "halted", m.cpu.regs.halted ? "yes (HLT)" : "no");
    add(cpu, "POST code (port 80h)", hex2(m.postCode) + "h");

    for (int i = 0; i < 2; i++) {
        auto *g = group(i == 0 ? "8259 PIC master (20h, IRQ 0-7)" : "8259 PIC slave (A0h, IRQ 8-15)");
        const Pic &p = m.pic[i];
        add(g, "vector base", hex2(p.vectorBase) + "h");
        add(g, "IMR (masked)", bits8(p.imr));
        add(g, "IRR (requested)", bits8(p.irr));
        add(g, "ISR (in service)", bits8(p.isr));
    }
    auto *pit = group("8253 PIT (40h-43h)");
    for (int i = 0; i < 3; i++) {
        const auto &c = m.pit.ch[i];
        QString st = c.running ? QString("mode %1, reload %2, count %3%4")
                                     .arg(c.mode).arg(c.reload).arg(c.count)
                                     .arg(i == 0 ? QString(" (%1 Hz)").arg(1193182.0 / c.reload, 0, 'f', 1) : QString())
                               : QString("not programmed");
        add(pit, QString("channel %1").arg(i), st);
    }
    auto *vid = group("VGA");
    add(vid, "mode", hex2(m.video.mode) + "h " + (m.video.graphics() ? "(320x200, 256 colours)" : QString("(%1x25 text)").arg(m.video.columns())));
    add(vid, "start address", hex4(m.video.startAddress()));
    add(vid, "cursor address", QString("%1 (row %2, col %3)").arg(hex4(m.video.cursorAddress()))
                                   .arg(m.video.cursorAddress() / m.video.columns())
                                   .arg(m.video.cursorAddress() % m.video.columns()));
    add(vid, "cursor lines", QString("%1-%2%3").arg(m.video.cursorStart()).arg(m.video.cursorEnd())
                                 .arg(m.video.cursorEnabled() ? "" : " (hidden)"));
    auto *kb = group("Keyboard (8042, 60h/64h)");
    uint8_t f = m.peek8(0x417);
    add(kb, "pending scan codes", QString::number(m.kbd.queue.size()));
    add(kb, "BIOS buffer", QString("%1 keys").arg(((m.peek16(0x41C) - m.peek16(0x41A)) & 0x1F) / 2));
    add(kb, "shift flags (0040:0017)", bits8(f));
    auto *disk = group("ATA disk (1F0h-1F7h)");
    if (m.ata.attached()) {
        add(disk, "image size", QString("%1 bytes").arg(m.ata.image.size()));
        add(disk, "geometry (C/H/S)", QString("%1/%2/%3").arg(m.ata.cylinders).arg(m.ata.heads).arg(m.ata.sectorsPerTrack));
        add(disk, "sectors", QString::number(m.ata.totalSectors));
        add(disk, "modified", m.ata.dirty ? "yes (in memory only)" : "no");
    } else {
        add(disk, "attached", "no");
    }
    auto *bda = group("BIOS data area (0040h)");
    add(bda, "timer ticks (0040:006C)", QString::number(m.peek16(0x46C) | (uint32_t(m.peek16(0x46E)) << 16)));
    add(bda, "video mode (0040:0049)", hex2(m.peek8(0x449)) + "h");
    add(bda, "cursor page 0 (0040:0050)", QString("row %1, col %2").arg(m.peek8(0x451)).arg(m.peek8(0x450)));
}

// =================================================================== I/O log

QString portName(uint16_t port)
{
    switch (port) {
    case 0x20: return "PIC1 cmd";
    case 0x21: return "PIC1 mask";
    case 0xA0: return "PIC2 cmd";
    case 0xA1: return "PIC2 mask";
    case 0x40: return "PIT ch0";
    case 0x41: return "PIT ch1";
    case 0x42: return "PIT ch2";
    case 0x43: return "PIT mode";
    case 0x60: return "KBD data";
    case 0x61: return "sys ctrl B";
    case 0x64: return "KBD ctrl";
    case 0x70: return "CMOS index";
    case 0x71: return "CMOS data";
    case 0x80: return "POST code";
    case 0x92: return "A20 fast";
    case 0x1F0: return "ATA data";
    case 0x1F1: return "ATA error";
    case 0x1F2: return "ATA count";
    case 0x1F3: return "ATA LBA0";
    case 0x1F4: return "ATA LBA1";
    case 0x1F5: return "ATA LBA2";
    case 0x1F6: return "ATA drive";
    case 0x1F7: return "ATA cmd/st";
    case 0x3F6: return "ATA ctrl";
    case 0x3D4: return "CRTC index";
    case 0x3D5: return "CRTC data";
    case 0x3DA: return "VGA status";
    case 0x3C8: return "DAC index";
    case 0x3C9: return "DAC data";
    case 0x3F8: return "COM1 data";
    case 0x3FD: return "COM1 status";
    case 0xE9: return "debug out";
    case 0x510: return "emu boot";
    case 0x511: return "emu exit";
    case 0x512: return "emu video";
    }
    return QString();
}

IoLogView::IoLogView(Session *sess, QWidget *parent) : QPlainTextEdit(parent), s(sess)
{
    setReadOnly(true);
    setFont(monoFont());
    setMaximumBlockCount(3000);
    setLineWrapMode(QPlainTextEdit::NoWrap);
    setPlaceholderText(tr("IN/OUT instructions appear here"));
}

void IoLogView::refresh()
{
    if (s->m.ioLog.empty()) {
        clear();
        shownUpTo = 0;
        return;
    }
    QStringList out;
    for (const auto &e : s->m.ioLog) {
        if (e.instr < shownUpTo) continue;
        QString val = e.word ? hex4(e.value) : hex2(e.value);
        out << QString("%1  %2 %3h %4 %5h  %6")
                   .arg(e.instr, 10)
                   .arg(e.write ? "OUT" : "IN ")
                   .arg(hex4(e.port))
                   .arg(e.write ? "<-" : "->")
                   .arg(val, 4)
                   .arg(portName(e.port));
    }
    shownUpTo = s->m.ioLog.back().instr + 1;
    if (!out.isEmpty()) appendPlainText(out.join('\n'));
}
