#include "std_ext.h"
#include "../vm/vm.h"
#include <algorithm>
#include <cstring>

namespace novac
{
    namespace sx
    {
        Val ns(StdCtx &c, const std::string &name) { return subns(c.std, name); }

        Val subns(Val parent, const std::string &name)
        {
            Val v = parent->obj->get(name);
            if (!v || !v.isObject())
            {
                v = nova_obj();
                parent->obj->set(name, v);
            }
            return v;
        }

        void def(Val target, const char *name, NativeFn fn)
        {
            target->obj->set(name, NovaValue::makeNative(std::move(fn), name));
        }

        Val getk(const Val &obj, const std::string &key)
        {
            if (!obj || !obj.isObject()) return nullptr;
            return obj->obj->get(key);
        }
        std::string optStr(const Val &o, const std::string &k, const std::string &d)
        {
            Val v = getk(o, k);
            return (v && !v.isNull()) ? v.asString() : d;
        }
        double optNum(const Val &o, const std::string &k, double d)
        {
            Val v = getk(o, k);
            return (v && v.isNumber()) ? v.asNumber() : d;
        }
        bool optBool(const Val &o, const std::string &k, bool d)
        {
            Val v = getk(o, k);
            return (v && !v.isNull()) ? v.asBool() : d;
        }

        std::string bytes(const Val &v)
        {
            if (!v) return "";
            if (v.isArray())
            {
                std::string s;
                s.reserve(v->arr->inner.size());
                for (auto &b : v->arr->inner) s += (char)(int)b.asNumber();
                return s;
            }
            return v.asString();
        }
        Val bytesArray(const std::string &s)
        {
            ValVec out;
            out.reserve(s.size());
            for (unsigned char c : s) out.push_back(nova_num((double)c));
            return nova_arr(out);
        }

        static const char *B64 = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";
        static const char *B64U = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789-_";

        std::string b64enc(const std::string &in, bool url, bool pad)
        {
            const char *t = url ? B64U : B64;
            std::string out;
            size_t i = 0;
            for (; i + 2 < in.size(); i += 3)
            {
                unsigned v = ((unsigned char)in[i] << 16) | ((unsigned char)in[i + 1] << 8) | (unsigned char)in[i + 2];
                out += t[v >> 18]; out += t[(v >> 12) & 63]; out += t[(v >> 6) & 63]; out += t[v & 63];
            }
            if (i + 1 == in.size())
            {
                unsigned v = (unsigned char)in[i] << 16;
                out += t[v >> 18]; out += t[(v >> 12) & 63];
                if (pad) out += "==";
            }
            else if (i + 2 == in.size())
            {
                unsigned v = ((unsigned char)in[i] << 16) | ((unsigned char)in[i + 1] << 8);
                out += t[v >> 18]; out += t[(v >> 12) & 63]; out += t[(v >> 6) & 63];
                if (pad) out += "=";
            }
            return out;
        }

        bool b64dec(const std::string &in, std::string &out)
        {
            out.clear();
            unsigned acc = 0;
            int bits = 0;
            for (char ch : in)
            {
                int v;
                if (ch >= 'A' && ch <= 'Z') v = ch - 'A';
                else if (ch >= 'a' && ch <= 'z') v = ch - 'a' + 26;
                else if (ch >= '0' && ch <= '9') v = ch - '0' + 52;
                else if (ch == '+' || ch == '-') v = 62;
                else if (ch == '/' || ch == '_') v = 63;
                else if (ch == '=' || ch == '\r' || ch == '\n' || ch == ' ' || ch == '\t') continue;
                else return false;
                acc = (acc << 6) | v;
                bits += 6;
                if (bits >= 8)
                {
                    bits -= 8;
                    out += (char)((acc >> bits) & 0xFF);
                }
            }
            return true;
        }

        std::string hexenc(const std::string &in)
        {
            static const char *h = "0123456789abcdef";
            std::string o;
            o.reserve(in.size() * 2);
            for (unsigned char c : in) { o += h[c >> 4]; o += h[c & 15]; }
            return o;
        }
        bool hexdec(const std::string &in, std::string &out)
        {
            out.clear();
            auto val = [](char c) -> int {
                if (c >= '0' && c <= '9') return c - '0';
                if (c >= 'a' && c <= 'f') return c - 'a' + 10;
                if (c >= 'A' && c <= 'F') return c - 'A' + 10;
                return -1;
            };
            if (in.size() % 2) return false;
            for (size_t i = 0; i < in.size(); i += 2)
            {
                int a = val(in[i]), b = val(in[i + 1]);
                if (a < 0 || b < 0) return false;
                out += (char)(a * 16 + b);
            }
            return true;
        }

        std::string urlEncode(const std::string &in, bool component)
        {
            static const char *h = "0123456789ABCDEF";
            std::string o;
            for (unsigned char c : in)
            {
                bool safe = isalnum(c) || c == '-' || c == '_' || c == '.' || c == '~';
                if (!component && !safe) safe = strchr(";,/?:@&=+$#!*'()", c) != nullptr && c != 0;
                if (safe) o += (char)c;
                else { o += '%'; o += h[c >> 4]; o += h[c & 15]; }
            }
            return o;
        }
        std::string urlDecode(const std::string &in, bool plus)
        {
            std::string o;
            for (size_t i = 0; i < in.size(); i++)
            {
                if (in[i] == '%' && i + 2 < in.size() + 0 && isxdigit((unsigned char)in[i + 1]) && isxdigit((unsigned char)in[i + 2]))
                {
                    o += (char)std::stoi(in.substr(i + 1, 2), nullptr, 16);
                    i += 2;
                }
                else if (in[i] == '+' && plus) o += ' ';
                else o += in[i];
            }
            return o;
        }
        std::string toLowerAscii(std::string s)
        {
            for (auto &c : s) c = (char)tolower((unsigned char)c);
            return s;
        }

        Val outBytes(const std::string &raw, const std::string &fmt)
        {
            if (fmt == "hex") return nova_str(hexenc(raw));
            if (fmt == "base64") return nova_str(b64enc(raw));
            if (fmt == "base64url") return nova_str(b64enc(raw, true, false));
            if (fmt == "bytes") return bytesArray(raw);
            return nova_str(raw);
        }

        Val makeObj() { return nova_obj(); }
        void put(Val obj, const std::string &k, Val v) { obj->obj->set(k, v); }
    } // namespace sx

    void registerStdExtras(StdCtx &c)
    {
        regEncoding(c);
        regCrypto(c);
        regUuid(c);
        regDate(c);
        regCompress(c);
        regNet(c);
        regProcess(c);
        regOS(c);
        regMail(c);
        regInputMgr(c);
        regNumerical(c);
        regCodegen(c);
        regCollections(c);
        regDev(c);
        regMisc(c);
        regDatabase(c);
    }
} // namespace novac
