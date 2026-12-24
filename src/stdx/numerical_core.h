#pragma once
// Exact-math core for Std.Numerical: rationals (BigInt), immutable expression trees with automatic
// simplification, printing (unicode / ascii / latex), parsing, calculus, polynomial solving.
#include "../runtime/value.h"
#include <algorithm>
#include <cmath>
#include <complex>
#include <functional>
#include <map>
#include <memory>
#include <optional>
#include <set>
#include <sstream>
#include <stdexcept>
#include <string>
#include <vector>

namespace novac::numc
{
    using BI = NovaBigInt;
    inline BI bi(int64_t v) { return BI(v); }
    inline BI bgcd(BI a, BI b)
    {
        a = a.abs();
        b = b.abs();
        while (!b.isZero())
        {
            BI t = a % b;
            a = b;
            b = t;
        }
        return a;
    }
    inline bool biToU64(const BI &n, uint64_t &out)
    {
        if (n.negative || n.limbs.size() > 3)
            return false;
        unsigned __int128 v = 0, base = 1;
        for (auto l : n.limbs)
        {
            v += (unsigned __int128)l * base;
            base *= BI::BASE;
        }
        if (v > (unsigned __int128)UINT64_MAX)
            return false;
        out = (uint64_t)v;
        return true;
    }
    inline BI biFromU64(uint64_t v) { return BI(std::to_string(v)); }

    // ── rationals ───────────────────────────────────────────────────────────
    struct Rat
    {
        BI n = bi(0), d = bi(1);
        Rat() = default;
        Rat(int64_t v) : n(bi(v)), d(bi(1)) {}
        Rat(BI nn, BI dd = bi(1)) : n(std::move(nn)), d(std::move(dd)) { norm(); }
        void norm()
        {
            if (d.isZero())
                throw std::runtime_error("division by zero");
            if (d.negative)
            {
                d = d.negate();
                n = n.negate();
            }
            if (n.isZero())
            {
                d = bi(1);
                return;
            }
            BI g = bgcd(n, d);
            if (!(g == bi(1)))
            {
                n = n / g;
                d = d / g;
            }
        }
        bool isInt() const { return d == bi(1); }
        bool isZero() const { return n.isZero(); }
        bool isOne() const { return n == bi(1) && d == bi(1); }
        int sign() const { return n.isZero() ? 0 : (n.negative ? -1 : 1); }
        double toDouble() const
        {
            double a = n.toDouble(), b = d.toDouble();
            if (std::isinf(a) || std::isinf(b))
            { // scale down via decimal strings
                std::string sn = n.abs().toString(), sd = d.toString();
                int shift = (int)std::max(sn.size(), sd.size()) - 300;
                if (shift > 0)
                {
                    sn = sn.size() > (size_t)shift ? sn.substr(0, sn.size() - shift) : "0";
                    sd = sd.size() > (size_t)shift ? sd.substr(0, sd.size() - shift) : "1";
                    return (n.negative ? -1 : 1) * std::stod(sn) / std::stod(sd);
                }
            }
            return a / b;
        }
        bool toI64(int64_t &out) const
        {
            if (!isInt())
                return false;
            uint64_t u;
            if (!biToU64(n.abs(), u) || u > (uint64_t)INT64_MAX)
                return false;
            out = n.negative ? -(int64_t)u : (int64_t)u;
            return true;
        }
        std::string str() const { return isInt() ? n.toString() : n.toString() + "/" + d.toString(); }
    };
    inline Rat operator+(const Rat &a, const Rat &b) { return Rat(a.n * b.d + b.n * a.d, a.d * b.d); }
    inline Rat operator-(const Rat &a, const Rat &b) { return Rat(a.n * b.d - b.n * a.d, a.d * b.d); }
    inline Rat operator*(const Rat &a, const Rat &b) { return Rat(a.n * b.n, a.d * b.d); }
    inline Rat operator/(const Rat &a, const Rat &b)
    {
        if (b.isZero())
            throw std::runtime_error("division by zero");
        return Rat(a.n * b.d, a.d * b.n);
    }
    inline Rat neg(const Rat &a) { return Rat(a.n.negate(), a.d); }
    inline int cmp(const Rat &a, const Rat &b)
    {
        BI l = a.n * b.d, r = b.n * a.d;
        return l == r ? 0 : (l < r ? -1 : 1);
    }
    inline Rat ratPow(const Rat &b, int64_t e)
    {
        if (e >= 0)
            return Rat(b.n.pow((uint64_t)e), b.d.pow((uint64_t)e));
        if (b.isZero())
            throw std::runtime_error("division by zero");
        return Rat(b.d.pow((uint64_t)-e), b.n.pow((uint64_t)-e));
    }
    inline Rat ratFromString(const std::string &s0) // "12", "-3.25", "1e-3", "1/3"
    {
        std::string s = s0;
        auto sl = s.find('/');
        if (sl != std::string::npos)
            return Rat(BI(s.substr(0, sl)), BI(s.substr(sl + 1)));
        int exp10 = 0;
        auto ep = s.find_first_of("eE");
        if (ep != std::string::npos)
        {
            exp10 = std::stoi(s.substr(ep + 1));
            s = s.substr(0, ep);
        }
        bool negs = false;
        if (!s.empty() && (s[0] == '-' || s[0] == '+'))
        {
            negs = s[0] == '-';
            s = s.substr(1);
        }
        auto dot = s.find('.');
        if (dot != std::string::npos)
        {
            exp10 -= (int)(s.size() - dot - 1);
            s.erase(dot, 1);
        }
        if (s.empty())
            s = "0";
        BI n(s);
        if (negs)
            n = n.negate();
        BI ten = bi(10);
        if (exp10 >= 0)
            return Rat(n * ten.pow((uint64_t)exp10), bi(1));
        return Rat(n, ten.pow((uint64_t)-exp10));
    }
    inline std::string shortestDec(double d)
    {
        char buf[40];
        for (int p = 1; p <= 17; p++)
        {
            snprintf(buf, sizeof buf, "%.*e", p - 1, d);
            if (strtod(buf, nullptr) == d)
                break;
        }
        return buf;
    }
    inline Rat ratFromDouble(double d)
    {
        if (d == 0)
            return Rat(0);
        // small-denominator continued fraction that round-trips exactly (0.3333333333333333 -> 1/3)
        double x = std::fabs(d);
        double h1 = 1, h0 = 0, k1 = 0, k0 = 1, r = x;
        for (int i = 0; i < 40; i++)
        {
            double a = std::floor(r);
            double h2 = a * h1 + h0, k2 = a * k1 + k0;
            if (k2 > 1e7 || h2 > 9e15)
                break;
            h0 = h1;
            h1 = h2;
            k0 = k1;
            k1 = k2;
            if (h1 / k1 == x)
            {
                Rat q(BI((int64_t)h1), BI((int64_t)k1));
                return d < 0 ? neg(q) : q;
            }
            double f = r - a;
            if (f < 1e-18)
                break;
            r = 1 / f;
        }
        return ratFromString(shortestDec(d));
    }

    // ── integer root splitting: n = out^q * rem with rem q-th-power-free (best effort) ──
    inline void rootSplit(const BI &n, int q, BI &out, BI &rem)
    {
        out = bi(1);
        rem = n;
        uint64_t v;
        if (!biToU64(n, v) || v < 2)
            return;
        if (v <= 1000000000000ULL)
        {
            BI o = bi(1), r = bi(1);
            uint64_t m = v;
            for (uint64_t p = 2; p * p <= m; p++)
            {
                if (m % p)
                    continue;
                int e = 0;
                while (m % p == 0)
                {
                    m /= p;
                    e++;
                }
                o = o * biFromU64(p).pow((uint64_t)(e / q));
                r = r * biFromU64(p).pow((uint64_t)(e % q));
            }
            if (m > 1)
                r = r * biFromU64(m);
            out = o;
            rem = r;
            return;
        }
        double g = std::round(std::pow((double)v, 1.0 / q));
        if (g >= 2)
        {
            BI gb = biFromU64((uint64_t)g);
            if (gb.pow((uint64_t)q) == n)
            {
                out = gb;
                rem = bi(1);
            }
        }
    }

