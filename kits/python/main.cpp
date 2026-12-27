// Native kit: embeds CPython inside novac (no child process).
//
//   Std.dinclude("kits/python/out/main.so")        // or Std.includeKit("python")
//   Std.Python.eval("1 + 2")                        // -> 3
//   let math = Std.Python.import("math");  math.sqrt(16)
//   Std.Python.set("xs", [1, 2, 3]);  Std.Python.eval("sum(xs)")
//
// Values are converted both ways: None/bool/int/float/str/list/tuple/dict/set become the plain Nova values
// (copies); everything else (modules, functions, classes, instances) becomes a live proxy object that
// forwards property access, calls, indexing, iteration, operators and printing to Python.
#include <Python.h>
#include "vm/vm.h"
#include <iostream>
#include <memory>
#include <string>
#include <vector>

using namespace novac;

namespace
{
    Executor *g_exe = nullptr;
    bool g_ready = false;
    PyObject *g_globals = nullptr;

    [[noreturn]] void throwNova(const std::string &m) { throw ThrowSignal{nova_str(m)}; }

    std::string utf8(PyObject *s) // s: str object
    {
        Py_ssize_t n = 0;
        const char *p = PyUnicode_AsUTF8AndSize(s, &n);
        return p ? std::string(p, (size_t)n) : std::string();
    }

    std::string pyError() // fetches + clears the pending Python exception as "Type: message"
    {
        PyObject *t = nullptr, *v = nullptr, *tb = nullptr;
        PyErr_Fetch(&t, &v, &tb);
        PyErr_NormalizeException(&t, &v, &tb);
        std::string out = "PythonError";
        if (t)
            if (PyObject *n = PyObject_GetAttrString(t, "__name__")) { out = utf8(n); Py_DECREF(n); }
        if (v)
            if (PyObject *s = PyObject_Str(v)) { std::string m = utf8(s); Py_DECREF(s); if (!m.empty()) out += ": " + m; }
        PyErr_Clear();
        Py_XDECREF(t); Py_XDECREF(v); Py_XDECREF(tb);
        return out;
    }

    void ensureInit()
    {
        if (g_ready) return;
        Py_InitializeEx(0); // 0: don't let Python install its own signal handlers
        PyObject *m = PyImport_AddModule("__main__");
        g_globals = PyModule_GetDict(m);
        PyRun_SimpleString("import sys\nsys.argv = ['novac']\n");
        g_ready = true;
    }

    // Python's stdout and novac's std::cout buffer separately: sync them around every crossing
    void beforePy() { std::cout.flush(); std::fflush(stdout); }
    void afterPy()
    {
        PyObject *so = PySys_GetObject("stdout"); // borrowed
        if (so && so != Py_None)
            if (PyObject *r = PyObject_CallMethod(so, "flush", nullptr)) Py_DECREF(r); else PyErr_Clear();
    }

    struct PyRef
    {
        PyObject *o;
        explicit PyRef(PyObject *p) : o(p) {}                 // takes ownership of one reference
        ~PyRef() { if (o && Py_IsInitialized()) Py_DECREF(o); }
    };

    Val toNova(PyObject *o, bool live, int depth);
    PyObject *toPy(const Val &v, int depth = 0);

    PyObject *proxyPtr(const Val &v) // the PyObject behind a proxy, or nullptr
    {
        if (!v || !v.isObject() || !v->overloads) return nullptr;
        Val p = v->obj->get("__pyptr");
        if (!p || !p.isNumber()) return nullptr;
        return (PyObject *)(uintptr_t)p->nval;
    }

    bool isKwargs(const Val &v) { return v && v.isObject() && v->obj->get("__pykw") && v->obj->get("__pykw").asBool(); }

