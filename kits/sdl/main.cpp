// Native kit: SDL2 graphics, input and sound for novac.   Std.SDL
//
//   Std.FFI.includeKit("sdl")
//   let win = Std.SDL.window("Hello", 640, 480);
//   win.run((dt, events) => {
//     win.clear("#202030");
//     win.color("orange");  win.fillCircle(320, 240, 80);
//     win.color("white");   win.text(20, 20, "Hello from SDL!", { scale: 2 });
//   });
//
// Drawing is immediate-mode on a renderer (software or GPU). Text uses a built-in 8x16 bitmap font, images
// load as BMP, sound is generated tones and WAV files. No other libraries are needed besides SDL2 itself.
#define SDL_MAIN_HANDLED
#include <SDL.h>
#include "vm/vm.h"
#include <cmath>
#ifndef M_PI   // MinGW with strict -std=c++20 does not define it
#define M_PI 3.14159265358979323846
#endif
#include <algorithm>
#include <cctype>
#include <cmath>
#include <cstring>
#include <functional>
#include <map>
#include <memory>
#include <string>
#include <vector>

using namespace novac;

namespace
{
    const unsigned char kFont[95][16] = {
#include "font8x16.inc"
    };

    Executor *g_exe = nullptr;
    bool g_videoInit = false;
    SDL_AudioDeviceID g_audio = 0;
    SDL_AudioSpec g_audioSpec{};

    [[noreturn]] void throwNova(const std::string &m) { throw ThrowSignal{nova_str(m)}; }

    // ── argument helpers ────────────────────────────────────────────────────
    double num(const ValVec &a, size_t i, double def = 0) { return i < a.size() && a[i] && a[i].isNumber() ? a[i].asNumber() : def; }
    int inum(const ValVec &a, size_t i, int def = 0) { return (int)std::lround(num(a, i, def)); }
    double optNum(const Val &o, const char *k, double def)
    {
        if (!o || !o.isObject()) return def;
        Val v = o->obj->get(k);
        return v && v.isNumber() ? v.asNumber() : def;
    }
    bool optBool(const Val &o, const char *k, bool def)
    {
        if (!o || !o.isObject()) return def;
        Val v = o->obj->get(k);
        return v && !v.isNull() ? v.asBool() : def;
    }
    std::string optStr(const Val &o, const char *k, const std::string &def)
    {
        if (!o || !o.isObject()) return def;
        Val v = o->obj->get(k);
        return v && v.isString() ? v->sval : def;
    }

    struct Col { Uint8 r = 255, g = 255, b = 255, a = 255; };

    bool namedColor(const std::string &n, Col &c)
    {
        static const std::map<std::string, Col> t = {
            {"black", {0, 0, 0, 255}}, {"white", {255, 255, 255, 255}}, {"red", {230, 40, 40, 255}}, {"green", {40, 190, 70, 255}},
            {"blue", {50, 100, 235, 255}}, {"yellow", {250, 220, 40, 255}}, {"cyan", {40, 210, 220, 255}}, {"magenta", {220, 60, 200, 255}},
            {"orange", {250, 150, 30, 255}}, {"purple", {140, 70, 200, 255}}, {"pink", {250, 140, 190, 255}}, {"gray", {128, 128, 128, 255}},
            {"grey", {128, 128, 128, 255}}, {"brown", {140, 85, 40, 255}}, {"lime", {120, 230, 40, 255}}, {"navy", {20, 30, 110, 255}},
            {"teal", {20, 140, 140, 255}}, {"olive", {130, 130, 30, 255}}, {"maroon", {120, 20, 40, 255}}, {"silver", {195, 195, 200, 255}},
            {"gold", {255, 200, 20, 255}}, {"transparent", {0, 0, 0, 0}}};
        std::string k;
        for (char ch : n) k += (char)std::tolower((unsigned char)ch);
        auto it = t.find(k);
        if (it == t.end()) return false;
        c = it->second;
        return true;
    }

    // "#rgb" "#rrggbb" "#rrggbbaa" "name"
    bool parseColorString(const std::string &s, Col &c)
    {
        if (!s.empty() && s[0] == '#')
        {
            std::string h = s.substr(1);
            if (h.size() == 3 || h.size() == 4) { std::string e; for (char ch : h) { e += ch; e += ch; } h = e; }
            if (h.size() != 6 && h.size() != 8) return false;
            for (char ch : h) if (!std::isxdigit((unsigned char)ch)) return false;
            auto byte = [&](size_t i) { return (Uint8)std::stoi(h.substr(i, 2), nullptr, 16); };
            c.r = byte(0); c.g = byte(2); c.b = byte(4); c.a = h.size() == 8 ? byte(6) : 255;
            return true;
        }
        return namedColor(s, c);
    }

    // reads a colour starting at a[i]: "#hex"/name, [r,g,b,a], or r,g,b[,a] numbers. Returns how many args were used (0 = none)
    size_t readColor(const ValVec &a, size_t i, Col &c)
    {
        if (i >= a.size() || !a[i]) return 0;
        if (a[i].isString())
        {
            if (!parseColorString(a[i]->sval, c)) throwNova("unknown colour '" + a[i]->sval + "' (use \"#rrggbb\" or a name like \"red\")");
            return 1;
        }
        if (a[i].isArray())
        {
            auto &v = a[i]->arr->inner;
            auto at = [&](size_t k, int d) { return k < v.size() && v[k].isNumber() ? (Uint8)std::clamp((int)std::lround(v[k].asNumber()), 0, 255) : (Uint8)d; };
            c.r = at(0, 0); c.g = at(1, 0); c.b = at(2, 0); c.a = at(3, 255);
            return 1;
        }
        if (a[i].isNumber())
        {
            auto at = [&](size_t k, int d) { return k < a.size() && a[k].isNumber() ? (Uint8)std::clamp((int)std::lround(a[k].asNumber()), 0, 255) : (Uint8)d; };
            c.r = at(i, 0); c.g = at(i + 1, 0); c.b = at(i + 2, 0);
            size_t used = 3;
            if (i + 3 < a.size() && a[i + 3].isNumber()) { c.a = at(i + 3, 255); used = 4; } else c.a = 255;
            return used;
        }
        return 0;
    }