    // ── expressions ─────────────────────────────────────────────────────────
    enum class K { Rat, Const, Sym, Add, Mul, Pow, Fn };
    struct Expr;
    using E = std::shared_ptr<const Expr>;
    struct Expr
    {
        K k;
        Rat r;
        std::string name;
        std::vector<E> a;
        std::string key;
    };

    inline E finish(Expr x)
    {
        switch (x.k)
        {
        case K::Rat: x.key = "R" + x.r.str(); break;
        case K::Const: x.key = "C" + x.name; break;
        case K::Sym: x.key = "S" + x.name; break;
        default:
            x.key = (x.k == K::Add ? "+(" : x.k == K::Mul ? "*(" : x.k == K::Pow ? "^(" : "F" + x.name + "(");
            for (size_t i = 0; i < x.a.size(); i++)
                x.key += (i ? "," : "") + x.a[i]->key;
            x.key += ")";
        }
        return std::make_shared<const Expr>(std::move(x));
    }
    inline E mkRat(const Rat &r)
    {
        Expr x;
        x.k = K::Rat;
        x.r = r;
        return finish(std::move(x));
    }
    inline E num(int64_t v) { return mkRat(Rat(v)); }
    inline E mkConst(const std::string &n)
    {
        Expr x;
        x.k = K::Const;
        x.name = n;
        return finish(std::move(x));
    }
    inline E mkApprox(double d) // inexact decimal number, printed as its shortest digits
    {
        char b[40];
        snprintf(b, sizeof b, "%.17g", d);
        for (int p = 1; p <= 17; p++)
        {
            snprintf(b, sizeof b, "%.*g", p, d);
            if (strtod(b, nullptr) == d)
                break;
        }
        return mkConst(std::string("~") + b);
    }
    inline E mkSym(const std::string &n)
    {
        Expr x;
        x.k = K::Sym;
        x.name = n;
        return finish(std::move(x));
    }
    inline bool isRat(const E &e) { return e->k == K::Rat; }
    inline bool isRatV(const E &e, int64_t v) { return e->k == K::Rat && e->r.isInt() && e->r.n == bi(v); }
    inline bool isConstN(const E &e, const char *n) { return e->k == K::Const && e->name == n; }

    E mkAdd(std::vector<E> in);
    E mkMul(std::vector<E> in);
    E mkPow(E b, E e);
    E mkFn(const std::string &name, E arg);
    inline E sub(const E &a, const E &b) { return mkAdd({a, mkMul({num(-1), b})}); }
    inline E add(const E &a, const E &b) { return mkAdd({a, b}); }
    inline E mul(const E &a, const E &b) { return mkMul({a, b}); }
    inline E divide(const E &a, const E &b) { return mkMul({a, mkPow(b, num(-1))}); }
    inline E negE(const E &a) { return mkMul({num(-1), a}); }
    inline E sqrtE(const E &a) { return mkPow(a, mkRat(Rat(bi(1), bi(2)))); }

    inline bool hasSym(const E &e, const std::string &v = "")
    {
        if (e->k == K::Sym)
            return v.empty() || e->name == v;
        for (auto &c : e->a)
            if (hasSym(c, v))
                return true;
        return false;
    }
    inline bool hasConst(const E &e, const char *n)
    {
        if (e->k == K::Const && e->name == n)
            return true;
        for (auto &c : e->a)
            if (hasConst(c, n))
                return true;
        return false;
    }
    inline void collectSyms(const E &e, std::set<std::string> &out)
    {
        if (e->k == K::Sym)
            out.insert(e->name);
        for (auto &c : e->a)
            collectSyms(c, out);
    }

    inline E mkMulFromParts(Rat coef, std::vector<E> terms)
    {
        if (coef.isZero())
            return num(0);
        std::sort(terms.begin(), terms.end(), [](const E &x, const E &y)
                  { return x->key < y->key; });
        if (terms.empty())
            return mkRat(coef);
        if (coef.isOne() && terms.size() == 1)
            return terms[0];
        Expr x;
        x.k = K::Mul;
        if (!coef.isOne())
            x.a.push_back(mkRat(coef));
        for (auto &t : terms)
            x.a.push_back(t);
        return finish(std::move(x));
    }

    inline E mkMul(std::vector<E> in)
    {
        Rat coef(1);
        std::vector<E> flat;
        std::function<void(const E &)> fl = [&](const E &e)
        {
            if (e->k == K::Mul)
                for (auto &c : e->a)
                    fl(c);
            else if (e->k == K::Rat)
                coef = coef * e->r;
            else
                flat.push_back(e);
        };
        for (auto &e : in)
            fl(e);
        if (coef.isZero())
            return num(0);
        // group by base (symbolic) / by exponent (rational radicals)
        std::vector<std::pair<E, std::vector<E>>> groups; // base -> exponents
        std::map<std::string, size_t> gi;
        std::vector<std::pair<E, Rat>> radGroups; // exponent -> product of bases
        std::map<std::string, size_t> ri;
        for (auto &f : flat)
        {
            E base = f, ex = num(1);
            if (f->k == K::Pow)
            {
                base = f->a[0];
                ex = f->a[1];
            }
            if (base->k == K::Rat && ex->k == K::Rat && !ex->r.isInt())
            {
                auto it = ri.find(ex->key);
                if (it == ri.end())
                {
                    ri[ex->key] = radGroups.size();
                    radGroups.push_back({ex, base->r});
                }
                else
                    radGroups[it->second].second = radGroups[it->second].second * base->r;
                continue;
            }
            auto it = gi.find(base->key);
            if (it == gi.end())
            {
                gi[base->key] = groups.size();
                groups.push_back({base, {ex}});
            }
            else
                groups[it->second].second.push_back(ex);
        }
        std::vector<E> terms;
        auto absorb = [&](const E &t)
        {
            if (t->k == K::Rat)
                coef = coef * t->r;
            else if (t->k == K::Mul)
                for (auto &c : t->a)
                {
                    if (c->k == K::Rat)
                        coef = coef * c->r;
                    else
                        terms.push_back(c);
                }
            else
                terms.push_back(t);
        };
        for (auto &g : groups)
            absorb(mkPow(g.first, g.second.size() == 1 ? g.second[0] : mkAdd(g.second)));
        for (auto &g : radGroups)
            absorb(mkPow(mkRat(g.second), g.first));
        if (coef.isZero())
            return num(0);
        return mkMulFromParts(coef, terms);
    }

    inline E mkAdd(std::vector<E> in)
    {
        Rat konst(0);
        std::vector<E> flat;
        std::function<void(const E &)> fl = [&](const E &e)
        {
            if (e->k == K::Add)
                for (auto &c : e->a)
                    fl(c);
            else if (e->k == K::Rat)
                konst = konst + e->r;
            else
                flat.push_back(e);
        };
        for (auto &e : in)
            fl(e);
        std::vector<std::pair<Rat, E>> terms;
        std::map<std::string, size_t> idx;
        for (auto &t : flat)
        {
            Rat c(1);
            E rest = t;
            if (t->k == K::Mul && t->a[0]->k == K::Rat)
            {
                c = t->a[0]->r;
                std::vector<E> r(t->a.begin() + 1, t->a.end());
                rest = r.size() == 1 ? r[0] : mkMulFromParts(Rat(1), r);
            }
            auto it = idx.find(rest->key);
            if (it == idx.end())
            {
                idx[rest->key] = terms.size();
                terms.push_back({c, rest});
            }
            else
                terms[it->second].first = terms[it->second].first + c;
        }
        std::vector<E> out;
        for (auto &t : terms)
        {
            if (t.first.isZero())
                continue;
            out.push_back(t.first.isOne() ? t.second : mkMul({mkRat(t.first), t.second}));
        }
        std::sort(out.begin(), out.end(), [](const E &x, const E &y)
                  { return x->key < y->key; });
        if (!konst.isZero())
            out.insert(out.begin(), mkRat(konst));
        if (out.empty())
            return num(0);
        if (out.size() == 1)
            return out[0];
        Expr x;
        x.k = K::Add;
        x.a = out;
        return finish(std::move(x));
    }

