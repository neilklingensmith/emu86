// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Neil Klingensmith
// emu86 - code editor widget.
#include "codeeditor.h"

#include <QMouseEvent>
#include <QPainter>
#include <QPainterPath>
#include <QScrollBar>
#include <QTextBlock>
#include <QToolTip>

class Gutter : public QWidget {
public:
    explicit Gutter(CodeEditor *e) : QWidget(e), ed(e) { setCursor(Qt::PointingHandCursor); }
    QSize sizeHint() const override { return QSize(ed->gutterWidth(), 0); }

protected:
    void paintEvent(QPaintEvent *e) override { ed->paintGutter(e); }
    void mousePressEvent(QMouseEvent *e) override { ed->gutterClick(int(e->position().y())); }

private:
    CodeEditor *ed;
};

CodeEditor::CodeEditor(QWidget *parent) : QPlainTextEdit(parent), gutter(new Gutter(this))
{
    QFont f("Monospace");
    f.setStyleHint(QFont::TypeWriter);
    f.setPointSize(11);
    setFont(f);
    setLineWrapMode(QPlainTextEdit::NoWrap);
    setTabStopDistance(fontMetrics().horizontalAdvance(' ') * 8);
    connect(this, &CodeEditor::blockCountChanged, this, [this] { updateGutterWidth(); });
    connect(this, &CodeEditor::updateRequest, this, &CodeEditor::updateGutter);
    connect(this, &CodeEditor::cursorPositionChanged, this, &CodeEditor::refreshSelections);
    updateGutterWidth();
    refreshSelections();
}

int CodeEditor::gutterWidth() const
{
    int digits = 1;
    for (int max = qMax(1, blockCount()); max >= 10; max /= 10) ++digits;
    digits = qMax(digits, 3);
    return 22 + fontMetrics().horizontalAdvance(QLatin1Char('9')) * digits + 8;
}

void CodeEditor::updateGutterWidth() { setViewportMargins(gutterWidth(), 0, 0, 0); }

void CodeEditor::updateGutter(const QRect &rect, int dy)
{
    if (dy) gutter->scroll(0, dy);
    else gutter->update(0, rect.y(), gutter->width(), rect.height());
    if (rect.contains(viewport()->rect())) updateGutterWidth();
}

void CodeEditor::resizeEvent(QResizeEvent *e)
{
    QPlainTextEdit::resizeEvent(e);
    QRect cr = contentsRect();
    gutter->setGeometry(QRect(cr.left(), cr.top(), gutterWidth(), cr.height()));
}

void CodeEditor::setZoom(int delta)
{
    QFont f = font();
    f.setPointSize(qBound(6, f.pointSize() + delta, 40));
    setFont(f);
    setTabStopDistance(fontMetrics().horizontalAdvance(' ') * 8);
    updateGutterWidth();
}

void CodeEditor::keyPressEvent(QKeyEvent *e)
{
    // keep indentation on Enter
    if ((e->key() == Qt::Key_Return || e->key() == Qt::Key_Enter) && !isReadOnly()) {
        QString line = textCursor().block().text();
        QString indent;
        for (QChar c : line) {
            if (c == ' ' || c == '\t') indent += c;
            else break;
        }
        QPlainTextEdit::keyPressEvent(e);
        insertPlainText(indent);
        return;
    }
    QPlainTextEdit::keyPressEvent(e);
}

bool CodeEditor::event(QEvent *e)
{
    if (e->type() == QEvent::ToolTip) {
        auto *he = static_cast<QHelpEvent *>(e);
        QPoint p = viewport()->mapFrom(this, he->pos());
        QTextCursor c = cursorForPosition(p);
        int line = c.blockNumber() + 1;
        QString msg = errors.value(line, warnings.value(line));
        if (!msg.isEmpty()) QToolTip::showText(he->globalPos(), msg, this);
        else QToolTip::hideText();
        return true;
    }
    return QPlainTextEdit::event(e);
}

void CodeEditor::setBreakpoints(const QSet<int> &lines)
{
    bps = lines;
    gutter->update();
}

void CodeEditor::setExecutionLine(int line)
{
    execLine = line;
    refreshSelections();
    gutter->update();
    if (line > 0) {
        QTextBlock b = document()->findBlockByNumber(line - 1);
        if (b.isValid()) {
            // scroll so the line is visible with some context
            QTextCursor c(b);
            QTextCursor old = textCursor();
            setTextCursor(c);
            ensureCursorVisible();
            int first = firstVisibleBlock().blockNumber() + 1;
            int visible = viewport()->height() / qMax(1, fontMetrics().lineSpacing());
            if (line - first < 3 || line - first > visible - 4)
                verticalScrollBar()->setValue(qMax(0, line - 1 - visible / 3));
            if (!isReadOnly()) setTextCursor(old);
        }
    }
}

