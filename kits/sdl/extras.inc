// Extra SDL features. Included inside main.cpp's anonymous namespace.
using Fn = std::function<Val(ValVec)>;
void put(Val &o, const char *name, Fn f)
{ o->obj->set(name, NovaValue::makeNative([f](ValVec a, std::shared_ptr<Scope>) -> Val { return f(std::move(a)); }, name)); }
std::string str(const ValVec &a, size_t i) { return i < a.size() && a[i] ? a[i].asString() : std::string(); }

// ── optional libraries (loaded at run time, so the kit builds without them) ──
void *openLib(std::initializer_list<const char *> names)
{
    for (const char *n : names) if (void *h = SDL_LoadObject(n)) return h;
    return nullptr;
}
template <class T> void sym(void *lib, T &out, const char *name)
{
    out = reinterpret_cast<T>(SDL_LoadFunction(lib, name));
    if (!out) throwNova(std::string("missing symbol ") + name);
}

// SDL_image: PNG, JPEG, ... Falls back to BMP when it is not installed.
SDL_Surface *loadSurface(const std::string &path)
{
    static void *lib = openLib({"libSDL2_image-2.0.so.0", "libSDL2_image-2.0.0.dylib", "SDL2_image.dll"});
    if (SDL_Surface *bmp = SDL_LoadBMP(path.c_str())) return bmp; // BMP behaves exactly as before
    if (!lib) return nullptr;
    static SDL_Surface *(*load)(const char *) = nullptr;
    if (!load) sym(lib, load, "IMG_Load");
    return load(path.c_str());
}

// SDL_ttf
struct Ttf
{
    void *lib = nullptr;
    int (*Init)() = nullptr;
    void *(*OpenFont)(const char *, int) = nullptr;
    void (*CloseFont)(void *) = nullptr;
    SDL_Surface *(*Render)(void *, const char *, SDL_Color) = nullptr;
    int (*Size)(void *, const char *, int *, int *) = nullptr;
} g_ttf;
void needTtf()
{
    if (g_ttf.lib) return;
    void *l = openLib({"libSDL2_ttf-2.0.so.0", "libSDL2_ttf-2.0.0.dylib", "SDL2_ttf.dll"});
    if (!l) throwNova("fonts need the SDL2_ttf library to be installed");
    sym(l, g_ttf.Init, "TTF_Init"); sym(l, g_ttf.OpenFont, "TTF_OpenFont"); sym(l, g_ttf.CloseFont, "TTF_CloseFont");
    sym(l, g_ttf.Render, "TTF_RenderUTF8_Blended"); sym(l, g_ttf.Size, "TTF_SizeUTF8");
    if (g_ttf.Init() != 0) throwNova("SDL2_ttf could not start");
    g_ttf.lib = l;
}
struct Font { void *f = nullptr; ~Font() { if (f) g_ttf.CloseFont(f); } };

