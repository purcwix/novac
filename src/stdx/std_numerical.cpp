// Std.Numerical — exact numbers with expression tracking, ranges, solution sets, number groups, equation solving.
//   Value(x)            exact value (rationals as BigInt fractions, radicals, pi/e/phi/i ...); any Value inside an
//                       expression makes the whole expression a tracked Value: 2 * Value(1/3) -> 2/3
//   Stringify(v, mode)  "unicode" (√ π x²) | "ascii" (7-bit) | "latex" | "decimal" | "bytes" | "bytecode"
//   Range([a,b]) / InfRange, GroupOf(n) / Groups.{N,Z,D,Q,R,C,...}, Solve(...) and `let x for 2*x = 18`
#include "numerical_bind.h"
#include <cstring>

namespace novac::nb
{
    StdCtx *g_ctx = nullptr;
    static thread_local Payload *g_cur = nullptr;

    std::map<std::string, MEntry> &methods(const std::string &type)
    {
        static std::map<std::string, std::map<std::string, MEntry>> m;
        return m[type];
    }

    std::map<std::string, std::shared_ptr<ValMap>> &overloadTablesRef()
    {
        static std::map<std::string, std::shared_ptr<ValMap>> t;
        return t;
    }
    static std::map<std::string, std::shared_ptr<ValMap>> &overloadTables() { return overloadTablesRef(); }

    Val mkObj(std::shared_ptr<Payload> p)
    {
        Val o = NovaValue::makeObject();
        auto raw = p;
        o->obj->set("__p", NovaValue::makeNative([raw](ValVec, auto) -> Val
                                                 { g_cur = raw.get(); return nova_null(); }, "__p"));
        auto it = overloadTables().find(p->type);
        if (it != overloadTables().end())
            o->overloads = it->second;
        return o;
    }
    Payload *payloadOf(const Val &v, const char *type)
    {
        if (!v || v->kind != VK::Object || !v->obj) return nullptr;
        Val f = v->obj->get("__p");
        if (!f || !f.isFunction() || !f->fn || !f->fn->native) return nullptr;
        g_cur = nullptr;
        f->fn->native({}, nullptr);
        if (g_cur && type && g_cur->type != type) return nullptr;
        return g_cur;
    }
    std::shared_ptr<Payload> payloadShared(const Val &v)
    {
        Payload *p = payloadOf(v);
        if (!p) return nullptr;
        // payloads are small immutable records: copy
        if (p->type == "Value") return std::make_shared<VP>(*static_cast<VP *>(p));
        if (p->type == "Set") return std::make_shared<SetP>(*static_cast<SetP *>(p));
        if (p->type == "Range") return std::make_shared<RangeP>(*static_cast<RangeP *>(p));
        if (p->type == "Matrix") return std::make_shared<MatP>(*static_cast<MatP *>(p));
        if (p->type == "Group") return std::make_shared<GroupP>(*static_cast<GroupP *>(p));
        return nullptr;
    }

    Val V(const E &e)
    {
        auto p = std::make_shared<VP>();
        p->type = "Value";
        p->e = e;
        return mkObj(p);
    }
    bool isValue(const Val &v) { return payloadOf(v, "Value") != nullptr; }
    bool tryE(const Val &v, E &out)
    {
        if (!v) return false;
        if (Payload *p = payloadOf(v, "Value")) { out = static_cast<VP *>(p)->e; return true; }
        if (v.isBigInt()) { out = mkRat(Rat(BI(v->bigint->toString()))); return true; }
        if (v.isNumber())
        {
            double d = v.asNumber();
            if (std::isnan(d)) return false;
            if (std::isinf(d)) { out = d > 0 ? mkConst("inf") : negE(mkConst("inf")); return true; }
            if (d == M_PI) out = mkConst("pi");
            else if (d == M_E) out = mkConst("e");
            else out = mkRat(ratFromDouble(d));
            return true;
        }
        if (v.isString())
        {
            out = parseExpr(v.asString());
            return true;
        }
        return false;
    }
    E toE(const Val &v)
    {
        E e;
        if (!tryE(v, e)) throw std::runtime_error("expected a number or Std.Numerical.Value");
        return e;
    }
    std::vector<E> eList(const Val &arr)
    {
        std::vector<E> r;
        if (!arr || !arr.isArray()) throw std::runtime_error("expected an array");
        for (auto &x : arr->arr->inner) r.push_back(toE(x));
        return r;
    }
    BI toBI(const Val &v)
    {
        E e;
        if (v.isBigInt()) return *v->bigint;
        if (!tryE(v, e) || e->k != K::Rat || !e->r.isInt()) throw std::runtime_error("expected an integer");
        return e->r.n;
    }
    Val outBI(const BI &b)
    {
        uint64_t u;
        if (biToU64(b.abs(), u) && u < (1ULL << 53)) return nova_num(b.negative ? -(double)u : (double)u);
        return NovaValue::makeBigInt(b);
    }

    static std::string render(const E &e, const std::string &mode, int digits = 15)
    {
        if (mode == "ascii" || mode == "ascii-bytes") return toStr(e, Fmt::Ascii);
        if (mode == "latex" || mode == "tex") return toStr(e, Fmt::Latex);
        if (mode == "decimal")
        {
            if (e->k == K::Rat) return decimalStr(e->r, std::max(digits, 1));
            double d = evalD(e);
            if (!std::isnan(d)) { char b[64]; snprintf(b, sizeof b, "%.*g", digits, d); return b; }
            Cx c = evalC(e, {});
            if (!std::isnan(c.real())) { char b[96]; snprintf(b, sizeof b, "%.*g%+.*gi", digits, c.real(), digits, c.imag()); return b; }
            return toStr(e, Fmt::Uni);
        }
        return toStr(e, Fmt::Uni);
    }
    static Val strBytes(const std::string &s)
    {
        ValVec v;
        for (unsigned char c : s) v.push_back(nova_num(c));
        return nova_arr(v);
    }
    static Val stringifyAny(const E &e, const Val &opt)
    {
        std::string mode = "unicode";
        int digits = 15;
        if (opt && opt.isString()) mode = opt.asString();
        else if (opt && opt.isObject())
        {
            mode = sx::optStr(opt, "mode", mode);
            digits = (int)sx::optNum(opt, "digits", digits);
        }
        if (mode == "bytes" || mode == "utf8") return strBytes(toStr(e, Fmt::Uni));
        if (mode == "ascii-bytes") return strBytes(toStr(e, Fmt::Ascii));
        if (mode == "bytecode" || mode == "bc") { std::string o; encode(e, o); return strBytes(o); }
        return nova_str(render(e, mode, digits));
    }

    static Val treeOf(const E &e)
    {
        Val o = NovaValue::makeObject();
        o->obj->set("op", nova_str(opName(e)));
        o->obj->set("text", nova_str(toStr(e, Fmt::Uni)));
        if (e->k == K::Rat) o->obj->set("value", nova_str(e->r.str()));
        if (e->k == K::Const || e->k == K::Sym || e->k == K::Fn) o->obj->set("name", nova_str(e->name));
        if (!e->a.empty())
        {
            ValVec a;
            for (auto &c : e->a) a.push_back(treeOf(c));
            o->obj->set("args", nova_arr(a));
        }
        return o;
    }

