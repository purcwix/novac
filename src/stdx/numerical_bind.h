#pragma once
// Glue between the exact-math core (numerical_core.h) and Nova values.
#include "std_ext.h"
#include "numerical_core.h"
#include "../vm/vm.h"

namespace novac::nb
{
    using namespace numc;

    struct Payload
    {
        std::string type;
        virtual ~Payload() = default;
    };
    struct VP : Payload { E e; };
    struct SetP : Payload { std::vector<E> v; bool all = false, exact = true; };
    struct RangeP : Payload { E lo, hi; bool loOpen = false, hiOpen = false; };
    struct MatP : Payload { int r = 0, c = 0; std::vector<E> d; };
    struct GroupP : Payload { std::string name, symbol, desc; };

    using MFn = std::function<Val(const std::shared_ptr<Payload> &, ValVec &, std::shared_ptr<Scope>)>;
    struct MEntry { MFn fn; bool prop = false; };
    std::map<std::string, MEntry> &methods(const std::string &type);

    extern StdCtx *g_ctx;
    bool isPrimeU(uint64_t n);
    std::map<std::string, std::shared_ptr<ValMap>> &overloadTablesRef();

    // error guard: converts exceptions into Nova runtime errors
    template <class F>
    Val guard(F &&f)
    {
        try { return f(); }
        catch (std::exception &ex) { g_ctx->fail(ex.what()); }
        return nova_null();
    }

    Val mkObj(std::shared_ptr<Payload> p);
    Payload *payloadOf(const Val &v, const char *type = nullptr);
    std::shared_ptr<Payload> payloadShared(const Val &v);
    Val V(const E &e);                       // wrap expression as Std.Numerical.Value
    bool isValue(const Val &v);
    E toE(const Val &v);                     // number / BigInt / string / Value -> expression (throws)
    bool tryE(const Val &v, E &out);
    Val setOf(std::vector<E> roots, bool all, bool exact);
    Val rangeOf(const E &lo, const E &hi, bool loOpen, bool hiOpen);
    Val groupVal(const std::string &name);
    bool inGroup(const std::string &g, const E &e);
    Val matOf(int r, int c, std::vector<E> d);
    BI toBI(const Val &v);
    Val outBI(const BI &b);
    std::vector<E> eList(const Val &arr);

    void regMath(StdCtx &c, Val N);          // matrices, number theory, statistics, numeric calculus
    void regCore(StdCtx &c, Val N);          // value / range / set / group / solve
} // namespace novac::nb
