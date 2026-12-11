// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Neil Klingensmith
// emu86 - NASM syntax highlighter.
#include "asmhighlighter.h"

#include <QGuiApplication>
#include <QPalette>
#include <QTextDocument>

const QStringList &AsmHighlighter::instructionNames()
{
    static const QStringList list = QString(
        "aaa aad aam aas adc add and bound call cbw clc cld cli cmc cmp cmps cmpsb cmpsw cwd daa das dec div "
        "enter esc hlt idiv imul in inc ins insb insw int int3 into iret ja jae jb jbe jc jcxz je jg jge jl jle "
        "jmp jna jnae jnb jnbe jnc jne jng jnge jnl jnle jno jnp jns jnz jo jp jpe jpo js jz lahf lds lea leave "
        "les lock lods lodsb lodsw loop loope loopne loopnz loopz mov movs movsb movsw mul neg nop not or out "
        "outs outsb outsw pop popa popf push pusha pushf rcl rcr rep repe repne repnz repz ret retf retn rol ror "
        "sahf sal salc sar sbb scas scasb scasw shl shr stc std sti stos stosb stosw sub test wait xchg xlat "
        "xlatb xor iretd pushad popad movzx movsx lgdt lidt bt bts btr btc bsf bsr setc cpuid lss lfs lgs")
                                         .split(' ');
    return list;
}

AsmHighlighter::AsmHighlighter(QTextDocument *doc) : QSyntaxHighlighter(doc)
{
    const bool dark = QGuiApplication::palette().color(QPalette::Base).lightness() < 128;
    fInstr.setForeground(dark ? QColor(110, 170, 255) : QColor(0, 60, 170));
    fInstr.setFontWeight(QFont::Bold);
    fReg.setForeground(dark ? QColor(230, 140, 230) : QColor(140, 0, 140));
    fDirective.setForeground(dark ? QColor(90, 200, 200) : QColor(0, 120, 120));
    fDirective.setFontWeight(QFont::Bold);
    fPreproc.setForeground(dark ? QColor(220, 160, 90) : QColor(160, 90, 0));
    fNumber.setForeground(dark ? QColor(240, 130, 110) : QColor(180, 40, 0));
    fString.setForeground(dark ? QColor(140, 210, 120) : QColor(0, 130, 0));
    fComment.setForeground(dark ? QColor(130, 140, 150) : QColor(110, 120, 130));
    fComment.setFontItalic(true);
    fLabel.setForeground(dark ? QColor(240, 210, 110) : QColor(130, 90, 0));

    for (auto &s : instructionNames()) instr.insert(s);
    for (auto &s : QString("al ah ax bl bh bx cl ch cx dl dh dx si di bp sp cs ds es ss fs gs ip "
                           "eax ebx ecx edx esi edi ebp esp cr0 cr2 cr3 cr4")
                       .split(' '))
        regs.insert(s);
    for (auto &s : QString("db dw dd dq dt resb resw resd resq times equ org bits section segment cpu "
                           "byte word dword qword far near short ptr incbin align global extern struc endstruc "
                           "istruc iend at absolute use16 use32 seg wrt")
                       .split(' '))
        directives.insert(s);
    reWord.setPattern(R"([A-Za-z_.$?@][A-Za-z0-9_.$?@#~]*)");
    reNumber.setPattern(R"(\b(0[xh][0-9a-fA-F_]+|\$[0-9][0-9a-fA-F_]*|[0-9][0-9a-fA-F_]*[hH]|[01_]+[bByY]|0[by][01_]+|[0-7_]+[qQoO]|[0-9][0-9_]*)\b)");
    reLabel.setPattern(R"(^\s*([A-Za-z_.$?@][A-Za-z0-9_.$?@#~]*):)");
}

void AsmHighlighter::highlightBlock(const QString &text)
{
    // find the comment start outside of strings
    int commentAt = -1;
    QChar q;
    QList<QPair<int, int>> strings;
    int strStart = -1;
    for (int i = 0; i < text.size(); i++) {
        QChar c = text[i];
        if (!q.isNull()) {
            if (c == q) {
                strings.append({strStart, i - strStart + 1});
                q = QChar();
            }
        } else if (c == '\'' || c == '"' || c == '`') {
            q = c;
            strStart = i;
        } else if (c == ';') {
            commentAt = i;
            break;
        }
    }
    if (!q.isNull()) strings.append({strStart, text.size() - strStart});
    int codeEnd = commentAt < 0 ? text.size() : commentAt;
    QString code = text.left(codeEnd);

    auto inString = [&](int pos) {
        for (auto &s : strings)
            if (pos >= s.first && pos < s.first + s.second) return true;
        return false;
    };

    auto m = reLabel.match(code);
    if (m.hasMatch()) setFormat(m.capturedStart(1), m.capturedLength(1) + 1, fLabel);

    QString trimmed = code.trimmed();
    if (trimmed.startsWith('%')) {
        setFormat(0, codeEnd, fPreproc);
    } else {
        auto it = reWord.globalMatch(code);
        while (it.hasNext()) {
            auto w = it.next();
            if (inString(w.capturedStart())) continue;
            QString word = w.captured().toLower();
            if (instr.contains(word)) setFormat(w.capturedStart(), w.capturedLength(), fInstr);
            else if (regs.contains(word)) setFormat(w.capturedStart(), w.capturedLength(), fReg);
            else if (directives.contains(word) || word == "$" || word == "$$")
                setFormat(w.capturedStart(), w.capturedLength(), fDirective);
        }
        auto nit = reNumber.globalMatch(code);
        while (nit.hasNext()) {
            auto n = nit.next();
            if (inString(n.capturedStart())) continue;
            setFormat(n.capturedStart(), n.capturedLength(), fNumber);
        }
    }
    for (auto &s : strings)
        if (s.first < codeEnd) setFormat(s.first, s.second, fString);
    if (commentAt >= 0) setFormat(commentAt, text.size() - commentAt, fComment);
}
