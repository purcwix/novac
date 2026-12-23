// Extra prototype methods for strings and arrays (consulted by Executor::_getProp
// after the built-in method chains) and extra Object/Math/Number/Timers/Reflect functions.
#include "std_ext.h"
#include "../vm/vm.h"
#include "../runtime/utf8.h"
#include <algorithm>
#include <cmath>
#include <map>
#include <set>
#include <thread>
#include <chrono>

namespace novac
{
    using namespace sx;

    // ── string helpers ───────────────────────────────────────────────────────
    static std::vector<std::string> splitWords(const std::string &s)
    {
        // splits on non-alphanumerics and on lower->Upper / letter<->digit boundaries
        std::vector<std::string> words;
        std::string cur;
        auto flush = [&] { if (!cur.empty()) { words.push_back(cur); cur.clear(); } };
        for (size_t i = 0; i < s.size(); i++)
        {
            unsigned char c = s[i];
            bool alnum = isalnum(c) || c >= 0x80;
            if (!alnum) { flush(); continue; }
            if (!cur.empty())
            {
                unsigned char p = cur.back();
                bool lowerToUpper = islower(p) && isupper(c);
                bool digitBoundary = (isdigit(p) != 0) != (isdigit(c) != 0) && p < 0x80 && c < 0x80;
                bool acronymEnd = isupper(p) && isupper(c) && i + 1 < s.size() && islower((unsigned char)s[i + 1]);
                if (lowerToUpper || digitBoundary || acronymEnd) flush();
            }
            cur += (char)c;
        }
        flush();
        return words;
    }
    static std::string lowerA(std::string s) { for (auto &c : s) c = (char)tolower((unsigned char)c); return s; }
    static std::string upperFirst(std::string s)
    {
        if (!s.empty()) s[0] = (char)toupper((unsigned char)s[0]);
        return s;
    }

    // Latin letter + combining mark composition (covers the common European range)
    struct Comp { const char *base; const char *mark; const char *composed; };
    static const Comp COMPOSE[] = {
        {"A", "\xCC\x80", "À"}, {"A", "\xCC\x81", "Á"}, {"A", "\xCC\x82", "Â"}, {"A", "\xCC\x83", "Ã"}, {"A", "\xCC\x88", "Ä"}, {"A", "\xCC\x8A", "Å"},
        {"C", "\xCC\xA7", "Ç"}, {"E", "\xCC\x80", "È"}, {"E", "\xCC\x81", "É"}, {"E", "\xCC\x82", "Ê"}, {"E", "\xCC\x88", "Ë"},
        {"I", "\xCC\x80", "Ì"}, {"I", "\xCC\x81", "Í"}, {"I", "\xCC\x82", "Î"}, {"I", "\xCC\x88", "Ï"}, {"N", "\xCC\x83", "Ñ"},
        {"O", "\xCC\x80", "Ò"}, {"O", "\xCC\x81", "Ó"}, {"O", "\xCC\x82", "Ô"}, {"O", "\xCC\x83", "Õ"}, {"O", "\xCC\x88", "Ö"},
        {"U", "\xCC\x80", "Ù"}, {"U", "\xCC\x81", "Ú"}, {"U", "\xCC\x82", "Û"}, {"U", "\xCC\x88", "Ü"}, {"Y", "\xCC\x81", "Ý"},
        {"a", "\xCC\x80", "à"}, {"a", "\xCC\x81", "á"}, {"a", "\xCC\x82", "â"}, {"a", "\xCC\x83", "ã"}, {"a", "\xCC\x88", "ä"}, {"a", "\xCC\x8A", "å"},
        {"c", "\xCC\xA7", "ç"}, {"e", "\xCC\x80", "è"}, {"e", "\xCC\x81", "é"}, {"e", "\xCC\x82", "ê"}, {"e", "\xCC\x88", "ë"},
        {"i", "\xCC\x80", "ì"}, {"i", "\xCC\x81", "í"}, {"i", "\xCC\x82", "î"}, {"i", "\xCC\x88", "ï"}, {"n", "\xCC\x83", "ñ"},
        {"o", "\xCC\x80", "ò"}, {"o", "\xCC\x81", "ó"}, {"o", "\xCC\x82", "ô"}, {"o", "\xCC\x83", "õ"}, {"o", "\xCC\x88", "ö"},
        {"u", "\xCC\x80", "ù"}, {"u", "\xCC\x81", "ú"}, {"u", "\xCC\x82", "û"}, {"u", "\xCC\x88", "ü"}, {"y", "\xCC\x81", "ý"}, {"y", "\xCC\x88", "ÿ"},
    };
    static std::string replaceAllStr(std::string s, const std::string &f, const std::string &t)
    {
        if (f.empty()) return s;
        size_t pos = 0;
        while ((pos = s.find(f, pos)) != std::string::npos) { s.replace(pos, f.size(), t); pos += t.size(); }
        return s;
    }
    static std::string normalizeStr(std::string s, const std::string &form)
    {
        bool decompose = form == "NFD" || form == "NFKD";
        for (auto &c : COMPOSE)
        {
            if (decompose) s = replaceAllStr(s, c.composed, std::string(c.base) + c.mark);
            else s = replaceAllStr(s, std::string(c.base) + c.mark, c.composed);
        }
        return s;
    }

    static std::string formatStr(const std::string &fmt, const ValVec &args)
    {
        // "{}" next positional, "{0}" index, "{name}" key of an object argument, "{{" / "}}" escapes
        std::string out;
        size_t next = 0;
        for (size_t i = 0; i < fmt.size(); i++)
        {
            if (fmt[i] == '{' && i + 1 < fmt.size() && fmt[i + 1] == '{') { out += '{'; i++; }
            else if (fmt[i] == '}' && i + 1 < fmt.size() && fmt[i + 1] == '}') { out += '}'; i++; }
            else if (fmt[i] == '{')
            {
                size_t e = fmt.find('}', i);
                if (e == std::string::npos) { out += fmt.substr(i); break; }
                std::string key = fmt.substr(i + 1, e - i - 1);
                Val v;
                if (key.empty()) v = next < args.size() ? args[next++] : nova_null();
                else if (isdigit((unsigned char)key[0])) { size_t k = (size_t)std::stoul(key); v = k < args.size() ? args[k] : nova_null(); }
                else
                {
                    v = nova_null();
                    for (auto &a : args)
                        if (a.isObject() && a->obj->has(key)) { v = a->obj->get(key); break; }
                }
                out += (v && !v.isNull()) ? v.asString() : "null";
                i = e;
            }
            else out += fmt[i];
        }
        return out;
    }