// ── game controllers and joysticks ──────────────────────────────────────
void initPads()
{
    if (SDL_InitSubSystem(SDL_INIT_GAMECONTROLLER | SDL_INIT_HAPTIC) != 0 && SDL_InitSubSystem(SDL_INIT_GAMECONTROLLER) != 0)
        throwNova(std::string("controllers: ") + SDL_GetError());
}
Val makeController(int index)
{
    SDL_GameController *raw = SDL_GameControllerOpen(index);
    if (!raw) throwNova(std::string("controller: ") + SDL_GetError());
    auto p = std::shared_ptr<SDL_GameController>(raw, [](SDL_GameController *c) { if (SDL_WasInit(SDL_INIT_GAMECONTROLLER)) SDL_GameControllerClose(c); });
    Val o = nova_obj();
    const char *n = SDL_GameControllerName(raw);
    o->obj->set("name", nova_str(n ? n : "controller"));
    o->obj->set("id", nova_num(SDL_JoystickInstanceID(SDL_GameControllerGetJoystick(raw))));
    put(o, "button", [p](ValVec a) { auto b = SDL_GameControllerGetButtonFromString(str(a, 0).c_str());
        return nova_bool(b != SDL_CONTROLLER_BUTTON_INVALID && SDL_GameControllerGetButton(p.get(), b)); });
    put(o, "axis", [p](ValVec a) { auto x = SDL_GameControllerGetAxisFromString(str(a, 0).c_str());
        return nova_num(x == SDL_CONTROLLER_AXIS_INVALID ? 0.0 : std::max(-1.0, SDL_GameControllerGetAxis(p.get(), x) / 32767.0)); });
    put(o, "rumble", [p](ValVec a) { auto s = [&](size_t i) { return (Uint16)(std::clamp(num(a, i, 0.5), 0.0, 1.0) * 65535); };
        return nova_bool(SDL_GameControllerRumble(p.get(), s(0), s(1), (Uint32)std::max(0, inum(a, 2, 200))) == 0); });
    return o;
}
Val makeJoystick(int index)
{
    SDL_Joystick *raw = SDL_JoystickOpen(index);
    if (!raw) throwNova(std::string("joystick: ") + SDL_GetError());
    auto p = std::shared_ptr<SDL_Joystick>(raw, [](SDL_Joystick *j) { if (SDL_WasInit(SDL_INIT_JOYSTICK)) SDL_JoystickClose(j); });
    Val o = nova_obj();
    const char *n = SDL_JoystickName(raw);
    o->obj->set("name", nova_str(n ? n : "joystick"));
    o->obj->set("axes", nova_num(SDL_JoystickNumAxes(raw)));
    o->obj->set("buttons", nova_num(SDL_JoystickNumButtons(raw)));
    o->obj->set("hats", nova_num(SDL_JoystickNumHats(raw)));
    put(o, "axis", [p](ValVec a) { return nova_num(std::max(-1.0, SDL_JoystickGetAxis(p.get(), inum(a, 0)) / 32767.0)); });
    put(o, "button", [p](ValVec a) { return nova_bool(SDL_JoystickGetButton(p.get(), inum(a, 0)) != 0); });
    put(o, "hat", [p](ValVec a) { return nova_num(SDL_JoystickGetHat(p.get(), inum(a, 0))); });
    put(o, "rumble", [p](ValVec a) { auto s = [&](size_t i) { return (Uint16)(std::clamp(num(a, i, 0.5), 0.0, 1.0) * 65535); };
        return nova_bool(SDL_JoystickRumble(p.get(), s(0), s(1), (Uint32)std::max(0, inum(a, 2, 200))) == 0); });
    return o;
}

// ── mixer: its own device, so beep()/playWav() keep working ─────────────
struct Clip { std::vector<Sint16> s; };                 // interleaved stereo, 44100 Hz
struct Voice { std::shared_ptr<Clip> clip; size_t pos; float l, r; bool loop; int id; };
std::vector<Voice> g_voices;                            // guarded by SDL_LockAudioDevice
SDL_AudioDeviceID g_mix = 0;
int g_nextVoice = 1;
void mixCb(void *, Uint8 *stream, int len)
{
    Sint16 *out = (Sint16 *)stream;
    size_t n = (size_t)len / sizeof(Sint16);
    std::memset(stream, 0, (size_t)len);
    for (auto &v : g_voices)
        for (size_t i = 0; i + 1 < n; i += 2)
        {
            if (v.pos + 1 >= v.clip->s.size()) { if (!v.loop) break; v.pos = 0; }
            out[i] = (Sint16)std::clamp((int)(out[i] + v.clip->s[v.pos] * v.l), -32768, 32767);
            out[i + 1] = (Sint16)std::clamp((int)(out[i + 1] + v.clip->s[v.pos + 1] * v.r), -32768, 32767);
            v.pos += 2;
        }
    // finished voices are only marked here; memory is freed on the script thread
}
void reapVoices()
{ g_voices.erase(std::remove_if(g_voices.begin(), g_voices.end(), [](const Voice &v) { return !v.loop && v.pos + 1 >= v.clip->s.size(); }), g_voices.end()); }
void needMixer()
{
    if (g_mix) return;
    if (SDL_InitSubSystem(SDL_INIT_AUDIO) != 0) throwNova(std::string("audio: ") + SDL_GetError());
    SDL_AudioSpec want{};
    want.freq = 44100; want.format = AUDIO_S16SYS; want.channels = 2; want.samples = 1024; want.callback = mixCb;
    g_mix = SDL_OpenAudioDevice(nullptr, 0, &want, nullptr, 0);
    if (!g_mix) throwNova(std::string("audio: ") + SDL_GetError());
    SDL_PauseAudioDevice(g_mix, 0);
}
Val makeSound(const std::string &path)
{
    needMixer();
    SDL_AudioSpec spec; Uint8 *buf = nullptr; Uint32 len = 0;
    if (!SDL_LoadWAV(path.c_str(), &spec, &buf, &len)) throwNova("sound: " + std::string(SDL_GetError()));
    SDL_AudioStream *st = SDL_NewAudioStream(spec.format, spec.channels, spec.freq, AUDIO_S16SYS, 2, 44100);
    auto clip = std::make_shared<Clip>();
    if (st)
    {
        SDL_AudioStreamPut(st, buf, (int)len);
        SDL_AudioStreamFlush(st);
        clip->s.resize((size_t)SDL_AudioStreamAvailable(st) / sizeof(Sint16));
        SDL_AudioStreamGet(st, clip->s.data(), (int)(clip->s.size() * sizeof(Sint16)));
        SDL_FreeAudioStream(st);
    }
    SDL_FreeWAV(buf);
    if (clip->s.empty()) throwNova("sound: cannot convert '" + path + "'");
    Val o = nova_obj();
    o->obj->set("duration", nova_num(clip->s.size() / 2 / 44100.0));
    put(o, "play", [clip](ValVec a) -> Val // play({volume, pan, loop}) -> voice id
    {
        needMixer();
        Val opt = a.empty() ? Val(nullptr) : a[0];
        float vol = (float)std::clamp(optNum(opt, "volume", 1.0), 0.0, 1.0), pan = (float)std::clamp(optNum(opt, "pan", 0.0), -1.0, 1.0);
        int id = g_nextVoice++;
        SDL_LockAudioDevice(g_mix);
        reapVoices();
        g_voices.push_back({clip, 0, vol * std::min(1.0f, 1 - pan), vol * std::min(1.0f, 1 + pan), optBool(opt, "loop", false), id});
        SDL_UnlockAudioDevice(g_mix);
        return nova_num(id);
    });
    put(o, "stop", [clip](ValVec) -> Val
    {
        if (!g_mix) return nova_null();
        SDL_LockAudioDevice(g_mix);
        g_voices.erase(std::remove_if(g_voices.begin(), g_voices.end(), [&](const Voice &v) { return v.clip == clip; }), g_voices.end());
        SDL_UnlockAudioDevice(g_mix);
        return nova_null();
    });
    return o;
}

