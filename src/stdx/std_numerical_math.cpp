// Std.Numerical extras: matrices, number theory, combinatorics, statistics, numeric calculus.
#include <numeric>
#include "numerical_bind.h"

namespace novac::nb
{
    // ── matrices ────────────────────────────────────────────────────────────
    static MatP &mat(Payload &p) { return static_cast<MatP &>(p); }
    Val matOf(int r, int c, std::vector<E> d)
    {
        auto p = std::make_shared<MatP>();
        p->type = "Matrix";
        p->r = r;
        p->c = c;
        p->d = std::move(d);
        return mkObj(p);
    }
    static MatP *getMat(const Val &v) { return dynamic_cast<MatP *>(payloadOf(v, "Matrix")); }
    static E &at(MatP &m, int i, int j) { return m.d[(size_t)i * m.c + j]; }
    static Val matFrom(const Val &arr)
    {
        if (!arr || !arr.isArray() || arr->arr->inner.empty()) throw std::runtime_error("Matrix expects an array of rows");
        std::vector<E> d;
        int r = (int)arr->arr->inner.size(), c = -1;
        for (auto &row : arr->arr->inner)
        {
            if (!row.isArray()) throw std::runtime_error("Matrix rows must be arrays");
            if (c < 0) c = (int)row->arr->inner.size();
            if ((int)row->arr->inner.size() != c) throw std::runtime_error("Matrix rows must all have the same length");
            for (auto &x : row->arr->inner) d.push_back(toE(x));
        }
        return matOf(r, c, d);
    }
    static MatP mulMat(const MatP &a, const MatP &b)
    {
        if (a.c != b.r) throw std::runtime_error("matrix size mismatch for multiplication");
        MatP m;
        m.r = a.r;
        m.c = b.c;
        m.d.assign((size_t)m.r * m.c, num(0));
        for (int i = 0; i < a.r; i++)
            for (int j = 0; j < b.c; j++)
            {
                std::vector<E> t;
                for (int k = 0; k < a.c; k++) t.push_back(mul(a.d[(size_t)i * a.c + k], b.d[(size_t)k * b.c + j]));
                m.d[(size_t)i * m.c + j] = mkAdd(t);
            }
        return m;
    }
    static MatP identity(int n)
    {
        MatP m;
        m.r = m.c = n;
        m.d.assign((size_t)n * n, num(0));
        for (int i = 0; i < n; i++) m.d[(size_t)i * n + i] = num(1);
        return m;
    }
    static bool matHasSym(const MatP &m) { for (auto &e : m.d) if (hasSym(e)) return true; return false; }
    static E detLaplace(const std::vector<E> &d, int n)
    {
        if (n == 1) return d[0];
        if (n == 2) return sub(mul(d[0], d[3]), mul(d[1], d[2]));
        std::vector<E> terms;
        for (int j = 0; j < n; j++)
        {
            if (isRatV(d[j], 0)) continue;
            std::vector<E> minor;
            for (int i = 1; i < n; i++)
                for (int k = 0; k < n; k++)
                    if (k != j) minor.push_back(d[(size_t)i * n + k]);
            E t = mul(d[j], detLaplace(minor, n - 1));
            terms.push_back(j % 2 ? negE(t) : t);
        }
        return mkAdd(terms);
    }
    static E detOf(const MatP &m)
    {
        if (m.r != m.c) throw std::runtime_error("determinant needs a square matrix");
        int n = m.r;
        if (matHasSym(m))
        {
            if (n > 7) throw std::runtime_error("symbolic determinant limited to 7x7");
            return expand(detLaplace(m.d, n));
        }
        auto a = m.d;
        E det = num(1);
        for (int c = 0; c < n; c++)
        {
            int p = c;
            while (p < n && isRatV(a[(size_t)p * n + c], 0)) p++;
            if (p == n) return num(0);
            if (p != c) { for (int j = 0; j < n; j++) std::swap(a[(size_t)p * n + j], a[(size_t)c * n + j]); det = negE(det); }
            E pv = a[(size_t)c * n + c];
            det = mul(det, pv);
            for (int i = c + 1; i < n; i++)
            {
                E f = divide(a[(size_t)i * n + c], pv);
                if (isRatV(f, 0)) continue;
                for (int j = c; j < n; j++) a[(size_t)i * n + j] = sub(a[(size_t)i * n + j], mul(f, a[(size_t)c * n + j]));
            }
        }
        return det;
    }
    // Gauss-Jordan on [A | B]; returns rank, transforms in place
    static int gaussJordan(std::vector<std::vector<E>> &M, int cols)
    {
        int rows = (int)M.size(), rank = 0;
        for (int c = 0; c < cols && rank < rows; c++)
        {
            int p = rank;
            while (p < rows && isRatV(M[p][c], 0)) p++;
            if (p == rows) continue;
            std::swap(M[p], M[rank]);
            E pv = M[rank][c];
            for (auto &x : M[rank]) x = divide(x, pv);
            for (int i = 0; i < rows; i++)
                if (i != rank && !isRatV(M[i][c], 0))
                {
                    E f = M[i][c];
                    for (size_t j = 0; j < M[i].size(); j++) M[i][j] = sub(M[i][j], mul(f, M[rank][j]));
                }
            rank++;
        }
        return rank;
    }
    static std::string matStr(const MatP &m)
    {
        std::vector<std::string> cells;
        size_t w = 0;
        auto ulen = [](const std::string &s) { size_t len = 0; for (unsigned char ch : s) if ((ch & 0xC0) != 0x80) len++; return len; };
        for (auto &e : m.d) { cells.push_back(toStr(e)); w = std::max(w, ulen(cells.back())); }
        std::string out;
        for (int i = 0; i < m.r; i++)
        {
            std::string line = m.r == 1 ? "[ " : i == 0 ? "⎡ " : i == m.r - 1 ? "⎣ " : "⎢ ";
            for (int j = 0; j < m.c; j++)
            {
                std::string s = cells[(size_t)i * m.c + j];
                size_t len = ulen(s);
                line += std::string(w > len ? w - len : 0, ' ') + s + (j + 1 < m.c ? "  " : "");
            }
            line += m.r == 1 ? " ]" : i == 0 ? " ⎤" : i == m.r - 1 ? " ⎦" : " ⎥";
            out += line;
            if (i + 1 < m.r) out += "\n";
        }
        return out;
    }
    template <class F>
    static void mdef(const char *name, bool prop, F f)
    {
        methods("Matrix")[name] = MEntry{[f](const std::shared_ptr<Payload> &pp, ValVec &a, std::shared_ptr<Scope> cs) -> Val
                                         { return guard([&]() -> Val { return f(mat(*pp), a, cs); }); },
                                         prop};
    }
    static Val nested(const MatP &m, bool numbers)
    {
        ValVec rows;
        for (int i = 0; i < m.r; i++)
        {
            ValVec r;
            for (int j = 0; j < m.c; j++) r.push_back(numbers ? nova_num(evalD(m.d[(size_t)i * m.c + j])) : V(m.d[(size_t)i * m.c + j]));
            rows.push_back(nova_arr(r));
        }
        return nova_arr(rows);
    }
    static void defineMatrix()
    {
        mdef("rows", true, [](MatP &m, ValVec &, auto) { return nova_num(m.r); });
        mdef("cols", true, [](MatP &m, ValVec &, auto) { return nova_num(m.c); });
        mdef("type", true, [](MatP &, ValVec &, auto) { return nova_str("Std.Numerical.Matrix"); });
        mdef("isSquare", true, [](MatP &m, ValVec &, auto) { return nova_bool(m.r == m.c); });
        mdef("get", false, [](MatP &m, ValVec &a, auto) { int i = (int)a.at(0).asNumber(), j = (int)a.at(1).asNumber(); if (i < 0 || j < 0 || i >= m.r || j >= m.c) throw std::runtime_error("matrix index out of range"); return V(at(m, i, j)); });
        mdef("row", false, [](MatP &m, ValVec &a, auto) { int i = (int)a.at(0).asNumber(); if (i < 0 || i >= m.r) throw std::runtime_error("row out of range"); ValVec o; for (int j = 0; j < m.c; j++) o.push_back(V(at(m, i, j))); return nova_arr(o); });
        mdef("col", false, [](MatP &m, ValVec &a, auto) { int j = (int)a.at(0).asNumber(); if (j < 0 || j >= m.c) throw std::runtime_error("column out of range"); ValVec o; for (int i = 0; i < m.r; i++) o.push_back(V(at(m, i, j))); return nova_arr(o); });
        mdef("toArray", false, [](MatP &m, ValVec &, auto) { return nested(m, false); });
        mdef("toNumbers", false, [](MatP &m, ValVec &, auto) { return nested(m, true); });
        auto transposeFn = [](MatP &m, ValVec &, auto) { std::vector<E> d((size_t)m.r * m.c); for (int i = 0; i < m.r; i++) for (int j = 0; j < m.c; j++) d[(size_t)j * m.r + i] = at(m, i, j); return matOf(m.c, m.r, d); };
        mdef("transpose", false, transposeFn);
        mdef("T", true, transposeFn);
        mdef("det", false, [](MatP &m, ValVec &, auto) { return V(detOf(m)); });
        mdef("trace", false, [](MatP &m, ValVec &, auto) { if (m.r != m.c) throw std::runtime_error("trace needs a square matrix"); std::vector<E> t; for (int i = 0; i < m.r; i++) t.push_back(at(m, i, i)); return V(mkAdd(t)); });
        mdef("rank", false, [](MatP &m, ValVec &, auto) { std::vector<std::vector<E>> M(m.r, std::vector<E>(m.c)); for (int i = 0; i < m.r; i++) for (int j = 0; j < m.c; j++) M[i][j] = at(m, i, j); return nova_num(gaussJordan(M, m.c)); });
        mdef("inverse", false, [](MatP &m, ValVec &, auto)
             {
            if (m.r != m.c) throw std::runtime_error("inverse needs a square matrix");
            int n = m.r;
            std::vector<std::vector<E>> M(n, std::vector<E>(2 * n, num(0)));
            for (int i = 0; i < n; i++) { for (int j = 0; j < n; j++) M[i][j] = at(m, i, j); M[i][n + i] = num(1); }
            if (gaussJordan(M, n) < n) throw std::runtime_error("matrix is singular");
            std::vector<E> d;
            for (int i = 0; i < n; i++) for (int j = 0; j < n; j++) d.push_back(M[i][n + j]);
            return matOf(n, n, d); });
        mdef("pow", false, [](MatP &m, ValVec &a, auto)
             {
            if (m.r != m.c) throw std::runtime_error("power needs a square matrix");
            int n = (int)a.at(0).asNumber();
            if (n < 0) throw std::runtime_error("negative matrix powers: use inverse().pow(n)");
            MatP r = identity(m.r), b = m;
            while (n) { if (n & 1) r = mulMat(r, b); b = mulMat(b, b); n >>= 1; }
            return matOf(r.r, r.c, r.d); });
        mdef("solve", false, [](MatP &m, ValVec &a, auto)
             {
            if (m.r != m.c) throw std::runtime_error("solve needs a square matrix");
            std::vector<E> b = eList(a.at(0));
            if ((int)b.size() != m.r) throw std::runtime_error("right-hand side has the wrong length");
            int n = m.r;
            std::vector<std::vector<E>> M(n, std::vector<E>(n + 1));
            for (int i = 0; i < n; i++) { for (int j = 0; j < n; j++) M[i][j] = at(m, i, j); M[i][n] = b[i]; }
            if (gaussJordan(M, n) < n) throw std::runtime_error("matrix is singular");
            ValVec o;
            for (int i = 0; i < n; i++) o.push_back(V(M[i][n]));
            return nova_arr(o); });
        mdef("charPoly", false, [](MatP &m, ValVec &, auto)
             {
            if (m.r != m.c) throw std::runtime_error("needs a square matrix");
            MatP t = m;
            E lam = mkSym("lambda");
            for (int i = 0; i < m.r; i++) at(t, i, i) = sub(at(t, i, i), lam);
            return V(detOf(t)); });
        mdef("eigenvalues", false, [](MatP &m, ValVec &, auto)
             {
            if (m.r != m.c) throw std::runtime_error("needs a square matrix");
            MatP t = m;
            E lam = mkSym("lambda");
            for (int i = 0; i < m.r; i++) at(t, i, i) = sub(at(t, i, i), lam);
            Poly p;
            if (!toPoly(detOf(t), "lambda", p)) throw std::runtime_error("cannot compute eigenvalues");
            auto r = solvePoly(p);
            return setOf(r.roots, false, r.exact); });
        mdef("add", false, [](MatP &m, ValVec &a, auto) { MatP *o = getMat(a.at(0)); if (!o || o->r != m.r || o->c != m.c) throw std::runtime_error("matrix size mismatch"); std::vector<E> d; for (size_t i = 0; i < m.d.size(); i++) d.push_back(add(m.d[i], o->d[i])); return matOf(m.r, m.c, d); });
        mdef("sub", false, [](MatP &m, ValVec &a, auto) { MatP *o = getMat(a.at(0)); if (!o || o->r != m.r || o->c != m.c) throw std::runtime_error("matrix size mismatch"); std::vector<E> d; for (size_t i = 0; i < m.d.size(); i++) d.push_back(sub(m.d[i], o->d[i])); return matOf(m.r, m.c, d); });
        mdef("mul", false, [](MatP &m, ValVec &a, auto)
             {
            if (MatP *o = getMat(a.at(0))) { MatP r = mulMat(m, *o); return matOf(r.r, r.c, r.d); }
            E s = toE(a.at(0)); std::vector<E> d; for (auto &x : m.d) d.push_back(mul(x, s)); return matOf(m.r, m.c, d); });
        mdef("toString", false, [](MatP &m, ValVec &, auto) { return nova_str(matStr(m)); });

        auto t = std::make_shared<ValMap>();
        (*t)["prop:get"] = NovaValue::makeNative([](ValVec a, auto) -> Val
                                                 {
            Payload *raw = payloadOf(a[0]);
            std::string key = a[1].asString();
            if (key == "__p") return a[0]->obj->get(key);
            auto &m = methods("Matrix");
            auto it = m.find(key);
            if (!raw || it == m.end()) return Val(nullptr);
            auto p = payloadShared(a[0]);
            MFn fn = it->second.fn;
            if (it->second.prop) { ValVec none; return fn(p, none, nullptr); }
            return NovaValue::makeNative([p, fn](ValVec x, auto cs) -> Val { return fn(p, x, cs); }, key); }, "prop:get");
        (*t)["cast:string"] = NovaValue::makeNative([](ValVec a, auto) -> Val { MatP *m = getMat(a[0]); return nova_str(m ? matStr(*m) : "?"); }, "toString");
        (*t)["iter"] = NovaValue::makeNative([](ValVec a, auto) -> Val { MatP *m = getMat(a[0]); return nested(*m, false); }, "iter");
        for (const char *op : {"+", "-", "*", "==", "!=", "**"})
        {
            std::string o = op;
            Val h = NovaValue::makeNative([o](ValVec a, auto) -> Val
                                          { return guard([&]() -> Val {
                if (o == "+" && ((a[0] && a[0].isString()) || (a[1] && a[1].isString())))
                {
                    auto asS = [](const Val &v) { MatP *m = getMat(v); return m ? matStr(*m) : (v ? v.asString() : std::string()); };
                    return nova_str(asS(a[0]) + asS(a[1]));
                }
                MatP *x = getMat(a[0]), *y = getMat(a[1]);
                if (o == "==" || o == "!=")
                {
                    bool eq = x && y && x->r == y->r && x->c == y->c;
                    if (eq) for (size_t i = 0; i < x->d.size(); i++) if (x->d[i]->key != y->d[i]->key) eq = false;
                    return nova_bool(o == "==" ? eq : !eq);
                }
                if (o == "**")
                {
                    if (!x) throw std::runtime_error("matrix power needs a matrix base");
                    ValVec ar = {a[1]};
                    return methods("Matrix")["pow"].fn(payloadShared(a[0]), ar, nullptr);
                }
                if (x && y)
                {
                    ValVec ar = {a[1]};
                    return methods("Matrix")[o == "+" ? "add" : o == "-" ? "sub" : "mul"].fn(payloadShared(a[0]), ar, nullptr);
                }
                MatP *m = x ? x : y;
                E s = toE(x ? a[1] : a[0]);
                std::vector<E> d;
                for (auto &e : m->d)
                {
                    if (o == "*") d.push_back(mul(e, s));
                    else if (o == "+") d.push_back(add(e, s));
                    else d.push_back(x ? sub(e, s) : sub(s, e));
                }
                return matOf(m->r, m->c, d); }); }, "binary:" + o);
            (*t)["binary:" + o] = h;
            (*t)["rbinary:" + o] = h;
        }
        overloadTablesRef()["Matrix"] = t;
    }

