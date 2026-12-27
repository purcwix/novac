// Native kit: embeds Node.js (libnode / V8) inside novac. No child process.
//
//   Std.FFI.dinclude("kits/nodejs/out/main.so")     // or Std.FFI.includeKit("nodejs")
//   let console = Std.NodeJs.eval("console");  console.log(80)
//   let fs = Std.NodeJs.require("fs");         fs.readFileSync("a.txt", "utf8")
//   Std.NodeJs.await(Std.NodeJs.eval("fetch('https://example.com').then(r => r.status)"))
//
// JS undefined/null/boolean/number/bigint/string/Array/plain Object become plain Nova values (copies);
// functions, classes, Maps, Promises, Buffers, instances... become live proxies (property access, calls,
// indexing, iteration, printing, + - * / == forwarded to JS).
//
// Build: see build.sh (needs libnode, i.e. Node built with --shared, plus its headers).
#include "node.h"
#include "uv.h"
#include "v8.h"
#include "vm/vm.h"
#include <iostream>
#include <memory>
#include <string>
#include <vector>

using namespace novac;

namespace
{
    Executor *g_exe = nullptr;
    std::unique_ptr<node::MultiIsolatePlatform> g_platform;
    std::unique_ptr<node::CommonEnvironmentSetup> g_setup;
    v8::Isolate *g_isolate = nullptr;
    bool g_ready = false;
    std::string g_initError;

    [[noreturn]] void throwNova(const std::string &m) { throw ThrowSignal{nova_str(m)}; }

    // Enters isolate + context scopes for the duration of a call into JS
    struct Enter
    {
        v8::Locker locker;
        v8::Isolate::Scope iso;
        v8::HandleScope handles;
        v8::Local<v8::Context> ctx;
        v8::Context::Scope cs;
        Enter() : locker(g_isolate), iso(g_isolate), handles(g_isolate), ctx(g_setup->context()), cs(ctx) {}
    };

    std::string utf8(v8::Isolate *iso, v8::Local<v8::Value> v)
    {
        v8::String::Utf8Value s(iso, v);
        return *s ? std::string(*s, (size_t)s.length()) : std::string();
    }
    v8::Local<v8::String> jsStr(const std::string &s)
    {
        return v8::String::NewFromUtf8(g_isolate, s.data(), v8::NewStringType::kNormal, (int)s.size()).ToLocalChecked();
    }

    std::string describe(v8::TryCatch &tc, v8::Local<v8::Context> ctx)
    {
        std::string msg = tc.HasCaught() ? utf8(g_isolate, tc.Exception()) : "unknown JavaScript error";
        v8::Local<v8::Value> stack;
        if (tc.HasCaught() && tc.StackTrace(ctx).ToLocal(&stack) && stack->IsString())
            msg = utf8(g_isolate, stack);
        return msg;
    }

    void pump() // run pending timers/IO/microtasks without blocking
    {
        uv_run(g_setup->event_loop(), UV_RUN_NOWAIT);
        g_platform->DrainTasks(g_isolate);
        g_isolate->PerformMicrotaskCheckpoint();
    }

    void ensureInit()
    {
        if (g_ready) return;
        if (!g_initError.empty()) throwNova(g_initError);
        std::vector<std::string> args = {"novac"}, execArgs, errors;
        auto result = node::InitializeOncePerProcess(
            args, {node::ProcessInitializationFlags::kNoInitializeV8, node::ProcessInitializationFlags::kNoInitializeNodeV8Platform});
        if (result->early_return()) { g_initError = "Node.js failed to initialise"; throwNova(g_initError); }
        g_platform = node::MultiIsolatePlatform::Create(4);
        v8::V8::InitializePlatform(g_platform.get());
        v8::V8::Initialize();
        g_setup = node::CommonEnvironmentSetup::Create(g_platform.get(), &errors, result->args(), result->exec_args());
        if (!g_setup)
        {
            g_initError = "Node.js environment setup failed";
            for (auto &e : errors) g_initError += ": " + e;
            throwNova(g_initError);
        }
        g_isolate = g_setup->isolate();
        {
            Enter in;
            v8::MaybeLocal<v8::Value> r = node::LoadEnvironment(
                g_setup->env(),
                "globalThis.require = require('module').createRequire(process.cwd() + '/');");
            if (r.IsEmpty()) { g_initError = "Node.js bootstrap failed"; throwNova(g_initError); }
        }
        g_ready = true;
    }

