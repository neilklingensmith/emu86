// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Neil Klingensmith
// emu86 - the emulated PC: memory, I/O bus, devices and timing.
#include "machine.h"

#include <algorithm>
#include <cstring>

namespace emu86 {

Machine::Machine() : mem(kMemSize, 0), cpu(*this, CpuModel::I80186)
{
    bios = builtinBios();
    com1.onTransmit = [this](uint8_t v) {
        if (onSerialOut) onSerialOut(v);
    };
    powerOn();
}

void Machine::setCpuModel(CpuModel m) { cpu.model = m; }
void Machine::setBios(const std::vector<uint8_t> &rom) { bios = rom; }
void Machine::setComProgram(std::vector<uint8_t> program) { comProgram = std::move(program); }
void Machine::setDiskImage(std::vector<uint8_t> image) { diskImage = std::move(image); }
void Machine::clearProgram()
{
    comProgram.clear();
    diskImage.clear();
}

void Machine::powerOn()
{
    std::fill(mem.begin(), mem.end(), 0);
    size_t romSize = std::min<size_t>(bios.size(), 0x10000);
    if (romSize)
        std::memcpy(&mem[0x100000 - romSize], bios.data() + bios.size() - romSize, romSize);
    if (!comProgram.empty()) {
        size_t n = std::min<size_t>(comProgram.size(), 0xFF00);
        std::memcpy(&mem[kComEntryLinear], comProgram.data(), n);
    }
    if (!diskImage.empty()) ata.attach(diskImage);
    else ata.detach();

    cpu.reset();
    for (auto &p : pic) p.reset();
    pit.reset();
    kbd.reset();
    cmos.reset();
    com1.reset();
    video.reset();
    ata.reset();
    port61 = 0;
    port92 = 0;
    pitFrac = 0;
    vtimeNs = 0;
    stop = MachineStop::None;
    stopMessage.clear();
    exitCode = 0;
    postCode = 0;
    history.clear();
    ioLog.clear();
    pendingText.clear();
}

// ------------------------------------------------------------------ execution

StepResult Machine::step()
{
    if (recordHistory) {
        history.push_back(HistoryEntry{cpu.regs, cpu.instructionCount, {}});
        current = &history.back();
    }
    StepResult r = cpu.step();
    current = nullptr;
    if (r != StepResult::Ok) {
        if (recordHistory) history.pop_back();
        if (r == StepResult::Unsupported) {
            stop = MachineStop::Unsupported;
            stopMessage = cpu.lastError;
        }
        return r;
    }
    if (recordHistory && history.size() > historyLimit) history.pop_front();
    advanceTime(nsPerInstruction);
    if (kbd.resetRequested || (port92 & 1)) {
        kbd.resetRequested = false;
        port92 &= ~1;
        // Warm reset: CPU and devices restart, RAM is preserved, the BIOS runs POST again.
        cpu.reset();
        for (auto &p : pic) p.reset();
        pit.reset();
        video.reset();
        ata.reset();
        stop = MachineStop::Reset;
        stopMessage = "The program reset the computer";
    }
    return r;
}

void Machine::advanceTime(uint64_t ns)
{
    vtimeNs += ns;
    pitFrac += ns * Pit::kHz;
    uint64_t ticks = pitFrac / 1000000000ull;
    pitFrac %= 1000000000ull;
    pit.gate2 = port61 & 1;
    if (pit.advance(ticks)) pic[0].raise(0);
    feedText();
}

uint64_t Machine::nsUntilNextEvent() const
{
    uint64_t t = pit.ticksUntilIrq();
    if (t == UINT64_MAX) return UINT64_MAX;
    uint64_t need = t * 1000000000ull;
    need = need > pitFrac ? need - pitFrac : 0;
    return need / Pit::kHz + 1;
}

bool Machine::waitingForInput() const
{
    return cpu.regs.halted && (cpu.regs.flags & Flag::IF) && nsUntilNextEvent() == UINT64_MAX;
}

// ------------------------------------------------------------------ input

void Machine::pressKeys(const std::vector<uint8_t> &scancodes)
{
    kbd.pushScancodes(scancodes);
    if (kbd.pump()) pic[0].raise(1);
}

void Machine::typeText(const std::string &text)
{
    for (unsigned char c : text) pendingText.push_back(c);
    feedText();
}

void Machine::feedText()
{
    // Scripted/pasted input is fed one key at a time, only when the BIOS
    // keyboard buffer (BDA 0040:001A head == 0040:001C tail) is empty, so
    // long pastes do not overflow the 15-key type-ahead buffer.
    if (pendingText.empty() || kbd.hasPending()) return;
    if (peek16(0x480) == 0) return;  // BIOS keyboard buffer not initialized yet
    if (peek16(0x41A) != peek16(0x41C)) return;
    std::string one(1, char(pendingText.front()));
    pendingText.pop_front();
    pressKeys(asciiToScancodes(one));
}

// ------------------------------------------------------------------ memory

void Machine::memWrite8(uint32_t addr, uint8_t v)
{
    addr = mask(addr);
    if (addr >= kRomBase && addr < 0x100000) return;  // ROM
    if (current) current->writes.emplace_back(addr, mem[addr]);
    mem[addr] = v;
}

// ------------------------------------------------------------------ I/O

void Machine::logIo(uint16_t port, uint16_t value, bool write, bool word)
{
    if (!ioLogEnabled) return;
    ioLog.push_back(IoLogEntry{cpu.instructionCount, port, value, write, word});
    if (ioLog.size() > ioLogLimit) ioLog.pop_front();
}

uint8_t Machine::ioRead8(uint16_t port)
{
    uint8_t v = 0xFF;
    switch (port) {
    case 0x20: case 0x21: v = pic[0].read(port & 1); break;
    case 0xA0: case 0xA1: v = pic[1].read(port & 1); break;
    case 0x40: case 0x41: case 0x42: case 0x43: v = pit.read(port & 3); break;
    case 0x60:
        v = kbd.readData();
        if (kbd.pump()) pic[0].raise(1);
        break;
    case 0x61:
        refreshToggle ^= 1;
        v = uint8_t((port61 & 0x0F) | (refreshToggle ? 0x10 : 0) | (pit.out2() ? 0x20 : 0));
        break;
    case 0x64: v = kbd.readStatus(); break;
    case 0x71: v = cmos.readData(); break;
    case 0x80: v = postCode; break;
    case 0x92: v = port92; break;
    case EmuPort::BootMode: v = uint8_t(bootMode()); break;
    case 0x3F6: v = ata.altStatus(); break;
    default:
        if (port >= 0x1F0 && port <= 0x1F7) {
            v = ata.read(port);
            if (ata.takeIrq()) pic[1].raise(6);
        } else if (port >= 0x3F8 && port <= 0x3FF) {
            v = com1.read(port - 0x3F8);
        } else if (port >= 0x3B0 && port <= 0x3DF) {
            v = video.read(port, vtimeNs);
        }
    }
    logIo(port, v, false, false);
    return v;
}

void Machine::ioWrite8(uint16_t port, uint8_t v)
{
    logIo(port, v, true, false);
    switch (port) {
    case 0x20: case 0x21: pic[0].write(port & 1, v); break;
    case 0xA0: case 0xA1: pic[1].write(port & 1, v); break;
    case 0x40: case 0x41: case 0x42: case 0x43: pit.write(port & 3, v); break;
    case 0x60:
        kbd.writeData(v);
        if (kbd.pump()) pic[0].raise(1);
        break;
    case 0x61: port61 = v; pit.gate2 = v & 1; break;
    case 0x64:
        kbd.writeCommand(v);
        if (kbd.pump()) pic[0].raise(1);
        break;
    case 0x70: cmos.writeIndex(v); break;
    case 0x71: cmos.writeData(v); break;
    case 0x80: postCode = v; break;
    case 0x92: port92 = v; break;
    case EmuPort::Exit:
        stop = MachineStop::Exited;
        exitCode = v;
        break;
    case EmuPort::VideoMode: video.setMode(v); break;
    case EmuPort::Debug:
        if (onDebugOut) onDebugOut(v);
        break;
    case 0x3F6: ata.writeControl(v); break;
    default:
        if (port >= 0x1F0 && port <= 0x1F7) {
            ata.write(port, v);
            if (ata.takeIrq()) pic[1].raise(6);
        } else if (port >= 0x3F8 && port <= 0x3FF) {
            com1.write(port - 0x3F8, v);
        } else if (port >= 0x3B0 && port <= 0x3DF) {
            video.write(port, v);
        }
    }
}

uint16_t Machine::ioRead16(uint16_t port)
{
    if (port == 0x1F0) {
        uint16_t v = ata.readData16();
        if (ata.takeIrq()) pic[1].raise(6);
        logIo(port, v, false, true);
        return v;
    }
    uint8_t lo = ioRead8(port);
    return uint16_t(lo | (ioRead8(uint16_t(port + 1)) << 8));
}

void Machine::ioWrite16(uint16_t port, uint16_t v)
{
    if (port == 0x1F0) {
        logIo(port, v, true, true);
        ata.writeData16(v);
        if (ata.takeIrq()) pic[1].raise(6);
        return;
    }
    ioWrite8(port, uint8_t(v));
    ioWrite8(uint16_t(port + 1), uint8_t(v >> 8));
}

void Machine::updateIrqLines()
{
    if (kbd.irqLine()) pic[0].raise(1);
    pic[0].setLine(2, pic[1].pending() >= 0);
}

bool Machine::irqPending()
{
    updateIrqLines();
    return pic[0].pending() >= 0;
}

uint8_t Machine::irqAcknowledge()
{
    updateIrqLines();
    int irq = pic[0].pending();
    if (irq < 0) return uint8_t(pic[0].vectorBase + 7);  // spurious
    if (irq == 2) {
        int s = pic[1].pending();
        pic[0].acknowledge(2);
        if (s < 0) return uint8_t(pic[1].vectorBase + 7);
        return pic[1].acknowledge(s);
    }
    return pic[0].acknowledge(irq);
}

// ------------------------------------------------------------------ history

void Machine::setHistoryEnabled(bool on)
{
    recordHistory = on;
    if (!on) history.clear();
}

bool Machine::stepBack()
{
    if (history.empty()) return false;
    HistoryEntry &e = history.back();
    for (auto it = e.writes.rbegin(); it != e.writes.rend(); ++it) mem[it->first] = it->second;
    cpu.regs = e.regs;
    cpu.instructionCount = e.instructionCount;
    history.pop_back();
    if (stop == MachineStop::Exited || stop == MachineStop::HaltedForever) stop = MachineStop::None;
    return true;
}

}  // namespace emu86
