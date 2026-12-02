# HSPhysOpt

Windows x64 DLL loaded into `HalfSwordUE5-Win64-Shipping-PhysOpt.exe` through an added PE import
of the exported symbol `HSPhysOpt_Anchor`. It sets Unreal console variables from code at startup,
logs live CVar values, measures frame times and samples thread stacks. See
`../notes/engine-console-manager.md` for the engine facts.

## What it does

1. `DllMain` sets `SteamAppId` / `SteamGameId` (2397300) if unset and starts one worker thread.
2. The worker finds `IConsoleManager::Singleton` by signature (no hardcoded RVA): a UTF-16 CVar name
   in the image, the `lea` that references it, its function via `.pdata`, then `mov rcx,[rip+x]; test rcx,rcx`
   in the prologue. Fallback names: `p.Chaos.Solver.Iterations.Position`, `t.MaxFPS`, `r.VSync`.
3. It polls (1 ms, up to 60 s) until the manager exists and every `[CVars]` name is registered,
   then applies each with `Set(value, ECVF_SetByCode)` and logs `name: before -> after (requested X)`.
4. It hooks `IDXGISwapChain::Present` (frame timing, below), then runs a loop (25 ms tick):
   - after `DumpDelaySeconds`: logs every CVar whose name (UTF-16 string in `.rdata`) starts with one
     of `DumpPrefixes`, sorted, then optionally re-applies `[CVars]` and reports drift;
   - every 500 ms: **ini hot reload**, if the `HSPhysOpt.ini` write time changed, `[CVars]` is re-read
     and every entry applied again (same log format as the first apply);
   - every 250 ms: command file (below);
   - frame ring drain for `bench`, and the periodic FPS line.

All engine calls run under SEH; on a fault the console features switch off (logged), the loop goes on.
If the console manager is not found, frame timing, bench and profiler still work.

## Frame timing

The `Present` address is read from vtable slot 8 of a temporary D3D11 swap chain (hidden 16x16 window,
hardware then WARP; created and destroyed on the worker thread). dxgi's implementation is shared with
D3D12 swap chains. MinHook (`third_party/minhook`, BSD-2, v1.3.3) hooks it. The detour does
`QueryPerformanceCounter`, writes the delta (ms) into a 16384-float ring buffer, and calls the original:
no allocation, no locks, no logging. d3d11/dxgi are loaded with `LoadLibrary`/`GetProcAddress`, not
imported. If hooking fails the worker logs it and continues without frame timing.

Every `FpsReportSeconds` (10) the log gets
`FPS frames=N avg=X fps avg_ms=Y p50=.. p95=.. p99=.. max=..` for that window.

## Command file

`HSPhysOpt.cmd` next to the DLL: if it exists it is read (ASCII, one command per line, `;`/`#` comment),
deleted, and each command executed and logged as `command: ...`.

| command | effect |
|---|---|
| `bench start <label>` | begin a capture: frame deltas plus per-thread CPU time baseline |
| `bench stop` | end it; append one line to `HSPhysOpt_bench.csv`, write `HSPhysOpt_frames_<label>.csv` |
| `profile start <seconds> [prefix,prefix,...]` | sampling profiler on threads whose description starts with a prefix; default `GameThread,Chaos,Foreground Worker,Background Worker,RenderThread,RHIThread` |
| `apply` | apply `[CVars]` now |
| `dump` | run the CVar dump now |
| `set <name> <value>` | `Set` one CVar with SetByCode, log before/after |

### `HSPhysOpt_bench.csv`

Header (written when the file is created):
`utc_time,label,seconds,frames,avg_fps,avg_ms,p50_ms,p95_ms,p99_ms,max_ms,low1pct_fps,gt_cpu_pct,rt_cpu_pct,rhi_cpu_pct,top_threads`