    // ── groups ──────────────────────────────────────────────────────────────
    static bool isDecimalRat(const Rat &r)
    {
        BI d = r.d;
        auto strip = [&](int p)
        {
            BI bp = bi(p);
            while (true)
            {
                BI q = d / bp;
                if (q * bp == d && !(d == bi(1))) d = q; else break;
            }
        };
        strip(2);
        strip(5);
        return d == bi(1);
    }
    bool isPrimeU(uint64_t n)
    {
        if (n < 2) return false;
        for (uint64_t p : {2ULL, 3ULL, 5ULL, 7ULL, 11ULL, 13ULL, 17ULL, 19ULL, 23ULL, 29ULL, 31ULL, 37ULL})
        {
            if (n % p == 0) return n == p;
        }
        uint64_t d = n - 1;
        int r = 0;
        while ((d & 1) == 0) { d >>= 1; r++; }
        auto mulmod = [](uint64_t a, uint64_t b, uint64_t m) { return (uint64_t)((unsigned __int128)a * b % m); };
        auto powmod = [&](uint64_t b, uint64_t e, uint64_t m)
        {
            uint64_t r = 1;
            b %= m;
            while (e) { if (e & 1) r = mulmod(r, b, m); b = mulmod(b, b, m); e >>= 1; }
            return r;
        };
        for (uint64_t a : {2ULL, 3ULL, 5ULL, 7ULL, 11ULL, 13ULL, 17ULL, 19ULL, 23ULL, 29ULL, 31ULL, 37ULL})
        {
            uint64_t x = powmod(a, d, n);
            if (x == 1 || x == n - 1) continue;
            bool comp = true;
            for (int i = 1; i < r; i++)
            {
                x = mulmod(x, x, n);
                if (x == n - 1) { comp = false; break; }
            }
            if (comp) return false;
        }
        return true;
    }
    bool inGroup(const std::string &g, const E &e)
    {
        if (hasSym(e)) return false;
        Cx c = evalC(e, {});
        bool numeric = !std::isnan(c.real());
        auto [re, im] = reim(e);
        bool real = numeric && isRatV(im, 0) && !hasConst(re, "i");
        if (g == "C") return numeric;
        if (g == "R") return real && !hasConst(e, "inf");
        if (e->k != K::Rat)
        {
            if (g == "I") return real && !hasConst(e, "inf") && !hasConst(e, "~");
            return false;
        }
        const Rat &r = e->r;
        if (g == "Q") return true;
        if (g == "D") return isDecimalRat(r);
        if (g == "Z") return r.isInt();
        if (g == "N") return r.isInt() && r.sign() >= 0;
        uint64_t u;
        if (g == "Prime") return r.isInt() && biToU64(r.n, u) && isPrimeU(u);
        if (g == "Even") return r.isInt() && (r.n.abs() % bi(2)).isZero();
        if (g == "Odd") return r.isInt() && !(r.n.abs() % bi(2)).isZero();
        if (g == "Square")
        {
            if (!r.isInt() || r.sign() < 0) return false;
            BI o, rem;
            rootSplit(r.n, 2, o, rem);
            return rem == bi(1);
        }
        return false;
    }
    static std::map<std::string, Val> &groupTable()
    {
        static std::map<std::string, Val> t;
        return t;
    }
    Val groupVal(const std::string &name)
    {
        auto &t = groupTable();
        auto it = t.find(name);
        if (it != t.end()) return it->second;
        static const std::map<std::string, std::pair<const char *, const char *>> info = {
            {"N", {"ℕ", "natural numbers 0, 1, 2, ..."}},
            {"Z", {"ℤ", "integers"}},
            {"D", {"𝔻", "decimal numbers (finite decimal fractions like 10.82)"}},
            {"Q", {"ℚ", "rational numbers"}},
            {"R", {"ℝ", "real numbers"}},
            {"C", {"ℂ", "complex numbers"}},
            {"I", {"𝕀", "irrational numbers"}},
            {"Prime", {"ℙ", "prime numbers"}},
            {"Even", {"2ℤ", "even integers"}},
            {"Odd", {"2ℤ+1", "odd integers"}},
            {"Square", {"□", "perfect squares"}}};
        auto g = std::make_shared<GroupP>();
        g->type = "Group";
        g->name = name;
        auto f = info.find(name);
        g->symbol = f != info.end() ? f->second.first : name;
        g->desc = f != info.end() ? f->second.second : name;
        Val v = mkObj(g);
        t[name] = v;
        return v;
    }

    // ── sets and ranges ─────────────────────────────────────────────────────
    Val setOf(std::vector<E> roots, bool all, bool exact)
    {
        auto p = std::make_shared<SetP>();
        p->type = "Set";
        sortRoots(roots);
        p->v = roots;
        p->all = all;
        p->exact = exact;
        return mkObj(p);
    }
    Val rangeOf(const E &lo, const E &hi, bool loOpen, bool hiOpen)
    {
        auto p = std::make_shared<RangeP>();
        p->type = "Range";
        p->lo = lo;
        p->hi = hi;
        p->loOpen = loOpen;
        p->hiOpen = hiOpen;
        return mkObj(p);
    }
    static double bound(const E &e) { Cx c = evalC(e, {}); return c.real(); }
    static std::string rangeStr(const RangeP &r)
    {
        return std::string(r.loOpen ? "(" : "[") + toStr(r.lo) + ", " + toStr(r.hi) + (r.hiOpen ? ")" : "]");
    }
    static std::string setStr(const SetP &s)
    {
        if (s.all) return "ℝ";
        std::string o = "{";
        for (size_t i = 0; i < s.v.size(); i++) o += (i ? ", " : "") + toStr(s.v[i]);
        return o + "}";
    }

    // ── solving ─────────────────────────────────────────────────────────────
    static Val solveResult(const SolveResult &r, bool forceSet)
    {
        if (!forceSet && !r.all && r.roots.size() == 1) return V(r.roots[0]);
        return setOf(r.roots, r.all, r.exact);
    }
    static SolveResult solveExpr(const E &expr, std::string var)
    {
        std::set<std::string> syms;
        collectSyms(expr, syms);
        if (var.empty())
        {
            if (syms.size() == 1) var = *syms.begin();
            else if (syms.empty()) var = "x";
            else throw std::runtime_error("Solve: more than one symbol, say which one to solve for");
        }
        Poly p;
        E ex = expand(expr);
        if (toPoly(ex, var, p))
        {
            if (p.empty()) { SolveResult r; r.all = true; return r; }
            if (p.size() == 1) return SolveResult{}; // nonzero constant: no solution
            return solvePoly(p);
        }
        std::set<std::string> others = syms;
        others.erase(var);
        if (!others.empty()) throw std::runtime_error("Solve: cannot solve this symbolic equation exactly");
        SolveResult r;
        r.exact = false;
        auto f = [&](double x) { Env env; env[var] = x; Cx c = evalC(expr, env); return std::fabs(c.imag()) > 1e-9 ? NAN : c.real(); };
        for (double x : numericRoots(f, -100, 100)) r.roots.push_back(snapDouble(x));
        return r;
    }
    static Val solveDispatch(ValVec &a, std::shared_ptr<Scope> cs, bool forceSet)
    {
        if (a.empty()) throw std::runtime_error("Solve(equation, variable?)");
        Val target = a[0];
        std::string var;
        Val opts;
        for (size_t i = 1; i < a.size(); i++)
        {
            if (a[i] && a[i].isString()) var = a[i].asString();
            else if (a[i] && a[i].isObject()) opts = a[i];
        }
        if (opts && sx::optBool(opts, "set", false)) forceSet = true;
        E expr;
        if (target.isFunction())
        {
            std::string nm = var.empty() ? "x" : var;
            bool have = false;
            try
            {
                Val r = g_ctx->exe->callFunction(target, {V(mkSym(nm))}, cs);
                if (isValue(r)) { expr = toE(r); have = true; }
            }
            catch (...) {}
            if (have) return solveResult(solveExpr(expr, nm), forceSet);
            double lo = sx::optNum(opts, "min", -100), hi = sx::optNum(opts, "max", 100);
            auto f = [&](double x) -> double
            {
                Val r = g_ctx->exe->callFunction(target, {nova_num(x)}, cs);
                if (isValue(r)) return evalD(toE(r));
                return r.asNumber();
            };
            SolveResult r;
            r.exact = false;
            for (double x : numericRoots(f, lo, hi)) r.roots.push_back(snapDouble(x));
            return solveResult(r, forceSet);
        }
        if (target.isString())
        {
            std::string s = target.asString();
            size_t eq = std::string::npos;
            for (size_t i = 0; i < s.size(); i++)
                if (s[i] == '=' && (i + 1 >= s.size() || s[i + 1] != '=') && (i == 0 || (s[i - 1] != '=' && s[i - 1] != '<' && s[i - 1] != '>' && s[i - 1] != '!')))
                { eq = i; break; }
            if (eq == std::string::npos) expr = parseExpr(s);
            else expr = sub(parseExpr(s.substr(0, eq)), parseExpr(s.substr(eq + 1)));
        }
        else expr = toE(target);
        return solveResult(solveExpr(expr, var), forceSet);
    }