    // ── window ──────────────────────────────────────────────────────────────
    struct Win
    {
        SDL_Window *win = nullptr;
        SDL_Renderer *ren = nullptr;
        Col cur;
        bool quit = false;
        // texture atlas (see atlas()/texQuad()/tile()): the base pixels plus 8 copies blended towards the fog colour
        int atTile = 16, atPer = 16, atW = 0, atH = 0;
        std::vector<Uint32> atPx;
        SDL_Texture *atTex[8] = {nullptr, nullptr, nullptr, nullptr, nullptr, nullptr, nullptr, nullptr};
        void freeAtlas() { for (auto &t : atTex) { if (t) SDL_DestroyTexture(t); t = nullptr; } }
        void buildFog(int fr, int fg, int fb)
        {
            freeAtlas();
            if (atPx.empty() || !ren) return;
            std::vector<Uint32> tmp(atPx.size());
            for (int f = 0; f < 8; f++)
            {
                double k = f / 8.0;
                for (size_t i = 0; i < atPx.size(); i++)
                {
                    Uint32 p = atPx[i];
                    int a = p >> 24, r = (p >> 16) & 255, g = (p >> 8) & 255, b = p & 255;
                    r = (int)(r + (fr - r) * k); g = (int)(g + (fg - g) * k); b = (int)(b + (fb - b) * k);
                    tmp[i] = ((Uint32)a << 24) | ((Uint32)r << 16) | ((Uint32)g << 8) | (Uint32)b;
                }
                SDL_Texture *t = SDL_CreateTexture(ren, SDL_PIXELFORMAT_ARGB8888, SDL_TEXTUREACCESS_STATIC, atW, atH);
                if (!t) continue;
                SDL_UpdateTexture(t, nullptr, tmp.data(), atW * 4);
                SDL_SetTextureBlendMode(t, SDL_BLENDMODE_BLEND);
                atTex[f] = t;
            }
        }
        ~Win() { destroy(); }
        void destroy()
        {
            freeAtlas();
            if (ren) SDL_DestroyRenderer(ren);
            if (win) SDL_DestroyWindow(win);
            ren = nullptr; win = nullptr;
        }
        void need() const { if (!ren) throwNova("this SDL window is closed"); }
        void use() { SDL_SetRenderDrawColor(ren, cur.r, cur.g, cur.b, cur.a); }
    };

    struct Tex
    {
        SDL_Texture *t = nullptr;
        int w = 0, h = 0;
        std::shared_ptr<Win> owner;
        ~Tex() { if (t && owner && owner->ren) SDL_DestroyTexture(t); }
    };

    Tex *texOf(const Val &v)
    {
        if (!v || !v.isObject()) return nullptr;
        Val p = v->obj->get("__sdltex");
        return p && p.isNumber() ? (Tex *)(uintptr_t)p->nval : nullptr;
    }

    std::string keyName(SDL_Keycode sym)
    {
        std::string n = SDL_GetKeyName(sym);
        if (n.size() == 1) n[0] = (char)std::tolower((unsigned char)n[0]);
        return n;
    }

    // layout-independent name of the physical key: the key in the "W" position of a US keyboard is always "w",
    // whatever is printed on it (so AZERTY/QWERTZ/Dvorak players get the same WASD cluster)
    std::string codeName(SDL_Scancode sc)
    {
        std::string n = SDL_GetScancodeName(sc);
        if (n.size() == 1) n[0] = (char)std::tolower((unsigned char)n[0]);
        return n;
    }

    bool g_drops = false;

    Val eventToNova(const SDL_Event &e, Win *w)
    {
        Val o = nova_obj();
        auto set = [&](const char *k, Val v) { o->obj->set(k, std::move(v)); };
        switch (e.type)
        {
        case SDL_QUIT: set("type", nova_str("quit")); break;
        case SDL_WINDOWEVENT:
            switch (e.window.event)
            {
            case SDL_WINDOWEVENT_CLOSE: set("type", nova_str("quit")); break;
            case SDL_WINDOWEVENT_SIZE_CHANGED: set("type", nova_str("resize")); set("w", nova_num(e.window.data1)); set("h", nova_num(e.window.data2)); break;
            case SDL_WINDOWEVENT_FOCUS_GAINED: set("type", nova_str("focus")); set("focused", nova_bool(true)); break;
            case SDL_WINDOWEVENT_FOCUS_LOST: set("type", nova_str("focus")); set("focused", nova_bool(false)); break;
            default: return Val(nullptr);
            }
            break;
        case SDL_KEYDOWN:
        case SDL_KEYUP:
            set("type", nova_str("key")); set("key", nova_str(keyName(e.key.keysym.sym))); set("code", nova_str(codeName(e.key.keysym.scancode)));
            set("down", nova_bool(e.type == SDL_KEYDOWN)); set("repeat", nova_bool(e.key.repeat != 0));
            set("shift", nova_bool(e.key.keysym.mod & KMOD_SHIFT)); set("ctrl", nova_bool(e.key.keysym.mod & KMOD_CTRL));
            set("alt", nova_bool(e.key.keysym.mod & KMOD_ALT));
            break;
        case SDL_TEXTINPUT: set("type", nova_str("text")); set("text", nova_str(e.text.text)); break;
        case SDL_MOUSEMOTION:
            set("type", nova_str("mouse")); set("x", nova_num(e.motion.x)); set("y", nova_num(e.motion.y));
            set("dx", nova_num(e.motion.xrel)); set("dy", nova_num(e.motion.yrel));
            break;
        case SDL_MOUSEBUTTONDOWN:
        case SDL_MOUSEBUTTONUP:
        {
            static const char *names[] = {"?", "left", "middle", "right", "x1", "x2"};
            set("type", nova_str("click")); set("x", nova_num(e.button.x)); set("y", nova_num(e.button.y));
            set("button", nova_str(e.button.button < 6 ? names[e.button.button] : "?"));
            set("down", nova_bool(e.type == SDL_MOUSEBUTTONDOWN)); set("clicks", nova_num(e.button.clicks));
            break;
        }
        case SDL_MOUSEWHEEL: set("type", nova_str("wheel")); set("dx", nova_num(e.wheel.x)); set("dy", nova_num(e.wheel.y)); break;
        case SDL_DROPFILE:
        case SDL_DROPTEXT:
            if (!g_drops) { SDL_free(e.drop.file); return Val(nullptr); } // opt-in, so old scripts see no new events
            set("type", nova_str("drop")); set(e.type == SDL_DROPFILE ? "path" : "text", nova_str(e.drop.file ? e.drop.file : ""));
            SDL_free(e.drop.file);
            break;
        case SDL_CONTROLLERDEVICEADDED: set("type", nova_str("padAdded")); set("index", nova_num(e.cdevice.which)); break;
        case SDL_CONTROLLERDEVICEREMOVED: set("type", nova_str("padRemoved")); set("id", nova_num(e.cdevice.which)); break;
        case SDL_CONTROLLERBUTTONDOWN:
        case SDL_CONTROLLERBUTTONUP:
        {
            const char *n = SDL_GameControllerGetStringForButton((SDL_GameControllerButton)e.cbutton.button);
            set("type", nova_str("padButton")); set("id", nova_num(e.cbutton.which)); set("button", nova_str(n ? n : "?"));
            set("down", nova_bool(e.type == SDL_CONTROLLERBUTTONDOWN));
            break;
        }
        case SDL_CONTROLLERAXISMOTION:
        {
            const char *n = SDL_GameControllerGetStringForAxis((SDL_GameControllerAxis)e.caxis.axis);
            set("type", nova_str("padAxis")); set("id", nova_num(e.caxis.which)); set("axis", nova_str(n ? n : "?"));
            set("value", nova_num(std::max(-1.0, e.caxis.value / 32767.0)));
            break;
        }
        default: return Val(nullptr);
        }
        (void)w;
        return o;
    }

