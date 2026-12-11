// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Neil Klingensmith
// emu86 - the emulated PC: memory, I/O bus, devices and timing.
#pragma once

#include <cstdint>
#include <deque>
#include <functional>
#include <string>
#include <vector>

#include "cpu.h"
#include "devices.h"

namespace emu86 {

// Ports of the emu86 "firmware interface" used by the BIOS.
namespace EmuPort {
constexpr uint16_t BootMode = 0x510;   // read: 0 = boot from disk, 1 = run .COM program
constexpr uint16_t Exit = 0x511;       // write: program terminated, value = exit code
constexpr uint16_t VideoMode = 0x512;  // write: BIOS video mode was set
constexpr uint16_t Debug = 0xE9;       // write: character to the debug console (Bochs/QEMU style)
constexpr uint16_t PostCode = 0x80;    // write: POST diagnostic code
}  // namespace EmuPort

// Where .COM programs are loaded (same as emu8086): PSP at 0700:0000, code at 0700:0100.
constexpr uint16_t kComSegment = 0x0700;
constexpr uint32_t kComEntryLinear = (uint32_t(kComSegment) << 4) + 0x100;
constexpr uint32_t kBootSectorLinear = 0x7C00;

enum class BootMode { Disk = 0, Com = 1 };

enum class MachineStop {
    None,
    Exited,         // program terminated through DOS/BIOS exit
    Unsupported,    // instruction not supported by the selected CPU model
    HaltedForever,  // HLT with interrupts disabled
    Reset,          // the guest requested a system reset (handled automatically)
};

struct IoLogEntry {
    uint64_t instr;
    uint16_t port;
    uint16_t value;
    bool write;
    bool word;
};

struct HistoryEntry {
    CpuRegs regs;
    uint64_t instructionCount;
    std::vector<std::pair<uint32_t, uint8_t>> writes;  // address, old value
};

class Machine : public CpuBus {
public:
    Machine();

    // ---- configuration (takes effect at the next powerOn())
    void setCpuModel(CpuModel m);
    void setBios(const std::vector<uint8_t> &rom);
    void setComProgram(std::vector<uint8_t> program);   // boot mode = COM
    void setDiskImage(std::vector<uint8_t> image);      // boot mode = disk (if no COM program)
    void clearProgram();
    BootMode bootMode() const { return comProgram.empty() ? BootMode::Disk : BootMode::Com; }

    void powerOn();  // clear RAM, load ROM + program, reset CPU and devices

    // ---- execution
    StepResult step();                 // one CPU step (instruction or interrupt entry)
    void advanceTime(uint64_t ns);     // advance devices (used while the CPU is halted)
    uint64_t nsUntilNextEvent() const; // time until the next timer interrupt, or UINT64_MAX
    bool waitingForInput() const;      // halted with interrupts enabled and no timer running

    // ---- input
    void pressKeys(const std::vector<uint8_t> &scancodes);
    void typeText(const std::string &text);   // queued; fed as the program reads keys
    bool hasPendingText() const { return !pendingText.empty(); }

    // ---- memory access for debuggers (no side effects, no history)
    uint8_t peek8(uint32_t addr) const { return mem[mask(addr)]; }
    uint16_t peek16(uint32_t addr) const { return uint16_t(peek8(addr) | (peek8(addr + 1) << 8)); }
    void poke8(uint32_t addr, uint8_t v) { mem[mask(addr)] = v; }
    uint32_t mask(uint32_t addr) const { return a20Enabled() ? addr % kMemSize : (addr & 0xFFFFF); }
    bool a20Enabled() const { return cpu.model != CpuModel::I8086 && cpu.model != CpuModel::I80186 && (kbd.a20 || port92 & 2); }

    // ---- CpuBus
    uint8_t memRead8(uint32_t addr) override { return mem[mask(addr)]; }
    void memWrite8(uint32_t addr, uint8_t v) override;
    uint8_t ioRead8(uint16_t port) override;
    void ioWrite8(uint16_t port, uint8_t v) override;
    uint16_t ioRead16(uint16_t port) override;
    void ioWrite16(uint16_t port, uint16_t v) override;
    bool irqPending() override;
    uint8_t irqAcknowledge() override;

    // ---- history (step back)
    void setHistoryEnabled(bool on);
    bool historyEnabled() const { return recordHistory; }
    bool canStepBack() const { return !history.empty(); }
    bool stepBack();
    size_t historyLimit = 200000;

    static constexpr uint32_t kMemSize = 0x110000;  // 1 MB + HMA
    static constexpr uint32_t kRomBase = 0xF0000;

    std::vector<uint8_t> mem;
    Cpu cpu;
    Pic pic[2];
    Pit pit;
    Keyboard kbd;
    Cmos cmos;
    Serial com1;
    Video video;
    Ata ata;

    uint64_t vtimeNs = 0;
    uint64_t nsPerInstruction = 1000;  // virtual CPU speed: 1 MIPS

    MachineStop stop = MachineStop::None;
    int exitCode = 0;
    std::string stopMessage;
    uint8_t postCode = 0;

    std::function<void(uint8_t)> onSerialOut;
    std::function<void(uint8_t)> onDebugOut;

    // ring buffer of recent port accesses (for the I/O log view)
    bool ioLogEnabled = true;
    std::deque<IoLogEntry> ioLog;
    size_t ioLogLimit = 2000;

private:
    void logIo(uint16_t port, uint16_t value, bool write, bool word);
    void updateIrqLines();
    void feedText();
    std::deque<uint8_t> pendingText;
    uint64_t pitFrac = 0;
    uint8_t port61 = 0;
    uint8_t port92 = 0;
    int refreshToggle = 0;

    std::vector<uint8_t> bios;
    std::vector<uint8_t> comProgram;
    std::vector<uint8_t> diskImage;

    bool recordHistory = false;
    std::deque<HistoryEntry> history;
    HistoryEntry *current = nullptr;
};

// The built-in BIOS ROM image (generated from bios/bios.asm at build time).
const std::vector<uint8_t> &builtinBios();

}  // namespace emu86