    static Val solveSystem(ValVec &a)
    {
        if (a.empty() || !a[0].isArray()) throw std::runtime_error("SolveSystem(equations[], variables?)");
        std::vector<E> eqs;
        for (auto &x : a[0]->arr->inner)
        {
            if (x.isString())
            {
                std::string s = x.asString();
                size_t eq = s.find('=');
                eqs.push_back(eq == std::string::npos ? parseExpr(s) : sub(parseExpr(s.substr(0, eq)), parseExpr(s.substr(eq + 1))));
            }
            else eqs.push_back(toE(x));
        }
        std::vector<std::string> vars;
        if (a.size() > 1 && a[1].isArray())
            for (auto &x : a[1]->arr->inner) vars.push_back(x.asString());
        else
        {
            std::set<std::string> s;
            for (auto &e : eqs) collectSyms(e, s);
            vars.assign(s.begin(), s.end());
        }
        size_t n = vars.size(), m = eqs.size();
        std::vector<std::vector<E>> M(m, std::vector<E>(n + 1));
        std::map<std::string, E> zero;
        for (auto &v : vars) zero[v] = num(0);
        for (size_t i = 0; i < m; i++)
        {
            for (size_t j = 0; j < n; j++)
            {
                E d = expand(deriv(eqs[i], vars[j]));
                for (auto &v : vars) if (hasSym(d, v)) throw std::runtime_error("SolveSystem: only linear systems are supported");
                M[i][j] = d;
            }
            M[i][n] = negE(subs(expand(eqs[i]), zero));
        }
        size_t row = 0;
        std::vector<int> pivotCol(n, -1);
        for (size_t col = 0; col < n && row < m; col++)
        {
            size_t piv = row;
            while (piv < m && isRatV(M[piv][col], 0)) piv++;
            if (piv == m) continue;
            std::swap(M[piv], M[row]);
            E pv = M[row][col];
            for (size_t j = col; j <= n; j++) M[row][j] = divide(M[row][j], pv);
            for (size_t i = 0; i < m; i++)
                if (i != row && !isRatV(M[i][col], 0))
                {
                    E f = M[i][col];
                    for (size_t j = col; j <= n; j++) M[i][j] = sub(M[i][j], mul(f, M[row][j]));
                }
            pivotCol[col] = (int)row;
            row++;
        }
        for (size_t i = row; i < m; i++)
            if (!isRatV(M[i][n], 0)) throw std::runtime_error("SolveSystem: the system has no solution");
        Val out = NovaValue::makeObject();
        for (size_t j = 0; j < n; j++)
        {
            if (pivotCol[j] < 0) throw std::runtime_error("SolveSystem: underdetermined — '" + vars[j] + "' is free");
            out->obj->set(vars[j], V(M[pivotCol[j]][n]));
        }
        return out;
    }

    // ── value methods ───────────────────────────────────────────────────────
    template <class P, class F>
    static void def(const char *type, const char *name, bool prop, F f)
    {
        methods(type)[name] = MEntry{[f](const std::shared_ptr<Payload> &pp, ValVec &a, std::shared_ptr<Scope> cs) -> Val
                                     { return guard([&]() -> Val { return f(static_cast<P &>(*pp), a, cs); }); },
                                     prop};
    }
    static Val arrOf(const std::vector<E> &v)
    {
        ValVec o;
        for (auto &e : v) o.push_back(V(e));
        return nova_arr(o);
    }
    static E argE(ValVec &a, size_t i, const char *what = "argument") { if (i >= a.size()) throw std::runtime_error(std::string("missing ") + what); return toE(a[i]); }
    static std::map<std::string, E> subsMap(ValVec &a)
    {
        std::map<std::string, E> m;
        if (a.size() >= 2 && a[0].isString()) { m[a[0].asString()] = toE(a[1]); return m; }
        if (!a.empty() && a[0].isObject() && !isValue(a[0]))
            for (auto &kv : a[0]->obj->inner) m[kv.first] = toE(kv.second);
        return m;
    }
    static E integrate(const E &e, const std::string &v);
    static E integrateTerm(const E &t, const std::string &v)
    {
        if (!hasSym(t, v)) return mkMul({t, mkSym(v)});
        if (t->k == K::Sym) return mkMul({mkRat(Rat(bi(1), bi(2))), mkPow(t, num(2))});
        if (t->k == K::Add) return integrate(t, v);
        if (t->k == K::Mul)
        {
            std::vector<E> free, dep;
            for (auto &c : t->a) (hasSym(c, v) ? dep : free).push_back(c);
            if (dep.size() == 1)
            {
                E r = integrateTerm(dep[0], v);
                free.push_back(r);
                return mkMul(free);
            }
            Poly p;
            if (toPoly(expand(t), v, p))
            {
                std::vector<E> terms;
                for (size_t i = 0; i < p.size(); i++)
                    terms.push_back(mkMul({p[i], mkPow(mkSym(v), num((int64_t)i + 1)), mkRat(Rat(bi(1), bi((int64_t)i + 1)))}));
                return mkAdd(terms);
            }
            throw std::runtime_error("cannot integrate " + toStr(t));
        }
        if (t->k == K::Pow)
        {
            const E &b = t->a[0], &x = t->a[1];
            if (b->k == K::Sym && b->name == v && !hasSym(x, v))
            {
                if (isRatV(x, -1)) return mkFn("ln", mkFn("abs", b));
                E n1 = add(x, num(1));
                return divide(mkPow(b, n1), n1);
            }
            if (isConstN(b, "e"))
            {
                Poly p;
                if (toPoly(x, v, p) && p.size() == 2) return divide(t, p[1]);
            }
            Poly p;
            if (toPoly(b, v, p) && p.size() == 2 && !hasSym(x, v))
            {
                if (isRatV(x, -1)) return divide(mkFn("ln", mkFn("abs", b)), p[1]);
                E n1 = add(x, num(1));
                return divide(mkPow(b, n1), mul(n1, p[1]));
            }
            throw std::runtime_error("cannot integrate " + toStr(t));
        }
        if (t->k == K::Fn)
        {
            Poly p;
            if (!toPoly(t->a[0], v, p) || p.size() != 2) throw std::runtime_error("cannot integrate " + toStr(t));
            E a = p[1], u = t->a[0], F;
            const std::string &n = t->name;
            if (n == "sin") F = negE(mkFn("cos", u));
            else if (n == "cos") F = mkFn("sin", u);
            else if (n == "sinh") F = mkFn("cosh", u);
            else if (n == "cosh") F = mkFn("sinh", u);
            else if (n == "tan") F = negE(mkFn("ln", mkFn("abs", mkFn("cos", u))));
            else if (n == "ln") F = sub(mul(u, mkFn("ln", u)), u);
            else throw std::runtime_error("cannot integrate " + toStr(t));
            return divide(F, a);
        }
        throw std::runtime_error("cannot integrate " + toStr(t));
    }
    static E integrate(const E &e, const std::string &v)
    {
        if (e->k == K::Add)
        {
            std::vector<E> t;
            for (auto &c : e->a) t.push_back(integrateTerm(c, v));
            return mkAdd(t);
        }
        return integrateTerm(e, v);
    }
    static std::string soleVar(const E &e, ValVec &a, size_t i)
    {
        if (i < a.size() && a[i].isString()) return a[i].asString();
        std::set<std::string> s;
        collectSyms(e, s);
        return s.size() == 1 ? *s.begin() : "x";
    }

