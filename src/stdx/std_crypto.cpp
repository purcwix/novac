// Std.Encoding, Std.Crypto, Std.Uuid
#include "std_ext.h"
#include <openssl/evp.h>
#include <openssl/hmac.h>
#include <openssl/rand.h>
#include <openssl/crypto.h>
#include <openssl/err.h>
#include <fstream>
#include <chrono>
#include <random>
#include <algorithm>

namespace novac
{
    using namespace sx;

    static const char *B32 = "ABCDEFGHIJKLMNOPQRSTUVWXYZ234567";

    static std::string b32enc(const std::string &in)
    {
        std::string out;
        unsigned acc = 0;
        int bits = 0;
        for (unsigned char c : in)
        {
            acc = (acc << 8) | c;
            bits += 8;
            while (bits >= 5) { bits -= 5; out += B32[(acc >> bits) & 31]; }
        }
        if (bits > 0) out += B32[(acc << (5 - bits)) & 31];
        while (out.size() % 8) out += '=';
        return out;
    }
    static bool b32dec(const std::string &in, std::string &out)
    {
        out.clear();
        unsigned acc = 0;
        int bits = 0;
        for (char ch : in)
        {
            if (ch == '=' || ch == ' ') continue;
            const char *p = strchr(B32, toupper((unsigned char)ch));
            if (!p || !*p) return false;
            acc = (acc << 5) | (unsigned)(p - B32);
            bits += 5;
            if (bits >= 8) { bits -= 8; out += (char)((acc >> bits) & 0xFF); }
        }
        return true;
    }

    // ── minimal UTF-8 validation / replacement ───────────────────────────────
    static std::string htmlEscape(const std::string &s)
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
    static std::string htmlUnescape(const std::string &s)
    {
        std::string o;
        for (size_t i = 0; i < s.size(); i++)
        {
            if (s[i] == '&')
            {
                size_t e = s.find(';', i);
                if (e != std::string::npos && e - i <= 10)
                {
                    std::string ent = s.substr(i + 1, e - i - 1);
                    std::string rep;
                    if (ent == "amp") rep = "&";
                    else if (ent == "lt") rep = "<";
                    else if (ent == "gt") rep = ">";
                    else if (ent == "quot") rep = "\"";
                    else if (ent == "apos" || ent == "#39") rep = "'";
                    else if (ent == "nbsp") rep = "\xC2\xA0";
                    else if (!ent.empty() && ent[0] == '#')
                    {
                        long cp = 0;
                        try { cp = (ent.size() > 1 && (ent[1] == 'x' || ent[1] == 'X')) ? std::stol(ent.substr(2), nullptr, 16) : std::stol(ent.substr(1)); } catch (...) { cp = 0; }
                        if (cp > 0)
                        {
                            if (cp < 0x80) rep = std::string(1, (char)cp);
                            else if (cp < 0x800) { rep += (char)(0xC0 | (cp >> 6)); rep += (char)(0x80 | (cp & 63)); }
                            else if (cp < 0x10000) { rep += (char)(0xE0 | (cp >> 12)); rep += (char)(0x80 | ((cp >> 6) & 63)); rep += (char)(0x80 | (cp & 63)); }
                            else { rep += (char)(0xF0 | (cp >> 18)); rep += (char)(0x80 | ((cp >> 12) & 63)); rep += (char)(0x80 | ((cp >> 6) & 63)); rep += (char)(0x80 | (cp & 63)); }
                        }
                    }
                    if (!rep.empty()) { o += rep; i = e; continue; }
                }
            }
            o += s[i];
        }
        return o;
    }