    bool stringExtMethod(Executor *exe, Val obj, const std::string &key, Val &out)
    {
        const std::string &s = obj->sval;
        auto mk = [&](NativeFn fn) { out = NovaValue::makeNative(std::move(fn), key); return true; };

        if (key == "reverse")
            return mk([obj](ValVec, auto) -> Val {
                auto cps = utf8::codepoints(obj->sval);
                std::string r;
                for (auto it = cps.rbegin(); it != cps.rend(); ++it) r += *it;
                return nova_str(r); });
        if (key == "lines")
            return mk([obj](ValVec, auto) -> Val {
                ValVec v;
                std::string cur;
                const std::string &t = obj->sval;
                for (size_t i = 0; i < t.size(); i++)
                {
                    if (t[i] == '\r' && i + 1 < t.size() && t[i + 1] == '\n') i++;
                    if (t[i] == '\n' || t[i] == '\r') { v.push_back(nova_str(cur)); cur.clear(); }
                    else cur += t[i];
                }
                if (!cur.empty()) v.push_back(nova_str(cur));
                return nova_arr(v); });
        if (key == "words")
            return mk([obj](ValVec, auto) -> Val {
                ValVec v;
                std::string cur;
                for (char c : obj->sval)
                {
                    if (isspace((unsigned char)c)) { if (!cur.empty()) { v.push_back(nova_str(cur)); cur.clear(); } }
                    else cur += c;
                }
                if (!cur.empty()) v.push_back(nova_str(cur));
                return nova_arr(v); });
        if (key == "count")
            return mk([obj](ValVec a, auto) -> Val {
                std::string sub = str(a, 0);
                if (sub.empty()) return nova_num(0);
                int n = 0;
                size_t pos = 0;
                while ((pos = obj->sval.find(sub, pos)) != std::string::npos) { n++; pos += sub.size(); }
                return nova_num(n); });
        if (key == "center")
            return mk([obj](ValVec a, auto) -> Val {
                int w = (int)num(a, 0);
                std::string pad = str(a, 1, " ");
                int len = (int)utf8::length(obj->sval);
                if (w <= len || pad.empty()) return obj;
                int total = w - len, left = total / 2, right = total - left;
                auto fill = [&](int n) { std::string r; auto cps = utf8::codepoints(pad); for (int i = 0; i < n; i++) r += cps[i % cps.size()]; return r; };
                return nova_str(fill(left) + obj->sval + fill(right)); });
        if (key == "capitalize")
            return mk([obj](ValVec, auto) -> Val { std::string t = lowerA(obj->sval); return nova_str(upperFirst(t)); });
        if (key == "title")
            return mk([obj](ValVec, auto) -> Val {
                std::string t = obj->sval;
                bool start = true;
                for (auto &c : t)
                {
                    if (isspace((unsigned char)c)) start = true;
                    else if (start) { c = (char)toupper((unsigned char)c); start = false; }
                    else c = (char)tolower((unsigned char)c);
                }
                return nova_str(t); });
        if (key == "camelCase" || key == "pascalCase" || key == "snakeCase" || key == "kebabCase" || key == "constantCase")
        {
            std::string k = key;
            return mk([obj, k](ValVec, auto) -> Val {
                auto w = splitWords(obj->sval);
                std::string r;
                for (size_t i = 0; i < w.size(); i++)
                {
                    std::string lw = lowerA(w[i]);
                    if (k == "camelCase") r += i == 0 ? lw : upperFirst(lw);
                    else if (k == "pascalCase") r += upperFirst(lw);
                    else if (k == "snakeCase") r += (i ? "_" : "") + lw;
                    else if (k == "kebabCase") r += (i ? "-" : "") + lw;
                    else { std::string up = w[i]; for (auto &c : up) c = (char)toupper((unsigned char)c); r += (i ? "_" : "") + up; }
                }
                return nova_str(r); });
        }
        if (key == "isNumeric")
            return mk([obj](ValVec, auto) -> Val {
                const std::string &t = obj->sval;
                if (t.empty()) return nova_bool(false);
                char *end = nullptr;
                std::strtod(t.c_str(), &end);
                return nova_bool(end && *end == 0 && !isspace((unsigned char)t[0])); });
        if (key == "isBlank")
            return mk([obj](ValVec, auto) -> Val {
                for (char c : obj->sval) if (!isspace((unsigned char)c)) return nova_bool(false);
                return nova_bool(true); });
        // localeCompare: case-insensitive first (so "a" < "B"), then lowercase before uppercase; returns -1/0/1
        if (key == "localeCompare")
            return mk([obj](ValVec a, auto) -> Val {
                std::string x = obj->sval, y = str(a, 0);
                std::string lx = lowerA(x), ly = lowerA(y);
                if (lx != ly) return nova_num(lx < ly ? -1 : 1);
                if (x == y) return nova_num(0);
                for (size_t i = 0; i < x.size() && i < y.size(); i++)
                    if (x[i] != y[i]) return nova_num(islower((unsigned char)x[i]) ? -1 : 1);
                return nova_num(x.size() < y.size() ? -1 : 1); });
        if (key == "codePointAt")
            return mk([obj](ValVec a, auto) -> Val {
                auto cps = utf8::codepoints(obj->sval);
                int i = (int)num(a, 0);
                if (i < 0 || i >= (int)cps.size()) return nova_null();
                const std::string &c = cps[i];
                unsigned char b = c[0];
                unsigned long cp = b < 0x80 ? b : (b >> 5) == 6 ? b & 0x1F : (b >> 4) == 14 ? b & 0x0F : b & 0x07;
                for (size_t k = 1; k < c.size(); k++) cp = (cp << 6) | (c[k] & 0x3F);
                return nova_num((double)cp); });
        if (key == "normalize")
            return mk([obj](ValVec a, auto) -> Val { return nova_str(normalizeStr(obj->sval, str(a, 0, "NFC"))); });
        if (key == "format")
            return mk([obj](ValVec a, auto) -> Val { return nova_str(formatStr(obj->sval, a)); });
        if (key == "truncate")
            return mk([obj](ValVec a, auto) -> Val {
                int n = (int)num(a, 0, 80);
                std::string suffix = str(a, 1, "...");
                if ((int)utf8::length(obj->sval) <= n) return obj;
                int keep = std::max(0, n - (int)utf8::length(suffix));
                return nova_str(utf8::substr(obj->sval, 0, keep) + suffix); });
        // match(regex) — first match (or all full matches for a global regex), null when nothing matches
        if (key == "match" || key == "matchAll")
        {
            bool all = key == "matchAll";
            return mk([obj, exe, all](ValVec a, auto cs) -> Val {
                if (a.empty()) return nova_null();
                Val re = a[0];
                if (!re.isObject() || !re->obj->has("exec"))
                {
                    // plain string: literal search
                    std::string needle = re.asString();
                    size_t pos = obj->sval.find(needle);
                    if (pos == std::string::npos) return all ? nova_arr() : nova_null();
                    Val m = nova_obj();
                    put(m, "index", (double)pos);
                    put(m, "0", needle);
                    return all ? nova_arr({m}) : m;
                }
                bool global = optBool(re, "global", false);
                if (all || global)
                {
                    Val ma = exe->callFunction(re->obj->get("matchAll"), {nova_str(obj->sval)}, cs);
                    if (all) return ma;
                    ValVec out;
                    if (ma.isArray())
                        for (auto &m : ma->arr->inner)
                        {
                            Val arr = getk(m, "array");
                            if (arr && arr.isArray() && !arr->arr->inner.empty()) out.push_back(arr->arr->inner[0]);
                        }
                    return out.empty() ? nova_null() : nova_arr(out);
                }
                return exe->callFunction(re->obj->get("exec"), {nova_str(obj->sval)}, cs); });
        }
        (void)s;
        return false;
    }

