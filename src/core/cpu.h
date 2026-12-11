// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Neil Klingensmith
// emu86 - Intel 8086 / 80186 CPU core.
//
// The core executes one instruction per step() call.  All memory and I/O
// traffic goes through the CpuBus interface so the same core can be used by
// the GUI debugger, the headless runner and the tests.
#pragma once

#include <cstdint>
#include <string>

namespace emu86 {

enum class CpuModel {
    I8086,   // strict 8086: 80186 opcodes stop the emulator with a message
    I80186,  // 8086 + 80186 extensions (PUSH imm, PUSHA, ENTER, shifts by imm...)
};

enum Reg16 { AX, CX, DX, BX, SP, BP, SI, DI };
enum SegReg { ES, CS, SS, DS };

namespace Flag {
constexpr uint16_t CF = 0x0001, PF = 0x0004, AF = 0x0010, ZF = 0x0040, SF = 0x0080,
                   TF = 0x0100, IF = 0x0200, DF = 0x0400, OF = 0x0800;
constexpr uint16_t ARITH = CF | PF | AF | ZF | SF | OF;
}  // namespace Flag

struct CpuRegs {
    uint16_t r[8]{};     // AX CX DX BX SP BP SI DI
    uint16_t s[4]{};     // ES CS SS DS
    uint16_t ip = 0;
    uint16_t flags = 0xF002;
    bool halted = false;

    uint8_t r8(int i) const { return i < 4 ? uint8_t(r[i]) : uint8_t(r[i - 4] >> 8); }
};

class CpuBus {
public:
    virtual ~CpuBus() = default;
    virtual uint8_t memRead8(uint32_t addr) = 0;
    virtual void memWrite8(uint32_t addr, uint8_t v) = 0;
    virtual uint8_t ioRead8(uint16_t port) = 0;
    virtual void ioWrite8(uint16_t port, uint8_t v) = 0;
    virtual uint16_t ioRead16(uint16_t port)
    {
        uint8_t lo = ioRead8(port);
        return uint16_t(lo | (ioRead8(uint16_t(port + 1)) << 8));
    }
    virtual void ioWrite16(uint16_t port, uint16_t v)
    {
        ioWrite8(port, uint8_t(v));
        ioWrite8(uint16_t(port + 1), uint8_t(v >> 8));
    }
    virtual bool irqPending() = 0;          // state of the INTR line
    virtual uint8_t irqAcknowledge() = 0;   // INTA cycle: returns the vector
};

enum class StepResult {
    Ok,           // an instruction executed (or an interrupt was entered)
    Halted,       // CPU is in HLT state, nothing executed
    Unsupported,  // instruction not available on this CPU model; nothing executed
};

// What happened during the most recent step() call.
enum class StepEvent {
    Instruction,       // a normal instruction executed
    HardwareInterrupt, // an external interrupt (INTR) was entered, no instruction ran
    Trap,              // single-step trap (INT 1) was entered, no instruction ran
};

class Cpu {
public:
    explicit Cpu(CpuBus &bus, CpuModel model = CpuModel::I80186);

    void reset();
    StepResult step();

    CpuRegs regs;
    CpuModel model;

    // Information about the last step.
    StepEvent lastEvent = StepEvent::Instruction;
    uint8_t lastVector = 0;          // vector for interrupts/exceptions entered
    bool lastException = false;      // instruction raised a CPU exception (#DE, #UD, BOUND)
    bool repInterrupted = false;     // a REP string op paused part-way (IP points at it again)
    std::string lastError;           // message for StepResult::Unsupported
    uint64_t instructionCount = 0;

    // Helpers usable by debuggers.
    uint32_t linear(int seg, uint16_t off) const { return (uint32_t(regs.s[seg]) << 4) + off; }
    uint32_t linearIP() const { return linear(CS, regs.ip); }
    void interrupt(uint8_t vector);  // enter an interrupt as INT n would

private:
    CpuBus &bus;

    // decode state for the current instruction
    int segOverride = -1;
    uint8_t repPrefix = 0;
    uint16_t startIP = 0;
    bool inhibitIrq = false;
    bool trapPending = false;

    uint8_t mod = 0, reg = 0, rm = 0;
    int eaSeg = DS;
    uint16_t eaOff = 0;

    // memory helpers
    uint8_t rd8(int seg, uint16_t off) { return bus.memRead8(linear(seg, off)); }
    uint16_t rd16(int seg, uint16_t off)
    {
        return uint16_t(rd8(seg, off) | (rd8(seg, uint16_t(off + 1)) << 8));
    }
    void wr8(int seg, uint16_t off, uint8_t v) { bus.memWrite8(linear(seg, off), v); }
    void wr16(int seg, uint16_t off, uint16_t v)
    {
        wr8(seg, off, uint8_t(v));
        wr8(seg, uint16_t(off + 1), uint8_t(v >> 8));
    }
    uint8_t fetch8() { return rd8(CS, regs.ip++); }
    uint16_t fetch16()
    {
        uint16_t v = rd16(CS, regs.ip);
        regs.ip += 2;
        return v;
    }
    void push(uint16_t v)
    {
        regs.r[SP] -= 2;
        wr16(SS, regs.r[SP], v);
    }
    uint16_t pop()
    {
        uint16_t v = rd16(SS, regs.r[SP]);
        regs.r[SP] += 2;
        return v;
    }
    int dataSeg() const { return segOverride >= 0 ? segOverride : DS; }

    void decodeModRM();
    template <class T> T getReg(int r);
    template <class T> void setReg(int r, T v);
    template <class T> T getRM();
    template <class T> void setRM(T v);
    template <class T> T readEA(uint16_t extra = 0);

    void setSZP8(uint8_t v);
    void setSZP16(uint16_t v);
    template <class T> void setSZP(T v);
    template <class T> T alu(int op, T a, T b);
    template <class T> T incdec(T a, bool dec);
    template <class T> T shift(int op, T v, unsigned count);
    template <class T> bool group3(int op);
    template <class T> void stringOp(uint8_t op);
    bool cond(int c) const;
    void setSeg(int s, uint16_t v);
    void setFlagsFromPop(uint16_t v);

    StepResult execute(uint8_t op);
    StepResult unsupported(const std::string &what);
    void raiseException(uint8_t vec, bool fault);
    void divideError();
    bool is186() const { return model == CpuModel::I80186; }
};

const char *cpuModelName(CpuModel m);

}  // namespace emu86