    // ── proxies ─────────────────────────────────────────────────────────────
    struct JsRef
    {
        v8::Global<v8::Value> value;
        v8::Global<v8::Value> self; // `this` for calls (the object a method was read from)
        JsRef(v8::Local<v8::Value> v, v8::Local<v8::Value> thisArg) : value(g_isolate, v), self(g_isolate, thisArg) {}
    };

    Val toNova(v8::Local<v8::Value> v, bool live, v8::Local<v8::Value> thisArg = {}, int depth = 0);
    v8::Local<v8::Value> toJs(const Val &val, int depth = 0);

    JsRef *proxyRef(const Val &v)
    {
        if (!v || !v.isObject() || !v->overloads) return nullptr;
        Val p = v->obj->get("__jsptr");
        return p && p.isNumber() ? (JsRef *)(uintptr_t)p->nval : nullptr;
    }
    bool isKwargsMarker(const Val &) { return false; }

    v8::Local<v8::Value> helper(const char *src) // small JS helpers, compiled once per call site
    {
        v8::Local<v8::Context> ctx = g_isolate->GetCurrentContext();
        v8::Local<v8::Script> s = v8::Script::Compile(ctx, jsStr(src)).ToLocalChecked();
        return s->Run(ctx).ToLocalChecked();
    }

    Val callJs(v8::Local<v8::Value> fn, v8::Local<v8::Value> thisArg, const ValVec &a, bool asNew, bool live)
    {
        if (!fn->IsFunction()) throwNova("not a function (it is a JavaScript " + utf8(g_isolate, fn->TypeOf(g_isolate)) + ")");
        v8::Local<v8::Context> ctx = g_isolate->GetCurrentContext();
        std::vector<v8::Local<v8::Value>> argv;
        for (auto &x : a) argv.push_back(toJs(x));
        v8::TryCatch tc(g_isolate);
        v8::MaybeLocal<v8::Value> r = asNew
            ? fn.As<v8::Function>()->NewInstance(ctx, (int)argv.size(), argv.data()).ToLocal(&thisArg) ? v8::MaybeLocal<v8::Value>(thisArg) : v8::MaybeLocal<v8::Value>()
            : fn.As<v8::Function>()->Call(ctx, thisArg.IsEmpty() ? v8::Undefined(g_isolate).As<v8::Value>() : thisArg, (int)argv.size(), argv.data());
        std::cout.flush();
        v8::Local<v8::Value> out;
        if (!r.ToLocal(&out)) throwNova(describe(tc, ctx));
        pump();
        return toNova(out, live);
    }