    // ── proxy ───────────────────────────────────────────────────────────────
    Val makeProxy(PyObject *o, bool live) // borrows o (INCREFs it)
    {
        Py_INCREF(o);
        auto ref = std::make_shared<PyRef>(o);
        Val obj = nova_obj();
        obj->obj->set("__pyptr", nova_num((double)(uintptr_t)o));
        obj->overloads = std::make_shared<ValMap>();
        auto &ov = *obj->overloads;
        auto def = [&](const char *key, std::function<Val(ValVec)> f)
        { ov[key] = NovaValue::makeNative([f, ref](ValVec a, std::shared_ptr<Scope>) -> Val { return f(std::move(a)); }, key); };

        def("prop:get", [ref, live](ValVec a) -> Val
            {
            std::string key = a.size() > 1 ? a[1].asString() : "";
            beforePy();
            PyObject *r = PyObject_GetAttrString(ref->o, key.c_str());
            if (!r)
            {
                PyErr_Clear();
                if (PyMapping_Check(ref->o)) { r = PyMapping_GetItemString(ref->o, key.c_str()); if (!r) PyErr_Clear(); }
                if (!r) return Val(nullptr); // undefined
            }
            Val out = toNova(r, live, 0);
            Py_DECREF(r);
            afterPy();
            return out; });

        def("prop:set", [ref](ValVec a) -> Val
            {
            if (a.size() < 3) return nova_null();
            std::string key = a[1].asString();
            PyObject *v = toPy(a[2]);
            if (PyObject_SetAttrString(ref->o, key.c_str(), v) != 0)
            {
                PyErr_Clear();
                if (!PyMapping_Check(ref->o) || PyMapping_SetItemString(ref->o, key.c_str(), v) != 0) { Py_DECREF(v); throwNova(pyError()); }
            }
            Py_DECREF(v);
            return a[2]; });

        def("subscript:get", [ref, live](ValVec a) -> Val
            {
            PyObject *k = toPy(a.size() > 1 ? a[1] : nova_null());
            PyObject *r = PyObject_GetItem(ref->o, k);
            Py_DECREF(k);
            if (!r) throwNova(pyError());
            Val out = toNova(r, live, 0);
            Py_DECREF(r);
            return out; });

        def("subscript:set", [ref](ValVec a) -> Val
            {
            if (a.size() < 3) return nova_null();
            PyObject *k = toPy(a[1]), *v = toPy(a[2]);
            int rc = PyObject_SetItem(ref->o, k, v);
            Py_DECREF(k); Py_DECREF(v);
            if (rc != 0) throwNova(pyError());
            return a[2]; });

        def("call", [ref, live](ValVec a) -> Val
            {
            PyObject *kw = nullptr;
            if (!a.empty() && isKwargs(a.back()))
            {
                kw = PyDict_New();
                for (const std::string &k : a.back()->obj->keys())
                {
                    if (k == "__pykw") continue;
                    Val v = a.back()->obj->get(k);
                    PyObject *pv = toPy(v);
                    PyDict_SetItemString(kw, k.c_str(), pv);
                    Py_DECREF(pv);
                }
                a.pop_back();
            }
            PyObject *args = PyTuple_New((Py_ssize_t)a.size());
            for (size_t i = 0; i < a.size(); i++) PyTuple_SET_ITEM(args, (Py_ssize_t)i, toPy(a[i]));
            beforePy();
            PyObject *r = PyObject_Call(ref->o, args, kw);
            Py_DECREF(args); Py_XDECREF(kw);
            if (!r) { afterPy(); throwNova(pyError()); }
            Val out = toNova(r, live, 0);
            Py_DECREF(r);
            afterPy();
            return out; });

        def("cast:string", [ref](ValVec) -> Val
            {
            PyObject *s = PyObject_Str(ref->o);
            if (!s) { PyErr_Clear(); return nova_str("<python object>"); }
            std::string r = utf8(s);
            Py_DECREF(s);
            return nova_str(r); });

        def("iter", [ref, live](ValVec) -> Val
            {
            PyObject *it = PyObject_GetIter(ref->o);
            if (!it) throwNova(pyError());
            ValVec items;
            while (PyObject *x = PyIter_Next(it))
            {
                items.push_back(toNova(x, live, 0));
                Py_DECREF(x);
                if (items.size() > 5000000) break; // guard against endless generators
            }
            Py_DECREF(it);
            if (PyErr_Occurred()) throwNova(pyError());
            return nova_arr(std::move(items)); });

        // operators: proxy <op> x  and  x <op> proxy
        struct Op { const char *sym; PyObject *(*fn)(PyObject *, PyObject *); int cmp; };
        static const Op ops[] = {
            {"+", PyNumber_Add, -1}, {"-", PyNumber_Subtract, -1}, {"*", PyNumber_Multiply, -1}, {"/", PyNumber_TrueDivide, -1},
            {"%", PyNumber_Remainder, -1}, {"==", nullptr, Py_EQ}, {"!=", nullptr, Py_NE}, {"<", nullptr, Py_LT},
            {">", nullptr, Py_GT}, {"<=", nullptr, Py_LE}, {">=", nullptr, Py_GE}};
        for (const Op &op : ops)
        {
            for (int reflected = 0; reflected < 2; reflected++)
            {
                if (reflected && op.cmp >= 0) continue;
                std::string key = std::string(reflected ? "rbinary:" : "binary:") + op.sym;
                def(key.c_str(), [ref, live, op, reflected](ValVec a) -> Val
                    {
                    if (a.size() < 2) return nova_null();
                    // binary: (self, other)   rbinary: (other, self)  -- see Executor::_evalBinary
                    PyObject *other = toPy(reflected ? a[0] : a[1]);
                    PyObject *l = reflected ? other : ref->o, *r = reflected ? ref->o : other;
                    PyObject *res = op.cmp >= 0 ? PyObject_RichCompare(l, r, op.cmp) : op.fn(l, r);
                    Py_DECREF(other);
                    if (!res) throwNova(pyError());
                    Val out = toNova(res, live, 0);
                    Py_DECREF(res);
                    return out; });
            }
        }
        def("unary:-", [ref, live](ValVec) -> Val
            {
            PyObject *r = PyNumber_Negative(ref->o);
            if (!r) throwNova(pyError());
            Val out = toNova(r, live, 0);
            Py_DECREF(r);
            return out; });
        return obj;
    }

