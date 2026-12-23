// Signature table for built-in (native) functions, consumed by Std.Functions.GetFuncSyntax.
#include "std_ext.h"
#include <cstring>
#include <unordered_map>
#include <unordered_set>

namespace novac
{
    namespace
    {
        struct SigEntry { const char *path; const char *sig; };
        const SigEntry SIG_TABLE[] = {
#include "std_sigs.inc"
        };

        struct SigIndex
        {
            std::unordered_map<std::string, const char *> map;
            std::unordered_set<std::string> bases; // paths that have "<path>#member" entries
            SigIndex()
            {
                for (auto &e : SIG_TABLE)
                {
                    map.emplace(e.path, e.sig);
                    const char *h = std::strchr(e.path, '#');
                    if (h) bases.insert(std::string(e.path, h - e.path));
                }
            }
        };
        const SigIndex &idx()
        {
            static SigIndex i;
            return i;
        }

        bool isNativeFn(const Val &v) { return v && v.isFunction() && v->fn && v->fn->isNative; }

        void walkStd(const Val &v, const std::string &path, int depth, std::unordered_set<const void *> &seen)
        {
            if (isNativeFn(v))
            {
                if (v->fn->sig.empty())
                {
                    const std::string *s = nativeSig(path);
                    if (s) v->fn->sig = *s;
                }
                if (v->fn->memberBase.empty() && idx().bases.count(path)) v->fn->memberBase = path;
                return;
            }
            if (!v || !v.isObject() || depth > 6) return;
            if (!seen.insert(v.get()).second) return;
            for (auto &k : v->obj->keys())
                walkStd(v->obj->get(k), path + "." + k, depth + 1, seen);
        }

        void attach(const Val &v, const std::string &base, const std::string &prefix, int depth)
        {
            if (!v || !v.isObject() || depth > 4) return;
            for (auto &k : v->obj->keys())
            {
                Val m = v->obj->get(k);
                if (isNativeFn(m))
                {
                    if (m->fn->sig.empty())
                    {
                        const std::string *s = nativeSig(base + "#" + prefix + k);
                        if (s) m->fn->sig = *s;
                    }
                }
                else if (m && m.isObject())
                    attach(m, base, prefix + k + ".", depth + 1);
            }
        }
    } // namespace

    const std::string *nativeSig(const std::string &key)
    {
        auto it = idx().map.find(key);
        if (it == idx().map.end()) return nullptr;
        static thread_local std::string tmp;
        tmp = it->second;
        return &tmp;
    }

    void applyNativeSigs(Val stdObj)
    {
        std::unordered_set<const void *> seen;
        walkStd(stdObj, "Std", 0, seen);
    }

    void attachMemberSigs(Val v, const std::string &base) { attach(v, base, "", 0); }

    std::vector<std::string> protoMethodNames(const std::string &type)
    {
        std::vector<std::string> out;
        std::string prefix = type + ".";
        for (auto &e : SIG_TABLE)
        {
            std::string p = e.path;
            if (p.compare(0, prefix.size(), prefix) == 0 && p.find('#') == std::string::npos)
                out.push_back(p.substr(prefix.size()));
        }
        return out;
    }

    void attachProtoSig(Val result, const Val &receiver, const std::string &key)
    {
        if (!isNativeFn(result) || !result->fn->sig.empty() || !receiver) return;
        const char *type = nullptr;
        if (receiver.isString()) type = "String";
        else if (receiver.isArray()) type = "Array";
        else if (receiver.isObject()) type = receiver->obj->has(key) ? nullptr : "Object";
        else if (receiver.isNumber()) type = "Number";
        else if (receiver.isBigInt()) type = "BigInt";
        else if (receiver.isBigFloat()) type = "BigFloat";
        else if (receiver.isPointer()) type = "Pointer";
        else if (receiver.isRange()) type = "Range";
        if (!type) return;
        const std::string *s = nativeSig(std::string(type) + "." + key);
        if (s) result->fn->sig = *s;
    }
    std::vector<std::pair<std::string, std::string>> allNativeSigs()
    {
        std::vector<std::pair<std::string, std::string>> v;
        for (auto &e : SIG_TABLE) v.emplace_back(e.path, e.sig);
        return v;
    }
} // namespace novac