    static void defineValueMethods()
    {
        using P = VP;
        auto un = [](const char *name, const char *fn)
        {
            std::string f = fn;
            def<P>("Value", name, false, [f](P &v, ValVec &, auto) { return V(mkFn(f, v.e)); });
        };
        for (auto n : {"sin", "cos", "tan", "asin", "acos", "atan", "sinh", "cosh", "tanh", "ln", "exp", "abs", "floor", "ceil", "round", "sqrt", "cbrt"})
            un(n, n);
        def<P>("Value", "toString", false, [](P &v, ValVec &a, auto) { return a.empty() ? nova_str(toStr(v.e)) : stringifyAny(v.e, a[0]); });
        def<P>("Value", "stringify", false, [](P &v, ValVec &a, auto) { return stringifyAny(v.e, a.empty() ? Val() : a[0]); });
        def<P>("Value", "unicode", false, [](P &v, ValVec &, auto) { return nova_str(toStr(v.e, Fmt::Uni)); });
        def<P>("Value", "ascii", false, [](P &v, ValVec &, auto) { return nova_str(toStr(v.e, Fmt::Ascii)); });
        def<P>("Value", "latex", false, [](P &v, ValVec &, auto) { return nova_str(toStr(v.e, Fmt::Latex)); });
        def<P>("Value", "bytes", false, [](P &v, ValVec &a, auto) { return stringifyAny(v.e, nova_str(!a.empty() && a[0].isString() && a[0].asString() == "ascii" ? "ascii-bytes" : "bytes")); });
        def<P>("Value", "encode", false, [](P &v, ValVec &, auto) { return stringifyAny(v.e, nova_str("bytecode")); });
        def<P>("Value", "decimal", false, [](P &v, ValVec &a, auto) { return nova_str(render(v.e, "decimal", a.empty() ? 30 : (int)a[0].asNumber())); });
        def<P>("Value", "fixed", false, [](P &v, ValVec &a, auto) { char b[400]; double d = evalD(v.e); snprintf(b, sizeof b, "%.*f", a.empty() ? 2 : (int)a[0].asNumber(), d); return nova_str(b); });
        def<P>("Value", "toNumber", false, [](P &v, ValVec &, auto) { return nova_num(evalD(v.e)); });
        def<P>("Value", "number", true, [](P &v, ValVec &, auto) { return nova_num(evalD(v.e)); });
        def<P>("Value", "valueOf", false, [](P &v, ValVec &, auto) { return nova_num(evalD(v.e)); });
        def<P>("Value", "type", true, [](P &, ValVec &, auto) { return nova_str("Std.Numerical.Value"); });
        def<P>("Value", "op", true, [](P &v, ValVec &, auto) { return nova_str(opName(v.e)); });
        def<P>("Value", "args", true, [](P &v, ValVec &, auto) { return arrOf(v.e->a); });
        def<P>("Value", "tree", false, [](P &v, ValVec &, auto) { return treeOf(v.e); });
        def<P>("Value", "variables", false, [](P &v, ValVec &, auto) { std::set<std::string> s; collectSyms(v.e, s); ValVec o; for (auto &x : s) o.push_back(nova_str(x)); return nova_arr(o); });
        def<P>("Value", "isNumber", true, [](P &v, ValVec &, auto) { return nova_bool(!hasSym(v.e)); });
        def<P>("Value", "isExact", true, [](P &v, ValVec &, auto) { std::function<bool(const E &)> ap = [&](const E &e) { if (e->k == K::Const && e->name[0] == '~') return true; for (auto &c : e->a) if (ap(c)) return true; return false; }; return nova_bool(!ap(v.e)); });
        def<P>("Value", "isRational", true, [](P &v, ValVec &, auto) { return nova_bool(v.e->k == K::Rat); });
        def<P>("Value", "isInteger", true, [](P &v, ValVec &, auto) { return nova_bool(v.e->k == K::Rat && v.e->r.isInt()); });
        def<P>("Value", "isReal", true, [](P &v, ValVec &, auto) { return nova_bool(!hasConst(v.e, "i") || isRatV(reim(v.e).second, 0)); });
        def<P>("Value", "isComplex", true, [](P &v, ValVec &, auto) { return nova_bool(hasConst(v.e, "i") && !isRatV(reim(v.e).second, 0)); });
        def<P>("Value", "isZero", true, [](P &v, ValVec &, auto) { return nova_bool(isRatV(v.e, 0)); });
        def<P>("Value", "isNegative", true, [](P &v, ValVec &, auto) { double d = evalD(v.e); return nova_bool(d < 0); });
        def<P>("Value", "isPrime", true, [](P &v, ValVec &, auto) { return nova_bool(inGroup("Prime", v.e)); });
        def<P>("Value", "group", true, [](P &v, ValVec &, auto) -> Val { if (hasSym(v.e)) return nova_null(); for (auto g : {"N", "Z", "D", "Q", "R", "C"}) if (inGroup(g, v.e)) return groupVal(g); return nova_null(); });
        def<P>("Value", "groups", true, [](P &v, ValVec &, auto) { ValVec o; for (auto g : {"N", "Z", "D", "Q", "R", "C", "I", "Prime", "Even", "Odd", "Square"}) if (inGroup(g, v.e)) o.push_back(groupVal(g)); return nova_arr(o); });
        def<P>("Value", "numerator", true, [](P &v, ValVec &, auto) { return V(v.e->k == K::Rat ? mkRat(Rat(v.e->r.n)) : v.e); });
        def<P>("Value", "denominator", true, [](P &v, ValVec &, auto) { return V(v.e->k == K::Rat ? mkRat(Rat(v.e->r.d)) : num(1)); });
        def<P>("Value", "real", true, [](P &v, ValVec &, auto) { return V(reim(v.e).first); });
        def<P>("Value", "imag", true, [](P &v, ValVec &, auto) { return V(reim(v.e).second); });
        def<P>("Value", "conj", false, [](P &v, ValVec &, auto) { auto p = reim(v.e); return V(sub(p.first, mul(p.second, mkConst("i")))); });
        def<P>("Value", "modulus", false, [](P &v, ValVec &, auto) { auto p = reim(v.e); return V(sqrtE(add(mul(p.first, p.first), mul(p.second, p.second)))); });
        def<P>("Value", "arg", false, [](P &v, ValVec &, auto) { Cx c = evalC(v.e, {}); return nova_num(std::arg(c)); });
        def<P>("Value", "add", false, [](P &v, ValVec &a, auto) { return V(add(v.e, argE(a, 0))); });
        def<P>("Value", "sub", false, [](P &v, ValVec &a, auto) { return V(sub(v.e, argE(a, 0))); });
        def<P>("Value", "mul", false, [](P &v, ValVec &a, auto) { return V(mul(v.e, argE(a, 0))); });
        def<P>("Value", "div", false, [](P &v, ValVec &a, auto) { return V(divide(v.e, argE(a, 0))); });
        def<P>("Value", "pow", false, [](P &v, ValVec &a, auto) { return V(mkPow(v.e, argE(a, 0))); });
        def<P>("Value", "neg", false, [](P &v, ValVec &, auto) { return V(negE(v.e)); });
        def<P>("Value", "inverse", false, [](P &v, ValVec &, auto) { return V(mkPow(v.e, num(-1))); });
        def<P>("Value", "square", false, [](P &v, ValVec &, auto) { return V(mkPow(v.e, num(2))); });
        def<P>("Value", "cube", false, [](P &v, ValVec &, auto) { return V(mkPow(v.e, num(3))); });
        def<P>("Value", "root", false, [](P &v, ValVec &a, auto) { return V(mkPow(v.e, divide(num(1), argE(a, 0)))); });
        def<P>("Value", "log", false, [](P &v, ValVec &a, auto) { return V(a.empty() ? mkFn("ln", v.e) : divide(mkFn("ln", v.e), mkFn("ln", argE(a, 0)))); });
        def<P>("Value", "rationalize", false, [](P &v, ValVec &, auto)
               {
            std::function<E(const E &)> rz = [&](const E &x) -> E
            {
                if (x->k == K::Pow && x->a[0]->k == K::Rat && x->a[1]->k == K::Rat && x->a[1]->r.n == bi(1) && x->a[1]->r.d == bi(2) && !x->a[0]->r.isInt())
                {
                    const Rat &r = x->a[0]->r;
                    return mkMul({mkRat(Rat(bi(1)) / Rat(r.d)), sqrtE(mkRat(r.n * r.d))});
                }
                if (x->a.empty()) return x;
                std::vector<E> a;
                for (auto &c : x->a) a.push_back(rz(c));
                return rebuild(x, a);
            };
            return V(rz(v.e)); });
        def<P>("Value", "simplify", false, [](P &v, ValVec &, auto) { return V(v.e); });
        def<P>("Value", "expand", false, [](P &v, ValVec &, auto) { return V(expand(v.e)); });
        def<P>("Value", "factor", false, [](P &v, ValVec &a, auto)
               {
            std::string var = soleVar(v.e, a, 0);
            Poly p;
            if (!toPoly(expand(v.e), var, p) || p.size() < 2) return V(v.e);
            auto r = solvePoly(p);
            if (!r.exact || r.all) return V(v.e);
            std::vector<E> fs;
            E lead = p.back();
            Poly cur = p;
            for (auto &root : r.roots)
            {
                if (hasConst(root, "i")) return V(v.e);
                E factor = sub(mkSym(var), root);
                while (cur.size() > 1)
                {
                    E val = expand(polyEval(cur, root));
                    if (!isRatV(val, 0)) break;
                    Poly q(cur.size() - 1);
                    E carry = num(0);
                    for (size_t i = cur.size(); i-- > 1;) { carry = add(mul(carry, root), cur[i]); q[i - 1] = carry; }
                    cur = q;
                    fs.push_back(factor);
                }
            }
            if (cur.size() > 1) fs.push_back(polyEval(cur, mkSym(var)));
            else if (!cur.empty()) lead = cur[0];
            fs.push_back(lead);
            return V(mkMul(fs)); });
        def<P>("Value", "subs", false, [](P &v, ValVec &a, auto) { return V(subs(v.e, subsMap(a))); });
        def<P>("Value", "eval", false, [](P &v, ValVec &a, auto) { return V(subs(v.e, subsMap(a))); });
        def<P>("Value", "at", false, [](P &v, ValVec &a, auto) { std::map<std::string, E> m; std::string var = soleVar(v.e, a, 99); m[var] = argE(a, 0); return V(subs(v.e, m)); });
        def<P>("Value", "derivative", false, [](P &v, ValVec &a, auto)
               {
            std::string var = soleVar(v.e, a, 0);
            int n = a.size() > 1 ? (int)a[1].asNumber() : 1;
            E r = v.e;
            for (int i = 0; i < n; i++) r = deriv(r, var);
            return V(r); });
        def<P>("Value", "integrate", false, [](P &v, ValVec &a, auto)
               {
            std::string var = soleVar(v.e, a, 0);
            E F = integrate(expand(v.e), var);
            size_t k = (a.size() && a[0].isString()) ? 1 : 0;
            if (a.size() >= k + 2)
            {
                std::map<std::string, E> hi, lo;
                hi[var] = toE(a[k + 1]);
                lo[var] = toE(a[k]);
                return V(sub(subs(F, hi), subs(F, lo)));
            }
            return V(F); });
        def<P>("Value", "taylor", false, [](P &v, ValVec &a, auto)
               {
            std::string var = soleVar(v.e, a, 0);
            E about = a.size() > 1 ? toE(a[1]) : num(0);
            int n = a.size() > 2 ? (int)a[2].asNumber() : 5;
            std::vector<E> terms;
            E d = v.e;
            Rat fact(1);
            std::map<std::string, E> at;
            at[var] = about;
            for (int k = 0; k <= n; k++)
            {
                if (k > 0) { d = deriv(d, var); fact = fact * Rat(k); }
                E c = divide(subs(d, at), mkRat(fact));
                terms.push_back(mkMul({c, mkPow(sub(mkSym(var), about), num(k))}));
            }
            return V(mkAdd(terms)); });
        def<P>("Value", "coefficients", false, [](P &v, ValVec &a, auto)
               {
            std::string var = soleVar(v.e, a, 0);
            Poly p;
            if (!toPoly(expand(v.e), var, p)) throw std::runtime_error("not a polynomial in " + var);
            ValVec o;
            for (auto &c : p) o.push_back(V(c));
            if (o.empty()) o.push_back(V(num(0)));
            return nova_arr(o); });
        def<P>("Value", "degree", false, [](P &v, ValVec &a, auto)
               {
            std::string var = soleVar(v.e, a, 0);
            Poly p;
            if (!toPoly(expand(v.e), var, p)) throw std::runtime_error("not a polynomial in " + var);
            return nova_num(p.empty() ? -1 : (double)p.size() - 1); });
        def<P>("Value", "solve", false, [](P &v, ValVec &a, auto cs)
               {
            ValVec args = {V(v.e)};
            for (auto &x : a) args.push_back(x);
            return solveDispatch(args, cs, false); });
        def<P>("Value", "equals", false, [](P &v, ValVec &a, auto) { E o = argE(a, 0); return nova_bool(v.e->key == o->key || (!hasSym(v.e) && !hasSym(o) && std::fabs(evalD(v.e) - evalD(o)) <= 1e-13 * std::max(1.0, std::fabs(evalD(o))))); });
        def<P>("Value", "compare", false, [](P &v, ValVec &a, auto) { double x = evalD(v.e), y = evalD(argE(a, 0)); return nova_num(x < y ? -1 : x > y ? 1 : 0); });
        def<P>("Value", "approx", false, [](P &v, ValVec &a, auto)
               {
            double d = evalD(v.e);
            int digits = a.empty() ? 15 : (int)a[0].asNumber();
            char b[64];
            snprintf(b, sizeof b, "%.*g", digits, d);
            return V(snapDouble(strtod(b, nullptr))); });
        def<P>("Value", "continuedFraction", false, [](P &v, ValVec &a, auto)
               {
            int n = a.empty() ? 12 : (int)a[0].asNumber();
            ValVec o;
            if (v.e->k == K::Rat)
            {
                BI p = v.e->r.n, q = v.e->r.d;
                for (int i = 0; i < n && !q.isZero(); i++)
                {
                    BI d = p / q;
                    if (p.negative && !(d * q == p)) d = d - bi(1);
                    o.push_back(outBI(d));
                    BI r = p - d * q;
                    p = q;
                    q = r;
                }
                return nova_arr(o);
            }
            double x = evalD(v.e);
            for (int i = 0; i < n && std::isfinite(x); i++)
            {
                double f = std::floor(x);
                o.push_back(nova_num(f));
                if (x - f < 1e-9) break;
                x = 1 / (x - f);
            }
            return nova_arr(o); });
    }