// ── microphone (queued capture, no callback) ────────────────────────────
Val makeMic(int rate)
{
    if (SDL_InitSubSystem(SDL_INIT_AUDIO) != 0) throwNova(std::string("mic: ") + SDL_GetError());
    SDL_AudioSpec want{};
    want.freq = rate; want.format = AUDIO_S16SYS; want.channels = 1; want.samples = 1024;
    SDL_AudioDeviceID d = SDL_OpenAudioDevice(nullptr, 1, &want, nullptr, 0);
    if (!d) throwNova(std::string("mic: ") + SDL_GetError());
    SDL_PauseAudioDevice(d, 0);
    auto dev = std::make_shared<SDL_AudioDeviceID>(d);
    Val o = nova_obj();
    o->obj->set("rate", nova_num(rate));
    put(o, "read", [dev](ValVec) -> Val // samples captured since the last call, -1..1
    {
        ValVec out;
        Sint16 buf[2048];
        Uint32 got;
        while (*dev && (got = SDL_DequeueAudio(*dev, buf, sizeof buf)) > 0)
            for (Uint32 i = 0; i < got / 2; i++) out.push_back(nova_num(buf[i] / 32768.0));
        return nova_arr(std::move(out));
    });
    put(o, "close", [dev](ValVec) -> Val { if (*dev) SDL_CloseAudioDevice(*dev); *dev = 0; return nova_null(); });
    return o;
}

