// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Neil Klingensmith
// emu86 - emulated display and keyboard.
#include "screenwidget.h"

#include <QApplication>
#include <QClipboard>
#include <QContextMenuEvent>
#include <QFile>
#include <QKeyEvent>
#include <QMenu>
#include <QPainter>

using namespace emu86;

ScreenWidget::ScreenWidget(Machine *machine, QWidget *parent) : QWidget(parent), m(machine)
{
    QFile f(":/font8x16.bin");
    if (f.open(QIODevice::ReadOnly)) font = f.readAll();
    if (font.size() < 4096) font = QByteArray(4096, 0);
    setFocusPolicy(Qt::StrongFocus);
    setAttribute(Qt::WA_OpaquePaintEvent);
    setToolTip(tr("Emulated screen - click here and type to send keys to the program"));
    img = QImage(640, 400, QImage::Format_RGB32);
    img.fill(Qt::black);
    blinkTimer.setInterval(133);
    connect(&blinkTimer, &QTimer::timeout, this, [this] {
        // cursor blinks every 2 ticks (~266 ms), blinking text every 4
        blinkCounter++;
        blinkOn = (blinkCounter / 2) % 2 == 0;
        refresh();
    });
    blinkTimer.start();
}

QRgb ScreenWidget::dacColor(int i) const
{
    const uint8_t *c = m->video.dac[i & 0xFF];
    return qRgb(c[0] * 255 / 63, c[1] * 255 / 63, c[2] * 255 / 63);
}

void ScreenWidget::refresh()
{
    const Video &v = m->video;
    if (v.graphics()) {
        if (img.width() != 320 || img.height() != 200) img = QImage(320, 200, QImage::Format_RGB32);
        QRgb pal[256];
        for (int i = 0; i < 256; i++) pal[i] = dacColor(i);
        for (int y = 0; y < 200; y++) {
            QRgb *line = reinterpret_cast<QRgb *>(img.scanLine(y));
            for (int x = 0; x < 320; x++) line[x] = pal[m->peek8(0xA0000 + y * 320 + x)];
        }
        update();
        return;
    }
    const int cols = v.columns(), rows = v.rows();
    if (img.width() != cols * 8 || img.height() != rows * 16)
        img = QImage(cols * 8, rows * 16, QImage::Format_RGB32);
    QRgb pal[16];
    for (int i = 0; i < 16; i++) pal[i] = dacColor(i);
    const bool blinkAttr = v.blinkEnabled();
    const bool textBlinkOn = (blinkCounter / 4) % 2 == 0;
    const uint32_t start = 0xB8000 + (uint32_t(v.startAddress()) * 2u) % 0x8000;
    const auto *fnt = reinterpret_cast<const uint8_t *>(font.constData());
    for (int r = 0; r < rows; r++) {
        for (int c = 0; c < cols; c++) {
            uint32_t a = start + uint32_t(r * cols + c) * 2;
            if (a >= 0xC0000) a -= 0x8000;
            uint8_t ch = m->peek8(a), at = m->peek8(a + 1);
            QRgb fg = pal[at & 15];
            QRgb bg = pal[blinkAttr ? (at >> 4) & 7 : at >> 4];
            if (blinkAttr && (at & 0x80) && !textBlinkOn) fg = bg;
            const uint8_t *glyph = fnt + ch * 16;
            for (int y = 0; y < 16; y++) {
                QRgb *line = reinterpret_cast<QRgb *>(img.scanLine(r * 16 + y)) + c * 8;
                uint8_t bits = glyph[y];
                for (int x = 0; x < 8; x++) line[x] = (bits & (0x80 >> x)) ? fg : bg;
            }
        }
    }
    // hardware cursor
    if (v.cursorEnabled() && blinkOn) {
        int pos = int(v.cursorAddress()) - int(v.startAddress());
        if (pos >= 0 && pos < cols * rows) {
            int r = pos / cols, c = pos % cols;
            uint8_t at = m->peek8(start + uint32_t(pos) * 2 + 1);
            QRgb fg = pal[at & 15];
            int s = qMin(v.cursorStart(), 15), e = qMin(v.cursorEnd(), 15);
            for (int y = s; y <= e; y++) {
                QRgb *line = reinterpret_cast<QRgb *>(img.scanLine(r * 16 + y)) + c * 8;
                for (int x = 0; x < 8; x++) line[x] = fg;
            }
        }
    }
    update();
}

QString ScreenWidget::screenText() const
{
    QString out;
    const Video &v = m->video;
    if (v.graphics()) return QString();
    const int cols = v.columns();
    const uint32_t start = 0xB8000 + uint32_t(v.startAddress()) * 2u;
    for (int r = 0; r < 25; r++) {
        QByteArray line;
        for (int c = 0; c < cols; c++) line += char(m->peek8(start + uint32_t(r * cols + c) * 2));
        QString s = QString::fromLatin1(line);
        while (s.endsWith(' ') || s.endsWith(QChar(0))) s.chop(1);
        out += s + "\n";
    }
    return out;
}