    // ── Python -> Nova ──────────────────────────────────────────────────────
    // live=false: containers are copied into Nova arrays/objects; live=true: containers stay proxies
    Val toNova(PyObject *o, bool live, int depth)
    {
        if (o == Py_None) return nova_null();
        if (PyBool_Check(o)) return nova_bool(o == Py_True);
        if (PyLong_Check(o))
        {
            int overflow = 0;
            long long v = PyLong_AsLongLongAndOverflow(o, &overflow);
            if (!overflow && v > -(1LL << 53) && v < (1LL << 53)) return nova_num((double)v);
            PyErr_Clear();
            if (PyObject *s = PyObject_Str(o)) { std::string str = utf8(s); Py_DECREF(s); return NovaValue::makeBigInt(str); }
            PyErr_Clear();
            return nova_num(PyLong_AsDouble(o));
        }
        if (PyFloat_Check(o)) return nova_num(PyFloat_AsDouble(o));
        if (PyUnicode_Check(o)) return nova_str(utf8(o));
        if (PyBytes_Check(o) || PyByteArray_Check(o))
        {
            ValVec bytes;
            Py_ssize_t n = PyBytes_Check(o) ? PyBytes_GET_SIZE(o) : PyByteArray_GET_SIZE(o);
            const char *p = PyBytes_Check(o) ? PyBytes_AS_STRING(o) : PyByteArray_AS_STRING(o);
            for (Py_ssize_t i = 0; i < n; i++) bytes.push_back(nova_num((unsigned char)p[i]));
            return nova_arr(std::move(bytes));
        }
        if (!live && depth < 64)
        {
            if (PyList_CheckExact(o) || PyTuple_CheckExact(o) || PySet_CheckExact(o) || PyFrozenSet_CheckExact(o))
            {
                ValVec items;
                PyObject *it = PyObject_GetIter(o);
                if (it)
                {
                    while (PyObject *x = PyIter_Next(it)) { items.push_back(toNova(x, false, depth + 1)); Py_DECREF(x); }
                    Py_DECREF(it);
                }
                PyErr_Clear();
                return nova_arr(std::move(items));
            }
            if (PyDict_CheckExact(o))
            {
                Val out = nova_obj();
                PyObject *k, *v; Py_ssize_t pos = 0;
                while (PyDict_Next(o, &pos, &k, &v))
                {
                    std::string key;
                    if (PyUnicode_Check(k)) key = utf8(k);
                    else if (PyObject *s = PyObject_Str(k)) { key = utf8(s); Py_DECREF(s); }
                    out->obj->set(key, toNova(v, false, depth + 1));
                }
                return out;
            }
        }
        return makeProxy(o, live);
    }

    // ── Nova -> Python (new reference) ──────────────────────────────────────
    struct CbData { Val fn; };
    PyObject *callbackTrampoline(PyObject *self, PyObject *args, PyObject *)
    {
        auto *cb = (CbData *)PyCapsule_GetPointer(self, "novac.callback");
        try
        {
            ValVec a;
            Py_ssize_t n = PyTuple_GET_SIZE(args);
            for (Py_ssize_t i = 0; i < n; i++) a.push_back(toNova(PyTuple_GET_ITEM(args, i), false, 0));
            Val r = g_exe->callFunction(cb->fn, a, g_exe->globalScope);
            return toPy(r ? r : nova_null());
        }
        catch (ThrowSignal &e)
        {
            PyErr_SetString(PyExc_RuntimeError, ("novac: " + (e.value ? e.value.asString() : std::string("error"))).c_str());
        }
        catch (std::exception &e)
        {
            PyErr_SetString(PyExc_RuntimeError, (std::string("novac: ") + e.what()).c_str());
        }
        return nullptr;
    }
    PyMethodDef g_cbDef = {"novac_callback", (PyCFunction)(void (*)(void))callbackTrampoline, METH_VARARGS | METH_KEYWORDS, nullptr};
    void freeCb(PyObject *cap) { delete (CbData *)PyCapsule_GetPointer(cap, "novac.callback"); }

