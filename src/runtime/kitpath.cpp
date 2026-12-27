#include "kitpath.h"
#include <cstdlib>
#include <algorithm>
#ifdef _WIN32
#include <windows.h>
#elif defined(__APPLE__)
#include <mach-o/dyld.h>
#include <unistd.h>
#else
#include <unistd.h>
#endif

namespace novac::kits {

fs::path selfExePath() {
#if defined(_WIN32)
    char buf[MAX_PATH];
    if (GetModuleFileNameA(NULL, buf, MAX_PATH)) return fs::path(buf);
#elif defined(__APPLE__)
    char buf[4096];
    uint32_t sz = sizeof(buf);
    if (_NSGetExecutablePath(buf, &sz) == 0) {
        std::error_code ec;
        fs::path p = fs::canonical(buf, ec);
        return ec ? fs::path(buf) : p;
    }
#else
    char buf[4096];
    ssize_t len = readlink("/proc/self/exe", buf, sizeof(buf) - 1);
    if (len > 0) { buf[len] = 0; return fs::path(buf); }
#endif
    return fs::path();
}

fs::path selfExeDir() {
    fs::path p = selfExePath();
    return p.empty() ? fs::current_path() : p.parent_path();
}

static fs::path homeDir() {
#ifdef _WIN32
    if (const char *h = std::getenv("USERPROFILE")) return h;
#endif
    if (const char *h = std::getenv("HOME")) return h;
    return fs::path();
}

fs::path userKitDir() {
    fs::path h = homeDir();
    if (h.empty()) return fs::path();
    return h / ".novac" / "kits";
}

std::string binaryName() {
#ifdef _WIN32
    return "main.dll";
#else
    return "main.so";
#endif
}

std::vector<fs::path> searchDirs() {
    std::vector<fs::path> dirs;
    auto add = [&](const fs::path &p) {
        if (p.empty()) return;
        if (std::find(dirs.begin(), dirs.end(), p) == dirs.end()) dirs.push_back(p);
    };
    if (const char *e = std::getenv("NOVAC_KIT_PATH")) {
#ifdef _WIN32
        const char sep = ';';
#else
        const char sep = ':';
#endif
        std::string s = e, cur;
        for (char c : s) {
            if (c == sep) { add(cur); cur.clear(); }
            else cur += c;
        }
        add(cur);
    }
    std::error_code ec;
    add(fs::current_path(ec) / "nova_modules");
    add(userKitDir());
    fs::path exeDir = selfExeDir();
    add(exeDir / "kits");
    add(exeDir / ".." / "kits");
    add(exeDir / ".." / "share" / "novac" / "kits");
    fs::path root = findSourceRoot();
    if (!root.empty()) add(root / "kits");
    return dirs;
}

std::string resolve(const std::string &kit) {
    if (kit.empty() || kit.find('/') != std::string::npos || kit.find('\\') != std::string::npos) return "";
    std::error_code ec;
    for (auto &d : searchDirs()) {
        for (auto &cand : { d / kit / binaryName(), d / kit / "out" / binaryName() }) {
            if (fs::is_regular_file(cand, ec)) return fs::weakly_canonical(cand, ec).string();
        }
    }
    return "";
}

static bool isSourceRoot(const fs::path &p) {
    std::error_code ec;
    return !p.empty() && fs::exists(p / "kits", ec) && fs::exists(p / "src" / "vm" / "vm.h", ec);
}

fs::path findSourceRoot() {
    std::vector<fs::path> cands;
    if (const char *e = std::getenv("NOVAC_SOURCE")) cands.push_back(e);
    if (const char *e = std::getenv("NOVAC_HOME")) cands.push_back(e);
    fs::path ed = selfExeDir();
    cands.push_back(ed);
    cands.push_back(ed / "..");
    cands.push_back(ed / ".." / "..");
    cands.push_back(ed / ".." / "novac");
    cands.push_back(ed / ".." / ".." / "novac");
#ifdef NOVAC_SOURCE_DIR
    cands.push_back(NOVAC_SOURCE_DIR);
#endif
    std::error_code ec;
    cands.push_back(fs::current_path(ec));
    cands.push_back(fs::current_path(ec) / "..");
    if (!homeDir().empty()) {
        cands.push_back(homeDir() / "novac");
        cands.push_back(homeDir() / ".novac" / "src");
    }
    for (auto &c : cands)
        if (isSourceRoot(c)) return fs::weakly_canonical(c, ec);
    return fs::path();
}

const std::vector<std::string> &stockKits() {
    static const std::vector<std::string> k = {"sdl", "python", "nodejs"};
    return k;
}

std::string stdName(const std::string &kit) {
    if (kit == "sdl") return "SDL";
    if (kit == "python") return "Python";
    if (kit == "nodejs") return "NodeJs";
    return "";
}

std::string kitForStdName(const std::string &m) {
    if (m == "SDL") return "sdl";
    if (m == "Python") return "python";
    if (m == "NodeJs") return "nodejs";
    return "";
}

} // namespace novac::kits
