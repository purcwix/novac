// Random code generator: builds a whole random (valid, terminating, error-free) Nova program.
//   novac gen <statements> [--seed N] [--run] [-o file]      Std.Random.code(n, {seed})
#include "codegen.h"
#include "std_ext.h"
#include <algorithm>
#include <functional>
#include <random>
#include <vector>

namespace novac
{
namespace
{
    struct Var
    {
        std::string name;
        char type;                       // n number, s string, b bool, a number-array, o object, c class instance, e enum value, f function
        bool mut = true;
        std::vector<std::string> fields; // object fields, or {arity} for functions
    };
    struct EnumInfo { std::string name; std::vector<std::string> variants; };
    struct ApiDef { const char *tpl; char ret; };
    const ApiDef kApis[] = {
#include "codegen_apis.inc"
    };

    class Gen
    {
    public:
        explicit Gen(uint64_t seed) : rng(seed) {}

        std::string run(int n, uint64_t seed)
        {
            scopes.push_back({});
            lines.push_back("// random Nova program: " + std::to_string(n) + " statements, seed " + std::to_string(seed));
            lines.push_back("// regenerate with: novac gen " + std::to_string(n) + " --seed " + std::to_string(seed));
            block(n);
            std::string out;
            for (auto &l : lines) out += l + "\n";
            return out;
        }

    private:
        std::mt19937_64 rng;
        std::vector<std::string> lines;
        std::vector<std::vector<Var>> scopes;
        std::vector<EnumInfo> enums;
        std::vector<std::string> structs, classes, events, iterating;
        int ind = 0, depth = 0, loopDepth = 0, counter = 0;
        bool noCalls = false, inFunction = false, canBreak = false;

        // ── helpers ─────────────────────────────────────────────────────────
        int rnd(int lo, int hi) { return hi <= lo ? lo : (int)(lo + (int)(rng() % (uint64_t)(hi - lo + 1))); }
        bool chance(int pct) { return rnd(1, 100) <= pct; }
        template <class T> const T &pick(const std::vector<T> &v) { return v[rng() % v.size()]; }
        std::string id(const char *prefix) { return std::string(prefix) + std::to_string(++counter); }
        void emit(const std::string &s) { lines.push_back(std::string(ind * 2, ' ') + s); }
        void open(const std::string &head) { emit(head + " {"); ind++; scopes.push_back({}); depth++; }
        void close(const std::string &tail = "") { depth--; scopes.pop_back(); ind--; emit("}" + tail); }
        void chainOpen(const std::string &head) // "} else {" on the previous closing brace
        {
            lines.back() += " " + head + " {";
            ind++; scopes.push_back({}); depth++;
        }
        void declare(Var v) { scopes.back().push_back(std::move(v)); }
        Var *anyVar(char type, bool mutOnly = false)
        {
            std::vector<Var *> r;
            for (auto &s : scopes)
                for (auto &v : s)
                    if (v.type == type && (!mutOnly || v.mut)) r.push_back(&v);
            return r.empty() ? nullptr : r[rng() % r.size()];
        }
        std::vector<Var *> callable()
        {
            std::vector<Var *> r;
            if (noCalls) return r;
            for (auto &s : scopes)
                for (auto &v : s)
                    if (v.type == 'f') r.push_back(&v);
            return r;
        }

        // ── Std API calls ───────────────────────────────────────────────────
        std::string fillApi(const std::string &t, int d)
        {
            std::string out;
            int sub = std::max(d - 1, 0);
            for (size_t i = 0; i < t.size(); i++)
            {
                if (t[i] == '%' && i + 1 < t.size() && std::string("pnsao").find(t[i + 1]) != std::string::npos)
                {
                    char c = t[++i];
                    if (c == 'p') out += chance(50) ? std::to_string(rnd(1, 20)) : "(Std.Math.abs(" + num(sub) + ") % 50 + 1)";
                    else if (c == 'n') out += num(sub);
                    else if (c == 's') out += str(sub);
                    else if (c == 'a') out += anyVar('a')->name;
                    else out += anyVar('o')->name;
                }
                else out += t[i];
            }
            return out;
        }
        bool pickApi(char ret, int d, std::string &out)
        {
            bool hasA = anyVar('a') != nullptr, hasO = anyVar('o') != nullptr;
            std::vector<const ApiDef *> c;
            for (auto &a : kApis)
            {
                if (a.ret != ret) continue;
                std::string t = a.tpl;
                if (t.find("%a") != std::string::npos && !hasA) continue;
                if (t.find("%o") != std::string::npos && !hasO) continue;
                c.push_back(&a);
            }
            if (c.empty()) return false;
            out = fillApi(c[rng() % c.size()]->tpl, d);
            return true;
        }
        static std::string wrapNum(const std::string &call) { return "(Std.Math.floor(Std.Math.abs(" + call + ")) % 1000)"; }
        static std::string wrapArr(const std::string &call) { return "[0, 0, 0, ...(" + call + ").map(x => Std.Math.floor(Std.Math.abs(x)) % 1000)]"; }

