// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Neil Klingensmith
// Reads lines of hex bytes from stdin, prints "<len> <text>" for the first
// instruction of each line (used to cross-check against ndisasm).
#include <cstdio>
#include <iostream>
#include <string>
#include <vector>

#include "disasm.h"

int main()
{
    std::string line;
    while (std::getline(std::cin, line)) {
        std::vector<uint8_t> b;
        for (size_t i = 0; i + 1 < line.size(); i += 2) b.push_back(uint8_t(std::stoul(line.substr(i, 2), nullptr, 16)));
        auto ins = emu86::disassemble([&](uint16_t o) { return o < b.size() ? b[o] : uint8_t(0); }, 0);
        std::printf("%d %s\n", ins.length, ins.text.c_str());
    }
}
