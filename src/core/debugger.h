// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Neil Klingensmith
// emu86 - run control: breakpoints, single stepping, step over/out.
#pragma once

#include <cstdint>
#include <functional>
#include <set>

#include "machine.h"

namespace emu86 {

enum class RunMode {
    Continue,            // run until a breakpoint or stop
    StepInstruction,     // one machine instruction (completes REP string ops)
    StepOverInstruction, // one instruction, CALL/INT run to completion
    StepLine,            // until the source line changes
    StepOverLine,        // until the source line changes, CALL/INT run to completion
    StepOut,             // until the current procedure/interrupt returns
    RunTo,               // until a given linear address
};

enum class StopReason {
    None,            // budget used up; call run() again to continue
    StepComplete,
    Breakpoint,
    Int3,            // about to execute an INT3 instruction
    Exited,          // program terminated (DOS exit / int 20h)
    Unsupported,     // instruction not supported by the CPU model
    HaltedForever,   // HLT with interrupts disabled
    Reset,           // guest reset the machine
    WaitingForInput, // halted, nothing will happen until input arrives
};

const char *stopReasonText(StopReason r);

class Debugger {
public:
    explicit Debugger(Machine &m) : m(m) {}

    void begin(RunMode mode, uint32_t runToAddress = 0);
    void cancel() { running = false; }
    bool isRunning() const { return running; }
    RunMode mode() const { return runMode; }

    // Execute until a stop condition, maxInstructions executed, or the
    // virtual clock reaches vtimeLimitNs.
    StopReason run(uint64_t maxInstructions, uint64_t vtimeLimitNs = UINT64_MAX);

    std::set<uint32_t> breakpoints;      // linear addresses
    std::function<int(uint32_t)> locate; // source location id for an address, -1 if unknown
    bool stepIntoHardwareInterrupts = false;
    bool breakOnInt3 = true;

private:
    bool isCallLike(uint32_t linear, uint16_t ip, uint16_t *nextIp) const;
    bool isReturnAt(uint16_t ip) const;
    int loc(uint32_t lin) const { return locate ? locate(lin) : -1; }

    Machine &m;
    RunMode runMode = RunMode::Continue;
    bool running = false;
    bool skipBreakOnce = false;
    uint32_t target = 0;

    int startLoc = -1;
    uint32_t startLin = 0;
    uint16_t startSP = 0;

    // "run until return" frame used for step-over and transparent IRQs
    struct Frame {
        bool active = false;
        uint16_t cs = 0, ip = 0, sp = 0;
    };
    Frame irqFrame;   // hardware interrupt being executed transparently
    Frame overFrame;  // CALL/INT being stepped over
};

}  // namespace emu86
