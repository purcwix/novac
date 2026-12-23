// Developer tooling: Std.Color, Std.Log, Std.Test, Std.Args, Std.Prompt, Std.Template, Std.Semver
#include "std_ext.h"
#include "../vm/vm.h"
#include "../runtime/utf8.h"
#include <algorithm>
#include <chrono>
#include <cmath>
#include <ctime>
#include <fstream>
#include <iostream>
#include <map>
#include <sstream>
#ifdef _WIN32
#include <io.h>
#include <windows.h>
#define NOVA_ISATTY _isatty
#define NOVA_FILENO _fileno
#else
#include <unistd.h>
#include <termios.h>
#define NOVA_ISATTY isatty
#define NOVA_FILENO fileno
#endif

namespace novac
{
    using namespace sx;

    // ═════════════════════════════════════════════════════════════════════════
    //  Color
    // ═════════════════════════════════════════════════════════════════════════
    static int colorMode = -1; // -1 auto, 0 off, 1 on

    static bool colorsOn()
    {
        if (colorMode >= 0) return colorMode == 1;
        if (std::getenv("NO_COLOR")) return false;
        if (std::getenv("FORCE_COLOR")) return true;
        return NOVA_ISATTY(NOVA_FILENO(stdout)) != 0;
    }

    static std::string wrap(const std::string &text, const std::string &open, const std::string &close)
    {
        if (!colorsOn()) return text;
        return "\x1b[" + open + "m" + text + "\x1b[" + close + "m";
    }

    static std::string stripAnsi(const std::string &s)
    {
        std::string o;
        for (size_t i = 0; i < s.size(); i++)
        {
            if (s[i] == '\x1b' && i + 1 < s.size() && s[i + 1] == '[')
            {
                i += 2;
                while (i < s.size() && !(s[i] >= '@' && s[i] <= '~')) i++;
            }
            else o += s[i];
        }
        return o;
    }

    static bool parseHex(const std::string &h, int &r, int &g, int &b)
    {
        std::string x = h;
        if (!x.empty() && x[0] == '#') x = x.substr(1);
        if (x.size() == 3) x = std::string(2, x[0]) + std::string(2, x[1]) + std::string(2, x[2]);
        if (x.size() != 6) return false;
        for (char ch : x) if (!isxdigit((unsigned char)ch)) return false;
        r = std::stoi(x.substr(0, 2), nullptr, 16);
        g = std::stoi(x.substr(2, 2), nullptr, 16);
        b = std::stoi(x.substr(4, 2), nullptr, 16);
        return true;
    }

    static void regColor(StdCtx &c)
    {
        Val C = ns(c, "Color");
        auto fail = c.fail;
        struct S { const char *name; const char *open; const char *close; };
        static const S styles[] = {
            {"black", "30", "39"}, {"red", "31", "39"}, {"green", "32", "39"}, {"yellow", "33", "39"}, {"blue", "34", "39"},
            {"magenta", "35", "39"}, {"cyan", "36", "39"}, {"white", "37", "39"}, {"gray", "90", "39"},
            {"brightRed", "91", "39"}, {"brightGreen", "92", "39"}, {"brightYellow", "93", "39"}, {"brightBlue", "94", "39"},
            {"brightMagenta", "95", "39"}, {"brightCyan", "96", "39"}, {"brightWhite", "97", "39"},
            {"bgBlack", "40", "49"}, {"bgRed", "41", "49"}, {"bgGreen", "42", "49"}, {"bgYellow", "43", "49"}, {"bgBlue", "44", "49"},
            {"bgMagenta", "45", "49"}, {"bgCyan", "46", "49"}, {"bgWhite", "47", "49"},
            {"bold", "1", "22"}, {"dim", "2", "22"}, {"italic", "3", "23"}, {"underline", "4", "24"}, {"inverse", "7", "27"},
            {"strikethrough", "9", "29"},
        };
        for (auto &st : styles)
        {
            S s = st;
            def(C, s.name, [s](ValVec a, auto) -> Val { return nova_str(wrap(str(a, 0), s.open, s.close)); });
        }
        // style(text, ["bold", "red"])
        def(C, "style", [fail](ValVec a, auto) -> Val {
            std::string t = str(a, 0);
            if (a.size() > 1 && a[1].isArray())
                for (auto it = a[1]->arr->inner.rbegin(); it != a[1]->arr->inner.rend(); ++it)
                {
                    std::string n = it->asString();
                    bool found = false;
                    for (auto &s : styles) if (n == s.name) { t = wrap(t, s.open, s.close); found = true; break; }
                    if (!found) fail("Std.Color.style: unknown style '" + n + "'");
                }
            return nova_str(t); });
        def(C, "rgb", [](ValVec a, auto) -> Val {
            auto cl = [](double v) { return std::to_string((int)std::max(0.0, std::min(255.0, v))); };
            return nova_str(wrap(str(a, 3), "38;2;" + cl(num(a, 0)) + ";" + cl(num(a, 1)) + ";" + cl(num(a, 2)), "39")); });
        def(C, "bgRgb", [](ValVec a, auto) -> Val {
            auto cl = [](double v) { return std::to_string((int)std::max(0.0, std::min(255.0, v))); };
            return nova_str(wrap(str(a, 3), "48;2;" + cl(num(a, 0)) + ";" + cl(num(a, 1)) + ";" + cl(num(a, 2)), "49")); });
        def(C, "hex", [fail](ValVec a, auto) -> Val {
            int r, g, b;
            if (!parseHex(str(a, 0), r, g, b)) fail("Std.Color.hex: expected #rgb or #rrggbb");
            return nova_str(wrap(str(a, 1), "38;2;" + std::to_string(r) + ";" + std::to_string(g) + ";" + std::to_string(b), "39")); });
        def(C, "strip", [](ValVec a, auto) -> Val { return nova_str(stripAnsi(str(a, 0))); });
        // visible width of a string (ANSI codes ignored)
        def(C, "width", [](ValVec a, auto) -> Val { return nova_num((double)utf8::length(stripAnsi(str(a, 0)))); });
        def(C, "supportsColor", [](ValVec, auto) -> Val { return nova_bool(colorsOn()); });
        // setEnabled(true|false|null) — null goes back to auto-detect (tty, NO_COLOR, FORCE_COLOR)
        def(C, "setEnabled", [](ValVec a, auto) -> Val { colorMode = (a.empty() || a[0].isNull()) ? -1 : (a[0].asBool() ? 1 : 0); return nova_null(); });
    }

    // ═════════════════════════════════════════════════════════════════════════
    //  Log
    // ═════════════════════════════════════════════════════════════════════════
    namespace
    {
        const char *LEVELS[] = {"debug", "info", "warn", "error", "fatal"};

        int levelIndex(const std::string &n)
        {
            std::string l = toLowerAscii(n);
            if (l == "warning") l = "warn";
            for (int i = 0; i < 5; i++) if (l == LEVELS[i]) return i;
            if (l == "silent" || l == "off") return 99;
            return -1;
        }

        struct Logger
        {
            int level = 1;
            std::string name, format = "text", file, stream = "stderr";
            bool timestamps = true, colors = true;
            Val fields;
        };

        std::string isoNow()
        {
            auto now = std::chrono::system_clock::now();
            auto ms = std::chrono::duration_cast<std::chrono::milliseconds>(now.time_since_epoch()).count();
            time_t t = (time_t)(ms / 1000);
            struct tm g;
#ifdef _WIN32
            gmtime_s(&g, &t);
#else
            gmtime_r(&t, &g);
#endif
            char buf[40];
            snprintf(buf, sizeof buf, "%04d-%02d-%02dT%02d:%02d:%02d.%03dZ", g.tm_year + 1900, g.tm_mon + 1, g.tm_mday, g.tm_hour, g.tm_min, g.tm_sec, (int)(ms % 1000));
            return buf;
        }

