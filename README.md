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