        // ── expressions ─────────────────────────────────────────────────────
        std::string numLit() { return std::to_string(rnd(0, 30)); }
        std::string num(int d)
        {
            for (int tries = 0; tries < 30; tries++)
            {
                int k = rnd(0, 14);
                if (d <= 0 && k != 5 && k != 7 && k != 2) k = rnd(0, 1);
                switch (k)
                {
                case 0:
                case 1: return numLit();
                case 2: if (auto v = anyVar('n')) return v->name; break;
                case 3: return "(" + num(d - 1) + (chance(50) ? " + " : " - ") + num(d - 1) + ")";
                case 4: return "((" + num(d - 1) + " * " + std::to_string(rnd(2, 9)) + ") % 1000)";
                case 5: if (auto v = anyVar('a')) return v->name + ".length"; break;
                case 6: if (auto v = anyVar('a')) return v->name + "[Std.Math.abs(" + num(d - 1) + ") % " + v->name + ".length]"; break;
                case 7: if (auto v = anyVar('o')) return v->name + "." + pick(v->fields); break;
                case 8: return "(" + num(d - 1) + " % " + std::to_string(rnd(2, 9)) + ")";
                case 9: return "Std.Math.abs(" + num(d - 1) + ")";
                case 10: return std::string(chance(50) ? "Std.Math.max(" : "Std.Math.min(") + num(d - 1) + ", " + num(d - 1) + ")";
                case 11: return "Std.Math.floor(" + num(d - 1) + " / " + std::to_string(rnd(2, 5)) + ")";
                case 12:
                {
                    auto fs = callable();
                    if (fs.empty()) break;
                    Var *f = fs[rng() % fs.size()];
                    int arity = std::stoi(f->fields[0]);
                    std::string s = f->name + "(";
                    for (int i = 0; i < arity; i++) s += (i ? ", " : "") + num(d - 1);
                    return s + ")";
                }
                case 14:
                {
                    std::string c;
                    if (d > 0 && pickApi('n', d, c)) return wrapNum(c);
                    break;
                }
                case 13:
                {
                    if (!noCalls)
                        if (auto v = anyVar('c')) return v->name + ".get()";
                    if (auto v = anyVar('e')) return v->name + ".value";
                    if (auto v = anyVar('s')) return v->name + ".length";
                    break;
                }
                }
            }
            return numLit();
        }
        std::string str(int d)
        {
            static const std::vector<std::string> words = {"alpha", "beta", "gamma", "delta", "nova", "spark", "ember", "river", "stone", "cloud"};
            for (int tries = 0; tries < 30; tries++)
            {
                switch (rnd(0, 7))
                {
                case 7: { std::string c; if (d > 0 && pickApi('s', d, c)) return "(" + c + ")"; break; }
                case 0:
                case 1: return "\"" + pick(words) + "\"";
                case 2: if (auto v = anyVar('s')) return v->name; break;
                case 3: return "(" + str(d - 1) + " + \"-\" + " + (d > 0 ? str(d - 1) : "\"x\"") + ")";
                case 4: return "f\"" + pick(words) + "={" + num(d > 0 ? d - 1 : 0) + "}\"";
                case 5: return "(" + str(d > 0 ? d - 1 : 0) + ")" + std::string(chance(50) ? ".toUpperCase()" : ".toLowerCase()");
                case 6: if (auto v = anyVar('e')) return v->name + ".variant"; break;
                }
            }
            return "\"" + pick(words) + "\"";
        }
        std::string boolean(int d)
        {
            for (int tries = 0; tries < 30; tries++)
            {
                switch (rnd(0, 7))
                {
                case 7: { std::string c; if (d > 0 && pickApi('b', d, c)) return "(" + c + ")"; break; }
                case 0:
                case 1:
                {
                    static const char *ops[] = {"==", "!=", "<", ">", "<=", ">="};
                    return "(" + num(d) + " " + ops[rnd(0, 5)] + " " + num(d) + ")";
                }
                case 2: if (auto v = anyVar('b')) return v->name; break;
                case 3: if (d > 0) return "(" + boolean(d - 1) + (chance(50) ? " && " : " || ") + boolean(d - 1) + ")"; break;
                case 4: if (d > 0) return "!" + boolean(d - 1); break;
                case 5: return "(" + str(0) + (chance(50) ? " == " : " != ") + str(0) + ")";
                case 6: if (auto v = anyVar('a')) return v->name + ".includes(" + num(0) + ")"; break;
                }
            }
            return "true";
        }
        std::string anyExpr(int d)
        {
            switch (rnd(0, 3)) { case 0: return str(d); case 1: return boolean(d); default: return num(d); }
        }
        std::string joinArgs(int maxArgs = 3)
        {
            std::string s;
            int k = rnd(1, maxArgs);
            for (int i = 0; i < k; i++) s += (i ? ", " : "") + anyExpr(1);
            return s;
        }