        std::string jsonEsc(const std::string &s)
        {
            std::string o = "\"";
            for (unsigned char ch : s)
            {
                switch (ch)
                {
                case '"': o += "\\\""; break;
                case '\\': o += "\\\\"; break;
                case '\n': o += "\\n"; break;
                case '\r': o += "\\r"; break;
                case '\t': o += "\\t"; break;
                default:
                    if (ch < 0x20) { char b[8]; snprintf(b, sizeof b, "\\u%04x", ch); o += b; }
                    else o += (char)ch;
                }
            }
            return o + "\"";
        }
        std::string jsonVal(const Val &v, int depth = 0)
        {
            if (!v || v.isNull()) return "null";
            if (v.isBool()) return v.asBool() ? "true" : "false";
            if (v.isNumber()) { double d = v.asNumber(); return std::isfinite(d) ? v.asString() : "null"; }
            if (depth > 6) return jsonEsc(v.asString());
            if (v.isArray())
            {
                std::string o = "[";
                bool first = true;
                for (auto &e : v->arr->inner) { if (!first) o += ","; first = false; o += jsonVal(e, depth + 1); }
                return o + "]";
            }
            if (v.isObject())
            {
                auto ks = v->obj->keys();
                std::sort(ks.begin(), ks.end());
                std::string o = "{";
                bool first = true;
                for (auto &k : ks)
                {
                    Val x = v->obj->get(k);
                    if (x && x.isFunction()) continue;
                    if (!first) o += ",";
                    first = false;
                    o += jsonEsc(k) + ":" + jsonVal(x, depth + 1);
                }
                return o + "}";
            }
            return jsonEsc(v.asString());
        }

        void emit(const std::shared_ptr<Logger> &lg, int level, const std::string &msg, const Val &extra)
        {
            if (level < lg->level) return;
            std::string line;
            if (lg->format == "json")
            {
                line = "{";
                if (lg->timestamps) line += "\"time\":" + jsonEsc(isoNow()) + ",";
                line += "\"level\":" + jsonEsc(LEVELS[level]);
                if (!lg->name.empty()) line += ",\"name\":" + jsonEsc(lg->name);
                line += ",\"msg\":" + jsonEsc(msg);
                auto addFields = [&](const Val &f) {
                    if (f && f.isObject()) { auto ks = f->obj->keys(); std::sort(ks.begin(), ks.end()); for (auto &k : ks) line += "," + jsonEsc(k) + ":" + jsonVal(f->obj->get(k)); }
                };
                addFields(lg->fields);
                addFields(extra);
                line += "}";
            }
            else
            {
                static const char *colorOf[] = {"90", "36", "33", "31", "35"};
                std::string lvl = LEVELS[level];
                for (auto &ch : lvl) ch = (char)toupper((unsigned char)ch);
                while (lvl.size() < 5) lvl += ' ';
                bool useColor = lg->colors && lg->file.empty() && colorsOn();
                if (lg->timestamps) line += (useColor ? "\x1b[90m" : "") + isoNow() + (useColor ? "\x1b[39m " : " ");
                line += useColor ? std::string("\x1b[") + colorOf[level] + "m" + lvl + "\x1b[39m " : lvl + " ";
                if (!lg->name.empty()) line += "[" + lg->name + "] ";
                line += msg;
                auto addFields = [&](const Val &f) {
                    if (f && f.isObject()) { auto ks = f->obj->keys(); std::sort(ks.begin(), ks.end()); for (auto &k : ks) line += " " + k + "=" + jsonVal(f->obj->get(k)); }
                };
                addFields(lg->fields);
                addFields(extra);
            }
            line += "\n";
            if (!lg->file.empty())
            {
                std::ofstream f(lg->file, std::ios::app | std::ios::binary);
                if (f) f << line;
            }
            else if (lg->stream == "stdout") { std::cout << line; std::cout.flush(); }
            else { std::cerr << line; std::cerr.flush(); }
        }

        Val makeLogger(const std::shared_ptr<Logger> &lg, std::function<Val(std::shared_ptr<Logger>)> childMaker)
        {
            Val o = nova_obj();
            for (int i = 0; i < 5; i++)
            {
                int lv = i;
                def(o, LEVELS[i], [lg, lv](ValVec a, auto) -> Val {
                    std::string msg = a.empty() ? "" : a[0].asString();
                    emit(lg, lv, msg, a.size() > 1 ? a[1] : nullptr);
                    return nova_null(); });
            }
            def(o, "setLevel", [lg](ValVec a, auto) -> Val { int l = levelIndex(str(a, 0)); if (l >= 0) lg->level = l; return nova_bool(l >= 0); });
            def(o, "getLevel", [lg](ValVec, auto) -> Val { return nova_str(lg->level >= 5 ? "silent" : LEVELS[lg->level]); });
            def(o, "isEnabled", [lg](ValVec a, auto) -> Val { int l = levelIndex(str(a, 0)); return nova_bool(l >= 0 && l >= lg->level); });
            // child(name, {fields}) — shares settings, adds a name suffix and bound fields
            def(o, "child", [lg, childMaker](ValVec a, auto) -> Val {
                auto ch = std::make_shared<Logger>(*lg);
                std::string n = str(a, 0);
                if (!n.empty()) ch->name = lg->name.empty() ? n : lg->name + "." + n;
                if (a.size() > 1 && a[1].isObject())
                {
                    Val merged = nova_obj();
                    if (lg->fields && lg->fields.isObject()) for (auto &k : lg->fields->obj->keys()) merged->obj->set(k, lg->fields->obj->get(k));
                    for (auto &k : a[1]->obj->keys()) merged->obj->set(k, a[1]->obj->get(k));
                    ch->fields = merged;
                }
                return childMaker(ch); });
            return o;
        }
    } // namespace

    static void regLog(StdCtx &c)
    {
        Val L = ns(c, "Log");
        auto fail = c.fail;
        auto maker = std::make_shared<std::function<Val(std::shared_ptr<Logger>)>>();
        *maker = [maker](std::shared_ptr<Logger> lg) { return makeLogger(lg, *maker); };

        // create({level:"info", name, format:"text"|"json", file, stream:"stderr"|"stdout", timestamps:true, colors:true, fields:{}})
        def(L, "create", [maker, fail](ValVec a, auto) -> Val {
            auto lg = std::make_shared<Logger>();
            Val o = a.empty() ? nullptr : a[0];
            if (o && o.isObject())
            {
                std::string lv = optStr(o, "level", "info");
                int l = levelIndex(lv);
                if (l < 0) fail("Std.Log.create: unknown level '" + lv + "' (debug, info, warn, error, fatal, silent)");
                lg->level = l;
                lg->name = optStr(o, "name");
                lg->format = optStr(o, "format", "text");
                if (lg->format != "text" && lg->format != "json") fail("Std.Log.create: format must be 'text' or 'json'");
                lg->file = optStr(o, "file");
                lg->stream = optStr(o, "stream", "stderr");
                lg->timestamps = optBool(o, "timestamps", true);
                lg->colors = optBool(o, "colors", true);
                lg->fields = getk(o, "fields");
            }
            return (*maker)(lg); });

        // the default logger is also reachable as Std.Log.info(...) etc.
        auto def_lg = std::make_shared<Logger>();
        Val dl = (*maker)(def_lg);
        for (auto &k : dl->obj->keys()) L->obj->set(k, dl->obj->get(k));
    }

    // ═════════════════════════════════════════════════════════════════════════
    //  Test
    // ═════════════════════════════════════════════════════════════════════════
    namespace
    {
        struct TestCase { std::string name; Val fn; bool skip = false; bool only = false; };
        struct Suite
        {
            std::string name;
            std::vector<TestCase> tests;
            std::vector<std::shared_ptr<Suite>> children;
            std::vector<Val> beforeEach, afterEach, beforeAll, afterAll;
            Suite *parent = nullptr;
        };
        struct TestState
        {
            std::shared_ptr<Suite> root = std::make_shared<Suite>();
            Suite *current = nullptr;
            int totPassed = 0, totFailed = 0, totSkipped = 0;
        };
    } // namespace

    static std::string showVal(const Val &v)
    {
        if (!v) return "undefined";
        if (v.isString()) return "\"" + v.asString() + "\"";
        return v.asString();
    }

    static bool valEqualDeep(const Val &a, const Val &b, int depth = 0)
    {
        if (depth > 100) return false;
        if (a.isArray() && b.isArray())
        {
            if (a->arr->inner.size() != b->arr->inner.size()) return false;
            for (size_t i = 0; i < a->arr->inner.size(); i++) if (!valEqualDeep(a->arr->inner[i], b->arr->inner[i], depth + 1)) return false;
            return true;
        }
        if (a.isObject() && b.isObject())
        {
            auto ka = a->obj->keys();
            if (ka.size() != b->obj->keys().size()) return false;
            for (auto &k : ka) { if (!b->obj->has(k) || !valEqualDeep(a->obj->get(k), b->obj->get(k), depth + 1)) return false; }
            return true;
        }
        if (a.isArray() || b.isArray() || a.isObject() || b.isObject()) return false;
        return a == b;
    }

