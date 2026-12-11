// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Neil Klingensmith
// emu86 - drives NASM and loads programs (with source maps) into a Machine.
#pragma once

#include <string>
#include <vector>

#include "machine.h"
#include "sourcemap.h"

namespace emu86 {

enum class ProgramKind {
    Com,   // DOS-style .COM program: loaded at 0700:0100, INT 21h available
    Boot,  // boot sector / disk image: loaded by the BIOS at 0000:7C00
};

struct AsmMessage {
    std::string file;
    int line = 0;
    bool error = true;
    std::string text;
};

struct AsmResult {
    bool ok = false;
    std::string output;               // raw NASM output
    std::vector<AsmMessage> messages;
    std::string binPath, lstPath, mapPath;
};

// Guess the program kind from the source: "org 0x7c00" (or 7C00h) => Boot,
// anything else => Com.
ProgramKind detectProgramKind(const std::string &source);

// Assemble asmPath into outDir/<base>.{bin,lst,map}.
AsmResult assembleFile(const std::string &asmPath, const std::string &outDir,
                       const std::string &nasm = "nasm");

std::vector<AsmMessage> parseNasmMessages(const std::string &output);

bool readFile(const std::string &path, std::string &out);
std::vector<std::string> splitLines(const std::string &text);

// Everything needed to run (and source-debug) a program.
struct Program {
    ProgramKind kind = ProgramKind::Com;
    std::vector<uint8_t> binary;
    std::string sourcePath;
    SourceModule module;        // empty if there is no listing
    bool hasSource = false;
    uint32_t entryLinear() const { return kind == ProgramKind::Com ? kComEntryLinear : kBootSectorLinear; }
    uint32_t loadBase() const { return kind == ProgramKind::Com ? kComEntryLinear : kBootSectorLinear; }
};

// Load a binary plus optional source/listing/map.
bool loadProgram(Program &p, ProgramKind kind, const std::string &binPath, const std::string &sourcePath,
                 const std::string &lstPath, const std::string &mapPath, std::string *error);

// Put the program into the machine (COM program or disk image) and power on.
void installProgram(Machine &m, const Program &p, const std::vector<uint8_t> &extraDisk = {});

// The BIOS as a source module (for stepping into BIOS code).
SourceModule biosModule();

}  // namespace emu86