        // ── statement machinery ─────────────────────────────────────────────
        void block(int budget)
        {
            while (budget > 0) budget -= stmt(budget);
        }
        void split(int budget, int parts, std::vector<int> &out)
        {
            out.assign(parts, 1);
            for (int left = budget - parts; left > 0; left--) out[rng() % parts]++;
        }
        struct Kind
        {
            int minCost, weight;
            bool ok;
            std::function<int(int)> run;
        };
        int stmt(int budget)
        {
            bool top = depth == 0;
            bool nest = depth < 3;
            bool loops = nest && loopDepth < 2;
            bool hasNum = anyVar('n', true) || anyVar('o', true);
            std::vector<Kind> kinds = {
                {1, 8, true, [&](int) { return declNum(); }},
                {1, 4, true, [&](int) { return declStr(); }},
                {1, 3, true, [&](int) { return declBool(); }},
                {1, 4, true, [&](int) { return declArray(); }},
                {1, 3, true, [&](int) { return declObject(); }},
                {1, 8, hasNum, [&](int) { return assign(); }},
                {1, 14, true, [&](int) { return println(); }},
                {1, 16, true, [&](int) { return apiStmt(); }},
                {4, 2, true, [&](int) { return fileRoundTrip(); }},
                {3, 3, true, [&](int) { return collectionDemo(); }},
                {1, 2, anyVar('a') != nullptr, [&](int) { return arrayOp(); }},
                {1, 2, anyVar('a') != nullptr, [&](int) { return destructure(); }},
                {1, 3, anyVar('a') != nullptr, [&](int) { return higherOrder(); }},
                {1, 2, true, [&](int) { return ternaryDecl(); }},
                {1, 2, true, [&](int) { return postfixIf(); }},
                {1, 3, !callable().empty(), [&](int) { return callStmt(); }},
                {1, 2, !noCalls && anyVar('c') != nullptr, [&](int) { return methodCall(); }},
                {1, 2, !events.empty() && !noCalls, [&](int) { return emitEvent(); }},
                {2, 8, nest, [&](int b) { return ifStmt(b); }},
                {2, 2, nest, [&](int b) { return unlessStmt(b); }},
                {3, 4, nest, [&](int b) { return switchStmt(b); }},
                {3, 3, nest && anyVar('n') != nullptr, [&](int b) { return matchStmt(b); }},
                {2, 6, loops, [&](int b) { return forC(b); }},
                {2, 3, loops && anyVar('a') != nullptr, [&](int b) { return forOf(b); }},
                {2, 2, loops && anyVar('o') != nullptr, [&](int b) { return forIn(b); }},
                {2, 2, loops, [&](int b) { return rangeLoop(b); }},
                {2, 2, loops && anyVar('a') != nullptr, [&](int b) { return eachLoop(b); }},
                {4, 3, loops, [&](int b) { return whileLike(b); }},
                {2, 2, loops, [&](int b) { return repeatLoop(b); }},
                {3, 3, canBreak, [&](int) { return breakContinue(); }},
                {3, 4, nest && !inFunction, [&](int b) { return funcDecl(b); }},
                {1, 2, !inFunction, [&](int) { return arrowDecl(); }},
                {3, 3, nest, [&](int b) { return tryStmt(b); }},
                {1, 1, inFunction, [&](int) { return deferStmt(); }},
                {1, 2, top, [&](int) { return structDecl(); }},
                {1, 3, top && !structs.empty(), [&](int) { return structInstance(); }},
                {1, 2, top, [&](int) { return enumDecl(); }},
                {1, 3, top && !enums.empty(), [&](int) { return enumUse(); }},
                {4, 2, top, [&](int b) { return classDecl(b); }},
                {1, 3, top && !classes.empty(), [&](int) { return classInstance(); }},
                {4, 2, top, [&](int) { return namespaceDecl(); }},
                {3, 2, top, [&](int) { return eventDecl(); }},
                {5, 2, depth < 2 && !inFunction, [&](int) { return generatorDecl(); }},
            };
            int total = 0;
            for (auto &k : kinds)
                if (k.ok && k.minCost <= budget) total += k.weight;
            int r = rnd(1, std::max(total, 1)), acc = 0;
            for (auto &k : kinds)
            {
                if (!(k.ok && k.minCost <= budget)) continue;
                acc += k.weight;
                if (r <= acc) return k.run(budget);
            }
            return println();
        }