void ScreenWidget::paintEvent(QPaintEvent *)
{
    QPainter p(this);
    p.fillRect(rect(), QColor(24, 24, 24));
    // keep the 4:3 shape of a CRT
    QSize target(640, 480);
    target.scale(size() - QSize(8, 8), Qt::KeepAspectRatio);
    QRect r(QPoint((width() - target.width()) / 2, (height() - target.height()) / 2), target);
    p.setRenderHint(QPainter::SmoothPixmapTransform, target.width() % img.width() != 0);
    p.drawImage(r, img);
    if (hasFocus()) {
        p.setPen(QPen(QColor(80, 160, 255), 2));
        p.drawRect(r.adjusted(-2, -2, 1, 1));
    } else {
        p.setPen(QColor(150, 150, 150));
        QFont f = QWidget::font();
        f.setPointSize(8);
        p.setFont(f);
        p.drawText(rect().adjusted(0, 0, -4, 0), Qt::AlignRight | Qt::AlignBottom, tr("click to type"));
    }
}

bool ScreenWidget::event(QEvent *e)
{
    // let Tab / Shift+Tab reach the emulated keyboard instead of moving focus
    if (e->type() == QEvent::KeyPress) {
        auto *ke = static_cast<QKeyEvent *>(e);
        if (ke->key() == Qt::Key_Tab || ke->key() == Qt::Key_Backtab) {
            keyPressEvent(ke);
            return true;
        }
    }
    return QWidget::event(e);
}

// evdev key code -> PC scan code set 1 (0x100 bit = E0 prefix)
static int evdevToSet1(int code)
{
    if (code >= 1 && code <= 88) return code;  // identical for the classic keys
    switch (code) {
    case 96: return 0x11C;   // keypad enter
    case 97: return 0x11D;   // right ctrl
    case 98: return 0x135;   // keypad /
    case 100: return 0x138;  // right alt
    case 102: return 0x147;  // home
    case 103: return 0x148;  // up
    case 104: return 0x149;  // page up
    case 105: return 0x14B;  // left
    case 106: return 0x14D;  // right
    case 107: return 0x14F;  // end
    case 108: return 0x150;  // down
    case 109: return 0x151;  // page down
    case 110: return 0x152;  // insert
    case 111: return 0x153;  // delete
    }
    return -1;
}

static int qtKeyToSet1(int key)
{
    switch (key) {
    case Qt::Key_Escape: return 0x01;
    case Qt::Key_Backspace: return 0x0E;
    case Qt::Key_Tab: case Qt::Key_Backtab: return 0x0F;
    case Qt::Key_Return: return 0x1C;
    case Qt::Key_Enter: return 0x11C;
    case Qt::Key_Control: return 0x1D;
    case Qt::Key_Shift: return 0x2A;
    case Qt::Key_Alt: return 0x38;
    case Qt::Key_Space: return 0x39;
    case Qt::Key_CapsLock: return 0x3A;
    case Qt::Key_NumLock: return 0x45;
    case Qt::Key_ScrollLock: return 0x46;
    case Qt::Key_Home: return 0x147;
    case Qt::Key_Up: return 0x148;
    case Qt::Key_PageUp: return 0x149;
    case Qt::Key_Left: return 0x14B;
    case Qt::Key_Right: return 0x14D;
    case Qt::Key_End: return 0x14F;
    case Qt::Key_Down: return 0x150;
    case Qt::Key_PageDown: return 0x151;
    case Qt::Key_Insert: return 0x152;
    case Qt::Key_Delete: return 0x153;
    case Qt::Key_F11: return 0x57;
    case Qt::Key_F12: return 0x58;
    }
    if (key >= Qt::Key_F1 && key <= Qt::Key_F10) return 0x3B + (key - Qt::Key_F1);
    return -1;
}

std::vector<uint8_t> ScreenWidget::scancodesFor(QKeyEvent *e, bool release) const
{
    int code = -1;
    quint32 native = e->nativeScanCode();
    if (native > 8) code = evdevToSet1(int(native) - 8);  // X11/Wayland: XKB keycode = evdev + 8
    if (code < 0) code = qtKeyToSet1(e->key());
    if (code < 0) {
        // fall back to translating the character (US layout)
        if (release) return {};
        auto sc = asciiToScancodes(e->text().toLatin1().toStdString());
        return sc;
    }
    std::vector<uint8_t> out;
    if (code & 0x100) out.push_back(0xE0);
    out.push_back(uint8_t((code & 0x7F) | (release ? 0x80 : 0)));
    return out;
}

void ScreenWidget::keyPressEvent(QKeyEvent *e)
{
    auto sc = scancodesFor(e, false);
    if (!sc.empty()) {
        m->pressKeys(sc);
        emit keyTyped();
    }
}

void ScreenWidget::keyReleaseEvent(QKeyEvent *e)
{
    if (e->isAutoRepeat()) return;  // a real keyboard repeats only the make code
    auto sc = scancodesFor(e, true);
    if (!sc.empty()) m->pressKeys(sc);
}

void ScreenWidget::contextMenuEvent(QContextMenuEvent *e)
{
    QMenu menu(this);
    QAction *paste = menu.addAction(tr("Type clipboard text"));
    QAction *copy = menu.addAction(tr("Copy screen text"));
    QAction *a = menu.exec(e->globalPos());
    if (a == paste) {
        m->typeText(QApplication::clipboard()->text().toLatin1().toStdString());
        emit keyTyped();
    } else if (a == copy) {
        QApplication::clipboard()->setText(screenText());
    }
}