    Val makeProxy(v8::Local<v8::Value> v, bool live, v8::Local<v8::Value> thisArg)
    {
        auto ref = std::make_shared<JsRef>(v, thisArg.IsEmpty() ? v8::Local<v8::Value>(v8::Undefined(g_isolate)) : thisArg);
        Val obj = nova_obj();
        obj->obj->set("__jsptr", nova_num((double)(uintptr_t)ref.get()));
        obj->overloads = std::make_shared<ValMap>();
        auto &ov = *obj->overloads;
        auto def = [&](const std::string &key, std::function<Val(ValVec)> f)
        { ov[key] = NovaValue::makeNative([f, ref](ValVec a, std::shared_ptr<Scope>) -> Val { return f(std::move(a)); }, key); };

        def("prop:get", [ref, live](ValVec a) -> Val
            {
            Enter in;
            std::string key = a.size() > 1 ? a[1].asString() : "";
            v8::Local<v8::Value> self = ref->value.Get(g_isolate);
            if (!self->IsObject()) return Val(nullptr);
            v8::Local<v8::Value> r;
            v8::TryCatch tc(g_isolate);
            if (!self.As<v8::Object>()->Get(in.ctx, jsStr(key)).ToLocal(&r)) throwNova(describe(tc, in.ctx));
            if (r->IsUndefined()) return Val(nullptr);
            return toNova(r, live, self); });

        def("prop:set", [ref](ValVec a) -> Val
            {
            Enter in;
            if (a.size() < 3) return nova_null();
            v8::Local<v8::Value> self = ref->value.Get(g_isolate);
            if (self->IsObject()) self.As<v8::Object>()->Set(in.ctx, jsStr(a[1].asString()), toJs(a[2])).Check();
            return a[2]; });

        def("subscript:get", [ref, live](ValVec a) -> Val
            {
            Enter in;
            v8::Local<v8::Value> self = ref->value.Get(g_isolate), r;
            if (!self->IsObject() || !self.As<v8::Object>()->Get(in.ctx, toJs(a.size() > 1 ? a[1] : nova_null())).ToLocal(&r)) return Val(nullptr);
            return toNova(r, live, self); });

        def("subscript:set", [ref](ValVec a) -> Val
            {
            Enter in;
            if (a.size() < 3) return nova_null();
            v8::Local<v8::Value> self = ref->value.Get(g_isolate);
            if (self->IsObject()) self.As<v8::Object>()->Set(in.ctx, toJs(a[1]), toJs(a[2])).Check();
            return a[2]; });

        def("call", [ref, live](ValVec a) -> Val
            {
            Enter in;
            return callJs(ref->value.Get(g_isolate), ref->self.Get(g_isolate), a, false, live); });

        def("cast:string", [ref](ValVec) -> Val
            {
            Enter in;
            v8::Local<v8::String> s;
            if (!ref->value.Get(g_isolate)->ToString(in.ctx).ToLocal(&s)) return nova_str("<javascript object>");
            return nova_str(utf8(g_isolate, s)); });

        def("iter", [ref, live](ValVec) -> Val
            {
            Enter in;
            v8::Local<v8::Value> arr = helper("(x) => Array.from(x)");
            v8::Local<v8::Value> argv[1] = {ref->value.Get(g_isolate)}, r;
            v8::TryCatch tc(g_isolate);
            if (!arr.As<v8::Function>()->Call(in.ctx, v8::Undefined(g_isolate), 1, argv).ToLocal(&r)) throwNova(describe(tc, in.ctx));
            return toNova(r, live);
        });

        static const char *ops[] = {"+", "-", "*", "/", "%", "**", "==", "!=", "<", ">", "<=", ">="};
        for (const char *op : ops)
        {
            std::string jsop = std::string(op) == "==" ? "===" : std::string(op) == "!=" ? "!==" : op;
            for (int reflected = 0; reflected < 2; reflected++)
            {
                if (reflected && std::string(op).find_first_of("<>=!") != std::string::npos) continue;
                def(std::string(reflected ? "rbinary:" : "binary:") + op, [ref, live, jsop, reflected](ValVec a) -> Val
                    {
                    Enter in;
                    if (a.size() < 2) return nova_null();
                    v8::Local<v8::Value> fn = helper(("(a, b) => a " + jsop + " b").c_str());
                    v8::Local<v8::Value> self = ref->value.Get(g_isolate);
                    v8::Local<v8::Value> other = toJs(reflected ? a[0] : a[1]);
                    v8::Local<v8::Value> argv[2] = {reflected ? other : self, reflected ? self : other}, r;
                    v8::TryCatch tc(g_isolate);
                    if (!fn.As<v8::Function>()->Call(in.ctx, v8::Undefined(g_isolate), 2, argv).ToLocal(&r)) throwNova(describe(tc, in.ctx));
                    return toNova(r, live); });
            }
        }
        return obj;
    }

    bool plainObject(v8::Local<v8::Object> o) { return utf8(g_isolate, o->GetConstructorName()) == "Object"; }

    Val toNova(v8::Local<v8::Value> v, bool live, v8::Local<v8::Value> thisArg, int depth)
    {
        v8::Local<v8::Context> ctx = g_isolate->GetCurrentContext();
        if (v.IsEmpty() || v->IsNullOrUndefined()) return nova_null();
        if (v->IsBoolean()) return nova_bool(v->BooleanValue(g_isolate));
        if (v->IsNumber()) return nova_num(v.As<v8::Number>()->Value());
        if (v->IsBigInt())
        {
            v8::Local<v8::String> s;
            if (v->ToString(ctx).ToLocal(&s)) return NovaValue::makeBigInt(utf8(g_isolate, s));
            return nova_num(0);
        }
        if (v->IsString()) return nova_str(utf8(g_isolate, v));
        if (!live && depth < 64 && v->IsArray() && !v->IsTypedArray())
        {
            v8::Local<v8::Array> a = v.As<v8::Array>();
            ValVec items;
            for (uint32_t i = 0; i < a->Length(); i++)
            {
                v8::Local<v8::Value> x;
                if (a->Get(ctx, i).ToLocal(&x)) items.push_back(toNova(x, false, {}, depth + 1));
            }
            return nova_arr(std::move(items));
        }
        if (!live && depth < 64 && v->IsObject() && !v->IsFunction() && plainObject(v.As<v8::Object>()))
        {
            v8::Local<v8::Object> o = v.As<v8::Object>();
            Val out = nova_obj();
            v8::Local<v8::Array> keys;
            if (o->GetOwnPropertyNames(ctx, static_cast<v8::PropertyFilter>(v8::ONLY_ENUMERABLE | v8::SKIP_SYMBOLS)).ToLocal(&keys))
                for (uint32_t i = 0; i < keys->Length(); i++)
                {
                    v8::Local<v8::Value> k, x;
                    if (keys->Get(ctx, i).ToLocal(&k) && o->Get(ctx, k).ToLocal(&x)) out->obj->set(utf8(g_isolate, k), toNova(x, false, {}, depth + 1));
                }
            return out;
        }
        return makeProxy(v, live, thisArg);
    }