    inline E rawPow(const E &b, const E &e)
    {
        Expr x;
        x.k = K::Pow;
        x.a = {b, e};
        return finish(std::move(x));
    }

    inline E mkPow(E b, E e)
    {
        if (isRatV(e, 0))
            return num(1);
        if (isRatV(e, 1))
            return b;
        if (b->k == K::Rat)
        {
            if (b->r.isOne())
                return num(1);
            if (b->r.isZero())
            {
                if (e->k == K::Rat && e->r.sign() > 0)
                    return num(0);
                if (e->k == K::Rat)
                    throw std::runtime_error("division by zero");
            }
            if (e->k == K::Rat)
            {
                Rat br = b->r;
                if (e->r.isInt())
                {
                    int64_t n;
                    if (e->r.toI64(n) && std::llabs(n) <= 5000)
                        return mkRat(ratPow(br, n));
                    return rawPow(b, e);
                }
                int64_t p, q;
                BI pq = e->r.d;
                uint64_t qu;
                if (!biToU64(pq, qu) || qu > 64 || !e->r.n.abs().limbs.size() || e->r.n.limbs.size() > 1)
                    return rawPow(b, e);
                q = (int64_t)qu;
                p = (int64_t)(e->r.n.limbs[0]) * (e->r.n.negative ? -1 : 1);
                if (p < 0)
                {
                    br = ratPow(br, -1);
                    p = -p;
                }
                if (p > 200)
                    return rawPow(b, e);
                bool negBase = br.sign() < 0;
                if (negBase)
                    br = neg(br);
                Rat prod = ratPow(br, p);
                BI oa, ra, ob, rb;
                rootSplit(prod.n, (int)q, oa, ra);
                rootSplit(prod.d, (int)q, ob, rb);
                Rat out(oa, ob), rad(ra, rb);
                E result = rad.isOne() ? mkRat(out) : mkMulFromParts(out, {rawPow(mkRat(rad), mkRat(Rat(bi(1), bi(q))))});
                if (negBase)
                {
                    if (q == 2)
                        return mkMul({mkPow(mkConst("i"), num(p)), result});
                    if (q % 2 == 1)
                        return mkMul({num(p % 2 ? -1 : 1), result});
                    return rawPow(b, e);
                }
                return result;
            }
        }
        if (e->k == K::Rat && e->r.isInt())
        {
            int64_t n;
            bool small = e->r.toI64(n);
            if (b->k == K::Pow)
                return mkPow(b->a[0], mkMul({b->a[1], e}));
            if (b->k == K::Mul && small && std::llabs(n) <= 5000)
            {
                std::vector<E> fs;
                for (auto &c : b->a)
                    fs.push_back(mkPow(c, e));
                return mkMul(fs);
            }
            if (isConstN(b, "i") && small)
            {
                int64_t m = ((n % 4) + 4) % 4;
                if (m == 0) return num(1);
                if (m == 1) return b;
                if (m == 2) return num(-1);
                return mkMul({num(-1), b});
            }
        }
        return rawPow(b, e);
    }

    // exact values of sin/cos at multiples of pi/12 (only k multiples of 2 or 3)
    inline bool trigExact(const std::string &fn, const E &arg, E &out)
    {
        if (arg->k == K::Rat && arg->r.isZero())
        {
            out = fn == "cos" ? num(1) : fn == "sin" || fn == "tan" ? num(0) : nullptr;
            return out != nullptr;
        }
        Rat c;
        if (arg->k == K::Const && arg->name == "pi")
            c = Rat(1);
        else if (arg->k == K::Mul && arg->a.size() == 2 && arg->a[0]->k == K::Rat && isConstN(arg->a[1], "pi"))
            c = arg->a[0]->r;
        else
            return false;
        Rat twelve = c * Rat(12);
        int64_t k;
        if (!twelve.toI64(k))
            return false;
        k = ((k % 24) + 24) % 24;
        auto half = [](int64_t n, int64_t d) { return mkRat(Rat(bi(n), bi(d))); };
        E s2 = mkMul({half(1, 2), sqrtE(num(2))}), s3 = mkMul({half(1, 2), sqrtE(num(3))});
        auto sinK = [&](int64_t kk, E &r) -> bool
        {
            kk = ((kk % 24) + 24) % 24;
            bool negv = kk >= 12;
            int64_t m = kk % 12;
            if (m > 6) m = 12 - m;
            E v;
            switch (m)
            {
            case 0: v = num(0); break;
            case 2: v = half(1, 2); break;
            case 3: v = s2; break;
            case 4: v = s3; break;
            case 6: v = num(1); break;
            default: return false;
            }
            r = negv ? negE(v) : v;
            return true;
        };
        E s, cc;
        if (fn == "sin")
            return sinK(k, out);
        if (fn == "cos")
            return sinK(k + 6, out);
        if (fn == "tan")
        {
            if (!sinK(k, s) || !sinK(k + 6, cc) || isRatV(cc, 0))
                return false;
            out = divide(s, cc);
            return true;
        }
        return false;
    }

    inline E rawFn(const std::string &name, const E &arg)
    {
        Expr x;
        x.k = K::Fn;
        x.name = name;
        x.a = {arg};
        return finish(std::move(x));
    }
    inline E mkFn(const std::string &name, E arg)
    {
        if (name == "sqrt")
            return sqrtE(arg);
        if (name == "cbrt")
            return mkPow(arg, mkRat(Rat(bi(1), bi(3))));
        if (name == "exp")
            return mkPow(mkConst("e"), arg);
        E out;
        if ((name == "sin" || name == "cos" || name == "tan") && trigExact(name, arg, out))
            return out;
        if (name == "sin" && arg->k == K::Mul && arg->a[0]->k == K::Rat && arg->a[0]->r.sign() < 0)
            return negE(mkFn("sin", negE(arg)));
        if (name == "cos" && arg->k == K::Mul && arg->a[0]->k == K::Rat && arg->a[0]->r.sign() < 0)
            return mkFn("cos", negE(arg));
        if (name == "ln")
        {
            if (isRatV(arg, 1)) return num(0);
            if (isConstN(arg, "e")) return num(1);
            if (arg->k == K::Pow && isConstN(arg->a[0], "e")) return arg->a[1];
        }
        if (name == "abs")
        {
            if (arg->k == K::Rat) return mkRat(Rat(arg->r.n.abs(), arg->r.d));
            if (arg->k == K::Const && (arg->name == "pi" || arg->name == "e" || arg->name == "phi" || arg->name == "tau")) return arg;
            if (arg->k == K::Fn && arg->name == "abs") return arg;
        }
        if ((name == "floor" || name == "ceil" || name == "round") && arg->k == K::Rat)
        {
            const Rat &r = arg->r;
            BI q = r.n / r.d; // truncating
            if (r.sign() < 0 && !r.isInt()) q = q - bi(1); // floor
            if (name == "ceil") q = (r.isInt() ? q : q + bi(1));
            if (name == "round")
            {
                Rat h = r + Rat(bi(1), bi(2));
                BI f = h.n / h.d;
                if (h.sign() < 0 && !h.isInt()) f = f - bi(1);
                q = f;
            }
            return mkRat(Rat(q));
        }
        if ((name == "asin" || name == "atan") && isRatV(arg, 0)) return num(0);
        if (name == "acos" && isRatV(arg, 1)) return num(0);
        if (name == "atan" && isRatV(arg, 1)) return mkMul({mkRat(Rat(bi(1), bi(4))), mkConst("pi")});
        return rawFn(name, arg);
    }