    void regEncoding(StdCtx &c)
    {
        Val E = ns(c, "Encoding");
        auto fail = c.fail;

        def(E, "base64Encode", [](ValVec a, auto) -> Val { return nova_str(b64enc(bytes(a.empty() ? nullptr : a[0]))); });
        def(E, "base64UrlEncode", [](ValVec a, auto) -> Val { return nova_str(b64enc(bytes(a.empty() ? nullptr : a[0]), true, flag(a, 1, false))); });
        // base64Decode(str, asBytes=false) -> string | byte array | null on invalid input
        def(E, "base64Decode", [](ValVec a, auto) -> Val {
            std::string out;
            if (!b64dec(str(a, 0), out)) return nova_null();
            return flag(a, 1) ? bytesArray(out) : nova_str(out); });
        def(E, "hexEncode", [](ValVec a, auto) -> Val { return nova_str(hexenc(bytes(a.empty() ? nullptr : a[0]))); });
        def(E, "hexDecode", [](ValVec a, auto) -> Val {
            std::string out;
            if (!hexdec(str(a, 0), out)) return nova_null();
            return flag(a, 1) ? bytesArray(out) : nova_str(out); });
        def(E, "base32Encode", [](ValVec a, auto) -> Val { return nova_str(b32enc(bytes(a.empty() ? nullptr : a[0]))); });
        def(E, "base32Decode", [](ValVec a, auto) -> Val {
            std::string out;
            if (!b32dec(str(a, 0), out)) return nova_null();
            return flag(a, 1) ? bytesArray(out) : nova_str(out); });
        // urlEncode(str) escapes everything but unreserved chars; urlEncode(str, false) keeps URL syntax characters
        def(E, "urlEncode", [](ValVec a, auto) -> Val { return nova_str(urlEncode(str(a, 0), flag(a, 1, true))); });
        def(E, "urlDecode", [](ValVec a, auto) -> Val { return nova_str(urlDecode(str(a, 0), true)); });
        def(E, "htmlEscape", [](ValVec a, auto) -> Val { return nova_str(htmlEscape(str(a, 0))); });
        def(E, "htmlUnescape", [](ValVec a, auto) -> Val { return nova_str(htmlUnescape(str(a, 0))); });
        // utf8Encode(str) -> byte array ; utf8Decode(bytes) -> string
        def(E, "utf8Encode", [](ValVec a, auto) -> Val { return bytesArray(str(a, 0)); });
        def(E, "utf8Decode", [](ValVec a, auto) -> Val { return nova_str(bytes(a.empty() ? nullptr : a[0])); });
        def(E, "isValidUtf8", [](ValVec a, auto) -> Val {
            std::string s = bytes(a.empty() ? nullptr : a[0]);
            size_t i = 0;
            while (i < s.size())
            {
                unsigned char ch = s[i];
                int n = ch < 0x80 ? 0 : (ch >> 5) == 6 ? 1 : (ch >> 4) == 14 ? 2 : (ch >> 3) == 30 ? 3 : -1;
                if (n < 0 || i + n >= s.size() + (n == 0 ? 1 : 0)) return nova_bool(false);
                for (int k = 1; k <= n; k++)
                    if (((unsigned char)s[i + k] >> 6) != 2) return nova_bool(false);
                i += n + 1;
            }
            return nova_bool(true); });
        (void)fail;
    }

    // ── Crypto ───────────────────────────────────────────────────────────────
    static const EVP_MD *mdByName(const std::string &n)
    {
        std::string l = toLowerAscii(n);
        if (l == "sha-1") l = "sha1";
        if (l == "sha-256") l = "sha256";
        if (l == "sha-512") l = "sha512";
        if (l == "sha-384") l = "sha384";
        return EVP_get_digestbyname(l.c_str());
    }

    static bool digest(const EVP_MD *md, const std::string &data, std::string &out)
    {
        unsigned char buf[EVP_MAX_MD_SIZE];
        unsigned len = 0;
        if (EVP_Digest(data.data(), data.size(), buf, &len, md, nullptr) != 1) return false;
        out.assign((char *)buf, len);
        return true;
    }