void CodeEditor::gotoLine(int line, bool select)
{
    QTextBlock b = document()->findBlockByNumber(line - 1);
    if (!b.isValid()) return;
    QTextCursor c(b);
    if (select) c.movePosition(QTextCursor::EndOfBlock, QTextCursor::KeepAnchor);
    setTextCursor(c);
    centerCursor();
    setFocus();
}

void CodeEditor::setLineMessages(const QMap<int, QString> &e, const QMap<int, QString> &w)
{
    errors = e;
    warnings = w;
    refreshSelections();
    gutter->update();
}

void CodeEditor::refreshSelections()
{
    QList<QTextEdit::ExtraSelection> sels;
    const bool dark = palette().color(QPalette::Base).lightness() < 128;
    auto lineSel = [&](int line, QColor bg) {
        QTextEdit::ExtraSelection s;
        s.format.setBackground(bg);
        s.format.setProperty(QTextFormat::FullWidthSelection, true);
        s.cursor = QTextCursor(document()->findBlockByNumber(line - 1));
        sels.append(s);
    };
    if (!isReadOnly()) {
        QTextEdit::ExtraSelection s;
        s.format.setBackground(dark ? QColor(255, 255, 255, 18) : QColor(0, 0, 0, 12));
        s.format.setProperty(QTextFormat::FullWidthSelection, true);
        s.cursor = textCursor();
        s.cursor.clearSelection();
        sels.append(s);
    }
    for (auto it = warnings.begin(); it != warnings.end(); ++it)
        lineSel(it.key(), dark ? QColor(120, 100, 0, 90) : QColor(255, 235, 150));
    for (auto it = errors.begin(); it != errors.end(); ++it)
        lineSel(it.key(), dark ? QColor(150, 30, 30, 110) : QColor(255, 200, 200));
    if (execLine > 0) lineSel(execLine, dark ? QColor(140, 120, 0, 140) : QColor(255, 240, 110));
    setExtraSelections(sels);
}

void CodeEditor::paintGutter(QPaintEvent *e)
{
    QPainter p(gutter);
    const QPalette pal = palette();
    const bool dark = pal.color(QPalette::Base).lightness() < 128;
    p.fillRect(e->rect(), dark ? pal.color(QPalette::Base).lighter(130) : QColor(240, 240, 240));
    QTextBlock block = firstVisibleBlock();
    int num = block.blockNumber();
    int top = qRound(blockBoundingGeometry(block).translated(contentOffset()).top());
    int bottom = top + qRound(blockBoundingRect(block).height());
    const int lh = fontMetrics().height();
    p.setRenderHint(QPainter::Antialiasing);
    while (block.isValid() && top <= e->rect().bottom()) {
        if (block.isVisible() && bottom >= e->rect().top()) {
            int line = num + 1;
            bool code = codeLines.contains(line);
            QColor numColor = dark ? QColor(140, 140, 140) : QColor(130, 130, 130);
            if (code && bpEnabled) numColor = dark ? QColor(200, 200, 200) : QColor(60, 60, 60);
            p.setPen(numColor);
            p.drawText(0, top, gutter->width() - 22, lh, Qt::AlignRight | Qt::AlignVCenter, QString::number(line));
            int cx = gutter->width() - 11, cy = top + lh / 2;
            if (bps.contains(line)) {
                p.setBrush(QColor(210, 40, 40));
                p.setPen(Qt::NoPen);
                p.drawEllipse(QPoint(cx, cy), 5, 5);
            } else if (errors.contains(line)) {
                p.setPen(QPen(QColor(210, 40, 40), 2));
                p.drawLine(cx - 4, cy - 4, cx + 4, cy + 4);
                p.drawLine(cx - 4, cy + 4, cx + 4, cy - 4);
            }
            if (line == execLine) {
                QPainterPath arrow;
                arrow.moveTo(cx - 6, cy - 4);
                arrow.lineTo(cx, cy - 4);
                arrow.lineTo(cx, cy - 7);
                arrow.lineTo(cx + 6, cy);
                arrow.lineTo(cx, cy + 7);
                arrow.lineTo(cx, cy + 4);
                arrow.lineTo(cx - 6, cy + 4);
                arrow.closeSubpath();
                p.setPen(QPen(QColor(120, 90, 0), 1));
                p.setBrush(QColor(255, 200, 0));
                p.drawPath(arrow);
            }
        }
        block = block.next();
        top = bottom;
        bottom = top + qRound(blockBoundingRect(block).height());
        ++num;
    }
}

void CodeEditor::gutterClick(int y)
{
    if (!bpEnabled) return;
    QTextBlock block = firstVisibleBlock();
    int top = qRound(blockBoundingGeometry(block).translated(contentOffset()).top());
    while (block.isValid()) {
        int bottom = top + qRound(blockBoundingRect(block).height());
        if (y >= top && y < bottom) {
            emit breakpointToggled(block.blockNumber() + 1);
            return;
        }
        block = block.next();
        top = bottom;
    }
}