    // ── array methods ────────────────────────────────────────────────────────
    static bool truthy(const Val &v) { return v && v.asBool(); }

    static int cmpVals(const Val &a, const Val &b)
    {
        if (a.isNumber() && b.isNumber()) return a.asNumber() < b.asNumber() ? -1 : a.asNumber() > b.asNumber() ? 1 : 0;
        std::string x = a.asString(), y = b.asString();
        return x < y ? -1 : x > y ? 1 : 0;
    }

    bool arrayExtMethod(Executor *exe, Val obj, const std::string &key, Val &out)
    {
        auto mk = [&](NativeFn fn) { out = NovaValue::makeNative(std::move(fn), key); return true; };
        auto call1 = [exe](const Val &fn, const Val &x, int i, std::shared_ptr<Scope> cs) { return exe->callFunction(fn, {x, nova_num(i)}, cs); };

        if (key == "findLast" || key == "findLastIndex")
        {
            bool idx = key == "findLastIndex";
            return mk([obj, call1, idx](ValVec a, auto cs) -> Val {
                auto &v = obj->arr->inner;
                if (a.empty() || !a[0].isFunction()) return idx ? nova_num(-1) : nova_null();
                for (int i = (int)v.size() - 1; i >= 0; i--)
                    if (truthy(call1(a[0], v[i], i, cs))) return idx ? nova_num(i) : v[i];
                return idx ? nova_num(-1) : nova_null(); });
        }
        if (key == "chunk")
            return mk([obj](ValVec a, auto) -> Val {
                int n = std::max(1, (int)num(a, 0, 1));
                auto &v = obj->arr->inner;
                ValVec out;
                for (size_t i = 0; i < v.size(); i += n)
                    out.push_back(nova_arr(ValVec(v.begin() + i, v.begin() + std::min(v.size(), i + (size_t)n))));
                return nova_arr(out); });
        if (key == "zip")
            return mk([obj](ValVec a, auto) -> Val {
                auto &v = obj->arr->inner;
                size_t n = v.size();
                for (auto &o : a) if (o.isArray()) n = std::min(n, o->arr->inner.size());
                ValVec out;
                for (size_t i = 0; i < n; i++)
                {
                    ValVec row{v[i]};
                    for (auto &o : a) if (o.isArray()) row.push_back(o->arr->inner[i]);
                    out.push_back(nova_arr(row));
                }
                return nova_arr(out); });
        if (key == "unique")
            return mk([obj, exe](ValVec a, auto cs) -> Val {
                ValVec out;
                std::vector<Val> keys;
                for (auto &x : obj->arr->inner)
                {
                    Val k = (!a.empty() && a[0].isFunction()) ? exe->callFunction(a[0], {x}, cs) : x;
                    bool seen = false;
                    for (auto &s : keys) if (s == k) { seen = true; break; }
                    if (!seen) { keys.push_back(k); out.push_back(x); }
                }
                return nova_arr(out); });
        if (key == "sum")
            return mk([obj](ValVec, auto) -> Val { double t = 0; for (auto &x : obj->arr->inner) t += x.asNumber(); return nova_num(t); });
        if (key == "average" || key == "mean")
            return mk([obj](ValVec, auto) -> Val {
                auto &v = obj->arr->inner;
                if (v.empty()) return nova_null();
                double t = 0; for (auto &x : v) t += x.asNumber();
                return nova_num(t / v.size()); });
        if (key == "min" || key == "max")
        {
            bool mx = key == "max";
            return mk([obj, mx](ValVec, auto) -> Val {
                auto &v = obj->arr->inner;
                if (v.empty()) return nova_null();
                Val best = v[0];
                for (auto &x : v) if (mx ? cmpVals(x, best) > 0 : cmpVals(x, best) < 0) best = x;
                return best; });
        }
        if (key == "groupBy")
            return mk([obj, exe](ValVec a, auto cs) -> Val {
                Val o = nova_obj();
                if (a.empty() || !a[0].isFunction()) return o;
                for (auto &x : obj->arr->inner)
                {
                    std::string k = exe->callFunction(a[0], {x}, cs).asString();
                    Val g = o->obj->get(k);
                    if (!g || !g.isArray()) { g = nova_arr(); o->obj->set(k, g); }
                    g->arr->push(x);
                }
                return o; });
        if (key == "countBy")
            return mk([obj, exe](ValVec a, auto cs) -> Val {
                Val o = nova_obj();
                if (a.empty() || !a[0].isFunction()) return o;
                for (auto &x : obj->arr->inner)
                {
                    std::string k = exe->callFunction(a[0], {x}, cs).asString();
                    Val c = o->obj->get(k);
                    o->obj->set(k, nova_num((c && c.isNumber() ? c.asNumber() : 0) + 1));
                }
                return o; });
        if (key == "take" || key == "drop")
        {
            bool take = key == "take";
            return mk([obj, take](ValVec a, auto) -> Val {
                auto &v = obj->arr->inner;
                size_t n = (size_t)std::max(0.0, num(a, 0, 1));
                n = std::min(n, v.size());
                return take ? nova_arr(ValVec(v.begin(), v.begin() + n)) : nova_arr(ValVec(v.begin() + n, v.end())); });
        }
        if (key == "partition")
            return mk([obj, call1](ValVec a, auto cs) -> Val {
                ValVec yes, no;
                if (a.empty() || !a[0].isFunction()) return nova_arr({nova_arr(obj->arr->inner), nova_arr()});
                int i = 0;
                for (auto &x : obj->arr->inner) (truthy(call1(a[0], x, i++, cs)) ? yes : no).push_back(x);
                return nova_arr({nova_arr(yes), nova_arr(no)}); });
        if (key == "sortBy")
            return mk([obj, exe](ValVec a, auto cs) -> Val {
                std::vector<std::pair<Val, Val>> keyed;
                for (auto &x : obj->arr->inner)
                {
                    Val k = a.empty() ? x : a[0].isFunction() ? exe->callFunction(a[0], {x}, cs) : (x.isObject() ? x->obj->get(a[0].asString()) : x);
                    keyed.push_back({k ? k : nova_null(), x});
                }
                std::stable_sort(keyed.begin(), keyed.end(), [](auto &l, auto &r) { return cmpVals(l.first, r.first) < 0; });
                ValVec out;
                for (auto &p : keyed) out.push_back(p.second);
                return nova_arr(out); });
        if (key == "compact")
            return mk([obj](ValVec, auto) -> Val {
                ValVec out;
                for (auto &x : obj->arr->inner) if (x.asBool()) out.push_back(x);
                return nova_arr(out); });
        if (key == "first")
            return mk([obj](ValVec, auto) -> Val { return obj->arr->inner.empty() ? nova_null() : obj->arr->inner.front(); });
        if (key == "last")
            return mk([obj](ValVec, auto) -> Val { return obj->arr->inner.empty() ? nova_null() : obj->arr->inner.back(); });
        if (key == "intersect" || key == "difference" || key == "union")
        {
            std::string k = key;
            return mk([obj, k](ValVec a, auto) -> Val {
                ValVec other = (!a.empty() && a[0].isArray()) ? a[0]->arr->inner : ValVec{};
                auto in = [](const ValVec &v, const Val &x) { for (auto &y : v) if (y == x) return true; return false; };
                ValVec out;
                for (auto &x : obj->arr->inner)
                {
                    bool inOther = in(other, x);
                    if ((k == "intersect" && inOther) || (k == "difference" && !inOther) || k == "union")
                        if (!in(out, x)) out.push_back(x);
                }
                if (k == "union") for (auto &x : other) if (!in(out, x)) out.push_back(x);
                return nova_arr(out); });
        }
        if (key == "copyWithin")
            return mk([obj](ValVec a, auto) -> Val {
                auto &v = obj->arr->inner;
                long n = (long)v.size();
                auto norm = [&](double d, long def) { if (a.empty()) return def; long x = (long)d; if (x < 0) x += n; return std::max(0L, std::min(n, x)); };
                long target = norm(num(a, 0), 0), st = a.size() > 1 ? norm(num(a, 1), 0) : 0, en = a.size() > 2 ? norm(num(a, 2), n) : n;
                ValVec seg(v.begin() + st, v.begin() + std::max(st, en));
                for (size_t i = 0; i < seg.size() && target + (long)i < n; i++) v[target + i] = seg[i];
                return obj; });
        if (key == "shuffle")
            return mk([obj](ValVec, auto) -> Val {
                ValVec v = obj->arr->inner;
                for (size_t i = v.size(); i > 1; i--) std::swap(v[i - 1], v[(size_t)(std::rand() % i)]);
                return nova_arr(v); });
        return false;
    }

