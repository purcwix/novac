// Std.OS (system info, clipboard, notify, open, which) and Std.process.Spawn / Exec
#include "std_ext.h"
#include "../vm/vm.h"
#include <algorithm>
#include <atomic>
#include <chrono>
#include <cstdlib>
#include <cstring>
#include <fstream>
#include <iostream>
#include <map>
#include <mutex>
#include <sstream>
#include <thread>
#ifdef _WIN32
#include <stdlib.h>
#include <windows.h>
#include <lmcons.h>
#else
#include <fcntl.h>
#include <poll.h>
#include <pwd.h>
#include <signal.h>
#include <sys/resource.h>
#include <sys/stat.h>
#include <sys/types.h>
#include <sys/utsname.h>
#include <sys/wait.h>
#include <unistd.h>
#ifdef __APPLE__
#include <sys/sysctl.h>
#include <mach/mach.h>
#else
#include <sys/sysinfo.h>
#endif
extern char **environ;
#endif

namespace novac
{
    using namespace sx;

    // ═════════════════════════════════════════════════════════════════════════
    //  process spawning
    // ═════════════════════════════════════════════════════════════════════════
    namespace
    {
#ifdef _WIN32
        using H = HANDLE;
        const H BAD = nullptr;
        long readSome(H h, char *b, size_t n) { DWORD r = 0; return ReadFile(h, b, (DWORD)n, &r, nullptr) && r ? (long)r : 0; }
        bool writeAll(H h, const char *b, size_t n) { while (n) { DWORD w = 0; if (!WriteFile(h, b, (DWORD)n, &w, nullptr) || !w) return false; b += w; n -= w; } return true; }
        void closeH(H &h) { if (h) { CloseHandle(h); h = nullptr; } }
#else
        using H = int;
        const H BAD = -1;
        long readSome(H h, char *b, size_t n) { while (true) { ssize_t r = ::read(h, b, n); if (r < 0 && errno == EINTR) continue; return r < 0 ? 0 : (long)r; } }
        bool writeAll(H h, const char *b, size_t n) { while (n) { ssize_t w = ::write(h, b, n); if (w < 0 && errno == EINTR) continue; if (w <= 0) return false; b += w; n -= (size_t)w; } return true; }
        void closeH(H &h) { if (h != -1) { ::close(h); h = -1; } }
#endif

        struct Proc
        {
            long pid = -1;
            H in = BAD, out = BAD, err = BAD;
            bool exited = false;
            int exitCode = -1;
            int signal = 0;
#ifdef _WIN32
            HANDLE proc = nullptr;
#endif
            std::string outBuf, errBuf; // data read ahead (readLine)

            bool poll()
            {
                if (exited) return true;
#ifdef _WIN32
                DWORD code = 0;
                if (GetExitCodeProcess(proc, &code) && code != STILL_ACTIVE) { exited = true; exitCode = (int)code; return true; }
                return false;
#else
                int st = 0;
                pid_t r = waitpid((pid_t)pid, &st, WNOHANG);
                if (r == (pid_t)pid) { finish(st); return true; }
                if (r < 0 && errno != EINTR) { exited = true; return true; }
                return false;
#endif
            }
#ifndef _WIN32
            void finish(int st)
            {
                exited = true;
                if (WIFEXITED(st)) exitCode = WEXITSTATUS(st);
                else if (WIFSIGNALED(st)) { signal = WTERMSIG(st); exitCode = 128 + signal; }
            }
#endif
            bool wait(double timeoutMs = -1)
            {
                auto t0 = std::chrono::steady_clock::now();
                while (!poll())
                {
                    if (timeoutMs >= 0 && std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t0).count() > timeoutMs) return false;
                    std::this_thread::sleep_for(std::chrono::milliseconds(2));
                }
                return true;
            }
            void kill(int sig)
            {
                if (exited) return;
#ifdef _WIN32
                TerminateProcess(proc, 1);
                (void)sig;
#else
                ::kill((pid_t)pid, sig);
#endif
            }
            ~Proc()
            {
                closeH(in); closeH(out); closeH(err);
#ifdef _WIN32
                if (proc) CloseHandle(proc);
#else
                if (!exited && pid > 0) { ::kill((pid_t)pid, SIGKILL); int st; waitpid((pid_t)pid, &st, 0); }
#endif
            }
        };

