// Secure mail transport for Std.Email: TLS-capable IMAP client and SMTP sender (Gmail & friends).
//   Std.Email.IMAP(config)        -> session with mailboxes/select/list/fetch/search/markRead/...
//   Std.Email.SendSecure(cfg, e)  -> send over implicit TLS (465) or STARTTLS (587)
#include "std_ext.h"
#include "../vm/vm.h"
#include "../runtime/socket.h"
#include <openssl/ssl.h>
#include <openssl/err.h>
#include <algorithm>
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <map>
#include <sstream>

namespace novac
{
    using namespace sx;

    namespace
    {
        // ── a (possibly TLS) buffered line/byte connection ───────────────────
        struct Conn
        {
            sock_t fd = SOCK_INVALID;
            SSL_CTX *ctx = nullptr;
            SSL *ssl = nullptr;
            std::string buf;
            bool verify = true;
            std::string host;
            int timeoutMs = 20000;
            std::string err;

            ~Conn() { close(); }

            void close()
            {
                if (ssl) { SSL_shutdown(ssl); SSL_free(ssl); ssl = nullptr; }
                if (ctx) { SSL_CTX_free(ctx); ctx = nullptr; }
                if (fd != SOCK_INVALID) { sock_close(fd); fd = SOCK_INVALID; }
            }
            bool isOpen() const { return fd != SOCK_INVALID; }

            bool connectTcp(const std::string &h, int port)
            {
                host = h;
                struct addrinfo hints{}, *res = nullptr;
                hints.ai_socktype = SOCK_STREAM;
                hints.ai_family = AF_UNSPEC;
                std::string ps = std::to_string(port);
                if (getaddrinfo(h.c_str(), ps.c_str(), &hints, &res) != 0 || !res) { err = "cannot resolve host '" + h + "'"; return false; }
                for (auto *p = res; p; p = p->ai_next)
                {
                    fd = ::socket(p->ai_family, p->ai_socktype, p->ai_protocol);
                    if (fd == SOCK_INVALID) continue;
                    if (::connect(fd, p->ai_addr, (socklen_t)p->ai_addrlen) == 0) break;
                    sock_close(fd);
                    fd = SOCK_INVALID;
                }
                freeaddrinfo(res);
                if (fd == SOCK_INVALID) { err = "cannot connect to " + h + ":" + ps; return false; }
#ifdef _WIN32
                DWORD tv = (DWORD)timeoutMs;
#else
                struct timeval tv;
                tv.tv_sec = timeoutMs / 1000;
                tv.tv_usec = (timeoutMs % 1000) * 1000;
#endif
                setsockopt(fd, SOL_SOCKET, SO_RCVTIMEO, (const char *)&tv, sizeof(tv));
                setsockopt(fd, SOL_SOCKET, SO_SNDTIMEO, (const char *)&tv, sizeof(tv));
                return true;
            }

            bool startTls()
            {
                static bool init = false;
                if (!init) { SSL_library_init(); SSL_load_error_strings(); init = true; }
                ctx = SSL_CTX_new(TLS_client_method());
                if (!ctx) { err = "SSL_CTX_new failed"; return false; }
                if (verify) { SSL_CTX_set_verify(ctx, SSL_VERIFY_PEER, nullptr); SSL_CTX_set_default_verify_paths(ctx); }
                else SSL_CTX_set_verify(ctx, SSL_VERIFY_NONE, nullptr);
                ssl = SSL_new(ctx);
                SSL_set_fd(ssl, (int)fd);
                SSL_set_tlsext_host_name(ssl, host.c_str());
                if (verify) SSL_set1_host(ssl, host.c_str());
                if (SSL_connect(ssl) != 1)
                {
                    unsigned long e = ERR_get_error();
                    char eb[256] = {0};
                    if (e) ERR_error_string_n(e, eb, sizeof(eb));
                    err = std::string("TLS handshake failed") + (eb[0] ? std::string(": ") + eb : "");
                    if (verify) { long vr = SSL_get_verify_result(ssl); if (vr != X509_V_OK) err += std::string(" (") + X509_verify_cert_error_string(vr) + ")"; }
                    return false;
                }
                return true;
            }

