// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Neil Klingensmith
// emu86 - PC peripheral devices.
#include "devices.h"

#include <algorithm>
#include <cstring>
#include <ctime>

namespace emu86 {

// ===================================================================== PIC

void Pic::reset()
{
    irr = isr = 0;
    imr = 0xFF;
    vectorBase = 0x08;
    autoEoi = false;
    initStep = 0;
    readIsr = false;
    initialized = false;
}

void Pic::write(int a0, uint8_t v)
{
    if (a0 == 0) {
        if (v & 0x10) {  // ICW1
            initStep = 2;
            needIcw4 = v & 1;
            single = v & 2;
            imr = 0;
            isr = 0;
            irr = 0;
            readIsr = false;
            return;
        }
        if (v & 0x08) {  // OCW3
            if (v & 0x02) readIsr = v & 0x01;
            return;
        }
        // OCW2
        int cmd = v >> 5;
        if (cmd == 1 || cmd == 5) {  // non-specific EOI (optionally rotate)
            for (int i = 0; i < 8; i++) {
                if (isr & (1 << i)) {
                    isr &= uint8_t(~(1 << i));
                    break;
                }
            }
        } else if (cmd == 3 || cmd == 7) {  // specific EOI
            isr &= uint8_t(~(1 << (v & 7)));
        }
        return;
    }
    switch (initStep) {
    case 2:
        vectorBase = v & 0xF8;
        initStep = single ? (needIcw4 ? 4 : 0) : 3;
        if (initStep == 0) initialized = true;
        return;
    case 3:
        initStep = needIcw4 ? 4 : 0;
        if (initStep == 0) initialized = true;
        return;
    case 4:
        autoEoi = v & 0x02;
        initStep = 0;
        initialized = true;
        return;
    default:
        imr = v;  // OCW1
    }
}

uint8_t Pic::read(int a0) const
{
    if (a0) return imr;
    return readIsr ? isr : irr;
}

int Pic::pending() const
{
    for (int i = 0; i < 8; i++) {
        if (isr & (1 << i)) return -1;  // equal/higher priority already in service
        if ((irr & ~imr) & (1 << i)) return i;
    }
    return -1;
}

uint8_t Pic::acknowledge(int irq)
{
    irr &= uint8_t(~(1 << irq));
    if (!autoEoi) isr |= uint8_t(1 << irq);
    return uint8_t(vectorBase + irq);
}

// ===================================================================== PIT

void Pit::reset()
{
    for (auto &c : ch) c = Channel{};
    gate2 = false;
}

uint16_t Pit::currentCount(const Channel &c) const { return uint16_t(c.count); }

void Pit::write(int port, uint8_t v)
{
    if (port == 3) {
        int sc = v >> 6;
        if (sc == 3) {  // 8254 read-back: support latching counts
            for (int i = 0; i < 3; i++) {
                if ((v & (2 << i)) && !(v & 0x20)) {
                    ch[i].latched = true;
                    ch[i].latch = currentCount(ch[i]);
                    ch[i].readHi = false;
                }
            }
            return;
        }
        Channel &c = ch[sc];
        int rw = (v >> 4) & 3;
        if (rw == 0) {  // counter latch
            if (!c.latched) {
                c.latched = true;
                c.latch = currentCount(c);
                c.readHi = false;
            }
            return;
        }
        c.access = uint8_t(rw);
        c.mode = (v >> 1) & 7;
        if (c.mode > 5) c.mode -= 4;  // 6,7 alias 2,3
        c.writeHi = false;
        c.readHi = false;
        c.latched = false;
        c.running = false;
        c.out = (c.mode != 0);
        return;
    }
    Channel &c = ch[port];
    auto load = [&](uint16_t value) {
        c.reload = value ? value : 0x10000;
        c.count = c.reload;
        c.running = true;
        if (c.mode == 0) c.out = false;
    };
    switch (c.access) {
    case 1: load(v); break;
    case 2: load(uint16_t(v << 8)); break;
    case 3:
        if (!c.writeHi) {
            c.partial = v;
            c.writeHi = true;
            if (c.mode == 0) {
                c.running = false;  // writing the LSB stops counting in mode 0
                c.out = false;
            }
        } else {
            c.writeHi = false;
            load(uint16_t(c.partial | (v << 8)));
        }
        break;
    }
}

uint8_t Pit::read(int port)
{
    if (port == 3) return 0xFF;
    Channel &c = ch[port];
    uint16_t value = c.latched ? c.latch : currentCount(c);
    uint8_t r;
    switch (c.access) {
    case 1: r = uint8_t(value); c.latched = false; break;
    case 2: r = uint8_t(value >> 8); c.latched = false; break;
    default:
        if (!c.readHi) {
            r = uint8_t(value);
            c.readHi = true;
        } else {
            r = uint8_t(value >> 8);
            c.readHi = false;
            c.latched = false;
        }
    }
    return r;
}

bool Pit::advance(uint64_t ticks)
{
    bool irq0 = false;
    for (int i = 0; i < 3; i++) {
        Channel &c = ch[i];
        if (!c.running || ticks == 0) continue;
        if (i == 2 && !gate2) continue;
        if (c.mode == 2 || c.mode == 3) {
            if (ticks >= c.count) {
                uint64_t rem = (ticks - c.count) % c.reload;
                c.count = uint32_t(c.reload - rem);
                if (i == 0) irq0 = true;
            } else {
                c.count -= uint32_t(ticks);
            }
            if (c.mode == 3) c.out = c.count > c.reload / 2;
        } else {  // one-shot modes 0,1,4,5
            if (ticks >= c.count) {
                if (!c.out && i == 0 && c.mode == 0) irq0 = true;
                c.out = true;
                c.count = uint32_t((c.count + 0x10000 - (ticks % 0x10000)) & 0xFFFF);
                if (c.count == 0) c.count = 0x10000;
            } else {
                c.count -= uint32_t(ticks);
            }
        }
    }
    return irq0;
}

uint64_t Pit::ticksUntilIrq() const
{
    const Channel &c = ch[0];
    if (!c.running) return UINT64_MAX;
    if (c.mode == 2 || c.mode == 3) return c.count;
    if (c.mode == 0 && !c.out) return c.count;
    return UINT64_MAX;
}

// ===================================================================== keyboard controller

void Keyboard::reset()
{
    queue.clear();
    data = 0;
    outputFull = false;
    commandByte = 0x45;
    pendingCmd = pendingKbdCmd = 0;
    enabled = true;
    a20 = false;
    resetRequested = false;
}

uint8_t Keyboard::readData()
{
    outputFull = false;
    return data;
}

uint8_t Keyboard::readStatus() const
{
    return uint8_t((outputFull ? 0x01 : 0) | 0x14);  // system flag, keyboard not inhibited
}

bool Keyboard::pump()
{
    if (outputFull || queue.empty()) return false;
    data = queue.front();
    queue.pop_front();
    outputFull = true;
    return enabled && (commandByte & 0x01);
}

void Keyboard::writeCommand(uint8_t v)
{
    switch (v) {
    case 0x20: reply({commandByte}); break;
    case 0x60: case 0xD1: case 0xD2: pendingCmd = v; break;
    case 0xA7: case 0xA8: break;
    case 0xAA: reply({0x55}); break;
    case 0xAB: reply({0x00}); break;
    case 0xAD: enabled = false; break;
    case 0xAE: enabled = true; break;
    case 0xD0: reply({uint8_t(0x01 | (a20 ? 0x02 : 0))}); break;
    case 0xDD: a20 = false; break;
    case 0xDF: a20 = true; break;
    default:
        if (v >= 0xF0 && !(v & 0x01)) resetRequested = true;  // pulse reset line
        break;
    }
}

void Keyboard::writeData(uint8_t v)
{
    if (pendingCmd) {
        uint8_t c = pendingCmd;
        pendingCmd = 0;
        if (c == 0x60) commandByte = v;
        else if (c == 0xD1) {
            a20 = v & 0x02;
            if (!(v & 0x01)) resetRequested = true;
        } else if (c == 0xD2) reply({v});
        return;
    }
    if (pendingKbdCmd) {  // data byte of a keyboard command (LEDs, typematic, scan set)
        pendingKbdCmd = 0;
        reply({0xFA});
        return;
    }
    switch (v) {
    case 0xFF: reply({0xFA, 0xAA}); break;
    case 0xF2: reply({0xFA, 0xAB, 0x83}); break;
    case 0xEE: reply({0xEE}); break;
    case 0xED: case 0xF3: case 0xF0: pendingKbdCmd = v; reply({0xFA}); break;
    default: reply({0xFA}); break;
    }
}

std::vector<uint8_t> asciiToScancodes(const std::string &text)
{
    static const char *lower = "\0\x1b" "1234567890-=\b\tqwertyuiop[]\r\0asdfghjkl;'`\0\\zxcvbnm,./";
    static const char *upper = "\0\x1b" "!@#$%^&*()_+\b\tQWERTYUIOP{}\r\0ASDFGHJKL:\"~\0|ZXCVBNM<>?";
    std::vector<uint8_t> out;
    for (unsigned char ch : text) {
        if (ch == '\n') ch = '\r';
        int code = -1;
        bool shift = false;
        if (ch == ' ') code = 0x39;
        for (int i = 1; i < 0x36 && code < 0; i++) {
            if (lower[i] == char(ch) && ch) code = i;
            else if (upper[i] == char(ch) && ch) { code = i; shift = true; }
        }
        if (code < 0) continue;
        if (shift) out.push_back(0x2A);
        out.push_back(uint8_t(code));
        out.push_back(uint8_t(code | 0x80));
        if (shift) out.push_back(0xAA);
    }
    return out;
}

// ===================================================================== CMOS / RTC

void Cmos::reset()
{
    std::memset(ram, 0, sizeof ram);
    index = 0;
    ram[0x0A] = 0x26;
    ram[0x0B] = 0x02;  // 24 hour, BCD
    ram[0x0D] = 0x80;  // RTC battery OK
    ram[0x10] = 0x00;  // no floppies
    ram[0x14] = 0x21;  // equipment: VGA/80 col, no FPU... (bits per IBM AT)
    ram[0x15] = 0x80;  // base memory 640K (0x0280)
    ram[0x16] = 0x02;
}

static uint8_t toBcd(int v) { return uint8_t(((v / 10) << 4) | (v % 10)); }

uint8_t Cmos::readData()
{
    if (index <= 0x09 || index == 0x32) {
        std::time_t t = std::time(nullptr) + offsetSeconds;
        std::tm tm{};
        localtime_r(&t, &tm);
        switch (index) {
        case 0x00: return toBcd(tm.tm_sec);
        case 0x02: return toBcd(tm.tm_min);
        case 0x04: return toBcd(tm.tm_hour);
        case 0x06: return toBcd(tm.tm_wday + 1);
        case 0x07: return toBcd(tm.tm_mday);
        case 0x08: return toBcd(tm.tm_mon + 1);
        case 0x09: return toBcd(tm.tm_year % 100);
        case 0x32: return toBcd(19 + tm.tm_year / 100);
        default: return ram[index];  // alarm registers
        }
    }
    if (index == 0x0C) {
        uint8_t v = ram[0x0C];
        ram[0x0C] = 0;
        return v;
    }
    return ram[index];
}

void Cmos::writeData(uint8_t v)
{
    if (index == 0x0C || index == 0x0D) return;
    ram[index] = v;
}

// ===================================================================== 16550 UART

void Serial::reset()
{
    ier = lcr = mcr = scr = 0;
    dll = 1;
    dlm = 0;
    rx.clear();
}

uint8_t Serial::read(int r)
{
    bool dlab = lcr & 0x80;
    switch (r) {
    case 0:
        if (dlab) return dll;
        if (!rx.empty()) {
            uint8_t v = rx.front();
            rx.pop_front();
            return v;
        }
        return 0;
    case 1: return dlab ? dlm : ier;
    case 2: return 0x01;  // no interrupt pending (FIFO not enabled)
    case 3: return lcr;
    case 4: return mcr;
    case 5: return uint8_t(0x60 | (rx.empty() ? 0 : 1));
    case 6: return 0xB0;
    case 7: return scr;
    }
    return 0xFF;
}

void Serial::write(int r, uint8_t v)
{
    bool dlab = lcr & 0x80;
    switch (r) {
    case 0:
        if (dlab) dll = v;
        else if (mcr & 0x10) rx.push_back(v);  // loopback mode
        else if (onTransmit) onTransmit(v);
        break;
    case 1: if (dlab) dlm = v; else ier = v & 0x0F; break;
    case 3: lcr = v; break;
    case 4: mcr = v & 0x1F; break;
    case 7: scr = v; break;
    }
}

// ===================================================================== VGA

void Video::defaultPalette()
{
    static const uint8_t cga[16][3] = {
        {0, 0, 0}, {0, 0, 42}, {0, 42, 0}, {0, 42, 42}, {42, 0, 0}, {42, 0, 42}, {42, 21, 0}, {42, 42, 42},
        {21, 21, 21}, {21, 21, 63}, {21, 63, 21}, {21, 63, 63}, {63, 21, 21}, {63, 21, 63}, {63, 63, 21}, {63, 63, 63}};
    for (int i = 0; i < 16; i++) std::memcpy(dac[i], cga[i], 3);
    static const uint8_t gray[16] = {0, 5, 8, 11, 14, 17, 20, 24, 28, 32, 36, 40, 45, 50, 56, 63};
    for (int i = 0; i < 16; i++) dac[16 + i][0] = dac[16 + i][1] = dac[16 + i][2] = gray[i];
    // 9 blocks of 24 hues: three intensities x three saturations
    static const uint8_t levels[9][5] = {
        {0, 16, 31, 47, 63}, {31, 39, 47, 55, 63}, {45, 49, 54, 58, 63},
        {0, 7, 14, 21, 28}, {14, 17, 21, 24, 28}, {20, 22, 24, 26, 28},
        {0, 4, 8, 12, 16}, {8, 10, 12, 14, 16}, {11, 12, 13, 15, 16}};
    int idx = 32;
    for (auto &lv : levels) {
        // walk the hue circle: blue -> magenta -> red -> yellow -> green -> cyan -> blue
        int r = 0, g = 0, b = 4;
        const int steps[6][3] = {{1, 0, 0}, {0, 0, -1}, {0, 1, 0}, {-1, 0, 0}, {0, 0, 1}, {0, -1, 0}};
        for (int s = 0; s < 6; s++) {
            for (int k = 0; k < 4; k++) {
                dac[idx][0] = lv[r];
                dac[idx][1] = lv[g];
                dac[idx][2] = lv[b];
                idx++;
                r += steps[s][0];
                g += steps[s][1];
                b += steps[s][2];
            }
        }
    }
    for (; idx < 256; idx++) dac[idx][0] = dac[idx][1] = dac[idx][2] = 0;
    paletteVersion++;
}

void Video::reset()
{
    std::memset(crtc, 0, sizeof crtc);
    std::memset(attr, 0, sizeof attr);
    for (int i = 0; i < 16; i++) attr[i] = uint8_t(i);
    attr[0x10] = 0x0C;  // blink enabled, line graphics
    crtcIndex = 0;
    attrFlip = false;
    dacWrite = dacRead = dacComp = 0;
    setMode(3);
}

void Video::setMode(uint8_t m)
{
    mode = m;
    crtc[0x0A] = 0x0D;
    crtc[0x0B] = 0x0E;
    crtc[0x0C] = crtc[0x0D] = crtc[0x0E] = crtc[0x0F] = 0;
    if (m == 0x13) crtc[0x0A] = 0x20;
    defaultPalette();
}

uint8_t Video::read(uint16_t port, uint64_t vtimeNs)
{
    switch (port) {
    case 0x3B5: case 0x3D5: return crtc[crtcIndex & 0x1F];
    case 0x3B4: case 0x3D4: return crtcIndex;
    case 0x3BA:
    case 0x3DA: {
        attrFlip = false;
        const uint64_t frame = 1000000000ull / 70;
        uint64_t pos = vtimeNs % frame;
        uint8_t v = 0;
        if (pos < frame / 20) v |= 0x09;             // vertical retrace (display disabled)
        else if ((vtimeNs / 4000) & 1) v |= 0x01;  // horizontal blanking toggles
        return v;
    }
    case 0x3C0: return attrIndex;
    case 0x3C1: return attr[attrIndex & 0x1F];
    case 0x3C7: return 0x00;
    case 0x3C8: return dacWrite;
    case 0x3C9: {
        uint8_t v = dac[dacRead][dacComp];
        if (++dacComp == 3) { dacComp = 0; dacRead++; }
        return v;
    }
    case 0x3CC: return miscOut;
    case 0x3C4: return seqIndex;
    case 0x3CE: return gcIndex;
    }
    return 0xFF;
}

void Video::write(uint16_t port, uint8_t v)
{
    switch (port) {
    case 0x3B4: case 0x3D4: crtcIndex = v; break;
    case 0x3B5: case 0x3D5: if (crtcIndex < 32) crtc[crtcIndex] = v; break;
    case 0x3C0:
        if (!attrFlip) attrIndex = v & 0x3F;
        else attr[attrIndex & 0x1F] = v;
        attrFlip = !attrFlip;
        break;
    case 0x3C2: miscOut = v; break;
    case 0x3C4: seqIndex = v; break;
    case 0x3CE: gcIndex = v; break;
    case 0x3C7: dacRead = v; dacComp = 0; break;
    case 0x3C8: dacWrite = v; dacComp = 0; break;
    case 0x3C9:
        dac[dacWrite][dacComp] = v & 0x3F;
        if (++dacComp == 3) { dacComp = 0; dacWrite++; }
        paletteVersion++;
        break;
    }
}

// ===================================================================== ATA

void Ata::reset()
{
    features = error = 0;
    secCount = 1;
    lbaLo = 1;
    lbaMid = lbaHi = 0;
    drvHead = 0xA0;
    status = 0x50;  // DRDY | DSC
    control = 0;
    bufPos = 0;
    remaining = 0;
    writing = false;
    irq = false;
}

void Ata::attach(std::vector<uint8_t> img)
{
    image = std::move(img);
    present = true;
    dirty = false;
    uint32_t sectors = uint32_t((image.size() + 511) / 512);
    heads = 16;
    sectorsPerTrack = 63;
    uint32_t perCyl = heads * sectorsPerTrack;
    cylinders = std::max<uint32_t>(1, (sectors + perCyl - 1) / perCyl);
    if (cylinders > 1024) cylinders = 1024;
    totalSectors = std::max<uint32_t>(cylinders * perCyl, sectors);
}

uint32_t Ata::currentLba() const
{
    if (drvHead & 0x40)
        return uint32_t(lbaLo | (lbaMid << 8) | (lbaHi << 16) | ((drvHead & 0x0F) << 24));
    uint32_t cyl = uint32_t(lbaMid | (lbaHi << 8));
    uint32_t head = drvHead & 0x0F;
    uint32_t sec = lbaLo;
    if (sec == 0) return UINT32_MAX;
    return (cyl * heads + head) * sectorsPerTrack + (sec - 1);
}

void Ata::fail(uint8_t err)
{
    error = err;
    status = 0x51;  // DRDY | DSC | ERR
    remaining = 0;
    irq = true;
}

void Ata::loadSector()
{
    uint64_t off = uint64_t(lba) * 512;
    std::memset(buf, 0, sizeof buf);
    if (off < image.size())
        std::memcpy(buf, image.data() + off, std::min<size_t>(512, image.size() - off));
    bufPos = 0;
    status = 0x58;  // DRDY | DSC | DRQ
    irq = true;
}

void Ata::storeSector()
{
    uint64_t off = uint64_t(lba) * 512;
    if (image.size() < off + 512) image.resize(off + 512, 0);
    std::memcpy(image.data() + off, buf, 512);
    dirty = true;
}

static void ataString(uint16_t *words, int first, int count, const char *s)
{
    char tmp[64];
    std::memset(tmp, ' ', sizeof tmp);
    std::memcpy(tmp, s, std::min<size_t>(std::strlen(s), size_t(count * 2)));
    for (int i = 0; i < count; i++)
        words[first + i] = uint16_t((uint8_t(tmp[2 * i]) << 8) | uint8_t(tmp[2 * i + 1]));
}

void Ata::identify()
{
    uint16_t w[256]{};
    w[0] = 0x0040;
    w[1] = uint16_t(cylinders);
    w[3] = uint16_t(heads);
    w[6] = uint16_t(sectorsPerTrack);
    ataString(w, 10, 10, "EMU86-0001");
    ataString(w, 23, 4, "1.0");
    ataString(w, 27, 20, "EMU86 VIRTUAL HARDDISK");
    w[47] = 0x8001;
    w[49] = 0x0200;  // LBA supported
    w[53] = 0x0001;
    w[54] = uint16_t(cylinders);
    w[55] = uint16_t(heads);
    w[56] = uint16_t(sectorsPerTrack);
    uint32_t chs = cylinders * heads * sectorsPerTrack;
    w[57] = uint16_t(chs);
    w[58] = uint16_t(chs >> 16);
    w[60] = uint16_t(totalSectors);
    w[61] = uint16_t(totalSectors >> 16);
    w[80] = 0x007E;
    for (int i = 0; i < 256; i++) {
        buf[2 * i] = uint8_t(w[i]);
        buf[2 * i + 1] = uint8_t(w[i] >> 8);
    }
    bufPos = 0;
    remaining = 1;
    writing = false;
    status = 0x58;
    irq = true;
}

void Ata::command(uint8_t cmd)
{
    if (selectedMissing()) return;
    error = 0;
    switch (cmd) {
    case 0x20: case 0x21:  // READ SECTORS
    case 0x30: case 0x31: {  // WRITE SECTORS
        lba = currentLba();
        remaining = secCount ? secCount : 256;
        if (lba == UINT32_MAX || uint64_t(lba) + remaining > totalSectors) {
            fail(0x10);  // IDNF
            return;
        }
        writing = cmd >= 0x30;
        if (writing) {
            bufPos = 0;
            status = 0x58;  // ready for data, no interrupt for the first sector
        } else {
            loadSector();
        }
        break;
    }
    case 0xEC: identify(); break;
    case 0x91: case 0x10: case 0x70: case 0xE7: case 0xEA: case 0x40: case 0x41: case 0xEF: case 0xC6:
        status = 0x50;  // accept and ignore
        irq = true;
        break;
    default:
        fail(0x04);  // ABRT
    }
}

uint16_t Ata::readData16()
{
    if (selectedMissing() || !(status & 0x08) || writing) return 0xFFFF;
    uint16_t v = uint16_t(buf[bufPos] | (buf[bufPos + 1] << 8));
    bufPos += 2;
    if (bufPos >= 512) {
        if (--remaining > 0) {
            lba++;
            loadSector();
        } else {
            status = 0x50;
        }
    }
    return v;
}

void Ata::writeData16(uint16_t v)
{
    if (selectedMissing() || !(status & 0x08) || !writing) return;
    buf[bufPos] = uint8_t(v);
    buf[bufPos + 1] = uint8_t(v >> 8);
    bufPos += 2;
    if (bufPos >= 512) {
        storeSector();
        irq = true;
        if (--remaining > 0) {
            lba++;
            bufPos = 0;
            status = 0x58;
        } else {
            status = 0x50;
            writing = false;
        }
    }
}

uint8_t Ata::read(uint16_t port)
{
    if (selectedMissing() && (port & 7) == 7) return 0x00;
    switch (port & 7) {
    case 0: return uint8_t(readData16());
    case 1: return error;
    case 2: return secCount;
    case 3: return lbaLo;
    case 4: return lbaMid;
    case 5: return lbaHi;
    case 6: return drvHead;
    case 7: irq = false; return status;
    }
    return 0xFF;
}

void Ata::write(uint16_t port, uint8_t v)
{
    switch (port & 7) {
    case 0: writeData16(v); break;
    case 1: features = v; break;
    case 2: secCount = v; break;
    case 3: lbaLo = v; break;
    case 4: lbaMid = v; break;
    case 5: lbaHi = v; break;
    case 6: drvHead = v | 0xA0; break;
    case 7: command(v); break;
    }
}

void Ata::writeControl(uint8_t v)
{
    if ((v & 0x04) && !(control & 0x04)) {  // SRST
        status = 0x50;
        error = 0x01;
        remaining = 0;
        writing = false;
    }
    control = v;
}

}  // namespace emu86
