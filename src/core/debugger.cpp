// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Neil Klingensmith
// emu86 - run control.
#include "debugger.h"

#include "disasm.h"

namespace emu86 {

const char *stopReasonText(StopReason r)
{
    switch (r) {
    case StopReason::None: return "running";
    case StopReason::StepComplete: return "step complete";
    case StopReason::Breakpoint: return "breakpoint";
    case StopReason::Int3: return "INT3 breakpoint instruction";
    case StopReason::Exited: return "program exited";
    case StopReason::Unsupported: return "unsupported instruction";
    case StopReason::HaltedForever: return "CPU halted with interrupts disabled";
    case StopReason::Reset: return "machine reset";
    case StopReason::WaitingForInput: return "waiting for input";
    }
    return "?";
}

bool Debugger::isCallLike(uint32_t, uint16_t ip, uint16_t *nextIp) const
{
    uint16_t cs = m.cpu.regs.s[CS];
    Instruction ins = disassemble([&](uint16_t o) { return m.peek8((uint32_t(cs) << 4) + o); }, ip);
    *nextIp = uint16_t(ip + ins.length);
    return ins.valid && (ins.isCall || ins.isInt);
}

bool Debugger::isReturnAt(uint16_t ip) const
{
    uint16_t cs = m.cpu.regs.s[CS];
    Instruction ins = disassemble([&](uint16_t o) { return m.peek8((uint32_t(cs) << 4) + o); }, ip);
    return ins.valid && ins.isReturn;
}

void Debugger::begin(RunMode mode, uint32_t runToAddress)
{
    runMode = mode;
    running = true;
    skipBreakOnce = true;
    target = runToAddress;
    startLin = m.cpu.linearIP();
    startLoc = loc(startLin);
    startSP = m.cpu.regs.r[SP];
    irqFrame = Frame{};
    overFrame = Frame{};
    if (mode == RunMode::StepOverInstruction) {
        uint16_t next;
        if (isCallLike(startLin, m.cpu.regs.ip, &next))
            overFrame = Frame{true, m.cpu.regs.s[CS], next, m.cpu.regs.r[SP]};
    }
    if ((mode == RunMode::StepLine || mode == RunMode::StepOverLine) && startLoc < 0)
        runMode = (mode == RunMode::StepLine) ? RunMode::StepInstruction : RunMode::StepOverInstruction;
    if (runMode == RunMode::StepOverInstruction && mode == RunMode::StepOverLine) {
        uint16_t next;
        if (isCallLike(startLin, m.cpu.regs.ip, &next))
            overFrame = Frame{true, m.cpu.regs.s[CS], next, m.cpu.regs.r[SP]};
    }
}

static bool atFrame(const Machine &m, uint16_t cs, uint16_t ip, uint16_t sp)
{
    return m.cpu.regs.s[CS] == cs && m.cpu.regs.ip == ip && m.cpu.regs.r[SP] >= sp;
}

StopReason Debugger::run(uint64_t maxInstructions, uint64_t vtimeLimitNs)
{
    if (!running) return StopReason::StepComplete;
    uint64_t executed = 0;
    while (executed < maxInstructions) {
        CpuRegs &r = m.cpu.regs;
        uint32_t lin = m.cpu.linearIP();

        if (!r.halted && !skipBreakOnce) {
            if (breakpoints.count(lin)) { running = false; return StopReason::Breakpoint; }
            if (runMode == RunMode::RunTo && lin == target) { running = false; return StopReason::StepComplete; }
            if (breakOnInt3 && m.peek8(lin) == 0xCC) { running = false; return StopReason::Int3; }
        }
        skipBreakOnce = false;

        // decisions that must be made before the instruction executes
        bool returning = false;
        if (!r.halted && !irqFrame.active) {
            if (runMode == RunMode::StepOverLine && !overFrame.active) {
                uint16_t next;
                if (isCallLike(lin, r.ip, &next)) overFrame = Frame{true, r.s[CS], next, r.r[SP]};
            }
            if (runMode == RunMode::StepOut && !overFrame.active) returning = isReturnAt(r.ip);
        }

        StepResult res = m.step();
        if (res == StepResult::Unsupported) { running = false; return StopReason::Unsupported; }
        if (res == StepResult::Halted) {
            if (!(r.flags & Flag::IF)) {
                m.stop = MachineStop::HaltedForever;
                running = false;
                return StopReason::HaltedForever;
            }
            if (m.vtimeNs >= vtimeLimitNs) return StopReason::None;
            uint64_t next = m.nsUntilNextEvent();
            if (next == UINT64_MAX && vtimeLimitNs == UINT64_MAX) return StopReason::WaitingForInput;
            uint64_t adv = std::min(next, vtimeLimitNs - m.vtimeNs);
            m.advanceTime(adv ? adv : 1);
            executed++;  // count idle periods against the budget so callers stay responsive
            continue;
        }
        executed++;

        switch (m.stop) {
        case MachineStop::Exited: running = false; return StopReason::Exited;
        case MachineStop::Reset:
            m.stop = MachineStop::None;
            running = false;
            return StopReason::Reset;
        default: break;
        }

        if (runMode == RunMode::Continue || runMode == RunMode::RunTo) {
            if (m.vtimeNs >= vtimeLimitNs) return StopReason::None;
            continue;
        }

        // transparent hardware interrupts while stepping
        if (m.cpu.lastEvent == StepEvent::HardwareInterrupt && !stepIntoHardwareInterrupts && !irqFrame.active) {
            uint32_t sp = (uint32_t(r.s[SS]) << 4) + r.r[SP];
            irqFrame = Frame{true, m.peek16(sp + 2), m.peek16(sp), uint16_t(r.r[SP] + 6)};
            continue;
        }
        if (irqFrame.active) {
            if (atFrame(m, irqFrame.cs, irqFrame.ip, irqFrame.sp)) irqFrame.active = false;
            else continue;
        }
        if (m.cpu.lastEvent == StepEvent::HardwareInterrupt) {  // stepping into IRQs
            running = false;
            return StopReason::StepComplete;
        }
        if (m.cpu.repInterrupted) continue;
        if (overFrame.active) {
            if (atFrame(m, overFrame.cs, overFrame.ip, overFrame.sp)) overFrame.active = false;
            else {
                if (m.vtimeNs >= vtimeLimitNs) return StopReason::None;
                continue;
            }
            if (runMode == RunMode::StepOverInstruction) { running = false; return StopReason::StepComplete; }
        }

        uint32_t now = m.cpu.linearIP();
        switch (runMode) {
        case RunMode::StepInstruction:
        case RunMode::StepOverInstruction:
            running = false;
            return StopReason::StepComplete;
        case RunMode::StepLine:
        case RunMode::StepOverLine: {
            int l = loc(now);
            if (l != startLoc || now == startLin) { running = false; return StopReason::StepComplete; }
            break;
        }
        case RunMode::StepOut:
            if (returning && r.r[SP] > startSP) { running = false; return StopReason::StepComplete; }
            break;
        default: break;
        }
        if (m.vtimeNs >= vtimeLimitNs) return StopReason::None;
    }
    return StopReason::None;
}

}  // namespace emu86