`low1pct_fps` = 1000 / mean of the slowest 1% frame deltas. `*_cpu_pct` = CPU time of the threads
named `GameThread` / starting with `RenderThread` / `RHIThread` over the capture, in percent of one core
(thread names come from `GetThreadDescription`; threads that exit keep their last reading).
`top_threads` = the 8 busiest threads as `name:pct` joined by `|` (`tid<N>` if unnamed).
`HSPhysOpt_frames_<label>.csv` has one frame delta (ms) per line. The label is sanitized to `[A-Za-z0-9._-]`.

### Sampling profiler

Dedicated thread at `THREAD_PRIORITY_TIME_CRITICAL`, `timeBeginPeriod(1)`, one cycle about every 1-2 ms.
Targets are re-enumerated every 500 ms. Per target: `SuspendThread`, `GetThreadContext`, up to 48 frames
with `RtlLookupFunctionEntry` + `RtlVirtualUnwind`, `ResumeThread`. Only preallocated fixed arrays are
touched while a thread is suspended; aggregation happens after the resume. The module table is a
Toolhelp snapshot taken at profile start (modules loaded later show as module `?`).

`HSPhysOpt_profile_<n>.csv`: `group,module,func_rva,exclusive,inclusive`, sorted by exclusive hits
descending, rows with inclusive >= 2. `group` = thread description with digits stripped
(`Foreground Worker #`). `func_rva` is the image-relative `BeginAddress` of the function. Frames with no
unwind entry (leaf functions without a stack frame) use the raw RVA moved back to the end of the preceding
`.pdata` function (rounded up to 16), so such leaves are grouped per gap, not per instruction.

`HSPhysOpt_profile_<n>_stacks.csv`: `count,group,rva1;rva2;...`, the top 300 distinct leaf-to-root
stacks per group for `GameThread` and every group containing `Chaos` or `Physics`; frames of the main
exe are bare hex RVAs, others `module+rva`. Stacks are deduplicated by a 64-bit hash of the function keys.
The log reports samples per group and the sampler's own busy time.

## Files next to the DLL

`HSPhysOpt.ini` (created with defaults if missing), `HSPhysOpt.log` (truncated at start,
UTF-8, `[ms since load]` prefix, flushed per line), `HSPhysOpt.cmd` (you create it), and the csv outputs above.

| key | default | meaning |
|---|---|---|
| `[General] Enabled` | 1 | 0 = do nothing (log only) |
| `[General] DumpDelaySeconds` | 25 | wait before the dump |
| `[General] DumpPrefixes` | `p.,t.MaxFPS` | comma list of name prefixes to dump |
| `[General] ReapplyAfterDump` | 1 | re-apply `[CVars]` after the dump |
| `[General] FpsReportSeconds` | 10 | interval of the `FPS` log line |
| `[CVars] name=value` | none | applied in file order, re-applied on every save; `;` starts a comment |

Only `[CVars]` is hot reloaded; `[General]` is read once at start. Removing a line does not revert the CVar.

## Build

```
hsphysopt\build.cmd
```

Needs Visual Studio 18 Community (finds `vcvars64.bat` itself). Outputs `..\build\HSPhysOpt.dll`
and `..\build\testhost.exe` (/W4 /WX, static CRT; MinHook compiled at /W3). DLL imports: KERNEL32,
USER32 (probe window), WINMM (`timeBeginPeriod`); d3d11/dxgi are loaded dynamically.

Smoke test: `build\testhost.exe build\HSPhysOpt.dll` (about 7 s). It writes its own ini, opens a window
with a D3D11 swap chain presenting at vsync, runs a thread named `GameThread` that burns CPU in
`BurnA/B/C`, writes `HSPhysOpt.cmd` (`bench start`, `profile start 2 GameThread`, `bench stop`) and
rewrites the ini mid-run. Read `build\HSPhysOpt.log` and the csv files; there is no engine, so the
CVar parts only log "console unavailable". Delete the outputs afterwards.
