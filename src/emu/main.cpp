// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Neil Klingensmith
// emu86 - 8086/80186 PC emulator and debugger.
//
//   emu86 [program.asm | program.com | disk.img]
//   emu86 --kind com|boot --source prog.asm --listing prog.lst --map prog.map prog.bin
//
// Testing aids: --screenshot FILE [--run-ms N] [--steps N] [--type TEXT]
//   loads the program, optionally runs it / single-steps it, saves a picture of
//   the window and exits.
#include <QApplication>
#include <QCommandLineParser>
#include <QTimer>

#include "mainwindow.h"
#include "screenwidget.h"

int main(int argc, char **argv)
{
    QApplication app(argc, argv);
    QApplication::setOrganizationName("emu86");
    QApplication::setApplicationName("emu86");
    QApplication::setApplicationVersion("1.0");

    QStringList args = app.arguments().mid(1);
    QString shot, typeText, screenShot;
    int runMs = 0, steps = 0;
    bool noIpc = false;
    QStringList rest;
    for (int i = 0; i < args.size(); i++) {
        if (args[i] == "--screenshot" && i + 1 < args.size()) shot = args[++i];
        else if (args[i] == "--screen-shot" && i + 1 < args.size()) screenShot = args[++i];
        else if (args[i] == "--run-ms" && i + 1 < args.size()) runMs = args[++i].toInt();
        else if (args[i] == "--steps" && i + 1 < args.size()) steps = args[++i].toInt();
        else if (args[i] == "--type" && i + 1 < args.size()) typeText = args[++i].replace("\\n", "\n");
        else if (args[i] == "--no-ipc") noIpc = true;
        else if (args[i] == "-h" || args[i] == "--help") {
            std::printf("usage: emu86 [--kind com|boot] [--cpu 8086|186] [--source S --listing L --map M] program\n");
            return 0;
        } else rest << args[i];
    }

    MainWindow w;
    if (!noIpc && shot.isEmpty()) w.startIpcServer();
    w.show();
    QString err;
    if (!rest.isEmpty() && !w.openFromArgs(rest, &err) && !shot.isEmpty()) {
        std::fprintf(stderr, "%s\n", qPrintable(err));
        return 1;
    }
    if (!shot.isEmpty()) {
        if (!typeText.isEmpty()) w.session().m.typeText(typeText.toStdString());
        auto finish = [&w, shot, screenShot] {
            w.pauseExecution();
            if (!screenShot.isEmpty()) w.screenWidget()->image().save(screenShot);
            w.grab().save(shot);
            std::printf("%s\n", qPrintable(w.statusText()));
            QApplication::quit();
        };
        QTimer::singleShot(300, &w, [&w, runMs, steps, finish] {
            for (int i = 0; i < steps; i++) w.runMode(emu86::RunMode::StepOverLine);
            if (runMs > 0) {
                w.runMode(emu86::RunMode::Continue);
                QTimer::singleShot(runMs, &w, finish);
            } else {
                finish();
            }
        });
    }
    return app.exec();
}
