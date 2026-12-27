// novac init kits [--all] [--local] [--list] [--remove] [--verbose] <kit...>
// Compiles the native kits in kits/<name>/ and installs them where Std.SDL / Std.Python / includeKit can find them.
#include "cli.h"
#include "../runtime/kitpath.h"
#include <algorithm>
#include <cstdio>
#include <cstdlib>
#include <fstream>
#include <iostream>
#include <sstream>

namespace novac::cli {

namespace fs = std::filesystem;
namespace K  = novac::kits;

#ifdef _WIN32
#define NV_POPEN  _popen
#define NV_PCLOSE _pclose
static const char *kNull = "NUL";
#else
#define NV_POPEN  popen
#define NV_PCLOSE pclose
static const char *kNull = "/dev/null";
#endif

static std::string q(const std::string &s) {   // shell-quote
#ifdef _WIN32
    return "\"" + s + "\"";
#else
    std::string r = "'";
    for (char c : s) { if (c == '\'') r += "'\\''"; else r += c; }
    return r + "'";
#endif
}

static int runCapture(const std::string &cmd, std::string &out) {
    out.clear();
#ifdef _WIN32
    std::string full = "\"" + cmd + " 2>&1\"";
#else
    std::string full = cmd + " 2>&1";
#endif
    FILE *p = NV_POPEN(full.c_str(), "r");
    if (!p) return -1;
    char buf[4096];
    size_t n;
    while ((n = fread(buf, 1, sizeof(buf), p)) > 0) out.append(buf, n);
    return NV_PCLOSE(p);
}

static bool toolWorks(const std::string &cmd) {
    std::string o;
    return runCapture(cmd + " --version > " + kNull, o) == 0 || runCapture(cmd + " --version", o) == 0;
}

static std::string trim(std::string s) {
    while (!s.empty() && (s.back() == '\n' || s.back() == '\r' || s.back() == ' ')) s.pop_back();
    size_t i = 0;
    while (i < s.size() && (s[i] == ' ' || s[i] == '\n')) i++;
    return s.substr(i);
}

static std::string findCompiler() {
    if (const char *e = std::getenv("CXX")) if (*e) return e;
    for (const char *c : {"c++", "g++", "clang++"})
        if (toolWorks(c)) return c;
    return "";
}

struct Deps { std::string cflags, libs; std::string error; };

static bool tryCmd(const std::string &cmd, std::string &out) {
    return runCapture(cmd, out) == 0;
}

// sdl2-config / pkg-config on Windows add flags for building an *executable* (-Dmain=SDL_main, -lmingw32, -lSDL2main,
// -mwindows). They are wrong for a DLL kit, so drop them.
static std::string stripExeFlags(const std::string &flags) {
    std::istringstream in(flags);
    std::string tok, out;
    while (in >> tok) {
        if (tok == "-Dmain=SDL_main" || tok == "-lmingw32" || tok == "-lSDL2main" || tok == "-mwindows") continue;
        out += (out.empty() ? "" : " ") + tok;
    }
    return out;
}

static Deps sdlDeps() {
    Deps d;
    std::string o1, o2;
    if (const char *inc = std::getenv("NOVAC_SDL2_INCLUDE")) {
        const char *lib = std::getenv("NOVAC_SDL2_LIB");
        d.cflags = "-I" + q(inc);
        if (lib) d.libs = q(lib);    // full path to the library file, or "-L.. -lSDL2" via NOVAC_SDL2_LIBS
        if (const char *l = std::getenv("NOVAC_SDL2_LIBS")) d.libs = l;
        if (d.libs.empty()) d.libs = "-lSDL2";
        return d;
    }
    if (tryCmd("pkg-config --cflags sdl2", o1) && tryCmd("pkg-config --libs sdl2", o2)) {
        d.cflags = stripExeFlags(trim(o1)); d.libs = stripExeFlags(trim(o2)); return d;
    }
    if (tryCmd("sdl2-config --cflags", o1) && tryCmd("sdl2-config --libs", o2)) {
        d.cflags = stripExeFlags(trim(o1)); d.libs = stripExeFlags(trim(o2)); return d;
    }
#ifdef __APPLE__
    for (const char *prefix : {"/opt/homebrew", "/usr/local"}) {
        if (fs::exists(fs::path(prefix) / "include" / "SDL2" / "SDL.h")) {
            d.cflags = std::string("-I") + prefix + "/include/SDL2";
            d.libs   = std::string("-L") + prefix + "/lib -lSDL2";
            return d;
        }
    }
    d.error = "SDL2 not found. Install it with:  brew install sdl2";
#elif defined(_WIN32)
    d.error = "SDL2 not found. In an MSYS2 MinGW shell:  pacman -S mingw-w64-x86_64-SDL2 mingw-w64-x86_64-pkg-config\n"
              "  (or set NOVAC_SDL2_INCLUDE and NOVAC_SDL2_LIBS to your SDL2 development files)";
#else
    d.error = "SDL2 development files not found. Install them with one of:\n"
              "  Debian/Ubuntu:  sudo apt install libsdl2-dev\n"
              "  Fedora:         sudo dnf install SDL2-devel\n"
              "  Arch:           sudo pacman -S sdl2\n"
              "  (or set NOVAC_SDL2_INCLUDE / NOVAC_SDL2_LIBS)";
#endif
    return d;
}

static Deps pythonDeps() {
    Deps d;
    std::vector<std::string> cfgs;
    if (const char *e = std::getenv("PYTHON_CONFIG")) cfgs.push_back(e);
    for (const char *c : {"python3-config", "python3.14-config", "python3.13-config", "python3.12-config", "python3.11-config", "python3.10-config", "python-config"})
        cfgs.push_back(c);
    for (auto &c : cfgs) {
        std::string inc, ld, prefix;
        if (!tryCmd(c + " --includes", inc)) continue;
        if (!tryCmd(c + " --ldflags --embed", ld) && !tryCmd(c + " --ldflags", ld)) continue;
        tryCmd(c + " --prefix", prefix);
        d.cflags = trim(inc);
        d.libs = trim(ld);
        prefix = trim(prefix);
#ifndef _WIN32
        if (!prefix.empty()) d.libs += " -Wl,-rpath," + q(prefix + "/lib");
#endif
        return d;
    }
    d.error = "Python development files not found (python3-config is missing). Install them with:\n"
              "  Debian/Ubuntu:  sudo apt install python3-dev\n"
              "  Fedora:         sudo dnf install python3-devel\n"
              "  macOS:          brew install python\n"
              "  (or set PYTHON_CONFIG to the python3-config you want to embed)";
    return d;
}

static Deps nodeDeps() {
    Deps d;
    const char *inc = std::getenv("NODE_INCLUDE");
    const char *lib = std::getenv("NODE_LIBDIR");
    std::string incDir = inc ? inc : "/usr/include/node";
    std::string libDir = lib ? lib : "/usr/lib";
    std::error_code ec;
    if (!fs::exists(fs::path(incDir) / "node.h", ec)) {
        d.error = "node.h not found in " + incDir + ".\n"
                  "  The Node.js kit needs libnode (Node built with ./configure --shared, or a libnode-dev package).\n"
                  "  Set NODE_INCLUDE (dir with node.h / v8.h) and NODE_LIBDIR (dir with libnode).";
        return d;
    }
    d.cflags = "-I" + q(incDir);
    d.libs = "-L" + q(libDir) + " -lnode";
#ifndef _WIN32
    d.libs += " -Wl,-rpath," + q(libDir);
#endif
    return d;
}

static Deps depsFor(const std::string &kit) {
    if (kit == "sdl") return sdlDeps();
    if (kit == "python") return pythonDeps();
    if (kit == "nodejs") return nodeDeps();
    return Deps{};   // custom kits: no extra deps
}

static bool isClang(const std::string &cxx) {
    std::string out;
    runCapture(cxx + " --version", out);
    return out.find("clang") != std::string::npos;
}

// compile kits/<kit>/main.cpp -> outFile
static bool buildKit(const std::string &cxx, const fs::path &root, const std::string &kit, const fs::path &outFile, bool verbose) {
    fs::path srcDir = root / "kits" / kit;
    fs::path srcFile = srcDir / "main.cpp";
    std::error_code ec;
    if (!fs::exists(srcFile, ec)) {
        std::cerr << red("  no source at " + srcFile.string()) << "\n";
        return false;
    }
    Deps deps = depsFor(kit);
    if (!deps.error.empty()) {
        std::cerr << red("  " + kit + ": " + deps.error) << "\n";
        return false;
    }

    bool clang = isClang(cxx);
    std::ostringstream cmd;
    cmd << q(cxx) << " -std=c++20 " << (clang ? "" : "-fcoroutines ") << "-O2 -shared -fPIC -fvisibility=hidden"
        << " -I" << q((root / "src").string()) << " -I" << q(srcDir.string()) << " " << deps.cflags << " "
        << q(srcFile.string()) << " " << deps.libs << " ";
#if defined(__APPLE__)
    cmd << "-undefined dynamic_lookup ";
#elif defined(_WIN32)
    {
        // MinGW: the kit has to link against novac's import library (built because novac exports its symbols)
        fs::path imp;
        for (auto &cand : { K::selfExeDir() / "libnovac.dll.a", K::selfExeDir() / "novac.lib", K::selfExeDir() / "libnovac.a" })
            if (fs::exists(cand, ec)) { imp = cand; break; }
        if (imp.empty()) {
            std::cerr << red("  cannot find novac's import library (libnovac.dll.a) next to novac.exe") << "\n";
            return false;
        }
        cmd << q(imp.string()) << " ";
    }
#endif
    fs::create_directories(outFile.parent_path(), ec);
    fs::path tmp = outFile;
    tmp += ".tmp";
    cmd << "-o " << q(tmp.string());

    if (verbose) std::cout << gray("  $ " + cmd.str()) << "\n";
    std::string out;
    int rc = runCapture(cmd.str(), out);
    if (rc != 0) {
        std::cerr << red("  compile failed:") << "\n" << out << "\n";
        fs::remove(tmp, ec);
        return false;
    }
    if (verbose && !out.empty()) std::cout << out;
    fs::remove(outFile, ec);
    fs::rename(tmp, outFile, ec);
    if (ec) {
        std::cerr << red("  cannot write " + outFile.string() + ": " + ec.message()) << "\n";
        return false;
    }
#ifdef __APPLE__
    std::string o;
    runCapture("codesign -s - -f " + q(outFile.string()), o);
#endif
    return true;
}

static std::vector<std::string> availableKitSources(const fs::path &root) {
    std::vector<std::string> v;
    std::error_code ec;
    if (root.empty() || !fs::exists(root / "kits", ec)) return v;
    for (auto &e : fs::directory_iterator(root / "kits", ec))
        if (e.is_directory() && fs::exists(e.path() / "main.cpp", ec)) v.push_back(e.path().filename().string());
    std::sort(v.begin(), v.end());
    return v;
}

int cmdInitKits(const std::vector<std::string> &args) {
    bool all = false, local = false, list = false, remove = false, verbose = false;
    std::string outDir;
    std::vector<std::string> names;
    for (size_t i = 0; i < args.size(); i++) {
        const std::string &a = args[i];
        if (a == "--all" || a == "all") all = true;
        else if (a == "--local") local = true;
        else if (a == "--list" || a == "list") list = true;
        else if (a == "--remove" || a == "--uninstall" || a == "remove") remove = true;
        else if (a == "--verbose" || a == "-v") verbose = true;
        else if (a == "--out" && i + 1 < args.size()) outDir = args[++i];
        else if (!a.empty() && a[0] == '-') { std::cerr << red("Unknown option: " + a) << "\n"; return 1; }
        else names.push_back(a);
    }

    fs::path root = K::findSourceRoot();
    std::error_code ec;

    fs::path dest;
    if (!outDir.empty()) dest = fs::absolute(outDir);
    else if (local) dest = fs::current_path() / "nova_modules";
    else dest = K::userKitDir();
    if (dest.empty()) { std::cerr << red("Cannot determine the kit install directory (no HOME)") << "\n"; return 1; }

    if (list) {
        std::cout << bold("Kits") << "  " << gray("(install dir: " + dest.string() + ")") << "\n";
        auto src = availableKitSources(root);
        std::vector<std::string> names2 = K::stockKits();
        for (auto &s : src) if (std::find(names2.begin(), names2.end(), s) == names2.end()) names2.push_back(s);
        for (auto &n : names2) {
            std::string bin = K::resolve(n);
            bool hasSrc = std::find(src.begin(), src.end(), n) != src.end();
            std::string std_ = K::stdName(n);
            std::cout << "  " << (bin.empty() ? red("✗") : green("✓")) << " " << n
                      << (std_.empty() ? "" : gray("  (Std." + std_ + ")"))
                      << (bin.empty() ? (hasSrc ? gray("  not built") : gray("  no source found")) : gray("  " + bin)) << "\n";
        }
        if (root.empty()) std::cout << yellow("\nNo novac source checkout found - set NOVAC_SOURCE=/path/to/novac to build kits.") << "\n";
        return 0;
    }

    if (all) {
        names = availableKitSources(root);
        if (names.empty()) names = K::stockKits();
    }
    if (names.empty()) {
        std::cerr << "Usage: novac init kits [--all] [--local] [--out DIR] [--verbose] <kit...>\n"
                  << "       novac init kits --list\n"
                  << "       novac init kits --remove <kit...>\n"
                  << "Stock kits: sdl, python, nodejs\n";
        return 1;
    }

    if (remove) {
        int rc = 0;
        for (auto &n : names) {
            fs::path d = dest / n;
            if (!fs::exists(d, ec)) { std::cout << gray("  " + n + ": not installed in " + dest.string()) << "\n"; continue; }
            fs::remove_all(d, ec);
            if (ec) { std::cerr << red("  cannot remove " + d.string()) << "\n"; rc = 1; }
            else std::cout << green("✓ removed " + n) << "\n";
        }
        return rc;
    }

    if (root.empty()) {
        std::cerr << red("Cannot find the novac source tree (needs kits/ and src/).") << "\n"
                  << "  Run this from your novac checkout, or set NOVAC_SOURCE=/path/to/novac.\n";
        return 1;
    }
    std::string cxx = findCompiler();
    if (cxx.empty()) {
        std::cerr << red("No C++ compiler found (tried $CXX, c++, g++, clang++).") << "\n"
#ifdef _WIN32
                  << "  Install MSYS2 MinGW-w64 (pacman -S mingw-w64-x86_64-gcc) and run from its shell.\n";
#elif defined(__APPLE__)
                  << "  Install the Xcode command line tools:  xcode-select --install\n";
#else
                  << "  Install g++ (e.g. sudo apt install g++).\n";
#endif
        return 1;
    }

    std::cout << gray("compiler: " + cxx + "   source: " + root.string()) << "\n";
    int failed = 0, built = 0;
    for (auto &n : names) {
        std::cout << "• building " << bold(n) << " ...\n" << std::flush;
        fs::path outFile = dest / n / K::binaryName();
        if (buildKit(cxx, root, n, outFile, verbose)) {
            built++;
            std::string sn = K::stdName(n);
            std::cout << green("✓ " + n) << gray("  -> " + outFile.string()) << "\n";
            if (!sn.empty()) std::cout << gray("    use it with: Std." + sn + "  (or Std.FFI.includeKit(\"" + n + "\"))") << "\n";
        } else {
            failed++;
            if (all) std::cout << yellow("  (skipped " + n + ")") << "\n";
        }
    }
    if (local) std::cout << gray("installed into ./nova_modules - found automatically when you run novac from this folder") << "\n";
    // --all is best effort: succeed when at least one kit built
    if (all) return built > 0 ? 0 : 1;
    return failed ? 1 : 0;
}

} // namespace novac::cli
