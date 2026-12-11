// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Neil Klingensmith
// emu86 IDE - editor and build front end for the emu86 emulator.
#include <cstdio>

#include <QApplication>
#include <QListWidget>
#include <QTimer>

#include "codeeditor.h"

#include "idewindow.h"

int main(int argc, char **argv)
{
    QApplication app(argc, argv);
    QApplication::setOrganizationName("emu86");
    QApplication::setApplicationName("emu86-ide");
    QApplication::setApplicationVersion("1.0");
    IdeWindow w;
    QStringList files = app.arguments().mid(1);
    QString shot;   // testing aid: --screenshot FILE assembles the first file, saves a picture and exits
    bool opened = false;
    for (int i = 0; i < files.size(); i++) {
        if (files[i] == "--screenshot" && i + 1 < files.size()) shot = files[++i];
        else if (!files[i].startsWith("-")) opened |= w.openFile(files[i]);
    }
    if (!shot.isEmpty()) {
        w.show();
        QTimer::singleShot(200, &w, [&w, shot] {
            bool ok = w.assemble();
            for (int i = 0; i < w.messageList()->count(); i++)
                std::printf("%s\n", qPrintable(w.messageList()->item(i)->text()));
            w.grab().save(shot);
            QApplication::exit(ok ? 0 : 1);
        });
        return app.exec();
    }
    if (!opened) w.newFile("com");
    w.show();
    return app.exec();
}
