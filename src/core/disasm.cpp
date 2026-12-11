// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Neil Klingensmith
// emu86 - 8086/80186 disassembler producing NASM syntax (ndisasm style).
#include "disasm.h"

#include <cstdio>

namespace emu86 {

namespace {

const char *const kReg8[8] = {"al", "cl", "dl", "bl", "ah", "ch", "dh", "bh"};
const char *const kReg16[8] = {"ax", "cx", "dx", "bx", "sp", "bp", "si", "di"};
const char *const kSeg[4] = {"es", "cs", "ss", "ds"};
const char *const kAlu[8] = {"add", "or", "adc", "sbb", "and", "sub", "xor", "cmp"};
const char *const kShift[8] = {"rol", "ror", "rcl", "rcr", "shl", "shr", "sal", "sar"};
const char *const kJcc[16] = {"jo", "jno", "jc", "jnc", "jz", "jnz", "jna", "ja",
                              "js", "jns", "jpe", "jpo", "jl", "jnl", "jng", "jg"};
const char *const kEA[8] = {"bx+si", "bx+di", "bp+si", "bp+di", "si", "di", "bp", "bx"};

std::string hex(unsigned v)
{
    char b[16];
    std::snprintf(b, sizeof b, "0x%x", v);
    return b;
}

std::string signedHex(int v)
{
    char b[16];
    if (v < 0) std::snprintf(b, sizeof b, "-0x%x", unsigned(-v));
    else std::snprintf(b, sizeof b, "+0x%x", unsigned(v));
    return b;
}

class Decoder {
public:
    Decoder(const std::function<uint8_t(uint16_t)> &f, uint16_t ip) : fetchFn(f), start(ip), pos(ip) {}

    Instruction run();

private:
    const std::function<uint8_t(uint16_t)> &fetchFn;
    uint16_t start, pos;
    Instruction ins;
    int seg = -1;
    uint8_t rep = 0;
    bool lock = false;

    // modrm
    uint8_t mod = 0, reg = 0, rm = 0;
    std::string ea;