    void regCrypto(StdCtx &c)
    {
        Val C = ns(c, "Crypto");
        auto fail = c.fail;

        // hash(algo, data, fmt="hex")
        def(C, "hash", [fail](ValVec a, auto) -> Val {
            const EVP_MD *md = mdByName(str(a, 0, "sha256"));
            if (!md) fail("Std.Crypto.hash: unknown algorithm: " + str(a, 0));
            std::string out;
            if (!digest(md, bytes(a.size() > 1 ? a[1] : nullptr), out)) fail("Std.Crypto.hash: digest failed");
            return outBytes(out, str(a, 2, "hex")); });

        def(C, "hashFile", [fail](ValVec a, auto) -> Val {
            const EVP_MD *md = mdByName(str(a, 0, "sha256"));
            if (!md) fail("Std.Crypto.hashFile: unknown algorithm: " + str(a, 0));
            std::ifstream f(str(a, 1), std::ios::binary);
            if (!f) return nova_null();
            EVP_MD_CTX *ctx = EVP_MD_CTX_new();
            EVP_DigestInit_ex(ctx, md, nullptr);
            char buf[65536];
            while (f.read(buf, sizeof buf) || f.gcount() > 0) EVP_DigestUpdate(ctx, buf, (size_t)f.gcount());
            unsigned char out[EVP_MAX_MD_SIZE];
            unsigned len = 0;
            EVP_DigestFinal_ex(ctx, out, &len);
            EVP_MD_CTX_free(ctx);
            return outBytes(std::string((char *)out, len), str(a, 2, "hex")); });

        // hmac(algo, key, data, fmt="hex")
        def(C, "hmac", [fail](ValVec a, auto) -> Val {
            const EVP_MD *md = mdByName(str(a, 0, "sha256"));
            if (!md) fail("Std.Crypto.hmac: unknown algorithm: " + str(a, 0));
            std::string key = bytes(a.size() > 1 ? a[1] : nullptr), data = bytes(a.size() > 2 ? a[2] : nullptr);
            unsigned char out[EVP_MAX_MD_SIZE];
            unsigned len = 0;
            if (!HMAC(md, key.data(), (int)key.size(), (const unsigned char *)data.data(), data.size(), out, &len))
                fail("Std.Crypto.hmac: failed");
            return outBytes(std::string((char *)out, len), str(a, 3, "hex")); });

        // pbkdf2(password, salt, iterations, keyLen, algo="sha256", fmt="hex")
        def(C, "pbkdf2", [fail](ValVec a, auto) -> Val {
            std::string pw = bytes(a.size() > 0 ? a[0] : nullptr), salt = bytes(a.size() > 1 ? a[1] : nullptr);
            int iter = (int)num(a, 2, 100000), klen = (int)num(a, 3, 32);
            const EVP_MD *md = mdByName(str(a, 4, "sha256"));
            if (!md || klen <= 0 || iter <= 0) fail("Std.Crypto.pbkdf2: invalid arguments");
            std::string out(klen, '\0');
            if (!PKCS5_PBKDF2_HMAC(pw.data(), (int)pw.size(), (const unsigned char *)salt.data(), (int)salt.size(), iter, md, klen, (unsigned char *)&out[0]))
                fail("Std.Crypto.pbkdf2: failed");
            return outBytes(out, str(a, 5, "hex")); });

        // scrypt(password, salt, N=16384, r=8, p=1, keyLen=32, fmt="hex")
        def(C, "scrypt", [fail](ValVec a, auto) -> Val {
            std::string pw = bytes(a.size() > 0 ? a[0] : nullptr), salt = bytes(a.size() > 1 ? a[1] : nullptr);
            uint64_t N = (uint64_t)num(a, 2, 16384), r = (uint64_t)num(a, 3, 8), p = (uint64_t)num(a, 4, 1);
            int klen = (int)num(a, 5, 32);
            std::string out(klen, '\0');
            if (EVP_PBE_scrypt(pw.data(), pw.size(), (const unsigned char *)salt.data(), salt.size(), N, r, p, 64 * 1024 * 1024, (unsigned char *)&out[0], out.size()) != 1)
                fail("Std.Crypto.scrypt: invalid parameters");
            return outBytes(out, str(a, 6, "hex")); });

        def(C, "randomBytes", [fail](ValVec a, auto) -> Val {
            int n = (int)num(a, 0, 16);
            if (n < 0 || n > (1 << 24)) fail("Std.Crypto.randomBytes: invalid length");
            std::string out(n, '\0');
            if (n && RAND_bytes((unsigned char *)&out[0], n) != 1) fail("Std.Crypto.randomBytes: RNG failure");
            return outBytes(out, str(a, 1, "hex")); });

        // randomInt(min, max) -> integer in [min, max)
        def(C, "randomInt", [fail](ValVec a, auto) -> Val {
            double lo = a.size() > 1 ? num(a, 0) : 0, hi = a.size() > 1 ? num(a, 1) : num(a, 0, 2147483648.0);
            if (hi <= lo) fail("Std.Crypto.randomInt: max must be greater than min");
            uint64_t range = (uint64_t)(hi - lo), v;
            uint64_t limit = UINT64_MAX - (UINT64_MAX % range);
            do { RAND_bytes((unsigned char *)&v, sizeof v); } while (v >= limit);
            return nova_num(lo + (double)(v % range)); });

        def(C, "timingSafeEqual", [](ValVec a, auto) -> Val {
            std::string x = bytes(a.size() > 0 ? a[0] : nullptr), y = bytes(a.size() > 1 ? a[1] : nullptr);
            if (x.size() != y.size()) return nova_bool(false);
            return nova_bool(CRYPTO_memcmp(x.data(), y.data(), x.size()) == 0); });

        def(C, "getHashes", [](ValVec, auto) -> Val {
            ValVec v;
            for (auto n : {"md5", "sha1", "sha224", "sha256", "sha384", "sha512", "sha3-256", "sha3-512", "blake2b512", "blake2s256", "ripemd160"})
                if (EVP_get_digestbyname(n)) v.push_back(nova_str(n));
            return nova_arr(v); });

        // AES-GCM authenticated encryption. Keys that are not 16/24/32 bytes are hashed with SHA-256.
        // aesEncrypt(key, data, fmt="hex") -> { iv, data, tag }
        def(C, "aesEncrypt", [fail](ValVec a, auto) -> Val {
            std::string key = bytes(a.size() > 0 ? a[0] : nullptr), data = bytes(a.size() > 1 ? a[1] : nullptr), fmt = str(a, 2, "hex");
            std::string aad = optStr(a.size() > 3 ? a[3] : nullptr, "aad");
            if (key.size() != 16 && key.size() != 24 && key.size() != 32) { std::string k; digest(EVP_sha256(), key, k); key = k; }
            const EVP_CIPHER *cipher = key.size() == 16 ? EVP_aes_128_gcm() : key.size() == 24 ? EVP_aes_192_gcm() : EVP_aes_256_gcm();
            unsigned char iv[12];
            RAND_bytes(iv, sizeof iv);
            EVP_CIPHER_CTX *ctx = EVP_CIPHER_CTX_new();
            std::string ct(data.size() + 16, '\0');
            int len = 0, total = 0;
            unsigned char tag[16];
            bool ok = EVP_EncryptInit_ex(ctx, cipher, nullptr, nullptr, nullptr) == 1 &&
                      EVP_CIPHER_CTX_ctrl(ctx, EVP_CTRL_GCM_SET_IVLEN, 12, nullptr) == 1 &&
                      EVP_EncryptInit_ex(ctx, nullptr, nullptr, (const unsigned char *)key.data(), iv) == 1;
            if (ok && !aad.empty()) ok = EVP_EncryptUpdate(ctx, nullptr, &len, (const unsigned char *)aad.data(), (int)aad.size()) == 1;
            if (ok) ok = EVP_EncryptUpdate(ctx, (unsigned char *)&ct[0], &len, (const unsigned char *)data.data(), (int)data.size()) == 1;
            total = len;
            if (ok) ok = EVP_EncryptFinal_ex(ctx, (unsigned char *)&ct[0] + total, &len) == 1;
            total += len;
            if (ok) ok = EVP_CIPHER_CTX_ctrl(ctx, EVP_CTRL_GCM_GET_TAG, 16, tag) == 1;
            EVP_CIPHER_CTX_free(ctx);
            if (!ok) fail("Std.Crypto.aesEncrypt: encryption failed");
            ct.resize(total);
            Val o = makeObj();
            put(o, "iv", outBytes(std::string((char *)iv, 12), fmt));
            put(o, "data", outBytes(ct, fmt));
            put(o, "tag", outBytes(std::string((char *)tag, 16), fmt));
            return o; });

        // aesDecrypt(key, {iv, data, tag}, fmt="hex") -> string, or null if the tag does not verify
        def(C, "aesDecrypt", [fail](ValVec a, auto) -> Val {
            std::string key = bytes(a.size() > 0 ? a[0] : nullptr), fmt = str(a, 2, "hex");
            Val box = a.size() > 1 ? a[1] : nullptr;
            auto un = [&](const char *k) {
                std::string s = optStr(box, k), out;
                if (fmt == "hex") { if (!hexdec(s, out)) fail("Std.Crypto.aesDecrypt: bad hex"); }
                else if (fmt == "base64" || fmt == "base64url") { if (!b64dec(s, out)) fail("Std.Crypto.aesDecrypt: bad base64"); }
                else out = s;
                return out;
            };
            std::string iv = un("iv"), data = un("data"), tag = un("tag");
            std::string aad = optStr(a.size() > 3 ? a[3] : nullptr, "aad");
            if (iv.size() != 12 || tag.size() != 16) fail("Std.Crypto.aesDecrypt: expected 12-byte iv and 16-byte tag");
            if (key.size() != 16 && key.size() != 24 && key.size() != 32) { std::string k; digest(EVP_sha256(), key, k); key = k; }
            const EVP_CIPHER *cipher = key.size() == 16 ? EVP_aes_128_gcm() : key.size() == 24 ? EVP_aes_192_gcm() : EVP_aes_256_gcm();
            EVP_CIPHER_CTX *ctx = EVP_CIPHER_CTX_new();
            std::string pt(data.size() + 16, '\0');
            int len = 0, total = 0;
            bool ok = EVP_DecryptInit_ex(ctx, cipher, nullptr, nullptr, nullptr) == 1 &&
                      EVP_CIPHER_CTX_ctrl(ctx, EVP_CTRL_GCM_SET_IVLEN, 12, nullptr) == 1 &&
                      EVP_DecryptInit_ex(ctx, nullptr, nullptr, (const unsigned char *)key.data(), (const unsigned char *)iv.data()) == 1;
            if (ok && !aad.empty()) ok = EVP_DecryptUpdate(ctx, nullptr, &len, (const unsigned char *)aad.data(), (int)aad.size()) == 1;
            if (ok) ok = EVP_DecryptUpdate(ctx, (unsigned char *)&pt[0], &len, (const unsigned char *)data.data(), (int)data.size()) == 1;
            total = len;
            if (ok) ok = EVP_CIPHER_CTX_ctrl(ctx, EVP_CTRL_GCM_SET_TAG, 16, (void *)tag.data()) == 1;
            if (ok) ok = EVP_DecryptFinal_ex(ctx, (unsigned char *)&pt[0] + total, &len) == 1;
            total += len;
            EVP_CIPHER_CTX_free(ctx);
            if (!ok) return nova_null();
            pt.resize(total);
            return flag(a, 4) ? bytesArray(pt) : nova_str(pt); });

        // password hashing: "pbkdf2$sha256$iterations$salt(b64)$hash(b64)"
        def(C, "hashPassword", [fail](ValVec a, auto) -> Val {
            std::string pw = str(a, 0);
            int iter = (int)num(a, 1, 210000);
            unsigned char salt[16];
            RAND_bytes(salt, sizeof salt);
            std::string out(32, '\0');
            if (!PKCS5_PBKDF2_HMAC(pw.data(), (int)pw.size(), salt, sizeof salt, iter, EVP_sha256(), 32, (unsigned char *)&out[0]))
                fail("Std.Crypto.hashPassword: failed");
            return nova_str("pbkdf2$sha256$" + std::to_string(iter) + "$" + b64enc(std::string((char *)salt, 16)) + "$" + b64enc(out)); });
        def(C, "verifyPassword", [](ValVec a, auto) -> Val {
            std::string pw = str(a, 0), enc = str(a, 1);
            std::vector<std::string> parts;
            size_t pos = 0, nx;
            while ((nx = enc.find('$', pos)) != std::string::npos) { parts.push_back(enc.substr(pos, nx - pos)); pos = nx + 1; }
            parts.push_back(enc.substr(pos));
            if (parts.size() != 5 || parts[0] != "pbkdf2" || parts[1] != "sha256") return nova_bool(false);
            std::string salt, want;
            int iter = 0;
            try { iter = std::stoi(parts[2]); } catch (...) { return nova_bool(false); }
            if (iter <= 0 || !b64dec(parts[3], salt) || !b64dec(parts[4], want)) return nova_bool(false);
            std::string got(want.size(), '\0');
            if (!PKCS5_PBKDF2_HMAC(pw.data(), (int)pw.size(), (const unsigned char *)salt.data(), (int)salt.size(), iter, EVP_sha256(), (int)got.size(), (unsigned char *)&got[0]))
                return nova_bool(false);
            return nova_bool(CRYPTO_memcmp(got.data(), want.data(), want.size()) == 0); });
    }