        // ── simple statements ───────────────────────────────────────────────
        int declNum()
        {
            std::string n = id("n");
            bool isConst = chance(25);
            emit(std::string(isConst ? "const " : "let ") + n + " = " + num(2) + ";");
            declare({n, 'n', !isConst, {}});
            return 1;
        }
        int declStr()
        {
            std::string n = id("s");
            bool isConst = chance(30);
            emit(std::string(isConst ? "const " : "let ") + n + " = " + str(2) + ";");
            declare({n, 's', !isConst, {}});
            return 1;
        }
        int declBool()
        {
            std::string n = id("b");
            emit("let " + n + " = " + boolean(2) + ";");
            declare({n, 'b', false, {}});
            return 1;
        }
        int declArray()
        {
            std::string n = id("a");
            int k = rnd(3, 6);
            std::string s = "[";
            for (int i = 0; i < k; i++) s += (i ? ", " : "") + num(0);
            emit("let " + n + " = " + s + "];");
            declare({n, 'a', true, {}});
            return 1;
        }
        int declObject()
        {
            std::string n = id("o");
            std::vector<std::string> f = {"a", "b", "c"};
            f.resize(rnd(2, 3));
            std::string s = "{ ";
            for (size_t i = 0; i < f.size(); i++) s += (i ? ", " : "") + f[i] + ": " + num(1);
            emit("let " + n + " = " + s + " };");
            declare({n, 'o', true, f});
            return 1;
        }
        int assign()
        {
            auto nv = anyVar('n', true);
            auto ov = anyVar('o', true);
            bool useObj = ov && (!nv || chance(35));
            std::string target = useObj ? ov->name + "." + pick(ov->fields) : nv->name;
            switch (rnd(0, 3))
            {
            case 0: emit(target + " = (" + num(2) + ") % 1000;"); break;
            case 1: emit(target + " += " + std::to_string(rnd(1, 9)) + ";"); break;
            case 2: emit(target + " -= " + std::to_string(rnd(1, 9)) + ";"); break;
            default: emit(target + (chance(50) ? "++;" : "--;")); break;
            }
            return 1;
        }
        int println()
        {
            emit(std::string(chance(85) ? "Std.println(" : "Std.print(") + joinArgs() + ");");
            return 1;
        }
        int apiStmt()
        {
            int r = rnd(0, 9);
            char ret = r < 3 ? 'n' : r < 5 ? 's' : r < 6 ? 'b' : r < 7 ? 'a' : 'x';
            std::string call;
            if (!pickApi(ret, 2, call)) return println();
            std::string name;
            switch (ret)
            {
            case 'n': name = id("n"); emit("let " + name + " = " + wrapNum(call) + ";"); declare({name, 'n', true, {}}); break;
            case 's': name = id("s"); emit("let " + name + " = " + call + ";"); declare({name, 's', true, {}}); break;
            case 'b': name = id("b"); emit("let " + name + " = " + call + ";"); declare({name, 'b', false, {}}); break;
            case 'a': name = id("a"); emit("let " + name + " = " + wrapArr(call) + ";"); declare({name, 'a', true, {}}); break;
            default:
                if (chance(60)) emit("Std.println(" + call + ");");
                else { name = id("x"); emit("let " + name + " = " + call + ";"); }
            }
            return 1;
        }
        int fileRoundTrip() // real file I/O in the temp dir: write, read back, append, remove
        {
            std::string p = id("s");
            emit("let " + p + " = Std.FileSystem.Join(Std.FileSystem.TempDir(), \"novac_gen_" + std::to_string(counter) + ".txt\");");
            declare({p, 's', false, {}});
            emit("Std.FileSystem.WriteFile(" + p + ", " + str(1) + ");");
            emit("Std.println(Std.FileSystem.ReadFile(" + p + "));");
            emit("Std.FileSystem.Remove(" + p + ");");
            return 4;
        }
        int collectionDemo()
        {
            std::string v = id("x");
            switch (rnd(0, 3))
            {
            case 0:
                emit("let " + v + " = Std.Collections.Stack([" + num(0) + ", " + num(0) + "]);");
                emit(v + ".push(" + num(1) + ");");
                emit("Std.println(" + v + ".pop(), " + v + ".size());");
                break;
            case 1:
                emit("let " + v + " = Std.Collections.Queue([" + num(0) + ", " + num(0) + "]);");
                emit(v + ".enqueue(" + num(1) + ");");
                emit("Std.println(" + v + ".dequeue(), " + v + ".size());");
                break;
            case 2:
                emit("let " + v + " = Std.Map.new();");
                emit(v + ".set(" + str(1) + ", " + num(1) + ");");
                emit("Std.println(" + v + ".has(" + str(0) + "), " + v + ".get(\"alpha\"));");
                break;
            default:
                emit("let " + v + " = Std.Set.new([" + num(0) + ", " + num(0) + "]);");
                emit(v + ".add(" + num(1) + ");");
                emit("Std.println(" + v + ".has(" + num(0) + "));");
            }
            return 3;
        }
        int arrayOp()
        {
            auto v = anyVar('a');
            bool locked = std::find(iterating.begin(), iterating.end(), v->name) != iterating.end();
            switch (rnd(locked ? 1 : 0, 2))
            {
            case 0: emit(v->name + ".push(" + num(1) + ");"); break;
            case 1: emit(v->name + "[Std.Math.abs(" + num(1) + ") % " + v->name + ".length] = (" + num(1) + ") % 1000;"); break;
            default: emit("Std.println(" + v->name + ".join(\", \"));"); break;
            }
            return 1;
        }
        int destructure()
        {
            auto v = anyVar('a');
            std::string p = id("n"), q = id("n");
            emit("let [" + p + ", " + q + "] = " + v->name + ";");
            declare({p, 'n', false, {}});
            declare({q, 'n', false, {}});
            return 1;
        }
        int higherOrder()
        {
            auto v = anyVar('a');
            std::string src = v->name;
            int k = rnd(0, 3);
            if (k == 3)
            {
                std::string n = id("n");
                emit("let " + n + " = " + src + ".reduce((p, q) => p + q, " + numLit() + ");");
                declare({n, 'n', false, {}});
                return 1;
            }
            std::string n = id("a"), expr;
            if (k == 0) expr = src + ".map(x => (x * " + std::to_string(rnd(2, 5)) + ") % 1000)";
            else if (k == 1) expr = src + ".filter(x => x % " + std::to_string(rnd(2, 4)) + " == 0)";
            else expr = "[" + numLit() + ", ..." + src + ", " + numLit() + "]";
            emit("let " + n + " = " + expr + ";");
            if (k != 1) declare({n, 'a', true, {}});
            else emit("Std.println(" + n + ".length);"); // filter results may be empty: keep them out of the array pool
            return k == 1 ? 2 : 1;
        }
        int ternaryDecl()
        {
            std::string n = id("n");
            emit("let " + n + " = " + boolean(1) + " ? " + num(1) + " : " + num(1) + ";");
            declare({n, 'n', false, {}});
            return 1;
        }
        int postfixIf()
        {
            emit("Std.println(" + anyExpr(1) + ") if " + boolean(1) + ";");
            return 1;
        }
        int callStmt()
        {
            auto fs = callable();
            Var *f = fs[rng() % fs.size()];
            int arity = std::stoi(f->fields[0]);
            std::string s = f->name + "(";
            for (int i = 0; i < arity; i++) s += (i ? ", " : "") + num(1);
            emit("Std.println(" + s + "));");
            return 1;
        }
        int methodCall()
        {
            emit(anyVar('c')->name + ".bump(" + num(1) + ");");
            return 1;
        }
        int emitEvent()
        {
            emit("emit \"" + pick(events) + "\", " + num(1) + ";");
            return 1;
        }
        int deferStmt()
        {
            emit("defer Std.println(\"cleanup " + std::to_string(++counter) + "\");");
            return 1;
        }