    // ── numeric evaluation ──────────────────────────────────────────────────
    using Cx = std::complex<double>;
    using Env = std::map<std::string, Cx>;
    inline Cx constVal(const std::string &n)
    {
        if (n == "pi") return M_PI;
        if (n == "e") return M_E;
        if (n == "phi") return (1 + std::sqrt(5.0)) / 2;
        if (n == "tau") return 2 * M_PI;
        if (n == "gamma") return 0.5772156649015329;
        if (n == "i") return Cx(0, 1);
        if (n == "inf") return INFINITY;
        if (!n.empty() && n[0] == '~') return strtod(n.c_str() + 1, nullptr);
        return NAN;
    }
    inline Cx evalC(const E &e, const Env &env)
    {
        switch (e->k)
        {
        case K::Rat: return e->r.toDouble();
        case K::Const: return constVal(e->name);
        case K::Sym:
        {
            auto it = env.find(e->name);
            return it == env.end() ? Cx(NAN, 0) : it->second;
        }
        case K::Add:
        {
            Cx s = 0;
            for (auto &c : e->a) s += evalC(c, env);
            return s;
        }
        case K::Mul:
        {
            Cx s = 1;
            for (auto &c : e->a) s *= evalC(c, env);
            return s;
        }
        case K::Pow:
        {
            Cx b = evalC(e->a[0], env), x = evalC(e->a[1], env);
            if (b.imag() == 0 && x.imag() == 0)
            {
                double bb = b.real(), xx = x.real();
                if (bb < 0 && xx != std::floor(xx))
                {
                    // real odd roots
                    if (e->a[1]->k == K::Rat)
                    {
                        uint64_t q;
                        if (biToU64(e->a[1]->r.d, q) && q % 2 == 1)
                            return (e->a[1]->r.n.limbs[0] % 2 ? -1 : 1) * std::pow(-bb, xx);
                    }
                    return std::pow(b, x);
                }
                return std::pow(bb, xx);
            }
            if (b == Cx(0, 0)) return 0;
            return std::pow(b, x);
        }
        case K::Fn:
        {
            Cx v = evalC(e->a[0], env);
            const std::string &n = e->name;
            if (v.imag() == 0)
            {
                double x = v.real();
                if (n == "sin") return std::sin(x);
                if (n == "cos") return std::cos(x);
                if (n == "tan") return std::tan(x);
                if (n == "asin") return std::asin(x);
                if (n == "acos") return std::acos(x);
                if (n == "atan") return std::atan(x);
                if (n == "sinh") return std::sinh(x);
                if (n == "cosh") return std::cosh(x);
                if (n == "tanh") return std::tanh(x);
                if (n == "ln") return x < 0 ? Cx(std::log(-x), M_PI) : Cx(std::log(x));
                if (n == "abs") return std::fabs(x);
                if (n == "floor") return std::floor(x);
                if (n == "ceil") return std::ceil(x);
                if (n == "round") return std::round(x);
                if (n == "sign") return x > 0 ? 1 : x < 0 ? -1 : 0;
                if (n == "gamma") return std::tgamma(x);
            }
            if (n == "sin") return std::sin(v);
            if (n == "cos") return std::cos(v);
            if (n == "tan") return std::tan(v);
            if (n == "sinh") return std::sinh(v);
            if (n == "cosh") return std::cosh(v);
            if (n == "tanh") return std::tanh(v);
            if (n == "ln") return std::log(v);
            if (n == "abs") return std::abs(v);
            return Cx(NAN, 0);
        }
        }
        return NAN;
    }
    inline double evalD(const E &e, const Env &env = {})
    {
        Cx c = evalC(e, env);
        return std::fabs(c.imag()) < 1e-12 * std::max(1.0, std::fabs(c.real())) ? c.real() : NAN;
    }

    // ── substitution / structure ────────────────────────────────────────────
    inline E rebuild(const E &e, std::vector<E> a)
    {
        switch (e->k)
        {
        case K::Add: return mkAdd(std::move(a));
        case K::Mul: return mkMul(std::move(a));
        case K::Pow: return mkPow(a[0], a[1]);
        case K::Fn: return mkFn(e->name, a[0]);
        default: return e;
        }
    }
    inline E subs(const E &e, const std::map<std::string, E> &m)
    {
        if (e->k == K::Sym)
        {
            auto it = m.find(e->name);
            return it == m.end() ? e : it->second;
        }
        if (e->a.empty())
            return e;
        std::vector<E> a;
        for (auto &c : e->a)
            a.push_back(subs(c, m));
        return rebuild(e, std::move(a));
    }

    // expand products over sums, integer powers of sums
    inline E expand(const E &e)
    {
        if (e->a.empty())
            return e;
        std::vector<E> a;
        for (auto &c : e->a)
            a.push_back(expand(c));
        if (e->k == K::Mul)
        {
            std::vector<E> acc = {num(1)};
            for (auto &f : a)
            {
                std::vector<E> next;
                std::vector<E> terms = f->k == K::Add ? f->a : std::vector<E>{f};
                for (auto &x : acc)
                    for (auto &t : terms)
                        next.push_back(mkMul({x, t}));
                acc = std::move(next);
                if (acc.size() > 20000)
                    throw std::runtime_error("expression too large to expand");
            }
            return mkAdd(acc);
        }
        if (e->k == K::Pow && a[1]->k == K::Rat && a[1]->r.isInt() && a[0]->k == K::Add)
        {
            int64_t n;
            if (a[1]->r.toI64(n) && n > 1 && n <= 60)
            {
                E r = a[0];
                for (int64_t i = 1; i < n; i++)
                {
                    std::vector<E> next;
                    std::vector<E> ra = r->k == K::Add ? r->a : std::vector<E>{r};
                    for (auto &x : ra)
                        for (auto &y : a[0]->a)
                            next.push_back(mkMul({x, y}));
                    r = mkAdd(next);
                }
                return r;
            }
        }
        return rebuild(e, std::move(a));
    }

    // ── derivative ──────────────────────────────────────────────────────────
    inline E deriv(const E &e, const std::string &v)
    {
        switch (e->k)
        {
        case K::Rat:
        case K::Const: return num(0);
        case K::Sym: return num(e->name == v ? 1 : 0);
        case K::Add:
        {
            std::vector<E> t;
            for (auto &c : e->a) t.push_back(deriv(c, v));
            return mkAdd(t);
        }
        case K::Mul:
        {
            std::vector<E> sum;
            for (size_t i = 0; i < e->a.size(); i++)
            {
                std::vector<E> f = e->a;
                f[i] = deriv(e->a[i], v);
                sum.push_back(mkMul(f));
            }
            return mkAdd(sum);
        }
        case K::Pow:
        {
            const E &b = e->a[0], &x = e->a[1];
            bool bv = hasSym(b, v), xv = hasSym(x, v);
            if (!bv && !xv) return num(0);
            if (!xv)
                return mkMul({x, mkPow(b, sub(x, num(1))), deriv(b, v)});
            if (!bv)
                return mkMul({e, mkFn("ln", b), deriv(x, v)});
            return mkMul({e, add(mkMul({deriv(x, v), mkFn("ln", b)}), divide(mkMul({x, deriv(b, v)}), b))});
        }
        case K::Fn:
        {
            const E &u = e->a[0];
            E du = deriv(u, v), f;
            const std::string &n = e->name;
            if (n == "sin") f = mkFn("cos", u);
            else if (n == "cos") f = negE(mkFn("sin", u));
            else if (n == "tan") f = add(num(1), mkPow(e, num(2)));
            else if (n == "ln") f = mkPow(u, num(-1));
            else if (n == "sinh") f = mkFn("cosh", u);
            else if (n == "cosh") f = mkFn("sinh", u);
            else if (n == "tanh") f = sub(num(1), mkPow(e, num(2)));
            else if (n == "asin") f = mkPow(sub(num(1), mkPow(u, num(2))), mkRat(Rat(bi(-1), bi(2))));
            else if (n == "acos") f = negE(mkPow(sub(num(1), mkPow(u, num(2))), mkRat(Rat(bi(-1), bi(2)))));
            else if (n == "atan") f = mkPow(add(num(1), mkPow(u, num(2))), num(-1));
            else if (n == "abs") f = divide(u, e);
            else throw std::runtime_error("cannot differentiate " + n);
            return mkMul({f, du});
        }
        }
        return num(0);
    }

