// Std.InputMgr — interactive terminal input (restored from the old Bstd library):
//   prompt(message, {password, historyKey, highlight, placeholder, mask})  line editor with history,
//                                                                          syntax highlighting, masked input
//   promptPassword(message)    masked input
//   list(items, {multi, label})  arrow-key picker (Space toggles when multi)
//   repl({prompt, banner, historyKey, highlight, eval})  tiny REPL driven by a Nova function
//   highlight(theme, text), SyntaxHighlight.{list,get,highlight}
//   history.{load,save,push,clear,keys}   persistent named histories (".nova.history.<name>" files)
#include "std_ext.h"
#include "../vm/vm.h"
#include <algorithm>
#include <cctype>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <functional>
#include <iostream>
#include <map>
#include <unordered_map>
#include <unordered_set>

#ifdef _WIN32
#include <conio.h>
#include <io.h>
#define IM_ISATTY _isatty
#define IM_STDIN _fileno(stdin)
#else
#include <termios.h>
#include <unistd.h>
#define IM_ISATTY isatty
#define IM_STDIN STDIN_FILENO
#endif

namespace novac
{
    using namespace sx;
    namespace fs = std::filesystem;

    namespace
    {
        // ── history ─────────────────────────────────────────────────────────
        const std::string HISTORY_PREFIX = ".nova.history.";
        std::unordered_map<std::string, std::vector<std::string>> histCache;

        std::vector<std::string> histLoad(const std::string &name)
        {
            auto it = histCache.find(name);
            if (it != histCache.end()) return it->second;
            std::vector<std::string> arr;
            std::ifstream f(HISTORY_PREFIX + name);
            std::string line;
            while (std::getline(f, line))
                if (!line.empty()) arr.push_back(line);
            histCache[name] = arr;
            return arr;
        }
        void histSave(const std::string &name, const std::vector<std::string> &arr)
        {
            histCache[name] = arr;
            std::ofstream f(HISTORY_PREFIX + name);
            for (auto &e : arr) f << e << "\n";
        }
        void histPush(const std::string &name, const std::string &entry)
        {
            if (entry.empty() || std::all_of(entry.begin(), entry.end(), [](unsigned char c) { return std::isspace(c); })) return;
            auto arr = histLoad(name);
            auto it = std::find(arr.rbegin(), arr.rend(), entry);
            if (it != arr.rend()) arr.erase((it + 1).base());
            arr.push_back(entry);
            if (arr.size() > 500) arr.erase(arr.begin(), arr.begin() + (std::ptrdiff_t)(arr.size() - 500));
            histSave(name, arr);
        }
        std::vector<std::string> histKeys()
        {
            std::vector<std::string> ks;
            std::error_code ec;
            for (fs::directory_iterator it(".", ec), end; !ec && it != end; it.increment(ec))
            {
                std::string fn = it->path().filename().string();
                if (fn.rfind(HISTORY_PREFIX, 0) == 0) ks.push_back(fn.substr(HISTORY_PREFIX.size()));
            }
            std::sort(ks.begin(), ks.end());
            return ks;
        }

        // ── syntax highlighting ─────────────────────────────────────────────
        using Highlighter = std::function<std::string(const std::string &)>;
        std::map<std::string, Highlighter> registry;

        std::string paint(const char *c, const std::string &s) { return std::string(c) + s + "\x1b[0m"; }

