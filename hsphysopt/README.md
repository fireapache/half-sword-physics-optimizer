# HSPhysOpt

Windows x64 DLL loaded into `HalfSwordUE5-Win64-Shipping-PhysOpt.exe` through an added PE import
of the exported symbol `HSPhysOpt_Anchor`. It sets Unreal console variables from code at startup
and logs live CVar values. See `../notes/engine-console-manager.md` for the engine facts.

## What it does

1. `DllMain` sets `SteamAppId` / `SteamGameId` (2397300) if unset and starts one worker thread.
2. The worker finds `IConsoleManager::Singleton` by signature (no hardcoded RVA): a UTF-16 CVar name
   in the image, the `lea` that references it, its function via `.pdata`, then `mov rcx,[rip+x]; test rcx,rcx`
   in the prologue. Fallback names: `p.Chaos.Solver.Iterations.Position`, `t.MaxFPS`, `r.VSync`.
3. It polls (1 ms, up to 60 s) until the manager exists and every `[CVars]` name is registered,
   then applies each with `Set(value, ECVF_SetByCode)` and logs `name: before -> after (requested X)`.
4. After `DumpDelaySeconds` it logs every CVar whose name (UTF-16 string in `.rdata`) starts with one
   of `DumpPrefixes`, sorted, then optionally re-applies `[CVars]` and reports drift.

All engine calls run under SEH; on a fault the worker logs and stops.

## Files next to the DLL

`HSPhysOpt.ini` (created with defaults if missing) and `HSPhysOpt.log` (truncated at start,
UTF-8, `[ms since load]` prefix, flushed per line).

| key | default | meaning |
|---|---|---|
| `[General] Enabled` | 1 | 0 = do nothing (log only) |
| `[General] DumpDelaySeconds` | 25 | wait before the dump |
| `[General] DumpPrefixes` | `p.,t.MaxFPS` | comma list of name prefixes to dump |
| `[General] ReapplyAfterDump` | 1 | re-apply `[CVars]` after the dump |
| `[CVars] name=value` | none | applied in file order; `;` starts a comment |

## Build

```
hsphysopt\build.cmd
```

Needs Visual Studio 18 Community (finds `vcvars64.bat` itself). Outputs `..\build\HSPhysOpt.dll`
and `..\build\testhost.exe` (/W4 /WX, static CRT, only KERNEL32 imported). Smoke test:
`build\testhost.exe build\HSPhysOpt.dll`, then read `build\HSPhysOpt.log`.