    // ── set / range / group methods ─────────────────────────────────────────
    static void defineOtherMethods()
    {
        using S = SetP;
        def<S>("Set", "values", true, [](S &s, ValVec &, auto) { return arrOf(s.v); });
        def<S>("Set", "toArray", false, [](S &s, ValVec &, auto) { return arrOf(s.v); });
        def<S>("Set", "count", true, [](S &s, ValVec &, auto) { return nova_num(s.all ? INFINITY : (double)s.v.size()); });
        def<S>("Set", "length", true, [](S &s, ValVec &, auto) { return nova_num((double)s.v.size()); });
        def<S>("Set", "isEmpty", true, [](S &s, ValVec &, auto) { return nova_bool(!s.all && s.v.empty()); });
        def<S>("Set", "exact", true, [](S &s, ValVec &, auto) { return nova_bool(s.exact); });
        def<S>("Set", "all", true, [](S &s, ValVec &, auto) { return nova_bool(s.all); });
        def<S>("Set", "type", true, [](S &, ValVec &, auto) { return nova_str("Std.Numerical.Set"); });
        def<S>("Set", "min", true, [](S &s, ValVec &, auto) { if (s.all) return V(negE(mkConst("inf"))); if (s.v.empty()) return nova_null(); return V(s.v.front()); });
        def<S>("Set", "max", true, [](S &s, ValVec &, auto) { if (s.all) return V(mkConst("inf")); if (s.v.empty()) return nova_null(); return V(s.v.back()); });
        def<S>("Set", "first", true, [](S &s, ValVec &, auto) { return s.v.empty() ? nova_null() : V(s.v.front()); });
        def<S>("Set", "last", true, [](S &s, ValVec &, auto) { return s.v.empty() ? nova_null() : V(s.v.back()); });
        def<S>("Set", "toRange", false, [](S &s, ValVec &, auto) { if (s.all) return rangeOf(negE(mkConst("inf")), mkConst("inf"), true, true); if (s.v.empty()) throw std::runtime_error("empty solution set has no range"); return rangeOf(s.v.front(), s.v.back(), false, false); });
        def<S>("Set", "contains", false, [](S &s, ValVec &a, auto) { if (s.all) return nova_bool(true); E e = argE(a, 0); for (auto &x : s.v) if (x->key == e->key || (!hasSym(e) && std::fabs(evalD(x) - evalD(e)) < 1e-12 * std::max(1.0, std::fabs(evalD(x))))) return nova_bool(true); return nova_bool(false); });
        def<S>("Set", "toString", false, [](S &s, ValVec &, auto) { return nova_str(setStr(s)); });

        using R = RangeP;
        def<R>("Range", "lo", true, [](R &r, ValVec &, auto) { return V(r.lo); });
        def<R>("Range", "hi", true, [](R &r, ValVec &, auto) { return V(r.hi); });
        def<R>("Range", "min", true, [](R &r, ValVec &, auto) { return V(r.lo); });
        def<R>("Range", "max", true, [](R &r, ValVec &, auto) { return V(r.hi); });
        def<R>("Range", "loOpen", true, [](R &r, ValVec &, auto) { return nova_bool(r.loOpen); });
        def<R>("Range", "hiOpen", true, [](R &r, ValVec &, auto) { return nova_bool(r.hiOpen); });
        def<R>("Range", "type", true, [](R &, ValVec &, auto) { return nova_str("Std.Numerical.Range"); });
        def<R>("Range", "length", true, [](R &r, ValVec &, auto) { return V(sub(r.hi, r.lo)); });
        def<R>("Range", "mid", true, [](R &r, ValVec &, auto) { return V(divide(add(r.lo, r.hi), num(2))); });
        def<R>("Range", "isEmpty", true, [](R &r, ValVec &, auto) { double l = bound(r.lo), h = bound(r.hi); return nova_bool(l > h || (l == h && (r.loOpen || r.hiOpen))); });
        def<R>("Range", "isInfinite", true, [](R &r, ValVec &, auto) { return nova_bool(std::isinf(bound(r.lo)) || std::isinf(bound(r.hi))); });
        def<R>("Range", "contains", false, [](R &r, ValVec &a, auto)
               {
            E e = argE(a, 0);
            double x = evalD(e), l = bound(r.lo), h = bound(r.hi);
            if (std::isnan(x)) return nova_bool(false);
            bool okLo = r.loOpen ? x > l : x >= l, okHi = r.hiOpen ? x < h : x <= h;
            return nova_bool(okLo && okHi); });
        def<R>("Range", "clamp", false, [](R &r, ValVec &a, auto) { E e = argE(a, 0); double x = evalD(e); if (x < bound(r.lo)) return V(r.lo); if (x > bound(r.hi)) return V(r.hi); return V(e); });
        def<R>("Range", "intersect", false, [](R &r, ValVec &a, auto)
               {
            auto *o = dynamic_cast<RangeP *>(payloadOf(a.empty() ? Val() : a[0], "Range"));
            if (!o) throw std::runtime_error("intersect expects a Range");
            double l1 = bound(r.lo), l2 = bound(o->lo), h1 = bound(r.hi), h2 = bound(o->hi);
            E lo = l1 >= l2 ? r.lo : o->lo; bool lop = l1 > l2 ? r.loOpen : l1 < l2 ? o->loOpen : (r.loOpen || o->loOpen);
            E hi = h1 <= h2 ? r.hi : o->hi; bool hop = h1 < h2 ? r.hiOpen : h1 > h2 ? o->hiOpen : (r.hiOpen || o->hiOpen);
            return rangeOf(lo, hi, lop, hop); });
        def<R>("Range", "sample", false, [](R &r, ValVec &a, auto)
               {
            int n = a.empty() ? 11 : (int)a[0].asNumber();
            double l = bound(r.lo), h = bound(r.hi);
            if (std::isinf(l) || std::isinf(h)) throw std::runtime_error("cannot sample an infinite range");
            ValVec o;
            for (int i = 0; i < n; i++) o.push_back(nova_num(n == 1 ? l : l + (h - l) * i / (n - 1)));
            return nova_arr(o); });
        def<R>("Range", "toArray", false, [](R &r, ValVec &a, auto)
               {
            double l = bound(r.lo), h = bound(r.hi), st = a.empty() ? 1 : a[0].asNumber();
            if (std::isinf(l) || std::isinf(h)) throw std::runtime_error("cannot enumerate an infinite range");
            if (st <= 0) throw std::runtime_error("step must be positive");
            ValVec o;
            for (double x = l; (r.hiOpen ? x < h : x <= h) && o.size() < 10000000; x += st) if (!(r.loOpen && x == l)) o.push_back(nova_num(x));
            return nova_arr(o); });
        def<R>("Range", "toString", false, [](R &r, ValVec &, auto) { return nova_str(rangeStr(r)); });

        using G = GroupP;
        def<G>("Group", "name", true, [](G &g, ValVec &, auto) { return nova_str(g.name); });
        def<G>("Group", "symbol", true, [](G &g, ValVec &, auto) { return nova_str(g.symbol); });
        def<G>("Group", "description", true, [](G &g, ValVec &, auto) { return nova_str(g.desc); });
        def<G>("Group", "type", true, [](G &, ValVec &, auto) { return nova_str("Std.Numerical.Group"); });
        def<G>("Group", "toString", false, [](G &g, ValVec &, auto) { return nova_str(g.name); });
        def<G>("Group", "contains", false, [](G &g, ValVec &a, auto) { E e; if (a.empty() || !tryE(a[0], e)) return nova_bool(false); return nova_bool(inGroup(g.name, e)); });
    }

