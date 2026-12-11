// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Neil Klingensmith
// emu86 - maps emulated addresses to NASM source lines using the listing
// (-l) and map ([map all]) files produced by NASM.
#pragma once

#include <cstdint>
#include <map>
#include <string>
#include <vector>

namespace emu86 {

struct Symbol {
    std::string name;
    uint32_t linear;
    std::string section;
};

class SourceModule {
public:
    // listing: contents of the .lst file; mapFile: contents of the [map all] file
    // (may be empty); loadBase: linear address where file offset 0 is loaded.
    bool load(const std::string &name, const std::vector<std::string> &sourceLines,
              const std::string &listing, const std::string &mapFile, uint32_t loadBase,
              std::string *error = nullptr);

    int lineAt(uint32_t linear) const;            // 1-based line or -1
    uint32_t addressOfLine(int line) const;       // first address, or UINT32_MAX
    int nearestLineWithCode(int line) const;      // the line itself or the next one with code
    bool contains(uint32_t linear) const { return lineAt(linear) >= 0; }

    std::string name;
    std::vector<std::string> lines;     // source text (index 0 = line 1)
    std::vector<Symbol> symbols;
    uint32_t loadBase = 0;
    uint32_t origin = 0;
    uint32_t lowAddress = UINT32_MAX, highAddress = 0;

private:
    struct Range {
        uint32_t end;  // exclusive
        int line;
    };
    std::map<uint32_t, Range> ranges;           // start -> range
    std::map<int, uint32_t> lineAddress;        // line -> first address
};

// A set of modules (the user's program, the BIOS...).
class SourceMap {
public:
    void clear() { modules.clear(); }
    void add(SourceModule m) { modules.push_back(std::move(m)); }
    // Returns a location id (module << 24 | line) or -1.
    int locate(uint32_t linear, int *module = nullptr, int *line = nullptr) const;
    const Symbol *symbolAt(uint32_t linear) const;
    std::vector<SourceModule> modules;
};

}  // namespace emu86