// ── extra window methods ────────────────────────────────────────────────
void windowExtras(Val &obj, const std::shared_ptr<Win> &w)
{
    auto M = [&](const char *n, Fn f) { put(obj, n, [w, f](ValVec a) { w->need(); return f(std::move(a)); }); };
    M("clip", [w](ValVec a) { SDL_Rect r{inum(a, 0), inum(a, 1), inum(a, 2), inum(a, 3)};
        SDL_RenderSetClipRect(w->ren, a.empty() ? nullptr : &r); return nova_null(); });
    M("createTarget", [w](ValVec a) { int tw = inum(a, 0), th = inum(a, 1);
        SDL_Texture *t = SDL_CreateTexture(w->ren, SDL_PIXELFORMAT_ARGB8888, SDL_TEXTUREACCESS_TARGET, tw, th);
        if (!t) throwNova(std::string("createTarget: ") + SDL_GetError());
        SDL_Texture *prev = SDL_GetRenderTarget(w->ren); // start transparent, not garbage
        SDL_SetRenderTarget(w->ren, t); SDL_SetRenderDrawColor(w->ren, 0, 0, 0, 0); SDL_RenderClear(w->ren);
        SDL_SetRenderTarget(w->ren, prev); w->use();
        return makeTexture(w, t, tw, th); });
    M("acceptDrops", [](ValVec a) { g_drops = a.empty() || a[0].asBool(); return nova_null(); });
    M("setTarget", [w](ValVec a) { Tex *t = a.empty() ? nullptr : texOf(a[0]);
        if (!a.empty() && a[0] && !a[0].isNull() && !t) throwNova("setTarget(target) or setTarget()");
        if (SDL_SetRenderTarget(w->ren, t ? t->t : nullptr) != 0) throwNova(std::string("setTarget: ") + SDL_GetError());
        return nova_null(); });
    M("position", [w](ValVec a) { if (a.size() >= 2) SDL_SetWindowPosition(w->win, inum(a, 0), inum(a, 1));
        int x = 0, y = 0; SDL_GetWindowPosition(w->win, &x, &y);
        Val o = nova_obj(); o->obj->set("x", nova_num(x)); o->obj->set("y", nova_num(y)); return o; });
    M("minSize", [w](ValVec a) { SDL_SetWindowMinimumSize(w->win, inum(a, 0), inum(a, 1)); return nova_null(); });
    M("maxSize", [w](ValVec a) { SDL_SetWindowMaximumSize(w->win, inum(a, 0), inum(a, 1)); return nova_null(); });
    M("minimize", [w](ValVec) { SDL_MinimizeWindow(w->win); return nova_null(); });
    M("maximize", [w](ValVec) { SDL_MaximizeWindow(w->win); return nova_null(); });
    M("restore", [w](ValVec) { SDL_RestoreWindow(w->win); return nova_null(); });
    M("raise", [w](ValVec) { SDL_RaiseWindow(w->win); return nova_null(); });
    M("opacity", [w](ValVec a) { return nova_bool(SDL_SetWindowOpacity(w->win, (float)std::clamp(num(a, 0, 1), 0.0, 1.0)) == 0); });
    M("icon", [w](ValVec a) { SDL_Surface *s = loadSurface(str(a, 0));
        if (!s) throwNova(std::string("icon: ") + SDL_GetError());
        SDL_SetWindowIcon(w->win, s); SDL_FreeSurface(s); return nova_null(); });
    M("loadFont", [w](ValVec a) { // loadFont(path, size) -> font
        needTtf();
        auto f = std::make_shared<Font>();
        f->f = g_ttf.OpenFont(str(a, 0).c_str(), inum(a, 1, 16));
        if (!f->f) throwNova("loadFont: " + std::string(SDL_GetError()));
        Val o = nova_obj();
        put(o, "size", [f](ValVec b) { int tw = 0, th = 0; g_ttf.Size(f->f, str(b, 0).c_str(), &tw, &th);
            Val s = nova_obj(); s->obj->set("w", nova_num(tw)); s->obj->set("h", nova_num(th)); return s; });
        put(o, "draw", [f, w](ValVec b) { // draw(x, y, text[, color]) -> width
            w->need();
            std::string s = str(b, 2);
            if (s.empty()) return nova_num(0);
            Col c = w->cur; readColor(b, 3, c);
            SDL_Surface *sf = g_ttf.Render(f->f, s.c_str(), SDL_Color{c.r, c.g, c.b, c.a});
            if (!sf) throwNova("font draw: " + std::string(SDL_GetError()));
            SDL_Texture *t = SDL_CreateTextureFromSurface(w->ren, sf);
            SDL_Rect dst{inum(b, 0), inum(b, 1), sf->w, sf->h};
            SDL_FreeSurface(sf);
            if (t) { SDL_RenderCopy(w->ren, t, nullptr, &dst); SDL_DestroyTexture(t); }
            return nova_num(dst.w); });
        return o; });
}

