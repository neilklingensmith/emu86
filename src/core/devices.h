// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Neil Klingensmith
// emu86 - PC peripheral devices.
//
// The devices are deliberately simple models of the real chips.  They are
// accurate enough for the BIOS, for teaching OS concepts (PIC remapping, PIT
// programming, polled ATA disk access, CRTC cursor control) and for typical
// student programs.
#pragma once

#include <cstdint>
#include <deque>
#include <functional>
#include <string>
#include <vector>

namespace emu86 {

// ---------------------------------------------------------------- 8259A PIC
class Pic {
public:
    void reset();
    void write(int a0, uint8_t v);
    uint8_t read(int a0) const;
    void raise(int irq) { irr |= uint8_t(1 << irq); }
    void setLine(int irq, bool level)
    {
        if (level) irr |= uint8_t(1 << irq);
        else irr &= uint8_t(~(1 << irq));
    }
    int pending() const;              // highest priority deliverable IRQ or -1
    uint8_t acknowledge(int irq);     // moves IRQ from IRR to ISR, returns vector

    uint8_t irr = 0, isr = 0, imr = 0xFF;
    uint8_t vectorBase = 0x08;
    bool autoEoi = false;
    bool initialized = false;

private:
    int initStep = 0;   // 0 = operational, 2/3/4 = expecting ICWn
    bool needIcw4 = false, single = false;
    bool readIsr = false;
};

// ---------------------------------------------------------------- 8253/8254 PIT
class Pit {
public:
    static constexpr uint32_t kHz = 1193182;
    void reset();
    void write(int port, uint8_t v);  // port 0..3
    uint8_t read(int port);
    // Advance all channels; returns true if channel 0 reached terminal count.
    bool advance(uint64_t ticks);
    uint64_t ticksUntilIrq() const;   // UINT64_MAX if channel 0 will not fire
    bool gate2 = false;
    bool out2() const { return ch[2].out; }

    struct Channel {
        uint32_t reload = 0x10000;  // 0 written means 65536
        uint32_t count = 0x10000;
        uint8_t mode = 3;
        uint8_t access = 3;         // 1 = lo, 2 = hi, 3 = lo/hi
        bool running = false;
        bool out = true;
        bool writeHi = false, readHi = false;
        bool latched = false;
        uint16_t latch = 0;
        uint16_t partial = 0;
    } ch[3];

private:
    uint16_t currentCount(const Channel &c) const;
};

// ---------------------------------------------------------------- 8042 keyboard controller
class Keyboard {
public:
    void reset();
    uint8_t readData();
    uint8_t readStatus() const;
    void writeData(uint8_t v);
    void writeCommand(uint8_t v);
    bool pump();                       // moves next byte into the output buffer; true => raise IRQ1
    void pushScancode(uint8_t code) { queue.push_back(code); }
    void pushScancodes(const std::vector<uint8_t> &codes)
    {
        queue.insert(queue.end(), codes.begin(), codes.end());
    }
    bool hasPending() const { return outputFull || !queue.empty(); }
    // IRQ 1 is asserted while a byte waits in the output buffer.
    bool irqLine() const { return outputFull && enabled && (commandByte & 0x01); }

