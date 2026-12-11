// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Neil Klingensmith
// emu86-run - headless runner: assembles/loads a program, runs it, and prints
// the screen, serial output and registers.  Used for scripting and tests.
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>
#include <unistd.h>

#include "assembler.h"
#include "debugger.h"
#include "disasm.h"
#include "machine.h"

using namespace emu86;

static void usage()
{
    std::fprintf(stderr,
                 "usage: emu86-run [options] program.{asm,com,img,bin}\n"
                 "  --com | --boot     program type (default: from source / file extension)\n"
                 "  --cpu 8086|186     CPU model (default 186)\n"
                 "  --input TEXT       keys to type (\\n = Enter)\n"
                 "  --disk IMG         extra hard disk image for a .COM program\n"
                 "  --bios FILE        use another BIOS ROM image\n"
                 "  --max N            stop after N instructions (default 100000000)\n"
                 "  --idle-ms N        stop after N virtual ms waiting for input (default 1000)\n"
                 "  --screen           print the text screen at the end\n"
                 "  --regs             print the registers at the end\n"
                 "  --trace            print every instruction executed\n"
                 "  --quiet            do not echo serial/debug-port output\n");
}

static std::string unescape(const char *s)
{
    std::string r;
    for (; *s; s++) {
        if (*s == '\\' && s[1]) {
            s++;
            switch (*s) {
            case 'n': r += '\n'; break;
            case 'r': r += '\r'; break;
            case 't': r += '\t'; break;
            case 'e': r += '\x1b'; break;
            case 'b': r += '\b'; break;
            default: r += *s;
            }
        } else {
            r += *s;
        }
    }
    return r;
}

static void printScreen(Machine &m)
{
    if (m.video.graphics()) {
        std::printf("[graphics mode %02Xh]\n", m.video.mode);
        return;
    }
    int cols = m.video.columns();
    uint32_t base = 0xB8000 + m.video.startAddress() * 2u;
    int lastRow = 0;
    for (int r = 0; r < 25; r++)
        for (int c = 0; c < cols; c++) {
            uint8_t ch = m.peek8(base + (r * cols + c) * 2);
            if (ch != ' ' && ch != 0) lastRow = r;
        }
    for (int r = 0; r <= lastRow; r++) {
        std::string line;
        for (int c = 0; c < cols; c++) {
            uint8_t ch = m.peek8(base + (r * cols + c) * 2);
            line += (ch >= 32 && ch < 127) ? char(ch) : (ch == 0 ? ' ' : '.');
        }
        while (!line.empty() && line.back() == ' ') line.pop_back();
        std::printf("%s\n", line.c_str());
    }
}

static void printRegs(Machine &m)
{
    const CpuRegs &r = m.cpu.regs;
    std::printf("AX=%04X BX=%04X CX=%04X DX=%04X SP=%04X BP=%04X SI=%04X DI=%04X\n", r.r[AX], r.r[BX],
                r.r[CX], r.r[DX], r.r[SP], r.r[BP], r.r[SI], r.r[DI]);
    std::printf("DS=%04X ES=%04X SS=%04X CS=%04X IP=%04X FLAGS=%04X\n", r.s[DS], r.s[ES], r.s[SS], r.s[CS],
                r.ip, r.flags);
}