    // ── polynomials over expressions ────────────────────────────────────────
    using Poly = std::vector<E>; // coefficient of x^i at index i (no trailing zeros)
    inline void polyTrim(Poly &p)
    {
        while (!p.empty() && isRatV(p.back(), 0)) p.pop_back();
    }
    inline Poly polyAdd(const Poly &a, const Poly &b)
    {
        Poly r(std::max(a.size(), b.size()), num(0));
        for (size_t i = 0; i < a.size(); i++) r[i] = add(r[i], a[i]);
        for (size_t i = 0; i < b.size(); i++) r[i] = add(r[i], b[i]);
        polyTrim(r);
        return r;
    }
    inline Poly polyMul(const Poly &a, const Poly &b)
    {
        if (a.empty() || b.empty()) return {};
        Poly r(a.size() + b.size() - 1, num(0));
        for (size_t i = 0; i < a.size(); i++)
            for (size_t j = 0; j < b.size(); j++)
                r[i + j] = add(r[i + j], mul(a[i], b[j]));
        polyTrim(r);
        return r;
    }
    inline bool toPoly(const E &e, const std::string &v, Poly &out)
    {
        if (!hasSym(e, v))
        {
            out = isRatV(e, 0) ? Poly{} : Poly{e};
            return true;
        }
        switch (e->k)
        {
        case K::Sym: out = {num(0), num(1)}; return true;
        case K::Add:
        {
            Poly acc;
            for (auto &c : e->a)
            {
                Poly p;
                if (!toPoly(c, v, p)) return false;
                acc = polyAdd(acc, p);
            }
            out = acc;
            return true;
        }
        case K::Mul:
        {
            Poly acc = {num(1)};
            for (auto &c : e->a)
            {
                Poly p;
                if (!toPoly(c, v, p)) return false;
                acc = polyMul(acc, p);
            }
            out = acc;
            return true;
        }
        case K::Pow:
        {
            int64_t n;
            if (hasSym(e->a[1], v) || e->a[1]->k != K::Rat || !e->a[1]->r.toI64(n) || n < 0 || n > 400) return false;
            Poly b;
            if (!toPoly(e->a[0], v, b)) return false;
            Poly acc = {num(1)};
            for (int64_t i = 0; i < n; i++) acc = polyMul(acc, b);
            out = acc;
            return true;
        }
        default: return false;
        }
    }
    inline E polyEval(const Poly &p, const E &x)
    {
        E r = num(0);
        for (size_t i = p.size(); i-- > 0;) r = add(mul(r, x), p[i]);
        return r;
    }

    // ── printing ────────────────────────────────────────────────────────────
    enum class Fmt { Uni, Ascii, Latex };
    struct Pr
    {
        std::string s;
        int prec; // 0 add, 1 mul/neg, 2 pow, 3 atom
    };
    inline std::string superscript(const std::string &d)
    {
        static const char *sup[] = {"⁰", "¹", "²", "³", "⁴", "⁵", "⁶", "⁷", "⁸", "⁹"};
        std::string o;
        for (char c : d) o += c == '-' ? "⁻" : sup[c - '0'];
        return o;
    }
    Pr printE(const E &e, Fmt f);
    inline std::string par(const Pr &p, int minPrec, Fmt f)
    {
        if (p.prec >= minPrec) return p.s;
        return f == Fmt::Latex ? "\\left(" + p.s + "\\right)" : "(" + p.s + ")";
    }
    inline int termDegree(const E &t)
    {
        if (t->k == K::Sym) return 1;
        if (t->k == K::Pow && t->a[0]->k == K::Sym && t->a[1]->k == K::Rat && t->a[1]->r.isInt())
        {
            int64_t n;
            if (t->a[1]->r.toI64(n)) return (int)n;
        }
        if (t->k == K::Mul)
        {
            int d = 0;
            for (auto &c : t->a) d += termDegree(c);
            return d;
        }
        if (t->k == K::Fn || t->k == K::Pow || t->k == K::Add)
            return hasSym(t) ? 1 : 0;
        return 0;
    }
    inline Pr printE(const E &e, Fmt f)
    {
        bool lx = f == Fmt::Latex, uni = f == Fmt::Uni;
        switch (e->k)
        {
        case K::Rat:
        {
            const Rat &r = e->r;
            if (r.isInt()) return {r.n.toString(), r.sign() < 0 ? 1 : 3};
            std::string nn = r.n.abs().toString(), dd = r.d.toString(), sg = r.sign() < 0 ? "-" : "";
            if (lx) return {sg + "\\frac{" + nn + "}{" + dd + "}", r.sign() < 0 ? 1 : 3};
            return {sg + nn + "/" + dd, 1};
        }
        case K::Const:
        {
            const std::string &n = e->name;
            if (!n.empty() && n[0] == '~') return {n.substr(1), n.size() > 1 && n[1] == '-' ? 1 : 3};
            if (lx)
            {
                if (n == "pi") return {"\\pi", 3};
                if (n == "phi") return {"\\varphi", 3};
                if (n == "tau") return {"\\tau", 3};
                if (n == "gamma") return {"\\gamma", 3};
                if (n == "inf") return {"\\infty", 3};
                return {n, 3};
            }
            if (uni)
            {
                if (n == "pi") return {"π", 3};
                if (n == "phi") return {"φ", 3};
                if (n == "tau") return {"τ", 3};
                if (n == "gamma") return {"γ", 3};
                if (n == "inf") return {"∞", 3};
            }
            return {n, 3};
        }
        case K::Sym: return {e->name, 3};
        case K::Fn:
        {
            Pr a = printE(e->a[0], f);
            if (lx) return {"\\operatorname{" + e->name + "}\\left(" + a.s + "\\right)", 3};
            return {e->name + "(" + a.s + ")", 3};
        }
        case K::Add:
        {
            std::vector<E> t = e->a;
            bool syms = hasSym(e);
            std::stable_sort(t.begin(), t.end(), [&](const E &x, const E &y)
                             {
                if (syms) { int dx = termDegree(x), dy = termDegree(y); if (dx != dy) return dx > dy; }
                else { bool rx = x->k == K::Rat, ry = y->k == K::Rat; if (rx != ry) return rx; }
                return x->key < y->key; });
            std::string out;
            for (size_t i = 0; i < t.size(); i++)
            {
                Pr p = printE(t[i], f);
                std::string s = p.s;
                bool ng = !s.empty() && s[0] == '-';
                if (i == 0) out = s;
                else out += ng ? " - " + s.substr(1) : " + " + s;
            }
            return {out, 0};
        }
        case K::Pow:
        {
            const E &b = e->a[0], &x = e->a[1];
            if (x->k == K::Rat && x->r.sign() < 0)
            {
                Pr d = printE(mkPow(b, negE(x)), f);
                if (lx) return {"\\frac{1}{" + d.s + "}", 3};
                return {"1/" + par(d, 3, f), 1};
            }
            if (x->k == K::Rat && !x->r.isInt() && x->r.n == bi(1))
            {
                Pr a = printE(b, f);
                uint64_t q = 0;
                biToU64(x->r.d, q);
                if (q == 2)
                {
                    if (lx) return {"\\sqrt{" + a.s + "}", 3};
                    if (uni) return {"√" + (a.prec == 3 && a.s.find('/') == std::string::npos ? a.s : "(" + a.s + ")"), 3};
                    return {"sqrt(" + a.s + ")", 3};
                }
                if (q == 3)
                {
                    if (lx) return {"\\sqrt[3]{" + a.s + "}", 3};
                    if (uni) return {"∛" + (a.prec == 3 && a.s.find('/') == std::string::npos ? a.s : "(" + a.s + ")"), 3};
                    return {"cbrt(" + a.s + ")", 3};
                }
                if (lx) return {"\\sqrt[" + std::to_string(q) + "]{" + a.s + "}", 3};
                return {"root(" + a.s + ", " + std::to_string(q) + ")", 3};
            }
            Pr pb = printE(b, f), px = printE(x, f);
            if (x->k == K::Rat && x->r.isInt() && x->r.sign() > 0 && uni && px.s.size() <= 3 && pb.prec >= 3 && b->k != K::Rat)
                return {pb.s + superscript(px.s), 3};
            if (lx) return {par(pb, 3, f) + "^{" + px.s + "}", 2};
            std::string bs = par(pb, 3, f);
            std::string xs = px.prec >= 3 ? px.s : "(" + px.s + ")";
            return {bs + "^" + xs, 2};
        }
        case K::Mul:
        {
            Rat coef(1);
            std::vector<E> nf, df;
            for (auto &c : e->a)
            {
                if (c->k == K::Rat) coef = c->r;
                else if (c->k == K::Pow && c->a[1]->k == K::Rat && c->a[1]->r.sign() < 0)
                    df.push_back(mkPow(c->a[0], negE(c->a[1])));
                else nf.push_back(c);
            }
            auto rank = [](const E &x) {
                if (x->k == K::Sym || (x->k == K::Pow && x->a[0]->k == K::Sym)) return 0;
                if (x->k == K::Const) return 1;
                if (x->k == K::Add) return 2;
                if (x->k == K::Fn) return 3;
                return 4;
            };
            std::stable_sort(nf.begin(), nf.end(), [&](const E &x, const E &y) { return rank(x) < rank(y); });
            std::stable_sort(df.begin(), df.end(), [&](const E &x, const E &y) { return rank(x) < rank(y); });
            auto join = [&](const std::vector<E> &fs) -> std::string
            {
                std::string out;
                for (size_t i = 0; i < fs.size(); i++)
                {
                    Pr p = printE(fs[i], f);
                    std::string s = par(p, 2, f);
                    if (i == 0) { out = s; continue; }
                    const E &prev = fs[i - 1];
                    bool isSqrt = s.rfind("√", 0) == 0 || s.rfind("∛", 0) == 0 || s.rfind("sqrt", 0) == 0 || s.rfind("cbrt", 0) == 0;
                    auto lettery = [](const E &x)
                    { return x->k == K::Sym || x->k == K::Const || (x->k == K::Pow && (x->a[0]->k == K::Sym || x->a[0]->k == K::Const) && x->a[1]->k == K::Rat && x->a[1]->r.isInt()); };
                    bool impl = uni && lettery(fs[i]) && lettery(prev) && !isSqrt;
                    if (lx) out += " " + s;
                    else if (impl) out += s;
                    else out += uni ? "·" + s : "*" + s;
                }
                return out;
            };
            std::string numr = join(nf), denr = join(df);
            BI cn = coef.n.abs(), cd = coef.d;
            bool negs = coef.sign() < 0;
            bool cnOne = cn == bi(1);
            std::string numS;
            if (!cnOne || nf.empty())
            {
                std::string head = cn.toString();
                if (nf.empty()) numS = head;
                else if (lx) numS = head + " " + numr;
                else if (uni) numS = head + numr; // 2x, 3√2, 2π
                else numS = head + "*" + numr;
                if (uni && !nf.empty())
                {
                    char c0 = numr.empty() ? ' ' : numr[0];
                    if (isdigit((unsigned char)c0) || c0 == '(') numS = head + "·" + numr;
                }
            }
            else numS = numr;
            bool hasDen = !(cd == bi(1)) || !df.empty();
            std::string res;
            if (!hasDen) res = numS;
            else
            {
                std::string dS;
                if (!(cd == bi(1)))
                {
                    dS = cd.toString();
                    if (!df.empty()) dS += (lx ? " " : uni ? "" : "*") + denr;
                }
                else dS = denr;
                if (lx) res = "\\frac{" + numS + "}{" + dS + "}";
                else
                {
                    bool compound = df.size() > 1 || (!df.empty() && !(cd == bi(1)));
                    res = numS + "/" + (compound ? "(" + dS + ")" : dS);
                }
            }
            return {(negs ? "-" : "") + res, 1};
        }
        }
        return {"?", 3};
    }
    inline std::string toStr(const E &e, Fmt f = Fmt::Uni) { return printE(e, f).s; }