        // ── control flow ────────────────────────────────────────────────────
        int ifStmt(int budget)
        {
            int rest = budget - 1;
            bool elseIf = rest >= 3 && chance(30), hasElse = rest >= 2 && chance(55);
            int parts = 1 + (elseIf ? 1 : 0) + (hasElse ? 1 : 0);
            int total = std::min(rest, parts + rnd(0, 3));
            std::vector<int> sz;
            split(total, parts, sz);
            int i = 0;
            open("if " + boolean(2));
            block(sz[i++]);
            close();
            if (elseIf) { chainOpen("else if " + boolean(2)); block(sz[i++]); close(); }
            if (hasElse) { chainOpen("else"); block(sz[i++]); close(); }
            return 1 + total;
        }
        int unlessStmt(int budget)
        {
            int b = rnd(1, std::min(3, budget - 1));
            open("unless " + boolean(1));
            block(b);
            close();
            return 1 + b;
        }
        int switchStmt(int budget)
        {
            int cases = std::max(1, std::min(rnd(2, 4), budget - 2));
            int total = std::min(budget - 1, cases + 1 + rnd(0, 3));
            std::vector<int> sz;
            split(total, cases + 1, sz);
            emit("switch Std.Math.abs(" + num(1) + ") % " + std::to_string(cases) + " {");
            ind++; depth++;
            bool savedBreak = canBreak;
            canBreak = false;
            for (int i = 0; i <= cases; i++)
            {
                emit(i < cases ? "case " + std::to_string(i) + ":" : std::string("default:"));
                ind++; scopes.push_back({});
                block(sz[i]);
                if (i < cases) emit("break");
                scopes.pop_back(); ind--;
            }
            canBreak = savedBreak;
            depth--; ind--;
            emit("}");
            return 1 + total;
        }
        int matchStmt(int budget)
        {
            int arms = std::max(1, std::min(rnd(2, 3), budget - 2));
            int total = std::min(budget - 1, arms + 1 + rnd(0, 2));
            std::vector<int> sz;
            split(total, arms + 1, sz);
            auto v = anyVar('n');
            open("match " + v->name);
            bool savedBreak = canBreak;
            canBreak = false;
            for (int i = 0; i <= arms; i++)
            {
                if (i < arms)
                    emit("when " + std::to_string(i * 2) + (chance(40) ? ", " + std::to_string(i * 2 + 1) : "") + " {");
                else
                    emit("default {");
                ind++; scopes.push_back({});
                block(sz[i]);
                scopes.pop_back(); ind--;
                emit("}");
            }
            canBreak = savedBreak;
            close();
            return 1 + total;
        }