            bool writeAll(const std::string &s)
            {
                size_t off = 0;
                while (off < s.size())
                {
                    int n = ssl ? SSL_write(ssl, s.data() + off, (int)(s.size() - off))
                                : (int)::send(fd, s.data() + off, (int)(s.size() - off), 0);
                    if (n <= 0) { err = "connection lost while sending"; return false; }
                    off += (size_t)n;
                }
                return true;
            }
            bool fill()
            {
                char tmp[8192];
                int n = ssl ? SSL_read(ssl, tmp, sizeof(tmp)) : (int)::recv(fd, tmp, sizeof(tmp), 0);
                if (n <= 0) { err = "connection closed or timed out"; return false; }
                buf.append(tmp, (size_t)n);
                return true;
            }
            // one line without the trailing CRLF
            bool readLine(std::string &out)
            {
                for (;;)
                {
                    auto p = buf.find('\n');
                    if (p != std::string::npos)
                    {
                        out = buf.substr(0, p);
                        if (!out.empty() && out.back() == '\r') out.pop_back();
                        buf.erase(0, p + 1);
                        return true;
                    }
                    if (!fill()) return false;
                }
            }
            bool readBytes(size_t n, std::string &out)
            {
                while (buf.size() < n) if (!fill()) return false;
                out = buf.substr(0, n);
                buf.erase(0, n);
                return true;
            }
        };

        // ── RFC 2047 "=?UTF-8?B?..?=" decoding for header values ────────────
        std::string decodeWords(const std::string &in)
        {
            std::string out;
            size_t i = 0;
            bool lastWasWord = false;
            while (i < in.size())
            {
                if (in.compare(i, 2, "=?") == 0)
                {
                    size_t q1 = in.find('?', i + 2);
                    size_t q2 = q1 == std::string::npos ? q1 : in.find('?', q1 + 1);
                    size_t end = q2 == std::string::npos ? q2 : in.find("?=", q2 + 1);
                    if (end != std::string::npos && q2 == q1 + 2)
                    {
                        char enc = (char)std::toupper((unsigned char)in[q1 + 1]);
                        std::string body = in.substr(q2 + 1, end - q2 - 1), dec;
                        if (enc == 'B') b64dec(body, dec);
                        else
                        {
                            for (size_t k = 0; k < body.size(); k++)
                            {
                                if (body[k] == '_') dec += ' ';
                                else if (body[k] == '=' && k + 2 < body.size() + 0 && std::isxdigit((unsigned char)body[k + 1]) && std::isxdigit((unsigned char)body[k + 2]))
                                { dec += (char)std::strtol(body.substr(k + 1, 2).c_str(), nullptr, 16); k += 2; }
                                else dec += body[k];
                            }
                        }
                        out += dec;
                        i = end + 2;
                        lastWasWord = true;
                        continue;
                    }
                }
                // whitespace between two encoded words is dropped
                if (lastWasWord && (in[i] == ' ' || in[i] == '\t'))
                {
                    size_t j = i;
                    while (j < in.size() && (in[j] == ' ' || in[j] == '\t')) j++;
                    if (in.compare(j, 2, "=?") == 0) { i = j; continue; }
                }
                lastWasWord = false;
                out += in[i++];
            }
            return out;
        }

        std::string trim(std::string s)
        {
            size_t a = s.find_first_not_of(" \t\r\n");
            if (a == std::string::npos) return "";
            size_t b = s.find_last_not_of(" \t\r\n");
            return s.substr(a, b - a + 1);
        }

        // unfold headers into name(lower) -> value
        std::map<std::string, std::string> parseHeaderBlock(const std::string &raw)
        {
            std::map<std::string, std::string> h;
            std::istringstream ss(raw);
            std::string line, cur;
            auto flush = [&]() {
                if (cur.empty()) return;
                auto c = cur.find(':');
                if (c != std::string::npos) h[toLowerAscii(cur.substr(0, c))] = trim(cur.substr(c + 1));
                cur.clear();
            };
            while (std::getline(ss, line))
            {
                if (!line.empty() && line.back() == '\r') line.pop_back();
                if (!line.empty() && (line[0] == ' ' || line[0] == '\t')) cur += " " + trim(line);
                else { flush(); cur = line; }
            }
            flush();
            return h;
        }