        void initHighlighters()
        {
            if (!registry.empty()) return;
            static const std::unordered_set<std::string> KEYWORDS = {
                "var", "let", "const", "class", "if", "else", "for", "repeat", "unless", "until", "throw", "try", "catch",
                "finally", "function", "return", "give", "yield", "goback", "async", "await", "do", "while", "block",
                "switch", "case", "default", "break", "continue", "of", "each", "match", "as", "emit", "on", "new",
                "extends", "import", "export", "namespace", "type", "struct", "interface", "enum", "trait", "impl", "get",
                "set", "perform", "handle", "defer", "run", "and", "or", "not", "in", "true", "false", "null"};
            const char *KC = "\x1b[35m", *SC = "\x1b[32m", *NC = "\x1b[33m", *CC = "\x1b[90m", *IC = "\x1b[36m", *OC = "\x1b[37m";

            Highlighter nova = [=](const std::string &line) {
                std::string out;
                size_t i = 0;
                while (i < line.size())
                {
                    unsigned char ch = (unsigned char)line[i];
                    if (line[i] == '/' && i + 1 < line.size() && (line[i + 1] == '/' || line[i + 1] == '!'))
                    { out += paint(CC, line.substr(i)); break; }
                    bool fstr = line[i] == 'f' && i + 1 < line.size() && (line[i + 1] == '"' || line[i + 1] == '\'');
                    if (line[i] == '"' || line[i] == '\'' || fstr)
                    {
                        size_t start = i;
                        if (fstr) i++;
                        char q = line[i];
                        size_t j = i + 1;
                        while (j < line.size() && line[j] != q) { if (line[j] == '\\') j++; j++; }
                        size_t end = std::min(j + 1, line.size());
                        out += paint(SC, line.substr(start, end - start));
                        i = end;
                        continue;
                    }
                    if (std::isdigit(ch))
                    {
                        size_t j = i;
                        while (j < line.size() && (std::isalnum((unsigned char)line[j]) || line[j] == '.' || line[j] == '_')) j++;
                        out += paint(NC, line.substr(i, j - i));
                        i = j;
                        continue;
                    }
                    if (std::isalpha(ch) || ch == '_')
                    {
                        size_t j = i;
                        while (j < line.size() && (std::isalnum((unsigned char)line[j]) || line[j] == '_')) j++;
                        std::string w = line.substr(i, j - i);
                        out += KEYWORDS.count(w) ? paint(KC, w) : paint(IC, w);
                        i = j;
                        continue;
                    }
                    if (ch >= 0x80) { out += line[i++]; continue; }
                    out += paint(OC, std::string(1, line[i]));
                    i++;
                }
                return out;
            };
            registry["novac"] = registry["nova"] = nova;

            registry["json"] = [=](const std::string &line) {
                std::string out;
                size_t i = 0;
                while (i < line.size())
                {
                    if (line[i] == '"')
                    {
                        size_t j = i + 1;
                        while (j < line.size() && line[j] != '"') { if (line[j] == '\\') j++; j++; }
                        size_t end = std::min(j + 1, line.size());
                        out += paint(SC, line.substr(i, end - i));
                        i = end;
                        continue;
                    }
                    if (std::isdigit((unsigned char)line[i]) || (line[i] == '-' && i + 1 < line.size() && std::isdigit((unsigned char)line[i + 1])))
                    {
                        size_t j = i + 1;
                        while (j < line.size() && (std::isdigit((unsigned char)line[j]) || strchr(".eE+-", line[j]))) j++;
                        out += paint(NC, line.substr(i, j - i));
                        i = j;
                        continue;
                    }
                    bool kw = false;
                    for (const char *w : {"true", "false", "null"})
                    {
                        size_t n = std::strlen(w);
                        if (line.compare(i, n, w) == 0) { out += paint(KC, w); i += n; kw = true; break; }
                    }
                    if (kw) continue;
                    out += line[i++];
                }
                return out;
            };
            registry["shell"] = registry["bash"] = [=](const std::string &line) {
                return (!line.empty() && line[0] == '#') ? paint(CC, line) : line;
            };
        }
        std::string highlightText(const std::string &name, const std::string &text)
        {
            initHighlighters();
            auto it = registry.find(name);
            return it == registry.end() ? text : it->second(text);
        }

        // ── raw key reading ─────────────────────────────────────────────────
        enum Key { K_CHAR = 0, K_ENTER, K_BACKSPACE, K_UP, K_DOWN, K_LEFT, K_RIGHT, K_HOME, K_END, K_DELETE, K_EOF, K_INTERRUPT, K_OTHER };
        struct KeyEvent { Key key = K_OTHER; std::string text; };

#ifndef _WIN32
        struct RawMode
        {
            termios old{};
            bool active = false;
            RawMode()
            {
                if (!isatty(STDIN_FILENO)) return;
                tcgetattr(STDIN_FILENO, &old);
                termios t = old;
                t.c_lflag &= ~(ICANON | ECHO);
                t.c_cc[VMIN] = 1;
                t.c_cc[VTIME] = 0;
                tcsetattr(STDIN_FILENO, TCSANOW, &t);
                active = true;
            }
            ~RawMode() { if (active) tcsetattr(STDIN_FILENO, TCSANOW, &old); }
        };
        int rawGet() { unsigned char c; return read(STDIN_FILENO, &c, 1) == 1 ? c : -1; }
        bool rawReady()
        {
            fd_set s; FD_ZERO(&s); FD_SET(STDIN_FILENO, &s);
            timeval tv{0, 30000};
            return select(STDIN_FILENO + 1, &s, nullptr, nullptr, &tv) > 0;
        }
#else
        struct RawMode { };
        int rawGet() { return _getch(); }
        bool rawReady() { return _kbhit() != 0; }
#endif