int main(int argc, char **argv)
{
    std::string file, input, diskPath, biosPath;
    int kindOpt = -1;
    CpuModel model = CpuModel::I80186;
    uint64_t maxInstr = 100000000;
    uint64_t idleMs = 1000;
    bool screen = false, regs = false, trace = false, quiet = false;

    for (int i = 1; i < argc; i++) {
        std::string a = argv[i];
        auto next = [&]() -> const char * {
            if (i + 1 >= argc) { usage(); std::exit(2); }
            return argv[++i];
        };
        if (a == "--com") kindOpt = int(ProgramKind::Com);
        else if (a == "--boot") kindOpt = int(ProgramKind::Boot);
        else if (a == "--cpu") {
            std::string c = next();
            model = (c == "8086" || c == "8088") ? CpuModel::I8086 : CpuModel::I80186;
        } else if (a == "--input") input = unescape(next());
        else if (a == "--disk") diskPath = next();
        else if (a == "--bios") biosPath = next();
        else if (a == "--max") maxInstr = std::strtoull(next(), nullptr, 0);
        else if (a == "--idle-ms") idleMs = std::strtoull(next(), nullptr, 0);
        else if (a == "--screen") screen = true;
        else if (a == "--regs") regs = true;
        else if (a == "--trace") trace = true;
        else if (a == "--quiet") quiet = true;
        else if (a == "-h" || a == "--help") { usage(); return 0; }
        else if (!a.empty() && a[0] == '-') { usage(); return 2; }
        else file = a;
    }
    if (file.empty()) { usage(); return 2; }

    Program prog;
    std::string err;
    std::string ext = file.size() > 4 ? file.substr(file.size() - 4) : "";
    for (auto &c : ext) c = char(std::tolower(uint8_t(c)));
    if (ext == ".asm" || ext == ".nasm" || (file.size() > 2 && file.substr(file.size() - 2) == ".s")) {
        std::string src;
        if (!readFile(file, src)) { std::fprintf(stderr, "cannot read %s\n", file.c_str()); return 2; }
        ProgramKind kind = kindOpt >= 0 ? ProgramKind(kindOpt) : detectProgramKind(src);
        char tmpl[] = "/tmp/emu86-run-XXXXXX";
        char *dir = mkdtemp(tmpl);
        if (!dir) { std::perror("mkdtemp"); return 2; }
        AsmResult ar = assembleFile(file, dir);
        if (!ar.output.empty()) std::fputs(ar.output.c_str(), stderr);
        if (!ar.ok) return 3;
        if (!loadProgram(prog, kind, ar.binPath, file, ar.lstPath, ar.mapPath, &err)) {
            std::fprintf(stderr, "%s\n", err.c_str());
            return 2;
        }
        for (auto p : {ar.binPath, ar.lstPath, ar.mapPath}) std::remove(p.c_str());
        rmdir(dir);
    } else {
        ProgramKind kind = kindOpt >= 0 ? ProgramKind(kindOpt) : (ext == ".com" ? ProgramKind::Com : ProgramKind::Boot);
        if (!loadProgram(prog, kind, file, "", "", "", &err)) {
            std::fprintf(stderr, "%s\n", err.c_str());
            return 2;
        }
    }

    Machine m;
    m.setCpuModel(model);
    if (!biosPath.empty()) {
        std::string rom;
        if (!readFile(biosPath, rom)) { std::fprintf(stderr, "cannot read %s\n", biosPath.c_str()); return 2; }
        m.setBios(std::vector<uint8_t>(rom.begin(), rom.end()));
    }
    std::vector<uint8_t> extraDisk;
    if (!diskPath.empty()) {
        std::string d;
        if (!readFile(diskPath, d)) { std::fprintf(stderr, "cannot read %s\n", diskPath.c_str()); return 2; }
        extraDisk.assign(d.begin(), d.end());
    }
    if (!quiet) {
        m.onSerialOut = [](uint8_t c) { std::putchar(c); std::fflush(stdout); };
        m.onDebugOut = [](uint8_t c) { std::putchar(c); std::fflush(stdout); };
    }
    installProgram(m, prog, extraDisk);
    m.ioLogEnabled = false;
    if (!input.empty()) m.typeText(input);

    Debugger dbg(m);
    dbg.breakOnInt3 = false;
    dbg.begin(RunMode::Continue);
    StopReason why = StopReason::None;
    uint64_t idleSince = UINT64_MAX;
    int rc = 0;
    while (m.cpu.instructionCount < maxInstr) {
        if (trace) {
            uint16_t cs = m.cpu.regs.s[CS];
            Instruction ins = disassemble([&](uint16_t o) { return m.peek8((uint32_t(cs) << 4) + o); }, m.cpu.regs.ip);
            if (!m.cpu.regs.halted)
                std::fprintf(stderr, "%04X:%04X  %-28s AX=%04X BX=%04X CX=%04X DX=%04X SP=%04X F=%04X\n", cs,
                             m.cpu.regs.ip, ins.text.c_str(), m.cpu.regs.r[AX], m.cpu.regs.r[BX], m.cpu.regs.r[CX],
                             m.cpu.regs.r[DX], m.cpu.regs.r[SP], m.cpu.regs.flags);
        }
        why = dbg.run(trace ? 1 : 10000);
        if (why != StopReason::None && why != StopReason::WaitingForInput && why != StopReason::Reset) break;
        if (why == StopReason::Reset) dbg.begin(RunMode::Continue);
        // Stop when the program sits in the BIOS waiting for a key and no input is left.
        bool waiting = m.cpu.regs.halted && m.cpu.linearIP() >= Machine::kRomBase && !m.hasPendingText() &&
                       m.peek16(0x41A) == m.peek16(0x41C) && !m.kbd.hasPending();
        if (waiting) {
            if (idleSince == UINT64_MAX) idleSince = m.vtimeNs;
            if (m.vtimeNs - idleSince > idleMs * 1000000ull) { why = StopReason::WaitingForInput; break; }
        } else {
            idleSince = UINT64_MAX;
        }
        if (why == StopReason::WaitingForInput) break;
    }

    if (screen) printScreen(m);
    if (regs) printRegs(m);
    switch (why) {
    case StopReason::Exited: rc = m.exitCode; break;
    case StopReason::Unsupported:
        std::fprintf(stderr, "emu86-run: %s\n", m.stopMessage.c_str());
        rc = 4;
        break;
    case StopReason::HaltedForever:
        std::fprintf(stderr, "emu86-run: CPU halted with interrupts disabled\n");
        rc = 0;
        break;
    case StopReason::WaitingForInput:
        std::fprintf(stderr, "emu86-run: program is waiting for keyboard input\n");
        rc = 0;
        break;
    default:
        if (m.cpu.instructionCount >= maxInstr) {
            std::fprintf(stderr, "emu86-run: instruction limit reached\n");
            rc = 5;
        }
    }
    return rc;
}