    // ── Nova -> JS ──────────────────────────────────────────────────────────
    void jsCallback(const v8::FunctionCallbackInfo<v8::Value> &info)
    {
        auto *fn = static_cast<Val *>(info.Data().As<v8::External>()->Value());
        try
        {
            ValVec a;
            for (int i = 0; i < info.Length(); i++) a.push_back(toNova(info[i], false));
            Val r = g_exe->callFunction(*fn, a, g_exe->globalScope);
            info.GetReturnValue().Set(toJs(r ? r : nova_null()));
        }
        catch (ThrowSignal &e)
        {
            g_isolate->ThrowException(v8::Exception::Error(jsStr(e.value ? e.value.asString() : "novac error")));
        }
        catch (std::exception &e)
        {
            g_isolate->ThrowException(v8::Exception::Error(jsStr(e.what())));
        }
    }

    v8::Local<v8::Value> toJs(const Val &val, int depth)
    {
        v8::Local<v8::Context> ctx = g_isolate->GetCurrentContext();
        if (!val || val.isNull()) return v8::Null(g_isolate);
        if (JsRef *p = proxyRef(val)) return p->value.Get(g_isolate);
        if (val.isBool()) return v8::Boolean::New(g_isolate, val.asBool());
        if (val.isNumber()) return v8::Number::New(g_isolate, val.asNumber());
        if (val.isString()) return jsStr(val->sval);
        if (val.isBigInt())
        {
            v8::Local<v8::Value> fn = helper("(s) => BigInt(s)");
            v8::Local<v8::Value> argv[1] = {jsStr(val->bigint->toString())}, r;
            if (fn.As<v8::Function>()->Call(ctx, v8::Undefined(g_isolate), 1, argv).ToLocal(&r)) return r;
            return v8::Undefined(g_isolate);
        }
        if (depth > 64) return v8::Null(g_isolate);
        if (val.isArray())
        {
            v8::Local<v8::Array> a = v8::Array::New(g_isolate, (int)val->arr->inner.size());
            for (size_t i = 0; i < val->arr->inner.size(); i++) a->Set(ctx, (uint32_t)i, toJs(val->arr->inner[i], depth + 1)).Check();
            return a;
        }
        if (val.isFunction() || (val.isObject() && val->overloads && val->overloads->count("call")))
        {
            Val *keep = new Val(val); // lives as long as the JS function (intentionally never freed: tiny)
            return v8::Function::New(ctx, jsCallback, v8::External::New(g_isolate, keep)).ToLocalChecked();
        }
        if (val.isObject())
        {
            v8::Local<v8::Object> o = v8::Object::New(g_isolate);
            for (const std::string &k : val->obj->keys()) o->Set(ctx, jsStr(k), toJs(val->obj->get(k), depth + 1)).Check();
            return o;
        }
        return jsStr(g_exe->stringify(val));
    }

    // ── Std.NodeJs.* ────────────────────────────────────────────────────────
    Val evalImpl(const ValVec &a, bool live)
    {
        ensureInit();
        if (a.empty() || !a[0].isString()) throwNova("Std.NodeJs.eval(code): expected a string of JavaScript");
        std::cout.flush();
        Enter in;
        v8::TryCatch tc(g_isolate);
        v8::Local<v8::Script> script;
        v8::Local<v8::Value> r;
        if (!v8::Script::Compile(in.ctx, jsStr(a[0]->sval)).ToLocal(&script) || !script->Run(in.ctx).ToLocal(&r)) throwNova(describe(tc, in.ctx));
        pump();
        return toNova(r, live);
    }