    static void regTest(StdCtx &c)
    {
        Val T = ns(c, "Test");
        Executor *exe = c.exe;
        auto fail = c.fail;
        auto st = std::make_shared<TestState>();
        st->current = st->root.get();

        def(T, "describe", [st, exe](ValVec a, auto cs) -> Val {
            auto suite = std::make_shared<Suite>();
            suite->name = str(a, 0);
            suite->parent = st->current;
            st->current->children.push_back(suite);
            Suite *prev = st->current;
            st->current = suite.get();
            try { if (a.size() > 1 && a[1].isFunction()) exe->callFunction(a[1], {}, cs); }
            catch (...) { st->current = prev; throw; }
            st->current = prev;
            return nova_null(); });
        auto addTest = [st](bool skip, bool only) {
            return [st, skip, only](ValVec a, auto) -> Val {
                TestCase t;
                t.name = str(a, 0);
                t.fn = a.size() > 1 ? a[1] : nullptr;
                t.skip = skip;
                t.only = only;
                st->current->tests.push_back(t);
                return nova_null();
            };
        };
        def(T, "test", addTest(false, false));
        def(T, "it", addTest(false, false));
        def(T, "skip", addTest(true, false));
        def(T, "only", addTest(false, true));
        auto hook = [st](int which) {
            return [st, which](ValVec a, auto) -> Val {
                if (a.empty() || !a[0].isFunction()) return nova_null();
                auto &s = *st->current;
                (which == 0 ? s.beforeEach : which == 1 ? s.afterEach : which == 2 ? s.beforeAll : s.afterAll).push_back(a[0]);
                return nova_null();
            };
        };
        def(T, "beforeEach", hook(0));
        def(T, "afterEach", hook(1));
        def(T, "beforeAll", hook(2));
        def(T, "afterAll", hook(3));

        // ── expect(value) ────────────────────────────────────────────────────
        auto makeExpect = [exe, fail](Val actual) {
            Val ex = nova_obj();
            auto matchers = [exe, fail, actual](bool negate) {
                Val m = nova_obj();
                auto check = [fail, negate](bool pass, const std::string &what) {
                    if (pass == negate) fail(std::string("expected ") + what + (negate ? " (negated)" : ""));
                };
                def(m, "toBe", [=](ValVec a, auto) -> Val { Val e = a.empty() ? nova_null() : a[0]; check(actual == e, showVal(actual) + " to be " + showVal(e)); return nova_null(); });
                def(m, "toEqual", [=](ValVec a, auto) -> Val { Val e = a.empty() ? nova_null() : a[0]; check(valEqualDeep(actual, e), showVal(actual) + " to equal " + showVal(e)); return nova_null(); });
                def(m, "toBeTruthy", [=](ValVec, auto) -> Val { check(actual && actual.asBool(), showVal(actual) + " to be truthy"); return nova_null(); });
                def(m, "toBeFalsy", [=](ValVec, auto) -> Val { check(!(actual && actual.asBool()), showVal(actual) + " to be falsy"); return nova_null(); });
                def(m, "toBeNull", [=](ValVec, auto) -> Val { check(!actual || actual.isNull(), showVal(actual) + " to be null"); return nova_null(); });
                def(m, "toBeGreaterThan", [=](ValVec a, auto) -> Val { check(actual.asNumber() > num(a, 0), showVal(actual) + " to be greater than " + str(a, 0)); return nova_null(); });
                def(m, "toBeGreaterThanOrEqual", [=](ValVec a, auto) -> Val { check(actual.asNumber() >= num(a, 0), showVal(actual) + " to be >= " + str(a, 0)); return nova_null(); });
                def(m, "toBeLessThan", [=](ValVec a, auto) -> Val { check(actual.asNumber() < num(a, 0), showVal(actual) + " to be less than " + str(a, 0)); return nova_null(); });
                def(m, "toBeLessThanOrEqual", [=](ValVec a, auto) -> Val { check(actual.asNumber() <= num(a, 0), showVal(actual) + " to be <= " + str(a, 0)); return nova_null(); });
                def(m, "toBeCloseTo", [=](ValVec a, auto) -> Val { check(std::fabs(actual.asNumber() - num(a, 0)) < std::pow(10, -num(a, 1, 2)) / 2, showVal(actual) + " to be close to " + str(a, 0)); return nova_null(); });
                def(m, "toContain", [=](ValVec a, auto) -> Val {
                    Val e = a.empty() ? nova_null() : a[0];
                    bool has = false;
                    if (actual.isArray()) { for (auto &x : actual->arr->inner) if (valEqualDeep(x, e)) { has = true; break; } }
                    else if (actual.isString()) has = actual.asString().find(e.asString()) != std::string::npos;
                    else if (actual.isObject()) has = actual->obj->has(e.asString());
                    check(has, showVal(actual) + " to contain " + showVal(e)); return nova_null(); });
                def(m, "toHaveLength", [=](ValVec a, auto) -> Val {
                    double len = actual.isArray() ? (double)actual->arr->inner.size() : actual.isString() ? (double)utf8::length(actual.asString()) : -1;
                    check(len == num(a, 0), "length " + std::to_string((long long)len) + " to be " + str(a, 0)); return nova_null(); });
                def(m, "toHaveProperty", [=](ValVec a, auto) -> Val { check(actual.isObject() && actual->obj->has(str(a, 0)), "object to have property " + str(a, 0)); return nova_null(); });
                def(m, "toMatch", [=](ValVec a, auto cs) -> Val {
                    Val re = a.empty() ? nova_null() : a[0];
                    bool ok = false;
                    if (re.isObject() && re->obj->has("test")) ok = exe->callFunction(re->obj->get("test"), {nova_str(actual.asString())}, cs).asBool();
                    else ok = actual.asString().find(re.asString()) != std::string::npos;
                    check(ok, showVal(actual) + " to match " + showVal(re)); return nova_null(); });
                def(m, "toThrow", [=](ValVec a, auto cs) -> Val {
                    bool threw = false;
                    std::string msg;
                    try { exe->callFunction(actual, {}, cs); }
                    catch (RuntimeError &e) { threw = true; msg = e.what(); }
                    catch (ThrowSignal &t) { threw = true; msg = t.value.asString(); }
                    if (threw && !a.empty() && a[0].isString()) threw = msg.find(a[0].asString()) != std::string::npos;
                    check(threw, "function to throw"); return nova_null(); });
                return m;
            };
            Val pos = matchers(false);
            for (auto &k : pos->obj->keys()) ex->obj->set(k, pos->obj->get(k));
            ex->obj->set("not", matchers(true));
            return ex;
        };
        def(T, "expect", [makeExpect](ValVec a, auto) -> Val { return makeExpect(a.empty() ? nova_null() : a[0]); });
        def(T, "assert", [fail](ValVec a, auto) -> Val { if (!(a.size() && a[0].asBool())) fail(a.size() > 1 ? a[1].asString() : "assertion failed"); return nova_null(); });
        def(T, "assertEqual", [fail](ValVec a, auto) -> Val {
            Val x = a.size() > 0 ? a[0] : nova_null(), y = a.size() > 1 ? a[1] : nova_null();
            if (!valEqualDeep(x, y)) fail(a.size() > 2 ? a[2].asString() : "expected " + showVal(x) + " to equal " + showVal(y));
            return nova_null(); });

        // pending() -> number of registered, not-yet-run tests
        def(T, "pending", [st](ValVec, auto) -> Val {
            std::function<int(Suite &)> cnt = [&](Suite &s) { int n = (int)s.tests.size(); for (auto &c : s.children) n += cnt(*c); return n; };
            return nova_num((double)cnt(*st->root)); });
        // summary() -> cumulative { passed, failed, skipped } across all run() calls
        def(T, "summary", [st](ValVec, auto) -> Val {
            Val r = nova_obj();
            put(r, "passed", st->totPassed);
            put(r, "failed", st->totFailed);
            put(r, "skipped", st->totSkipped);
            return r; });

        // ── run() ────────────────────────────────────────────────────────────
        def(T, "run", [st, exe](ValVec a, auto cs) -> Val {
            bool quiet = a.size() && optBool(a[0], "quiet", false);
            std::string filter = a.size() ? optStr(a[0], "filter", "") : "";
            auto t0 = std::chrono::steady_clock::now();
            int passed = 0, failed = 0, skipped = 0;
            std::vector<std::string> failures;
            bool anyOnly = false;
            std::function<void(Suite &)> scanOnly = [&](Suite &s) { for (auto &t : s.tests) if (t.only) anyOnly = true; for (auto &ch : s.children) scanOnly(*ch); };
            scanOnly(*st->root);

            auto runHooks = [&](std::vector<Val> &hs, std::string &err) {
                for (auto &h : hs)
                {
                    try { exe->callFunction(h, {}, cs); }
                    catch (RuntimeError &e) { err = e.what(); return false; }
                    catch (ThrowSignal &t) { err = t.value.asString(); return false; }
                }
                return true;
            };
            std::function<void(Suite &, const std::string &, int)> runSuite = [&](Suite &s, const std::string &prefix, int depth) {
                std::string full = prefix.empty() ? s.name : prefix + " > " + s.name;
                if (!s.name.empty() && !quiet) std::cout << std::string(depth * 2, ' ') << s.name << "\n";
                std::string herr;
                bool hooksOk = runHooks(s.beforeAll, herr);
                for (auto &t : s.tests)
                {
                    std::string label = (full.empty() ? "" : full + " > ") + t.name;
                    std::string ind((depth + (s.name.empty() ? 0 : 1)) * 2, ' ');
                    if (!filter.empty() && label.find(filter) == std::string::npos) continue;
                    if (t.skip || (anyOnly && !t.only)) { skipped++; if (!quiet) std::cout << ind << "- " << t.name << " (skipped)\n"; continue; }
                    std::string err;
                    bool ok = hooksOk;
                    if (!hooksOk) err = "beforeAll failed: " + herr;
                    // beforeEach hooks run outermost-first
                    std::vector<Suite *> chain;
                    for (Suite *p = &s; p; p = p->parent) chain.insert(chain.begin(), p);
                    if (ok) for (auto *p : chain) if (!runHooks(p->beforeEach, err)) { ok = false; break; }
                    if (ok)
                    {
                        try { if (t.fn && t.fn.isFunction()) exe->callFunction(t.fn, {}, cs); }
                        catch (RuntimeError &e) { ok = false; err = e.what(); auto nl = err.find('\n'); if (nl != std::string::npos) err.resize(nl); }
                        catch (ThrowSignal &th) { ok = false; err = th.value.asString(); }
                    }
                    for (auto it = chain.rbegin(); it != chain.rend(); ++it) { std::string e2; if (!runHooks((*it)->afterEach, e2) && ok) { ok = false; err = "afterEach failed: " + e2; } }
                    if (ok) { passed++; if (!quiet) std::cout << ind << "\x1b[32m✓\x1b[0m " << t.name << "\n"; }
                    else { failed++; failures.push_back(label + ": " + err); if (!quiet) std::cout << ind << "\x1b[31m✗ " << t.name << "\x1b[0m\n" << ind << "    " << err << "\n"; }
                }
                for (auto &ch : s.children) runSuite(*ch, full, depth + (s.name.empty() ? 0 : 1));
                std::string e3;
                runHooks(s.afterAll, e3);
            };
            runSuite(*st->root, "", 0);
            double ms = (double)std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now() - t0).count();
            st->totPassed += passed; st->totFailed += failed; st->totSkipped += skipped;
            if (!quiet)
                std::cout << "\n" << passed << " passed, " << failed << " failed" << (skipped ? ", " + std::to_string(skipped) + " skipped" : "") << " (" << (long long)ms << " ms)\n";
            // reset so run() can be called again with fresh tests
            st->root = std::make_shared<Suite>();
            st->current = st->root.get();
            Val r = nova_obj();
            put(r, "passed", passed);
            put(r, "failed", failed);
            put(r, "skipped", skipped);
            put(r, "total", passed + failed + skipped);
            put(r, "ok", failed == 0);
            ValVec fl;
            for (auto &f : failures) fl.push_back(nova_str(f));
            put(r, "failures", nova_arr(fl));
            return r; });
    }

    // ═════════════════════════════════════════════════════════════════════════
    //  Args
    // ═════════════════════════════════════════════════════════════════════════
    static void regArgs(StdCtx &c)
    {
        Val A = ns(c, "Args");
        auto fail = c.fail;
        // parse(argv, spec?) -> { flags: {}, positional: [], rest: [] }
        // spec: { name: { type: "string"|"number"|"boolean", alias: "n", default: v, required: true, description: "" } }
        // options: { strict: true } rejects unknown flags
        def(A, "parse", [fail](ValVec a, auto) -> Val {
            std::vector<std::string> argv;
            if (!a.empty() && a[0].isArray()) for (auto &x : a[0]->arr->inner) argv.push_back(x.asString());
            Val spec = a.size() > 1 && a[1].isObject() ? a[1] : nova_obj();
            bool strict = a.size() > 2 && optBool(a[2], "strict", false);
            std::map<std::string, std::string> alias;
            for (auto &k : spec->obj->keys())
            {
                Val s = spec->obj->get(k);
                std::string al = optStr(s, "alias");
                if (!al.empty()) alias[al] = k;
            }
            auto typeOf = [&](const std::string &name) -> std::string {
                Val s = spec->obj->get(name);
                return s && s.isObject() ? optStr(s, "type", "boolean") : (s && s.isString() ? s.asString() : "");
            };
            Val flags = nova_obj(), positional = nova_arr(), rest = nova_arr();
            auto setFlag = [&](const std::string &name, const std::string &val, bool hasVal) {
                std::string t = typeOf(name);
                if (strict && t.empty()) fail("Std.Args.parse: unknown option --" + name);
                Val v;
                if (!hasVal) v = nova_bool(true);
                else if (t == "number") { char *e = nullptr; double d = std::strtod(val.c_str(), &e); if (e == val.c_str() || *e) fail("Std.Args.parse: --" + name + " expects a number, got '" + val + "'"); v = nova_num(d); }
                else if (t == "boolean") v = nova_bool(!(val == "false" || val == "0" || val == "no"));
                else v = nova_str(val);
                Val existing = flags->obj->get(name);
                if (existing && !existing.isNull() && t == "array")
                    existing->arr->push(v);
                else flags->obj->set(name, t == "array" ? nova_arr({v}) : v);
            };
            for (size_t i = 0; i < argv.size(); i++)
            {
                const std::string &s = argv[i];
                if (s == "--") { for (size_t j = i + 1; j < argv.size(); j++) rest->arr->push(nova_str(argv[j])); break; }
                if (s.size() > 2 && s.compare(0, 2, "--") == 0)
                {
                    std::string body = s.substr(2);
                    size_t eq = body.find('=');
                    if (eq != std::string::npos) { setFlag(body.substr(0, eq), body.substr(eq + 1), true); continue; }
                    if (body.compare(0, 3, "no-") == 0 && typeOf(body) == "" ) { flags->obj->set(body.substr(3), nova_bool(false)); continue; }
                    std::string t = typeOf(body);
                    if ((t == "string" || t == "number" || t == "array") && i + 1 < argv.size()) { setFlag(body, argv[++i], true); }
                    else if (t == "string" || t == "number") fail("Std.Args.parse: --" + body + " needs a value");
                    else setFlag(body, "", false);
                }
                else if (s.size() > 1 && s[0] == '-' && !isdigit((unsigned char)s[1]))
                {
                    std::string body = s.substr(1);
                    for (size_t k = 0; k < body.size(); k++)
                    {
                        std::string ch(1, body[k]);
                        std::string name = alias.count(ch) ? alias[ch] : ch;
                        std::string t = typeOf(name);
                        if (t == "string" || t == "number" || t == "array")
                        {
                            if (k + 1 < body.size()) { setFlag(name, body.substr(k + 1), true); break; } // -n5
                            if (i + 1 >= argv.size()) fail("Std.Args.parse: -" + ch + " needs a value");
                            setFlag(name, argv[++i], true);
                        }
                        else setFlag(name, "", false);
                    }
                }
                else positional->arr->push(nova_str(s));
            }
            for (auto &k : spec->obj->keys())
            {
                Val s = spec->obj->get(k);
                if (!s || !s.isObject()) continue;
                if (!flags->obj->has(k))
                {
                    Val d = getk(s, "default");
                    if (d && !d.isNull()) flags->obj->set(k, d);
                    else if (optBool(s, "required", false)) fail("Std.Args.parse: missing required option --" + k);
                }
            }
            Val r = nova_obj();
            put(r, "flags", flags);
            put(r, "positional", positional);
            put(r, "rest", rest);
            return r; });

        // help(spec, {usage, description}) -> formatted help text
        def(A, "help", [](ValVec a, auto) -> Val {
            Val spec = a.empty() ? nova_obj() : a[0];
            Val o = a.size() > 1 ? a[1] : nullptr;
            std::string out;
            std::string desc = optStr(o, "description");
            if (!desc.empty()) out += desc + "\n\n";
            std::string usage = optStr(o, "usage");
            if (!usage.empty()) out += "Usage: " + usage + "\n\n";
            out += "Options:\n";
            auto ks = spec->obj->keys();
            std::sort(ks.begin(), ks.end());
            size_t width = 0;
            std::vector<std::pair<std::string, std::string>> rows;
            for (auto &k : ks)
            {
                Val s = spec->obj->get(k);
                std::string left = "  ";
                std::string al = s.isObject() ? optStr(s, "alias") : "";
                if (!al.empty()) left += "-" + al + ", ";
                else left += "    ";
                left += "--" + k;
                std::string t = s.isObject() ? optStr(s, "type", "boolean") : "boolean";
                if (t != "boolean") left += " <" + t + ">";
                std::string d = s.isObject() ? optStr(s, "description") : "";
                Val def_ = s.isObject() ? getk(s, "default") : nullptr;
                if (def_ && !def_.isNull()) d += (d.empty() ? "" : " ") + std::string("(default: ") + def_.asString() + ")";
                if (s.isObject() && optBool(s, "required", false)) d += (d.empty() ? "" : " ") + std::string("(required)");
                width = std::max(width, left.size());
                rows.push_back({left, d});
            }
            for (auto &r : rows) out += r.first + std::string(width - r.first.size() + 2, ' ') + r.second + "\n";
            return nova_str(out); });
    }

    // ═════════════════════════════════════════════════════════════════════════
    //  Prompt
    // ═════════════════════════════════════════════════════════════════════════
    static bool readLine(std::string &out)
    {
        if (!std::getline(std::cin, out)) return false;
        if (!out.empty() && out.back() == '\r') out.pop_back();
        return true;
    }

    static void regPrompt(StdCtx &c)
    {
        Val P = ns(c, "Prompt");
        auto fail = c.fail;
        def(P, "text", [](ValVec a, auto) -> Val {
            std::string dflt = a.size() > 1 ? optStr(a[1], "default") : "";
            std::cout << str(a, 0) << (dflt.empty() ? "" : " (" + dflt + ")") << " " << std::flush;
            std::string line;
            if (!readLine(line)) return a.size() > 1 && getk(a[1], "default") ? getk(a[1], "default") : nova_null();
            return nova_str(line.empty() ? dflt : line); });
        def(P, "confirm", [](ValVec a, auto) -> Val {
            bool d = a.size() > 1 ? a[1].asBool() : false;
            while (true)
            {
                std::cout << str(a, 0) << (d ? " [Y/n] " : " [y/N] ") << std::flush;
                std::string line;
                if (!readLine(line)) return nova_bool(d);
                line = toLowerAscii(line);
                if (line.empty()) return nova_bool(d);
                if (line == "y" || line == "yes") return nova_bool(true);
                if (line == "n" || line == "no") return nova_bool(false);
                std::cout << "Please answer y or n.\n";
            } });
        def(P, "number", [](ValVec a, auto) -> Val {
            Val o = a.size() > 1 ? a[1] : nullptr;
            double lo = optNum(o, "min", -INFINITY), hi = optNum(o, "max", INFINITY);
            while (true)
            {
                std::cout << str(a, 0) << " " << std::flush;
                std::string line;
                if (!readLine(line)) return nova_null();
                char *e = nullptr;
                double d = std::strtod(line.c_str(), &e);
                if (line.empty() && getk(o, "default")) return getk(o, "default");
                if (e != line.c_str() && !*e && d >= lo && d <= hi) return nova_num(d);
                std::cout << "Enter a number" << (std::isfinite(lo) || std::isfinite(hi) ? " between " + nova_num(lo).asString() + " and " + nova_num(hi).asString() : "") << ".\n";
            } });
        def(P, "password", [](ValVec a, auto) -> Val {
            std::cout << str(a, 0) << " " << std::flush;
#ifdef _WIN32
            HANDLE h = GetStdHandle(STD_INPUT_HANDLE);
            DWORD mode = 0;
            GetConsoleMode(h, &mode);
            SetConsoleMode(h, mode & ~ENABLE_ECHO_INPUT);
#else
            struct termios oldt, newt;
            bool tty = isatty(STDIN_FILENO) && tcgetattr(STDIN_FILENO, &oldt) == 0;
            if (tty) { newt = oldt; newt.c_lflag &= ~ECHO; tcsetattr(STDIN_FILENO, TCSANOW, &newt); }
#endif
            std::string line;
            bool ok = readLine(line);
#ifdef _WIN32
            SetConsoleMode(h, mode);
#else
            if (tty) tcsetattr(STDIN_FILENO, TCSANOW, &oldt);
#endif
            std::cout << "\n";
            return ok ? nova_str(line) : nova_null(); });
        // select(message, choices) -> chosen item (choices: strings or {label, value})
        def(P, "select", [fail](ValVec a, auto) -> Val {
            if (a.size() < 2 || !a[1].isArray() || a[1]->arr->inner.empty()) fail("Std.Prompt.select: expected a non-empty array of choices");
            auto &ch = a[1]->arr->inner;
            auto label = [](const Val &v) { return v.isObject() && v->obj->has("label") ? v->obj->get("label").asString() : v.asString(); };
            auto value = [](const Val &v) { return v.isObject() && v->obj->has("value") ? v->obj->get("value") : v; };
            std::cout << str(a, 0) << "\n";
            for (size_t i = 0; i < ch.size(); i++) std::cout << "  " << (i + 1) << ") " << label(ch[i]) << "\n";
            while (true)
            {
                std::cout << "> " << std::flush;
                std::string line;
                if (!readLine(line)) return nova_null();
                char *e = nullptr;
                long n = std::strtol(line.c_str(), &e, 10);
                if (e != line.c_str() && !*e && n >= 1 && n <= (long)ch.size()) return value(ch[n - 1]);
                for (auto &v : ch) if (toLowerAscii(label(v)) == toLowerAscii(line)) return value(v);
                std::cout << "Enter a number from 1 to " << ch.size() << ".\n";
            } });
        // multiselect(message, choices) -> array; answer like "1,3" or "all" or empty for none
        def(P, "multiselect", [fail](ValVec a, auto) -> Val {
            if (a.size() < 2 || !a[1].isArray() || a[1]->arr->inner.empty()) fail("Std.Prompt.multiselect: expected a non-empty array of choices");
            auto &ch = a[1]->arr->inner;
            auto label = [](const Val &v) { return v.isObject() && v->obj->has("label") ? v->obj->get("label").asString() : v.asString(); };
            auto value = [](const Val &v) { return v.isObject() && v->obj->has("value") ? v->obj->get("value") : v; };
            std::cout << str(a, 0) << " (comma-separated numbers, 'all', or empty for none)\n";
            for (size_t i = 0; i < ch.size(); i++) std::cout << "  " << (i + 1) << ") " << label(ch[i]) << "\n";
            while (true)
            {
                std::cout << "> " << std::flush;
                std::string line;
                if (!readLine(line)) return nova_arr();
                ValVec out;
                if (toLowerAscii(line) == "all") { for (auto &v : ch) out.push_back(value(v)); return nova_arr(out); }
                std::stringstream ss(line);
                std::string tok;
                bool bad = false;
                std::vector<long> picks;
                while (std::getline(ss, tok, ','))
                {
                    size_t b = tok.find_first_not_of(" "), e2 = tok.find_last_not_of(" ");
                    if (b == std::string::npos) continue;
                    tok = tok.substr(b, e2 - b + 1);
                    char *e = nullptr;
                    long n = std::strtol(tok.c_str(), &e, 10);
                    if (*e || n < 1 || n > (long)ch.size()) { bad = true; break; }
                    if (std::find(picks.begin(), picks.end(), n) == picks.end()) picks.push_back(n);
                }
                if (bad) { std::cout << "Enter numbers from 1 to " << ch.size() << ".\n"; continue; }
                std::sort(picks.begin(), picks.end());
                for (long n : picks) out.push_back(value(ch[n - 1]));
                return nova_arr(out);
            } });
    }

    // ═════════════════════════════════════════════════════════════════════════
    //  Template (Mustache-style)
    // ═════════════════════════════════════════════════════════════════════════
    namespace
    {
        struct TplCtx
        {
            std::vector<Val> stack;
            Val partials;
            bool escape = true;
        };

        std::string htmlEsc(const std::string &s)
        {
            std::string o;
            for (char c : s)
            {
                switch (c)
                {
                case '&': o += "&amp;"; break;
                case '<': o += "&lt;"; break;
                case '>': o += "&gt;"; break;
                case '"': o += "&quot;"; break;
                case '\'': o += "&#39;"; break;
                default: o += c;
                }
            }
            return o;
        }

        Val tplLookup(const TplCtx &c, const std::string &name)
        {
            if (name == ".") return c.stack.empty() ? nova_null() : c.stack.back();
            std::vector<std::string> parts;
            std::string tok;
            for (char ch : name) { if (ch == '.') { parts.push_back(tok); tok.clear(); } else tok += ch; }
            parts.push_back(tok);
            for (auto it = c.stack.rbegin(); it != c.stack.rend(); ++it)
            {
                Val cur = *it;
                bool ok = true;
                for (auto &p : parts)
                {
                    Val nx;
                    if (cur && cur.isObject()) nx = cur->obj->get(p);
                    else if (cur && cur.isArray() && !p.empty() && isdigit((unsigned char)p[0])) { size_t i = (size_t)std::atoi(p.c_str()); if (i < cur->arr->inner.size()) nx = cur->arr->inner[i]; }
                    if (!nx) { ok = false; break; }
                    cur = nx;
                }
                if (ok) return cur;
            }
            return nullptr;
        }

        bool tplTruthy(const Val &v)
        {
            if (!v || v.isNull()) return false;
            if (v.isBool()) return v.asBool();
            if (v.isArray()) return !v->arr->inner.empty();
            if (v.isString()) return !v.asString().empty();
            if (v.isNumber()) return v.asNumber() != 0;
            return true;
        }

        struct TplRenderer
        {
            const std::string &src;
            Executor *exe;
            std::function<void(const std::string &)> fail;
            std::shared_ptr<Scope> cs;
            int depth = 0;

            std::string render(const std::string &tpl, TplCtx &ctx)
            {
                if (depth > 30) fail("Std.Template.render: partials nested too deeply");
                std::string out;
                size_t i = 0;
                while (i < tpl.size())
                {
                    size_t open = tpl.find("{{", i);
                    if (open == std::string::npos) { out += tpl.substr(i); break; }
                    out += tpl.substr(i, open - i);
                    bool triple = tpl.compare(open, 3, "{{{") == 0;
                    std::string closeTok = triple ? "}}}" : "}}";
                    size_t close = tpl.find(closeTok, open + (triple ? 3 : 2));
                    if (close == std::string::npos) fail("Std.Template.render: unclosed tag");
                    std::string tag = trim(tpl.substr(open + (triple ? 3 : 2), close - open - (triple ? 3 : 2)));
                    i = close + closeTok.size();
                    if (triple || (!tag.empty() && tag[0] == '&'))
                    {
                        std::string name = triple ? tag : trim(tag.substr(1));
                        Val v = tplLookup(ctx, name);
                        if (v && !v.isNull()) out += v.asString();
                        continue;
                    }
                    char k = tag.empty() ? 0 : tag[0];
                    if (k == '!') continue;
                    if (k == '#' || k == '^')
                    {
                        std::string name = trim(tag.substr(1));
                        // find the matching {{/name}}, honouring nesting
                        int nest = 1;
                        size_t scan = i, bodyEnd = std::string::npos, after = 0;
                        while (nest > 0)
                        {
                            size_t t = tpl.find("{{", scan);
                            if (t == std::string::npos) fail("Std.Template.render: missing {{/" + name + "}}");
                            size_t e = tpl.find("}}", t);
                            if (e == std::string::npos) fail("Std.Template.render: unclosed tag");
                            std::string inner = trim(tpl.substr(t + 2, e - t - 2));
                            if (!inner.empty() && (inner[0] == '#' || inner[0] == '^') && trim(inner.substr(1)) == name) nest++;
                            else if (!inner.empty() && inner[0] == '/' && trim(inner.substr(1)) == name) { nest--; if (nest == 0) { bodyEnd = t; after = e + 2; } }
                            scan = e + 2;
                        }
                        std::string body = tpl.substr(i, bodyEnd - i);
                        i = after;
                        Val v = tplLookup(ctx, name);
                        if (k == '^') { if (!tplTruthy(v)) out += render(body, ctx); continue; }
                        if (!tplTruthy(v)) continue;
                        if (v.isArray())
                        {
                            for (auto &item : v->arr->inner) { ctx.stack.push_back(item); out += render(body, ctx); ctx.stack.pop_back(); }
                        }
                        else if (v.isFunction())
                        {
                            Val r = exe->callFunction(v, {nova_str(body)}, cs);
                            out += r.asString();
                        }
                        else if (v.isObject()) { ctx.stack.push_back(v); out += render(body, ctx); ctx.stack.pop_back(); }
                        else out += render(body, ctx);
                        continue;
                    }
                    if (k == '>')
                    {
                        std::string name = trim(tag.substr(1));
                        Val p = ctx.partials && ctx.partials.isObject() ? ctx.partials->obj->get(name) : nullptr;
                        if (p && !p.isNull()) { depth++; out += render(p.asString(), ctx); depth--; }
                        continue;
                    }
                    if (k == '/') fail("Std.Template.render: unexpected {{" + tag + "}}");
                    Val v = tplLookup(ctx, tag);
                    if (v && v.isFunction()) v = exe->callFunction(v, {}, cs);
                    if (v && !v.isNull()) out += ctx.escape ? htmlEsc(v.asString()) : v.asString();
                }
                return out;
            }
            static std::string trim(const std::string &s)
            {
                size_t a = s.find_first_not_of(" \t\r\n"), b = s.find_last_not_of(" \t\r\n");
                return a == std::string::npos ? "" : s.substr(a, b - a + 1);
            }
        };
    } // namespace

    static void regTemplate(StdCtx &c)
    {
        Val T = ns(c, "Template");
        Executor *exe = c.exe;
        auto fail = c.fail;
        // render(template, data, {escape:true, partials:{name: "..."}})
        //   {{var}} escaped, {{{var}}} / {{&var}} raw, {{a.b}} paths, {{#list}}..{{/list}} sections,
        //   {{^none}}..{{/none}} inverted, {{.}} current item, {{! comment}}, {{> partial}}
        def(T, "render", [exe, fail](ValVec a, auto cs) -> Val {
            std::string tpl = str(a, 0);
            TplCtx ctx;
            ctx.stack.push_back(a.size() > 1 ? a[1] : nova_obj());
            if (a.size() > 2 && a[2].isObject())
            {
                ctx.escape = optBool(a[2], "escape", true);
                ctx.partials = getk(a[2], "partials");
            }
            TplRenderer r{tpl, exe, fail, cs};
            return nova_str(r.render(tpl, ctx)); });
        def(T, "escape", [](ValVec a, auto) -> Val { return nova_str(htmlEsc(str(a, 0))); });
    }

    // ═════════════════════════════════════════════════════════════════════════
    //  Semver
    // ═════════════════════════════════════════════════════════════════════════
    namespace
    {
        struct Ver
        {
            long long major = 0, minor = 0, patch = 0;
            std::vector<std::string> pre, build;
            bool valid = false;
        };

        std::vector<std::string> splitDots(const std::string &s)
        {
            std::vector<std::string> o;
            std::string t;
            for (char c : s) { if (c == '.') { o.push_back(t); t.clear(); } else t += c; }
            o.push_back(t);
            return o;
        }
        bool allDigits(const std::string &s) { return !s.empty() && std::all_of(s.begin(), s.end(), [](char c) { return isdigit((unsigned char)c); }); }

        Ver parseVer(std::string s, bool loose = false)
        {
            Ver v;
            while (!s.empty() && isspace((unsigned char)s.front())) s.erase(s.begin());
            while (!s.empty() && isspace((unsigned char)s.back())) s.pop_back();
            if (!s.empty() && (s[0] == 'v' || s[0] == 'V')) s = s.substr(1);
            std::string build;
            size_t plus = s.find('+');
            if (plus != std::string::npos) { build = s.substr(plus + 1); s = s.substr(0, plus); }
            std::string pre;
            size_t dash = s.find('-');
            if (dash != std::string::npos) { pre = s.substr(dash + 1); s = s.substr(0, dash); }
            auto nums = splitDots(s);
            if (nums.size() > 3 || (nums.size() < 3 && !loose)) return v;
            long long n[3] = {0, 0, 0};
            for (size_t i = 0; i < nums.size(); i++)
            {
                if (!allDigits(nums[i]) || nums[i].size() > 15 || (nums[i].size() > 1 && nums[i][0] == '0' && !loose)) return v;
                n[i] = std::stoll(nums[i]);
            }
            v.major = n[0]; v.minor = n[1]; v.patch = n[2];
            if (!pre.empty())
            {
                v.pre = splitDots(pre);
                for (auto &p : v.pre) if (p.empty() || (allDigits(p) && p.size() > 1 && p[0] == '0')) return Ver();
                for (auto &p : v.pre) for (char ch : p) if (!isalnum((unsigned char)ch) && ch != '-') return Ver();
            }
            if (!build.empty()) v.build = splitDots(build);
            v.valid = true;
            return v;
        }

        int cmpVer(const Ver &a, const Ver &b)
        {
            if (a.major != b.major) return a.major < b.major ? -1 : 1;
            if (a.minor != b.minor) return a.minor < b.minor ? -1 : 1;
            if (a.patch != b.patch) return a.patch < b.patch ? -1 : 1;
            if (a.pre.empty() && b.pre.empty()) return 0;
            if (a.pre.empty()) return 1;
            if (b.pre.empty()) return -1;
            for (size_t i = 0; i < std::max(a.pre.size(), b.pre.size()); i++)
            {
                if (i >= a.pre.size()) return -1;
                if (i >= b.pre.size()) return 1;
                bool an = allDigits(a.pre[i]), bn = allDigits(b.pre[i]);
                if (an && bn) { long long x = std::stoll(a.pre[i]), y = std::stoll(b.pre[i]); if (x != y) return x < y ? -1 : 1; }
                else if (an != bn) return an ? -1 : 1;
                else if (a.pre[i] != b.pre[i]) return a.pre[i] < b.pre[i] ? -1 : 1;
            }
            return 0;
        }

        std::string verStr(const Ver &v, bool withBuild = false)
        {
            std::string s = std::to_string(v.major) + "." + std::to_string(v.minor) + "." + std::to_string(v.patch);
            if (!v.pre.empty()) { s += "-"; for (size_t i = 0; i < v.pre.size(); i++) s += (i ? "." : "") + v.pre[i]; }
            if (withBuild && !v.build.empty()) { s += "+"; for (size_t i = 0; i < v.build.size(); i++) s += (i ? "." : "") + v.build[i]; }
            return s;
        }

        Val verObj(const Ver &v)
        {
            Val o = nova_obj();
            put(o, "major", (double)v.major);
            put(o, "minor", (double)v.minor);
            put(o, "patch", (double)v.patch);
            ValVec pre, build;
            for (auto &p : v.pre) pre.push_back(allDigits(p) ? nova_num((double)std::stoll(p)) : nova_str(p));
            for (auto &b : v.build) build.push_back(nova_str(b));
            put(o, "prerelease", nova_arr(pre));
            put(o, "build", nova_arr(build));
            put(o, "version", verStr(v));
            return o;
        }

        // comparator: op in {"<","<=",">",">=","="}
        struct Cmp { std::string op; Ver v; };
        using CmpSet = std::vector<Cmp>;

        bool isWild(const std::string &s) { return s.empty() || s == "x" || s == "X" || s == "*"; }

        // expands a single range token ("^1.2.3", "~1.2", "1.x", ">=1.0.0", "1.2.3 - 2.0.0" handled by caller)
        bool expandToken(std::string t, CmpSet &out)
        {
            if (t.empty() || t == "*" || t == "x" || t == "X") { out.push_back({">=", parseVer("0.0.0")}); return true; }
            std::string op;
            size_t p = 0;
            while (p < t.size() && strchr("<>=~^", t[p])) op += t[p++];
            std::string rest = t.substr(p);
            if (!rest.empty() && (rest[0] == 'v' || rest[0] == 'V')) rest = rest.substr(1);
            std::string pre;
            size_t dash = rest.find('-');
            if (dash != std::string::npos) { pre = rest.substr(dash + 1); rest = rest.substr(0, dash); }
            size_t plus = rest.find('+');
            if (plus != std::string::npos) rest = rest.substr(0, plus);
            auto parts = splitDots(rest);
            if (parts.size() > 3) return false;
            while (parts.size() < 3) parts.push_back("x");
            bool wild[3];
            long long n[3] = {0, 0, 0};
            for (int i = 0; i < 3; i++)
            {
                wild[i] = isWild(parts[i]);
                if (!wild[i]) { if (!allDigits(parts[i])) return false; n[i] = std::stoll(parts[i]); }
            }
            auto mk = [&](long long a, long long b, long long c2) { Ver v; v.major = a; v.minor = b; v.patch = c2; v.valid = true; return v; };
            Ver base = mk(n[0], n[1], n[2]);
            if (!pre.empty()) base.pre = splitDots(pre);
            if (wild[0]) { if (op == "<" || op == ">") out.push_back({op, mk(0, 0, 0)}); else out.push_back({">=", mk(0, 0, 0)}); return true; }
            if (op.empty() || op == "=")
            {
                if (wild[1]) { out.push_back({">=", mk(n[0], 0, 0)}); out.push_back({"<", mk(n[0] + 1, 0, 0)}); }
                else if (wild[2]) { out.push_back({">=", mk(n[0], n[1], 0)}); out.push_back({"<", mk(n[0], n[1] + 1, 0)}); }
                else out.push_back({"=", base});
                return true;
            }
            if (op == "^")
            {
                Ver hi;
                if (n[0] > 0 || wild[1]) hi = mk(n[0] + 1, 0, 0);
                else if (n[1] > 0 || wild[2]) hi = mk(0, n[1] + 1, 0);
                else hi = mk(0, 0, n[2] + 1);
                out.push_back({">=", wild[1] ? mk(n[0], 0, 0) : wild[2] ? mk(n[0], n[1], 0) : base});
                out.push_back({"<", hi});
                return true;
            }
            if (op == "~")
            {
                out.push_back({">=", wild[1] ? mk(n[0], 0, 0) : wild[2] ? mk(n[0], n[1], 0) : base});
                out.push_back({"<", wild[1] ? mk(n[0] + 1, 0, 0) : mk(n[0], n[1] + 1, 0)});
                return true;
            }
            if (op == ">" ) { if (wild[1]) out.push_back({">=", mk(n[0] + 1, 0, 0)}); else if (wild[2]) out.push_back({">=", mk(n[0], n[1] + 1, 0)}); else out.push_back({">", base}); return true; }
            if (op == ">=") { out.push_back({">=", wild[1] ? mk(n[0], 0, 0) : wild[2] ? mk(n[0], n[1], 0) : base}); return true; }
            if (op == "<") { out.push_back({"<", wild[1] ? mk(n[0], 0, 0) : wild[2] ? mk(n[0], n[1], 0) : base}); return true; }
            if (op == "<=") { if (wild[1]) out.push_back({"<", mk(n[0] + 1, 0, 0)}); else if (wild[2]) out.push_back({"<", mk(n[0], n[1] + 1, 0)}); else out.push_back({"<=", base}); return true; }
            return false;
        }

        bool parseRange(const std::string &range, std::vector<CmpSet> &sets)
        {
            std::string r = range;
            // split on ||
            std::vector<std::string> alts;
            size_t pos = 0, nx;
            while ((nx = r.find("||", pos)) != std::string::npos) { alts.push_back(r.substr(pos, nx - pos)); pos = nx + 2; }
            alts.push_back(r.substr(pos));
            for (auto &alt : alts)
            {
                CmpSet set;
                std::istringstream ss(alt);
                std::vector<std::string> toks;
                std::string t;
                while (ss >> t) toks.push_back(t);
                // join "<= 1.0.0" style (operator separated by a space)
                std::vector<std::string> joined;
                for (size_t i = 0; i < toks.size(); i++)
                {
                    if (toks[i].find_first_not_of("<>=~^") == std::string::npos && i + 1 < toks.size()) { joined.push_back(toks[i] + toks[i + 1]); i++; }
                    else joined.push_back(toks[i]);
                }
                for (size_t i = 0; i < joined.size(); i++)
                {
                    if (i + 2 < joined.size() + 0 && joined[i + 1] == "-")
                    {
                        // hyphen range: A - B
                        CmpSet lo, hi;
                        if (!expandToken(">=" + joined[i], lo) || !expandToken("<=" + joined[i + 2], hi)) return false;
                        set.insert(set.end(), lo.begin(), lo.end());
                        set.insert(set.end(), hi.begin(), hi.end());
                        i += 2;
                        continue;
                    }
                    if (!expandToken(joined[i], set)) return false;
                }
                if (set.empty()) set.push_back({">=", parseVer("0.0.0")});
                sets.push_back(set);
            }
            return true;
        }

        bool satisfiesSets(const Ver &v, const std::vector<CmpSet> &sets, bool includePre)
        {
            for (auto &set : sets)
            {
                bool ok = true;
                for (auto &cmp : set)
                {
                    int r = cmpVer(v, cmp.v);
                    bool pass = cmp.op == "=" ? r == 0 : cmp.op == ">" ? r > 0 : cmp.op == ">=" ? r >= 0 : cmp.op == "<" ? r < 0 : r <= 0;
                    if (!pass) { ok = false; break; }
                }
                // prereleases only satisfy a range that mentions a prerelease of the same major.minor.patch
                if (ok && !v.pre.empty() && !includePre)
                {
                    bool allowed = false;
                    for (auto &cmp : set)
                        if (!cmp.v.pre.empty() && cmp.v.major == v.major && cmp.v.minor == v.minor && cmp.v.patch == v.patch) allowed = true;
                    ok = allowed;
                }
                if (ok) return true;
            }
            return false;
        }
    } // namespace

    static void regSemver(StdCtx &c)
    {
        Val S = ns(c, "Semver");
        auto fail = c.fail;
        auto need = [fail](const std::string &s, const char *who) {
            Ver v = parseVer(s);
            if (!v.valid) fail(std::string("Std.Semver.") + who + ": invalid version '" + s + "'");
            return v;
        };
        def(S, "parse", [](ValVec a, auto) -> Val { Ver v = parseVer(str(a, 0), flag(a, 1, false)); return v.valid ? verObj(v) : nova_null(); });
        def(S, "valid", [](ValVec a, auto) -> Val { Ver v = parseVer(str(a, 0)); return v.valid ? nova_str(verStr(v)) : nova_null(); });
        def(S, "isValid", [](ValVec a, auto) -> Val { return nova_bool(parseVer(str(a, 0)).valid); });
        def(S, "compare", [need](ValVec a, auto) -> Val { return nova_num(cmpVer(need(str(a, 0), "compare"), need(str(a, 1), "compare"))); });
        def(S, "gt", [need](ValVec a, auto) -> Val { return nova_bool(cmpVer(need(str(a, 0), "gt"), need(str(a, 1), "gt")) > 0); });
        def(S, "gte", [need](ValVec a, auto) -> Val { return nova_bool(cmpVer(need(str(a, 0), "gte"), need(str(a, 1), "gte")) >= 0); });
        def(S, "lt", [need](ValVec a, auto) -> Val { return nova_bool(cmpVer(need(str(a, 0), "lt"), need(str(a, 1), "lt")) < 0); });
        def(S, "lte", [need](ValVec a, auto) -> Val { return nova_bool(cmpVer(need(str(a, 0), "lte"), need(str(a, 1), "lte")) <= 0); });
        def(S, "eq", [need](ValVec a, auto) -> Val { return nova_bool(cmpVer(need(str(a, 0), "eq"), need(str(a, 1), "eq")) == 0); });
        def(S, "sort", [need](ValVec a, auto) -> Val {
            std::vector<std::pair<Ver, Val>> v;
            if (!a.empty() && a[0].isArray()) for (auto &x : a[0]->arr->inner) v.push_back({need(x.asString(), "sort"), x});
            std::stable_sort(v.begin(), v.end(), [](auto &l, auto &r) { return cmpVer(l.first, r.first) < 0; });
            if (flag(a, 1, false)) std::reverse(v.begin(), v.end());
            ValVec o;
            for (auto &p : v) o.push_back(p.second);
            return nova_arr(o); });
        // inc(version, "major"|"minor"|"patch"|"premajor"|"preminor"|"prepatch"|"prerelease", identifier="")
        def(S, "inc", [need, fail](ValVec a, auto) -> Val {
            Ver v = need(str(a, 0), "inc");
            std::string what = str(a, 1, "patch"), id = str(a, 2);
            auto bumpPre = [&] {
                if (v.pre.empty()) { v.pre = id.empty() ? std::vector<std::string>{"0"} : std::vector<std::string>{id, "0"}; return; }
                if (allDigits(v.pre.back())) { v.pre.back() = std::to_string(std::stoll(v.pre.back()) + 1); return; }
                v.pre.push_back("0");
            };
            if (what == "major") { if (!(v.minor == 0 && v.patch == 0 && !v.pre.empty())) v.major++; v.minor = v.patch = 0; v.pre.clear(); }
            else if (what == "minor") { if (!(v.patch == 0 && !v.pre.empty())) v.minor++; v.patch = 0; v.pre.clear(); }
            else if (what == "patch") { if (v.pre.empty()) v.patch++; v.pre.clear(); }
            else if (what == "premajor") { v.major++; v.minor = v.patch = 0; v.pre.clear(); bumpPre(); }
            else if (what == "preminor") { v.minor++; v.patch = 0; v.pre.clear(); bumpPre(); }
            else if (what == "prepatch") { v.patch++; v.pre.clear(); bumpPre(); }
            else if (what == "prerelease") { if (v.pre.empty()) v.patch++; bumpPre(); }
            else fail("Std.Semver.inc: unknown release type '" + what + "'");
            v.build.clear();
            return nova_str(verStr(v)); });
        def(S, "diff", [need](ValVec a, auto) -> Val {
            Ver x = need(str(a, 0), "diff"), y = need(str(a, 1), "diff");
            if (cmpVer(x, y) == 0) return nova_null();
            bool pre = !x.pre.empty() || !y.pre.empty();
            if (x.major != y.major) return nova_str(pre ? "premajor" : "major");
            if (x.minor != y.minor) return nova_str(pre ? "preminor" : "minor");
            if (x.patch != y.patch) return nova_str(pre ? "prepatch" : "patch");
            return nova_str("prerelease"); });
        def(S, "satisfies", [fail](ValVec a, auto) -> Val {
            Ver v = parseVer(str(a, 0));
            if (!v.valid) return nova_bool(false);
            std::vector<CmpSet> sets;
            if (!parseRange(str(a, 1), sets)) fail("Std.Semver.satisfies: invalid range '" + str(a, 1) + "'");
            return nova_bool(satisfiesSets(v, sets, a.size() > 2 && optBool(a[2], "includePrerelease", false))); });
        def(S, "validRange", [](ValVec a, auto) -> Val { std::vector<CmpSet> sets; return nova_bool(parseRange(str(a, 0), sets)); });
        def(S, "maxSatisfying", [fail](ValVec a, auto) -> Val {
            std::vector<CmpSet> sets;
            if (!parseRange(str(a, 1), sets)) fail("Std.Semver.maxSatisfying: invalid range '" + str(a, 1) + "'");
            Val best = nova_null();
            Ver bv;
            bool have = false;
            if (!a.empty() && a[0].isArray())
                for (auto &x : a[0]->arr->inner)
                {
                    Ver v = parseVer(x.asString());
                    if (v.valid && satisfiesSets(v, sets, false) && (!have || cmpVer(v, bv) > 0)) { bv = v; best = x; have = true; }
                }
            return best; });
        def(S, "minSatisfying", [fail](ValVec a, auto) -> Val {
            std::vector<CmpSet> sets;
            if (!parseRange(str(a, 1), sets)) fail("Std.Semver.minSatisfying: invalid range '" + str(a, 1) + "'");
            Val best = nova_null();
            Ver bv;
            bool have = false;
            if (!a.empty() && a[0].isArray())
                for (auto &x : a[0]->arr->inner)
                {
                    Ver v = parseVer(x.asString());
                    if (v.valid && satisfiesSets(v, sets, false) && (!have || cmpVer(v, bv) < 0)) { bv = v; best = x; have = true; }
                }
            return best; });
        // coerce("v2.3 beta") -> "2.3.0"
        def(S, "coerce", [](ValVec a, auto) -> Val {
            std::string s = str(a, 0);
            size_t i = 0;
            while (i < s.size() && !isdigit((unsigned char)s[i])) i++;
            if (i >= s.size()) return nova_null();
            std::vector<std::string> parts;
            while (parts.size() < 3 && i < s.size() && isdigit((unsigned char)s[i]))
            {
                size_t st = i;
                while (i < s.size() && isdigit((unsigned char)s[i])) i++;
                parts.push_back(s.substr(st, i - st));
                if (i + 1 < s.size() && s[i] == '.' && isdigit((unsigned char)s[i + 1])) i++; else break;
            }
            while (parts.size() < 3) parts.push_back("0");
            return nova_str(std::to_string(std::stoll(parts[0])) + "." + std::to_string(std::stoll(parts[1])) + "." + std::to_string(std::stoll(parts[2]))); });
    }

    void regDev(StdCtx &c)
    {
        regColor(c);
        regLog(c);
        regTest(c);
        regArgs(c);
        regPrompt(c);
        regTemplate(c);
        regSemver(c);
    }
} // namespace novac