    uint8_t f8() { return fetchFn(pos++); }
    uint16_t f16()
    {
        uint16_t lo = f8();
        return uint16_t(lo | (f8() << 8));
    }
    void modrm()
    {
        uint8_t m = f8();
        mod = m >> 6;
        reg = (m >> 3) & 7;
        rm = m & 7;
        if (mod == 3) return;
        ins.hasMemOperand = true;
        std::string inner;
        if (mod == 0 && rm == 6) {
            inner = hex(f16());
        } else {
            inner = kEA[rm];
            if (mod == 1) {
                int8_t d = int8_t(f8());
                inner += signedHex(d);
            } else if (mod == 2) {
                int16_t d = int16_t(f16());
                inner += signedHex(d);
            }
        }
        ea = "[" + (seg >= 0 ? std::string(kSeg[seg]) + ":" : std::string()) + inner + "]";
    }
    // r/m operand; size prefix only added when needed (memory and ambiguous)
    std::string rmop(bool word, bool sized = false) const
    {
        if (mod == 3) return word ? kReg16[rm] : kReg8[rm];
        if (sized) return std::string(word ? "word " : "byte ") + ea;
        return ea;
    }
    std::string regop(bool word) const { return word ? kReg16[reg] : kReg8[reg]; }
    std::string moffs()
    {
        ins.hasMemOperand = true;
        return "[" + (seg >= 0 ? std::string(kSeg[seg]) + ":" : std::string()) + hex(f16()) + "]";
    }
    std::string rel8()
    {
        int8_t d = int8_t(f8());
        uint16_t t = uint16_t(pos + d);
        ins.hasTarget = true;
        ins.targetOff = t;
        return hex(t);
    }
    std::string rel16()
    {
        int16_t d = int16_t(f16());
        uint16_t t = uint16_t(pos + d);
        ins.hasTarget = true;
        ins.targetOff = t;
        return hex(t);
    }
    void invalid()
    {
        ins.valid = false;
        ins.text = "db " + hex(fetchFn(start));
        pos = uint16_t(start + 1);
    }
    std::string strOp(const char *base, bool word)
    {
        std::string s = std::string(base) + (word ? "w" : "b");
        return s;
    }
};

Instruction Decoder::run()
{
    std::string prefix;
    uint8_t op;
    int prefixes = 0;
    for (;;) {
        op = f8();
        if (op == 0x26 || op == 0x2E || op == 0x36 || op == 0x3E) {
            seg = (op >> 3) & 3;
        } else if (op == 0xF0) {
            lock = true;
        } else if (op == 0xF2 || op == 0xF3) {
            rep = op;
        } else {
            break;
        }
        if (++prefixes > 14) break;
    }
    std::string &t = ins.text;

    auto withSegPrefix = [&]() {
        // Segment overrides on instructions without a memory operand
        // (string instructions, xlat) are shown as a separate prefix.
        if (seg >= 0) t = std::string(kSeg[seg]) + " " + t;
    };

    if (op < 0x40 && (op & 7) < 6) {
        const char *n = kAlu[op >> 3];
        switch (op & 7) {
        case 0: modrm(); t = std::string(n) + " " + rmop(false) + "," + regop(false); break;
        case 1: modrm(); t = std::string(n) + " " + rmop(true) + "," + regop(true); break;
        case 2: modrm(); t = std::string(n) + " " + regop(false) + "," + rmop(false); break;
        case 3: modrm(); t = std::string(n) + " " + regop(true) + "," + rmop(true); break;
        case 4: t = std::string(n) + " al," + hex(f8()); break;
        case 5: t = std::string(n) + " ax," + hex(f16()); break;
        }
    } else {
        switch (op) {
        case 0x06: case 0x0E: case 0x16: case 0x1E: t = std::string("push ") + kSeg[op >> 3]; break;
        case 0x07: case 0x17: case 0x1F: t = std::string("pop ") + kSeg[op >> 3]; break;
        case 0x0F: t = "pop cs"; break;
        case 0x27: t = "daa"; break;
        case 0x2F: t = "das"; break;
        case 0x37: t = "aaa"; break;
        case 0x3F: t = "aas"; break;
        case 0x40: case 0x41: case 0x42: case 0x43: case 0x44: case 0x45: case 0x46: case 0x47:
            t = std::string("inc ") + kReg16[op & 7]; break;
        case 0x48: case 0x49: case 0x4A: case 0x4B: case 0x4C: case 0x4D: case 0x4E: case 0x4F:
            t = std::string("dec ") + kReg16[op & 7]; break;
        case 0x50: case 0x51: case 0x52: case 0x53: case 0x54: case 0x55: case 0x56: case 0x57:
            t = std::string("push ") + kReg16[op & 7]; break;
        case 0x58: case 0x59: case 0x5A: case 0x5B: case 0x5C: case 0x5D: case 0x5E: case 0x5F:
            t = std::string("pop ") + kReg16[op & 7]; break;
        case 0x60: t = "pusha"; ins.is186 = true; break;
        case 0x61: t = "popa"; ins.is186 = true; break;
        case 0x62:
            modrm();
            ins.is186 = true;
            if (mod == 3) { invalid(); break; }
            t = "bound " + regop(true) + "," + rmop(true);
            break;
        case 0x68: t = "push word " + hex(f16()); ins.is186 = true; break;
        case 0x6A: t = "push byte " + signedHex(int8_t(f8())); ins.is186 = true; break;
        case 0x69:
            modrm();
            t = "imul " + regop(true) + "," + rmop(true) + "," + hex(f16());
            ins.is186 = true;
            break;
        case 0x6B:
            modrm();
            t = "imul " + regop(true) + "," + rmop(true) + ",byte " + signedHex(int8_t(f8()));
            ins.is186 = true;
            break;
        case 0x6C: case 0x6D: t = strOp("ins", op & 1); ins.is186 = true; break;
        case 0x6E: case 0x6F: t = strOp("outs", op & 1); ins.is186 = true; break;
        case 0x70: case 0x71: case 0x72: case 0x73: case 0x74: case 0x75: case 0x76: case 0x77:
        case 0x78: case 0x79: case 0x7A: case 0x7B: case 0x7C: case 0x7D: case 0x7E: case 0x7F:
            t = std::string(kJcc[op & 15]) + " " + rel8();
            ins.isJump = ins.isConditional = true;
            break;
        case 0x80: case 0x82:
            modrm();
            t = std::string(kAlu[reg]) + " " + rmop(false, true) + "," + hex(f8());
            break;
        case 0x81:
            modrm();
            t = std::string(kAlu[reg]) + " " + rmop(true, true) + "," + hex(f16());
            break;
        case 0x83:
            modrm();
            t = std::string(kAlu[reg]) + " " + rmop(true, true) + ",byte " + signedHex(int8_t(f8()));
            break;
        case 0x84: modrm(); t = "test " + rmop(false) + "," + regop(false); break;
        case 0x85: modrm(); t = "test " + rmop(true) + "," + regop(true); break;
        case 0x86: modrm(); t = "xchg " + rmop(false) + "," + regop(false); break;
        case 0x87: modrm(); t = "xchg " + rmop(true) + "," + regop(true); break;
        case 0x88: modrm(); t = "mov " + rmop(false) + "," + regop(false); break;
        case 0x89: modrm(); t = "mov " + rmop(true) + "," + regop(true); break;
        case 0x8A: modrm(); t = "mov " + regop(false) + "," + rmop(false); break;
        case 0x8B: modrm(); t = "mov " + regop(true) + "," + rmop(true); break;
        case 0x8C: modrm(); t = "mov " + rmop(true) + "," + kSeg[reg & 3]; break;
        case 0x8D:
            modrm();
            if (mod == 3) { invalid(); break; }
            t = "lea " + regop(true) + "," + rmop(true);
            break;
        case 0x8E: modrm(); t = std::string("mov ") + kSeg[reg & 3] + "," + rmop(true); break;
        case 0x8F: modrm(); t = "pop " + rmop(true, true); break;
        case 0x90: t = "nop"; break;
        case 0x91: case 0x92: case 0x93: case 0x94: case 0x95: case 0x96: case 0x97:
            t = std::string("xchg ax,") + kReg16[op & 7]; break;
        case 0x98: t = "cbw"; break;
        case 0x99: t = "cwd"; break;
        case 0x9A: {
            uint16_t off = f16(), sg = f16();
            t = "call " + hex(sg) + ":" + hex(off);
            ins.isCall = ins.hasTarget = ins.farTarget = true;
            ins.targetSeg = sg;
            ins.targetOff = off;
            break;
        }
        case 0x9B: t = "wait"; break;
        case 0x9C: t = "pushf"; break;
        case 0x9D: t = "popf"; break;
        case 0x9E: t = "sahf"; break;
        case 0x9F: t = "lahf"; break;
        case 0xA0: t = "mov al," + moffs(); break;
        case 0xA1: t = "mov ax," + moffs(); break;
        case 0xA2: t = "mov " + moffs() + ",al"; break;
        case 0xA3: t = "mov " + moffs() + ",ax"; break;
        case 0xA4: case 0xA5: t = strOp("movs", op & 1); break;
        case 0xA6: case 0xA7: t = strOp("cmps", op & 1); break;
        case 0xA8: t = "test al," + hex(f8()); break;
        case 0xA9: t = "test ax," + hex(f16()); break;
        case 0xAA: case 0xAB: t = strOp("stos", op & 1); break;
        case 0xAC: case 0xAD: t = strOp("lods", op & 1); break;
        case 0xAE: case 0xAF: t = strOp("scas", op & 1); break;
        case 0xB0: case 0xB1: case 0xB2: case 0xB3: case 0xB4: case 0xB5: case 0xB6: case 0xB7:
            t = std::string("mov ") + kReg8[op & 7] + "," + hex(f8()); break;
        case 0xB8: case 0xB9: case 0xBA: case 0xBB: case 0xBC: case 0xBD: case 0xBE: case 0xBF:
            t = std::string("mov ") + kReg16[op & 7] + "," + hex(f16()); break;
        case 0xC0: case 0xC1:
            modrm();
            t = std::string(kShift[reg]) + " " + rmop(op & 1, true) + "," + hex(f8());
            ins.is186 = true;
            break;
        case 0xC2: t = "ret " + hex(f16()); ins.isReturn = true; break;
        case 0xC3: t = "ret"; ins.isReturn = true; break;
        case 0xC4: case 0xC5:
            modrm();
            if (mod == 3) { invalid(); break; }
            t = std::string(op == 0xC4 ? "les " : "lds ") + regop(true) + "," + rmop(true);
            break;
        case 0xC6: modrm(); t = "mov " + rmop(false, true) + "," + hex(f8()); break;
        case 0xC7: modrm(); t = "mov " + rmop(true, true) + "," + hex(f16()); break;
        case 0xC8: {
            uint16_t sz = f16();
            uint8_t lv = f8();
            t = "enter " + hex(sz) + "," + hex(lv);
            ins.is186 = true;
            break;
        }
        case 0xC9: t = "leave"; ins.is186 = true; break;
        case 0xCA: t = "retf " + hex(f16()); ins.isReturn = true; break;
        case 0xCB: t = "retf"; ins.isReturn = true; break;
        case 0xCC: t = "int3"; ins.isInt = true; break;
        case 0xCD: t = "int " + hex(f8()); ins.isInt = true; break;
        case 0xCE: t = "into"; ins.isInt = true; break;
        case 0xCF: t = "iret"; ins.isReturn = true; break;
        case 0xD0: case 0xD1:
            modrm();
            t = std::string(kShift[reg]) + " " + rmop(op & 1, true) + ",1";
            break;
        case 0xD2: case 0xD3:
            modrm();
            t = std::string(kShift[reg]) + " " + rmop(op & 1, true) + ",cl";
            break;
        case 0xD4: { uint8_t b = f8(); t = b == 10 ? "aam" : "aam " + hex(b); break; }
        case 0xD5: { uint8_t b = f8(); t = b == 10 ? "aad" : "aad " + hex(b); break; }
        case 0xD6: t = "salc"; break;
        case 0xD7: t = "xlatb"; break;
        case 0xD8: case 0xD9: case 0xDA: case 0xDB: case 0xDC: case 0xDD: case 0xDE: case 0xDF:
            modrm();
            t = "esc " + hex(((op & 7) << 3) | reg) + "," + rmop(true);
            break;
        case 0xE0: t = "loopne " + rel8(); ins.isJump = ins.isConditional = ins.isLoop = true; break;
        case 0xE1: t = "loope " + rel8(); ins.isJump = ins.isConditional = ins.isLoop = true; break;
        case 0xE2: t = "loop " + rel8(); ins.isJump = ins.isConditional = ins.isLoop = true; break;
        case 0xE3: t = "jcxz " + rel8(); ins.isJump = ins.isConditional = true; break;
        case 0xE4: t = "in al," + hex(f8()); break;
        case 0xE5: t = "in ax," + hex(f8()); break;
        case 0xE6: t = "out " + hex(f8()) + ",al"; break;
        case 0xE7: t = "out " + hex(f8()) + ",ax"; break;
        case 0xE8: t = "call " + rel16(); ins.isCall = true; break;
        case 0xE9: t = "jmp " + rel16(); ins.isJump = true; break;
        case 0xEA: {
            uint16_t off = f16(), sg = f16();
            t = "jmp " + hex(sg) + ":" + hex(off);
            ins.isJump = ins.hasTarget = ins.farTarget = true;
            ins.targetSeg = sg;
            ins.targetOff = off;
            break;
        }
        case 0xEB: t = "jmp short " + rel8(); ins.isJump = true; break;
        case 0xEC: t = "in al,dx"; break;
        case 0xED: t = "in ax,dx"; break;
        case 0xEE: t = "out dx,al"; break;
        case 0xEF: t = "out dx,ax"; break;
        case 0xF1: t = "int1"; break;
        case 0xF4: t = "hlt"; break;
        case 0xF5: t = "cmc"; break;
        case 0xF6: case 0xF7: {
            bool w = op & 1;
            modrm();
            static const char *const g3[8] = {"test", "test", "not", "neg", "mul", "imul", "div", "idiv"};
            t = std::string(g3[reg]) + " " + rmop(w, true);
            if (reg < 2) t += "," + hex(w ? f16() : f8());
            break;
        }
        case 0xF8: t = "clc"; break;
        case 0xF9: t = "stc"; break;
        case 0xFA: t = "cli"; break;
        case 0xFB: t = "sti"; break;
        case 0xFC: t = "cld"; break;
        case 0xFD: t = "std"; break;
        case 0xFE:
            modrm();
            if (reg > 1) { invalid(); break; }
            t = std::string(reg ? "dec " : "inc ") + rmop(false, true);
            break;
        case 0xFF:
            modrm();
            switch (reg) {
            case 0: t = "inc " + rmop(true, true); break;
            case 1: t = "dec " + rmop(true, true); break;
            case 2: t = "call " + rmop(true, false); ins.isCall = true; break;
            case 3:
                if (mod == 3) { invalid(); break; }
                t = "call far " + rmop(true); ins.isCall = true; break;
            case 4: t = "jmp " + rmop(true, false); ins.isJump = true; break;
            case 5:
                if (mod == 3) { invalid(); break; }
                t = "jmp far " + rmop(true); ins.isJump = true; break;
            case 6: t = "push " + rmop(true, true); break;
            default: invalid(); break;
            }
            break;
        default:
            invalid();
            break;
        }
    }

    if (ins.valid) {
        bool isString = (op >= 0xA4 && op <= 0xA7) || (op >= 0xAA && op <= 0xAF) || (op >= 0x6C && op <= 0x6F);
        if ((isString || op == 0xD7) && seg >= 0) withSegPrefix();
        if (rep) {
            if (isString) {
                bool cmp = (op >= 0xA6 && op <= 0xA7) || (op >= 0xAE && op <= 0xAF);
                t = std::string(rep == 0xF3 ? (cmp ? "repe " : "rep ") : "repne ") + t;
                ins.isRepString = true;
            } else {
                t = std::string(rep == 0xF3 ? "rep " : "repne ") + t;
            }
        }
        if (lock) t = "lock " + t;
        // segment prefix on an instruction with no memory operand
        if (seg >= 0 && !ins.hasMemOperand && !isString && op != 0xD7)
            t = std::string(kSeg[seg]) + " " + t;
    }
    ins.length = uint16_t(pos - start);
    return ins;
}

}  // namespace

Instruction disassemble(const std::function<uint8_t(uint16_t)> &fetch, uint16_t ip)
{
    Decoder d(fetch, ip);
    return d.run();
}

}  // namespace emu86
