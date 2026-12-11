// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Neil Klingensmith
// emu86 - the emulated display (VGA text modes and mode 13h) and keyboard.
#pragma once

#include <QImage>
#include <QTimer>
#include <QWidget>

#include "machine.h"

class ScreenWidget : public QWidget {
    Q_OBJECT
public:
    ScreenWidget(emu86::Machine *m, QWidget *parent = nullptr);
    void refresh();                  // re-render from emulated video memory
    QSize sizeHint() const override { return QSize(640, 400); }
    QSize minimumSizeHint() const override { return QSize(320, 200); }
    QImage image() const { return img; }
    QString screenText() const;      // text-mode contents as plain text

signals:
    void keyTyped();

protected:
    void paintEvent(QPaintEvent *) override;
    void keyPressEvent(QKeyEvent *e) override;
    void keyReleaseEvent(QKeyEvent *e) override;
    bool event(QEvent *e) override;
    void focusInEvent(QFocusEvent *) override { update(); }
    void focusOutEvent(QFocusEvent *) override { update(); }
    void contextMenuEvent(QContextMenuEvent *e) override;

private:
    std::vector<uint8_t> scancodesFor(QKeyEvent *e, bool release) const;
    QRgb dacColor(int index) const;

    emu86::Machine *m;
    QImage img;
    QByteArray font;
    bool blinkOn = true;
    int blinkCounter = 0;
    QTimer blinkTimer;
};