    // ── overload tables ─────────────────────────────────────────────────────
    static Val dispatchProp(const Val &self, const std::string &key)
    {
        Payload *raw = payloadOf(self);
        if (!raw) return nova_null();
        if (key == "__p") return self->obj->get(key);
        auto &m = methods(raw->type);
        auto it = m.find(key);
        if (it == m.end()) return nullptr; // undefined
        auto p = payloadShared(self);
        MFn fn = it->second.fn;
        if (it->second.prop)
        {
            ValVec none;
            return fn(p, none, nullptr);
        }
        return NovaValue::makeNative([p, fn](ValVec a, auto cs) -> Val { return fn(p, a, cs); }, key);
    }
    static Val cmpOp(const std::string &op, const E &x, const E &y)
    {
        bool numeric = !hasSym(x) && !hasSym(y);
        if (op == "==" || op == "!=")
        {
            bool eq = x->key == y->key || (numeric && std::fabs(evalD(x) - evalD(y)) <= 1e-13 * std::max(1.0, std::fabs(evalD(y))));
            return nova_bool(op == "==" ? eq : !eq);
        }
        if (!numeric) throw std::runtime_error("cannot order symbolic expressions");
        double a = evalD(x), b = evalD(y);
        if (op == "<") return nova_bool(a < b);
        if (op == ">") return nova_bool(a > b);
        if (op == "<=") return nova_bool(a <= b);
        return nova_bool(a >= b);
    }
    static void buildOverloads()
    {
        auto reg = [&](const char *type, std::shared_ptr<ValMap> &t)
        {
            t = std::make_shared<ValMap>();
            (*t)["prop:get"] = NovaValue::makeNative([](ValVec a, auto) -> Val { return dispatchProp(a[0], a[1].asString()); }, "prop:get");
            overloadTables()[type] = t;
        };
        std::shared_ptr<ValMap> tv, ts, tr, tg;
        reg("Value", tv);
        reg("Set", ts);
        reg("Range", tr);
        reg("Group", tg);
        auto strCast = [](const char *type) { std::string t = type; return NovaValue::makeNative([t](ValVec a, auto) -> Val
                                                                                                  { Payload *p = payloadOf(a[0]); if (!p) return nova_str("?");
                                                                                                    if (t == "Value") return nova_str(toStr(static_cast<VP *>(p)->e));
                                                                                                    if (t == "Set") return nova_str(setStr(*static_cast<SetP *>(p)));
                                                                                                    if (t == "Range") return nova_str(rangeStr(*static_cast<RangeP *>(p)));
                                                                                                    return nova_str(static_cast<GroupP *>(p)->name); }, "toString"); };
        (*tv)["cast:string"] = strCast("Value");
        (*ts)["cast:string"] = strCast("Set");
        (*tr)["cast:string"] = strCast("Range");
        (*tg)["cast:string"] = strCast("Group");
        (*ts)["iter"] = NovaValue::makeNative([](ValVec a, auto) -> Val { auto *s = static_cast<SetP *>(payloadOf(a[0])); return arrOf(s->v); }, "iter");
        (*tr)["iter"] = NovaValue::makeNative([](ValVec a, auto) -> Val
                                              { return guard([&]() -> Val { auto *r = static_cast<RangeP *>(payloadOf(a[0])); double l = bound(r->lo), h = bound(r->hi);
                                                if (std::isinf(l) || std::isinf(h)) throw std::runtime_error("cannot iterate an infinite range");
                                                ValVec o; for (double x = l; (r->hiOpen ? x < h : x <= h) && o.size() < 10000000; x += 1) if (!(r->loOpen && x == l)) o.push_back(nova_num(x));
                                                return nova_arr(o); }); }, "iter");
        for (const char *op : {"+", "-", "*", "/", "**", "%", "==", "!=", "<", ">", "<=", ">="})
        {
            std::string o = op;
            Val h = NovaValue::makeNative([o](ValVec a, auto) -> Val
                                          { return guard([&]() -> Val {
                                              if (o == "+" && ((a[0] && a[0].isString()) || (a[1] && a[1].isString())) )
                                              {
                                                  auto asS = [](const Val &v) { return isValue(v) ? toStr(toE(v)) : v.asString(); };
                                                  return nova_str(asS(a[0]) + asS(a[1]));
                                              }
                                              E x, y;
                                              if (!tryE(a[0], x) || !tryE(a[1], y))
                                              {
                                                  if (o == "==") return nova_bool(false);
                                                  if (o == "!=") return nova_bool(true);
                                                  throw std::runtime_error("cannot combine Std.Numerical.Value with this operand");
                                              }
                                              if (o == "+") return V(add(x, y));
                                              if (o == "-") return V(sub(x, y));
                                              if (o == "*") return V(mul(x, y));
                                              if (o == "/") return V(divide(x, y));
                                              if (o == "**") return V(mkPow(x, y));
                                              if (o == "%")
                                              {
                                                  if (x->k == K::Rat && y->k == K::Rat) { E q = mkFn("floor", divide(x, y)); return V(sub(x, mul(y, q))); }
                                                  return V(snapDouble(std::fmod(evalD(x), evalD(y))));
                                              }
                                              return cmpOp(o, x, y); }); }, "binary:" + o);
            (*tv)["binary:" + o] = h;
            (*tv)["rbinary:" + o] = h;
        }
        Val negH = NovaValue::makeNative([](ValVec a, auto) -> Val { return guard([&]() -> Val { return V(negE(toE(a[0]))); }); }, "unary:-");
        (*tv)["unary:-"] = negH;
        (*tv)["prefix:-"] = negH;
        Val posH = NovaValue::makeNative([](ValVec a, auto) -> Val { return a[0]; }, "unary:+");
        (*tv)["unary:+"] = posH;
        for (auto *t : {&ts, &tr, &tg})
        {
            Val catH = NovaValue::makeNative([](ValVec a, auto) -> Val
                                             {
                auto asS = [](const Val &v) -> std::string
                {
                    if (Payload *p = payloadOf(v))
                    {
                        if (p->type == "Set") return setStr(*static_cast<SetP *>(p));
                        if (p->type == "Range") return rangeStr(*static_cast<RangeP *>(p));
                        if (p->type == "Group") return static_cast<GroupP *>(p)->name;
                    }
                    return v ? v.asString() : "";
                };
                if ((a[0] && a[0].isString()) || (a[1] && a[1].isString())) return nova_str(asS(a[0]) + asS(a[1]));
                g_ctx->fail("cannot add these values");
                return nova_null(); }, "binary:+");
            (**t)["binary:+"] = catH;
            (**t)["rbinary:+"] = catH;
            Val eqH = NovaValue::makeNative([](ValVec a, auto) -> Val
                                            { Payload *p = payloadOf(a[0]), *q = payloadOf(a[1]); if (!p || !q || p->type != q->type) return nova_bool(false);
                                              if (p->type == "Group") return nova_bool(static_cast<GroupP *>(p)->name == static_cast<GroupP *>(q)->name);
                                              if (p->type == "Range") return nova_bool(rangeStr(*static_cast<RangeP *>(p)) == rangeStr(*static_cast<RangeP *>(q)));
                                              return nova_bool(setStr(*static_cast<SetP *>(p)) == setStr(*static_cast<SetP *>(q))); }, "binary:==");
            (**t)["binary:=="] = eqH;
            (**t)["binary:!="] = NovaValue::makeNative([eqH](ValVec a, auto cs) -> Val { Val r = eqH->fn->native(a, cs); return nova_bool(!r.asBool()); }, "binary:!=");
        }
    }