    PyObject *toPy(const Val &v, int depth)
    {
        if (!v || v.isNull()) Py_RETURN_NONE;
        if (PyObject *p = proxyPtr(v)) { Py_INCREF(p); return p; }
        if (v.isBool()) return PyBool_FromLong(v.asBool());
        if (v.isNumber())
        {
            double d = v.asNumber();
            if (d == (double)(long long)d && d > -9e15 && d < 9e15) return PyLong_FromLongLong((long long)d);
            return PyFloat_FromDouble(d);
        }
        if (v.isString())
        {
            const std::string &s = v->sval;
            return PyUnicode_DecodeUTF8(s.data(), (Py_ssize_t)s.size(), "replace");
        }
        if (v.isBigInt()) return PyLong_FromString(v->bigint->toString().c_str(), nullptr, 10);
        if (depth > 64) Py_RETURN_NONE;
        if (v.isArray())
        {
            PyObject *l = PyList_New((Py_ssize_t)v->arr->inner.size());
            for (size_t i = 0; i < v->arr->inner.size(); i++) PyList_SET_ITEM(l, (Py_ssize_t)i, toPy(v->arr->inner[i], depth + 1));
            return l;
        }
        if (v.isFunction() || (v.isObject() && v->overloads && v->overloads->count("call")))
        {
            PyObject *cap = PyCapsule_New(new CbData{v}, "novac.callback", freeCb);
            PyObject *f = PyCFunction_NewEx(&g_cbDef, cap, nullptr);
            Py_DECREF(cap);
            return f;
        }
        if (v.isObject())
        {
            PyObject *d = PyDict_New();
            for (const std::string &k : v->obj->keys()) if (Val x = v->obj->get(k); true)
            {
                PyObject *pv = toPy(x, depth + 1);
                PyDict_SetItemString(d, k.c_str(), pv);
                Py_DECREF(pv);
            }
            return d;
        }
        std::string s = g_exe->stringify(v);
        return PyUnicode_FromString(s.c_str());
    }

    // ── Std.Python.* ────────────────────────────────────────────────────────
    PyObject *runCode(const std::string &code, bool &isExpr, PyObject *locals)
    {
        PyObject *dict = locals ? locals : g_globals;
        PyObject *co = Py_CompileString(code.c_str(), "<novac>", Py_eval_input);
        isExpr = co != nullptr;
        if (!co)
        {
            PyErr_Clear();
            co = Py_CompileString(code.c_str(), "<novac>", Py_file_input);
            if (!co) throwNova(pyError());
        }
        PyObject *r = PyEval_EvalCode(co, g_globals, dict);
        Py_DECREF(co);
        if (!r) throwNova(pyError());
        return r;
    }

    Val evalImpl(const ValVec &a, bool ref)
    {
        ensureInit();
        if (a.empty() || !a[0].isString()) throwNova("Std.Python.eval(code): expected a string of Python code");
        PyObject *locals = nullptr;
        if (a.size() > 1 && a[1].isObject() && !proxyPtr(a[1]))
        {
            locals = PyDict_Copy(g_globals);
            for (const std::string &k : a[1]->obj->keys()) if (Val v = a[1]->obj->get(k); true) { PyObject *pv = toPy(v); PyDict_SetItemString(locals, k.c_str(), pv); Py_DECREF(pv); }
        }
        beforePy();
        bool isExpr = false;
        PyObject *r = nullptr;
        try { r = runCode(a[0]->sval, isExpr, locals); }
        catch (...) { Py_XDECREF(locals); afterPy(); throw; }
        Py_XDECREF(locals);
        Val out = isExpr ? toNova(r, ref, 0) : nova_null();
        Py_DECREF(r);
        afterPy();
        return out;
    }