    void install(Val &N)
    {
        auto def = [&](const char *name, std::function<Val(ValVec)> f)
        { N->obj->set(name, NovaValue::makeNative([f](ValVec a, std::shared_ptr<Scope>) -> Val { return f(std::move(a)); }, name)); };

        def("eval", [](ValVec a) { return evalImpl(a, false); });
        def("evalRef", [](ValVec a) { return evalImpl(a, true); });
        def("exec", [](ValVec a) { evalImpl(a, false); return nova_null(); });
        def("require", [](ValVec a) -> Val
            {
            ensureInit();
            if (a.empty()) throwNova("Std.NodeJs.require(name)");
            Enter in;
            v8::Local<v8::Value> req, r;
            if (!in.ctx->Global()->Get(in.ctx, jsStr("require")).ToLocal(&req)) throwNova("require is not available");
            v8::TryCatch tc(g_isolate);
            v8::Local<v8::Value> argv[1] = {jsStr(a[0].asString())};
            if (!req.As<v8::Function>()->Call(in.ctx, v8::Undefined(g_isolate), 1, argv).ToLocal(&r)) throwNova(describe(tc, in.ctx));
            return toNova(r, false); });
        def("get", [](ValVec a) -> Val
            {
            ensureInit();
            Enter in;
            v8::Local<v8::Value> r;
            if (a.empty() || !in.ctx->Global()->Get(in.ctx, jsStr(a[0].asString())).ToLocal(&r) || r->IsUndefined()) return Val(nullptr);
            return toNova(r, false); });
        def("set", [](ValVec a) -> Val
            {
            ensureInit();
            if (a.size() < 2) throwNova("Std.NodeJs.set(name, value)");
            Enter in;
            in.ctx->Global()->Set(in.ctx, jsStr(a[0].asString()), toJs(a[1])).Check();
            return a[1]; });
        def("ref", [](ValVec a) -> Val
            {
            ensureInit();
            Enter in;
            return a.empty() ? nova_null() : makeProxy(toJs(a[0]), true, {}); });
        def("new", [](ValVec a) -> Val // Std.NodeJs.new(Ctor, ...args)
            {
            ensureInit();
            if (a.empty()) throwNova("Std.NodeJs.new(constructor, ...args)");
            Enter in;
            JsRef *p = proxyRef(a[0]);
            if (!p) throwNova("Std.NodeJs.new: first argument must be a JavaScript constructor");
            ValVec rest(a.begin() + 1, a.end());
            return callJs(p->value.Get(g_isolate), {}, rest, true, false); });
        def("toNova", [](ValVec a) -> Val
            {
            ensureInit();
            JsRef *p = a.empty() ? nullptr : proxyRef(a[0]);
            if (!p) return a.empty() ? nova_null() : a[0];
            Enter in;
            return toNova(p->value.Get(g_isolate), false); });
        def("isProxy", [](ValVec a) { return nova_bool(!a.empty() && proxyRef(a[0]) != nullptr); });
        def("run", [](ValVec) -> Val // spin the event loop until nothing is pending (timers, I/O, promises)
            {
            ensureInit();
            Enter in;
            node::SpinEventLoop(g_setup->env());
            return nova_null(); });
        def("await", [](ValVec a) -> Val // block until a Promise settles; returns its value or throws its reason
            {
            ensureInit();
            JsRef *p = a.empty() ? nullptr : proxyRef(a[0]);
            if (!p) return a.empty() ? nova_null() : a[0];
            Enter in;
            v8::Local<v8::Value> v = p->value.Get(g_isolate);
            if (!v->IsPromise()) return toNova(v, false);
            v8::Local<v8::Promise> pr = v.As<v8::Promise>();
            while (pr->State() == v8::Promise::kPending)
            {
                if (uv_run(g_setup->event_loop(), UV_RUN_ONCE) == 0) { g_platform->DrainTasks(g_isolate); g_isolate->PerformMicrotaskCheckpoint(); if (pr->State() == v8::Promise::kPending) throwNova("await: the promise can never settle (nothing left to run)"); }
                g_platform->DrainTasks(g_isolate);
                g_isolate->PerformMicrotaskCheckpoint();
            }
            if (pr->State() == v8::Promise::kRejected) { pr->MarkAsHandled(); throwNova("Promise rejected: " + utf8(g_isolate, pr->Result())); }
            return toNova(pr->Result(), false); });
        def("version", [](ValVec) { return nova_str(NODE_VERSION); });
        N->obj->set("kit", nova_str("nodejs"));
    }
} // namespace

extern "C"
#ifdef _WIN32
    __declspec(dllexport)
#else
    __attribute__((visibility("default")))
#endif
    void nova_kit_register(novac::Executor *exe)
{
    g_exe = exe;
    Val std_ = exe->globalScope->get("Std");
    if (!std_ || !std_.isObject()) return;
    Val N = nova_obj();
    install(N);
    std_->obj->set("NodeJs", N);
}