    // ═════════════════════════════════════════════════════════════════════════
    //  extra functions in existing namespaces: Object, Math, Number, Timers, Reflect, Array
    // ═════════════════════════════════════════════════════════════════════════
    static Val deepClone(const Val &v, int depth = 0)
    {
        if (depth > 200) return v;
        if (v.isArray())
        {
            ValVec o;
            for (auto &e : v->arr->inner) o.push_back(deepClone(e, depth + 1));
            return nova_arr(o);
        }
        if (v.isObject())
        {
            Val o = nova_obj();
            for (auto &k : v->obj->keys()) o->obj->set(k, deepClone(v->obj->get(k), depth + 1));
            return o;
        }
        return v;
    }
    static bool deepEqual(const Val &a, const Val &b, int depth = 0)
    {
        if (depth > 200) return false;
        if (a.isArray() && b.isArray())
        {
            auto &x = a->arr->inner, &y = b->arr->inner;
            if (x.size() != y.size()) return false;
            for (size_t i = 0; i < x.size(); i++) if (!deepEqual(x[i], y[i], depth + 1)) return false;
            return true;
        }
        if (a.isObject() && b.isObject())
        {
            auto ka = a->obj->keys();
            if (ka.size() != b->obj->keys().size()) return false;
            for (auto &k : ka)
            {
                if (!b->obj->has(k)) return false;
                if (!deepEqual(a->obj->get(k), b->obj->get(k), depth + 1)) return false;
            }
            return true;
        }
        if (a.isArray() || b.isArray() || a.isObject() || b.isObject()) return false;
        return a == b;
    }
    static Val deepMerge(const Val &a, const Val &b)
    {
        Val o = deepClone(a);
        if (!b.isObject()) return o;
        for (auto &k : b->obj->keys())
        {
            Val bv = b->obj->get(k), av = o->obj->get(k);
            if (av && av.isObject() && bv.isObject()) o->obj->set(k, deepMerge(av, bv));
            else o->obj->set(k, deepClone(bv));
        }
        return o;
    }

    static std::string commas(const std::string &digits, const std::string &sep)
    {
        std::string o;
        int n = (int)digits.size();
        for (int i = 0; i < n; i++) { if (i && (n - i) % 3 == 0) o += sep; o += digits[i]; }
        return o;
    }

