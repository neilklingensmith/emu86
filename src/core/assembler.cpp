// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Neil Klingensmith
// emu86 - NASM driver.
#include "assembler.h"

#include <fcntl.h>
#include <spawn.h>
#include <sys/wait.h>
#include <unistd.h>

#include <cstdio>
#include <fstream>
#include <regex>
#include <sstream>

#include "biosdata.h"

extern char **environ;

namespace emu86 {

bool readFile(const std::string &path, std::string &out)
{
    std::ifstream f(path, std::ios::binary);
    if (!f) return false;
    std::ostringstream ss;
    ss << f.rdbuf();
    out = ss.str();
    return true;
}

std::vector<std::string> splitLines(const std::string &text)
{
    std::vector<std::string> lines;
    std::string cur;
    for (char c : text) {
        if (c == '\n') {
            if (!cur.empty() && cur.back() == '\r') cur.pop_back();
            lines.push_back(cur);
            cur.clear();
        } else {
            cur += c;
        }
    }
    if (!cur.empty()) lines.push_back(cur);
    return lines;
}

ProgramKind detectProgramKind(const std::string &source)
{
    static const std::regex orgRe(R"(^\s*\[?\s*org\s+(0x7c00|7c00h|07c00h|31744)\b)",
                                  std::regex::icase | std::regex::multiline);
    static const std::regex sigRe(R"((0xaa55|0aa55h|55h\s*,\s*0aah|0x55\s*,\s*0xaa))", std::regex::icase);
    if (std::regex_search(source, orgRe)) return ProgramKind::Boot;
    if (std::regex_search(source, sigRe)) return ProgramKind::Boot;
    return ProgramKind::Com;
}

std::vector<AsmMessage> parseNasmMessages(const std::string &output)
{
    std::vector<AsmMessage> msgs;
    static const std::regex re(R"(^(.*?):(\d+): (error|warning|fatal)\s*:?\s*(.*)$)");
    static const std::regex re2(R"(^nasm: (error|fatal|warning):\s*(.*)$)");
    for (auto &line : splitLines(output)) {
        std::smatch m;
        if (std::regex_match(line, m, re)) {
            AsmMessage a;
            a.file = m[1].str();
            a.line = std::stoi(m[2].str());
            a.error = m[3].str() != "warning";
            a.text = m[4].str();
            msgs.push_back(a);
        } else if (std::regex_match(line, m, re2)) {
            AsmMessage a;
            a.error = m[1].str() != "warning";
            a.text = m[2].str();
            msgs.push_back(a);
        }
    }
    return msgs;
}

static std::string baseName(const std::string &path)
{
    size_t s = path.find_last_of('/');
    std::string b = s == std::string::npos ? path : path.substr(s + 1);
    size_t d = b.find_last_of('.');
    return d == std::string::npos ? b : b.substr(0, d);
}

static std::string dirName(const std::string &path)
{
    size_t s = path.find_last_of('/');
    return s == std::string::npos ? "." : path.substr(0, s);
}

AsmResult assembleFile(const std::string &asmPath, const std::string &outDir, const std::string &nasm)
{
    AsmResult r;
    std::string base = outDir + "/" + baseName(asmPath);
    r.binPath = base + ".bin";
    r.lstPath = base + ".lst";
    r.mapPath = base + ".map";
    std::remove(r.binPath.c_str());
    std::string mapDirective = "[map all " + r.mapPath + "]";
    std::string include = dirName(asmPath) + "/";
    std::vector<std::string> args = {nasm, "-f", "bin", "-I", include, "--before", mapDirective,
                                     "-l", r.lstPath, "-o", r.binPath, asmPath};
    std::vector<char *> argv;
    for (auto &a : args) argv.push_back(a.data());
    argv.push_back(nullptr);

    std::string logPath = base + ".log";
    posix_spawn_file_actions_t fa;
    posix_spawn_file_actions_init(&fa);
    posix_spawn_file_actions_addopen(&fa, 1, logPath.c_str(), O_WRONLY | O_CREAT | O_TRUNC, 0644);
    posix_spawn_file_actions_adddup2(&fa, 1, 2);
    pid_t pid;
    int rc = posix_spawnp(&pid, nasm.c_str(), &fa, nullptr, argv.data(), environ);
    posix_spawn_file_actions_destroy(&fa);
    if (rc != 0) {
        r.output = "could not run '" + nasm + "' (is NASM installed?)";
        r.messages.push_back(AsmMessage{"", 0, true, r.output});
        return r;
    }
    int status = 0;
    waitpid(pid, &status, 0);
    readFile(logPath, r.output);
    std::remove(logPath.c_str());
    r.messages = parseNasmMessages(r.output);
    r.ok = WIFEXITED(status) && WEXITSTATUS(status) == 0 && access(r.binPath.c_str(), R_OK) == 0;
    return r;
}

bool loadProgram(Program &p, ProgramKind kind, const std::string &binPath, const std::string &sourcePath,
                 const std::string &lstPath, const std::string &mapPath, std::string *error)
{
    std::string bin;
    if (!readFile(binPath, bin)) {
        if (error) *error = "cannot read " + binPath;
        return false;
    }
    p.kind = kind;
    p.binary.assign(bin.begin(), bin.end());
    p.sourcePath = sourcePath;
    p.hasSource = false;
    if (!sourcePath.empty() && !lstPath.empty()) {
        std::string src, lst, map;
        if (readFile(sourcePath, src) && readFile(lstPath, lst)) {
            readFile(mapPath, map);
            p.hasSource = p.module.load(sourcePath, splitLines(src), lst, map, p.loadBase());
        }
    }
    return true;
}

void installProgram(Machine &m, const Program &p, const std::vector<uint8_t> &extraDisk)
{
    m.clearProgram();
    if (p.kind == ProgramKind::Com) {
        m.setComProgram(p.binary);
        if (!extraDisk.empty()) m.setDiskImage(extraDisk);
    } else {
        m.setDiskImage(p.binary);
    }
    m.powerOn();
}

SourceModule biosModule()
{
    SourceModule mod;
    mod.load("bios.asm", splitLines(builtinBiosSource()), builtinBiosListing(), builtinBiosMap(),
             Machine::kRomBase);
    return mod;
}

}  // namespace emu86
