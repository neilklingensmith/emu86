// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Neil Klingensmith
// emu86 - locating installed resources and helper programs.
#pragma once
#include <QString>

namespace paths {
QString examplesDir();    // example programs
QString emulatorExe();    // the emu86 debugger (next to the IDE executable)
QString nasmExe();        // NASM (setting "nasm", default: nasm from PATH)
QString buildDir();       // scratch directory for assembler output
QString ipcName();        // local socket name used by the IDE to talk to the emulator
}