    // exact decimal expansion of a rational, with repeating part in parentheses
    inline std::string decimalStr(const Rat &r, int maxDigits = 60)
    {
        std::string out = r.sign() < 0 ? "-" : "";
        BI n = r.n.abs(), d = r.d;
        BI ip = n / d;
        BI rem = n - ip * d;
        out += ip.toString();
        if (rem.isZero()) return out;
        out += ".";
        std::map<std::string, size_t> seen;
        std::string digits;
        while (!rem.isZero() && (int)digits.size() < maxDigits)
        {
            std::string rk = rem.toString();
            auto it = seen.find(rk);
            if (it != seen.end())
            {
                digits.insert(it->second, "(");
                digits += ")";
                return out + digits;
            }
            seen[rk] = digits.size();
            rem = rem * bi(10);
            BI q = rem / d;
            digits += q.toString();
            rem = rem - q * d;
        }
        if (!rem.isZero()) digits += "...";
        return out + digits;
    }

    // ── parsing ─────────────────────────────────────────────────────────────
    struct Parser
    {
        std::string s;
        size_t p = 0;
        explicit Parser(std::string str) : s(std::move(str)) {}
        [[noreturn]] void err(const std::string &m) { throw std::runtime_error("Parse error: " + m + " at position " + std::to_string(p) + " in \"" + s + "\""); }
        void ws() { while (p < s.size() && isspace((unsigned char)s[p])) p++; }
        bool eat(const char *t)
        {
            ws();
            size_t n = strlen(t);
            if (s.compare(p, n, t) == 0) { p += n; return true; }
            return false;
        }
        E parse()
        {
            E e = expr();
            ws();
            if (p < s.size()) err("unexpected '" + std::string(1, s[p]) + "'");
            return e;
        }
        E expr()
        {
            E l = term();
            while (true)
            {
                ws();
                if (eat("+")) l = add(l, term());
                else if (p < s.size() && s[p] == '-') { p++; l = sub(l, term()); }
                else break;
            }
            return l;
        }
        bool startsFactor()
        {
            ws();
            if (p >= s.size()) return false;
            unsigned char c = s[p];
            return isalnum(c) || c == '(' || c == '.' || c == '_' || c >= 0x80;
        }
        E term()
        {
            E l = unary();
            while (true)
            {
                ws();
                if (eat("*") || eat("·") || eat("×")) l = mul(l, unary());
                else if (p < s.size() && s[p] == '/') { p++; l = divide(l, unary()); }
                else if (startsFactor()) l = mul(l, unary());
                else break;
            }
            return l;
        }
        E unary()
        {
            ws();
            if (p < s.size() && s[p] == '-') { p++; return negE(unary()); }
            if (p < s.size() && s[p] == '+') { p++; return unary(); }
            return power();
        }
        E power()
        {
            E b = atom();
            ws();
            if (eat("**") || eat("^"))
            {
                E x = unary();
                return mkPow(b, x);
            }
            return b;
        }
        E atom()
        {
            ws();
            if (p >= s.size()) err("unexpected end");
            unsigned char c = s[p];
            if (isdigit(c) || c == '.')
            {
                size_t st = p;
                while (p < s.size() && (isdigit((unsigned char)s[p]) || s[p] == '.')) p++;
                if (p < s.size() && (s[p] == 'e' || s[p] == 'E') && p + 1 < s.size() && (isdigit((unsigned char)s[p + 1]) || ((s[p + 1] == '-' || s[p + 1] == '+') && p + 2 < s.size() && isdigit((unsigned char)s[p + 2]))))
                {
                    p += 2;
                    while (p < s.size() && isdigit((unsigned char)s[p])) p++;
                }
                std::string t = s.substr(st, p - st);
                if (t[0] == '.') t = "0" + t;
                return mkRat(ratFromString(t));
            }
            if (s.compare(p, 3, "√") == 0)
            {
                p += 3;
                ws();
                return sqrtE(power());
            }
            if (s.compare(p, 3, "∛") == 0)
            {
                p += 3;
                return mkFn("cbrt", power());
            }
            if (s.compare(p, 2, "π") == 0) { p += 2; return mkConst("pi"); }
            if (s.compare(p, 2, "φ") == 0) { p += 2; return mkConst("phi"); }
            if (s.compare(p, 2, "τ") == 0) { p += 2; return mkConst("tau"); }
            if (s.compare(p, 3, "∞") == 0) { p += 3; return mkConst("inf"); }
            if (c == '(')
            {
                p++;
                E e = expr();
                if (!eat(")")) err("expected )");
                return e;
            }
            if (isalpha(c) || c == '_')
            {
                size_t st = p;
                while (p < s.size() && (isalnum((unsigned char)s[p]) || s[p] == '_')) p++;
                std::string id = s.substr(st, p - st);
                ws();
                if (p < s.size() && s[p] == '(')
                {
                    p++;
                    std::vector<E> args;
                    if (!eat(")"))
                    {
                        do args.push_back(expr()); while (eat(","));
                        if (!eat(")")) err("expected )");
                    }
                    if (id == "log" && args.size() == 2) return divide(mkFn("ln", args[1]), mkFn("ln", args[0]));
                    if (id == "log") return divide(mkFn("ln", args.at(0)), mkFn("ln", num(10)));
                    if (id == "log10") return divide(mkFn("ln", args.at(0)), mkFn("ln", num(10)));
                    if (id == "log2") return divide(mkFn("ln", args.at(0)), mkFn("ln", num(2)));
                    if (id == "root" && args.size() == 2) return mkPow(args[0], divide(num(1), args[1]));
                    if (args.size() != 1) err("function " + id + " takes one argument");
                    return mkFn(id == "arcsin" ? "asin" : id == "arccos" ? "acos" : id == "arctan" ? "atan" : id, args[0]);
                }
                if (id == "pi" || id == "PI") return mkConst("pi");
                if (id == "e" || id == "E") return mkConst("e");
                if (id == "phi") return mkConst("phi");
                if (id == "tau") return mkConst("tau");
                if (id == "i") return mkConst("i");
                if (id == "inf" || id == "Infinity" || id == "oo") return mkConst("inf");
                if (id == "gamma") return mkConst("gamma");
                return mkSym(id);
            }
            err(std::string("unexpected '") + (char)c + "'");
        }
    };
    inline E parseExpr(const std::string &str) { return Parser(str).parse(); }