    bool a20 = false;
    bool resetRequested = false;
    std::deque<uint8_t> queue;

private:
    void reply(std::initializer_list<uint8_t> bytes)
    {
        queue.insert(queue.begin(), bytes);  // controller replies jump the queue
    }
    uint8_t data = 0;
    bool outputFull = false;
    uint8_t commandByte = 0x45;
    uint8_t pendingCmd = 0;         // controller command waiting for a data byte
    uint8_t pendingKbdCmd = 0;      // keyboard command waiting for a data byte
    bool enabled = true;
};

// Convert ASCII text into set-1 scancodes (US layout) for pasting/scripted input.
std::vector<uint8_t> asciiToScancodes(const std::string &text);

// ---------------------------------------------------------------- MC146818 RTC/CMOS
class Cmos {
public:
    void reset();
    void writeIndex(uint8_t v) { index = v & 0x7F; }
    uint8_t readData();
    void writeData(uint8_t v);
    int64_t offsetSeconds = 0;   // added to host time
private:
    uint8_t index = 0;
    uint8_t ram[128]{};
};

// ---------------------------------------------------------------- 16550 UART
class Serial {
public:
    void reset();
    uint8_t read(int reg);
    void write(int reg, uint8_t v);
    void receive(uint8_t v) { rx.push_back(v); }
    std::function<void(uint8_t)> onTransmit;
    std::deque<uint8_t> rx;
private:
    uint8_t ier = 0, lcr = 0, mcr = 0, scr = 0, dll = 1, dlm = 0;
};

// ---------------------------------------------------------------- VGA (text modes + mode 13h)
class Video {
public:
    void reset();
    void setMode(uint8_t biosMode);
    uint8_t read(uint16_t port, uint64_t vtimeNs);
    void write(uint16_t port, uint8_t v);

    uint8_t mode = 3;
    bool graphics() const { return mode == 0x13; }
    int columns() const { return (mode == 0 || mode == 1) ? 40 : 80; }
    int rows() const { return 25; }
    uint16_t startAddress() const { return uint16_t((crtc[0x0C] << 8) | crtc[0x0D]); }
    uint16_t cursorAddress() const { return uint16_t((crtc[0x0E] << 8) | crtc[0x0F]); }
    bool cursorEnabled() const { return !(crtc[0x0A] & 0x20) && (crtc[0x0A] & 0x1F) <= (crtc[0x0B] & 0x1F); }
    int cursorStart() const { return crtc[0x0A] & 0x1F; }
    int cursorEnd() const { return crtc[0x0B] & 0x1F; }
    bool blinkEnabled() const { return attr[0x10] & 0x08; }

    uint8_t crtc[32]{};
    uint8_t crtcIndex = 0;
    uint8_t dac[256][3]{};   // 6-bit RGB
    uint8_t attr[32]{};
    uint32_t paletteVersion = 0;  // bumped when the DAC changes

private:
    void defaultPalette();
    uint8_t attrIndex = 0;
    bool attrFlip = false;
    uint8_t dacWrite = 0, dacRead = 0, dacComp = 0;
    uint8_t miscOut = 0x67;
    uint8_t seqIndex = 0, gcIndex = 0;
};

// ---------------------------------------------------------------- ATA (IDE) hard disk, PIO only
class Ata {
public:
    void reset();
    void attach(std::vector<uint8_t> image);
    void detach() { present = false; image.clear(); }
    bool attached() const { return present; }
    uint8_t read(uint16_t port);
    void write(uint16_t port, uint8_t v);
    uint16_t readData16();
    void writeData16(uint16_t v);
    void writeControl(uint8_t v);
    uint8_t altStatus() const { return selectedMissing() ? 0 : status; }
    bool takeIrq()
    {
        bool r = irq && !(control & 0x02);
        irq = false;
        return r;
    }

    std::vector<uint8_t> image;
    uint32_t cylinders = 0, heads = 16, sectorsPerTrack = 63;
    uint32_t totalSectors = 0;
    bool dirty = false;

private:
    bool selectedMissing() const { return !present || (drvHead & 0x10); }
    uint32_t currentLba() const;
    void command(uint8_t cmd);
    void loadSector();
    void storeSector();
    void identify();
    void fail(uint8_t err);

    bool present = false;
    uint8_t features = 0, error = 0, secCount = 0, lbaLo = 0, lbaMid = 0, lbaHi = 0;
    uint8_t drvHead = 0xA0, status = 0x50, control = 0;
    uint8_t buf[512]{};
    int bufPos = 0;
    int remaining = 0;     // sectors left in the current transfer
    uint32_t lba = 0;
    bool writing = false;
    bool irq = false;
};

}  // namespace emu86