        KeyEvent readKey()
        {
            KeyEvent e;
            int c = rawGet();
            if (c < 0) { e.key = K_EOF; return e; }
#ifdef _WIN32
            if (c == 0 || c == 224)
            {
                int c2 = rawGet();
                switch (c2) {
                case 72: e.key = K_UP; break; case 80: e.key = K_DOWN; break;
                case 75: e.key = K_LEFT; break; case 77: e.key = K_RIGHT; break;
                case 71: e.key = K_HOME; break; case 79: e.key = K_END; break;
                case 83: e.key = K_DELETE; break; default: e.key = K_OTHER; }
                return e;
            }
#endif
            if (c == '\r' || c == '\n') { e.key = K_ENTER; return e; }
            if (c == 127 || c == 8) { e.key = K_BACKSPACE; return e; }
            if (c == 3) { e.key = K_INTERRUPT; return e; }
            if (c == 4) { e.key = K_EOF; return e; }
            if (c == 27)
            {
                if (!rawReady()) { e.key = K_OTHER; return e; }
                int c2 = rawGet();
                if (c2 == '[' || c2 == 'O')
                {
                    int c3 = rawGet();
                    switch (c3) {
                    case 'A': e.key = K_UP; return e; case 'B': e.key = K_DOWN; return e;
                    case 'C': e.key = K_RIGHT; return e; case 'D': e.key = K_LEFT; return e;
                    case 'H': e.key = K_HOME; return e; case 'F': e.key = K_END; return e;
                    case '3': rawGet(); e.key = K_DELETE; return e;
                    case '1': case '7': rawGet(); e.key = K_HOME; return e;
                    case '4': case '8': rawGet(); e.key = K_END; return e;
                    default: e.key = K_OTHER; return e; }
                }
                e.key = K_OTHER;
                return e;
            }
            if (c >= 32)
            {
                // gather the rest of a UTF-8 sequence
                int extra = c < 0x80 ? 0 : (c >> 5) == 6 ? 1 : (c >> 4) == 14 ? 2 : (c >> 3) == 30 ? 3 : 0;
                e.key = K_CHAR;
                e.text = std::string(1, (char)c);
                for (int i = 0; i < extra; i++) { int n = rawGet(); if (n < 0) break; e.text += (char)n; }
                return e;
            }
            e.key = K_OTHER;
            return e;
        }

        size_t utf8Len(const std::string &s)
        {
            size_t n = 0;
            for (unsigned char c : s) if ((c & 0xC0) != 0x80) n++;
            return n;
        }
        // erase the last UTF-8 character
        void popChar(std::string &s)
        {
            while (!s.empty() && ((unsigned char)s.back() & 0xC0) == 0x80) s.pop_back();
            if (!s.empty()) s.pop_back();
        }

        struct PromptOpts
        {
            bool password = false;
            std::string mask = "•";
            std::string historyKey;
            std::string highlight;
            std::string placeholder;
        };

        // returns false when the user pressed Ctrl-D on an empty line / input hit EOF
        bool promptLine(const std::string &message, const PromptOpts &o, std::string &result)
        {
            std::cout << message << std::flush;
            if (!IM_ISATTY(IM_STDIN))
            {
                // piped input: plain line read
                if (!std::getline(std::cin, result)) { result.clear(); return false; }
                if (!result.empty() && result.back() == '\r') result.pop_back();
                return true;
            }
            std::vector<std::string> hist = o.historyKey.empty() ? std::vector<std::string>{} : histLoad(o.historyKey);
            int histIdx = (int)hist.size();
            std::string buf, saved;
            RawMode raw;
            auto redraw = [&]() {
                std::cout << '\r' << "\x1b[2K" << message;
                if (o.password)
                {
                    for (size_t i = 0, n = utf8Len(buf); i < n; i++) std::cout << o.mask;
                }
                else if (buf.empty() && !o.placeholder.empty())
                    std::cout << "\x1b[90m" << o.placeholder << "\x1b[0m\r\x1b[" << utf8Len(message) << "C";
                else if (!o.highlight.empty())
                    std::cout << highlightText(o.highlight, buf);
                else
                    std::cout << buf;
                std::cout << std::flush;
            };
            redraw();
            bool ok = true;
            for (;;)
            {
                KeyEvent k = readKey();
                if (k.key == K_ENTER) { std::cout << "\n"; break; }
                if (k.key == K_EOF) { std::cout << "\n"; ok = !buf.empty(); break; }
                if (k.key == K_INTERRUPT) { std::cout << "^C\n"; raw.~RawMode(); std::exit(130); }
                if (k.key == K_BACKSPACE) { if (!buf.empty()) { popChar(buf); redraw(); } continue; }
                if (k.key == K_UP && !hist.empty())
                {
                    if (histIdx == (int)hist.size()) saved = buf;
                    if (histIdx > 0) { histIdx--; buf = hist[(size_t)histIdx]; redraw(); }
                    continue;
                }
                if (k.key == K_DOWN)
                {
                    if (histIdx < (int)hist.size())
                    {
                        histIdx++;
                        buf = histIdx == (int)hist.size() ? saved : hist[(size_t)histIdx];
                        redraw();
                    }
                    continue;
                }
                if (k.key == K_CHAR) { buf += k.text; redraw(); }
            }
            if (!o.password && !o.historyKey.empty() && !buf.empty()) histPush(o.historyKey, buf);
            result = buf;
            return ok;
        }

