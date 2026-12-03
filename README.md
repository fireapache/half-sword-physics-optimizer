# Half Sword physics-optimized build (PhysOpt)

An alternative launch binary for Half Sword (Early Access 0.7.0.1, custom UE 5.4.4 "Halfsword+Main" CL-2980)
that removes the game thread's stall on physics. Physics itself is unchanged: same solver, same per-step
work, same step-size rule, real-time simulation. No game data (paks, shipped configs) is modified.

## What it changes

| piece | what |
|---|---|
| `HalfSwordUE5-Win64-Shipping-PhysOpt.exe` | byte-identical copy of the shipping exe plus one import of `HSPhysOpt.dll` (new `.hsimp` section). The original exe is untouched. |
| `HSPhysOpt.dll` | at startup: two signature-located code patches in `FPhysicsSolverBase::AdvanceAndDispatch_External`, a game-thread hook (`UGameEngine::Tick`) to apply console variables correctly, and `p.AsyncPhysicsBlockMode=2`. Also: frame-time log, benchmark/profiler commands. |
| `HSPhysOpt.ini` | settings (see `profiles/HSPhysOpt.ini`, commented). Saving it while the game runs re-applies the `[CVars]`. |

The fix in one paragraph: the game simulates physics in fixed steps (~4.2-4.9 ms) and the game thread
waited for every step each frame, so frame time grew with the number of steps (frame ~= G / (1 - c/h)).
UE's non-blocking mode (`p.AsyncPhysicsBlockMode=2`) avoids the wait but caps in-flight steps at 3 and
throws the rest of the simulated time away (measured: 0.64x real time, i.e. slow motion). PhysOpt raises
that cap (3 -> 8), so physics runs alongside the game thread and stays real time (measured 0.99-1.00).
Details and evidence: `notes/findings-cl2980.md`.

## Results (Ryzen 7 1800X, RX 9060 XT, 1280x720 low, frame cap lifted for the test)

4 Knight foes + player, Carnage, first 15 s of 4 fresh fights each (heaviest part of a fight):

| | stock | PhysOpt |
|---|---|---|
| average fps | 25.6 | **41.9** (+64%) |
| p99 frame time | 63 ms | **33 ms** |
| 1% low | 13.5 fps | **27.9 fps** |
| simulated time / wall time | real time | 0.99-1.00 |

Later in a fight PhysOpt measured 55-60 fps (p99 ~21 ms). The remaining limit is the game thread:
~39% Blueprint logic (game data) and ~27% the engine pushing moved bodies into its scene-query structure.

## Use

Launch `F:\SteamLibrary\steamapps\common\Half Sword\HalfswordUE5\Binaries\Win64\HalfSwordUE5-Win64-Shipping-PhysOpt.exe`
directly (Steam running). The DLL sets `SteamAppId=2397300` for the process.
Your in-game Frame Rate option still applies (it is 30 in your settings: raise it to see the gain).

Back to stock behaviour without uninstalling: set `AsyncInFlightSteps=0` and `p.AsyncPhysicsBlockMode=0`
in `HSPhysOpt.ini`. Uninstall: delete `HalfSwordUE5-Win64-Shipping-PhysOpt.exe*` and `HSPhysOpt.*` from that folder.

## After a game update

Quick way: run `patch.cmd` (or `.\patch.ps1`) from the repo root. It finds the game through Steam, builds
`HSPhysOpt.dll`, writes the PhysOpt exe next to the original and verifies it. Options: `-GameDir <path>`,
`-SkipBuild`, `-ResetIni` (backs up and replaces the game's `HSPhysOpt.ini`), `-VerifyOnly`.

Manual equivalent:

```powershell
cd E:\dev\halfsword-opt
& cmd.exe /c hsphysopt\build.cmd                       # only if the DLL source changed
.venv\Scripts\python patcher\make_physopt.py --game-dir "F:\SteamLibrary\steamapps\common\Half Sword" --dll build\HSPhysOpt.dll --ini profiles\HSPhysOpt.ini
```
Then start the PhysOpt exe once and check `HSPhysOpt.log`: every `patch ...` line must say it patched.
A patch whose signature no longer matches is skipped (never applied blindly); re-derive it with the
recipes in `notes/` and the tools below.

## Layout

- `hsphysopt/` - the DLL (MSVC, `build.cmd`; MinHook v1.3.3 vendored, BSD-2)
- `patcher/` - creates/verifies the PhysOpt exe from the shipping exe
- `profiles/` - shipped ini
- `notes/` - findings, engine internals, benchmark scene, per-build CVar dump
- `tools/` - reverse-engineering (`pe_xref.py`, `disas.py`, `build_index.py`, `analyze_profile.py`) and
  benchmarking (`relaunch.py`, `bench_run.py`, `ab_test.py`, `session_bench.py`, `screen_state.py`, `gamectl.py`)

DLL commands (write lines into `HSPhysOpt.cmd` next to the DLL): `set <cvar> <value>`, `apply`, `dump`,
`bench start <label>` / `bench stop`, `profile start <seconds> [thread prefixes]`,
`count|countdt <rva> [label]`, `poke <rva> <expected-hex> <new-hex>`.
