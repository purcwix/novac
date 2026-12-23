// Std.Collections — Deque, Queue, Stack, PriorityQueue, LinkedList, OrderedMap, LRUCache
#include "std_ext.h"
#include "../vm/vm.h"
#include <algorithm>
#include <deque>
#include <list>
#include <map>
#include <unordered_map>

namespace novac
{
    using namespace sx;

    namespace
    {
        // builder: obj.m("name", fn)
        struct Builder
        {
            Val o = nova_obj();
            void m(const char *name, NativeFn fn) { def(o, name, std::move(fn)); }
        };

        int defaultCmp(const Val &a, const Val &b)
        {
            if (a.isNumber() && b.isNumber()) return a.asNumber() < b.asNumber() ? -1 : a.asNumber() > b.asNumber() ? 1 : 0;
            std::string x = a.asString(), y = b.asString();
            return x < y ? -1 : x > y ? 1 : 0;
        }

        std::string keyOf(const Val &k)
        {
            if (k.isString()) return "s:" + k.asString();
            if (k.isNumber()) return "n:" + k.asString();
            if (k.isBool()) return k.asBool() ? "b:1" : "b:0";
            if (k.isNull()) return "null";
            return "o:" + k.asString();
        }
    } // namespace

    void regCollections(StdCtx &c)
    {
        Val Col = ns(c, "Collections");
        Executor *exe = c.exe;
        auto fail = c.fail;

        // ── Deque / Queue / Stack ────────────────────────────────────────────
        auto makeDeque = [](const char *flavor) {
            return [flavor](ValVec a, auto) -> Val {
                auto d = std::make_shared<std::deque<Val>>();
                if (!a.empty() && a[0].isArray()) for (auto &x : a[0]->arr->inner) d->push_back(x);
                Builder b;
                std::string kind = flavor;
                b.m("size", [d](ValVec, auto) -> Val { return nova_num((double)d->size()); });
                b.m("isEmpty", [d](ValVec, auto) -> Val { return nova_bool(d->empty()); });
                b.m("clear", [d](ValVec, auto) -> Val { d->clear(); return nova_null(); });
                b.m("toArray", [d](ValVec, auto) -> Val { return nova_arr(ValVec(d->begin(), d->end())); });
                b.m("get", [d](ValVec a, auto) -> Val { int i = (int)num(a, 0); if (i < 0) i += (int)d->size(); return (i >= 0 && i < (int)d->size()) ? (*d)[i] : nova_null(); });
                b.m("contains", [d](ValVec a, auto) -> Val { for (auto &x : *d) if (!a.empty() && x == a[0]) return nova_bool(true); return nova_bool(false); });
                if (kind == "deque")
                {
                    b.m("pushBack", [d](ValVec a, auto) -> Val { d->push_back(a.empty() ? nova_null() : a[0]); return nova_num((double)d->size()); });
                    b.m("pushFront", [d](ValVec a, auto) -> Val { d->push_front(a.empty() ? nova_null() : a[0]); return nova_num((double)d->size()); });
                    b.m("popBack", [d](ValVec, auto) -> Val { if (d->empty()) return nova_null(); Val v = d->back(); d->pop_back(); return v; });
                    b.m("popFront", [d](ValVec, auto) -> Val { if (d->empty()) return nova_null(); Val v = d->front(); d->pop_front(); return v; });
                    b.m("peekBack", [d](ValVec, auto) -> Val { return d->empty() ? nova_null() : d->back(); });
                    b.m("peekFront", [d](ValVec, auto) -> Val { return d->empty() ? nova_null() : d->front(); });
                }
                else if (kind == "queue")
                {
                    b.m("enqueue", [d](ValVec a, auto) -> Val { d->push_back(a.empty() ? nova_null() : a[0]); return nova_num((double)d->size()); });
                    b.m("dequeue", [d](ValVec, auto) -> Val { if (d->empty()) return nova_null(); Val v = d->front(); d->pop_front(); return v; });
                    b.m("peek", [d](ValVec, auto) -> Val { return d->empty() ? nova_null() : d->front(); });
                }
                else
                {
                    b.m("push", [d](ValVec a, auto) -> Val { d->push_back(a.empty() ? nova_null() : a[0]); return nova_num((double)d->size()); });
                    b.m("pop", [d](ValVec, auto) -> Val { if (d->empty()) return nova_null(); Val v = d->back(); d->pop_back(); return v; });
                    b.m("peek", [d](ValVec, auto) -> Val { return d->empty() ? nova_null() : d->back(); });
                }
                return b.o;
            };
        };
        def(Col, "Deque", makeDeque("deque"));
        def(Col, "Queue", makeDeque("queue"));
        def(Col, "Stack", makeDeque("stack"));

        // ── PriorityQueue(comparator?) — smallest first by default; comparator(a, b) < 0 means a comes out first ─
        def(Col, "PriorityQueue", [exe](ValVec a, auto cs0) -> Val {
            struct PQ { std::vector<Val> heap; Val cmp; bool max = false; };
            auto q = std::make_shared<PQ>();
            Val opt = a.empty() ? nullptr : a[0];
            if (opt && opt.isFunction()) q->cmp = opt;
            else if (opt && opt.isObject()) { q->max = optBool(opt, "max", false); Val cf = getk(opt, "compare"); if (cf && cf.isFunction()) q->cmp = cf; }
            auto less = [exe, q](const Val &x, const Val &y, std::shared_ptr<Scope> cs) -> bool {
                bool custom = q->cmp && q->cmp.isFunction();
                int r = custom ? (int)exe->callFunction(q->cmp, {x, y}, cs).asNumber() : defaultCmp(x, y);
                return q->max && !custom ? r > 0 : r < 0;
            };
            Builder b;
            b.m("push", [q, less](ValVec a, auto cs) -> Val {
                q->heap.push_back(a.empty() ? nova_null() : a[0]);
                size_t i = q->heap.size() - 1;
                while (i > 0)
                {
                    size_t p = (i - 1) / 2;
                    if (!less(q->heap[i], q->heap[p], cs)) break;
                    std::swap(q->heap[i], q->heap[p]);
                    i = p;
                }
                return nova_num((double)q->heap.size()); });
            b.m("pop", [q, less](ValVec, auto cs) -> Val {
                if (q->heap.empty()) return nova_null();
                Val top = q->heap[0];
                q->heap[0] = q->heap.back();
                q->heap.pop_back();
                size_t i = 0, n = q->heap.size();
                while (true)
                {
                    size_t l = 2 * i + 1, r = l + 1, m = i;
                    if (l < n && less(q->heap[l], q->heap[m], cs)) m = l;
                    if (r < n && less(q->heap[r], q->heap[m], cs)) m = r;
                    if (m == i) break;
                    std::swap(q->heap[i], q->heap[m]);
                    i = m;
                }
                return top; });
            b.m("peek", [q](ValVec, auto) -> Val { return q->heap.empty() ? nova_null() : q->heap[0]; });
            b.m("size", [q](ValVec, auto) -> Val { return nova_num((double)q->heap.size()); });
            b.m("isEmpty", [q](ValVec, auto) -> Val { return nova_bool(q->heap.empty()); });
            b.m("clear", [q](ValVec, auto) -> Val { q->heap.clear(); return nova_null(); });
            // sorted copy, in pop order (the heap itself is untouched)
            b.m("toArray", [q, less](ValVec, auto cs) -> Val {
                std::vector<Val> v = q->heap;
                std::stable_sort(v.begin(), v.end(), [&](const Val &x, const Val &y) { return less(x, y, cs); });
                return nova_arr(ValVec(v.begin(), v.end())); });
            if (opt && opt.isObject() && getk(opt, "items") && getk(opt, "items").isArray())
            {
                Val push = b.o->obj->get("push");
                for (auto &x : getk(opt, "items")->arr->inner) exe->callFunction(push, {x}, cs0);
            }
            return b.o; });

        // ── LinkedList ───────────────────────────────────────────────────────
        def(Col, "LinkedList", [fail](ValVec a, auto) -> Val {
            auto l = std::make_shared<std::list<Val>>();
            if (!a.empty() && a[0].isArray()) for (auto &x : a[0]->arr->inner) l->push_back(x);
            auto at = [l](int i) -> std::list<Val>::iterator { if (i < 0) i += (int)l->size(); if (i < 0 || i >= (int)l->size()) return l->end(); auto it = l->begin(); std::advance(it, i); return it; };
            Builder b;
            b.m("size", [l](ValVec, auto) -> Val { return nova_num((double)l->size()); });
            b.m("isEmpty", [l](ValVec, auto) -> Val { return nova_bool(l->empty()); });
            b.m("add", [l](ValVec a, auto) -> Val { l->push_back(a.empty() ? nova_null() : a[0]); return nova_num((double)l->size()); });
            b.m("addFirst", [l](ValVec a, auto) -> Val { l->push_front(a.empty() ? nova_null() : a[0]); return nova_num((double)l->size()); });
            b.m("removeFirst", [l](ValVec, auto) -> Val { if (l->empty()) return nova_null(); Val v = l->front(); l->pop_front(); return v; });
            b.m("removeLast", [l](ValVec, auto) -> Val { if (l->empty()) return nova_null(); Val v = l->back(); l->pop_back(); return v; });
            b.m("first", [l](ValVec, auto) -> Val { return l->empty() ? nova_null() : l->front(); });
            b.m("last", [l](ValVec, auto) -> Val { return l->empty() ? nova_null() : l->back(); });
            b.m("get", [at, l](ValVec a, auto) -> Val { auto it = at((int)num(a, 0)); return it == l->end() ? nova_null() : *it; });
            b.m("set", [at, l](ValVec a, auto) -> Val { auto it = at((int)num(a, 0)); if (it == l->end()) return nova_bool(false); *it = a.size() > 1 ? a[1] : nova_null(); return nova_bool(true); });
            b.m("insertAt", [at, l, fail](ValVec a, auto) -> Val {
                int i = (int)num(a, 0);
                if (i < 0 || i > (int)l->size()) fail("LinkedList.insertAt: index out of range");
                l->insert(i == (int)l->size() ? l->end() : at(i), a.size() > 1 ? a[1] : nova_null());
                return nova_num((double)l->size()); });
            b.m("removeAt", [at, l](ValVec a, auto) -> Val { auto it = at((int)num(a, 0)); if (it == l->end()) return nova_null(); Val v = *it; l->erase(it); return v; });
            b.m("indexOf", [l](ValVec a, auto) -> Val { int i = 0; for (auto &x : *l) { if (!a.empty() && x == a[0]) return nova_num(i); i++; } return nova_num(-1); });
            b.m("contains", [l](ValVec a, auto) -> Val { for (auto &x : *l) if (!a.empty() && x == a[0]) return nova_bool(true); return nova_bool(false); });
            b.m("reverse", [l](ValVec, auto) -> Val { l->reverse(); return nova_null(); });
            b.m("clear", [l](ValVec, auto) -> Val { l->clear(); return nova_null(); });
            b.m("toArray", [l](ValVec, auto) -> Val { return nova_arr(ValVec(l->begin(), l->end())); });
            return b.o; });

        // ── OrderedMap — insertion-ordered, any key type ──────────────────────
        def(Col, "OrderedMap", [exe](ValVec a, auto) -> Val {
            struct OM { std::vector<std::pair<Val, Val>> items; std::unordered_map<std::string, size_t> idx; };
            auto m = std::make_shared<OM>();
            auto reindex = [m] { m->idx.clear(); for (size_t i = 0; i < m->items.size(); i++) m->idx[keyOf(m->items[i].first)] = i; };
            auto put = [m](const Val &k, const Val &v) {
                auto it = m->idx.find(keyOf(k));
                if (it != m->idx.end()) m->items[it->second].second = v;
                else { m->idx[keyOf(k)] = m->items.size(); m->items.push_back({k, v}); }
            };
            if (!a.empty() && a[0].isArray())
                for (auto &e : a[0]->arr->inner) if (e.isArray() && e->arr->inner.size() >= 2) put(e->arr->inner[0], e->arr->inner[1]);
            if (!a.empty() && a[0].isObject())
                for (auto &k : a[0]->obj->keys()) put(nova_str(k), a[0]->obj->get(k));
            Builder b;
            b.m("set", [put](ValVec a, auto) -> Val { put(a.empty() ? nova_null() : a[0], a.size() > 1 ? a[1] : nova_null()); return nova_null(); });
            b.m("get", [m](ValVec a, auto) -> Val { auto it = m->idx.find(keyOf(a.empty() ? nova_null() : a[0])); return it == m->idx.end() ? (a.size() > 1 ? a[1] : nova_null()) : m->items[it->second].second; });
            b.m("has", [m](ValVec a, auto) -> Val { return nova_bool(m->idx.count(keyOf(a.empty() ? nova_null() : a[0])) > 0); });
            b.m("delete", [m, reindex](ValVec a, auto) -> Val {
                auto it = m->idx.find(keyOf(a.empty() ? nova_null() : a[0]));
                if (it == m->idx.end()) return nova_bool(false);
                m->items.erase(m->items.begin() + it->second);
                reindex();
                return nova_bool(true); });
            b.m("size", [m](ValVec, auto) -> Val { return nova_num((double)m->items.size()); });
            b.m("clear", [m](ValVec, auto) -> Val { m->items.clear(); m->idx.clear(); return nova_null(); });
            b.m("keys", [m](ValVec, auto) -> Val { ValVec o; for (auto &p : m->items) o.push_back(p.first); return nova_arr(o); });
            b.m("values", [m](ValVec, auto) -> Val { ValVec o; for (auto &p : m->items) o.push_back(p.second); return nova_arr(o); });
            b.m("entries", [m](ValVec, auto) -> Val { ValVec o; for (auto &p : m->items) o.push_back(nova_arr({p.first, p.second})); return nova_arr(o); });
            b.m("forEach", [m, exe](ValVec a, auto cs) -> Val {
                if (a.empty() || !a[0].isFunction()) return nova_null();
                auto copy = m->items;
                for (auto &p : copy) exe->callFunction(a[0], {p.second, p.first}, cs);
                return nova_null(); });
            b.m("first", [m](ValVec, auto) -> Val { return m->items.empty() ? nova_null() : nova_arr({m->items.front().first, m->items.front().second}); });
            b.m("last", [m](ValVec, auto) -> Val { return m->items.empty() ? nova_null() : nova_arr({m->items.back().first, m->items.back().second}); });
            return b.o; });

        // ── LRUCache(capacity) ───────────────────────────────────────────────
        def(Col, "LRUCache", [fail](ValVec a, auto) -> Val {
            int cap = (int)num(a, 0, 100);
            if (cap < 1) fail("Std.Collections.LRUCache: capacity must be at least 1");
            struct LRU { std::list<std::pair<Val, Val>> order; std::unordered_map<std::string, std::list<std::pair<Val, Val>>::iterator> map; int cap; };
            auto l = std::make_shared<LRU>();
            l->cap = cap;
            Builder b;
            b.m("get", [l](ValVec a, auto) -> Val {
                auto it = l->map.find(keyOf(a.empty() ? nova_null() : a[0]));
                if (it == l->map.end()) return a.size() > 1 ? a[1] : nova_null();
                l->order.splice(l->order.begin(), l->order, it->second); // most recently used first
                return it->second->second; });
            b.m("peek", [l](ValVec a, auto) -> Val { auto it = l->map.find(keyOf(a.empty() ? nova_null() : a[0])); return it == l->map.end() ? nova_null() : it->second->second; });
            b.m("set", [l](ValVec a, auto) -> Val {
                Val k = a.empty() ? nova_null() : a[0], v = a.size() > 1 ? a[1] : nova_null();
                auto it = l->map.find(keyOf(k));
                if (it != l->map.end()) { it->second->second = v; l->order.splice(l->order.begin(), l->order, it->second); return nova_null(); }
                l->order.push_front({k, v});
                l->map[keyOf(k)] = l->order.begin();
                Val evicted = nova_null();
                if ((int)l->order.size() > l->cap)
                {
                    evicted = l->order.back().first;
                    l->map.erase(keyOf(l->order.back().first));
                    l->order.pop_back();
                }
                return evicted; }); // returns the evicted key, if any
            b.m("has", [l](ValVec a, auto) -> Val { return nova_bool(l->map.count(keyOf(a.empty() ? nova_null() : a[0])) > 0); });
            b.m("delete", [l](ValVec a, auto) -> Val {
                auto it = l->map.find(keyOf(a.empty() ? nova_null() : a[0]));
                if (it == l->map.end()) return nova_bool(false);
                l->order.erase(it->second);
                l->map.erase(it);
                return nova_bool(true); });
            b.m("size", [l](ValVec, auto) -> Val { return nova_num((double)l->order.size()); });
            b.m("capacity", [l](ValVec, auto) -> Val { return nova_num(l->cap); });
            b.m("clear", [l](ValVec, auto) -> Val { l->order.clear(); l->map.clear(); return nova_null(); });
            b.m("keys", [l](ValVec, auto) -> Val { ValVec o; for (auto &p : l->order) o.push_back(p.first); return nova_arr(o); }); // most recent first
            return b.o; });
    }
} // namespace novac