        struct SpawnOpts
        {
            std::vector<std::string> argv;
            std::string shellCmd;
            bool shell = false;
            std::string cwd;
            std::map<std::string, std::string> env;
            bool inheritEnv = true;
            std::string in = "pipe", out = "pipe", err = "pipe"; // pipe | inherit | null | merge (err only)
        };

        std::string quoteWin(const std::string &s)
        {
            if (!s.empty() && s.find_first_of(" \t\"") == std::string::npos) return s;
            std::string o = "\"";
            size_t bs = 0;
            for (char c : s)
            {
                if (c == '\\') bs++;
                else if (c == '"') { o += std::string(bs * 2 + 1, '\\') + '"'; bs = 0; }
                else { o += std::string(bs, '\\') + c; bs = 0; }
            }
            o += std::string(bs * 2, '\\') + "\"";
            return o;
        }

        bool parseSpawn(const ValVec &a, SpawnOpts &o, std::string &error)
        {
            if (a.empty()) { error = "expected a command string or an argument array"; return false; }
            Val opts = a.size() > 1 ? a[1] : nullptr;
            if (a[0].isArray())
            {
                for (auto &x : a[0]->arr->inner) o.argv.push_back(x.asString());
                if (o.argv.empty()) { error = "empty argument array"; return false; }
            }
            else { o.shellCmd = a[0].asString(); o.shell = true; }
            if (opts && opts.isObject())
            {
                if (optBool(opts, "shell", false) && !o.shell)
                {
                    std::string c;
                    for (size_t i = 0; i < o.argv.size(); i++) c += (i ? " " : "") + o.argv[i];
                    o.shellCmd = c; o.shell = true;
                }
                o.cwd = optStr(opts, "cwd");
                o.inheritEnv = optBool(opts, "inheritEnv", true);
                Val env = getk(opts, "env");
                if (env && env.isObject()) for (auto &k : env->obj->keys()) o.env[k] = env->obj->get(k).asString();
                o.in = optStr(opts, "stdin", "pipe");
                o.out = optStr(opts, "stdout", "pipe");
                o.err = optStr(opts, "stderr", "pipe");
            }
            return true;
        }

