#pragma once
// Locating native kits (Std.SDL, Std.Python, ...) and the novac source tree they are built from.
#include <filesystem>
#include <string>
#include <vector>

namespace novac::kits {

namespace fs = std::filesystem;

fs::path selfExePath();                 // absolute path of the running novac executable ("" if unknown)
fs::path selfExeDir();
fs::path userKitDir();                  // ~/.novac/kits  (%USERPROFILE%\.novac\kits on Windows)
std::string binaryName();               // "main.so" / "main.dll"

// Directories that may hold "<kit>/main.so" or "<kit>/out/main.so", in priority order.
std::vector<fs::path> searchDirs();

// Absolute path of a built kit, or "" when none of the search dirs has it.
std::string resolve(const std::string &kit);

// Root of a novac source checkout (has kits/ and src/vm/vm.h), or "" if none can be found.
fs::path findSourceRoot();

// Kits that ship with novac and what they are called under Std ("sdl" -> "SDL"; "" if not a stock kit).
const std::vector<std::string> &stockKits();
std::string stdName(const std::string &kit);
std::string kitForStdName(const std::string &stdMember);

} // namespace novac::kits