// ── OpenGL window (no SDL renderer; call GL through Std.FFI) ────────────
Val makeGlWindow(const std::string &title, int ww, int wh)
{
    initVideo(false);
    SDL_Window *win = SDL_CreateWindow(title.c_str(), SDL_WINDOWPOS_CENTERED, SDL_WINDOWPOS_CENTERED, ww, wh, SDL_WINDOW_OPENGL | SDL_WINDOW_RESIZABLE);
    if (!win) throwNova(std::string("glWindow: ") + SDL_GetError());
    SDL_GLContext ctx = SDL_GL_CreateContext(win);
    if (!ctx) { std::string e = SDL_GetError(); SDL_DestroyWindow(win); throwNova("glWindow: " + e); }
    struct Gl { SDL_Window *w; SDL_GLContext c;
        void close() { if (c) SDL_GL_DeleteContext(c); if (w) SDL_DestroyWindow(w); c = nullptr; w = nullptr; }
        ~Gl() { if (SDL_WasInit(SDL_INIT_VIDEO)) close(); } };
    auto g = std::shared_ptr<Gl>(new Gl{win, ctx});
    Val o = nova_obj();
    put(o, "makeCurrent", [g](ValVec) { if (g->w) SDL_GL_MakeCurrent(g->w, g->c); return nova_null(); });
    put(o, "swap", [g](ValVec) { if (g->w) SDL_GL_SwapWindow(g->w); return nova_null(); });
    put(o, "events", [g](ValVec) { ValVec out; SDL_Event e;
        while (SDL_PollEvent(&e)) { Val v = eventToNova(e, nullptr); if (v) out.push_back(v); }
        return nova_arr(std::move(out)); });
    put(o, "proc", [](ValVec a) { return nova_num((double)(uintptr_t)SDL_GL_GetProcAddress(str(a, 0).c_str())); });
    put(o, "close", [g](ValVec) { g->close(); return nova_null(); });
    return o;
}

// ── extra Std.SDL functions ─────────────────────────────────────────────
void namespaceExtras(Val &S)
{
    put(S, "openURL", [](ValVec a) { // web and mail links only
        std::string u = str(a, 0);
        if (u.rfind("https://", 0) != 0 && u.rfind("http://", 0) != 0 && u.rfind("mailto:", 0) != 0) throwNova("openURL: only http, https and mailto links");
#if SDL_VERSION_ATLEAST(2, 0, 14)
        return nova_bool(SDL_OpenURL(u.c_str()) == 0);
#else
        return nova_bool(false);
#endif
    });
    put(S, "cursor", [](ValVec a) { // cursor("arrow" | "hand" | "text" | "wait" | "crosshair" | "move" | "no")
        initVideo(false);
        static const std::map<std::string, SDL_SystemCursor> ids = {{"arrow", SDL_SYSTEM_CURSOR_ARROW}, {"hand", SDL_SYSTEM_CURSOR_HAND},
            {"text", SDL_SYSTEM_CURSOR_IBEAM}, {"wait", SDL_SYSTEM_CURSOR_WAIT}, {"crosshair", SDL_SYSTEM_CURSOR_CROSSHAIR},
            {"move", SDL_SYSTEM_CURSOR_SIZEALL}, {"no", SDL_SYSTEM_CURSOR_NO}};
        static std::map<std::string, SDL_Cursor *> made;
        auto it = ids.find(str(a, 0));
        if (it == ids.end()) throwNova("cursor: unknown name '" + str(a, 0) + "'");
        SDL_Cursor *&c = made[it->first];
        if (!c) c = SDL_CreateSystemCursor(it->second);
        if (c) SDL_SetCursor(c);
        return nova_bool(c != nullptr); });
    put(S, "controllers", [](ValVec) { initPads(); ValVec out;
        for (int i = 0; i < SDL_NumJoysticks(); i++) if (SDL_IsGameController(i)) out.push_back(makeController(i));
        return nova_arr(std::move(out)); });
    put(S, "joysticks", [](ValVec) { initPads(); ValVec out;
        for (int i = 0; i < SDL_NumJoysticks(); i++) out.push_back(makeJoystick(i));
        return nova_arr(std::move(out)); });
    put(S, "sound", [](ValVec a) { return makeSound(str(a, 0)); });
    put(S, "mic", [](ValVec a) { return makeMic(inum(a, 0, 44100)); });
    put(S, "glWindow", [](ValVec a) { return makeGlWindow(a.empty() ? "novac" : str(a, 0), inum(a, 1, 640), inum(a, 2, 480)); });
}
