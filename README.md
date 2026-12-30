# Novac programming language
an easy to use scripting language designed for quick general purpose programming and tools,
with it's own package manager shipped built in (nv+)
note: language core syntax and built ins documentation is coming later, for now you'll need to test it out yourself
syntax is js-like, but parentheses aren't needed in statements like until/repeat/if/while......, and will cause bugs if you ever use them in for statements


another note: for using nv+, just write it in the command line to see the usage, and a look at the examples/ directory is helpful if you need syntax examples
## Concurrency and async/await — what to expect

| Feature | What it really is | Safe for |
|---|---|---|
| `async` / `await` | Cooperative coroutines on **one thread**. A call runs immediately until its first `await` of another async task. Nothing runs at the same time. | Structuring code that waits on other async tasks. |
| `Std.Concurrency.WorkerThread` | Each worker has its own interpreter and talks through `postMessage` / `receive` / `wait()` / `join`. | **Real parallelism** (CPU-bound work). Use this one. |
| `Std.Concurrency.Thread`, `Std.Timers` | Run interpreter code on raw OS threads with **no global lock**. | Only code that touches no shared data. Two threads pushing to one array can crash, even with `Mutex.withLock`. |

Gotchas:

- `async` does **not** mean non-blocking. A blocking call (`Std.sleep`, file/network reads, `Getch`) stops *everything*. Three 400 ms async jobs take about 1200 ms, not 400 ms.
- To overlap slow work, start `WorkerThread`s and collect results with `receive()` / `wait()`.
- Don't share arrays, objects or maps between `Thread` / `Timers` callbacks and the main program. Pass messages through a `WorkerThread` instead.

`Std.eval(code)` evaluates a string of Nova code (also `novac eval <code>`).

## Turning a script into a command-line program (`novac cli-wrap`)

```
novac cli-wrap tool.nv            # builds ./tool (tool.exe on Windows)
novac cli-wrap tool.nv -o mytool  # choose the name
novac cli-wrap tool.nv --launcher # tiny shell/.cmd script that calls `novac run` (needs novac installed)
```

The result is a standalone executable: a copy of `novac` with your script embedded, so it runs on machines
without novac installed. Everything on the command line goes to your script through the `Cli` global, e.g.
`./tool Ann --shout --times 2` gives `Cli.positional = ["Ann"]`, `Cli.flags.shout`, `Cli.options.times`.
The script is syntax-checked first (`--no-check` to skip). Only the one file is embedded; files it `include`s
must exist next to the program at run time. Put the program anywhere on your `PATH` (or use `novac init PATH`
for novac itself) to use it like any other command.

Native kits are embedded too: if the script uses `Std.SDL`, `Std.Python` or `Std.NodeJs` (or `includeKit("x")`) and the
kit is installed (`novac init kits sdl`), its library goes into the program and is unpacked on first run. Force extra
ones with `--kits sdl,python`, or skip them with `--no-kits`. The machine running the program still needs the kit's
runtime library (e.g. SDL2) and the same OS/architecture. See `kits/README.md`.

## Native kits (`novac init kits`)

```
novac init kits sdl         # compile + install Std.SDL (graphics/input/audio via SDL2)
novac init kits --all       # everything that builds here;  --list shows status,  --local installs to ./nova_modules
```

After that `Std.SDL`, `Std.Python`, `Std.NodeJs` load themselves on first use. Details in `kits/README.md`; examples in `examples/kits/` and in `examples/sdl/`.
