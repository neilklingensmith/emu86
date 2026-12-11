// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Neil Klingensmith
// emu86 IDE - edit, assemble (NASM) and run 8086 programs in the emulator.
#pragma once

#include <QMainWindow>

class QAction;
class QComboBox;
class QLabel;
class QLineEdit;
class QListWidget;
class QTabWidget;
class CodeEditor;

class IdeWindow : public QMainWindow {
    Q_OBJECT
public:
    IdeWindow();
    bool openFile(const QString &path);
    void newFile(const QString &templateName);

    // used by tests
    bool assemble(QString *binPath = nullptr);
    CodeEditor *currentEditor() const;
    QListWidget *messageList() const { return messages; }

protected:
    void closeEvent(QCloseEvent *e) override;

private:
    struct Doc {
        CodeEditor *editor;
        QString path;   // empty = untitled
        QString name;
    };
    Doc *currentDoc();
    Doc *docFor(QWidget *w);
    bool save(Doc *d, bool saveAs = false);
    bool maybeSave(Doc *d);
    void closeTab(int index);
    void updateTitle();
    void run();
    void sendToEmulator(const QStringList &args);
    void showFindBar();
    void findNext(bool backwards);
    void gotoLine();
    void updateHint();
    void addRecent(const QString &path);
    void rebuildRecentMenu();

    QTabWidget *tabs;
    QList<Doc> docs;
    QListWidget *messages;
    QComboBox *kindBox;
    QComboBox *cpuBox;
    QWidget *findBar;
    QLineEdit *findEdit;
    QLabel *hint;
    QMenu *recentMenu;
    QString lastBin, lastLst, lastMap;
    int untitledCounter = 1;
};