        template <class F> int loopWrap(int budget, const std::string &head, F decl)
        {
            int b = rnd(1, std::min(4, budget - 1));
            bool savedBreak = canBreak;
            open(head);
            decl();
            canBreak = true;
            loopDepth++;
            block(b);
            loopDepth--;
            canBreak = savedBreak;
            close();
            return 1 + b;
        }
        int forC(int budget)
        {
            std::string i = id("i");
            return loopWrap(budget, "for let " + i + " = 0; " + i + " < " + std::to_string(rnd(1, 4)) + "; " + i + "++", [&] { declare({i, 'n', false, {}}); });
        }
        int forOf(int budget)
        {
            auto a = anyVar('a');
            std::string v = id("n");
            iterating.push_back(a->name);
            int r = loopWrap(budget, "for let " + v + " of " + a->name, [&] { declare({v, 'n', false, {}}); });
            iterating.pop_back();
            return r;
        }
        int forIn(int budget)
        {
            auto o = anyVar('o');
            std::string k = id("s");
            return loopWrap(budget, "for let " + k + " in " + o->name, [&] { declare({k, 's', false, {}}); });
        }
        int rangeLoop(int budget)
        {
            std::string i = id("i");
            return loopWrap(budget, "for let " + i + " of 0.." + std::to_string(rnd(1, 4)), [&] { declare({i, 'n', false, {}}); });
        }
        int eachLoop(int budget)
        {
            auto a = anyVar('a');
            std::string v = id("n"), idx = id("n");
            iterating.push_back(a->name);
            int r = loopWrap(budget, "each " + v + ", " + idx + " of " + a->name, [&] { declare({v, 'n', false, {}}); declare({idx, 'n', false, {}}); });
            iterating.pop_back();
            return r;
        }
        int repeatLoop(int budget)
        {
            return loopWrap(budget, "repeat " + std::to_string(rnd(1, 4)), [] {});
        }
        int whileLike(int budget) // counter decl + loop + increment + body
        {
            std::string w = id("n");
            int k = rnd(1, 4), b = rnd(1, std::min(3, budget - 3));
            int kind = rnd(0, 2);
            emit("let " + w + " = 0;");
            declare({w, 'n', false, {}});
            bool savedBreak = canBreak;
            std::string tail;
            if (kind == 0) open("while " + w + " < " + std::to_string(k));
            else if (kind == 1) open("until " + w + " >= " + std::to_string(k));
            else { emit("do {"); ind++; scopes.push_back({}); depth++; tail = " while " + w + " < " + std::to_string(k) + ";"; }
            emit(w + "++;");
            canBreak = true;
            loopDepth++;
            block(b);
            loopDepth--;
            canBreak = savedBreak;
            close(tail);
            return 3 + b;
        }
        int breakContinue()
        {
            open("if " + boolean(1));
            emit(chance(60) ? "break;" : "continue;");
            close();
            return 2;
        }

