# Native kits

A kit is a shared library (`.so` / `.dll` / `.dylib`) that exports `extern "C" void nova_kit_register(novac::Executor*)`
and installs new functions into the interpreter. novac exports its symbols (`ENABLE_EXPORTS`) so kits can call back into it.

## Quick start

```
novac init kits sdl            # compile + install one kit      (novac init kits --list shows status)
novac init kits --all          # every kit that builds on this machine
novac init kits --local sdl    # install into ./nova_modules instead of ~/.novac/kits
```

Then just use it - `Std.SDL`, `Std.Python`, `Std.NodeJs` load their kit the first time you touch them:

```
let win = Std.SDL.window("hi", 320, 200)
```

`novac init kits` needs a novac source checkout (run it from there, or set `NOVAC_SOURCE=/path/to/novac`), a C++20
compiler, and the kit's dependency (SDL2 dev files, Python dev files, libnode). Missing dependencies are reported with
the install command for your OS.

## Where novac looks for a kit (`Std.FFI.includeKit("name")`)

1. each directory in `NOVAC_KIT_PATH` (`:` separated, `;` on Windows) - `<dir>/<name>/main.so` or `<dir>/<name>/out/main.so`
2. `./nova_modules/<name>/out/main.so`
3. `~/.novac/kits/<name>/main.so` (`%USERPROFILE%\.novac\kits` on Windows)
4. `<novac dir>/kits/`, `<novac dir>/../kits/`, and the source checkout's `kits/`

`Std.FFI.dinclude("path/main.so")` loads a library by explicit path.

## Standalone programs with kits

`novac cli-wrap app.nv` embeds the kits the script uses (it detects `Std.SDL`, `Std.Python`, `Std.NodeJs`,
`includeKit("x")`); add more with `--kits sdl,python`, skip with `--no-kits`. At run time they are unpacked to a temp
cache and found through `NOVAC_KIT_PATH`. The target machine still needs the kit's runtime library (SDL2, libpython,
libnode) and must be the same OS/architecture as the machine that built the program.

## Kits

| Kit | Adds | Needs |
|---|---|---|
| `sdl` | `Std.SDL` - windows, 2D drawing, text, textures, input events, audio tones, headless mode | SDL2 |
| `python` | `Std.Python` - embedded CPython | Python dev files |
| `nodejs` | `Std.NodeJs` - embedded Node.js/V8 | libnode + headers (`NODE_INCLUDE`, `NODE_LIBDIR`) |

Other ways to build: `cmake --build . --target kits` (manual SDL override: `-DNOVAC_SDL2_INCLUDE=... -DNOVAC_SDL2_LIBRARY=...`)
or `sh kits/<name>/build.sh`.

### Std.SDL

`Std.SDL.window(title, w, h, {resizable, fullscreen, vsync, headless, software, borderless, hidden})` returns a window
object: `color`, `clear`, `present`, `point`, `line`, `rect`/`fillRect`, `circle`/`fillCircle`, `ellipse`/`fillEllipse`,
`triangle`/`fillTriangle`, `polygon`/`fillPolygon`, `text(x, y, str, {color, scale})` (built-in 8x16 font),
`loadImage` (BMP), `texture`/`updateTexture`/`image`, `pixel(x, y)`, `screenshot("x.bmp")`, `poll`/`events`,
`keyDown` (by physical key position, so it is layout independent), `mouse`, `captureMouse(true)` (relative mouse mode for mouse-look; motion events then carry `dx`/`dy`), and `run((dt, events) => ..., {fps})` (presents every frame; return `false` or close the window to stop).
Namespace helpers: `ticks`, `delay`, `beep(freq, ms)`, `playWav`, `clipboard`, `message`, `displays`, `push(event)`.
Colours: `"red"`, `"#rrggbb"`, `"#rrggbbaa"`, `r, g, b[, a]` or `[r, g, b, a]`.
`{headless: true}` (or env `NOVAC_SDL_HEADLESS=1`) renders in software with no display - useful for CI and tests.
Examples: `examples/sdl/sdl_*.nv` - including `sdl_voxel.nv`, a small Minecraft-like block game (walk, jump, fly, break/place blocks).

### Python / Node bridges

Both work the same way: `eval(code)`, `exec(code)`, `import`/`require(name)`, `get`/`set` for globals, `ref(x)`
for live containers, and proxies for everything that is not plain data. Plain data is copied; modules, classes, instances
and functions stay live in their own runtime and are driven through the proxy (`obj.prop`, `obj.method(args)`, `obj[i]`,
`for x of obj`, `a + b`, printing). Nova functions can be passed as callbacks. Python extras: `Py.kwargs({...})`.
Node extras: `N.await(promise)`, `N.run()`, `N.new(Class, ...args)`.

## Status

| | Linux | macOS | Windows |
|---|---|---|---|
| sdl | tested (headless, SDL 2.30) | untested | untested |
| python | tested (3.13) | untested | untested |
| nodejs | compiles against Node 22 headers, never linked/run | untested | untested |
| `novac init kits`, autoload, cli-wrap embedding | tested | untested | untested |


### Textures and fullscreen (SDL kit additions)

- `win.atlas(tileSize, tilesPerRow, pixels[, {fog:[r,g,b]}])` uploads a tile atlas (`pixels` are `0xAARRGGBB` numbers; a plain `0` is transparent). `win.fog(r,g,b)` re-blends the fogged copies when the sky colour changes.
- `win.texQuad(coords12, tile, fog, shade, alpha, focal, cx, cy)` draws a perspective-correct textured quad from four camera-space corners (clipped at the near plane); `win.tileQuad(tile, pts8, shade, alpha)` and `win.tile(tile, x, y, size, {shade, alpha})` draw flat tiles for UI.
- `win.logicalSize(w, h)` renders at a fixed size and scales to the window, so `win.fullscreen(true)` and resizable windows just work. `win.isFullscreen()` reports the state.

`examples/kits/sdl_voxel.nv` (novacraft) uses all of these; rebuild the kit with `novac init kits sdl` after updating.

## Std.SDL extras

- Window: `clip(x,y,w,h)` / `clip()`, `createTarget(w,h)`, `setTarget(t)` / `setTarget()`, `position`, `minSize`, `maxSize`,
  `minimize`, `maximize`, `restore`, `raise`, `opacity`, `icon(path)`, `acceptDrops()` (then `drop` events), `loadFont(path,size)` -> `draw(x,y,text,color?)`, `size(text)`
- `Std.SDL`: `openURL`, `cursor(name)`, `controllers()`, `joysticks()` (`padButton`, `padAxis`, `padAdded`, `padRemoved` events),
  `sound(wav)` -> `play({volume,pan,loop})`, `stop()`; `mic(rate)` -> `read()`, `close()`; `glWindow(title,w,h)`
- PNG/JPEG needs SDL2_image and fonts need SDL2_ttf, installed at run time.