    void initVideo(bool headless)
    {
        if (g_videoInit) return;
        if (headless || std::getenv("NOVAC_SDL_HEADLESS")) SDL_setenv("SDL_VIDEODRIVER", "dummy", 1);
        if (SDL_Init(SDL_INIT_VIDEO | SDL_INIT_EVENTS) != 0)
        {
            std::string err = SDL_GetError();
            throwNova("SDL could not start: " + err + " (no display? pass {headless: true} to draw offscreen)");
        }
        g_videoInit = true;
    }

    // filled triangle by scanlines
    void fillTri(SDL_Renderer *r, double x1, double y1, double x2, double y2, double x3, double y3)
    {
        if (y1 > y2) { std::swap(y1, y2); std::swap(x1, x2); }
        if (y2 > y3) { std::swap(y2, y3); std::swap(x2, x3); }
        if (y1 > y2) { std::swap(y1, y2); std::swap(x1, x2); }
        int top = (int)std::floor(y1), bottom = (int)std::ceil(y3);
        for (int y = top; y <= bottom; y++)
        {
            double yc = y + 0.5;
            if (yc < y1 || yc > y3) continue;
            double xa = x1 + (x3 - x1) * ((yc - y1) / std::max(y3 - y1, 1e-9));
            double xb = yc < y2 ? x1 + (x2 - x1) * ((yc - y1) / std::max(y2 - y1, 1e-9)) : x2 + (x3 - x2) * ((yc - y2) / std::max(y3 - y2, 1e-9));
            if (xa > xb) std::swap(xa, xb);
            SDL_RenderDrawLine(r, (int)std::lround(xa), y, (int)std::lround(xb), y);
        }
    }

    std::vector<std::pair<double, double>> readPoints(const Val &arr)
    {
        std::vector<std::pair<double, double>> pts;
        if (!arr || !arr.isArray()) throwNova("expected an array of points like [[x, y], [x, y], ...]");
        for (auto &p : arr->arr->inner)
        {
            if (p.isArray() && p->arr->inner.size() >= 2) pts.push_back({p->arr->inner[0].asNumber(), p->arr->inner[1].asNumber()});
            else if (p.isObject()) pts.push_back({optNum(p, "x", 0), optNum(p, "y", 0)});
            else throwNova("a point must be [x, y] or {x, y}");
        }
        return pts;
    }

    int drawText(Win &w, int x, int y, const std::string &s, int scale, Col col)
    {
        SDL_SetRenderDrawColor(w.ren, col.r, col.g, col.b, col.a);
        std::vector<SDL_Rect> rects;
        int cx = x, cy = y, maxX = x;
        for (unsigned char ch : s)
        {
            if (ch == '\n') { cx = x; cy += 16 * scale; continue; }
            if (ch < 32 || ch > 126) ch = '?';
            const unsigned char *g = kFont[ch - 32];
            for (int row = 0; row < 16; row++)
            {
                int bits = g[row];
                for (int col2 = 0; col2 < 8; col2++)
                    if (bits & (0x80 >> col2)) rects.push_back({cx + col2 * scale, cy + row * scale, scale, scale});
            }
            cx += 8 * scale;
            maxX = std::max(maxX, cx);
        }
        if (!rects.empty()) SDL_RenderFillRects(w.ren, rects.data(), (int)rects.size());
        w.use();
        return maxX - x;
    }

    Val makeTexture(const std::shared_ptr<Win> &w, SDL_Texture *t, int tw, int th)
    {
        auto tex = std::make_shared<Tex>();
        tex->t = t; tex->w = tw; tex->h = th; tex->owner = w;
        SDL_SetTextureBlendMode(t, SDL_BLENDMODE_BLEND);
        Val o = nova_obj();
        o->obj->set("__sdltex", nova_num((double)(uintptr_t)tex.get()));
        o->obj->set("width", nova_num(tw));
        o->obj->set("height", nova_num(th));
        o->obj->set("__keep", NovaValue::makeNative([tex](ValVec, std::shared_ptr<Scope>) -> Val { return nova_null(); }, "__keep"));
        return o;
    }

    std::vector<Uint32> readPixels(const Val &arr, size_t expected)
    {
        if (!arr || !arr.isArray()) throwNova("pixels must be an array of 0xRRGGBB (or 0xAARRGGBB) numbers");
        auto &v = arr->arr->inner;
        if (v.size() != expected) throwNova("pixel array has " + std::to_string(v.size()) + " entries, expected width*height = " + std::to_string(expected));
        std::vector<Uint32> px(expected);
        for (size_t i = 0; i < expected; i++)
        {
            double d = v[i].isNumber() ? v[i].asNumber() : 0;
            Uint32 u = (Uint32)(unsigned long long)std::max(0.0, d);
            px[i] = d <= 16777215.0 ? (0xFF000000u | u) : u; // no alpha given: opaque
        }
        return px;
    }

    Val makeTexture(const std::shared_ptr<Win> &w, SDL_Texture *t, int tw, int th);
#include "extras.inc"

