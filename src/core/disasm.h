// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Neil Klingensmith
// emu86 - 8086/80186 disassembler producing NASM syntax (ndisasm style).
#pragma once

#include <cstdint>
#include <functional>
#include <string>

#include "cpu.h"

namespace emu86 {

struct Instruction {
    int length = 1;
    std::string text;        // e.g. "mov ax,[bx+si+0x4]"
    bool valid = true;
    bool isCall = false;     // CALL (near/far/indirect)
    bool isInt = false;      // INT n / INT3 / INTO
    bool isReturn = false;   // RET/RETF/IRET
    bool isJump = false;     // JMP/Jcc/LOOP/JCXZ
    bool isConditional = false;
    bool isRepString = false;  // string instruction with REP prefix
    bool isLoop = false;
    bool hasTarget = false;  // direct branch/call target known
    bool farTarget = false;
    uint16_t targetSeg = 0;  // valid when farTarget
    uint16_t targetOff = 0;
    bool hasMemOperand = false;
    bool is186 = false;      // needs an 80186
};

// fetch(offset) must return the byte at CS:offset.
Instruction disassemble(const std::function<uint8_t(uint16_t)> &fetch, uint16_t ip);

}  // namespace emu86