    // ── number theory ───────────────────────────────────────────────────────
    static uint64_t u64(const Val &v)
    {
        BI b = toBI(v);
        uint64_t u;
        if (!biToU64(b.abs(), u)) throw std::runtime_error("number too large for this function (limit 2^64)");
        return u;
    }
    static int64_t i64(const Val &v)
    {
        BI b = toBI(v);
        uint64_t u;
        if (!biToU64(b.abs(), u) || u > (uint64_t)INT64_MAX) throw std::runtime_error("number too large for this function");
        return b.negative ? -(int64_t)u : (int64_t)u;
    }
    static uint64_t mulmod(uint64_t a, uint64_t b, uint64_t m) { return (uint64_t)((unsigned __int128)a * b % m); }
    static uint64_t powmod(uint64_t b, uint64_t e, uint64_t m)
    {
        uint64_t r = 1 % m;
        b %= m;
        while (e) { if (e & 1) r = mulmod(r, b, m); b = mulmod(b, b, m); e >>= 1; }
        return r;
    }
    static uint64_t rho(uint64_t n)
    {
        if (n % 2 == 0) return 2;
        for (uint64_t c = 1;; c++)
        {
            uint64_t x = 2, y = 2, d = 1;
            auto f = [&](uint64_t v) { return (mulmod(v, v, n) + c) % n; };
            while (d == 1)
            {
                x = f(x);
                y = f(f(y));
                d = std::gcd(x > y ? x - y : y - x, n);
            }
            if (d != n) return d;
        }
    }
    static void factorU(uint64_t n, std::vector<uint64_t> &out)
    {
        if (n < 2) return;
        for (uint64_t p : {2ULL, 3ULL, 5ULL, 7ULL, 11ULL, 13ULL, 17ULL, 19ULL, 23ULL, 29ULL, 31ULL, 37ULL})
            while (n % p == 0) { out.push_back(p); n /= p; }
        if (n == 1) return;
        if (isPrimeU(n)) { out.push_back(n); return; }
        uint64_t d = rho(n);
        factorU(d, out);
        factorU(n / d, out);
    }
    static Val numU(uint64_t v) { return v < (1ULL << 53) ? nova_num((double)v) : NovaValue::makeBigInt(biFromU64(v)); }
    static BI factorialBI(int64_t n)
    {
        if (n < 0 || n > 20000) throw std::runtime_error("factorial argument must be between 0 and 20000");
        BI r = bi(1);
        for (int64_t i = 2; i <= n; i++) r = r * bi(i);
        return r;
    }
    static std::vector<double> nums(const Val &arr)
    {
        if (!arr || !arr.isArray()) throw std::runtime_error("expected an array of numbers");
        std::vector<double> o;
        for (auto &x : arr->arr->inner)
        {
            if (isValue(x)) o.push_back(evalD(toE(x)));
            else o.push_back(x.asNumber());
        }
        return o;
    }
    static bool anyValue(const Val &arr)
    {
        if (arr && arr.isArray()) for (auto &x : arr->arr->inner) if (isValue(x)) return true;
        return false;
    }

