#include "cli.h"
#include <iostream>
#include <fstream>
#include <sstream>
#include <filesystem>
#include <algorithm>
#include <cstdlib>
#include <regex>
#include <cmath>
#include <cstdio>
#include <vector>
#if defined(__APPLE__)
#  include <mach-o/dyld.h>
#endif

#if defined(_WIN32)
#  include <windows.h>
#endif

namespace fs = std::filesystem;

namespace novac::cli {

// ════════════════════════════════════════════════════════════════════════════
//  Tiny JSON value model — just enough for novapkg.json
//  Reuses Nova's own parser/executor since JSON is a subset of Nova object
//  literal syntax (quoted keys, true/false/null, numbers, strings, arrays).
// ════════════════════════════════════════════════════════════════════════════

static Val jsonParse(const std::string& src) {
    if (src.empty()) return nova_obj();
    std::string wrapped = "(" + src + ")";
    try {
        Parser p(wrapped, "<json>");
        auto ast = p.parse();
        if (ast->body.empty()) return nova_obj();
        Executor exe(wrapped, "<json>");
        const Node* exprNode = ast->body[0].get();
        if (exprNode->kind == Node::Kind::Exec && exprNode->value)
            exprNode = exprNode->value.get();
        return exe.evaluate(exprNode, exe.globalScope);
    } catch (...) {
        return nova_obj();
    }
}

static void jsonEscape(std::string& out, const std::string& s) {
    out += '"';
    for (unsigned char c : s) {
        switch (c) {
            case '"':  out += "\\\""; break;
            case '\\': out += "\\\\"; break;
            case '\n': out += "\\n";  break;
            case '\r': out += "\\r";  break;
            case '\t': out += "\\t";  break;
            default:
                if (c < 0x20) {
                    char b[8];
                    std::snprintf(b, sizeof b, "\\u%04x", c);
                    out += b;
                } else {
                    out += (char)c;
                }
        }
    }
    out += '"';
}

static std::string jsonNumber(double d) {
    if (!std::isfinite(d)) return "null";
    if (d == std::floor(d) && std::fabs(d) < 1e15) return std::to_string((long long)d);
    char b[40];
    std::snprintf(b, sizeof b, "%.15g", d);
    if (std::strtod(b, nullptr) != d) std::snprintf(b, sizeof b, "%.17g", d);
    return b;
}

// Valid JSON (quoted keys, escaped strings). Object keys come out in the usual
// package-manifest order first, then alphabetically, so files stay stable and readable.
static void jsonWrite(std::string& out, Val v, int indent, int depth) {
    auto pad = [&](int d) { out.append((size_t)(d * indent), ' '); };
    if (!v || v.isNull()) { out += "null"; return; }
    if (v.isBool())   { out += v.asBool() ? "true" : "false"; return; }
    if (v.isNumber()) { out += jsonNumber(v.asNumber()); return; }
    if (v.isString()) { jsonEscape(out, v.asString()); return; }
    if (v.isArray()) {
        auto& items = v->arr->inner;
        if (items.empty()) { out += "[]"; return; }
        out += "[\n";
        for (size_t i = 0; i < items.size(); i++) {
            pad(depth + 1);
            jsonWrite(out, items[i], indent, depth + 1);
            out += (i + 1 < items.size()) ? ",\n" : "\n";
        }
        pad(depth);
        out += "]";
        return;
    }
    if (v.isObject()) {
        auto& inner = v->obj->inner;
        if (inner.empty()) { out += "{}"; return; }
        static const std::vector<std::string> order = {
            "name", "version", "description", "author", "license", "main",
            "srcDir", "scripts", "dependencies", "devDependencies"};
        auto rank = [&](const std::string& k) {
            auto it = std::find(order.begin(), order.end(), k);
            return (size_t)(it - order.begin());
        };
        std::vector<std::string> keys;
        for (auto& kv : inner) keys.push_back(kv.first);
        std::sort(keys.begin(), keys.end(), [&](const std::string& a, const std::string& b) {
            size_t ra = rank(a), rb = rank(b);
            return ra != rb ? ra < rb : a < b;
        });
        out += "{\n";
        for (size_t i = 0; i < keys.size(); i++) {
            pad(depth + 1);
            jsonEscape(out, keys[i]);
            out += ": ";
            jsonWrite(out, inner.at(keys[i]), indent, depth + 1);
            out += (i + 1 < keys.size()) ? ",\n" : "\n";
        }
        pad(depth);
        out += "}";
        return;
    }
    out += "null"; // functions and other non-JSON values
}

static std::string jsonStringify(Val v, int indent = 2) {
    std::string out;
    jsonWrite(out, v, indent, 0);
    return out;
}

static Val jsonGet(Val root, const std::string& dottedKey) {
    if (dottedKey.empty()) return root;
    Val cur = root;
    std::stringstream ss(dottedKey);
    std::string seg;
    while (std::getline(ss, seg, '.')) {
        if (!cur || !cur.isObject()) return nullptr;
        cur = cur->obj->get(seg);
        if (!cur) return nullptr;
    }
    return cur;
}

static void jsonSet(Val root, const std::string& dottedKey, Val value) {
    if (!root || !root.isObject()) return;
    std::vector<std::string> segs;
    std::stringstream ss(dottedKey);
    std::string seg;
    while (std::getline(ss, seg, '.')) segs.push_back(seg);
    if (segs.empty()) return;

    Val cur = root;
    for (size_t i = 0; i + 1 < segs.size(); i++) {
        Val next = cur->obj->get(segs[i]);
        if (!next || !next.isObject()) {
            next = nova_obj();
            cur->obj->set(segs[i], next);
        }
        cur = next;
    }
    cur->obj->set(segs.back(), value);
}

static fs::path configFilePath() {
    return fs::path("novapkg.json");
}

static Val loadConfig() {
    auto path = configFilePath();
    if (!fs::exists(path)) {
        if (fs::exists("nova.config.json"))
            std::cerr << yellow("Found nova.config.json, which is no longer read. Rename it to novapkg.json.") << "\n";
        return nova_obj();
    }
    std::ifstream f(path);
    std::string content((std::istreambuf_iterator<char>(f)), std::istreambuf_iterator<char>());
    return jsonParse(content);
}

static void saveConfig(Val config) {
    std::ofstream f(configFilePath());
    f << jsonStringify(config, 2) << "\n";
}

// ════════════════════════════════════════════════════════════════════════════
//  novac new <project>
// ════════════════════════════════════════════════════════════════════════════

int cmdNew(const std::string& project, bool printCd) {
    fs::path projectPath = fs::absolute(project);
    if (fs::exists(projectPath)) {
        std::cerr << red("Directory already exists: " + projectPath.string()) << "\n";
        return 1;
    }

    fs::create_directories(projectPath / "src");
    fs::create_directories(projectPath / "bin");
    fs::create_directories(projectPath / "nova_modules");

    {
        std::ofstream f(projectPath / "src" / "main.nv");
        f << "// Welcome to Nova!\n\nStd.println(\"Hello, Nova!\");\n";
    }
    {
        std::ofstream f(projectPath / "bin" / (project + ".nv"));
        f << "";
    }
    {
        std::ofstream f(projectPath / "README.md");
        f << "# " << project << "\n\nThis is a Nova project.\n";
    }
    {
        std::ofstream f(projectPath / ".gitignore");
        f << "nova_modules/\n";
    }

    auto config = nova_obj();
    config->obj->set("name",        nova_str(project));
    config->obj->set("version",     nova_str("1.0.0"));
    config->obj->set("description", nova_str(""));
    config->obj->set("author",      nova_str(""));
    config->obj->set("license",     nova_str("MIT"));
    config->obj->set("main",        nova_str("src/main.nv"));
    config->obj->set("srcDir",      nova_str("src"));

    auto scripts = nova_obj();
    scripts->obj->set("run", nova_str("novac src/main.nv"));
    config->obj->set("scripts", scripts);
    config->obj->set("dependencies",    nova_obj());
    config->obj->set("devDependencies", nova_obj());

    {
        std::ofstream f(projectPath / "novapkg.json");
        f << jsonStringify(config, 2) << "\n";
    }

    std::cout << green("✓ Project created: " + projectPath.string()) << "\n";
    std::cout << gray("  src/main.nv      — entry point") << "\n";
    std::cout << gray("  novapkg.json     — package manifest") << "\n";

    if (printCd) {
        std::cout << blue("\nRun: cd " + project) << "\n";
    } else {
        std::cout << blue("\nGet started:\n  cd " + project + "\n  novac src/main.nv") << "\n";
    }
    return 0;
}

// ════════════════════════════════════════════════════════════════════════════
//  novac new-kit <dirname>
// ════════════════════════════════════════════════════════════════════════════

int cmdNewKit(const std::string& dirname) {
    fs::path kitPath = fs::absolute(dirname);
    if (fs::exists(kitPath)) {
        std::cerr << red("Directory already exists: " + kitPath.string()) << "\n";
        return 1;
    }
    fs::create_directories(kitPath);

    {
        std::ofstream f(kitPath / "kitdef.h");
        f << "#pragma once\n"
          << "#include \"../../src/runtime/value.h\"\n"
          << "#include \"../../src/vm/vm.h\"\n\n"
          << "// " << dirname << " — Novac kit\n"
          << "// Register all kit functions in registerKit().\n"
          << "// After registration this is accessible from Novac via:\n"
          << "//   import_kit " << dirname << "\n"
          << "namespace novac::kit_" << dirname << " {\n\n"
          << "inline void registerKit(Executor& exe) {\n"
          << "    auto kit = nova_obj();\n\n"
          << "    kit->obj->set(\"hello\", NovaValue::makeNative([](ValVec args, auto) -> Val {\n"
          << "        return nova_str(\"Hello from " << dirname << "!\");\n"
          << "    }, \"hello\"));\n\n"
          << "    // TODO: implement your kit API here\n\n"
          << "    exe.globalScope->setOwn(\"__kit_" << dirname << "__\", kit);\n"
          << "}\n\n"
          << "} // namespace novac::kit_" << dirname << "\n";
    }
    {
        std::ofstream f(kitPath / "index.nova");
        f << "// " << dirname << " kit — Nova wrapper\n"
          << "// Import this from Nova: import_kit " << dirname << "\n"
          << "// Then call: " << dirname << ".hello()\n";
    }
    {
        auto manifest = nova_obj();
        manifest->obj->set("name",        nova_str(dirname));
        manifest->obj->set("version",     nova_str("1.0.0"));
        manifest->obj->set("description", nova_str(""));
        manifest->obj->set("main",        nova_str("kitdef.h"));
        manifest->obj->set("author",      nova_str(""));
        manifest->obj->set("license",     nova_str("MIT"));
        std::ofstream f(kitPath / "nova.kit.json");
        f << jsonStringify(manifest, 2) << "\n";
    }
    {
        std::ofstream f(kitPath / "README.md");
        f << "# " << dirname << "\n\nA Novac kit (native C++).\n\n"
          << "## Usage\n\n```nova\nimport_kit " << dirname << "\n" << dirname << ".hello()\n```\n\n"
          << "## Implementation\n\nEdit `kitdef.h` to implement your API as native C++ functions "
          << "registered via `NovaValue::makeNative(...)`. Call `registerKit(exe)` from your "
          << "CLI/VM setup (or add a `CMakeLists.txt` for auto-discovery).\n";
    }

    std::cout << green("Kit scaffolded at " + kitPath.string()) << "\n";
    std::cout << blue("  Edit kitdef.h to implement your API.") << "\n";
    std::cout << blue("  Update index.nova and README.md as needed.") << "\n";
    return 0;
}

// ════════════════════════════════════════════════════════════════════════════
//  novac config get|set|init [key] [value...]
// ════════════════════════════════════════════════════════════════════════════

int cmdConfig(const std::string& action, const std::string& key, const std::vector<std::string>& value) {
    try {
        if (action == "get") {
            Val config = loadConfig();
            if (key.empty()) {
                std::cout << jsonStringify(config, 2) << "\n";
            } else {
                Val v = jsonGet(config, key);
                if (!v) {
                    std::cout << yellow("Config key \"" + key + "\" not found") << "\n";
                } else if (v.isObject() || v.isArray()) {
                    std::cout << jsonStringify(v, 2) << "\n";
                } else {
                    std::cout << v.asString() << "\n";
                }
            }
            return 0;
        }
        if (action == "set") {
            if (key.empty() || value.empty()) {
                std::cerr << red("Usage: novac config set <key> <value>") << "\n";
                return 1;
            }
            std::string valueStr;
            for (size_t i = 0; i < value.size(); i++) {
                if (i) valueStr += " ";
                valueStr += value[i];
            }
            Val config = loadConfig();

            Val parsed;
            if (valueStr == "true")  parsed = nova_bool(true);
            else if (valueStr == "false") parsed = nova_bool(false);
            else if (valueStr == "null")  parsed = nova_null();
            else {
                // A default-constructed Val is Nova null (truthy in C++), so track
                // "was a number" explicitly. Plain decimal numbers only: stod would
                // also accept "nan", "inf" and "0x10", which should stay strings.
                bool isNum = false;
                bool decimalChars = std::all_of(valueStr.begin(), valueStr.end(), [](unsigned char c) {
                    return std::isdigit(c) || c == '+' || c == '-' || c == '.' || c == 'e' || c == 'E';
                });
                if (decimalChars) {
                    try {
                        size_t pos;
                        double d = std::stod(valueStr, &pos);
                        if (pos == valueStr.size() && std::isfinite(d)) {
                            parsed = nova_num(d);
                            isNum = true;
                        }
                    } catch (...) {}
                }
                if (!isNum) parsed = nova_str(valueStr);
            }

            jsonSet(config, key, parsed);
            saveConfig(config);
            std::cout << green("Config updated: " + key + " = " + valueStr) << "\n";
            return 0;
        }
        if (action == "init") {
            std::cout << "Initializing Nova configuration...\n\n";
            if (fs::exists(configFilePath())) {
                std::cerr << yellow("novapkg.json already exists.") << "\n";
                return 0;
            }
            auto config = nova_obj();
            config->obj->set("name",        nova_str(fs::current_path().filename().string()));
            config->obj->set("version",     nova_str("1.0.0"));
            config->obj->set("description", nova_str(""));
            config->obj->set("author",      nova_str(""));
            config->obj->set("license",     nova_str("MIT"));
            config->obj->set("main",        nova_str("src/main.nv"));
            config->obj->set("srcDir",      nova_str("src"));
            auto scripts = nova_obj();
            scripts->obj->set("run", nova_str("novac src/main.nv"));
            config->obj->set("scripts",         scripts);
            config->obj->set("dependencies",    nova_obj());
            config->obj->set("devDependencies", nova_obj());
            saveConfig(config);
            std::cout << green("Created novapkg.json") << "\n";
            return 0;
        }

        std::cerr << red("Unknown action: " + action + ". Use \"get\", \"set\", or \"init\".") << "\n";
        return 1;
    } catch (std::exception& e) {
        std::cerr << red(std::string("Config error: ") + e.what()) << "\n";
        return 1;
    }
}

// ════════════════════════════════════════════════════════════════════════════
//  novac init PATH
// ════════════════════════════════════════════════════════════════════════════

static fs::path selfExeDir() {
#if defined(_WIN32)
    char buf[MAX_PATH];
    if (GetModuleFileNameA(NULL, buf, MAX_PATH))
        return fs::path(buf).parent_path();
#elif defined(__APPLE__)
    char buf[4096];
    uint32_t sz = sizeof(buf);
    if (_NSGetExecutablePath(buf, &sz) == 0) {
        std::error_code ec;
        fs::path p = fs::canonical(buf, ec);
        return (ec ? fs::path(buf) : p).parent_path();
    }
#else
    char buf[4096];
    ssize_t len = readlink("/proc/self/exe", buf, sizeof(buf) - 1);
    if (len > 0) { buf[len] = 0; return fs::path(buf).parent_path(); }
#endif
    return fs::current_path();
}

static bool dirOnPathEnv(const fs::path& dir) {
    const char* e = std::getenv("PATH");
    if (!e) return false;
    std::string path = e;
#if defined(_WIN32)
    const char sep = ';';
#else
    const char sep = ':';
#endif
    std::error_code ec;
    fs::path want = fs::weakly_canonical(dir, ec);
    size_t start = 0;
    while (start <= path.size()) {
        size_t end = path.find(sep, start);
        if (end == std::string::npos) end = path.size();
        std::string part = path.substr(start, end - start);
        if (!part.empty()) {
            std::error_code ec2;
            fs::path c = fs::weakly_canonical(part, ec2);
            if (c == want) return true;
        }
        start = end + 1;
    }
    return false;
}

int cmdInitPath(bool remove) {
    fs::path binPath = selfExeDir();
    const std::string dir = binPath.string();

#if defined(_WIN32)
    std::string psPath;
    for (char c : dir) {
        if (c == '\'') psPath += "''";
        else psPath += c;
    }
    std::ostringstream ps;
    ps << "$regPath = 'HKCU:\\Environment'; "
       << "$current = (Get-ItemProperty -Path $regPath -Name PATH -ErrorAction SilentlyContinue).PATH; "
       << "if (-not $current) { $current = '' }; "
       << "$add = '" << psPath << "'; "
       << "$parts = @($current -split ';' | Where-Object { $_ -ne '' }); "
       << "$has = $false; foreach ($p in $parts) { if ($p.TrimEnd('\\') -ieq $add.TrimEnd('\\')) { $has = $true } }; ";
    if (remove) {
        ps << "if (-not $has) { Write-Host 'Not in PATH -- nothing changed.' } else { "
           << "  $newPath = (@($parts | Where-Object { $_.TrimEnd('\\') -ine $add.TrimEnd('\\') })) -join ';'; "
           << "  [Environment]::SetEnvironmentVariable('PATH', $newPath, 'User'); Write-Host 'Removed from PATH.' }";
    } else {
        ps << "if ($has) { Write-Host 'Already in PATH -- nothing changed.' } else { "
           << "  $newPath = ($parts + $add) -join ';'; "
           << "  [Environment]::SetEnvironmentVariable('PATH', $newPath, 'User'); Write-Host 'PATH updated successfully.' }";
    }
    std::cout << blue((remove ? "Removing " : "Adding ") + dir + (remove ? " from PATH..." : " to PATH...")) << "\n";
    std::string cmd = "powershell -NoProfile -Command \"" + ps.str() + "\"";
    if (std::system(cmd.c_str()) != 0) {
        std::cerr << red("Failed to update PATH via PowerShell.") << "\n";
        return 1;
    }
    if (!remove) {
        std::cout << green("Done. Open a NEW terminal for the PATH change to take effect.") << "\n";
        std::cout << yellow("To apply in the current PowerShell session run:") << "\n";
        std::cout << "  $env:PATH += ';" << dir << "'\n";
    }
    return 0;
#else
    std::string home;
    if (const char* h = std::getenv("HOME")) home = h;
    if (home.empty()) { std::cerr << red("HOME is not set.") << "\n"; return 1; }

    if (!remove && dirOnPathEnv(binPath)) {
        std::cout << green(dir + " is already on your PATH -- nothing to do.") << "\n";
        return 0;
    }

    std::string shell = std::getenv("SHELL") ? std::getenv("SHELL") : "";
    fs::path rc;
    bool fish = false;
    if (shell.find("zsh") != std::string::npos)
        rc = fs::path(home) / ".zshrc";
    else if (shell.find("fish") != std::string::npos) {
        rc = fs::path(home) / ".config" / "fish" / "config.fish";
        fish = true;
    } else {
#if defined(__APPLE__)
        rc = fs::path(home) / ".bash_profile";
#else
        rc = fs::path(home) / ".bashrc";
#endif
    }
    const std::string marker = "# added by novac";
    std::string line = fish ? "fish_add_path \"" + dir + "\" " + marker
                            : "export PATH=\"$PATH:" + dir + "\" " + marker;

    std::string content;
    {
        std::ifstream in(rc);
        if (in) { std::ostringstream ss; ss << in.rdbuf(); content = ss.str(); }
    }

    if (remove) {
        std::istringstream in(content);
        std::string out, l;
        bool removed = false;
        while (std::getline(in, l)) {
            if (l.find(marker) != std::string::npos && l.find(dir) != std::string::npos) { removed = true; continue; }
            out += l + "\n";
        }
        if (!removed) { std::cout << yellow("No novac PATH entry found in " + rc.string() + ".") << "\n"; return 0; }
        std::ofstream o(rc, std::ios::trunc);
        o << out;
        std::cout << green("Removed from " + rc.string() + ". Restart your shell.") << "\n";
        return 0;
    }

    if (content.find(dir) != std::string::npos && content.find(marker) != std::string::npos) {
        std::cout << green(dir + " is already configured in " + rc.string() + " -- nothing to do.") << "\n";
        std::cout << "Open a new terminal (or run: source " << rc.string() << ")\n";
        return 0;
    }
    std::error_code ec;
    fs::create_directories(rc.parent_path(), ec);
    std::ofstream f(rc, std::ios::app);
    if (!f.is_open()) {
        std::cerr << red("Failed to write to " + rc.string()) << "\n";
        std::cerr << "Add this line yourself:\n  " << line << "\n";
        return 1;
    }
    if (!content.empty() && content.back() != '\n') f << "\n";
    f << line << "\n";
    std::cout << green("Added " + dir + " to " + rc.string() + ".") << "\n";
    std::cout << "Open a new terminal, or run:  source " << rc.string() << "\n";
    return 0;
#endif
}

// ════════════════════════════════════════════════════════════════════════════
//  Help / Version
// ════════════════════════════════════════════════════════════════════════════

void printVersion() {
    std::cout << "novac 0.1.0 (C++20)\n";
}

void printHelp() {
    std::cout << R"(
novac — Nova language interpreter and toolchain

Usage:
  novac [file] [args...]            Run a Nova file
  novac                             Start REPL
  novac run <file> [args...]        Run a Nova file (explicit)
  novac repl                        Start interactive REPL
  novac eval <code>                 Evaluate Nova code inline
  novac tokens <file|glob> ...      Print token stream (JSON)
  novac ast <file|glob> ...         Print AST (JSON)
  novac test [dir|file] [--filter s] [--quiet]
                                    Run *.test.nv files (Std.Test); exit 1 on failure
  novac check <file|glob> ...       Check syntax of file(s)
  novac doc [name] [--all] [--markdown]
                                    Show built-in function signatures
  novac run --watch <file>          Re-run the script whenever a .nv file changes
  novac new <project> [--cd]        Create a new Nova project
  novac new-kit <dirname>           Scaffold a new native C++ kit
  novac config get [key]            Print config (or one key)
  novac config set <key> <value>    Set a config key
  novac config init                 Create novapkg.json
  novac gen <n> [--seed S] [--run] [-o f]  Generate a random valid program with n statements
  novac init PATH [--remove]        Add (or remove) novac to your PATH (Windows/macOS/Linux)

Package management (nv+):
  nv+ install <pkg>                 Install a package
  nv+ remove  <pkg>                 Remove a package
  nv+ list                          List installed packages
  nv+ update                        Update all packages
  nv+ login                         Save GitHub token for publishing
  nv+ publish                       Publish package to nova-registry
  nv+ --help                        Full nv+ help

Options:
  -e, --eval <code>   Evaluate code string
  --tokens            Print token stream then exit (with file/eval)
  --ast               Print AST then exit (with file/eval)
  --repl              Force REPL mode
  -h, --help          Show this help
  -v, --version       Show version
)";
}

} // namespace novac::cli
// ── novac gen <n> [--seed S] [--run] [-o file] ──────────────────────────────
#include "../stdx/codegen.h"
#include <random>
namespace novac::cli {
int cmdGen(const std::vector<std::string>& args) {
    long n = 0; bool haveN = false, run = false, haveSeed = false;
    unsigned long long seed = 0; std::string out;
    for (size_t i = 0; i < args.size(); i++) {
        const std::string& a = args[i];
        if (a == "--run" || a == "-r") run = true;
        else if ((a == "--seed" || a == "-s") && i + 1 < args.size()) { seed = std::strtoull(args[++i].c_str(), nullptr, 10); haveSeed = true; }
        else if (a.rfind("--seed=", 0) == 0) { seed = std::strtoull(a.c_str() + 7, nullptr, 10); haveSeed = true; }
        else if ((a == "-o" || a == "--out") && i + 1 < args.size()) out = args[++i];
        else if (!a.empty() && a[0] != '-' && !haveN) { n = std::atol(a.c_str()); haveN = true; }
        else { std::cerr << red("Unknown option: " + a) << "\n"; return 1; }
    }
    if (!haveN || n < 1 || n > 100000) {
        std::cerr << red("Usage: novac gen <statements 1..100000> [--seed N] [--run] [-o file]") << "\n";
        return 1;
    }
    if (!haveSeed) seed = std::random_device{}() % 1000000;
    std::string src = novac::generateRandomProgram((int)n, seed);
    if (!out.empty()) {
        std::ofstream f(out, std::ios::binary);
        if (!f) { std::cerr << red("Cannot write " + out) << "\n"; return 1; }
        f << src;
        std::cerr << green("wrote " + out) << " (" << n << " statements, seed " << seed << ")\n";
    } else if (!run) {
        std::cout << src;
    }
    if (run) return runSource(src, "<generated>", CliArgs{});
    return 0;
}
} // namespace novac::cli