        bool startProc(const SpawnOpts &o, Proc &p, std::string &error)
        {
#ifdef _WIN32
            SECURITY_ATTRIBUTES sa{sizeof sa, nullptr, TRUE};
            HANDLE inR = nullptr, inW = nullptr, outR = nullptr, outW = nullptr, errR = nullptr, errW = nullptr;
            HANDLE nul = CreateFileA("NUL", GENERIC_READ | GENERIC_WRITE, FILE_SHARE_READ | FILE_SHARE_WRITE, &sa, OPEN_EXISTING, 0, nullptr);
            STARTUPINFOA si{};
            si.cb = sizeof si;
            si.dwFlags = STARTF_USESTDHANDLES;
            if (o.in == "pipe") { CreatePipe(&inR, &inW, &sa, 0); SetHandleInformation(inW, HANDLE_FLAG_INHERIT, 0); si.hStdInput = inR; }
            else si.hStdInput = o.in == "inherit" ? GetStdHandle(STD_INPUT_HANDLE) : nul;
            if (o.out == "pipe") { CreatePipe(&outR, &outW, &sa, 0); SetHandleInformation(outR, HANDLE_FLAG_INHERIT, 0); si.hStdOutput = outW; }
            else si.hStdOutput = o.out == "inherit" ? GetStdHandle(STD_OUTPUT_HANDLE) : nul;
            if (o.err == "merge") si.hStdError = si.hStdOutput;
            else if (o.err == "pipe") { CreatePipe(&errR, &errW, &sa, 0); SetHandleInformation(errR, HANDLE_FLAG_INHERIT, 0); si.hStdError = errW; }
            else si.hStdError = o.err == "inherit" ? GetStdHandle(STD_ERROR_HANDLE) : nul;
            std::string cmd;
            if (o.shell) cmd = "cmd.exe /C " + o.shellCmd;
            else for (size_t i = 0; i < o.argv.size(); i++) cmd += (i ? " " : "") + quoteWin(o.argv[i]);
            std::string envBlock;
            if (!o.env.empty() || !o.inheritEnv)
            {
                std::map<std::string, std::string> m;
                if (o.inheritEnv) { for (char **e = _environ; e && *e; e++) { std::string kv = *e; size_t eq = kv.find('=', 1); if (eq != std::string::npos) m[kv.substr(0, eq)] = kv.substr(eq + 1); } }
                for (auto &kv : o.env) m[kv.first] = kv.second;
                for (auto &kv : m) envBlock += kv.first + "=" + kv.second + '\0';
                envBlock += '\0';
            }
            PROCESS_INFORMATION pi{};
            std::vector<char> buf(cmd.begin(), cmd.end());
            buf.push_back(0);
            BOOL ok = CreateProcessA(nullptr, buf.data(), nullptr, nullptr, TRUE, CREATE_NO_WINDOW, envBlock.empty() ? nullptr : (LPVOID)envBlock.data(), o.cwd.empty() ? nullptr : o.cwd.c_str(), &si, &pi);
            if (inR) CloseHandle(inR);
            if (outW) CloseHandle(outW);
            if (errW) CloseHandle(errW);
            CloseHandle(nul);
            if (!ok) { error = "could not start process (error " + std::to_string(GetLastError()) + ")"; if (inW) CloseHandle(inW); if (outR) CloseHandle(outR); if (errR) CloseHandle(errR); return false; }
            CloseHandle(pi.hThread);
            p.proc = pi.hProcess;
            p.pid = (long)pi.dwProcessId;
            p.in = inW; p.out = outR; p.err = errR;
            return true;
#else
            int pin[2] = {-1, -1}, pout[2] = {-1, -1}, perr[2] = {-1, -1}, pexec[2];
            if (o.in == "pipe" && pipe(pin)) { error = "pipe failed"; return false; }
            if (o.out == "pipe" && pipe(pout)) { error = "pipe failed"; return false; }
            if (o.err == "pipe" && pipe(perr)) { error = "pipe failed"; return false; }
            if (pipe(pexec)) { error = "pipe failed"; return false; }
            fcntl(pexec[1], F_SETFD, FD_CLOEXEC);
            std::vector<std::string> argv = o.argv;
            if (o.shell) argv = {"/bin/sh", "-c", o.shellCmd};
            std::vector<std::string> envs;
            if (o.inheritEnv) { std::map<std::string, std::string> m; for (char **e = environ; e && *e; e++) { std::string kv = *e; size_t eq = kv.find('='); if (eq != std::string::npos) m[kv.substr(0, eq)] = kv.substr(eq + 1); } for (auto &kv : o.env) m[kv.first] = kv.second; for (auto &kv : m) envs.push_back(kv.first + "=" + kv.second); }
            else for (auto &kv : o.env) envs.push_back(kv.first + "=" + kv.second);
            std::vector<char *> av, ev;
            for (auto &s : argv) av.push_back((char *)s.c_str());
            av.push_back(nullptr);
            for (auto &s : envs) ev.push_back((char *)s.c_str());
            ev.push_back(nullptr);
            pid_t pid = fork();
            if (pid < 0) { error = "fork failed"; return false; }
            if (pid == 0)
            {
                setpgid(0, 0);
                int devnull = open("/dev/null", O_RDWR);
                if (o.in == "pipe") dup2(pin[0], 0); else if (o.in != "inherit") dup2(devnull, 0);
                if (o.out == "pipe") dup2(pout[1], 1); else if (o.out != "inherit") dup2(devnull, 1);
                if (o.err == "merge") dup2(1, 2);
                else if (o.err == "pipe") dup2(perr[1], 2);
                else if (o.err != "inherit") dup2(devnull, 2);
                for (int fd : {pin[0], pin[1], pout[0], pout[1], perr[0], perr[1], pexec[0], devnull}) if (fd > 2) close(fd);
                if (!o.cwd.empty() && chdir(o.cwd.c_str()) != 0) { int e = errno; (void)!write(pexec[1], &e, sizeof e); _exit(127); }
                signal(SIGPIPE, SIG_DFL);
                if (o.inheritEnv && o.env.empty()) execvp(av[0], av.data());
                else
                {
                    environ = ev.data();
                    execvp(av[0], av.data());
                }
                int e = errno;
                (void)!write(pexec[1], &e, sizeof e);
                _exit(127);
            }
            close(pexec[1]);
            if (pin[0] != -1) close(pin[0]);
            if (pout[1] != -1) close(pout[1]);
            if (perr[1] != -1) close(perr[1]);
            int e = 0;
            ssize_t n = ::read(pexec[0], &e, sizeof e);
            close(pexec[0]);
            if (n == (ssize_t)sizeof e)
            {
                int st; waitpid(pid, &st, 0);
                for (int fd : {pin[1], pout[0], perr[0]}) if (fd != -1) close(fd);
                error = std::string(e == ENOENT ? "command not found: " + (argv.empty() ? "" : argv[0]) : std::string("could not start process: ") + strerror(e));
                return false;
            }
            p.pid = pid;
            p.in = pin[1]; p.out = pout[0]; p.err = perr[0];
            if (p.in != -1) signal(SIGPIPE, SIG_IGN);
            return true;
#endif
        }