    void regMath(StdCtx &c, Val N)
    {
        (void)c;
        defineMatrix();
        auto D = [&](const char *name, NativeFn f) { sx::def(N, name, [f](ValVec a, auto cs) -> Val { return guard([&]() -> Val { return f(std::move(a), cs); }); }); };
        D("Matrix", [](ValVec a, auto) -> Val { return matFrom(a.empty() ? Val() : a[0]); });
        D("Identity", [](ValVec a, auto) -> Val { MatP m = identity((int)sx::num(a, 0, 2)); return matOf(m.r, m.c, m.d); });
        D("Zeros", [](ValVec a, auto) -> Val { int r = (int)sx::num(a, 0, 2), cc = (int)sx::num(a, 1, r); return matOf(r, cc, std::vector<E>((size_t)r * cc, num(0))); });

        // number theory
        D("IsPrime", [](ValVec a, auto) -> Val { BI b = toBI(a.at(0)); uint64_t u; return nova_bool(!b.negative && biToU64(b, u) && isPrimeU(u)); });
        D("NextPrime", [](ValVec a, auto) -> Val { uint64_t n = u64(a.at(0)) + 1; while (!isPrimeU(n)) n++; return numU(n); });
        D("PrevPrime", [](ValVec a, auto) -> Val { uint64_t n = u64(a.at(0)); if (n <= 2) return nova_null(); n--; while (!isPrimeU(n)) n--; return numU(n); });
        D("PrimeFactors", [](ValVec a, auto) -> Val { std::vector<uint64_t> f; factorU(u64(a.at(0)), f); std::sort(f.begin(), f.end()); ValVec o; for (auto p : f) o.push_back(numU(p)); return nova_arr(o); });
        D("Factorize", [](ValVec a, auto) -> Val
          {
            std::vector<uint64_t> f;
            factorU(u64(a.at(0)), f);
            std::sort(f.begin(), f.end());
            ValVec o;
            for (size_t i = 0; i < f.size();)
            {
                size_t j = i;
                while (j < f.size() && f[j] == f[i]) j++;
                Val pair = NovaValue::makeObject();
                pair->obj->set("prime", numU(f[i]));
                pair->obj->set("exp", nova_num((double)(j - i)));
                o.push_back(pair);
                i = j;
            }
            return nova_arr(o); });
        D("Primes", [](ValVec a, auto) -> Val
          {
            int64_t n = i64(a.at(0));
            if (n > 50000000) throw std::runtime_error("Primes limit is 50,000,000");
            std::vector<bool> s((size_t)std::max<int64_t>(n + 1, 2), true);
            ValVec o;
            for (int64_t i = 2; i <= n; i++)
            {
                if (!s[i]) continue;
                o.push_back(nova_num((double)i));
                for (int64_t j = i * i; j <= n; j += i) s[j] = false;
            }
            return nova_arr(o); });
        D("Gcd", [](ValVec a, auto) -> Val { BI g = bi(0); ValVec xs = (a.size() == 1 && a[0].isArray()) ? a[0]->arr->inner : a; for (auto &x : xs) g = bgcd(g, toBI(x)); return outBI(g); });
        D("Lcm", [](ValVec a, auto) -> Val { BI l = bi(1); ValVec xs = (a.size() == 1 && a[0].isArray()) ? a[0]->arr->inner : a; for (auto &x : xs) { BI b = toBI(x).abs(); if (b.isZero()) return nova_num(0); l = (l / bgcd(l, b)) * b; } return outBI(l); });
        D("Totient", [](ValVec a, auto) -> Val { std::vector<uint64_t> f; uint64_t n = u64(a.at(0)); factorU(n, f); std::sort(f.begin(), f.end()); f.erase(std::unique(f.begin(), f.end()), f.end()); uint64_t r = n; for (auto p : f) r = r / p * (p - 1); return numU(r); });
        D("Divisors", [](ValVec a, auto) -> Val
          {
            uint64_t n = u64(a.at(0));
            std::vector<uint64_t> f;
            factorU(n, f);
            std::vector<uint64_t> d = {1};
            std::sort(f.begin(), f.end());
            for (size_t i = 0; i < f.size();)
            {
                size_t j = i;
                while (j < f.size() && f[j] == f[i]) j++;
                size_t cur = d.size();
                uint64_t pw = 1;
                for (size_t k = i; k < j; k++) { pw *= f[i]; for (size_t t = 0; t < cur; t++) d.push_back(d[t] * pw); }
                i = j;
            }
            std::sort(d.begin(), d.end());
            ValVec o;
            for (auto x : d) o.push_back(numU(x));
            return nova_arr(o); });
        D("Fibonacci", [](ValVec a, auto) -> Val
          {
            int64_t n = i64(a.at(0));
            if (n < 0 || n > 100000) throw std::runtime_error("Fibonacci argument must be 0..100000");
            BI x = bi(0), y = bi(1);
            for (int64_t i = 0; i < n; i++) { BI t = x + y; x = y; y = t; }
            return outBI(x); });
        D("Factorial", [](ValVec a, auto) -> Val { return outBI(factorialBI(i64(a.at(0)))); });
        D("Binomial", [](ValVec a, auto) -> Val
          {
            int64_t n = i64(a.at(0)), k = i64(a.at(1));
            if (k < 0 || k > n) return nova_num(0);
            k = std::min(k, n - k);
            BI r = bi(1);
            for (int64_t i = 1; i <= k; i++) r = (r * bi(n - k + i)) / bi(i);
            return outBI(r); });
        D("Permutations", [](ValVec a, auto) -> Val
          {
            int64_t n = i64(a.at(0)), k = a.size() > 1 ? i64(a[1]) : n;
            if (k < 0 || k > n) return nova_num(0);
            BI r = bi(1);
            for (int64_t i = 0; i < k; i++) r = r * bi(n - i);
            return outBI(r); });
        D("ModPow", [](ValVec a, auto) -> Val { uint64_t m = u64(a.at(2)); if (m == 0) throw std::runtime_error("modulus must be positive"); return numU(powmod(u64(a.at(0)), u64(a.at(1)), m)); });
        D("ModInverse", [](ValVec a, auto) -> Val
          {
            int64_t x = i64(a.at(0)), m = i64(a.at(1));
            if (m <= 0) throw std::runtime_error("modulus must be positive");
            int64_t r0 = m, r1 = ((x % m) + m) % m, t0 = 0, t1 = 1;
            while (r1 != 0) { int64_t q = r0 / r1; int64_t tmp = r0 - q * r1; r0 = r1; r1 = tmp; tmp = t0 - q * t1; t0 = t1; t1 = tmp; }
            if (r0 != 1) return nova_null();
            return nova_num((double)(((t0 % m) + m) % m)); });
        D("IsSquare", [](ValVec a, auto) -> Val { E e = toE(a.at(0)); return nova_bool(inGroup("Square", e)); });
        D("Digits", [](ValVec a, auto) -> Val
          {
            BI n = toBI(a.at(0)).abs();
            int base = (int)sx::num(a, 1, 10);
            if (base < 2 || base > 36) throw std::runtime_error("base must be 2..36");
            std::vector<int> d;
            if (n.isZero()) d.push_back(0);
            BI b = bi(base);
            while (!n.isZero()) { BI r = n % b; uint64_t u; biToU64(r, u); d.push_back((int)u); n = n / b; }
            std::reverse(d.begin(), d.end());
            ValVec o;
            for (int x : d) o.push_back(nova_num(x));
            return nova_arr(o); });
        D("Collatz", [](ValVec a, auto) -> Val { uint64_t n = u64(a.at(0)); if (n == 0) throw std::runtime_error("Collatz needs n >= 1"); double steps = 0; while (n != 1 && steps < 1e7) { n = n % 2 ? 3 * n + 1 : n / 2; steps++; } return nova_num(steps); });

        // rounding / approximation
        D("Round", [](ValVec a, auto) -> Val
          {
            E e = toE(a.at(0));
            int digits = (int)sx::num(a, 1, 0);
            Rat r;
            if (e->k == K::Rat) r = e->r;
            else { double d = evalD(e); if (std::isnan(d)) throw std::runtime_error("cannot round a symbolic value"); r = ratFromDouble(d); }
            Rat scale = ratPow(Rat(10), digits);
            Rat x = r * scale + Rat(bi(1), bi(2));
            BI q = x.n / x.d;
            if (x.sign() < 0 && !x.isInt()) q = q - bi(1);
            return V(mkRat(Rat(q) / scale)); });
        D("Approximate", [](ValVec a, auto) -> Val
          {
            E e = toE(a.at(0));
            double x = evalD(e);
            double maxDen = sx::num(a, 1, 1000);
            if (std::isnan(x)) throw std::runtime_error("cannot approximate a symbolic value");
            double ax = std::fabs(x), h0 = 0, h1 = 1, k0 = 1, k1 = 0, r = ax;
            double bh = std::round(ax), bk = 1;
            for (int i = 0; i < 64; i++)
            {
                double f = std::floor(r), h2 = f * h1 + h0, k2 = f * k1 + k0;
                if (k2 > maxDen) break;
                h0 = h1; h1 = h2; k0 = k1; k1 = k2;
                bh = h1; bk = k1;
                if (r - f < 1e-15) break;
                r = 1 / (r - f);
            }
            return V(mkRat(Rat(BI((int64_t)(x < 0 ? -bh : bh)), BI((int64_t)bk)))); });

        // statistics
        D("Sum", [](ValVec a, auto) -> Val
          {
            if (anyValue(a.at(0))) { std::vector<E> t = eList(a[0]); return V(mkAdd(t)); }
            double s = 0; for (double x : nums(a[0])) s += x; return nova_num(s); });
        D("Product", [](ValVec a, auto) -> Val
          {
            if (anyValue(a.at(0))) { std::vector<E> t = eList(a[0]); return V(mkMul(t)); }
            double s = 1; for (double x : nums(a[0])) s *= x; return nova_num(s); });
        D("Mean", [](ValVec a, auto) -> Val
          {
            if (anyValue(a.at(0))) { std::vector<E> t = eList(a[0]); return V(divide(mkAdd(t), num((int64_t)t.size()))); }
            auto v = nums(a[0]); if (v.empty()) throw std::runtime_error("Mean of an empty array");
            double s = 0; for (double x : v) s += x; return nova_num(s / v.size()); });
        D("ExactMean", [](ValVec a, auto) -> Val { std::vector<E> t = eList(a.at(0)); if (t.empty()) throw std::runtime_error("empty array"); return V(divide(mkAdd(t), num((int64_t)t.size()))); });
        D("Median", [](ValVec a, auto) -> Val { auto v = nums(a.at(0)); if (v.empty()) throw std::runtime_error("Median of an empty array"); std::sort(v.begin(), v.end()); size_t n = v.size(); return nova_num(n % 2 ? v[n / 2] : (v[n / 2 - 1] + v[n / 2]) / 2); });
        D("Mode", [](ValVec a, auto) -> Val
          {
            auto v = nums(a.at(0));
            std::map<double, int> cnt; int best = 0;
            for (double x : v) best = std::max(best, ++cnt[x]);
            ValVec o;
            for (auto &kv : cnt) if (kv.second == best) o.push_back(nova_num(kv.first));
            return o.size() == 1 ? o[0] : nova_arr(o); });
        auto variance = [](ValVec &a) -> double
        {
            auto v = nums(a.at(0));
            bool sample = a.size() > 1 && a[1] && (a[1].isBool() ? a[1].asBool() : sx::optBool(a[1], "sample", false));
            if (v.size() < (sample ? 2u : 1u)) throw std::runtime_error("not enough values");
            double m = 0; for (double x : v) m += x; m /= v.size();
            double s = 0; for (double x : v) s += (x - m) * (x - m);
            return s / (v.size() - (sample ? 1 : 0));
        };
        D("Variance", [variance](ValVec a, auto) -> Val { return nova_num(variance(a)); });
        D("StdDev", [variance](ValVec a, auto) -> Val { return nova_num(std::sqrt(variance(a))); });
        D("Min", [](ValVec a, auto) -> Val { auto v = nums(a.at(0)); if (v.empty()) return nova_null(); return nova_num(*std::min_element(v.begin(), v.end())); });
        D("Max", [](ValVec a, auto) -> Val { auto v = nums(a.at(0)); if (v.empty()) return nova_null(); return nova_num(*std::max_element(v.begin(), v.end())); });
        D("Percentile", [](ValVec a, auto) -> Val
          {
            auto v = nums(a.at(0));
            double p = sx::num(a, 1, 50);
            if (v.empty()) throw std::runtime_error("empty array");
            std::sort(v.begin(), v.end());
            double idx = p / 100 * (v.size() - 1);
            size_t lo = (size_t)std::floor(idx), hi = (size_t)std::ceil(idx);
            return nova_num(v[lo] + (v[hi] - v[lo]) * (idx - lo)); });
        D("Correlation", [](ValVec a, auto) -> Val
          {
            auto x = nums(a.at(0)), y = nums(a.at(1));
            if (x.size() != y.size() || x.size() < 2) throw std::runtime_error("need two arrays of equal length >= 2");
            double mx = 0, my = 0; for (size_t i = 0; i < x.size(); i++) { mx += x[i]; my += y[i]; } mx /= x.size(); my /= y.size();
            double sxy = 0, sxx = 0, syy = 0;
            for (size_t i = 0; i < x.size(); i++) { sxy += (x[i] - mx) * (y[i] - my); sxx += (x[i] - mx) * (x[i] - mx); syy += (y[i] - my) * (y[i] - my); }
            return nova_num(sxy / std::sqrt(sxx * syy)); });
        D("LinearRegression", [](ValVec a, auto) -> Val
          {
            auto x = nums(a.at(0)), y = nums(a.at(1));
            if (x.size() != y.size() || x.size() < 2) throw std::runtime_error("need two arrays of equal length >= 2");
            double n = x.size(), mx = 0, my = 0; for (size_t i = 0; i < x.size(); i++) { mx += x[i]; my += y[i]; } mx /= n; my /= n;
            double sxy = 0, sxx = 0, syy = 0;
            for (size_t i = 0; i < x.size(); i++) { sxy += (x[i] - mx) * (y[i] - my); sxx += (x[i] - mx) * (x[i] - mx); syy += (y[i] - my) * (y[i] - my); }
            double slope = sxy / sxx, icpt = my - slope * mx;
            Val o = NovaValue::makeObject();
            o->obj->set("slope", nova_num(slope));
            o->obj->set("intercept", nova_num(icpt));
            o->obj->set("r2", nova_num(syy == 0 ? 1 : sxy * sxy / (sxx * syy)));
            return o; });

        // numeric calculus on Nova functions
        auto callNum = [](const Val &fn, double x, std::shared_ptr<Scope> cs) -> double
        {
            Val r = g_ctx->exe->callFunction(fn, {nova_num(x)}, cs);
            return isValue(r) ? evalD(toE(r)) : r.asNumber();
        };
        D("NumIntegrate", [callNum](ValVec a, auto cs) -> Val
          {
            double lo = sx::num(a, 1), hi = sx::num(a, 2);
            int n = (int)sx::num(a, 3, 2000); if (n % 2) n++;
            double h = (hi - lo) / n, s = callNum(a.at(0), lo, cs) + callNum(a[0], hi, cs);
            for (int i = 1; i < n; i++) s += callNum(a[0], lo + i * h, cs) * (i % 2 ? 4 : 2);
            return nova_num(s * h / 3); });
        D("NumDerivative", [callNum](ValVec a, auto cs) -> Val
          {
            double x = sx::num(a, 1), h = sx::num(a, 2, 1e-5);
            return nova_num((callNum(a.at(0), x + h, cs) - callNum(a[0], x - h, cs)) / (2 * h)); });
        D("Newton", [callNum](ValVec a, auto cs) -> Val
          {
            double x = sx::num(a, 1, 1);
            for (int i = 0; i < 100; i++)
            {
                double f = callNum(a.at(0), x, cs), h = 1e-7 * std::max(1.0, std::fabs(x));
                double df = (callNum(a[0], x + h, cs) - callNum(a[0], x - h, cs)) / (2 * h);
                if (df == 0) break;
                double nx = x - f / df;
                if (std::fabs(nx - x) < 1e-14 * std::max(1.0, std::fabs(x))) { x = nx; break; }
                x = nx;
            }
            return nova_num(x); });
        D("Bisect", [callNum](ValVec a, auto cs) -> Val
          {
            double lo = sx::num(a, 1), hi = sx::num(a, 2);
            double fl = callNum(a.at(0), lo, cs), fh = callNum(a[0], hi, cs);
            if ((fl < 0) == (fh < 0) && fl != 0 && fh != 0) throw std::runtime_error("Bisect: f(lo) and f(hi) must have opposite signs");
            for (int i = 0; i < 200; i++)
            {
                double m = (lo + hi) / 2, fm = callNum(a[0], m, cs);
                if (fm == 0) return nova_num(m);
                if ((fl < 0) == (fm < 0)) { lo = m; fl = fm; } else hi = m;
            }
            return nova_num((lo + hi) / 2); });
        D("Limit", [callNum](ValVec a, auto cs) -> Val
          {
            double x0 = sx::num(a, 1);
            double dir = a.size() > 2 && a[2].isString() ? (a[2].asString() == "left" ? -1 : 1) : 0;
            auto side = [&](double d) { return callNum(a[0], x0 + d * 1e-8, cs); };
            if (dir != 0) return nova_num(side(dir));
            double r = side(1), l = side(-1);
            if (std::fabs(r - l) > 1e-5 * std::max(1.0, std::fabs(r))) return nova_num(NAN);
            return nova_num((r + l) / 2); });
        D("Roots", [callNum](ValVec a, auto cs) -> Val
          {
            double lo = sx::num(a, 1, -100), hi = sx::num(a, 2, 100);
            ValVec o;
            for (double r : numericRoots([&](double x) { return callNum(a.at(0), x, cs); }, lo, hi)) o.push_back(nova_num(r));
            return nova_arr(o); });
    }
} // namespace novac::nb