        // ── functions ───────────────────────────────────────────────────────
        int funcDecl(int budget)
        {
            int arity = rnd(0, 2);
            std::string name = id("f");
            int b = rnd(1, std::min(4, budget - 2));
            std::string head = "function " + name + "(";
            std::vector<std::string> ps;
            for (int i = 0; i < arity; i++) ps.push_back(id("p"));
            for (int i = 0; i < arity; i++) head += (i ? ", " : "") + ps[i];
            head += ")";
            bool sNo = noCalls, sFn = inFunction, sBr = canBreak;
            int sLoop = loopDepth;
            noCalls = true; inFunction = true; canBreak = false; loopDepth = 0;
            open(head);
            for (auto &p : ps) declare({p, 'n', false, {}});
            block(b);
            emit("return " + num(2) + ";");
            close();
            noCalls = sNo; inFunction = sFn; canBreak = sBr; loopDepth = sLoop;
            declare({name, 'f', false, {std::to_string(arity)}});
            return 2 + b;
        }
        int arrowDecl()
        {
            int arity = rnd(1, 2);
            std::string name = id("g"), params;
            std::vector<Var> ps;
            for (int i = 0; i < arity; i++)
            {
                std::string p = id("p");
                params += (i ? ", " : "") + p;
                ps.push_back({p, 'n', false, {}});
            }
            bool sNo = noCalls;
            noCalls = true;
            scopes.push_back({});
            for (auto &p : ps) declare(p);
            std::string body = num(2);
            scopes.pop_back();
            noCalls = sNo;
            emit("let " + name + " = (" + params + ") => " + body + ";");
            declare({name, 'f', false, {std::to_string(arity)}});
            return 1;
        }
        int tryStmt(int budget)
        {
            int rest = budget - 1;
            bool hasFinally = rest >= 3 && chance(40);
            int parts = 2 + (hasFinally ? 1 : 0);
            int total = std::min(rest, parts + rnd(0, 3));
            std::vector<int> sz;
            split(total, parts, sz);
            open("try");
            bool doThrow = sz[0] >= 2 && chance(60);
            block(doThrow ? sz[0] - 1 : sz[0]);
            if (doThrow) emit(chance(50) ? "throw " + str(1) + ";" : "throw " + num(1) + ";");
            close();
            std::string e = id("e");
            chainOpen("catch " + e);
            emit("Std.println(\"caught\", " + e + ");");
            if (sz[1] > 1) block(sz[1] - 1);
            close();
            if (hasFinally) { chainOpen("finally"); block(sz[2]); close(); }
            return 1 + total;
        }
        int generatorDecl()
        {
            std::string g = id("f"), p = id("p"), v = id("g");
            open("function generator " + g + "(" + p + ")");
            emit("yield " + p + ";");
            emit("yield " + p + " + 1;");
            close();
            emit("let " + v + " = " + g + "(" + num(1) + ");");
            emit("Std.println(" + v + ".next());");
            return 5;
        }

