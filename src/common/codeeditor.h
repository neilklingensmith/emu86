// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Neil Klingensmith
// emu86 - plain text editor with line numbers, breakpoint markers and a
// current-line indicator.  Used by the IDE (editable) and the debugger (read-only).
#pragma once

#include <QMap>
#include <QPlainTextEdit>
#include <QSet>

class CodeEditor : public QPlainTextEdit {
    Q_OBJECT
public:
    explicit CodeEditor(QWidget *parent = nullptr);

    void setBreakpoints(const QSet<int> &lines);
    QSet<int> breakpoints() const { return bps; }
    void setExecutionLine(int line);              // 1-based, -1 = none
    int executionLine() const { return execLine; }
    void setLineMessages(const QMap<int, QString> &errors, const QMap<int, QString> &warnings);
    void setCodeLines(const QSet<int> &lines) { codeLines = lines; update(); }  // lines that map to code
    void gotoLine(int line, bool select = true);
    void setBreakpointsEnabled(bool on) { bpEnabled = on; }
    int gutterWidth() const;
    void setZoom(int delta);

signals:
    void breakpointToggled(int line);

protected:
    void resizeEvent(QResizeEvent *e) override;
    void keyPressEvent(QKeyEvent *e) override;
    bool event(QEvent *e) override;

private:
    friend class Gutter;
    void paintGutter(QPaintEvent *e);
    void gutterClick(int y);
    void updateGutterWidth();
    void updateGutter(const QRect &rect, int dy);
    void refreshSelections();

    QWidget *gutter;
    QSet<int> bps;
    QSet<int> codeLines;
    QMap<int, QString> errors, warnings;
    int execLine = -1;
    bool bpEnabled = false;
};