        struct ListItem { std::string value; int index; };
        std::vector<ListItem> pickList(const std::vector<std::string> &items, bool multi, const std::string &label)
        {
            if (items.empty()) return {};
            if (!label.empty()) std::cout << label << "\n";
            if (!IM_ISATTY(IM_STDIN))
            {
                // piped input: read an index (1-based) from a line, default first
                std::string line;
                std::getline(std::cin, line);
                int idx = std::atoi(line.c_str()) - 1;
                if (idx < 0 || idx >= (int)items.size()) idx = 0;
                return {{items[(size_t)idx], idx}};
            }
            const std::string pointer = "❯ ", color = "\x1b[34m", hiColor = "\x1b[32m", reset = "\x1b[0m";
            int cursor = 0;
            std::vector<int> selected;
            auto draw = [&](bool first) {
                if (!first) std::cout << "\x1b[" << items.size() << "A";
                for (size_t i = 0; i < items.size(); i++)
                {
                    bool hi = (int)i == cursor;
                    bool sel = std::find(selected.begin(), selected.end(), (int)i) != selected.end();
                    std::cout << "\r\x1b[2K" << (hi ? hiColor : color) << (hi ? pointer : "  ");
                    if (multi) std::cout << (sel ? "[x] " : "[ ] ");
                    std::cout << items[i] << reset << "\n";
                }
                std::cout << std::flush;
            };
            RawMode raw;
            std::cout << "\x1b[?25l";
            draw(true);
            for (;;)
            {
                KeyEvent k = readKey();
                if (k.key == K_ENTER) break;
                if (k.key == K_INTERRUPT || k.key == K_EOF) { std::cout << "\x1b[?25h\n"; raw.~RawMode(); std::exit(130); }
                if (k.key == K_UP && cursor > 0) { cursor--; draw(false); }
                else if (k.key == K_DOWN && cursor < (int)items.size() - 1) { cursor++; draw(false); }
                else if (k.key == K_CHAR && k.text == " " && multi)
                {
                    auto it = std::find(selected.begin(), selected.end(), cursor);
                    if (it != selected.end()) selected.erase(it); else selected.push_back(cursor);
                    draw(false);
                }
                else if (k.key == K_CHAR && (k.text == "k")) { if (cursor > 0) { cursor--; draw(false); } }
                else if (k.key == K_CHAR && (k.text == "j")) { if (cursor < (int)items.size() - 1) { cursor++; draw(false); } }
            }
            std::cout << "\x1b[?25h" << std::flush;
            if (multi)
            {
                std::sort(selected.begin(), selected.end());
                std::vector<ListItem> out;
                for (int i : selected) out.push_back({items[(size_t)i], i});
                if (out.empty()) out.push_back({items[(size_t)cursor], cursor});
                return out;
            }
            return {{items[(size_t)cursor], cursor}};
        }

        PromptOpts optsFrom(const Val &o)
        {
            PromptOpts p;
            if (!o || !o.isObject()) return p;
            p.password = optBool(o, "password", false);
            p.historyKey = optStr(o, "historyKey", "");
            p.highlight = optStr(o, "highlight", "");
            p.placeholder = optStr(o, "placeholder", "");
            std::string m = optStr(o, "mask", "");
            if (!m.empty()) p.mask = m;
            return p;
        }
    } // namespace