        // ── declarations ────────────────────────────────────────────────────
        int structDecl()
        {
            std::string n = id("S");
            emit("struct " + n + " { x: number = 0, y: number = 0 }");
            structs.push_back(n);
            return 1;
        }
        int structInstance()
        {
            std::string v = id("o");
            emit("let " + v + " = " + pick(structs) + "({ x: " + num(1) + ", y: " + num(1) + " });");
            declare({v, 'o', true, {"x", "y"}});
            return 1;
        }
        int enumDecl()
        {
            static const std::vector<std::string> names = {"Red", "Green", "Blue", "Amber", "Violet"};
            EnumInfo e;
            e.name = id("E");
            int k = rnd(2, 4);
            std::string s = "enum " + e.name + " { ";
            for (int i = 0; i < k; i++)
            {
                e.variants.push_back(names[i]);
                s += (i ? ", " : "") + names[i] + " = " + std::to_string(i * 10);
            }
            emit(s + " }");
            enums.push_back(e);
            return 1;
        }
        int enumUse()
        {
            auto &e = pick(enums);
            std::string v = id("e");
            emit("let " + v + " = " + e.name + "." + pick(e.variants) + ";");
            declare({v, 'e', false, {}});
            return 1;
        }
        int classDecl(int budget)
        {
            if (!classes.empty() && budget >= 3 && chance(40))
            {
                std::string base = pick(classes), n = id("C");
                open("class " + n + " extends " + base);
                emit("constructor(start) {"); ind++; emit("Super(start);"); ind--; emit("}");
                emit("twice() {"); ind++; emit("return this.get() * 2;"); ind--; emit("}");
                close();
                classes.push_back(n);
                return 3;
            }
            std::string n = id("C");
            open("class " + n);
            emit("total: 0");
            emit("constructor(start) {"); ind++; emit("this.total = start;"); ind--; emit("}");
            emit("bump(n) {"); ind++; emit("this.total = (this.total + n) % 1000;"); ind--; emit("}");
            emit("get() {"); ind++; emit("return this.total;"); ind--; emit("}");
            close();
            classes.push_back(n);
            return 4;
        }
        int classInstance()
        {
            std::string v = id("c");
            emit("let " + v + " = " + pick(classes) + "(" + num(1) + ");");
            declare({v, 'c', false, {}});
            return 1;
        }
        int namespaceDecl()
        {
            std::string ns = id("Ns"), k = std::to_string(rnd(1, 9));
            open("namespace " + ns);
            emit("const K = " + k + ";");
            emit("function f(a) {"); ind++; emit("return a + K;"); ind--; emit("}");
            close();
            declare({ns + ".f", 'f', false, {"1"}});
            declare({ns + ".K", 'n', false, {}});
            return 4;
        }
        int eventDecl()
        {
            std::string ev = "ev" + std::to_string(++counter);
            bool sNo = noCalls;
            noCalls = true;
            emit("on \"" + ev + "\" (d) {");
            ind++; scopes.push_back({});
            declare({"d", 'n', false, {}});
            emit("Std.println(f\"" + ev + " got {d + " + numLit() + "}\");");
            scopes.pop_back(); ind--;
            emit("}");
            noCalls = sNo;
            events.push_back(ev);
            emit("emit \"" + ev + "\", " + num(1) + ";");
            return 3;
        }
    };
} // namespace

    std::string generateRandomProgram(int statements, uint64_t seed)
    {
        Gen g(seed);
        return g.run(statements < 1 ? 1 : statements, seed);
    }

    void regCodegen(StdCtx &c)
    {
        Val R = sx::ns(c, "Random");
        sx::def(R, "code", [c](ValVec a, auto) -> Val
                {
            int n = (int)sx::num(a, 0, 10);
            if (n < 1 || n > 100000) { c.fail("Std.Random.code(statements, {seed}): statements must be 1..100000"); return nova_null(); }
            uint64_t seed;
            if (a.size() > 1 && a[1] && a[1].isObject() && sx::optNum(a[1], "seed", -1) >= 0)
                seed = (uint64_t)sx::optNum(a[1], "seed", 0);
            else
                seed = std::random_device{}() % 1000000;
            return nova_str(generateRandomProgram(n, seed)); });
    }
} // namespace novac