    // ── the Window object ───────────────────────────────────────────────────
    Val makeWindow(const std::shared_ptr<Win> &w)
    {
        Val obj = nova_obj();
        auto M = [&](const char *name, std::function<Val(ValVec)> f)
        { obj->obj->set(name, NovaValue::makeNative([f, w](ValVec a, std::shared_ptr<Scope>) -> Val { return f(std::move(a)); }, name)); };

        M("color", [w](ValVec a) -> Val { w->need(); Col c; if (!readColor(a, 0, c)) throwNova("color(r, g, b[, a]) or color(\"#rrggbb\")"); w->cur = c; w->use(); return nova_null(); });
        M("clear", [w](ValVec a) -> Val
          {
            w->need();
            Col c{0, 0, 0, 255};
            readColor(a, 0, c);
            SDL_SetRenderDrawColor(w->ren, c.r, c.g, c.b, c.a);
            SDL_RenderClear(w->ren);
            w->use();
            return nova_null(); });
        M("present", [w](ValVec) -> Val { w->need(); SDL_RenderPresent(w->ren); return nova_null(); });
        M("point", [w](ValVec a) -> Val { w->need(); w->use(); SDL_RenderDrawPoint(w->ren, inum(a, 0), inum(a, 1)); return nova_null(); });
        M("line", [w](ValVec a) -> Val
          {
            w->need(); w->use();
            double x1 = num(a, 0), y1 = num(a, 1), x2 = num(a, 2), y2 = num(a, 3), width = num(a, 4, 1);
            if (width <= 1) { SDL_RenderDrawLine(w->ren, (int)std::lround(x1), (int)std::lround(y1), (int)std::lround(x2), (int)std::lround(y2)); return nova_null(); }
            double dx = x2 - x1, dy = y2 - y1, len = std::sqrt(dx * dx + dy * dy);
            if (len < 1e-9) return nova_null();
            double nx = -dy / len * width / 2, ny = dx / len * width / 2;
            fillTri(w->ren, x1 + nx, y1 + ny, x1 - nx, y1 - ny, x2 + nx, y2 + ny);
            fillTri(w->ren, x2 + nx, y2 + ny, x2 - nx, y2 - ny, x1 - nx, y1 - ny);
            return nova_null(); });
        M("rect", [w](ValVec a) -> Val { w->need(); w->use(); SDL_Rect r{inum(a, 0), inum(a, 1), inum(a, 2), inum(a, 3)}; SDL_RenderDrawRect(w->ren, &r); return nova_null(); });
        M("fillRect", [w](ValVec a) -> Val { w->need(); w->use(); SDL_Rect r{inum(a, 0), inum(a, 1), inum(a, 2), inum(a, 3)}; SDL_RenderFillRect(w->ren, &r); return nova_null(); });
        M("circle", [w](ValVec a) -> Val
          {
            w->need(); w->use();
            int cx = inum(a, 0), cy = inum(a, 1), r = inum(a, 2);
            std::vector<SDL_Point> pts;
            int x = r, y = 0, err = 1 - r;
            while (x >= y)
            {
                for (auto [px, py] : {std::pair{x, y}, {y, x}, {-y, x}, {-x, y}, {-x, -y}, {-y, -x}, {y, -x}, {x, -y}}) pts.push_back({cx + px, cy + py});
                y++;
                if (err < 0) err += 2 * y + 1; else { x--; err += 2 * (y - x) + 1; }
            }
            SDL_RenderDrawPoints(w->ren, pts.data(), (int)pts.size());
            return nova_null(); });
        M("fillCircle", [w](ValVec a) -> Val
          {
            w->need(); w->use();
            int cx = inum(a, 0), cy = inum(a, 1), r = inum(a, 2);
            for (int dy = -r; dy <= r; dy++)
            {
                int dx = (int)std::floor(std::sqrt((double)r * r - (double)dy * dy));
                SDL_RenderDrawLine(w->ren, cx - dx, cy + dy, cx + dx, cy + dy);
            }
            return nova_null(); });
        M("ellipse", [w](ValVec a) -> Val
          {
            w->need(); w->use();
            double cx = num(a, 0), cy = num(a, 1), rx = num(a, 2), ry = num(a, 3);
            int n = (int)std::max(24.0, (rx + ry) * 1.5);
            double px = cx + rx, py = cy;
            for (int i = 1; i <= n; i++)
            {
                double t = 2 * M_PI * i / n, x = cx + rx * std::cos(t), y = cy + ry * std::sin(t);
                SDL_RenderDrawLine(w->ren, (int)std::lround(px), (int)std::lround(py), (int)std::lround(x), (int)std::lround(y));
                px = x; py = y;
            }
            return nova_null(); });
        M("fillEllipse", [w](ValVec a) -> Val
          {
            w->need(); w->use();
            int cx = inum(a, 0), cy = inum(a, 1), rx = inum(a, 2), ry = inum(a, 3);
            if (ry <= 0) return nova_null();
            for (int dy = -ry; dy <= ry; dy++)
            {
                double f = 1.0 - ((double)dy * dy) / ((double)ry * ry);
                int dx = (int)std::floor(rx * std::sqrt(std::max(0.0, f)));
                SDL_RenderDrawLine(w->ren, cx - dx, cy + dy, cx + dx, cy + dy);
            }
            return nova_null(); });
        M("triangle", [w](ValVec a) -> Val
          {
            w->need(); w->use();
            SDL_Point p[4] = {{inum(a, 0), inum(a, 1)}, {inum(a, 2), inum(a, 3)}, {inum(a, 4), inum(a, 5)}, {inum(a, 0), inum(a, 1)}};
            SDL_RenderDrawLines(w->ren, p, 4);
            return nova_null(); });
        M("fillTriangle", [w](ValVec a) -> Val { w->need(); w->use(); fillTri(w->ren, num(a, 0), num(a, 1), num(a, 2), num(a, 3), num(a, 4), num(a, 5)); return nova_null(); });
        M("polygon", [w](ValVec a) -> Val
          {
            w->need(); w->use();
            auto pts = readPoints(a.empty() ? Val(nullptr) : a[0]);
            std::vector<SDL_Point> sp;
            for (auto &p : pts) sp.push_back({(int)std::lround(p.first), (int)std::lround(p.second)});
            if (sp.size() > 1) { if (!(a.size() > 1 && a[1] && !a[1].asBool())) sp.push_back(sp[0]); SDL_RenderDrawLines(w->ren, sp.data(), (int)sp.size()); }
            return nova_null(); });
        M("fillPolygon", [w](ValVec a) -> Val // convex polygons (triangle fan)
          {
            w->need(); w->use();
            auto pts = readPoints(a.empty() ? Val(nullptr) : a[0]);
            for (size_t i = 1; i + 1 < pts.size(); i++) fillTri(w->ren, pts[0].first, pts[0].second, pts[i].first, pts[i].second, pts[i + 1].first, pts[i + 1].second);
            return nova_null(); });

        M("text", [w](ValVec a) -> Val // text(x, y, string, {color, scale}) -> width in pixels
          {
            w->need();
            std::string s = a.size() > 2 ? g_exe->stringify(a[2]) : "";
            int scale = 1; Col c = w->cur;
            if (a.size() > 3 && a[3].isObject())
            {
                scale = std::max(1, (int)optNum(a[3], "scale", 1));
                Val cv = a[3]->obj->get("color");
                if (cv) { ValVec one{cv}; readColor(one, 0, c); }
            }
            else if (a.size() > 3 && a[3].isNumber()) scale = std::max(1, inum(a, 3, 1));
            return nova_num(drawText(*w, inum(a, 0), inum(a, 1), s, scale, c)); });
        M("textSize", [](ValVec a) -> Val
          {
            std::string s = a.empty() ? "" : g_exe->stringify(a[0]);
            int scale = std::max(1, inum(a, 1, 1)), lines = 1, cur = 0, widest = 0;
            for (char ch : s) { if (ch == '\n') { lines++; cur = 0; } else { cur++; widest = std::max(widest, cur); } }
            Val o = nova_obj();
            o->obj->set("w", nova_num(widest * 8 * scale)); o->obj->set("h", nova_num(lines * 16 * scale));
            return o; });

        // images and pixel textures
        M("loadImage", [w](ValVec a) -> Val
          {
            w->need();
            std::string path = a.empty() ? "" : a[0].asString();
            SDL_Surface *s = loadSurface(path);
            if (!s) throwNova("loadImage: cannot load '" + path + "' (BMP, or PNG/JPEG with SDL2_image): " + SDL_GetError());
            SDL_Texture *t = SDL_CreateTextureFromSurface(w->ren, s);
            int sw = s->w, sh = s->h;
            SDL_FreeSurface(s);
            if (!t) throwNova(std::string("loadImage: ") + SDL_GetError());
            return makeTexture(w, t, sw, sh); });
        M("texture", [w](ValVec a) -> Val // texture(width, height, pixels?) -> texture
          {
            w->need();
            int tw = inum(a, 0), th = inum(a, 1);
            if (tw <= 0 || th <= 0) throwNova("texture(width, height[, pixels]): size must be positive");
            SDL_Texture *t = SDL_CreateTexture(w->ren, SDL_PIXELFORMAT_ARGB8888, SDL_TEXTUREACCESS_STATIC, tw, th);
            if (!t) throwNova(std::string("texture: ") + SDL_GetError());
            std::vector<Uint32> px = a.size() > 2 && a[2].isArray() ? readPixels(a[2], (size_t)tw * th) : std::vector<Uint32>((size_t)tw * th, 0);
            SDL_UpdateTexture(t, nullptr, px.data(), tw * 4);
            return makeTexture(w, t, tw, th); });
        M("updateTexture", [w](ValVec a) -> Val
          {
            w->need();
            Tex *t = a.empty() ? nullptr : texOf(a[0]);
            if (!t) throwNova("updateTexture(texture, pixels)");
            std::vector<Uint32> px = readPixels(a.size() > 1 ? a[1] : Val(nullptr), (size_t)t->w * t->h);
            SDL_UpdateTexture(t->t, nullptr, px.data(), t->w * 4);
            return nova_null(); });
        M("image", [w](ValVec a) -> Val // image(tex, x, y, {w, h, angle, flipX, flipY, alpha})
          {
            w->need();
            Tex *t = a.empty() ? nullptr : texOf(a[0]);
            if (!t) throwNova("image(texture, x, y[, options])");
            Val o = a.size() > 3 ? a[3] : Val(nullptr);
            SDL_Rect dst{inum(a, 1), inum(a, 2), (int)optNum(o, "w", t->w), (int)optNum(o, "h", t->h)};
            int flip = (optBool(o, "flipX", false) ? SDL_FLIP_HORIZONTAL : 0) | (optBool(o, "flipY", false) ? SDL_FLIP_VERTICAL : 0);
            SDL_SetTextureAlphaMod(t->t, (Uint8)std::clamp((int)std::lround(optNum(o, "alpha", 1.0) * 255), 0, 255));
            SDL_RenderCopyEx(w->ren, t->t, nullptr, &dst, optNum(o, "angle", 0), nullptr, (SDL_RendererFlip)flip);
            return nova_null(); });
        M("pixel", [w](ValVec a) -> Val // [r, g, b, a] of one rendered pixel
          {
            w->need();
            SDL_Rect r{inum(a, 0), inum(a, 1), 1, 1};
            Uint32 px = 0;
            if (SDL_RenderReadPixels(w->ren, &r, SDL_PIXELFORMAT_ARGB8888, &px, 4) != 0) throwNova(std::string("pixel: ") + SDL_GetError());
            ValVec v{nova_num((px >> 16) & 255), nova_num((px >> 8) & 255), nova_num(px & 255), nova_num(px >> 24)};
            return nova_arr(std::move(v)); });
        M("screenshot", [w](ValVec a) -> Val // saves the current frame as a BMP file
          {
            w->need();
            std::string path = a.empty() ? "screenshot.bmp" : a[0].asString();
            int ow = 0, oh = 0;
            SDL_GetRendererOutputSize(w->ren, &ow, &oh);
            SDL_Surface *s = SDL_CreateRGBSurfaceWithFormat(0, ow, oh, 32, SDL_PIXELFORMAT_ARGB8888);
            if (!s) throwNova(std::string("screenshot: ") + SDL_GetError());
            bool ok = SDL_RenderReadPixels(w->ren, nullptr, SDL_PIXELFORMAT_ARGB8888, s->pixels, s->pitch) == 0 && SDL_SaveBMP(s, path.c_str()) == 0;
            std::string err = SDL_GetError();
            SDL_FreeSurface(s);
            if (!ok) throwNova("screenshot: " + err);
            return nova_bool(true); });

        // events and input
        M("poll", [w](ValVec) -> Val
          {
            SDL_Event e;
            while (SDL_PollEvent(&e))
            {
                Val v = eventToNova(e, w.get());
                if (v) { if (v->obj->get("type").asString() == "quit") w->quit = true; return v; }
            }
            return nova_null(); });
        M("events", [w](ValVec) -> Val
          {
            ValVec out;
            SDL_Event e;
            while (SDL_PollEvent(&e))
            {
                Val v = eventToNova(e, w.get());
                if (v) { if (v->obj->get("type").asString() == "quit") w->quit = true; out.push_back(v); }
            }
            return nova_arr(std::move(out)); });
        M("keyDown", [](ValVec a) -> Val
          {
            std::string n = a.empty() ? "" : a[0].asString();
            if (n == "Esc") n = "Escape";
            if (n == "Enter") n = "Return";
            SDL_Scancode sc = SDL_GetScancodeFromName(n.c_str());
            if (sc == SDL_SCANCODE_UNKNOWN && n.size() == 1) { n[0] = (char)std::toupper((unsigned char)n[0]); sc = SDL_GetScancodeFromName(n.c_str()); }
            if (sc == SDL_SCANCODE_UNKNOWN) return nova_bool(false);
            return nova_bool(SDL_GetKeyboardState(nullptr)[sc] != 0); });
        M("mouse", [](ValVec) -> Val
          {
            int x = 0, y = 0;
            Uint32 b = SDL_GetMouseState(&x, &y);
            Val o = nova_obj();
            o->obj->set("x", nova_num(x)); o->obj->set("y", nova_num(y));
            o->obj->set("left", nova_bool(b & SDL_BUTTON_LMASK)); o->obj->set("middle", nova_bool(b & SDL_BUTTON_MMASK)); o->obj->set("right", nova_bool(b & SDL_BUTTON_RMASK));
            return o; });
        M("run", [w](ValVec a) -> Val // run((dt, events) => ..., {fps: 60}); auto-presents each frame; returns when closed or the callback returns false
          {
            w->need();
            if (a.empty() || !(a[0].isFunction() || (a[0].isObject() && a[0]->overloads))) throwNova("run(callback[, {fps}]): callback(dt, events) is required");
            Val fn = a[0], opts = a.size() > 1 ? a[1] : Val(nullptr);
            double fps = optNum(opts, "fps", 60);
            Uint32 last = SDL_GetTicks();
            while (w->ren && !w->quit)
            {
                Uint32 frameStart = SDL_GetTicks();
                ValVec evs;
                SDL_Event e;
                while (SDL_PollEvent(&e))
                {
                    Val v = eventToNova(e, w.get());
                    if (!v) continue;
                    if (v->obj->get("type").asString() == "quit") w->quit = true;
                    evs.push_back(v);
                }
                double dt = (frameStart - last) / 1000.0;
                last = frameStart;
                Val r = g_exe->callFunction(fn, ValVec{nova_num(dt), nova_arr(std::move(evs))}, g_exe->globalScope);
                if (w->ren) { if (SDL_GetRenderTarget(w->ren)) SDL_SetRenderTarget(w->ren, nullptr); SDL_RenderPresent(w->ren); }
                if (r && r.isBool() && !r.asBool()) break;
                if (fps > 0)
                {
                    Uint32 spent = SDL_GetTicks() - frameStart, budget = (Uint32)(1000.0 / fps);
                    if (spent < budget) SDL_Delay(budget - spent);
                }
            }
            return nova_null(); });

        // ── texture atlas: tiles of a texture pack drawn as flat icons or as perspective-subdivided 3D faces ──
        M("atlas", [w](ValVec a) -> Val // atlas(tileSize, tilesPerRow, pixels, {fog: [r,g,b]}); pixels are 0xAARRGGBB, rows*tilesPerRow*tileSize^2 of them
          {
            w->need();
            int ts = inum(a, 0, 16), per = inum(a, 1, 16);
            if (ts <= 0 || per <= 0 || a.size() < 3 || !a[2].isArray()) throwNova("atlas(tileSize, tilesPerRow, pixels[, {fog}])");
            int aw = ts * per;
            size_t n = a[2]->arr->inner.size();
            if (n % (size_t)aw != 0) throwNova("atlas: pixel count must be a multiple of tileSize*tilesPerRow");
            w->atTile = ts; w->atPer = per; w->atW = aw; w->atH = (int)(n / aw);
            w->atPx = readPixels(a[2], n);
            for (size_t i = 0; i < n; i++) { Val &q = a[2]->arr->inner[i]; if (q.isNumber() && q.asNumber() == 0) w->atPx[i] = 0; } // a plain 0 means transparent in an atlas
            Val o = a.size() > 3 ? a[3] : Val(nullptr);
            int fr = 135, fg = 190, fb = 235;
            if (o && o.isObject()) { Val f = o->obj->get("fog"); if (f && f.isArray() && f->arr->inner.size() >= 3) { fr = (int)f->arr->inner[0].asNumber(); fg = (int)f->arr->inner[1].asNumber(); fb = (int)f->arr->inner[2].asNumber(); } }
            w->buildFog(fr, fg, fb);
            return nova_null(); });
        M("fog", [w](ValVec a) -> Val // fog(r, g, b): rebuilds the fogged copies of the atlas (call when the sky colour changes)
          { w->need(); w->buildFog(inum(a, 0), inum(a, 1), inum(a, 2)); return nova_null(); });
        M("texQuad", [w](ValVec a) -> Val // texQuad(coords12, tile, fog, shade, alpha, focal, cx, cy): quad in camera space (x,y,z for 4 corners: top-left, top-right, bottom-right, bottom-left), perspective-correct, clipped at the near plane
          {
            w->need(); w->use();
#if SDL_VERSION_ATLEAST(2, 0, 18)
            if (!w->atTex[0] || a.empty() || !a[0].isArray() || a[0]->arr->inner.size() < 12) return nova_null();
            auto &c = a[0]->arr->inner;
            double P[4][3];
            for (int i = 0; i < 4; i++) for (int k = 0; k < 3; k++) P[i][k] = c[i * 3 + k].asNumber();
            const double NEARZ = 0.12;
            int tile = inum(a, 1), fog = std::clamp(inum(a, 2), 0, 7);
            double shade = std::clamp(num(a, 3, 1.0), 0.0, 1.0);
            int alpha = std::clamp((int)std::lround(num(a, 4, 1.0) * 255), 0, 255);
            double focal = num(a, 5, 300), cx = num(a, 6, 0), cy = num(a, 7, 0);
            double minz = std::min(std::min(P[0][2], P[1][2]), std::min(P[2][2], P[3][2]));
            if (std::max(std::max(P[0][2], P[1][2]), std::max(P[2][2], P[3][2])) < NEARZ) return nova_null();
            int n;
            if (minz < NEARZ) n = 8;
            else
            {
                double minx = 1e18, maxx = -1e18, miny = 1e18, maxy = -1e18;
                for (int i = 0; i < 4; i++)
                {
                    double sx = cx + focal * P[i][0] / P[i][2], sy = cy - focal * P[i][1] / P[i][2];
                    minx = std::min(minx, sx); maxx = std::max(maxx, sx); miny = std::min(miny, sy); maxy = std::max(maxy, sy);
                }
                double ext = std::max(maxx - minx, maxy - miny);
                n = ext > 260 ? 6 : ext > 160 ? 4 : ext > 80 ? 3 : ext > 36 ? 2 : 1;
            }
            int col = tile % w->atPer, row = tile / w->atPer;
            double iw = 1.0 / w->atW, ih = 1.0 / w->atH, e = 0.35;
            double u0 = (col * w->atTile + e) * iw, u1 = ((col + 1) * w->atTile - e) * iw;
            double v0 = (row * w->atTile + e) * ih, v1 = ((row + 1) * w->atTile - e) * ih;
            Uint8 sh = (Uint8)std::lround(shade * 255);
            struct CV { double x, y, z, s, t; };
            auto at = [&](double s2, double t2) -> CV
            {
                double w0 = (1 - s2) * (1 - t2), w1 = s2 * (1 - t2), w2 = s2 * t2, w3 = (1 - s2) * t2;
                return {P[0][0] * w0 + P[1][0] * w1 + P[2][0] * w2 + P[3][0] * w3, P[0][1] * w0 + P[1][1] * w1 + P[2][1] * w2 + P[3][1] * w3,
                        P[0][2] * w0 + P[1][2] * w1 + P[2][2] * w2 + P[3][2] * w3, s2, t2};
            };
            std::vector<SDL_Vertex> vs; std::vector<int> idx;
            auto emit = [&](const CV &q)
            {
                SDL_Vertex v;
                v.position = {(float)(cx + focal * q.x / q.z), (float)(cy - focal * q.y / q.z)};
                v.color = {sh, sh, sh, (Uint8)alpha};
                v.tex_coord = {(float)(u0 + (u1 - u0) * q.s), (float)(v0 + (v1 - v0) * q.t)};
                vs.push_back(v);
            };
            for (int j2 = 0; j2 < n; j2++)
                for (int i2 = 0; i2 < n; i2++)
                {
                    CV poly[8], out[8];
                    poly[0] = at((double)i2 / n, (double)j2 / n); poly[1] = at((double)(i2 + 1) / n, (double)j2 / n);
                    poly[2] = at((double)(i2 + 1) / n, (double)(j2 + 1) / n); poly[3] = at((double)i2 / n, (double)(j2 + 1) / n);
                    int cnt = 0;
                    for (int k = 0; k < 4; k++)
                    {
                        const CV &A = poly[k], &B = poly[(k + 1) % 4];
                        bool ia = A.z >= NEARZ, ib = B.z >= NEARZ;
                        if (ia) out[cnt++] = A;
                        if (ia != ib)
                        {
                            double t3 = (NEARZ - A.z) / (B.z - A.z);
                            out[cnt++] = {A.x + (B.x - A.x) * t3, A.y + (B.y - A.y) * t3, NEARZ, A.s + (B.s - A.s) * t3, A.t + (B.t - A.t) * t3};
                        }
                    }
                    if (cnt < 3) continue;
                    int base = (int)vs.size();
                    for (int k = 0; k < cnt; k++) emit(out[k]);
                    for (int k = 1; k + 1 < cnt; k++) { idx.push_back(base); idx.push_back(base + k); idx.push_back(base + k + 1); }
                }
            if (!idx.empty()) SDL_RenderGeometry(w->ren, w->atTex[fog], vs.data(), (int)vs.size(), idx.data(), (int)idx.size());
#endif
            return nova_null(); });
        M("tileQuad", [w](ValVec a) -> Val // tileQuad(tile, pts8, shade, alpha): flat screen-space textured quad (for UI cubes); pts = [x0,y0,x1,y1,x2,y2,x3,y3]
          {
            w->need(); w->use();
#if SDL_VERSION_ATLEAST(2, 0, 18)
            if (!w->atTex[0] || a.size() < 2 || !a[1].isArray() || a[1]->arr->inner.size() < 8) return nova_null();
            auto &c = a[1]->arr->inner;
            int tile = inum(a, 0);
            Uint8 sh = (Uint8)std::lround(std::clamp(num(a, 2, 1.0), 0.0, 1.0) * 255);
            Uint8 al = (Uint8)std::lround(std::clamp(num(a, 3, 1.0), 0.0, 1.0) * 255);
            int col = tile % w->atPer, row = tile / w->atPer;
            double iw = 1.0 / w->atW, ih = 1.0 / w->atH;
            double u0 = col * w->atTile * iw, u1 = (col + 1) * w->atTile * iw, v0 = row * w->atTile * ih, v1 = (row + 1) * w->atTile * ih;
            double U[4] = {u0, u1, u1, u0}, V[4] = {v0, v0, v1, v1};
            SDL_Vertex vs[4];
            for (int i = 0; i < 4; i++) { vs[i].position = {(float)c[i * 2].asNumber(), (float)c[i * 2 + 1].asNumber()}; vs[i].color = {sh, sh, sh, al}; vs[i].tex_coord = {(float)U[i], (float)V[i]}; }
            int idx[6] = {0, 1, 2, 0, 2, 3};
            SDL_RenderGeometry(w->ren, w->atTex[0], vs, 4, idx, 6);
#endif
            return nova_null(); });
        M("tile", [w](ValVec a) -> Val // tile(tile, x, y, size[, {shade, alpha}]): one atlas tile as a flat square
          {
            w->need(); w->use();
            if (!w->atTex[0]) return nova_null();
            int tile = inum(a, 0), x = inum(a, 1), y = inum(a, 2), sz = inum(a, 3, 16);
            Val o = a.size() > 4 ? a[4] : Val(nullptr);
            int sh = std::clamp((int)std::lround(optNum(o, "shade", 1.0) * 255), 0, 255);
            int al = std::clamp((int)std::lround(optNum(o, "alpha", 1.0) * 255), 0, 255);
            SDL_Rect src{(tile % w->atPer) * w->atTile, (tile / w->atPer) * w->atTile, w->atTile, w->atTile};
            SDL_Rect dst{x, y, sz, sz};
            SDL_SetTextureColorMod(w->atTex[0], (Uint8)sh, (Uint8)sh, (Uint8)sh);
            SDL_SetTextureAlphaMod(w->atTex[0], (Uint8)al);
            SDL_RenderCopy(w->ren, w->atTex[0], &src, &dst);
            SDL_SetTextureColorMod(w->atTex[0], 255, 255, 255);
            SDL_SetTextureAlphaMod(w->atTex[0], 255);
            return nova_null(); });
        M("logicalSize", [w](ValVec a) -> Val // logicalSize(w, h): draw in a fixed coordinate system that scales to the window (fullscreen!)
          { w->need(); SDL_RenderSetLogicalSize(w->ren, inum(a, 0), inum(a, 1)); return nova_null(); });
        M("isFullscreen", [w](ValVec) -> Val { w->need(); return nova_bool((SDL_GetWindowFlags(w->win) & (SDL_WINDOW_FULLSCREEN | SDL_WINDOW_FULLSCREEN_DESKTOP)) != 0); });

        // window properties
        M("size", [w](ValVec) -> Val
          {
            w->need();
            int ow = 0, oh = 0;
            SDL_GetRendererOutputSize(w->ren, &ow, &oh);
            Val o = nova_obj(); o->obj->set("w", nova_num(ow)); o->obj->set("h", nova_num(oh));
            return o; });
        M("title", [w](ValVec a) -> Val { w->need(); if (!a.empty()) SDL_SetWindowTitle(w->win, a[0].asString().c_str()); return nova_str(SDL_GetWindowTitle(w->win)); });
        M("setSize", [w](ValVec a) -> Val { w->need(); SDL_SetWindowSize(w->win, inum(a, 0, 640), inum(a, 1, 480)); return nova_null(); });
        M("fullscreen", [w](ValVec a) -> Val { w->need(); SDL_SetWindowFullscreen(w->win, !a.empty() && a[0].asBool() ? SDL_WINDOW_FULLSCREEN_DESKTOP : 0); return nova_null(); });
        M("captureMouse", [](ValVec a) -> Val // relative mouse mode for mouse-look: motion events then carry dx/dy without hitting the window edge
          {
            bool on = !a.empty() && a[0].asBool();
            SDL_SetRelativeMouseMode(on ? SDL_TRUE : SDL_FALSE);
            return nova_bool(SDL_GetRelativeMouseMode() == SDL_TRUE); });
        M("showCursor", [](ValVec a) -> Val { SDL_ShowCursor(!a.empty() && a[0].asBool() ? SDL_ENABLE : SDL_DISABLE); return nova_null(); });
        M("textInput", [](ValVec a) -> Val { if (!a.empty() && a[0].asBool()) SDL_StartTextInput(); else SDL_StopTextInput(); return nova_null(); });
        M("isOpen", [w](ValVec) -> Val { return nova_bool(w->ren != nullptr && !w->quit); });
        M("close", [w](ValVec) -> Val { w->destroy(); return nova_null(); });
        windowExtras(obj, w);
        return obj;
    }