    // ── Uuid ─────────────────────────────────────────────────────────────────
    static std::string uuidFmt(const unsigned char *b)
    {
        static const char *h = "0123456789abcdef";
        std::string o;
        for (int i = 0; i < 16; i++)
        {
            if (i == 4 || i == 6 || i == 8 || i == 10) o += '-';
            o += h[b[i] >> 4];
            o += h[b[i] & 15];
        }
        return o;
    }

    static bool uuidParse(const std::string &s, unsigned char *out)
    {
        if (s.size() != 36) return false;
        int bi = 0;
        for (size_t i = 0; i < s.size(); i++)
        {
            if (i == 8 || i == 13 || i == 18 || i == 23) { if (s[i] != '-') return false; continue; }
            if (!isxdigit((unsigned char)s[i]) || !isxdigit((unsigned char)s[i + 1])) return false;
            out[bi++] = (unsigned char)std::stoi(s.substr(i, 2), nullptr, 16);
            i++;
        }
        return bi == 16;
    }

    void regUuid(StdCtx &c)
    {
        Val U = ns(c, "Uuid");
        def(U, "v4", [](ValVec, auto) -> Val {
            unsigned char b[16];
            RAND_bytes(b, 16);
            b[6] = (b[6] & 0x0F) | 0x40;
            b[8] = (b[8] & 0x3F) | 0x80;
            return nova_str(uuidFmt(b)); });
        // v7: 48-bit unix ms timestamp + random, sortable
        def(U, "v7", [](ValVec, auto) -> Val {
            unsigned char b[16];
            RAND_bytes(b, 16);
            uint64_t ms = (uint64_t)std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::system_clock::now().time_since_epoch()).count();
            for (int i = 0; i < 6; i++) b[i] = (unsigned char)(ms >> (8 * (5 - i)));
            b[6] = (b[6] & 0x0F) | 0x70;
            b[8] = (b[8] & 0x3F) | 0x80;
            return nova_str(uuidFmt(b)); });
        // v5: name-based (SHA-1) — uuid.v5(name, namespaceUuid)
        def(U, "v5", [](ValVec a, auto) -> Val {
            unsigned char ns16[16] = {0};
            uuidParse(str(a, 1, "6ba7b810-9dad-11d1-80b4-00c04fd430c8"), ns16); // default: DNS namespace
            std::string data((char *)ns16, 16), out;
            data += str(a, 0);
            digest(EVP_sha1(), data, out);
            unsigned char b[16];
            memcpy(b, out.data(), 16);
            b[6] = (b[6] & 0x0F) | 0x50;
            b[8] = (b[8] & 0x3F) | 0x80;
            return nova_str(uuidFmt(b)); });
        def(U, "nil", [](ValVec, auto) -> Val { return nova_str("00000000-0000-0000-0000-000000000000"); });
        def(U, "validate", [](ValVec a, auto) -> Val { unsigned char b[16]; return nova_bool(uuidParse(str(a, 0), b)); });
        def(U, "version", [](ValVec a, auto) -> Val {
            unsigned char b[16];
            if (!uuidParse(str(a, 0), b)) return nova_null();
            return nova_num(b[6] >> 4); });
        // ULID: 48-bit ms timestamp + 80 random bits, Crockford base32, sortable
        def(U, "ulid", [](ValVec, auto) -> Val {
            static const char *cr = "0123456789ABCDEFGHJKMNPQRSTVWXYZ";
            uint64_t ms = (uint64_t)std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::system_clock::now().time_since_epoch()).count();
            std::string o(26, '0');
            for (int i = 9; i >= 0; i--) { o[i] = cr[ms & 31]; ms >>= 5; }
            unsigned char r[10];
            RAND_bytes(r, 10);
            unsigned acc = 0;
            int bits = 0, pos = 10;
            for (int i = 0; i < 10; i++)
            {
                acc = (acc << 8) | r[i];
                bits += 8;
                while (bits >= 5 && pos < 26) { bits -= 5; o[pos++] = cr[(acc >> bits) & 31]; }
            }
            return nova_str(o); });
        // nanoid(size=21, alphabet)
        def(U, "nanoid", [](ValVec a, auto) -> Val {
            int n = (int)num(a, 0, 21);
            std::string alpha = str(a, 1, "useandom-26T198340PX75pxJACKVERYMINDBUSHWOLF_GQZbfghjklqvwyzrict");
            if (alpha.empty() || n < 0) return nova_str("");
            std::string o;
            for (int i = 0; i < n; i++)
            {
                unsigned char r;
                do { RAND_bytes(&r, 1); } while (r >= 256 - (256 % alpha.size()));
                o += alpha[r % alpha.size()];
            }
            return nova_str(o); });
    }
} // namespace novac