    static Val rangeCtor(ValVec &a)
    {
        if (a.empty()) throw std::runtime_error("Range([lo, hi], options?)");
        bool loOpen = false, hiOpen = false;
        E lo, hi;
        size_t optIdx = 1;
        if (a[0].isString())
        {
            std::string s = a[0].asString();
            size_t i = 0;
            while (i < s.size() && isspace((unsigned char)s[i])) i++;
            if (i < s.size() && (s[i] == '[' || s[i] == '(')) { loOpen = s[i] == '('; i++; }
            size_t j = s.size();
            while (j > i && isspace((unsigned char)s[j - 1])) j--;
            if (j > i && (s[j - 1] == ']' || s[j - 1] == ')')) { hiOpen = s[j - 1] == ')'; j--; }
            std::string body = s.substr(i, j - i);
            size_t c = body.find(',');
            if (c == std::string::npos) throw std::runtime_error("Range string must look like \"[0, 5)\"");
            lo = parseExpr(body.substr(0, c));
            hi = parseExpr(body.substr(c + 1));
        }
        else if (a[0].isArray())
        {
            auto &v = a[0]->arr->inner;
            if (v.size() != 2) throw std::runtime_error("Range expects [lo, hi]");
            lo = toE(v[0]);
            hi = toE(v[1]);
        }
        else
        {
            if (a.size() < 2) throw std::runtime_error("Range(lo, hi)");
            lo = toE(a[0]);
            hi = toE(a[1]);
            optIdx = 2;
        }
        if (optIdx < a.size() && a[optIdx])
        {
            Val o = a[optIdx];
            if (o.isString())
            {
                std::string m = o.asString();
                if (m == "open") loOpen = hiOpen = true;
                else if (m == "left" || m == "leftOpen") loOpen = true;
                else if (m == "right" || m == "rightOpen") hiOpen = true;
            }
            else if (o.isBool()) loOpen = hiOpen = o.asBool();
            else if (o.isObject())
            {
                if (sx::optBool(o, "open", false)) loOpen = hiOpen = true;
                loOpen = sx::optBool(o, "loOpen", sx::optBool(o, "leftOpen", loOpen));
                hiOpen = sx::optBool(o, "hiOpen", sx::optBool(o, "rightOpen", hiOpen));
            }
        }
        if (std::isinf(bound(lo))) loOpen = true;
        if (std::isinf(bound(hi))) hiOpen = true;
        return rangeOf(lo, hi, loOpen, hiOpen);
    }