        std::string addrOnly(const std::string &s)
        {
            auto a = s.find('<'), b = s.find('>');
            if (a != std::string::npos && b != std::string::npos && b > a) return trim(s.substr(a + 1, b - a - 1));
            return trim(s);
        }

        // ── IMAP ──────────────────────────────────────────────────────────────
        struct ImapItem { std::string line; std::vector<std::string> lits; };

        struct ImapSession
        {
            Conn c;
            std::string host = "imap.gmail.com", user, pass;
            int port = 993;
            bool tls = true, verify = true;
            int tag = 0;
            bool loggedIn = false;
            std::string selected;
            std::function<void(const std::string &)> fail;

            static std::string quote(const std::string &s)
            {
                std::string o = "\"";
                for (char ch : s) { if (ch == '"' || ch == '\\') o += '\\'; o += ch; }
                return o + "\"";
            }

            void ensure()
            {
                if (loggedIn && c.isOpen()) return;
                c.close();
                c.buf.clear();
                c.verify = verify;
                if (!c.connectTcp(host, port)) fail("IMAP: " + c.err);
                if (tls && !c.startTls()) { std::string e = c.err; c.close(); fail("IMAP: " + e); }
                std::string greet;
                if (!c.readLine(greet)) fail("IMAP: " + c.err);
                std::vector<ImapItem> it;
                std::string st = cmdRaw("LOGIN " + quote(user) + " " + quote(pass), it);
                if (st != "OK") { c.close(); fail("IMAP login failed: " + lastText + (host.find("gmail") != std::string::npos ? " (Gmail needs an app password, with IMAP enabled)" : "")); }
                loggedIn = true;
                selected.clear();
            }

            std::string lastText;
            // run a command; returns OK/NO/BAD
            std::string cmdRaw(const std::string &cmd, std::vector<ImapItem> &items)
            {
                std::string t = "a" + std::to_string(++tag);
                if (!c.writeAll(t + " " + cmd + "\r\n")) fail("IMAP: " + c.err);
                for (;;)
                {
                    std::string line;
                    if (!c.readLine(line)) { loggedIn = false; fail("IMAP: " + c.err); }
                    if (line.compare(0, t.size() + 1, t + " ") == 0)
                    {
                        std::string rest = line.substr(t.size() + 1);
                        auto sp = rest.find(' ');
                        lastText = sp == std::string::npos ? "" : rest.substr(sp + 1);
                        return sp == std::string::npos ? rest : rest.substr(0, sp);
                    }
                    ImapItem item;
                    // literals: line ends with {n}
                    for (;;)
                    {
                        if (!line.empty() && line.back() == '}')
                        {
                            auto b = line.rfind('{');
                            if (b != std::string::npos)
                            {
                                size_t n = (size_t)std::strtoul(line.c_str() + b + 1, nullptr, 10);
                                std::string lit;
                                if (!c.readBytes(n, lit)) { loggedIn = false; fail("IMAP: " + c.err); }
                                item.lits.push_back(lit);
                                item.line += line.substr(0, b) + "\x01";
                                if (!c.readLine(line)) { loggedIn = false; fail("IMAP: " + c.err); }
                                continue;
                            }
                        }
                        item.line += line;
                        break;
                    }
                    items.push_back(std::move(item));
                }
            }
            std::vector<ImapItem> cmd(const std::string &s)
            {
                ensure();
                std::vector<ImapItem> items;
                std::string st = cmdRaw(s, items);
                if (st != "OK") fail("IMAP " + s.substr(0, s.find(' ')) + " failed: " + lastText);
                return items;
            }
            void need() { if (selected.empty()) fail("IMAP: no mailbox selected (call select(name) first)"); }
        };

        std::string utf7Passthrough(const std::string &s) { return s; }

        // ── SMTP over TLS ────────────────────────────────────────────────────
        bool smtpReply(Conn &c, int &code, std::string &all)
        {
            all.clear();
            for (;;)
            {
                std::string l;
                if (!c.readLine(l)) return false;
                all += l + "\n";
                code = l.size() >= 3 ? std::atoi(l.substr(0, 3).c_str()) : 0;
                if (l.size() < 4 || l[3] != '-') return true;
            }
        }
    } // namespace

