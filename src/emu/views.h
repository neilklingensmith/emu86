// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Neil Klingensmith
// emu86 - debugger views: registers, memory, disassembly, stack, symbols,
// devices and the I/O port log.
#pragma once

#include <QAbstractScrollArea>
#include <QCheckBox>
#include <QComboBox>
#include <QLabel>
#include <QLineEdit>
#include <QPlainTextEdit>
#include <QScrollBar>
#include <QTableWidget>
#include <QTreeWidget>
#include <QWidget>

#include "session.h"

// ---------------------------------------------------------------- registers
class RegistersView : public QWidget {
    Q_OBJECT
public:
    explicit RegistersView(Session *s, QWidget *parent = nullptr);
    void refresh(bool markChanges);
    void setEditable(bool on);

signals:
    void edited();

private:
    struct Field {
        QLineEdit *edit;
        int kind;   // 0 = general reg, 1 = segment, 2 = IP, 3 = FLAGS
        int index;
        uint16_t last;
    };
    void commit(Field &f);
    Session *s;
    QList<Field> fields;
    QList<QCheckBox *> flagBoxes;
    QList<QLabel *> byteLabels;   // AH/AL... views
    QLabel *linearIp;
    QLabel *instr;
    bool editable = true;
};

// ---------------------------------------------------------------- memory (hex dump)
class HexView : public QAbstractScrollArea {
    Q_OBJECT
public:
    explicit HexView(Session *s, QWidget *parent = nullptr);
    void setSegment(uint16_t seg) { segment = seg; viewport()->update(); }
    void showAddress(uint32_t linear);
    void snapshot();     // remember current contents (changed bytes are highlighted)
    void refresh() { viewport()->update(); }
    uint32_t topAddress() const { return uint32_t(verticalScrollBar()->value()) * 16; }

protected:
    void paintEvent(QPaintEvent *) override;
    void resizeEvent(QResizeEvent *) override;
    void mouseDoubleClickEvent(QMouseEvent *e) override;

private:
    int rowHeight() const;
    int charWidth() const;
    Session *s;
    uint16_t segment = 0;
    QByteArray before;   // contents at the last snapshot
    uint32_t highlight = UINT32_MAX;
};

class MemoryView : public QWidget {
    Q_OBJECT
public:
    explicit MemoryView(Session *s, QWidget *parent = nullptr);
    void refresh();
    void snapshot() { hex->snapshot(); }
    void goTo(const QString &expr);
    void reapply() { goTo(addr->currentText()); }

private:
    bool parseAddress(const QString &text, uint16_t &seg, uint32_t &linear) const;
    Session *s;
    HexView *hex;
    QComboBox *addr;
    QCheckBox *follow;
    QString followExpr;
};

// ---------------------------------------------------------------- disassembly
class DisasmView : public QTableWidget {
    Q_OBJECT
public:
    explicit DisasmView(Session *s, QWidget *parent = nullptr);
    void refresh();
    uint32_t selectedAddress() const;

signals:
    void breakpointToggled();

private:
    Session *s;
    QList<uint32_t> rowAddr;
};

// ---------------------------------------------------------------- stack
class StackView : public QTableWidget {
    Q_OBJECT
public:
    explicit StackView(Session *s, QWidget *parent = nullptr);
    void refresh();

private:
    Session *s;
};

// ---------------------------------------------------------------- variables / symbols
class SymbolsView : public QTableWidget {
    Q_OBJECT
public:
    explicit SymbolsView(Session *s, QWidget *parent = nullptr);
    void rebuild();
    void refresh();

signals:
    void showMemory(const QString &expr);

private:
    Session *s;
    QList<emu86::Symbol> syms;
    QList<uint32_t> lastValues;
};

// ---------------------------------------------------------------- devices
class DevicesView : public QTreeWidget {
    Q_OBJECT
public:
    explicit DevicesView(Session *s, QWidget *parent = nullptr);
    void refresh();

private:
    Session *s;
};

// ---------------------------------------------------------------- I/O port log
class IoLogView : public QPlainTextEdit {
    Q_OBJECT
public:
    explicit IoLogView(Session *s, QWidget *parent = nullptr);
    void refresh();

private:
    Session *s;
    uint64_t shownUpTo = 0;
};

QString portName(uint16_t port);
QString hex4(unsigned v);
QString hex2(unsigned v);