    // ── complex parts ───────────────────────────────────────────────────────
    inline std::pair<E, E> reim(const E &e)
    {
        if (!hasConst(e, "i")) return {e, num(0)};
        switch (e->k)
        {
        case K::Const: return {num(0), num(1)};
        case K::Add:
        {
            std::vector<E> r, m;
            for (auto &c : e->a) { auto p = reim(c); r.push_back(p.first); m.push_back(p.second); }
            return {mkAdd(r), mkAdd(m)};
        }
        case K::Mul:
        {
            std::pair<E, E> acc = {num(1), num(0)};
            for (auto &c : e->a)
            {
                auto p = reim(c);
                acc = {sub(mul(acc.first, p.first), mul(acc.second, p.second)), add(mul(acc.first, p.second), mul(acc.second, p.first))};
            }
            return acc;
        }
        case K::Pow:
        {
            int64_t n;
            if (e->a[1]->k == K::Rat && e->a[1]->r.toI64(n) && std::llabs(n) <= 64)
            {
                auto b = reim(e->a[0]);
                if (n < 0)
                {
                    E den = add(mul(b.first, b.first), mul(b.second, b.second));
                    b = {divide(b.first, den), negE(divide(b.second, den))};
                    n = -n;
                }
                std::pair<E, E> acc = {num(1), num(0)};
                for (int64_t k = 0; k < n; k++)
                    acc = {sub(mul(acc.first, b.first), mul(acc.second, b.second)), add(mul(acc.first, b.second), mul(acc.second, b.first))};
                return acc;
            }
            return {e, num(0)};
        }
        default: return {e, num(0)};
        }
    }

    // ── bytecode (compact postfix) ──────────────────────────────────────────
    // ops: 1 rat(strN,strD) 2 const(str) 3 sym(str) 4 add(n) 5 mul(n) 6 pow 7 fn(str)  ; strings are len-prefixed (varint)
    inline void bcVar(std::string &o, uint64_t v)
    {
        while (v >= 0x80) { o.push_back((char)(v | 0x80)); v >>= 7; }
        o.push_back((char)v);
    }
    inline void bcStr(std::string &o, const std::string &s) { bcVar(o, s.size()); o += s; }
    inline void encode(const E &e, std::string &o)
    {
        for (auto &c : e->a) encode(c, o);
        switch (e->k)
        {
        case K::Rat: o.push_back(1); bcStr(o, e->r.n.toString()); bcStr(o, e->r.d.toString()); break;
        case K::Const: o.push_back(2); bcStr(o, e->name); break;
        case K::Sym: o.push_back(3); bcStr(o, e->name); break;
        case K::Add: o.push_back(4); bcVar(o, e->a.size()); break;
        case K::Mul: o.push_back(5); bcVar(o, e->a.size()); break;
        case K::Pow: o.push_back(6); break;
        case K::Fn: o.push_back(7); bcStr(o, e->name); break;
        }
    }
    inline E decode(const std::string &b)
    {
        size_t p = 0;
        std::vector<E> st;
        auto var = [&]() { uint64_t v = 0; int sh = 0; while (p < b.size()) { unsigned char c = b[p++]; v |= (uint64_t)(c & 0x7f) << sh; if (!(c & 0x80)) break; sh += 7; } return v; };
        auto str = [&]() { uint64_t n = var(); if (p + n > b.size()) throw std::runtime_error("bad bytecode"); std::string s = b.substr(p, n); p += n; return s; };
        auto popN = [&](size_t n) { if (st.size() < n) throw std::runtime_error("bad bytecode"); std::vector<E> v(st.end() - n, st.end()); st.resize(st.size() - n); return v; };
        while (p < b.size())
        {
            int op = (unsigned char)b[p++];
            switch (op)
            {
            case 1: { std::string n = str(), d = str(); st.push_back(mkRat(Rat(BI(n), BI(d)))); break; }
            case 2: st.push_back(mkConst(str())); break;
            case 3: st.push_back(mkSym(str())); break;
            case 4: st.push_back(mkAdd(popN(var()))); break;
            case 5: st.push_back(mkMul(popN(var()))); break;
            case 6: { auto v = popN(2); st.push_back(mkPow(v[0], v[1])); break; }
            case 7: { std::string n = str(); auto v = popN(1); st.push_back(mkFn(n, v[0])); break; }
            default: throw std::runtime_error("bad bytecode");
            }
        }
        if (st.size() != 1) throw std::runtime_error("bad bytecode");
        return st[0];
    }

    // tree description for operation tracking
    inline std::string opName(const E &e)
    {
        switch (e->k)
        {
        case K::Rat: return "rational";
        case K::Const: return "constant";
        case K::Sym: return "symbol";
        case K::Add: return "add";
        case K::Mul: return "mul";
        case K::Pow: return "pow";
        case K::Fn: return "fn:" + e->name;
        }
        return "?";
    }