    static void addrsOf(const Val &v, std::vector<std::string> &out)
    {
        if (!v || v.isNull()) return;
        if (v.isString()) { std::string a = addrOnly(v.asString()); if (!a.empty()) out.push_back(a); }
        else if (v.isArray()) for (auto &x : v->arr->inner) addrsOf(x, out);
        else if (v.isObject()) { Val a = v->obj->get("addr"); if (a && a.isString() && !a.asString().empty()) out.push_back(a.asString()); }
    }

    static void regMailImpl(StdCtx &c)
    {
        Val E = ns(c, "Email");
        auto fail = c.fail;
        Executor *exe = c.exe;

        def(E, "DecodeWords", [](ValVec a, auto) -> Val { return nova_str(decodeWords(str(a, 0))); });

        // ─────────────────────────── IMAP ───────────────────────────────────
        def(E, "IMAP", [fail](ValVec a, auto) -> Val {
            Val cfg = a.empty() ? makeObj() : a[0];
            auto S = std::make_shared<ImapSession>();
            S->fail = fail;
            S->host = optStr(cfg, "host", "imap.gmail.com");
            S->port = (int)optNum(cfg, "port", 993);
            S->user = optStr(cfg, "username", optStr(cfg, "user", ""));
            S->pass = optStr(cfg, "password", optStr(cfg, "pass", ""));
            S->tls = optBool(cfg, "tls", true);
            S->verify = !optBool(cfg, "insecure", false);
            S->c.timeoutMs = (int)optNum(cfg, "timeout", 20000);

            Val o = makeObj();
            put(o, "__type__", "imap_session");
            put(o, "host", S->host);
            put(o, "username", S->user);

            def(o, "connect", [S](ValVec, auto) -> Val { S->ensure(); return nova_bool(true); });
            def(o, "close", [S](ValVec, auto) -> Val {
                if (S->c.isOpen() && S->loggedIn) { std::vector<ImapItem> it; try { S->cmdRaw("LOGOUT", it); } catch (...) {} }
                S->c.close(); S->loggedIn = false; S->selected.clear();
                return nova_null(); });
            def(o, "mailboxes", [S](ValVec, auto) -> Val {
                ValVec out;
                for (auto &it : S->cmd("LIST \"\" \"*\""))
                {
                    if (it.line.compare(0, 6, "* LIST") != 0) continue;
                    std::string l = it.line;
                    std::string name;
                    if (!l.empty() && l.back() == '"')
                    {
                        size_t e = l.size() - 1, b = e;
                        while (b > 0) { b--; if (l[b] == '"' && (b == 0 || l[b - 1] != '\\')) break; }
                        name = l.substr(b + 1, e - b - 1);
                    }
                    else name = l.substr(l.rfind(' ') + 1);
                    out.push_back(nova_str(name));
                }
                return nova_arr(out); });
            def(o, "select", [S](ValVec a, auto) -> Val {
                std::string box = str(a, 0, "INBOX");
                int exists = 0, unseen = 0;
                for (auto &it : S->cmd("SELECT " + ImapSession::quote(box)))
                {
                    int n = 0;
                    if (std::sscanf(it.line.c_str(), "* %d EXISTS", &n) == 1) exists = n;
                }
                S->selected = box;
                Val r = makeObj();
                put(r, "mailbox", box);
                put(r, "exists", nova_num(exists));
                for (auto &it : S->cmd("SEARCH UNSEEN"))
                    if (it.line.compare(0, 8, "* SEARCH") == 0) { std::istringstream ss(it.line.substr(8)); int x; while (ss >> x) unseen++; }
                put(r, "unseen", nova_num(unseen));
                return r; });
            // list(count = 20, offset = 0): newest first
            def(o, "list", [S](ValVec a, auto) -> Val {
                S->need();
                int count = (int)num(a, 0, 20), offset = (int)num(a, 1, 0);
                int total = 0;
                for (auto &it : S->cmd("STATUS " + ImapSession::quote(S->selected) + " (MESSAGES)"))
                { auto p = it.line.find("MESSAGES "); if (p != std::string::npos) total = std::atoi(it.line.c_str() + p + 9); }
                int hi = total - offset, lo = std::max(1, hi - count + 1);
                ValVec out;
                if (hi < 1) return nova_arr(out);
                std::vector<Val> rows;
                for (auto &it : S->cmd("FETCH " + std::to_string(lo) + ":" + std::to_string(hi) + " (UID FLAGS BODY.PEEK[HEADER.FIELDS (FROM TO SUBJECT DATE)])"))
                {
                    int seq = 0;
                    if (std::sscanf(it.line.c_str(), "* %d FETCH", &seq) != 1) continue;
                    Val m = makeObj();
                    put(m, "seq", nova_num(seq));
                    auto up = it.line.find("UID ");
                    put(m, "uid", nova_num(up == std::string::npos ? 0 : std::atoi(it.line.c_str() + up + 4)));
                    put(m, "seen", nova_bool(it.line.find("\\Seen") != std::string::npos));
                    put(m, "flagged", nova_bool(it.line.find("\\Flagged") != std::string::npos));
                    auto h = parseHeaderBlock(it.lits.empty() ? "" : it.lits[0]);
                    put(m, "from", decodeWords(h["from"]));
                    put(m, "to", decodeWords(h["to"]));
                    put(m, "subject", decodeWords(h["subject"]));
                    put(m, "date", h["date"]);
                    rows.push_back(m);
                }
                std::reverse(rows.begin(), rows.end());
                for (auto &r : rows) out.push_back(r);
                return nova_arr(out); });
            // fetch(uid) -> raw RFC822 text (marks as read unless peek = true)
            def(o, "fetch", [S, fail](ValVec a, auto) -> Val {
                S->need();
                int uid = (int)num(a, 0, 0);
                bool peek = flag(a, 1, false);
                std::string raw;
                for (auto &it : S->cmd("UID FETCH " + std::to_string(uid) + " BODY.PEEK[]"))
                    if (!it.lits.empty()) { raw = it.lits[0]; break; }
                if (raw.empty()) fail("IMAP: message " + std::to_string(uid) + " not found");
                if (!peek) S->cmd("UID STORE " + std::to_string(uid) + " +FLAGS (\\Seen)");
                return nova_str(raw); });
            auto flagFn = [S](const char *op, const char *fl) {
                return [S, op, fl](ValVec a, auto) -> Val {
                    S->need();
                    S->cmd(std::string("UID STORE ") + std::to_string((int)num(a, 0, 0)) + " " + op + " (" + fl + ")");
                    return nova_bool(true);
                };
            };
            def(o, "markRead", flagFn("+FLAGS", "\\Seen"));
            def(o, "markUnread", flagFn("-FLAGS", "\\Seen"));
            def(o, "star", flagFn("+FLAGS", "\\Flagged"));
            def(o, "unstar", flagFn("-FLAGS", "\\Flagged"));
            def(o, "delete", [S](ValVec a, auto) -> Val {
                S->need();
                S->cmd("UID STORE " + std::to_string((int)num(a, 0, 0)) + " +FLAGS (\\Deleted)");
                S->cmd("EXPUNGE");
                return nova_bool(true); });
            def(o, "move", [S](ValVec a, auto) -> Val {
                S->need();
                S->cmd("UID COPY " + std::to_string((int)num(a, 0, 0)) + " " + ImapSession::quote(str(a, 1)));
                S->cmd("UID STORE " + std::to_string((int)num(a, 0, 0)) + " +FLAGS (\\Deleted)");
                S->cmd("EXPUNGE");
                return nova_bool(true); });
            // search(text) -> array of uids, newest first
            def(o, "search", [S](ValVec a, auto) -> Val {
                S->need();
                std::string q = str(a, 0);
                ValVec out;
                std::vector<int> ids;
                for (auto &it : S->cmd("UID SEARCH TEXT " + ImapSession::quote(q)))
                    if (it.line.compare(0, 8, "* SEARCH") == 0) { std::istringstream ss(it.line.substr(8)); int x; while (ss >> x) ids.push_back(x); }
                std::sort(ids.rbegin(), ids.rend());
                for (int x : ids) out.push_back(nova_num(x));
                return nova_arr(out); });
            return o; });

        // ─────────────────────── SendSecure ─────────────────────────────────
        def(E, "SendSecure", [exe, fail](ValVec a, auto cs) -> Val {
            if (a.size() < 2 || !a[0].isObject() || !a[1].isObject()) fail("Std.Email.SendSecure(config, email): both must be objects");
            Val cfg = a[0], email = a[1];
            std::string host = optStr(cfg, "host", "smtp.gmail.com");
            int port = (int)optNum(cfg, "port", 465);
            std::string user = optStr(cfg, "username", optStr(cfg, "user", ""));
            std::string pass = optStr(cfg, "password", optStr(cfg, "pass", ""));
            bool implicitTls = optBool(cfg, "tls", port == 465);

            Val Std = exe->globalScope->get("Std");
            Val build = Std->obj->get("Email")->obj->get("Build");
            std::string raw = exe->callFunction(build, {email}, cs).asString();
            std::string from;
            {
                std::vector<std::string> f;
                addrsOf(email->obj->get("from"), f);
                if (!f.empty()) from = f[0]; else from = user;
            }
            std::vector<std::string> rcpts;
            addrsOf(email->obj->get("to"), rcpts);
            addrsOf(email->obj->get("cc"), rcpts);
            addrsOf(email->obj->get("bcc"), rcpts);
            if (rcpts.empty()) fail("SendSecure: no recipients");

            Conn c;
            c.verify = !optBool(cfg, "insecure", false);
            c.timeoutMs = (int)optNum(cfg, "timeout", 20000);
            std::string log;
            Val res = makeObj();
            auto done = [&](bool ok, const std::string &resp) {
                put(res, "ok", nova_bool(ok));
                put(res, "response", resp);
                put(res, "log", log);
                return res;
            };
            if (!c.connectTcp(host, port)) return done(false, c.err);
            if (implicitTls && !c.startTls()) return done(false, c.err);
            int code = 0; std::string rep;
            auto expect = [&](int want, const char *what) -> bool {
                if (!smtpReply(c, code, rep)) { rep = c.err; return false; }
                log += "S: " + rep;
                if (code != want) { rep = std::string(what) + ": " + rep; return false; }
                return true;
            };
            auto send = [&](const std::string &s, bool secret = false) { log += "C: " + (secret ? std::string("<hidden>") : s) + "\n"; return c.writeAll(s + "\r\n"); };

            if (!expect(220, "greeting")) return done(false, rep);
            if (!send("EHLO novac") || !expect(250, "EHLO")) return done(false, rep);
            if (!implicitTls)
            {
                if (!send("STARTTLS") || !expect(220, "STARTTLS")) return done(false, rep);
                if (!c.startTls()) return done(false, c.err);
                if (!send("EHLO novac") || !expect(250, "EHLO")) return done(false, rep);
            }
            if (!user.empty())
            {
                std::string plain = std::string("\0", 1) + user + std::string("\0", 1) + pass;
                if (!send("AUTH PLAIN " + b64enc(plain), true) || !expect(235, "authentication failed")) return done(false, rep);
            }
            if (!send("MAIL FROM:<" + from + ">") || !expect(250, "MAIL FROM")) return done(false, rep);
            for (auto &r : rcpts)
            {
                if (!send("RCPT TO:<" + r + ">")) return done(false, c.err);
                if (!smtpReply(c, code, rep)) return done(false, c.err);
                log += "S: " + rep;
                if (code != 250 && code != 251) return done(false, "RCPT TO <" + r + ">: " + rep);
            }
            if (!send("DATA") || !expect(354, "DATA")) return done(false, rep);
            // dot-stuff and normalise line endings
            std::string body, line;
            std::istringstream ss(raw);
            while (std::getline(ss, line))
            {
                if (!line.empty() && line.back() == '\r') line.pop_back();
                if (!line.empty() && line[0] == '.') body += '.';
                body += line + "\r\n";
            }
            if (!c.writeAll(body + ".\r\n")) return done(false, c.err);
            log += "C: <message " + std::to_string(body.size()) + " bytes>\n";
            if (!expect(250, "message rejected")) return done(false, rep);
            send("QUIT");
            return done(true, rep);
        });
    }

    void regMail(StdCtx &c) { regMailImpl(c); }
} // namespace novac