        Val makeProcObj(std::shared_ptr<Proc> p, std::function<void(const std::string &)> fail)
        {
            Val o = nova_obj();
            put(o, "pid", (double)p->pid);
            def(o, "write", [p](ValVec a, auto) -> Val { if (p->in == BAD) return nova_bool(false); std::string d = bytes(a.empty() ? nova_str("") : a[0]); return nova_bool(writeAll(p->in, d.data(), d.size())); });
            def(o, "closeStdin", [p](ValVec, auto) -> Val { closeH(p->in); return nova_null(); });
            auto readFrom = [](H &h, std::string &buf, bool line, size_t max) -> Val {
                if (h == BAD && buf.empty()) return nova_null();
                while (true)
                {
                    if (line) { size_t nl = buf.find('\n'); if (nl != std::string::npos) { std::string l = buf.substr(0, nl); buf.erase(0, nl + 1); if (!l.empty() && l.back() == '\r') l.pop_back(); return nova_str(l); } }
                    else if (!buf.empty()) { std::string r = buf.substr(0, max); buf.erase(0, r.size()); return nova_str(r); }
                    if (h == BAD) break;
                    char tmp[4096];
                    long n = readSome(h, tmp, sizeof tmp);
                    if (n <= 0) { closeH(h); break; }
                    buf.append(tmp, (size_t)n);
                }
                if (buf.empty()) return nova_null();
                std::string r = buf; buf.clear(); return nova_str(r); // trailing data without newline / EOF
            };
            // read(max=65536): next chunk of stdout (blocks), null at EOF
            def(o, "read", [p, readFrom](ValVec a, auto) -> Val { return readFrom(p->out, p->outBuf, false, (size_t)num(a, 0, 65536)); });
            def(o, "readLine", [p, readFrom](ValVec, auto) -> Val { return readFrom(p->out, p->outBuf, true, 0); });
            def(o, "readErr", [p, readFrom](ValVec a, auto) -> Val { return readFrom(p->err, p->errBuf, false, (size_t)num(a, 0, 65536)); });
            def(o, "readErrLine", [p, readFrom](ValVec, auto) -> Val { return readFrom(p->err, p->errBuf, true, 0); });
            // readAll(): everything left on stdout (until EOF)
            def(o, "readAll", [p](ValVec, auto) -> Val {
                std::string r = p->outBuf; p->outBuf.clear();
                char tmp[4096];
                while (p->out != BAD) { long n = readSome(p->out, tmp, sizeof tmp); if (n <= 0) { closeH(p->out); break; } r.append(tmp, (size_t)n); }
                return nova_str(r); });
            def(o, "readAllErr", [p](ValVec, auto) -> Val {
                std::string r = p->errBuf; p->errBuf.clear();
                char tmp[4096];
                while (p->err != BAD) { long n = readSome(p->err, tmp, sizeof tmp); if (n <= 0) { closeH(p->err); break; } r.append(tmp, (size_t)n); }
                return nova_str(r); });
            // wait(timeoutMs?) -> {exitCode, signal, success} or null on timeout
            def(o, "wait", [p](ValVec a, auto) -> Val {
                closeH(p->in);
                if (!p->wait(has(a, 0) ? num(a, 0) : -1)) return nova_null();
                Val r = nova_obj();
                put(r, "exitCode", p->exitCode);
                put(r, "signal", p->signal);
                put(r, "success", p->exitCode == 0);
                return r; });
            def(o, "isRunning", [p](ValVec, auto) -> Val { return nova_bool(!p->poll()); });
            def(o, "kill", [p](ValVec a, auto) -> Val {
                std::string s = str(a, 0, "TERM");
                int sig = 15;
#ifndef _WIN32
                static const std::map<std::string, int> sigs = {{"TERM", SIGTERM}, {"KILL", SIGKILL}, {"INT", SIGINT}, {"HUP", SIGHUP}, {"QUIT", SIGQUIT}, {"USR1", SIGUSR1}, {"USR2", SIGUSR2}, {"STOP", SIGSTOP}, {"CONT", SIGCONT}};
                if (has(a, 0) && a[0].isNumber()) sig = (int)a[0].asNumber();
                else { if (s.compare(0, 3, "SIG") == 0) s = s.substr(3); auto it = sigs.find(s); if (it != sigs.end()) sig = it->second; }
#endif
                p->kill(sig);
                return nova_bool(!p->exited); });
            return o;
        }
    } // namespace

    static void regSpawn(StdCtx &c)
    {
        Val P = ns(c, "process");
        auto fail = c.fail;

        // Spawn(cmdOrArgv, {cwd, env, inheritEnv, shell, stdin, stdout, stderr}) — stdio: "pipe" | "inherit" | "null" (stderr also "merge")
        def(P, "Spawn", [fail](ValVec a, auto) -> Val {
            SpawnOpts o;
            std::string err;
            if (!parseSpawn(a, o, err)) fail("Std.process.Spawn: " + err);
            auto p = std::make_shared<Proc>();
            if (!startProc(o, *p, err)) fail("Std.process.Spawn: " + err);
            return makeProcObj(p, fail); });

        // Exec(cmdOrArgv, {cwd, env, input, timeout, ...}) -> {stdout, stderr, exitCode, signal, success, timedOut}
        def(P, "Exec", [fail](ValVec a, auto) -> Val {
            SpawnOpts o;
            std::string err;
            if (!parseSpawn(a, o, err)) fail("Std.process.Exec: " + err);
            Val opts = a.size() > 1 ? a[1] : nullptr;
            std::string input = opts && opts.isObject() && getk(opts, "input") ? bytes(getk(opts, "input")) : "";
            double timeout = opts && opts.isObject() ? optNum(opts, "timeout", -1) : -1;
            o.in = "pipe";
            if (o.out == "inherit" || o.out == "null") {} else o.out = "pipe";
            if (o.err != "inherit" && o.err != "null" && o.err != "merge") o.err = "pipe";
            Proc p;
            if (!startProc(o, p, err)) fail("Std.process.Exec: " + err);
            std::string outS, errS;
            std::thread tOut([&] { char b[4096]; while (p.out != BAD) { long n = readSome(p.out, b, sizeof b); if (n <= 0) break; outS.append(b, (size_t)n); } });
            std::thread tErr([&] { char b[4096]; while (p.err != BAD) { long n = readSome(p.err, b, sizeof b); if (n <= 0) break; errS.append(b, (size_t)n); } });
            std::thread tIn([&] { if (!input.empty()) writeAll(p.in, input.data(), input.size()); closeH(p.in); });
            bool timedOut = false;
            if (!p.wait(timeout)) { timedOut = true; p.kill(9); p.wait(); }
            tIn.join();
            // a grandchild may hold the pipes open; after exit give the readers a moment, then force-close
            tOut.join();
            tErr.join();
            Val r = nova_obj();
            put(r, "stdout", outS);
            put(r, "stderr", errS);
            put(r, "exitCode", p.exitCode);
            put(r, "signal", p.signal);
            put(r, "success", p.exitCode == 0 && !timedOut);
            put(r, "timedOut", timedOut);
            return r; });

        // Which(name) -> full path or null
        def(P, "Which", [](ValVec a, auto) -> Val {
            std::string name = str(a, 0);
            if (name.find('/') != std::string::npos || name.find('\\') != std::string::npos)
            {
                std::ifstream f(name);
                return f ? nova_str(name) : nova_null();
            }
            const char *path = std::getenv("PATH");
            if (!path) return nova_null();
#ifdef _WIN32
            char sep = ';';
            std::vector<std::string> exts = {"", ".exe", ".cmd", ".bat", ".com"};
#else
            char sep = ':';
            std::vector<std::string> exts = {""};
#endif
            std::string ps = path, dir;
            std::stringstream ss(ps);
            while (std::getline(ss, dir, sep))
            {
                if (dir.empty()) continue;
                for (auto &e : exts)
                {
                    std::string full = dir + "/" + name + e;
#ifdef _WIN32
                    if (GetFileAttributesA(full.c_str()) != INVALID_FILE_ATTRIBUTES) return nova_str(full);
#else
                    struct stat st;
                    if (stat(full.c_str(), &st) == 0 && S_ISREG(st.st_mode) && access(full.c_str(), X_OK) == 0) return nova_str(full);
#endif
                }
            }
            return nova_null(); });
        def(P, "Pid", [](ValVec, auto) -> Val {
#ifdef _WIN32
            return nova_num((double)GetCurrentProcessId());
#else
            return nova_num((double)getpid());
#endif
        });
    }

    // ═════════════════════════════════════════════════════════════════════════
    //  Std.OS
    // ═════════════════════════════════════════════════════════════════════════
    static std::string readFileStr(const std::string &p)
    {
        std::ifstream f(p, std::ios::binary);
        std::stringstream ss;
        ss << f.rdbuf();
        return ss.str();
    }

    static std::string runCapture(const std::vector<std::string> &argv, const std::string &input = "")
    {
        SpawnOpts o;
        o.argv = argv;
        o.err = "null";
        Proc p;
        std::string err;
        if (!startProc(o, p, err)) return "";
        std::string out;
        std::thread tIn([&] { if (!input.empty()) writeAll(p.in, input.data(), input.size()); closeH(p.in); });
        char b[4096];
        while (p.out != BAD) { long n = readSome(p.out, b, sizeof b); if (n <= 0) break; out.append(b, (size_t)n); }
        tIn.join();
        p.wait(5000);
        return out;
    }

    static std::string envOr(const char *k, const std::string &d = "") { const char *v = std::getenv(k); return v ? v : d; }

    static void regOSImpl(StdCtx &c)
    {
        Val O = ns(c, "OS");
        auto fail = c.fail;
#ifdef _WIN32
        const char *platform = "windows";
        const char *eol = "\r\n";
#elif defined(__APPLE__)
        const char *platform = "macos";
        const char *eol = "\n";
#else
        const char *platform = "linux";
        const char *eol = "\n";
#endif
        put(O, "platform", platform);
        put(O, "eol", eol);
        put(O, "pathSeparator", platform == std::string("windows") ? "\\" : "/");
        put(O, "delimiter", platform == std::string("windows") ? ";" : ":");
        def(O, "arch", [](ValVec, auto) -> Val {
#if defined(__x86_64__) || defined(_M_X64)
            return nova_str("x64");
#elif defined(__aarch64__) || defined(_M_ARM64)
            return nova_str("arm64");
#elif defined(__i386__) || defined(_M_IX86)
            return nova_str("x86");
#elif defined(__arm__)
            return nova_str("arm");
#else
            return nova_str("unknown");
#endif
        });
        def(O, "hostname", [](ValVec, auto) -> Val {
#ifdef _WIN32
            char b[MAX_COMPUTERNAME_LENGTH + 1]; DWORD n = sizeof b;
            return nova_str(GetComputerNameA(b, &n) ? std::string(b, n) : "");
#else
            char b[256] = {0};
            gethostname(b, sizeof b - 1);
            return nova_str(b);
#endif
        });
        def(O, "username", [](ValVec, auto) -> Val {
#ifdef _WIN32
            char b[UNLEN + 1]; DWORD n = sizeof b;
            return nova_str(GetUserNameA(b, &n) ? std::string(b) : envOr("USERNAME"));
#else
            struct passwd *pw = getpwuid(getuid());
            return nova_str(pw ? pw->pw_name : envOr("USER"));
#endif
        });
        def(O, "homeDir", [](ValVec, auto) -> Val {
#ifdef _WIN32
            std::string h = envOr("USERPROFILE");
#else
            std::string h = envOr("HOME");
            if (h.empty()) { struct passwd *pw = getpwuid(getuid()); if (pw) h = pw->pw_dir; }
#endif
            return nova_str(h); });
        def(O, "tempDir", [](ValVec, auto) -> Val {
#ifdef _WIN32
            char b[MAX_PATH + 1]; DWORD n = GetTempPathA(sizeof b, b);
            std::string t(b, n);
            while (t.size() > 3 && (t.back() == '\\' || t.back() == '/')) t.pop_back();
            return nova_str(t);
#else
            std::string t = envOr("TMPDIR", "/tmp");
            while (t.size() > 1 && t.back() == '/') t.pop_back();
            return nova_str(t);
#endif
        });
        def(O, "release", [](ValVec, auto) -> Val {
#ifdef _WIN32
            return nova_str("");
#else
            struct utsname u; return nova_str(uname(&u) == 0 ? u.release : "");
#endif
        });
        def(O, "kernel", [](ValVec, auto) -> Val {
#ifdef _WIN32
            return nova_str("Windows_NT");
#else
            struct utsname u; return nova_str(uname(&u) == 0 ? u.sysname : "");
#endif
        });
        def(O, "uptime", [](ValVec, auto) -> Val {
#ifdef _WIN32
            return nova_num((double)GetTickCount64() / 1000.0);
#elif defined(__APPLE__)
            struct timeval bt; size_t sz = sizeof bt; int mib[2] = {CTL_KERN, KERN_BOOTTIME};
            if (sysctl(mib, 2, &bt, &sz, nullptr, 0) == 0) return nova_num((double)(time(nullptr) - bt.tv_sec));
            return nova_num(0);
#else
            struct sysinfo si; return nova_num(sysinfo(&si) == 0 ? (double)si.uptime : 0);
#endif
        });
        def(O, "cpuCount", [](ValVec, auto) -> Val { unsigned n = std::thread::hardware_concurrency(); return nova_num(n ? n : 1); });
        def(O, "cpuModel", [](ValVec, auto) -> Val {
#ifdef __linux__
            std::stringstream ss(readFileStr("/proc/cpuinfo"));
            std::string line;
            while (std::getline(ss, line)) if (line.compare(0, 10, "model name") == 0) { size_t p = line.find(':'); if (p != std::string::npos) { size_t s = line.find_first_not_of(" \t", p + 1); return nova_str(s == std::string::npos ? "" : line.substr(s)); } }
#elif defined(__APPLE__)
            char b[256]; size_t sz = sizeof b;
            if (sysctlbyname("machdep.cpu.brand_string", b, &sz, nullptr, 0) == 0) return nova_str(b);
#elif defined(_WIN32)
            return nova_str(envOr("PROCESSOR_IDENTIFIER"));
#endif
            return nova_str(""); });
        def(O, "totalMemory", [](ValVec, auto) -> Val {
#ifdef _WIN32
            MEMORYSTATUSEX m{sizeof m}; GlobalMemoryStatusEx(&m); return nova_num((double)m.ullTotalPhys);
#elif defined(__APPLE__)
            int64_t v = 0; size_t sz = sizeof v; sysctlbyname("hw.memsize", &v, &sz, nullptr, 0); return nova_num((double)v);
#else
            struct sysinfo si; return nova_num(sysinfo(&si) == 0 ? (double)si.totalram * si.mem_unit : 0);
#endif
        });
        def(O, "freeMemory", [](ValVec, auto) -> Val {
#ifdef _WIN32
            MEMORYSTATUSEX m{sizeof m}; GlobalMemoryStatusEx(&m); return nova_num((double)m.ullAvailPhys);
#elif defined(__APPLE__)
            vm_statistics64_data_t vs; mach_msg_type_number_t cnt = HOST_VM_INFO64_COUNT;
            if (host_statistics64(mach_host_self(), HOST_VM_INFO64, (host_info64_t)&vs, &cnt) == KERN_SUCCESS) return nova_num((double)vs.free_count * (double)vm_page_size);
            return nova_num(0);
#else
            std::stringstream ss(readFileStr("/proc/meminfo"));
            std::string k; double v; std::string unit;
            while (ss >> k >> v >> unit) if (k == "MemAvailable:") return nova_num(v * 1024);
            struct sysinfo si; return nova_num(sysinfo(&si) == 0 ? (double)si.freeram * si.mem_unit : 0);
#endif
        });
        def(O, "loadavg", [](ValVec, auto) -> Val {
#ifdef _WIN32
            return nova_arr({nova_num(0), nova_num(0), nova_num(0)});
#else
            double l[3] = {0, 0, 0}; getloadavg(l, 3);
            return nova_arr({nova_num(l[0]), nova_num(l[1]), nova_num(l[2])});
#endif
        });
        def(O, "isWindows", [platform](ValVec, auto) -> Val { return nova_bool(std::string(platform) == "windows"); });
        def(O, "isMac", [platform](ValVec, auto) -> Val { return nova_bool(std::string(platform) == "macos"); });
        def(O, "isLinux", [platform](ValVec, auto) -> Val { return nova_bool(std::string(platform) == "linux"); });
        def(O, "env", [](ValVec, auto) -> Val {
            Val o = nova_obj();
#ifdef _WIN32
            // _environ (not GetEnvironmentStrings: that name is remapped to the W variant when UNICODE is defined)
            for (char **e = _environ; e && *e; e++) { std::string kv = *e; size_t eq = kv.find('=', 1); if (eq != std::string::npos) o->obj->set(kv.substr(0, eq), nova_str(kv.substr(eq + 1))); }
#else
            for (char **e = environ; e && *e; e++) { std::string kv = *e; size_t eq = kv.find('='); if (eq != std::string::npos) o->obj->set(kv.substr(0, eq), nova_str(kv.substr(eq + 1))); }
#endif
            return o; });
        // info() -> everything at once
        def(O, "info", [O, exe = c.exe](ValVec, auto cs) -> Val {
            Val r = nova_obj();
            for (const char *k : {"hostname", "username", "arch", "release", "kernel", "cpuModel", "cpuCount", "totalMemory", "freeMemory", "uptime", "homeDir", "tempDir"})
            {
                Val f = O->obj->get(k);
                put(r, k, exe->callFunction(f, {}, cs));
            }
            put(r, "platform", O->obj->get("platform"));
            return r; });

        // ── desktop helpers (shell out to the platform's tools) ──────────────────
        def(O, "clipboardRead", [fail](ValVec, auto) -> Val {
#if defined(_WIN32)
            return nova_str(runCapture({"powershell", "-NoProfile", "-Command", "Get-Clipboard -Raw"}));
#elif defined(__APPLE__)
            return nova_str(runCapture({"pbpaste"}));
#else
            for (auto &cmd : std::vector<std::vector<std::string>>{{"wl-paste", "-n"}, {"xclip", "-selection", "clipboard", "-o"}, {"xsel", "-b", "-o"}})
            { SpawnOpts t; t.argv = cmd; Proc p; std::string e; if (startProc(t, p, e)) { std::string out = runCapture(cmd); return nova_str(out); } }
            fail("Std.OS.clipboardRead: no clipboard tool found (install wl-clipboard, xclip or xsel)");
            return nova_null();
#endif
        });
        def(O, "clipboardWrite", [fail](ValVec a, auto) -> Val {
            std::string text = str(a, 0);
#if defined(_WIN32)
            runCapture({"clip"}, text);
            return nova_bool(true);
#elif defined(__APPLE__)
            runCapture({"pbcopy"}, text);
            return nova_bool(true);
#else
            for (auto &cmd : std::vector<std::vector<std::string>>{{"wl-copy"}, {"xclip", "-selection", "clipboard"}, {"xsel", "-b", "-i"}})
            {
                SpawnOpts t; t.argv = cmd; t.out = "null"; t.err = "null";
                Proc p; std::string e;
                if (!startProc(t, p, e)) continue;
                writeAll(p.in, text.data(), text.size());
                closeH(p.in);
                p.wait(3000);
                return nova_bool(true);
            }
            fail("Std.OS.clipboardWrite: no clipboard tool found (install wl-clipboard, xclip or xsel)");
            return nova_null();
#endif
        });
        // open(target) — default application / browser for a file or URL
        def(O, "open", [](ValVec a, auto) -> Val {
            std::string t = str(a, 0);
            SpawnOpts o;
#if defined(_WIN32)
            o.argv = {"cmd", "/C", "start", "", t};
#elif defined(__APPLE__)
            o.argv = {"open", t};
#else
            o.argv = {"xdg-open", t};
#endif
            o.in = o.out = o.err = "null";
            auto p = std::make_shared<Proc>();
            std::string e;
            if (!startProc(o, *p, e)) return nova_bool(false);
#ifndef _WIN32
            // detach: reap in the background so we neither block nor leave a zombie
            std::thread([p] { p->wait(60000); }).detach();
#endif
            return nova_bool(true); });
        def(O, "notify", [](ValVec a, auto) -> Val {
            std::string title = str(a, 0, "Notification"), body = str(a, 1);
            auto q = [](std::string s) { std::string o; for (char c : s) { if (c == '"' || c == '\\') o += '\\'; o += c; } return o; };
#if defined(__APPLE__)
            runCapture({"osascript", "-e", "display notification \"" + q(body) + "\" with title \"" + q(title) + "\""});
            return nova_bool(true);
#elif defined(_WIN32)
            return nova_bool(false);
#else
            if (runCapture({"sh", "-c", "command -v notify-send"}).empty()) return nova_bool(false);
            runCapture({"notify-send", title, body});
            return nova_bool(true);
#endif
        });
        def(O, "beep", [](ValVec, auto) -> Val { std::cout << '\a' << std::flush; return nova_null(); });
    }

    void regProcess(StdCtx &c) { regSpawn(c); }
    void regOS(StdCtx &c) { regOSImpl(c); }
} // namespace novac
