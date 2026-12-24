#pragma once
// Shared helpers for the extended standard library modules (src/stdx/*.cpp).
// Each module exposes `void regXxx(StdCtx&)`; registerStdExtras() calls them all.
#include "../runtime/value.h"
#include "../runtime/scope.h"
#include <functional>
#include <string>
#include <vector>
#include <memory>

namespace novac
{
    class Executor;

    using NativeFn = std::function<Val(ValVec, std::shared_ptr<Scope>)>;

    struct StdCtx
    {
        Executor *exe = nullptr;
        Val std;                                          // the Std object
        std::function<void(const std::string &)> fail;    // throws a RuntimeError at the current line
    };

    void registerStdExtras(StdCtx &ctx);

    // ── built-in function signatures (std_sig.cpp / std_sigs.inc) ─────────────
    // Lookup in the generated table. Keys: "Std.Math.sin", "String.trim" (prototype methods),
    // "Std.Collections.Deque#push" (members of objects returned by a native factory).
    std::vector<std::pair<std::string, std::string>> allNativeSigs();
    const std::string *nativeSig(const std::string &key);
    // Walk Std once at startup: set sig on every native, memberBase on native factories.
    void applyNativeSigs(Val stdObj);
    // After a native factory returned `v`, give its native members their signatures.
    void attachMemberSigs(Val v, const std::string &base);
    // Names of the built-in methods of a value type ("String", "Array", "Object", "Number", ...), for did-you-mean.
    std::vector<std::string> protoMethodNames(const std::string &type);
    // Give a prototype-method native (made on property access) its signature.
    void attachProtoSig(Val result, const Val &receiver, const std::string &key);

    // prototype-method extensions consulted by Executor::_getProp (std_methods.cpp)
    bool stringExtMethod(Executor *exe, Val obj, const std::string &key, Val &out);
    bool arrayExtMethod(Executor *exe, Val obj, const std::string &key, Val &out);

    namespace sx
    {
        // namespace helpers
        Val ns(StdCtx &c, const std::string &name);               // Std.<name>, created if missing
        Val subns(Val parent, const std::string &name);           // parent.<name>, created if missing
        void def(Val target, const char *name, NativeFn fn);

        // argument helpers
        inline bool has(const ValVec &a, size_t i) { return i < a.size() && a[i] && !a[i].isNull(); }
        inline std::string str(const ValVec &a, size_t i, const std::string &d = "") { return has(a, i) ? a[i].asString() : d; }
        inline double num(const ValVec &a, size_t i, double d = 0) { return has(a, i) ? a[i].asNumber() : d; }
        inline bool flag(const ValVec &a, size_t i, bool d = false) { return has(a, i) ? a[i].asBool() : d; }
        Val getk(const Val &obj, const std::string &key);         // nullptr when missing
        std::string optStr(const Val &opts, const std::string &key, const std::string &d = "");
        double optNum(const Val &opts, const std::string &key, double d = 0);
        bool optBool(const Val &opts, const std::string &key, bool d = false);

        // binary data: strings are taken as-is, number arrays as bytes
        std::string bytes(const Val &v);
        Val bytesArray(const std::string &s);
        // encode raw bytes for output: "hex" | "base64" | "base64url" | "bytes" | "raw"
        Val outBytes(const std::string &raw, const std::string &fmt);

        // codecs shared between modules
        std::string b64enc(const std::string &in, bool url = false, bool pad = true);
        bool b64dec(const std::string &in, std::string &out);
        std::string hexenc(const std::string &in);
        bool hexdec(const std::string &in, std::string &out);
        std::string urlEncode(const std::string &in, bool component = true);
        std::string urlDecode(const std::string &in, bool plus = true);
        std::string toLowerAscii(std::string s);

        // plain-text object <-> value helpers
        Val makeObj();
        void put(Val obj, const std::string &k, Val v);
        inline void put(Val obj, const std::string &k, const std::string &v) { put(obj, k, nova_str(v)); }
        inline void put(Val obj, const std::string &k, const char *v) { put(obj, k, nova_str(v)); }
        inline void put(Val obj, const std::string &k, double v) { put(obj, k, nova_num(v)); }
        inline void put(Val obj, const std::string &k, int v) { put(obj, k, nova_num(v)); }
        inline void put(Val obj, const std::string &k, bool v) { put(obj, k, nova_bool(v)); }
    } // namespace sx

    // module registrations
    void regEncoding(StdCtx &);
    void regCrypto(StdCtx &);
    void regUuid(StdCtx &);
    void regDate(StdCtx &);
    void regCompress(StdCtx &);
    void regNet(StdCtx &);
    void regProcess(StdCtx &);
    void regOS(StdCtx &);
    void regMail(StdCtx &);
    void regInputMgr(StdCtx &);
    void regNumerical(StdCtx &);
    void regCodegen(StdCtx &);
    void regCollections(StdCtx &);
    void regDev(StdCtx &);
    void regMisc(StdCtx &);
    void regDatabase(StdCtx &);
} // namespace novac