    void regMisc(StdCtx &c)
    {
        auto fail = c.fail;
        Val O = ns(c, "Object");
        def(O, "deepClone", [](ValVec a, auto) -> Val { return a.empty() ? nova_null() : deepClone(a[0]); });
        def(O, "deepEqual", [](ValVec a, auto) -> Val { return nova_bool(a.size() > 1 && deepEqual(a[0], a[1])); });
        def(O, "merge", [](ValVec a, auto) -> Val {
            Val r = nova_obj();
            for (auto &o : a) r = deepMerge(r, o);
            return r; });
        def(O, "pick", [](ValVec a, auto) -> Val {
            Val r = nova_obj();
            if (a.empty() || !a[0].isObject()) return r;
            for (size_t i = 1; i < a.size(); i++)
            {
                if (a[i].isArray()) { for (auto &k : a[i]->arr->inner) if (a[0]->obj->has(k.asString())) r->obj->set(k.asString(), a[0]->obj->get(k.asString())); }
                else if (a[0]->obj->has(a[i].asString())) r->obj->set(a[i].asString(), a[0]->obj->get(a[i].asString()));
            }
            return r; });
        def(O, "omit", [](ValVec a, auto) -> Val {
            if (a.empty() || !a[0].isObject()) return nova_obj();
            Val r = nova_obj();
            std::set<std::string> drop;
            for (size_t i = 1; i < a.size(); i++)
            {
                if (a[i].isArray()) for (auto &k : a[i]->arr->inner) drop.insert(k.asString());
                else drop.insert(a[i].asString());
            }
            for (auto &k : a[0]->obj->keys()) if (!drop.count(k)) r->obj->set(k, a[0]->obj->get(k));
            return r; });
        Executor *exe = c.exe;
        def(O, "mapValues", [exe](ValVec a, auto cs) -> Val {
            Val r = nova_obj();
            if (a.size() < 2 || !a[0].isObject() || !a[1].isFunction()) return r;
            for (auto &k : a[0]->obj->keys()) r->obj->set(k, exe->callFunction(a[1], {a[0]->obj->get(k), nova_str(k)}, cs));
            return r; });
        def(O, "mapKeys", [exe](ValVec a, auto cs) -> Val {
            Val r = nova_obj();
            if (a.size() < 2 || !a[0].isObject() || !a[1].isFunction()) return r;
            for (auto &k : a[0]->obj->keys()) r->obj->set(exe->callFunction(a[1], {nova_str(k), a[0]->obj->get(k)}, cs).asString(), a[0]->obj->get(k));
            return r; });
        def(O, "filter", [exe](ValVec a, auto cs) -> Val {
            Val r = nova_obj();
            if (a.size() < 2 || !a[0].isObject() || !a[1].isFunction()) return r;
            for (auto &k : a[0]->obj->keys()) if (exe->callFunction(a[1], {a[0]->obj->get(k), nova_str(k)}, cs).asBool()) r->obj->set(k, a[0]->obj->get(k));
            return r; });
        def(O, "invert", [](ValVec a, auto) -> Val {
            Val r = nova_obj();
            if (!a.empty() && a[0].isObject()) for (auto &k : a[0]->obj->keys()) r->obj->set(a[0]->obj->get(k).asString(), nova_str(k));
            return r; });
        def(O, "isEmpty", [](ValVec a, auto) -> Val { return nova_bool(a.empty() || !a[0].isObject() || a[0]->obj->inner.empty()); });
        // get(obj, "a.b[0].c", default) / set(obj, path, value) — path access
        def(O, "getPath", [](ValVec a, auto) -> Val {
            Val cur = a.empty() ? nova_null() : a[0];
            std::string path = str(a, 1), tok;
            std::vector<std::string> parts;
            for (char ch : path) { if (ch == '.' || ch == '[' || ch == ']') { if (!tok.empty()) parts.push_back(tok); tok.clear(); } else tok += ch; }
            if (!tok.empty()) parts.push_back(tok);
            for (auto &p : parts)
            {
                Val nx;
                if (cur.isArray()) { int i = std::atoi(p.c_str()); nx = (i >= 0 && i < (int)cur->arr->inner.size()) ? cur->arr->inner[i] : nullptr; }
                else if (cur.isObject()) nx = cur->obj->get(p);
                if (!nx) return a.size() > 2 ? a[2] : nova_null();
                cur = nx;
            }
            return cur; });
        def(O, "setPath", [](ValVec a, auto) -> Val {
            if (a.empty() || !a[0].isObject()) return nova_null();
            std::string path = str(a, 1), tok;
            std::vector<std::string> parts;
            for (char ch : path) { if (ch == '.') { if (!tok.empty()) parts.push_back(tok); tok.clear(); } else tok += ch; }
            if (!tok.empty()) parts.push_back(tok);
            Val cur = a[0];
            for (size_t i = 0; i + 1 < parts.size(); i++)
            {
                Val nx = cur->obj->get(parts[i]);
                if (!nx || !nx.isObject()) { nx = nova_obj(); cur->obj->set(parts[i], nx); }
                cur = nx;
            }
            if (!parts.empty()) cur->obj->set(parts.back(), a.size() > 2 ? a[2] : nova_null());
            return a[0]; });

        // ── Math statistics, vectors, matrices ───────────────────────────────
        Val M = ns(c, "Math");
        auto nums = [](const Val &v) { std::vector<double> o; if (v && v.isArray()) for (auto &x : v->arr->inner) o.push_back(x.asNumber()); return o; };
        def(M, "mean", [nums](ValVec a, auto) -> Val { auto v = nums(a.empty() ? nullptr : a[0]); if (v.empty()) return nova_null(); double t = 0; for (double x : v) t += x; return nova_num(t / v.size()); });
        def(M, "sum", [nums](ValVec a, auto) -> Val { auto v = nums(a.empty() ? nullptr : a[0]); double t = 0; for (double x : v) t += x; return nova_num(t); });
        def(M, "product", [nums](ValVec a, auto) -> Val { auto v = nums(a.empty() ? nullptr : a[0]); double t = 1; for (double x : v) t *= x; return nova_num(t); });
        def(M, "median", [nums](ValVec a, auto) -> Val {
            auto v = nums(a.empty() ? nullptr : a[0]);
            if (v.empty()) return nova_null();
            std::sort(v.begin(), v.end());
            size_t n = v.size();
            return nova_num(n % 2 ? v[n / 2] : (v[n / 2 - 1] + v[n / 2]) / 2); });
        def(M, "mode", [nums](ValVec a, auto) -> Val {
            auto v = nums(a.empty() ? nullptr : a[0]);
            if (v.empty()) return nova_null();
            std::map<double, int> cnt;
            for (double x : v) cnt[x]++;
            double best = v[0]; int bc = 0;
            for (auto &[k, n] : cnt) if (n > bc) { bc = n; best = k; }
            return nova_num(best); });
        auto variance = [nums](const Val &v, bool sample) -> double {
            auto x = nums(v);
            size_t n = x.size();
            if (n < (sample ? 2u : 1u)) return NAN;
            double m = 0; for (double d : x) m += d; m /= n;
            double s = 0; for (double d : x) s += (d - m) * (d - m);
            return s / (sample ? n - 1 : n);
        };
        def(M, "variance", [variance](ValVec a, auto) -> Val { double r = variance(a.empty() ? nullptr : a[0], flag(a, 1, false)); return std::isnan(r) ? nova_null() : nova_num(r); });
        def(M, "stddev", [variance](ValVec a, auto) -> Val { double r = variance(a.empty() ? nullptr : a[0], flag(a, 1, false)); return std::isnan(r) ? nova_null() : nova_num(std::sqrt(r)); });
        def(M, "percentile", [nums](ValVec a, auto) -> Val {
            auto v = nums(a.empty() ? nullptr : a[0]);
            if (v.empty()) return nova_null();
            std::sort(v.begin(), v.end());
            double p = std::max(0.0, std::min(100.0, num(a, 1, 50))) / 100.0 * (v.size() - 1);
            size_t lo = (size_t)std::floor(p), hi = (size_t)std::ceil(p);
            return nova_num(v[lo] + (v[hi] - v[lo]) * (p - lo)); });
        def(M, "range", [nums](ValVec a, auto) -> Val {
            auto v = nums(a.empty() ? nullptr : a[0]);
            if (v.empty()) return nova_null();
            return nova_num(*std::max_element(v.begin(), v.end()) - *std::min_element(v.begin(), v.end())); });
        def(M, "correlation", [nums](ValVec a, auto) -> Val {
            auto x = nums(a.size() > 0 ? a[0] : nullptr), y = nums(a.size() > 1 ? a[1] : nullptr);
            if (x.size() != y.size() || x.size() < 2) return nova_null();
            double mx = 0, my = 0; for (size_t i = 0; i < x.size(); i++) { mx += x[i]; my += y[i]; }
            mx /= x.size(); my /= x.size();
            double sxy = 0, sxx = 0, syy = 0;
            for (size_t i = 0; i < x.size(); i++) { sxy += (x[i] - mx) * (y[i] - my); sxx += (x[i] - mx) * (x[i] - mx); syy += (y[i] - my) * (y[i] - my); }
            return (sxx == 0 || syy == 0) ? nova_null() : nova_num(sxy / std::sqrt(sxx * syy)); });
        def(M, "degrees", [](ValVec a, auto) -> Val { return nova_num(num(a, 0) * 180.0 / M_PI); });
        def(M, "radians", [](ValVec a, auto) -> Val { return nova_num(num(a, 0) * M_PI / 180.0); });
        def(M, "lerp", [](ValVec a, auto) -> Val { return nova_num(num(a, 0) + (num(a, 1) - num(a, 0)) * num(a, 2)); });
        def(M, "mapRange", [](ValVec a, auto) -> Val {
            double x = num(a, 0), a1 = num(a, 1), a2 = num(a, 2), b1 = num(a, 3), b2 = num(a, 4);
            return nova_num(a2 == a1 ? b1 : b1 + (x - a1) * (b2 - b1) / (a2 - a1)); });
        def(M, "factorial", [fail](ValVec a, auto) -> Val {
            double n = num(a, 0);
            if (n < 0 || n != std::floor(n) || n > 170) fail("Std.Math.factorial: n must be an integer between 0 and 170");
            double r = 1; for (int i = 2; i <= (int)n; i++) r *= i; return nova_num(r); });
        def(M, "isPrime", [](ValVec a, auto) -> Val {
            double d = num(a, 0);
            if (d < 2 || d != std::floor(d)) return nova_bool(false);
            long long n = (long long)d;
            if (n < 4) return nova_bool(true);
            if (n % 2 == 0) return nova_bool(false);
            for (long long i = 3; i * i <= n; i += 2) if (n % i == 0) return nova_bool(false);
            return nova_bool(true); });

        // Vec — plain number arrays
        Val V = ns(c, "Vec");
        auto vecOp = [nums, fail](const char *who, const ValVec &a, const std::function<double(double, double)> &f) -> Val {
            auto x = nums(a.size() > 0 ? a[0] : nullptr), y = nums(a.size() > 1 ? a[1] : nullptr);
            if (x.size() != y.size()) fail(std::string("Std.Vec.") + who + ": vectors must have the same length");
            ValVec o;
            for (size_t i = 0; i < x.size(); i++) o.push_back(nova_num(f(x[i], y[i])));
            return nova_arr(o);
        };
        def(V, "add", [vecOp](ValVec a, auto) -> Val { return vecOp("add", a, [](double x, double y) { return x + y; }); });
        def(V, "sub", [vecOp](ValVec a, auto) -> Val { return vecOp("sub", a, [](double x, double y) { return x - y; }); });
        def(V, "mul", [vecOp](ValVec a, auto) -> Val { return vecOp("mul", a, [](double x, double y) { return x * y; }); });
        def(V, "scale", [nums](ValVec a, auto) -> Val { auto x = nums(a.empty() ? nullptr : a[0]); double k = num(a, 1, 1); ValVec o; for (double d : x) o.push_back(nova_num(d * k)); return nova_arr(o); });
        def(V, "dot", [nums, fail](ValVec a, auto) -> Val {
            auto x = nums(a.size() > 0 ? a[0] : nullptr), y = nums(a.size() > 1 ? a[1] : nullptr);
            if (x.size() != y.size()) fail("Std.Vec.dot: vectors must have the same length");
            double t = 0; for (size_t i = 0; i < x.size(); i++) t += x[i] * y[i]; return nova_num(t); });
        def(V, "cross", [nums, fail](ValVec a, auto) -> Val {
            auto x = nums(a.size() > 0 ? a[0] : nullptr), y = nums(a.size() > 1 ? a[1] : nullptr);
            if (x.size() != 3 || y.size() != 3) fail("Std.Vec.cross: needs two 3-dimensional vectors");
            return nova_arr({nova_num(x[1] * y[2] - x[2] * y[1]), nova_num(x[2] * y[0] - x[0] * y[2]), nova_num(x[0] * y[1] - x[1] * y[0])}); });
        def(V, "norm", [nums](ValVec a, auto) -> Val { auto x = nums(a.empty() ? nullptr : a[0]); double t = 0; for (double d : x) t += d * d; return nova_num(std::sqrt(t)); });
        def(V, "normalize", [nums](ValVec a, auto) -> Val {
            auto x = nums(a.empty() ? nullptr : a[0]); double t = 0; for (double d : x) t += d * d; t = std::sqrt(t);
            ValVec o; for (double d : x) o.push_back(nova_num(t == 0 ? 0 : d / t)); return nova_arr(o); });
        def(V, "distance", [nums, fail](ValVec a, auto) -> Val {
            auto x = nums(a.size() > 0 ? a[0] : nullptr), y = nums(a.size() > 1 ? a[1] : nullptr);
            if (x.size() != y.size()) fail("Std.Vec.distance: vectors must have the same length");
            double t = 0; for (size_t i = 0; i < x.size(); i++) t += (x[i] - y[i]) * (x[i] - y[i]); return nova_num(std::sqrt(t)); });
        def(V, "angle", [nums](ValVec a, auto) -> Val {
            auto x = nums(a.size() > 0 ? a[0] : nullptr), y = nums(a.size() > 1 ? a[1] : nullptr);
            if (x.size() != y.size() || x.empty()) return nova_null();
            double d = 0, nx = 0, ny = 0;
            for (size_t i = 0; i < x.size(); i++) { d += x[i] * y[i]; nx += x[i] * x[i]; ny += y[i] * y[i]; }
            if (nx == 0 || ny == 0) return nova_null();
            return nova_num(std::acos(std::max(-1.0, std::min(1.0, d / std::sqrt(nx * ny))))); });

        // Matrix — arrays of number rows
        Val Mx = ns(c, "Matrix");
        auto mat = [nums](const Val &v) { std::vector<std::vector<double>> m; if (v && v.isArray()) for (auto &r : v->arr->inner) m.push_back(nums(r)); return m; };
        auto toVal = [](const std::vector<std::vector<double>> &m) { ValVec rows; for (auto &r : m) { ValVec row; for (double d : r) row.push_back(nova_num(d)); rows.push_back(nova_arr(row)); } return nova_arr(rows); };
        auto rect = [](const std::vector<std::vector<double>> &m) { for (auto &r : m) if (r.size() != m[0].size()) return false; return !m.empty(); };
        def(Mx, "identity", [toVal](ValVec a, auto) -> Val {
            int n = std::max(1, (int)num(a, 0, 1));
            std::vector<std::vector<double>> m(n, std::vector<double>(n, 0));
            for (int i = 0; i < n; i++) m[i][i] = 1;
            return toVal(m); });
        def(Mx, "zeros", [toVal](ValVec a, auto) -> Val { return toVal(std::vector<std::vector<double>>(std::max(1, (int)num(a, 0, 1)), std::vector<double>(std::max(1, (int)num(a, 1, num(a, 0, 1))), 0))); });
        def(Mx, "transpose", [mat, toVal, rect, fail](ValVec a, auto) -> Val {
            auto m = mat(a.empty() ? nullptr : a[0]);
            if (!rect(m)) fail("Std.Matrix.transpose: expected a rectangular matrix");
            std::vector<std::vector<double>> t(m[0].size(), std::vector<double>(m.size()));
            for (size_t i = 0; i < m.size(); i++) for (size_t j = 0; j < m[0].size(); j++) t[j][i] = m[i][j];
            return toVal(t); });
        def(Mx, "add", [mat, toVal, rect, fail](ValVec a, auto) -> Val {
            auto x = mat(a.size() > 0 ? a[0] : nullptr), y = mat(a.size() > 1 ? a[1] : nullptr);
            if (!rect(x) || !rect(y) || x.size() != y.size() || x[0].size() != y[0].size()) fail("Std.Matrix.add: matrices must have the same shape");
            for (size_t i = 0; i < x.size(); i++) for (size_t j = 0; j < x[0].size(); j++) x[i][j] += y[i][j];
            return toVal(x); });
        def(Mx, "scale", [mat, toVal](ValVec a, auto) -> Val { auto x = mat(a.empty() ? nullptr : a[0]); double k = num(a, 1, 1); for (auto &r : x) for (auto &d : r) d *= k; return toVal(x); });
        def(Mx, "mul", [mat, toVal, rect, fail](ValVec a, auto) -> Val {
            auto x = mat(a.size() > 0 ? a[0] : nullptr), y = mat(a.size() > 1 ? a[1] : nullptr);
            if (!rect(x) || !rect(y) || x[0].size() != y.size()) fail("Std.Matrix.mul: inner dimensions must match");
            std::vector<std::vector<double>> r(x.size(), std::vector<double>(y[0].size(), 0));
            for (size_t i = 0; i < x.size(); i++) for (size_t k = 0; k < y.size(); k++) for (size_t j = 0; j < y[0].size(); j++) r[i][j] += x[i][k] * y[k][j];
            return toVal(r); });
        // determinant / inverse via Gaussian elimination with partial pivoting
        auto gauss = [](std::vector<std::vector<double>> m, std::vector<std::vector<double>> *inv, double &det) -> bool {
            size_t n = m.size();
            if (inv) { inv->assign(n, std::vector<double>(n, 0)); for (size_t i = 0; i < n; i++) (*inv)[i][i] = 1; }
            det = 1;
            for (size_t col = 0; col < n; col++)
            {
                size_t piv = col;
                for (size_t r = col + 1; r < n; r++) if (std::fabs(m[r][col]) > std::fabs(m[piv][col])) piv = r;
                if (std::fabs(m[piv][col]) < 1e-12) { det = 0; return false; }
                if (piv != col) { std::swap(m[piv], m[col]); if (inv) std::swap((*inv)[piv], (*inv)[col]); det = -det; }
                det *= m[col][col];
                double p = m[col][col];
                for (size_t j = 0; j < n; j++) { m[col][j] /= p; if (inv) (*inv)[col][j] /= p; }
                for (size_t r = 0; r < n; r++)
                {
                    if (r == col) continue;
                    double f = m[r][col];
                    if (f == 0) continue;
                    for (size_t j = 0; j < n; j++) { m[r][j] -= f * m[col][j]; if (inv) (*inv)[r][j] -= f * (*inv)[col][j]; }
                }
            }
            return true;
        };
        def(Mx, "det", [mat, rect, gauss, fail](ValVec a, auto) -> Val {
            auto m = mat(a.empty() ? nullptr : a[0]);
            if (!rect(m) || m.size() != m[0].size()) fail("Std.Matrix.det: expected a square matrix");
            double d; gauss(m, nullptr, d); return nova_num(d); });
        def(Mx, "inverse", [mat, toVal, rect, gauss, fail](ValVec a, auto) -> Val {
            auto m = mat(a.empty() ? nullptr : a[0]);
            if (!rect(m) || m.size() != m[0].size()) fail("Std.Matrix.inverse: expected a square matrix");
            std::vector<std::vector<double>> inv; double d;
            if (!gauss(m, &inv, d)) return nova_null(); // singular
            return toVal(inv); });
        def(Mx, "solve", [mat, rect, gauss, nums, fail](ValVec a, auto) -> Val {
            // solve(A, b) -> x such that A x = b
            auto m = mat(a.size() > 0 ? a[0] : nullptr);
            auto b = nums(a.size() > 1 ? a[1] : nullptr);
            if (!rect(m) || m.size() != m[0].size() || b.size() != m.size()) fail("Std.Matrix.solve: A must be square and b must match its size");
            std::vector<std::vector<double>> inv; double d;
            if (!gauss(m, &inv, d)) return nova_null();
            ValVec x;
            for (size_t i = 0; i < b.size(); i++) { double t = 0; for (size_t j = 0; j < b.size(); j++) t += inv[i][j] * b[j]; x.push_back(nova_num(t)); }
            return nova_arr(x); });

        // ── Number ───────────────────────────────────────────────────────────
        Val N = ns(c, "Number");
        // format(n, {decimals, thousands:",", decimal:".", prefix, suffix})
        def(N, "format", [](ValVec a, auto) -> Val {
            double d = num(a, 0);
            Val o = a.size() > 1 ? a[1] : nullptr;
            int dec = (int)optNum(o, "decimals", -1);
            std::string ts = optStr(o, "thousands", ","), ds = optStr(o, "decimal", ".");
            if (std::isnan(d)) return nova_str("NaN");
            if (std::isinf(d)) return nova_str(d > 0 ? "Infinity" : "-Infinity");
            char buf[400];
            if (dec >= 0) snprintf(buf, sizeof buf, "%.*f", std::min(dec, 20), std::fabs(d));
            else snprintf(buf, sizeof buf, "%s", nova_num(std::fabs(d)).asString().c_str());
            std::string s = buf, ip = s, fp;
            size_t dot = s.find('.');
            if (dot != std::string::npos) { ip = s.substr(0, dot); fp = s.substr(dot + 1); }
            std::string r = commas(ip, ts) + (fp.empty() ? "" : ds + fp);
            return nova_str((d < 0 ? "-" : "") + optStr(o, "prefix") + r + optStr(o, "suffix")); });
        def(N, "toRoman", [fail](ValVec a, auto) -> Val {
            int n = (int)num(a, 0);
            if (n < 1 || n > 3999) fail("Std.Number.toRoman: expected 1-3999");
            static const std::pair<int, const char *> t[] = {{1000, "M"}, {900, "CM"}, {500, "D"}, {400, "CD"}, {100, "C"}, {90, "XC"}, {50, "L"}, {40, "XL"}, {10, "X"}, {9, "IX"}, {5, "V"}, {4, "IV"}, {1, "I"}};
            std::string r;
            for (auto &[v, s] : t) while (n >= v) { r += s; n -= v; }
            return nova_str(r); });
        def(N, "fromRoman", [](ValVec a, auto) -> Val {
            std::string s = str(a, 0);
            auto val = [](char c) { switch (toupper(c)) { case 'I': return 1; case 'V': return 5; case 'X': return 10; case 'L': return 50; case 'C': return 100; case 'D': return 500; case 'M': return 1000; } return 0; };
            int total = 0;
            for (size_t i = 0; i < s.size(); i++)
            {
                int v = val(s[i]);
                if (!v) return nova_null();
                total += (i + 1 < s.size() && val(s[i + 1]) > v) ? -v : v;
            }
            return nova_num(total); });
        def(N, "toWords", [fail](ValVec a, auto) -> Val {
            double d = num(a, 0);
            if (d != std::floor(d) || std::fabs(d) > 999999999999999.0) fail("Std.Number.toWords: expected an integer below 10^15");
            long long n = (long long)std::llabs((long long)d);
            if (n == 0) return nova_str("zero");
            static const char *ones[] = {"", "one", "two", "three", "four", "five", "six", "seven", "eight", "nine", "ten", "eleven", "twelve", "thirteen", "fourteen", "fifteen", "sixteen", "seventeen", "eighteen", "nineteen"};
            static const char *tens[] = {"", "", "twenty", "thirty", "forty", "fifty", "sixty", "seventy", "eighty", "ninety"};
            static const char *big[] = {"", " thousand", " million", " billion", " trillion"};
            std::function<std::string(int)> below1000 = [&](int x) -> std::string {
                std::string r;
                if (x >= 100) { r += std::string(ones[x / 100]) + " hundred"; x %= 100; if (x) r += " "; }
                if (x >= 20) { r += tens[x / 10]; if (x % 10) r += std::string("-") + ones[x % 10]; }
                else if (x > 0) r += ones[x];
                return r;
            };
            std::vector<std::string> parts;
            for (int i = 0; n > 0; i++, n /= 1000)
                if (n % 1000) parts.insert(parts.begin(), below1000((int)(n % 1000)) + big[i]);
            std::string r;
            for (size_t i = 0; i < parts.size(); i++) r += (i ? " " : "") + parts[i];
            return nova_str((d < 0 ? "minus " : "") + r); });
        def(N, "ordinal", [](ValVec a, auto) -> Val {
            long long n = (long long)num(a, 0);
            long long m100 = std::llabs(n) % 100, m10 = std::llabs(n) % 10;
            const char *suf = (m100 >= 11 && m100 <= 13) ? "th" : m10 == 1 ? "st" : m10 == 2 ? "nd" : m10 == 3 ? "rd" : "th";
            return nova_str(std::to_string(n) + suf); });
        def(N, "bytes", [](ValVec a, auto) -> Val {
            double b = num(a, 0);
            static const char *u[] = {"B", "KB", "MB", "GB", "TB", "PB"};
            int i = 0;
            while (std::fabs(b) >= 1024 && i < 5) { b /= 1024; i++; }
            char buf[64];
            if (i == 0) snprintf(buf, sizeof buf, "%.0f %s", b, u[i]);
            else snprintf(buf, sizeof buf, "%.*f %s", (int)num(a, 1, 1), b, u[i]);
            return nova_str(buf); });

        // ── Array statics ────────────────────────────────────────────────────
        Val A = ns(c, "Array");
        def(A, "range", [fail](ValVec a, auto) -> Val {
            double start = a.size() > 1 ? num(a, 0) : 0, end = a.size() > 1 ? num(a, 1) : num(a, 0), step = num(a, 2, start <= end ? 1 : -1);
            if (step == 0) fail("Std.Array.range: step cannot be 0");
            ValVec o;
            if ((end - start) / step > 10000000) fail("Std.Array.range: range too large");
            for (double v = start; step > 0 ? v < end : v > end; v += step) o.push_back(nova_num(v));
            return nova_arr(o); });
        def(A, "fill", [](ValVec a, auto) -> Val { ValVec o((size_t)std::max(0.0, num(a, 0)), a.size() > 1 ? a[1] : nova_null()); return nova_arr(o); });
        def(A, "generate", [exe](ValVec a, auto cs) -> Val {
            ValVec o;
            if (a.size() < 2 || !a[1].isFunction()) return nova_arr(o);
            for (int i = 0; i < (int)num(a, 0); i++) o.push_back(exe->callFunction(a[1], {nova_num(i)}, cs));
            return nova_arr(o); });

        // ── Reflect: class / object introspection ────────────────────────────
        Val R = ns(c, "Reflect");
        def(R, "getMethods", [](ValVec a, auto) -> Val {
            ValVec o;
            if (!a.empty() && a[0].isObject())
            {
                std::vector<std::string> ks;
                for (auto &k : a[0]->obj->keys()) { Val v = a[0]->obj->get(k); if (v && v.isFunction()) ks.push_back(k); }
                std::sort(ks.begin(), ks.end());
                for (auto &k : ks) o.push_back(nova_str(k));
            }
            return nova_arr(o); });
        def(R, "getFields", [](ValVec a, auto) -> Val {
            ValVec o;
            if (!a.empty() && a[0].isObject())
            {
                std::vector<std::string> ks;
                for (auto &k : a[0]->obj->keys()) { Val v = a[0]->obj->get(k); if (v && !v.isFunction() && k.compare(0, 2, "__") != 0) ks.push_back(k); }
                std::sort(ks.begin(), ks.end());
                for (auto &k : ks) o.push_back(nova_str(k));
            }
            return nova_arr(o); });
        def(R, "describe", [](ValVec a, auto) -> Val {
            Val d = nova_obj();
            if (a.empty()) return d;
            const Val &v = a[0];
            std::string kind = v.isNull() ? "null" : v.isBool() ? "bool" : v.isNumber() ? "number" : v.isString() ? "string" : v.isArray() ? "array" : v.isFunction() ? "function" : v.isObject() ? "object" : v.isClass() ? "class" : "other";
            put(d, "type", kind);
            if (v.isArray()) put(d, "length", (double)v->arr->inner.size());
            if (v.isString()) put(d, "length", (double)utf8::length(v->sval));
            if (v.isObject())
            {
                ValVec fields, methods;
                auto ks = v->obj->keys();
                std::sort(ks.begin(), ks.end());
                for (auto &k : ks) { Val m = v->obj->get(k); (m && m.isFunction() ? methods : fields).push_back(nova_str(k)); }
                put(d, "fields", nova_arr(fields));
                put(d, "methods", nova_arr(methods));
            }
            return d; });

        // ── Timers: debounce / throttle / retry ──────────────────────────────
        Val T = ns(c, "Timers");
        def(T, "throttle", [exe](ValVec a, auto) -> Val {
            Val fn = a.empty() ? nullptr : a[0];
            double ms = num(a, 1, 100);
            auto last = std::make_shared<double>(-1e18);
            return NovaValue::makeNative([exe, fn, ms, last](ValVec args, auto cs) -> Val {
                double now = (double)std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now().time_since_epoch()).count();
                if (now - *last < ms) return nova_null();
                *last = now;
                return fn && fn.isFunction() ? exe->callFunction(fn, args, cs) : nova_null(); }, "throttled"); });
        // retry(fn, {attempts:3, delay:0, backoff:1}) — runs fn until it stops throwing
        def(T, "retry", [exe, fail](ValVec a, auto cs) -> Val {
            if (a.empty() || !a[0].isFunction()) fail("Std.Timers.retry: expected a function");
            Val opts = a.size() > 1 ? a[1] : nullptr;
            int attempts = std::max(1, (int)optNum(opts, "attempts", 3));
            double delay = optNum(opts, "delay", 0), backoff = optNum(opts, "backoff", 1);
            for (int i = 1;; i++)
            {
                try { return exe->callFunction(a[0], {nova_num(i)}, cs); }
                catch (RuntimeError &)
                {
                    if (i >= attempts) throw;
                    if (delay > 0) std::this_thread::sleep_for(std::chrono::milliseconds((long long)delay));
                    delay *= backoff;
                }
                catch (ThrowSignal &)
                {
                    if (i >= attempts) throw;
                    if (delay > 0) std::this_thread::sleep_for(std::chrono::milliseconds((long long)delay));
                    delay *= backoff;
                }
            } });
    }
} // namespace novac