    // ── audio ───────────────────────────────────────────────────────────────
    bool audioReady()
    {
        if (g_audio) return true;
        if (SDL_InitSubSystem(SDL_INIT_AUDIO) != 0) return false;
        SDL_AudioSpec want{};
        want.freq = 44100; want.format = AUDIO_S16SYS; want.channels = 1; want.samples = 2048;
        g_audio = SDL_OpenAudioDevice(nullptr, 0, &want, &g_audioSpec, 0);
        if (!g_audio) return false;
        SDL_PauseAudioDevice(g_audio, 0);
        return true;
    }

    void install(Val &S)
    {
        auto def = [&](const char *name, std::function<Val(ValVec)> f)
        { S->obj->set(name, NovaValue::makeNative([f](ValVec a, std::shared_ptr<Scope>) -> Val { return f(std::move(a)); }, name)); };

        def("window", [](ValVec a) -> Val // window(title, width, height, {resizable, fullscreen, vsync, headless, software, borderless, hidden})
            {
            std::string title = a.size() > 0 && a[0].isString() ? a[0]->sval : "novac";
            int ww = inum(a, 1, 640), wh = inum(a, 2, 480);
            Val o = a.size() > 3 ? a[3] : Val(nullptr);
            bool headless = optBool(o, "headless", false);
            initVideo(headless);
            Uint32 flags = SDL_WINDOW_SHOWN;
            if (optBool(o, "resizable", false)) flags |= SDL_WINDOW_RESIZABLE;
            if (optBool(o, "fullscreen", false)) flags |= SDL_WINDOW_FULLSCREEN_DESKTOP;
            if (optBool(o, "borderless", false)) flags |= SDL_WINDOW_BORDERLESS;
            if (optBool(o, "hidden", false)) flags = (flags & ~SDL_WINDOW_SHOWN) | SDL_WINDOW_HIDDEN;
            auto w = std::make_shared<Win>();
            w->win = SDL_CreateWindow(title.c_str(), (int)optNum(o, "x", SDL_WINDOWPOS_CENTERED), (int)optNum(o, "y", SDL_WINDOWPOS_CENTERED), ww, wh, flags);
            if (!w->win) throwNova(std::string("could not create the window: ") + SDL_GetError());
            bool software = headless || optBool(o, "software", false);
            Uint32 rf = software ? SDL_RENDERER_SOFTWARE : (SDL_RENDERER_ACCELERATED | (optBool(o, "vsync", true) ? SDL_RENDERER_PRESENTVSYNC : 0));
            w->ren = SDL_CreateRenderer(w->win, -1, rf);
            if (!w->ren) w->ren = SDL_CreateRenderer(w->win, -1, SDL_RENDERER_SOFTWARE);
            if (!w->ren) { std::string e = SDL_GetError(); w->destroy(); throwNova("could not create the renderer: " + e); }
            SDL_SetRenderDrawBlendMode(w->ren, SDL_BLENDMODE_BLEND);
            w->use();
            SDL_SetRenderDrawColor(w->ren, 0, 0, 0, 255);
            SDL_RenderClear(w->ren);
            w->use();
            return makeWindow(w); });
        def("ticks", [](ValVec) { return nova_num((double)SDL_GetTicks64()); });
        def("delay", [](ValVec a) { SDL_Delay((Uint32)std::max(0, inum(a, 0))); return nova_null(); });
        def("beep", [](ValVec a) -> Val // beep(freq = 440, ms = 200, volume = 0.2)
            {
            if (!audioReady()) return nova_bool(false);
            double freq = num(a, 0, 440), ms = num(a, 1, 200), vol = std::clamp(num(a, 2, 0.2), 0.0, 1.0);
            int n = (int)(g_audioSpec.freq * ms / 1000.0);
            std::vector<Sint16> s((size_t)std::max(0, n));
            for (int i = 0; i < n; i++)
            {
                double env = std::min({1.0, i / 200.0, (n - i) / 200.0}); // short fade in/out avoids clicks
                s[(size_t)i] = (Sint16)(std::sin(2 * M_PI * freq * i / g_audioSpec.freq) * 32000 * vol * env);
            }
            SDL_QueueAudio(g_audio, s.data(), (Uint32)(s.size() * sizeof(Sint16)));
            return nova_bool(true); });
        def("playWav", [](ValVec a) -> Val
            {
            if (!audioReady()) return nova_bool(false);
            std::string path = a.empty() ? "" : a[0].asString();
            SDL_AudioSpec spec; Uint8 *buf = nullptr; Uint32 len = 0;
            if (!SDL_LoadWAV(path.c_str(), &spec, &buf, &len)) throwNova("playWav: cannot load '" + path + "': " + SDL_GetError());
            SDL_AudioCVT cvt;
            bool ok = SDL_BuildAudioCVT(&cvt, spec.format, spec.channels, spec.freq, g_audioSpec.format, g_audioSpec.channels, g_audioSpec.freq) >= 0;
            if (ok && cvt.needed)
            {
                std::vector<Uint8> data((size_t)len * cvt.len_mult);
                std::memcpy(data.data(), buf, len);
                cvt.buf = data.data(); cvt.len = (int)len;
                SDL_ConvertAudio(&cvt);
                SDL_QueueAudio(g_audio, data.data(), (Uint32)cvt.len_cvt);
            }
            else if (ok) SDL_QueueAudio(g_audio, buf, len);
            SDL_FreeWAV(buf);
            return nova_bool(ok); });
        def("clipboard", [](ValVec) -> Val { char *t = SDL_GetClipboardText(); std::string s = t ? t : ""; SDL_free(t); return nova_str(s); });
        def("setClipboard", [](ValVec a) -> Val { SDL_SetClipboardText(a.empty() ? "" : a[0].asString().c_str()); return nova_null(); });
        def("message", [](ValVec a) -> Val
            {
            std::string t = a.size() > 0 ? a[0].asString() : "novac", m = a.size() > 1 ? a[1].asString() : "";
            return nova_bool(SDL_ShowSimpleMessageBox(SDL_MESSAGEBOX_INFORMATION, t.c_str(), m.c_str(), nullptr) == 0); });
        def("displays", [](ValVec) -> Val
            {
            initVideo(false);
            ValVec out;
            for (int i = 0; i < SDL_GetNumVideoDisplays(); i++)
            {
                SDL_DisplayMode m;
                if (SDL_GetDesktopDisplayMode(i, &m) != 0) continue;
                Val o = nova_obj();
                o->obj->set("w", nova_num(m.w)); o->obj->set("h", nova_num(m.h)); o->obj->set("hz", nova_num(m.refresh_rate));
                out.push_back(o);
            }
            return nova_arr(std::move(out)); });
        def("push", [](ValVec a) -> Val // inject a synthetic event: {type:"key", key:"a", down:true} / click / mouse / quit
            {
            if (a.empty() || !a[0].isObject()) throwNova("push({type: ...})");
            Val o = a[0];
            std::string type = optStr(o, "type", "");
            SDL_Event e;
            std::memset(&e, 0, sizeof e);
            if (type == "quit") e.type = SDL_QUIT;
            else if (type == "key")
            {
                e.type = optBool(o, "down", true) ? SDL_KEYDOWN : SDL_KEYUP;
                std::string k = optStr(o, "key", "");
                e.key.keysym.sym = SDL_GetKeyFromName(k.c_str());
                e.key.keysym.scancode = SDL_GetScancodeFromKey(e.key.keysym.sym);
                e.key.state = e.type == SDL_KEYDOWN ? SDL_PRESSED : SDL_RELEASED;
            }
            else if (type == "click")
            {
                e.type = optBool(o, "down", true) ? SDL_MOUSEBUTTONDOWN : SDL_MOUSEBUTTONUP;
                std::string b = optStr(o, "button", "left");
                e.button.button = b == "right" ? SDL_BUTTON_RIGHT : b == "middle" ? SDL_BUTTON_MIDDLE : SDL_BUTTON_LEFT;
                e.button.x = (int)optNum(o, "x", 0); e.button.y = (int)optNum(o, "y", 0); e.button.clicks = 1;
            }
            else if (type == "mouse") { e.type = SDL_MOUSEMOTION; e.motion.x = (int)optNum(o, "x", 0); e.motion.y = (int)optNum(o, "y", 0); }
            else throwNova("push: unknown event type '" + type + "' (quit, key, click, mouse)");
            return nova_bool(SDL_PushEvent(&e) >= 0); });
        def("version", [](ValVec) -> Val
            {
            SDL_version v; SDL_GetVersion(&v);
            return nova_str(std::to_string(v.major) + "." + std::to_string(v.minor) + "." + std::to_string(v.patch)); });
        def("quit", [](ValVec) -> Val { if (g_mix) { SDL_CloseAudioDevice(g_mix); g_mix = 0; g_voices.clear(); } if (g_audio) { SDL_CloseAudioDevice(g_audio); g_audio = 0; } SDL_Quit(); g_videoInit = false; return nova_null(); });
        namespaceExtras(S);
        S->obj->set("kit", nova_str("sdl"));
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
    Val S = nova_obj();
    install(S);
    std_->obj->set("SDL", S);
}