    // ── solving ─────────────────────────────────────────────────────────────
    struct SolveResult
    {
        std::vector<E> roots;
        bool all = false; // identity: every value works
        bool exact = true;
    };
    inline std::vector<double> realRootsNumeric(const std::vector<double> &c) // c[i]*x^i
    {
        int n = (int)c.size() - 1;
        std::vector<Cx> z(n);
        for (int i = 0; i < n; i++) z[i] = std::pow(Cx(0.4, 0.9), i);
        for (int it = 0; it < 2000; it++)
        {
            double md = 0;
            for (int i = 0; i < n; i++)
            {
                Cx pv = c[n], den = 1;
                for (int k = n - 1; k >= 0; k--) pv = pv * z[i] + c[k];
                for (int j = 0; j < n; j++) if (j != i) den *= (z[i] - z[j]);
                Cx d = pv / (c[n] * den);
                z[i] -= d;
                md = std::max(md, std::abs(d));
            }
            if (md < 1e-15) break;
        }
        std::vector<double> r;
        for (auto &x : z)
            if (std::fabs(x.imag()) < 1e-7 * std::max(1.0, std::abs(x))) r.push_back(x.real());
        std::sort(r.begin(), r.end());
        return r;
    }
    inline double polishRoot(const std::vector<double> &c, double x)
    {
        for (int i = 0; i < 30; i++)
        {
            double f = 0, df = 0;
            for (int k = (int)c.size() - 1; k >= 0; k--) { df = df * x + f; f = f * x + c[k]; }
            if (df == 0) break;
            double nx = x - f / df;
            if (!std::isfinite(nx)) break;
            if (nx == x) break;
            x = nx;
        }
        return x;
    }
    // snap a double that is very close to a short decimal; otherwise keep it as an inexact number
    inline E snapDouble(double x)
    {
        double r = std::round(x * 1e6) / 1e6;
        if (std::fabs(x - r) < 4e-14 * std::max(1.0, std::fabs(x))) return mkRat(ratFromDouble(r));
        return mkApprox(x);
    }
    inline void sortRoots(std::vector<E> &r)
    {
        std::vector<std::pair<double, E>> v;
        for (auto &x : r)
        {
            Cx c = evalC(x, {});
            v.push_back({std::isnan(c.real()) ? 0 : c.real() + 1e-9 * c.imag(), x});
        }
        std::stable_sort(v.begin(), v.end(), [](auto &a, auto &b) { return a.first < b.first; });
        r.clear();
        std::set<std::string> seen;
        for (auto &p : v)
            if (seen.insert(p.second->key).second) r.push_back(p.second);
    }
    inline bool allRat(const Poly &p)
    {
        for (auto &c : p) if (c->k != K::Rat) return false;
        return true;
    }
    inline SolveResult solvePoly(Poly p, bool wantComplex = true)
    {
        SolveResult res;
        polyTrim(p);
        if (p.empty()) { res.all = true; return res; }
        size_t z = 0;
        while (z < p.size() && isRatV(p[z], 0)) z++;
        std::vector<E> roots;
        if (z > 0)
        {
            roots.push_back(num(0));
            p.erase(p.begin(), p.begin() + z);
        }
        int deg = (int)p.size() - 1;
        if (deg == 1)
            roots.push_back(divide(negE(p[0]), p[1]));
        else if (deg == 2)
        {
            E a = p[2], b = p[1], c = p[0];
            E D = sub(mul(b, b), mul(num(4), mul(a, c)));
            E two_a = mul(num(2), a);
            if (isRatV(D, 0)) roots.push_back(divide(negE(b), two_a));
            else
            {
                E sq = sqrtE(D);
                roots.push_back(divide(sub(negE(b), sq), two_a));
                roots.push_back(divide(add(negE(b), sq), two_a));
            }
        }
        else if (deg >= 3)
        {
            if (allRat(p))
            {
                BI lcm = bi(1);
                for (auto &c : p) lcm = (lcm / bgcd(lcm, c->r.d)) * c->r.d;
                std::vector<BI> ic;
                for (auto &c : p) ic.push_back((c->r * Rat(lcm)).n);
                uint64_t a0, an;
                std::vector<Rat> found;
                if (biToU64(ic[0].abs(), a0) && biToU64(ic.back().abs(), an) && a0 > 0 && a0 <= 1000000000000ULL && an <= 1000000000000ULL)
                {
                    auto divisors = [](uint64_t n)
                    {
                        std::vector<uint64_t> d;
                        for (uint64_t i = 1; i * i <= n; i++)
                            if (n % i == 0) { d.push_back(i); if (i * i != n) d.push_back(n / i); }
                        return d;
                    };
                    auto dp = divisors(a0), dq = divisors(an);
                    std::set<std::string> tried;
                    Poly cur = p;
                    for (auto pp : dp)
                        for (auto qq : dq)
                            for (int sg = -1; sg <= 1; sg += 2)
                            {
                                Rat cand(BI((int64_t)pp * sg), BI((int64_t)qq));
                                if (!tried.insert(cand.str()).second) continue;
                                while (cur.size() > 1)
                                {
                                    Rat carry(0);
                                    std::vector<Rat> q(cur.size() - 1);
                                    for (size_t i = cur.size(); i-- > 0;)
                                    {
                                        Rat v = cur[i]->r + carry * cand;
                                        if (i == 0) carry = v;
                                        else { q[i - 1] = v; carry = v; }
                                    }
                                    if (!carry.isZero()) break;
                                    found.push_back(cand);
                                    cur.clear();
                                    for (auto &v : q) cur.push_back(mkRat(v));
                                }
                            }
                    for (auto &r : found) roots.push_back(mkRat(r));
                    p = cur;
                    polyTrim(p);
                    int d2 = (int)p.size() - 1;
                    if (d2 >= 1 && d2 <= 2)
                    {
                        auto sub2 = solvePoly(p, wantComplex);
                        for (auto &r : sub2.roots) roots.push_back(r);
                        p.clear();
                    }
                    else if (d2 == 0)
                        p.clear();
                }
            }
            if (!p.empty() && p.size() > 3)
            {
                std::vector<double> cd;
                bool ok = true;
                for (auto &c : p) { double v = evalD(c); if (std::isnan(v)) ok = false; cd.push_back(v); }
                if (ok)
                {
                    res.exact = false;
                    for (double r : realRootsNumeric(cd)) roots.push_back(snapDouble(polishRoot(cd, r)));
                }
                else
                    throw std::runtime_error("cannot solve polynomial with symbolic coefficients of degree > 2");
            }
        }
        sortRoots(roots);
        res.roots = roots;
        return res;
    }

    // numeric root search for f over [lo,hi]
    inline std::vector<double> numericRoots(const std::function<double(double)> &f, double lo, double hi, int samples = 8001)
    {
        std::vector<double> roots;
        double step = (hi - lo) / (samples - 1);
        double px = lo, pf = f(lo);
        auto addRoot = [&](double r)
        {
            for (double q : roots) if (std::fabs(q - r) < 1e-9 * std::max(1.0, std::fabs(r))) return;
            roots.push_back(r);
        };
        if (pf == 0) addRoot(px);
        for (int i = 1; i < samples; i++)
        {
            double x = lo + step * i, fx = f(x);
            if (std::isfinite(pf) && std::isfinite(fx))
            {
                if (fx == 0) addRoot(x);
                else if ((pf < 0) != (fx < 0) && pf != 0)
                {
                    double a = px, b = x, fa = pf;
                    for (int k = 0; k < 200; k++)
                    {
                        double m = (a + b) / 2, fm = f(m);
                        if (fm == 0) { a = b = m; break; }
                        if ((fa < 0) == (fm < 0)) { a = m; fa = fm; } else b = m;
                        if (b - a < 1e-15 * std::max(1.0, std::fabs(a))) break;
                    }
                    double r = (a + b) / 2;
                    if (std::fabs(f(r)) < 1e-6 * std::max(1.0, std::fabs(pf) + std::fabs(fx))) addRoot(r); // reject poles
                }
            }
            px = x;
            pf = fx;
        }
        std::sort(roots.begin(), roots.end());
        return roots;
    }
} // namespace novac::numc
