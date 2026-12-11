// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Neil Klingensmith
// emu86 - the built-in BIOS: source, listing and map (for source-level debugging).
#pragma once
#include <string>

namespace emu86 {
std::string builtinBiosSource();
std::string builtinBiosListing();
std::string builtinBiosMap();
}  // namespace emu86