    void install(Val &P)
    {
        auto def = [&](const char *name, std::function<Val(ValVec)> f)
        { P->obj->set(name, NovaValue::makeNative([f](ValVec a, std::shared_ptr<Scope>) -> Val { return f(std::move(a)); }, name)); };

        def("eval", [](ValVec a) { return evalImpl(a, false); });
        def("evalRef", [](ValVec a) { return evalImpl(a, true); });
        def("exec", [](ValVec a) { evalImpl(a, false); return nova_null(); });
        def("import", [](ValVec a) -> Val
            {
            ensureInit();
            if (a.empty()) throwNova("Std.Python.import(name): expected a module name");
            PyObject *m = PyImport_ImportModule(a[0].asString().c_str());
            if (!m) throwNova(pyError());
            Val out = makeProxy(m, false);
            Py_DECREF(m);
            return out; });
        def("get", [](ValVec a) -> Val
            {
            ensureInit();
            PyObject *v = a.empty() ? nullptr : PyDict_GetItemString(g_globals, a[0].asString().c_str());
            return v ? toNova(v, false, 0) : Val(nullptr); });
        def("set", [](ValVec a) -> Val
            {
            ensureInit();
            if (a.size() < 2) throwNova("Std.Python.set(name, value)");
            PyObject *v = toPy(a[1]);
            PyDict_SetItemString(g_globals, a[0].asString().c_str(), v);
            Py_DECREF(v);
            return a[1]; });
        def("ref", [](ValVec a) -> Val // a live proxy for any value (lists/dicts stay in Python and can be mutated)
            {
            ensureInit();
            if (a.empty()) return nova_null();
            PyObject *p = toPy(a[0]);
            Val out = makeProxy(p, true);
            Py_DECREF(p);
            return out; });
        def("toNova", [](ValVec a) -> Val
            {
            ensureInit();
            PyObject *p = a.empty() ? nullptr : proxyPtr(a[0]);
            return p ? toNova(p, false, 0) : (a.empty() ? nova_null() : a[0]); });
        def("kwargs", [](ValVec a) -> Val
            {
            Val o = nova_obj();
            if (!a.empty() && a[0].isObject()) for (const std::string &k : a[0]->obj->keys()) if (Val v = a[0]->obj->get(k); true) o->obj->set(k, v);
            o->obj->set("__pykw", nova_bool(true));
            return o; });
        def("isProxy", [](ValVec a) { return nova_bool(!a.empty() && proxyPtr(a[0]) != nullptr); });
        auto strOf = [](ValVec a, bool repr) -> Val
        {
            ensureInit();
            PyObject *p = a.empty() ? nullptr : proxyPtr(a[0]);
            PyObject *tmp = p ? nullptr : toPy(a.empty() ? nova_null() : a[0]);
            PyObject *s = repr ? PyObject_Repr(p ? p : tmp) : PyObject_Str(p ? p : tmp);
            Py_XDECREF(tmp);
            if (!s) throwNova(pyError());
            std::string r = utf8(s);
            Py_DECREF(s);
            return nova_str(r);
        };
        def("str", [strOf](ValVec a) { return strOf(a, false); });
        def("repr", [strOf](ValVec a) { return strOf(a, true); });
        def("type", [](ValVec a) -> Val
            {
            ensureInit();
            PyObject *p = a.empty() ? nullptr : proxyPtr(a[0]);
            PyObject *tmp = p ? nullptr : toPy(a.empty() ? nova_null() : a[0]);
            std::string n = Py_TYPE(p ? p : tmp)->tp_name;
            Py_XDECREF(tmp);
            return nova_str(n); });
        def("len", [](ValVec a) -> Val
            {
            ensureInit();
            PyObject *p = a.empty() ? nullptr : proxyPtr(a[0]);
            if (!p) throwNova("Std.Python.len(proxy)");
            Py_ssize_t n = PyObject_Length(p);
            if (n < 0) throwNova(pyError());
            return nova_num((double)n); });
        def("dir", [](ValVec a) -> Val
            {
            ensureInit();
            PyObject *p = a.empty() ? nullptr : proxyPtr(a[0]);
            if (!p) throwNova("Std.Python.dir(proxy)");
            PyObject *l = PyObject_Dir(p);
            if (!l) throwNova(pyError());
            Val out = toNova(l, false, 0);
            Py_DECREF(l);
            return out; });
        def("bool", [](ValVec a) -> Val
            {
            ensureInit();
            PyObject *p = a.empty() ? nullptr : proxyPtr(a[0]);
            if (!p) return nova_bool(!a.empty() && a[0].asBool());
            return nova_bool(PyObject_IsTrue(p) == 1); });
        def("version", [](ValVec) { ensureInit(); return nova_str(Py_GetVersion()); });
        P->obj->set("kit", nova_str("python"));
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
    Val P = nova_obj();
    install(P);
    std_->obj->set("Python", P);
}