    void regInputMgr(StdCtx &c)
    {
        Val IM = ns(c, "InputMgr");
        Executor *exe = c.exe;

        def(IM, "prompt", [](ValVec a, auto) -> Val {
            std::string msg = a.empty() ? "> " : a[0].asString();
            PromptOpts o = optsFrom(a.size() > 1 ? a[1] : Val(nullptr));
            std::string line;
            promptLine(msg, o, line);
            return nova_str(line);
        });
        def(IM, "promptPassword", [](ValVec a, auto) -> Val {
            std::string msg = a.empty() ? "Password: " : a[0].asString();
            PromptOpts o;
            o.password = true;
            std::string line;
            promptLine(msg, o, line);
            return nova_str(line);
        });
        def(IM, "list", [](ValVec a, auto) -> Val {
            if (a.empty() || !a[0].isArray()) return nova_null();
            std::vector<std::string> items;
            for (auto &v : a[0]->arr->inner) items.push_back(v.asString());
            bool multi = a.size() > 1 && optBool(a[1], "multi", false);
            std::string label = a.size() > 1 ? optStr(a[1], "label", "") : "";
            auto res = pickList(items, multi, label);
            if (res.empty()) return nova_null();
            auto mk = [](const ListItem &it) {
                Val o = nova_obj();
                o->obj->set("value", nova_str(it.value));
                o->obj->set("index", nova_num(it.index));
                return o;
            };
            if (!multi) return mk(res[0]);
            ValVec out;
            for (auto &r : res) out.push_back(mk(r));
            return nova_arr(out);
        });
        def(IM, "repl", [exe](ValVec a, auto cs) -> Val {
            std::string promptStr = "> ", banner, histKey = "repl", hl;
            Val evalFn;
            if (!a.empty() && a[0].isObject())
            {
                promptStr = optStr(a[0], "prompt", promptStr);
                banner = optStr(a[0], "banner", "");
                histKey = optStr(a[0], "historyKey", histKey);
                hl = optStr(a[0], "highlight", "");
                Val ef = a[0]->obj->get("eval");
                if (ef && ef.isFunction()) evalFn = ef;
            }
            if (!banner.empty()) std::cout << banner << "\n";
            for (;;)
            {
                PromptOpts o;
                o.historyKey = histKey;
                o.highlight = hl;
                std::string line;
                bool ok = promptLine(promptStr, o, line);
                size_t b = line.find_first_not_of(" \t");
                std::string t = b == std::string::npos ? "" : line.substr(b);
                while (!t.empty() && std::isspace((unsigned char)t.back())) t.pop_back();
                if (!ok && t.empty()) break;
                if (t.empty()) continue;
                if (t == "exit" || t == "quit" || t == ".q") break;
                if (evalFn)
                {
                    try
                    {
                        Val out = exe->callFunction(evalFn, {nova_str(t)}, cs);
                        if (out && !out.isNull()) std::cout << exe->stringify(out) << "\n";
                    }
                    catch (std::exception &e) { std::cout << "\x1b[31mError: " << e.what() << "\x1b[0m\n"; }
                }
            }
            return nova_null();
        });
        def(IM, "highlight", [](ValVec a, auto) -> Val {
            if (a.size() < 2) return a.empty() ? nova_str("") : a[0];
            return nova_str(highlightText(a[0].asString(), a[1].asString()));
        });

        Val SH = subns(IM, "SyntaxHighlight");
        def(SH, "highlight", [](ValVec a, auto) -> Val {
            if (a.size() < 2) return a.empty() ? nova_str("") : a[0];
            return nova_str(highlightText(a[0].asString(), a[1].asString()));
        });
        def(SH, "list", [](ValVec, auto) -> Val {
            initHighlighters();
            ValVec out;
            for (auto &kv : registry) out.push_back(nova_str(kv.first));
            return nova_arr(out);
        });
        def(SH, "get", [](ValVec a, auto) -> Val {
            initHighlighters();
            return nova_bool(!a.empty() && registry.count(a[0].asString()));
        });

        Val H = subns(IM, "history");
        def(H, "load", [](ValVec a, auto) -> Val {
            ValVec out;
            if (!a.empty()) for (auto &s : histLoad(a[0].asString())) out.push_back(nova_str(s));
            return nova_arr(out);
        });
        def(H, "save", [](ValVec a, auto) -> Val {
            if (a.size() < 2 || !a[1].isArray()) return nova_null();
            std::vector<std::string> arr;
            for (auto &v : a[1]->arr->inner) arr.push_back(v.asString());
            histSave(a[0].asString(), arr);
            return nova_null();
        });
        def(H, "push", [](ValVec a, auto) -> Val {
            if (a.size() >= 2) histPush(a[0].asString(), a[1].asString());
            return nova_null();
        });
        def(H, "clear", [](ValVec a, auto) -> Val {
            if (!a.empty()) histSave(a[0].asString(), {});
            return nova_null();
        });
        def(H, "keys", [](ValVec, auto) -> Val {
            ValVec out;
            for (auto &k : histKeys()) out.push_back(nova_str(k));
            return nova_arr(out);
        });
    }
} // namespace novac
