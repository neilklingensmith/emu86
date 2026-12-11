// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Neil Klingensmith
// emu86 - NASM listing/map parser.
#include "sourcemap.h"

#include <algorithm>
#include <cctype>
#include <regex>
#include <sstream>

namespace emu86 {

namespace {

std::string trim(const std::string &s)
{
    size_t a = s.find_first_not_of(" \t\r\n");
    if (a == std::string::npos) return "";
    size_t b = s.find_last_not_of(" \t\r\n");
    return s.substr(a, b - a + 1);
}

// Strip a trailing comment (outside of quotes).
std::string stripComment(const std::string &s)
{
    char q = 0;
    for (size_t i = 0; i < s.size(); i++) {
        char c = s[i];
        if (q) {
            if (c == q) q = 0;
        } else if (c == '\'' || c == '"' || c == '`') {
            q = c;
        } else if (c == ';') {
            return s.substr(0, i);
        }
    }
    return s;
}

struct SectionInfo {
    uint32_t start;  // "Start" (real address)
};

// Parse "-- Sections (summary)" and "-- Symbols" from a NASM map file.
void parseMap(const std::string &text, uint32_t &origin, std::map<std::string, SectionInfo> &sections,
              std::vector<std::pair<std::string, std::pair<uint32_t, std::string>>> &syms)
{
    std::istringstream in(text);
    std::string line;
    enum { None, Origin, Summary, Symbols } state = None;
    std::string curSection;
    while (std::getline(in, line)) {
        if (line.rfind("-- Program origin", 0) == 0) { state = Origin; continue; }
        if (line.rfind("-- Sections (summary)", 0) == 0) { state = Summary; continue; }
        if (line.rfind("-- Sections (detailed)", 0) == 0) { state = None; continue; }
        if (line.rfind("-- Symbols", 0) == 0) { state = Symbols; continue; }
        if (line.rfind("---- Section ", 0) == 0) {
            std::istringstream ls(line.substr(13));
            ls >> curSection;
            continue;
        }
        std::string t = trim(line);
        if (t.empty()) continue;
        std::istringstream ls(t);
        switch (state) {
        case Origin:
            origin = uint32_t(std::stoul(t, nullptr, 16));
            state = None;
            break;
        case Summary: {
            std::string vstart, start, stop, length, cls, name;
            if (!(ls >> vstart >> start >> stop >> length >> cls >> name)) break;
            if (vstart == "Vstart") break;
            try {
                sections[name] = SectionInfo{uint32_t(std::stoul(start, nullptr, 16))};
            } catch (...) {
            }
            break;
        }
        case Symbols: {
            std::string real, virt, name;
            if (!(ls >> real >> virt >> name)) break;
            if (real == "Real") break;
            try {
                syms.push_back({name, {uint32_t(std::stoul(real, nullptr, 16)), curSection}});
            } catch (...) {
            }
            break;
        }
        default: break;
        }
    }
}

// Number of bytes described by the listing data column, e.g. "B409",
// "BA[0000]", "00<rep 1EEh>", "<res 10h>", "<bin 200h>".
uint32_t dataLength(const std::string &data, bool *isRes)
{
    *isRes = false;
    static const std::regex special(R"(<(rep|res|bin|incbin)\s+([0-9A-Fa-f]+)h?>)");
    std::smatch m;
    if (std::regex_search(data, m, special)) {
        uint32_t n = uint32_t(std::stoul(m[2].str(), nullptr, 16));
        std::string kind = m[1].str();
        if (kind == "res") {
            *isRes = true;
            return n;
        }
        if (kind == "rep") {
            std::string before = data.substr(0, size_t(m.position(0)));
            uint32_t unit = 0;
            for (char c : before)
                if (std::isxdigit(uint8_t(c))) unit++;
            return (unit / 2) * n;
        }
        return n;
    }
    uint32_t digits = 0;
    for (char c : data)
        if (std::isxdigit(uint8_t(c))) digits++;
    return digits / 2;
}

}  // namespace

bool SourceModule::load(const std::string &modName, const std::vector<std::string> &sourceLines,
                        const std::string &listing, const std::string &mapFile, uint32_t base,
                        std::string *error)
{
    name = modName;
    lines = sourceLines;
    loadBase = base;
    origin = 0;
    ranges.clear();
    lineAddress.clear();
    symbols.clear();

    std::map<std::string, SectionInfo> sections;
    std::vector<std::pair<std::string, std::pair<uint32_t, std::string>>> syms;
    if (!mapFile.empty()) parseMap(mapFile, origin, sections, syms);

    auto sectionBase = [&](const std::string &sec) -> int64_t {
        auto it = sections.find(sec);
        if (it != sections.end()) return int64_t(it->second.start) - origin;
        if (sections.empty() && (sec == ".text" || sec.empty())) return 0;
        return -1;  // unknown section (e.g. absolute / struc)
    };

    static const std::regex lineRe(R"(^\s*(\d+)\s+([0-9A-Fa-f]{8})?\s?(\S*)\s*(<\d+>)?)");
    static const std::regex sectionRe(R"(^\s*\[?\s*(section|segment)\s+([^\s\]]+))", std::regex::icase);
    static const std::regex absRe(R"(^\s*\[?\s*(absolute|struc|istruc)\b)", std::regex::icase);
    static const std::regex endStrucRe(R"(^\s*(endstruc|iend)\b)", std::regex::icase);

    std::string curSection = ".text";
    bool inAbsolute = false;
    int lastTopLine = -1;
    std::istringstream in(listing);
    std::string row;
    int parsed = 0;
    while (std::getline(in, row)) {
        std::smatch m;
        if (!std::regex_search(row, m, lineRe)) continue;
        int lineNo = std::stoi(m[1].str());
        bool nested = m[4].matched;
        if (!nested) {
            lastTopLine = lineNo;
            // examine the original source line for section changes
            if (lineNo >= 1 && size_t(lineNo) <= lines.size()) {
                std::string src = stripComment(lines[size_t(lineNo) - 1]);
                std::smatch sm;
                if (std::regex_search(src, sm, sectionRe)) {
                    curSection = sm[2].str();
                    inAbsolute = false;
                } else if (std::regex_search(src, sm, absRe)) {
                    inAbsolute = true;
                } else if (std::regex_search(src, sm, endStrucRe)) {
                    inAbsolute = false;
                }
            }
        }
        if (!m[2].matched) continue;
        if (inAbsolute) continue;
        std::string data = m[3].str();
        bool isRes = false;
        uint32_t len = dataLength(data, &isRes);
        if (len == 0) continue;
        int64_t secBase = sectionBase(curSection);
        if (secBase < 0) continue;
        uint32_t off = uint32_t(std::stoul(m[2].str(), nullptr, 16));
        uint32_t addr = uint32_t(loadBase + secBase + off);
        int line = nested ? lastTopLine : lineNo;
        if (line < 1) continue;
        if (isRes) continue;  // reserved space has no code
        ranges[addr] = Range{addr + len, line};
        if (!lineAddress.count(line)) lineAddress[line] = addr;
        lowAddress = std::min(lowAddress, addr);
        highAddress = std::max(highAddress, addr + len);
        parsed++;
    }

    for (auto &s : syms) {
        uint32_t lin = uint32_t(loadBase + s.second.first - origin);
        symbols.push_back(Symbol{s.first, lin, s.second.second});
    }
    std::sort(symbols.begin(), symbols.end(),
              [](const Symbol &a, const Symbol &b) { return a.linear < b.linear; });

    if (parsed == 0 && error) *error = "listing contained no code";
    return parsed > 0;
}

int SourceModule::lineAt(uint32_t linear) const
{
    auto it = ranges.upper_bound(linear);
    if (it == ranges.begin()) return -1;
    --it;
    if (linear < it->second.end) return it->second.line;
    return -1;
}

uint32_t SourceModule::addressOfLine(int line) const
{
    auto it = lineAddress.find(line);
    return it == lineAddress.end() ? UINT32_MAX : it->second;
}

int SourceModule::nearestLineWithCode(int line) const
{
    auto it = lineAddress.lower_bound(line);
    return it == lineAddress.end() ? -1 : it->first;
}

int SourceMap::locate(uint32_t linear, int *module, int *line) const
{
    for (size_t i = 0; i < modules.size(); i++) {
        int l = modules[i].lineAt(linear);
        if (l >= 0) {
            if (module) *module = int(i);
            if (line) *line = l;
            return int(i << 24) | l;
        }
    }
    return -1;
}

const Symbol *SourceMap::symbolAt(uint32_t linear) const
{
    for (auto &m : modules)
        for (auto &s : m.symbols)
            if (s.linear == linear) return &s;
    return nullptr;
}

}  // namespace emu86
