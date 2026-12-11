// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Neil Klingensmith
// emu86 - Intel 8086 / 80186 CPU core.
#include "cpu.h"

#include <cstdio>

namespace emu86 {

using namespace Flag;

const char *cpuModelName(CpuModel m)
{
    switch (m) {
    case CpuModel::I8086: return "8086";
    case CpuModel::I80186: return "80186";
    }
    return "?";
}

static inline bool evenParity(uint8_t v)
{
    v ^= v >> 4;
    v &= 0xF;
    return !((0x6996 >> v) & 1);
}

Cpu::Cpu(CpuBus &b, CpuModel m) : model(m), bus(b) { reset(); }

void Cpu::reset()
{
    regs = CpuRegs{};
    regs.s[CS] = 0xF000;
    regs.ip = 0xFFF0;
    regs.flags = 0xF002;
    regs.halted = false;
    inhibitIrq = false;
    trapPending = false;
    instructionCount = 0;
    lastEvent = StepEvent::Instruction;
    lastException = false;
    repInterrupted = false;
}

// ---------------------------------------------------------------------------
// operand helpers

void Cpu::decodeModRM()
{
    uint8_t m = fetch8();
    mod = m >> 6;
    reg = (m >> 3) & 7;
    rm = m & 7;
    if (mod == 3)
        return;
    uint16_t off = 0;
    int seg = DS;
    switch (rm) {
    case 0: off = regs.r[BX] + regs.r[SI]; break;
    case 1: off = regs.r[BX] + regs.r[DI]; break;
    case 2: off = regs.r[BP] + regs.r[SI]; seg = SS; break;
    case 3: off = regs.r[BP] + regs.r[DI]; seg = SS; break;
    case 4: off = regs.r[SI]; break;
    case 5: off = regs.r[DI]; break;
    case 6:
        if (mod == 0) {
            off = fetch16();
        } else {
            off = regs.r[BP];
            seg = SS;
        }
        break;
    case 7: off = regs.r[BX]; break;
    }
    if (mod == 1)
        off += uint16_t(int16_t(int8_t(fetch8())));
    else if (mod == 2)
        off += fetch16();
    eaOff = off;
    eaSeg = segOverride >= 0 ? segOverride : seg;
}

template <> uint8_t Cpu::getReg<uint8_t>(int r) { return regs.r8(r); }
template <> uint16_t Cpu::getReg<uint16_t>(int r) { return regs.r[r]; }
template <> void Cpu::setReg<uint8_t>(int r, uint8_t v)
{
    if (r < 4)
        regs.r[r] = uint16_t((regs.r[r] & 0xFF00) | v);
    else
        regs.r[r - 4] = uint16_t((regs.r[r - 4] & 0x00FF) | (v << 8));
}
template <> void Cpu::setReg<uint16_t>(int r, uint16_t v) { regs.r[r] = v; }

template <class T> T Cpu::readEA(uint16_t extra)
{
    if constexpr (sizeof(T) == 1)
        return rd8(eaSeg, uint16_t(eaOff + extra));
    else
        return rd16(eaSeg, uint16_t(eaOff + extra));
}

template <class T> T Cpu::getRM()
{
    if (mod == 3)
        return getReg<T>(rm);
    return readEA<T>();
}

template <class T> void Cpu::setRM(T v)
{
    if (mod == 3) {
        setReg<T>(rm, v);
        return;
    }
    if constexpr (sizeof(T) == 1)
        wr8(eaSeg, eaOff, v);
    else
        wr16(eaSeg, eaOff, v);
}

// ---------------------------------------------------------------------------
// flags and ALU

void Cpu::setSZP8(uint8_t v)
{
    regs.flags &= ~(SF | ZF | PF);
    if (v & 0x80) regs.flags |= SF;
    if (v == 0) regs.flags |= ZF;
    if (evenParity(v)) regs.flags |= PF;
}

void Cpu::setSZP16(uint16_t v)
{
    regs.flags &= ~(SF | ZF | PF);
    if (v & 0x8000) regs.flags |= SF;
    if (v == 0) regs.flags |= ZF;
    if (evenParity(uint8_t(v))) regs.flags |= PF;
}

template <class T> void Cpu::setSZP(T v)
{
    if constexpr (sizeof(T) == 1)
        setSZP8(v);
    else
        setSZP16(v);
}

// op: 0 ADD 1 OR 2 ADC 3 SBB 4 AND 5 SUB 6 XOR 7 CMP
template <class T> T Cpu::alu(int op, T a, T b)
{
    constexpr uint32_t MASK = sizeof(T) == 1 ? 0xFFu : 0xFFFFu;
    constexpr uint32_t SIGN = sizeof(T) == 1 ? 0x80u : 0x8000u;
    uint32_t r = 0;
    uint16_t f = regs.flags & ~(CF | AF | OF);
    switch (op) {
    case 0:
    case 2: {
        uint32_t c = (op == 2) ? (regs.flags & CF) : 0;
        r = uint32_t(a) + b + c;
        if (r > MASK) f |= CF;
        if ((a ^ b ^ r) & 0x10) f |= AF;
        if ((a ^ r) & (b ^ r) & SIGN) f |= OF;
        break;
    }
    case 3:
    case 5:
    case 7: {
        uint32_t c = (op == 3) ? (regs.flags & CF) : 0;
        r = uint32_t(a) - b - c;
        if (uint32_t(a) < uint32_t(b) + c) f |= CF;
        if ((a ^ b ^ r) & 0x10) f |= AF;
        if ((a ^ b) & (a ^ r) & SIGN) f |= OF;
        break;
    }
    case 1: r = a | b; break;
    case 4: r = a & b; break;
    case 6: r = a ^ b; break;
    }
    regs.flags = f;
    T res = T(r & MASK);
    setSZP<T>(res);
    return res;
}

template <class T> T Cpu::incdec(T a, bool dec)
{
    uint16_t cf = regs.flags & CF;
    T r = alu<T>(dec ? 5 : 0, a, 1);
    regs.flags = uint16_t((regs.flags & ~CF) | cf);
    return r;
}

// op: 0 ROL 1 ROR 2 RCL 3 RCR 4 SHL 5 SHR 6 SAL(=SHL) 7 SAR
template <class T> T Cpu::shift(int op, T v, unsigned count)
{
    constexpr int BITS = sizeof(T) * 8;
    constexpr uint32_t SIGN = 1u << (BITS - 1);
    constexpr uint32_t MASK = (BITS == 8) ? 0xFFu : 0xFFFFu;
    if (is186())
        count &= 0x1F;
    if (count == 0)
        return v;
    uint32_t r = v;
    bool cf = regs.flags & CF;
    auto setCO = [&](bool c, bool o) {
        regs.flags &= ~(CF | OF);
        if (c) regs.flags |= CF;
        if (o) regs.flags |= OF;
    };
    switch (op) {
    case 0:
        for (unsigned i = 0; i < count; i++) {
            cf = r & SIGN;
            r = ((r << 1) | (cf ? 1 : 0)) & MASK;
        }
        setCO(cf, bool(r & SIGN) != cf);
        return T(r);
    case 1:
        for (unsigned i = 0; i < count; i++) {
            cf = r & 1;
            r = (r >> 1) | (cf ? SIGN : 0);
        }
        setCO(cf, bool(r & SIGN) != bool(r & (SIGN >> 1)));
        return T(r);
    case 2:
        for (unsigned i = 0; i < count; i++) {
            bool nc = r & SIGN;
            r = ((r << 1) | (cf ? 1 : 0)) & MASK;
            cf = nc;
        }
        setCO(cf, bool(r & SIGN) != cf);
        return T(r);
    case 3:
        for (unsigned i = 0; i < count; i++) {
            bool nc = r & 1;
            r = (r >> 1) | (cf ? SIGN : 0);
            cf = nc;
        }
        setCO(cf, bool(r & SIGN) != bool(r & (SIGN >> 1)));
        return T(r);
    case 4:
    case 6:
        for (unsigned i = 0; i < count; i++) {
            cf = r & SIGN;
            r = (r << 1) & MASK;
        }
        setCO(cf, bool(r & SIGN) != cf);
        break;
    case 5: {
        bool o = v & SIGN;
        for (unsigned i = 0; i < count; i++) {
            cf = r & 1;
            r >>= 1;
        }
        setCO(cf, o);
        break;
    }
    case 7:
        for (unsigned i = 0; i < count; i++) {
            cf = r & 1;
            r = (r >> 1) | (r & SIGN);
        }
        setCO(cf, false);
        break;
    }
    regs.flags &= ~AF;
    setSZP<T>(T(r));
    return T(r);
}

bool Cpu::cond(int c) const
{
    uint16_t f = regs.flags;
    bool r = false;
    switch (c >> 1) {
    case 0: r = f & OF; break;
    case 1: r = f & CF; break;
    case 2: r = f & ZF; break;
    case 3: r = (f & CF) || (f & ZF); break;
    case 4: r = f & SF; break;
    case 5: r = f & PF; break;
    case 6: r = bool(f & SF) != bool(f & OF); break;
    case 7: r = (f & ZF) || (bool(f & SF) != bool(f & OF)); break;
    }
    return (c & 1) ? !r : r;
}

void Cpu::setSeg(int s, uint16_t v)
{
    regs.s[s] = v;
    if (s == SS)
        inhibitIrq = true;  // MOV SS / POP SS protect the following instruction
}

void Cpu::setFlagsFromPop(uint16_t v)
{
    // On the 8086/80186 bits 12-15 always read as 1 and bit 1 is always 1.
    regs.flags = uint16_t((v & 0x0FD5) | 0xF002);
}

// ---------------------------------------------------------------------------
// interrupts and exceptions

void Cpu::interrupt(uint8_t vector)
{
    push(regs.flags);
    regs.flags &= ~(IF | TF);
    push(regs.s[CS]);
    push(regs.ip);
    uint32_t v = uint32_t(vector) * 4;
    regs.ip = uint16_t(bus.memRead8(v) | (bus.memRead8(v + 1) << 8));
    regs.s[CS] = uint16_t(bus.memRead8(v + 2) | (bus.memRead8(v + 3) << 8));
    regs.halted = false;
}

void Cpu::raiseException(uint8_t vec, bool fault)
{
    if (fault)
        regs.ip = startIP;
    lastException = true;
    lastVector = vec;
    interrupt(vec);
}

void Cpu::divideError()
{
    // 8086/80186: the saved IP points at the instruction after the divide.
    raiseException(0, false);
}

StepResult Cpu::unsupported(const std::string &what)
{
    regs.ip = startIP;
    char buf[64];
    std::snprintf(buf, sizeof buf, " at %04X:%04X", regs.s[CS], startIP);
    lastError = what + buf;
    return StepResult::Unsupported;
}

// ---------------------------------------------------------------------------
// group 3 (F6/F7): TEST NOT NEG MUL IMUL DIV IDIV.  Returns false if a divide
// error was raised.

template <class T> bool Cpu::group3(int op)
{
    T v = getRM<T>();
    constexpr bool B = sizeof(T) == 1;
    switch (op) {
    case 0:
    case 1: {
        T imm = B ? T(fetch8()) : T(fetch16());
        alu<T>(4, v, imm);
        break;
    }
    case 2: setRM<T>(T(~v)); break;
    case 3: {
        T r = alu<T>(5, 0, v);
        setRM<T>(r);
        break;
    }
    case 4:  // MUL
        if constexpr (B) {
            uint16_t res = uint16_t(regs.r8(0) * v);
            regs.r[AX] = res;
            setSZP8(uint8_t(res));
            regs.flags &= ~(CF | OF);
            if (res >> 8) regs.flags |= CF | OF;
        } else {
            uint32_t res = uint32_t(regs.r[AX]) * v;
            regs.r[AX] = uint16_t(res);
            regs.r[DX] = uint16_t(res >> 16);
            setSZP16(uint16_t(res));
            regs.flags &= ~(CF | OF);
            if (res >> 16) regs.flags |= CF | OF;
        }
        break;
    case 5:  // IMUL
        if constexpr (B) {
            int16_t res = int16_t(int8_t(regs.r8(0)) * int8_t(v));
            regs.r[AX] = uint16_t(res);
            setSZP8(uint8_t(res));
            regs.flags &= ~(CF | OF);
            if (res != int8_t(res)) regs.flags |= CF | OF;
        } else {
            int32_t res = int32_t(int16_t(regs.r[AX])) * int16_t(v);
            regs.r[AX] = uint16_t(res);
            regs.r[DX] = uint16_t(uint32_t(res) >> 16);
            setSZP16(uint16_t(res));
            regs.flags &= ~(CF | OF);
            if (res != int16_t(res)) regs.flags |= CF | OF;
        }
        break;
    case 6:  // DIV
        if constexpr (B) {
            if (v == 0) { divideError(); return false; }
            uint16_t a = regs.r[AX];
            uint16_t q = a / v;
            if (q > 0xFF) { divideError(); return false; }
            regs.r[AX] = uint16_t(((a % v) << 8) | q);
        } else {
            if (v == 0) { divideError(); return false; }
            uint32_t a = (uint32_t(regs.r[DX]) << 16) | regs.r[AX];
            uint32_t q = a / v;
            if (q > 0xFFFF) { divideError(); return false; }
            regs.r[AX] = uint16_t(q);
            regs.r[DX] = uint16_t(a % v);
        }
        break;
    case 7:  // IDIV
        if constexpr (B) {
            int8_t d = int8_t(v);
            if (d == 0) { divideError(); return false; }
            int32_t a = int16_t(regs.r[AX]);
            int32_t q = a / d, r = a % d;
            int32_t lo = is186() ? -128 : -127;
            if (q > 127 || q < lo) { divideError(); return false; }
            regs.r[AX] = uint16_t((uint8_t(r) << 8) | uint8_t(q));
        } else {
            int16_t d = int16_t(v);
            if (d == 0) { divideError(); return false; }
            int64_t a = int32_t((uint32_t(regs.r[DX]) << 16) | regs.r[AX]);
            int64_t q = a / d, r = a % d;
            int64_t lo = is186() ? -32768 : -32767;
            if (q > 32767 || q < lo) { divideError(); return false; }
            regs.r[AX] = uint16_t(q);
            regs.r[DX] = uint16_t(r);
        }
        break;
    }
    return true;
}

// ---------------------------------------------------------------------------
// string instructions

template <class T> void Cpu::stringOp(uint8_t op)
{
    const int delta = (regs.flags & DF) ? -int(sizeof(T)) : int(sizeof(T));
    const int srcSeg = dataSeg();
    auto once = [&]() {
        switch (op) {
        case 0xA4: case 0xA5:  // MOVS
            if constexpr (sizeof(T) == 1) wr8(ES, regs.r[DI], rd8(srcSeg, regs.r[SI]));
            else wr16(ES, regs.r[DI], rd16(srcSeg, regs.r[SI]));
            regs.r[SI] += delta; regs.r[DI] += delta;
            break;
        case 0xA6: case 0xA7: {  // CMPS
            T a, b;
            if constexpr (sizeof(T) == 1) { a = rd8(srcSeg, regs.r[SI]); b = rd8(ES, regs.r[DI]); }
            else { a = rd16(srcSeg, regs.r[SI]); b = rd16(ES, regs.r[DI]); }
            alu<T>(7, a, b);
            regs.r[SI] += delta; regs.r[DI] += delta;
            break;
        }
        case 0xAA: case 0xAB:  // STOS
            if constexpr (sizeof(T) == 1) wr8(ES, regs.r[DI], uint8_t(regs.r[AX]));
            else wr16(ES, regs.r[DI], regs.r[AX]);
            regs.r[DI] += delta;
            break;
        case 0xAC: case 0xAD:  // LODS
            if constexpr (sizeof(T) == 1) setReg<uint8_t>(0, rd8(srcSeg, regs.r[SI]));
            else regs.r[AX] = rd16(srcSeg, regs.r[SI]);
            regs.r[SI] += delta;
            break;
        case 0xAE: case 0xAF: {  // SCAS
            T b;
            if constexpr (sizeof(T) == 1) b = rd8(ES, regs.r[DI]);
            else b = rd16(ES, regs.r[DI]);
            alu<T>(7, T(regs.r[AX]), b);
            regs.r[DI] += delta;
            break;
        }
        case 0x6C: case 0x6D:  // INS
            if constexpr (sizeof(T) == 1) wr8(ES, regs.r[DI], bus.ioRead8(regs.r[DX]));
            else wr16(ES, regs.r[DI], bus.ioRead16(regs.r[DX]));
            regs.r[DI] += delta;
            break;
        case 0x6E: case 0x6F:  // OUTS
            if constexpr (sizeof(T) == 1) bus.ioWrite8(regs.r[DX], rd8(srcSeg, regs.r[SI]));
            else bus.ioWrite16(regs.r[DX], rd16(srcSeg, regs.r[SI]));
            regs.r[SI] += delta;
            break;
        }
    };
    if (!repPrefix) {
        once();
        return;
    }
    const bool compares = (op >= 0xA6 && op <= 0xA7) || (op >= 0xAE && op <= 0xAF);
    // Run at most a chunk of iterations per step so pending interrupts are
    // serviced during long REP operations (IP is rewound to the prefix).
    int budget = 256;
    while (regs.r[CX] != 0) {
        once();
        regs.r[CX]--;
        if (compares) {
            bool zf = regs.flags & ZF;
            if (repPrefix == 0xF3 && !zf) break;
            if (repPrefix == 0xF2 && zf) break;
        }
        if (--budget == 0 && regs.r[CX] != 0) {
            regs.ip = startIP;
            repInterrupted = true;
            return;
        }
    }
}

// ---------------------------------------------------------------------------
// main step

StepResult Cpu::step()
{
    lastException = false;
    repInterrupted = false;

    if (trapPending) {
        trapPending = false;
        lastEvent = StepEvent::Trap;
        lastVector = 1;
        interrupt(1);
        return StepResult::Ok;
    }
    if (!inhibitIrq && (regs.flags & IF) && bus.irqPending()) {
        uint8_t v = bus.irqAcknowledge();
        lastEvent = StepEvent::HardwareInterrupt;
        lastVector = v;
        interrupt(v);
        return StepResult::Ok;
    }
    inhibitIrq = false;
    if (regs.halted)
        return StepResult::Halted;

    lastEvent = StepEvent::Instruction;
    const bool tf = regs.flags & TF;
    startIP = regs.ip;
    segOverride = -1;
    repPrefix = 0;
    uint8_t op;
    for (;;) {
        op = fetch8();
        switch (op) {
        case 0x26: segOverride = ES; continue;
        case 0x2E: segOverride = CS; continue;
        case 0x36: segOverride = SS; continue;
        case 0x3E: segOverride = DS; continue;
        case 0xF0: continue;  // LOCK
        case 0xF2:
        case 0xF3: repPrefix = op; continue;
        default: break;
        }
        break;
    }
    StepResult res = execute(op);
    if (res != StepResult::Ok)
        return res;
    instructionCount++;
    if (tf && !lastException)
        trapPending = true;
    return res;
}

StepResult Cpu::execute(uint8_t op)
{
    // ALU block 00-3F
    if (op < 0x40 && (op & 7) < 6) {
        int aop = op >> 3;
        switch (op & 7) {
        case 0: { decodeModRM(); uint8_t r = alu<uint8_t>(aop, getRM<uint8_t>(), getReg<uint8_t>(reg)); if (aop != 7) setRM<uint8_t>(r); break; }
        case 1: { decodeModRM(); uint16_t r = alu<uint16_t>(aop, getRM<uint16_t>(), getReg<uint16_t>(reg)); if (aop != 7) setRM<uint16_t>(r); break; }
        case 2: { decodeModRM(); uint8_t r = alu<uint8_t>(aop, getReg<uint8_t>(reg), getRM<uint8_t>()); if (aop != 7) setReg<uint8_t>(reg, r); break; }
        case 3: { decodeModRM(); uint16_t r = alu<uint16_t>(aop, getReg<uint16_t>(reg), getRM<uint16_t>()); if (aop != 7) setReg<uint16_t>(reg, r); break; }
        case 4: { uint8_t r = alu<uint8_t>(aop, regs.r8(0), fetch8()); if (aop != 7) setReg<uint8_t>(0, r); break; }
        case 5: { uint16_t r = alu<uint16_t>(aop, regs.r[AX], fetch16()); if (aop != 7) regs.r[AX] = r; break; }
        }
        return StepResult::Ok;
    }

    switch (op) {
    // PUSH/POP segment registers
    case 0x06: push(regs.s[ES]); break;
    case 0x07: setSeg(ES, pop()); break;
    case 0x0E: push(regs.s[CS]); break;
    case 0x0F:
        if (is186()) { raiseException(6, true); break; }
        setSeg(CS, pop());  // 8086 only: POP CS
        break;
    case 0x16: push(regs.s[SS]); break;
    case 0x17: setSeg(SS, pop()); break;
    case 0x1E: push(regs.s[DS]); break;
    case 0x1F: setSeg(DS, pop()); break;

    case 0x27: {  // DAA
        uint8_t al = regs.r8(0), old = al;
        bool oldCF = regs.flags & CF;
        regs.flags &= ~CF;
        if ((al & 0xF) > 9 || (regs.flags & AF)) {
            al += 6;
            if (oldCF || old > 0xF9) regs.flags |= CF;
            regs.flags |= AF;
        } else {
            regs.flags &= ~AF;
        }
        if (old > 0x99 || oldCF) {
            al += 0x60;
            regs.flags |= CF;
        }
        setReg<uint8_t>(0, al);
        setSZP8(al);
        break;
    }
    case 0x2F: {  // DAS
        uint8_t al = regs.r8(0), old = al;
        bool oldCF = regs.flags & CF;
        regs.flags &= ~CF;
        if ((al & 0xF) > 9 || (regs.flags & AF)) {
            al -= 6;
            if (oldCF || old < 6) regs.flags |= CF;
            regs.flags |= AF;
        } else {
            regs.flags &= ~AF;
        }
        if (old > 0x99 || oldCF) {
            al -= 0x60;
            regs.flags |= CF;
        }
        setReg<uint8_t>(0, al);
        setSZP8(al);
        break;
    }
    case 0x37:    // AAA
    case 0x3F: {  // AAS
        uint8_t al = regs.r8(0), ah = regs.r8(4);
        if ((al & 0xF) > 9 || (regs.flags & AF)) {
            if (op == 0x37) { al += 6; ah += 1; }
            else { al -= 6; ah -= 1; }
            regs.flags |= AF | CF;
        } else {
            regs.flags &= ~(AF | CF);
        }
        al &= 0x0F;
        regs.r[AX] = uint16_t((ah << 8) | al);
        setSZP8(al);
        break;
    }

    // INC/DEC/PUSH/POP r16
    case 0x40: case 0x41: case 0x42: case 0x43: case 0x44: case 0x45: case 0x46: case 0x47:
        regs.r[op & 7] = incdec<uint16_t>(regs.r[op & 7], false);
        break;
    case 0x48: case 0x49: case 0x4A: case 0x4B: case 0x4C: case 0x4D: case 0x4E: case 0x4F:
        regs.r[op & 7] = incdec<uint16_t>(regs.r[op & 7], true);
        break;
    case 0x50: case 0x51: case 0x52: case 0x53: case 0x55: case 0x56: case 0x57:
        push(regs.r[op & 7]);
        break;
    case 0x54:  // PUSH SP: the 8086/80186 push the already-decremented value
        regs.r[SP] -= 2;
        wr16(SS, regs.r[SP], regs.r[SP]);
        break;
    case 0x58: case 0x59: case 0x5A: case 0x5B: case 0x5C: case 0x5D: case 0x5E: case 0x5F:
        regs.r[op & 7] = pop();
        break;

    // 80186 block
    case 0x60: case 0x61: case 0x62: case 0x68: case 0x69: case 0x6A: case 0x6B:
    case 0x6C: case 0x6D: case 0x6E: case 0x6F: {
        if (!is186()) {
            static const char *names[16] = {"PUSHA", "POPA", "BOUND", "", "", "", "", "",
                                            "PUSH immediate", "IMUL with immediate", "PUSH immediate",
                                            "IMUL with immediate", "INSB", "INSW", "OUTSB", "OUTSW"};
            return unsupported(std::string(names[op & 15]) +
                               " is an 80186 instruction (select the 80186 CPU model)");
        }
        switch (op) {
        case 0x60: {
            uint16_t sp = regs.r[SP];
            push(regs.r[AX]); push(regs.r[CX]); push(regs.r[DX]); push(regs.r[BX]);
            push(sp); push(regs.r[BP]); push(regs.r[SI]); push(regs.r[DI]);
            break;
        }
        case 0x61:
            regs.r[DI] = pop(); regs.r[SI] = pop(); regs.r[BP] = pop(); pop();
            regs.r[BX] = pop(); regs.r[DX] = pop(); regs.r[CX] = pop(); regs.r[AX] = pop();
            break;
        case 0x62: {
            decodeModRM();
            if (mod == 3) { raiseException(6, true); break; }
            int16_t v = int16_t(regs.r[reg]);
            int16_t lo = int16_t(readEA<uint16_t>()), hi = int16_t(readEA<uint16_t>(2));
            if (v < lo || v > hi) raiseException(5, true);
            break;
        }
        case 0x68: push(fetch16()); break;
        case 0x6A: push(uint16_t(int16_t(int8_t(fetch8())))); break;
        case 0x69:
        case 0x6B: {
            decodeModRM();
            int16_t a = int16_t(getRM<uint16_t>());
            int16_t b = (op == 0x69) ? int16_t(fetch16()) : int16_t(int8_t(fetch8()));
            int32_t res = int32_t(a) * b;
            regs.r[reg] = uint16_t(res);
            setSZP16(uint16_t(res));
            regs.flags &= ~(CF | OF);
            if (res != int16_t(res)) regs.flags |= CF | OF;
            break;
        }
        case 0x6C: stringOp<uint8_t>(op); break;
        case 0x6D: stringOp<uint16_t>(op); break;
        case 0x6E: stringOp<uint8_t>(op); break;
        case 0x6F: stringOp<uint16_t>(op); break;
        }
        break;
    }
    case 0x63: case 0x64: case 0x65: case 0x66: case 0x67:
        if (!is186()) {
            char buf[48];
            std::snprintf(buf, sizeof buf, "Opcode %02X is not an 8086 instruction", op);
            return unsupported(buf);
        }
        raiseException(6, true);
        break;

    // Jcc short
    case 0x70: case 0x71: case 0x72: case 0x73: case 0x74: case 0x75: case 0x76: case 0x77:
    case 0x78: case 0x79: case 0x7A: case 0x7B: case 0x7C: case 0x7D: case 0x7E: case 0x7F: {
        int8_t d = int8_t(fetch8());
        if (cond(op & 15)) regs.ip += d;
        break;
    }

    // group 1
    case 0x80: case 0x82: {
        decodeModRM();
        uint8_t r = alu<uint8_t>(reg, getRM<uint8_t>(), fetch8());
        if (reg != 7) setRM<uint8_t>(r);
        break;
    }
    case 0x81: {
        decodeModRM();
        uint16_t a = getRM<uint16_t>();
        uint16_t r = alu<uint16_t>(reg, a, fetch16());
        if (reg != 7) setRM<uint16_t>(r);
        break;
    }
    case 0x83: {
        decodeModRM();
        uint16_t a = getRM<uint16_t>();
        uint16_t r = alu<uint16_t>(reg, a, uint16_t(int16_t(int8_t(fetch8()))));
        if (reg != 7) setRM<uint16_t>(r);
        break;
    }
    case 0x84: decodeModRM(); alu<uint8_t>(4, getRM<uint8_t>(), getReg<uint8_t>(reg)); break;
    case 0x85: decodeModRM(); alu<uint16_t>(4, getRM<uint16_t>(), getReg<uint16_t>(reg)); break;
    case 0x86: {
        decodeModRM();
        uint8_t a = getRM<uint8_t>(), b = getReg<uint8_t>(reg);
        setRM<uint8_t>(b); setReg<uint8_t>(reg, a);
        break;
    }
    case 0x87: {
        decodeModRM();
        uint16_t a = getRM<uint16_t>(), b = getReg<uint16_t>(reg);
        setRM<uint16_t>(b); setReg<uint16_t>(reg, a);
        break;
    }
    case 0x88: decodeModRM(); setRM<uint8_t>(getReg<uint8_t>(reg)); break;
    case 0x89: decodeModRM(); setRM<uint16_t>(getReg<uint16_t>(reg)); break;
    case 0x8A: decodeModRM(); setReg<uint8_t>(reg, getRM<uint8_t>()); break;
    case 0x8B: decodeModRM(); setReg<uint16_t>(reg, getRM<uint16_t>()); break;
    case 0x8C: decodeModRM(); setRM<uint16_t>(regs.s[reg & 3]); break;
    case 0x8D:
        decodeModRM();
        if (mod == 3) {
            if (!is186()) return unsupported("LEA with a register operand is undefined");
            raiseException(6, true);
            break;
        }
        regs.r[reg] = eaOff;
        break;
    case 0x8E: decodeModRM(); setSeg(reg & 3, getRM<uint16_t>()); break;
    case 0x8F: {
        decodeModRM();
        // Compute the address with the pre-pop SP but store after popping (as hardware does).
        uint16_t v = pop();
        setRM<uint16_t>(v);
        break;
    }

    case 0x90: break;  // NOP (XCHG AX,AX)
    case 0x91: case 0x92: case 0x93: case 0x94: case 0x95: case 0x96: case 0x97: {
        uint16_t t = regs.r[AX];
        regs.r[AX] = regs.r[op & 7];
        regs.r[op & 7] = t;
        break;
    }
    case 0x98: regs.r[AX] = uint16_t(int16_t(int8_t(regs.r8(0)))); break;
    case 0x99: regs.r[DX] = (regs.r[AX] & 0x8000) ? 0xFFFF : 0; break;
    case 0x9A: {
        uint16_t off = fetch16(), seg = fetch16();
        push(regs.s[CS]);
        push(regs.ip);
        regs.s[CS] = seg;
        regs.ip = off;
        break;
    }
    case 0x9B: break;  // WAIT
    case 0x9C: push(regs.flags); break;
    case 0x9D: setFlagsFromPop(pop()); break;
    case 0x9E: regs.flags = uint16_t((regs.flags & 0xFF00) | (regs.r8(4) & 0xD5) | 0x02); break;
    case 0x9F: setReg<uint8_t>(4, uint8_t(regs.flags)); break;

    case 0xA0: setReg<uint8_t>(0, rd8(dataSeg(), fetch16())); break;
    case 0xA1: regs.r[AX] = rd16(dataSeg(), fetch16()); break;
    case 0xA2: wr8(dataSeg(), fetch16(), regs.r8(0)); break;
    case 0xA3: wr16(dataSeg(), fetch16(), regs.r[AX]); break;
    case 0xA4: case 0xA6: case 0xAA: case 0xAC: case 0xAE: stringOp<uint8_t>(op); break;
    case 0xA5: case 0xA7: case 0xAB: case 0xAD: case 0xAF: stringOp<uint16_t>(op); break;
    case 0xA8: alu<uint8_t>(4, regs.r8(0), fetch8()); break;
    case 0xA9: alu<uint16_t>(4, regs.r[AX], fetch16()); break;

    case 0xB0: case 0xB1: case 0xB2: case 0xB3: case 0xB4: case 0xB5: case 0xB6: case 0xB7:
        setReg<uint8_t>(op & 7, fetch8());
        break;
    case 0xB8: case 0xB9: case 0xBA: case 0xBB: case 0xBC: case 0xBD: case 0xBE: case 0xBF:
        regs.r[op & 7] = fetch16();
        break;

    case 0xC0: case 0xC1: case 0xD0: case 0xD1: case 0xD2: case 0xD3: {
        if ((op == 0xC0 || op == 0xC1) && !is186())
            return unsupported("Shift/rotate by an immediate count is an 80186 instruction "
                               "(select the 80186 CPU model)");
        decodeModRM();
        bool word = op & 1;
        unsigned count;
        if (op <= 0xC1) count = 0;  // read after the operand (immediate follows modrm/disp)
        else if (op <= 0xD1) count = 1;
        else count = regs.r8(1);
        if (word) {
            uint16_t v = getRM<uint16_t>();
            if (op <= 0xC1) count = fetch8();
            setRM<uint16_t>(shift<uint16_t>(reg, v, count));
        } else {
            uint8_t v = getRM<uint8_t>();
            if (op <= 0xC1) count = fetch8();
            setRM<uint8_t>(shift<uint8_t>(reg, v, count));
        }
        break;
    }
    case 0xC2: { uint16_t n = fetch16(); regs.ip = pop(); regs.r[SP] += n; break; }
    case 0xC3: regs.ip = pop(); break;
    case 0xC4:
    case 0xC5:
        decodeModRM();
        if (mod == 3) {
            if (!is186()) return unsupported("LES/LDS with a register operand is undefined");
            raiseException(6, true);
            break;
        }
        regs.r[reg] = readEA<uint16_t>();
        setSeg(op == 0xC4 ? ES : DS, readEA<uint16_t>(2));
        break;
    case 0xC6: decodeModRM(); setRM<uint8_t>(fetch8()); break;
    case 0xC7: decodeModRM(); setRM<uint16_t>(fetch16()); break;
    case 0xC8: {  // ENTER
        if (!is186()) return unsupported("ENTER is an 80186 instruction (select the 80186 CPU model)");
        uint16_t size = fetch16();
        uint8_t level = fetch8() & 0x1F;
        push(regs.r[BP]);
        uint16_t frame = regs.r[SP];
        if (level > 0) {
            for (int i = 1; i < level; i++) {
                regs.r[BP] -= 2;
                push(rd16(SS, regs.r[BP]));
            }
            push(frame);
        }
        regs.r[BP] = frame;
        regs.r[SP] -= size;
        break;
    }
    case 0xC9:  // LEAVE
        if (!is186()) return unsupported("LEAVE is an 80186 instruction (select the 80186 CPU model)");
        regs.r[SP] = regs.r[BP];
        regs.r[BP] = pop();
        break;
    case 0xCA: {
        uint16_t n = fetch16();
        regs.ip = pop();
        regs.s[CS] = pop();
        regs.r[SP] += n;
        break;
    }
    case 0xCB: regs.ip = pop(); regs.s[CS] = pop(); break;
    case 0xCC: interrupt(3); break;
    case 0xCD: interrupt(fetch8()); break;
    case 0xCE: if (regs.flags & OF) interrupt(4); break;
    case 0xCF:
        regs.ip = pop();
        regs.s[CS] = pop();
        setFlagsFromPop(pop());
        break;

    case 0xD4: {  // AAM
        uint8_t base = fetch8();
        if (base == 0) { divideError(); break; }
        uint8_t al = regs.r8(0);
        regs.r[AX] = uint16_t(((al / base) << 8) | (al % base));
        setSZP8(uint8_t(al % base));
        break;
    }
    case 0xD5: {  // AAD
        uint8_t base = fetch8();
        uint8_t al = uint8_t(regs.r8(0) + regs.r8(4) * base);
        regs.r[AX] = al;
        setSZP8(al);
        break;
    }
    case 0xD6: setReg<uint8_t>(0, (regs.flags & CF) ? 0xFF : 0x00); break;  // SALC (undocumented)
    case 0xD7: setReg<uint8_t>(0, rd8(dataSeg(), uint16_t(regs.r[BX] + regs.r8(0)))); break;
    case 0xD8: case 0xD9: case 0xDA: case 0xDB: case 0xDC: case 0xDD: case 0xDE: case 0xDF:
        decodeModRM();  // ESC: no 8087 coprocessor present, ignored
        break;

    case 0xE0: case 0xE1: case 0xE2: {
        int8_t d = int8_t(fetch8());
        regs.r[CX]--;
        bool take = regs.r[CX] != 0;
        if (op == 0xE0) take = take && !(regs.flags & ZF);
        if (op == 0xE1) take = take && (regs.flags & ZF);
        if (take) regs.ip += d;
        break;
    }
    case 0xE3: {
        int8_t d = int8_t(fetch8());
        if (regs.r[CX] == 0) regs.ip += d;
        break;
    }
    case 0xE4: setReg<uint8_t>(0, bus.ioRead8(fetch8())); break;
    case 0xE5: regs.r[AX] = bus.ioRead16(fetch8()); break;
    case 0xE6: bus.ioWrite8(fetch8(), regs.r8(0)); break;
    case 0xE7: bus.ioWrite16(fetch8(), regs.r[AX]); break;
    case 0xE8: { int16_t d = int16_t(fetch16()); push(regs.ip); regs.ip += d; break; }
    case 0xE9: { int16_t d = int16_t(fetch16()); regs.ip += d; break; }
    case 0xEA: { uint16_t off = fetch16(), seg = fetch16(); regs.ip = off; regs.s[CS] = seg; break; }
    case 0xEB: { int8_t d = int8_t(fetch8()); regs.ip += d; break; }
    case 0xEC: setReg<uint8_t>(0, bus.ioRead8(regs.r[DX])); break;
    case 0xED: regs.r[AX] = bus.ioRead16(regs.r[DX]); break;
    case 0xEE: bus.ioWrite8(regs.r[DX], regs.r8(0)); break;
    case 0xEF: bus.ioWrite16(regs.r[DX], regs.r[AX]); break;

    case 0xF1:
        if (is186()) raiseException(6, true);
        break;  // on the 8086 F1 is an alias of LOCK; treat as a no-op
    case 0xF4: regs.halted = true; break;
    case 0xF5: regs.flags ^= CF; break;
    case 0xF6: decodeModRM(); group3<uint8_t>(reg); break;
    case 0xF7: decodeModRM(); group3<uint16_t>(reg); break;
    case 0xF8: regs.flags &= ~CF; break;
    case 0xF9: regs.flags |= CF; break;
    case 0xFA: regs.flags &= ~IF; break;
    case 0xFB:
        if (!(regs.flags & IF)) inhibitIrq = true;  // interrupts enabled after the next instruction
        regs.flags |= IF;
        break;
    case 0xFC: regs.flags &= ~DF; break;
    case 0xFD: regs.flags |= DF; break;
    case 0xFE:
        decodeModRM();
        if (reg > 1) {
            if (!is186()) return unsupported("Undefined opcode FE /" + std::to_string(reg));
            raiseException(6, true);
            break;
        }
        setRM<uint8_t>(incdec<uint8_t>(getRM<uint8_t>(), reg == 1));
        break;
    case 0xFF:
        decodeModRM();
        switch (reg) {
        case 0: setRM<uint16_t>(incdec<uint16_t>(getRM<uint16_t>(), false)); break;
        case 1: setRM<uint16_t>(incdec<uint16_t>(getRM<uint16_t>(), true)); break;
        case 2: { uint16_t t = getRM<uint16_t>(); push(regs.ip); regs.ip = t; break; }
        case 4: regs.ip = getRM<uint16_t>(); break;
        case 3:
        case 5: {
            if (mod == 3) {
                if (!is186()) return unsupported("Far CALL/JMP through a register is undefined");
                raiseException(6, true);
                break;
            }
            uint16_t off = readEA<uint16_t>(), seg = readEA<uint16_t>(2);
            if (reg == 3) {
                push(regs.s[CS]);
                push(regs.ip);
            }
            regs.s[CS] = seg;
            regs.ip = off;
            break;
        }
        case 6: {
            uint16_t v = getRM<uint16_t>();
            if (mod == 3 && rm == SP) {  // PUSH SP via FF /6
                regs.r[SP] -= 2;
                wr16(SS, regs.r[SP], regs.r[SP]);
            } else {
                push(v);
            }
            break;
        }
        case 7:
            if (!is186()) return unsupported("Undefined opcode FF /7");
            raiseException(6, true);
            break;
        }
        break;

    default: {
        char buf[48];
        std::snprintf(buf, sizeof buf, "Unknown opcode %02X", op);
        if (!is186()) return unsupported(buf);
        raiseException(6, true);
        break;
    }
    }
    return StepResult::Ok;
}

}  // namespace emu86
