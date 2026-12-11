// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Neil Klingensmith
// emu86 - syntax highlighting for NASM assembly.
#pragma once

#include <QRegularExpression>
#include <QSyntaxHighlighter>
#include <QTextCharFormat>

class AsmHighlighter : public QSyntaxHighlighter {
public:
    explicit AsmHighlighter(QTextDocument *doc);
    static const QStringList &instructionNames();

protected:
    void highlightBlock(const QString &text) override;

private:
    QTextCharFormat fInstr, fReg, fDirective, fNumber, fString, fComment, fLabel, fPreproc;
    QRegularExpression reWord, reNumber, reLabel;
    QSet<QString> instr, regs, directives;
};