    void regCore(StdCtx &c, Val N)
    {
        static StdCtx stored;
        stored = c; // StdCtx given to us is temporary
        g_ctx = &stored;
        defineValueMethods();
        defineOtherMethods();
        buildOverloads();

        auto D = [&](const char *name, NativeFn f) { sx::def(N, name, [f](ValVec a, auto cs) -> Val { return guard([&]() -> Val { return f(std::move(a), cs); }); }); };
        D("Value", [](ValVec a, auto) -> Val { if (a.empty()) return V(num(0)); return V(toE(a[0])); });
        D("Parse", [](ValVec a, auto) -> Val { return V(parseExpr(sx::str(a, 0))); });
        D("Symbol", [](ValVec a, auto) -> Val { return V(mkSym(sx::str(a, 0, "x"))); });
        D("Sym", [](ValVec a, auto) -> Val { return V(mkSym(sx::str(a, 0, "x"))); });
        D("Stringify", [](ValVec a, auto) -> Val { return stringifyAny(argE(a, 0), a.size() > 1 ? a[1] : Val()); });
        D("Bytes", [](ValVec a, auto) -> Val { return stringifyAny(argE(a, 0), nova_str(sx::str(a, 1, "bytes") == "ascii" ? "ascii-bytes" : "bytes")); });
        D("Encode", [](ValVec a, auto) -> Val { return stringifyAny(argE(a, 0), nova_str("bytecode")); });
        D("Decode", [](ValVec a, auto) -> Val
          {
            if (a.empty() || !a[0].isArray()) throw std::runtime_error("Decode(bytes[])");
            std::string s;
            for (auto &b : a[0]->arr->inner) s.push_back((char)(int)b.asNumber());
            return V(decode(s)); });
        D("Range", [](ValVec a, auto) -> Val { return rangeCtor(a); });
        D("GroupOf", [](ValVec a, auto) -> Val
          {
            E e = argE(a, 0);
            if (hasSym(e)) return nova_null();
            for (auto g : {"N", "Z", "D", "Q", "R", "C"}) if (inGroup(g, e)) return groupVal(g);
            return nova_null(); });
        D("GroupsOf", [](ValVec a, auto) -> Val
          {
            E e = argE(a, 0);
            ValVec o;
            for (auto g : {"N", "Z", "D", "Q", "R", "C", "I", "Prime", "Even", "Odd", "Square"}) if (inGroup(g, e)) o.push_back(groupVal(g));
            return nova_arr(o); });
        D("Solve", [](ValVec a, auto cs) -> Val { return solveDispatch(a, cs, false); });
        D("SolveSet", [](ValVec a, auto cs) -> Val { return solveDispatch(a, cs, true); });
        D("SolveSystem", [](ValVec a, auto) -> Val { return solveSystem(a); });
        D("Complex", [](ValVec a, auto) -> Val { return V(add(argE(a, 0), mul(a.size() > 1 ? argE(a, 1) : num(0), mkConst("i")))); });
        D("Polar", [](ValVec a, auto) -> Val { E r = argE(a, 0), t = argE(a, 1); return V(mul(r, add(mkFn("cos", t), mul(mkConst("i"), mkFn("sin", t))))); });
        D("Re", [](ValVec a, auto) -> Val { return V(reim(argE(a, 0)).first); });
        D("Im", [](ValVec a, auto) -> Val { return V(reim(argE(a, 0)).second); });
        D("Conj", [](ValVec a, auto) -> Val { auto p = reim(argE(a, 0)); return V(sub(p.first, mul(p.second, mkConst("i")))); });
        for (auto fn : {"sqrt", "cbrt", "sin", "cos", "tan", "asin", "acos", "atan", "sinh", "cosh", "tanh", "ln", "exp", "abs", "floor", "ceil", "round"})
        {
            std::string f = fn;
            std::string cap = f;
            cap[0] = (char)toupper(cap[0]);
            auto impl = [f](ValVec a, auto) -> Val { return V(mkFn(f, argE(a, 0))); };
            D(f.c_str(), impl);
            D(cap.c_str(), impl);
        }
        D("Log", [](ValVec a, auto) -> Val { return V(a.size() > 1 ? divide(mkFn("ln", argE(a, 0)), mkFn("ln", argE(a, 1))) : mkFn("ln", argE(a, 0))); });
        D("Root", [](ValVec a, auto) -> Val { return V(mkPow(argE(a, 0), divide(num(1), argE(a, 1)))); });
        D("Pow", [](ValVec a, auto) -> Val { return V(mkPow(argE(a, 0), argE(a, 1))); });
        D("Derivative", [](ValVec a, auto) -> Val { E e = argE(a, 0); std::string v = soleVar(e, a, 1); int n = a.size() > 2 ? (int)a[2].asNumber() : 1; for (int i = 0; i < n; i++) e = deriv(e, v); return V(e); });
        D("Integrate", [](ValVec a, auto) -> Val
          {
            E e = expand(argE(a, 0));
            std::string var = soleVar(e, a, 1);
            E F = integrate(e, var);
            if (a.size() >= 4) { std::map<std::string, E> hi, lo; hi[var] = toE(a[3]); lo[var] = toE(a[2]); return V(sub(subs(F, hi), subs(F, lo))); }
            return V(F); });
        D("Expand", [](ValVec a, auto) -> Val { return V(expand(argE(a, 0))); });
        D("Simplify", [](ValVec a, auto) -> Val { return V(argE(a, 0)); });
        D("Subs", [](ValVec a, auto) -> Val { E e = argE(a, 0); ValVec rest(a.begin() + 1, a.end()); return V(subs(e, subsMap(rest))); });
        D("Eval", [](ValVec a, auto) -> Val { E e = argE(a, 0); ValVec rest(a.begin() + 1, a.end()); return V(subs(e, subsMap(rest))); });
        D("Decimal", [](ValVec a, auto) -> Val { return nova_str(render(argE(a, 0), "decimal", a.size() > 1 ? (int)a[1].asNumber() : 30)); });
        D("IsValue", [](ValVec a, auto) -> Val { return nova_bool(!a.empty() && isValue(a[0])); });
        D("Equal", [](ValVec a, auto) -> Val { return cmpOp("==", argE(a, 0), argE(a, 1)); });

        // constants
        Val consts = sx::subns(N, "Constants");
        auto cst = [&](const char *name, const char *cname)
        {
            Val v = V(mkConst(cname));
            sx::put(consts, name, v);
            sx::put(N, name, v);
        };
        cst("pi", "pi"); cst("PI", "pi"); cst("e", "e"); cst("E", "e"); cst("phi", "phi"); cst("tau", "tau");
        cst("i", "i"); cst("gamma", "gamma"); cst("Inf", "inf"); cst("InfRange", "inf");
        sx::put(N, "NegInf", V(negE(mkConst("inf"))));

        Val groups = sx::subns(N, "Groups");
        for (auto g : {"N", "Z", "D", "Q", "R", "C", "I", "Prime", "Even", "Odd", "Square"}) sx::put(groups, g, groupVal(g));
        sx::put(groups, "Irrational", groupVal("I"));
    }
} // namespace novac::nb

namespace novac
{
    void regNumerical(StdCtx &c)
    {
        Val N = sx::ns(c, "Numerical");
        nb::regCore(c, N);
        nb::regMath(c, N);
    }
}
