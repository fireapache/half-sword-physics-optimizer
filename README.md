# Half Sword physics-optimized build (PhysOpt)

An alternative launch binary for Half Sword (Early Access 0.7.0.1, custom UE 5.4.4 "Halfsword+Main" CL-2980)
that removes the game thread's stall on physics. Physics itself is unchanged: same solver, same per-step
work, same step-size rule, real-time simulation. No game data (paks, shipped configs) is modified.

Current version: **1.1** (polearm freeze / fly-away fix), see [CHANGELOG.md](CHANGELOG.md).

## How to use

1. Download or clone this repository.
2. Double-click **`patch.cmd`** (or run `.\patch.ps1`).

## Options

Missing [dependencies](#dependencies) are installed first by `setup.cmd`, which `patch.cmd` runs by itself
(it asks before the large C++ compiler install). `patch.cmd` then:
1. finds the game in your Steam libraries and in the Epic Games Store. If it is installed in both, it asks
   which one to patch (or pass `--store Steam` / `--store Epic`). If it is not found, pass the game exe:
   `patch.cmd --path "<game folder>\HalfSwordUE5\Binaries\Win64\HalfSwordUE5-Win64-Shipping.exe"`
   (a game folder works too). With `--path` no store is searched.
2. compiles `HSPhysOpt.dll` if it is missing or older than the sources,
3. writes `HalfSwordUE5-Win64-Shipping-PhysOpt.exe` next to the original exe, copies the DLL and a default
   `HSPhysOpt.ini`, and verifies that every original section of the exe is byte-identical.

| option | short | what it does |
|---|---|---|
| `--path <exe or folder>` | `-p` | patch this game exe; no store is searched |
| `--store Steam\|Epic` | `-s` | game installed in both stores: patch this one without asking |
| `--list-installs` | `-l` | show every Half Sword install found (demo included) and exit |
| `--rebuild` | | always recompile `HSPhysOpt.dll` |
| `--skip-build` | `-sb` | never compile; use the existing `build\HSPhysOpt.dll` |
| `--reset-ini` | | back up the game's `HSPhysOpt.ini` and replace it with the default profile |
| `--verify-only` | | re-check an existing PhysOpt exe against the original and exit |
| `--yes` | `-y` | install missing dependencies without asking |
| `--help` | `-h` | show the options |

## Playing

Launch `<Half Sword>\HalfswordUE5\Binaries\Win64\HalfSwordUE5-Win64-Shipping-PhysOpt.exe` directly
(Steam copy: with Steam running; the DLL sets `SteamAppId=2397300` for the process). The original exe still
launches the unmodified game from its store. Epic copy: start the PhysOpt exe directly; this path is untested
with the full Epic game, so please report whether it starts without the Epic launcher. The in-game Frame Rate option still applies: raise it above 30 to see the gain.

Back to stock behaviour without uninstalling: set `AsyncInFlightSteps=0` and `p.AsyncPhysicsBlockMode=0`
in `HSPhysOpt.ini`. Uninstall: delete `HalfSwordUE5-Win64-Shipping-PhysOpt.exe*` and `HSPhysOpt.*` from that folder.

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

Polearm fix (`TeleportSync=1`, on by default): with physics no longer awaited, polearms froze in the air or
flew away. The game teleports a polearm's physics body every frame during some moves, and the engine ignores
physics results older than the last such write, so with steps still in flight the weapon stopped following the
simulation. PhysOpt now waits for physics (the stock behaviour) on exactly the frames where a Blueprint moves a
simulating body, and nowhere else. Measured over 6 polearm fights: 0 stuck-pose episodes (6-8 per 2-3 fights without
the fix, 0 with stock stepping), with no measurable frame-rate cost (40.1 vs 38.5 fps; stock stepping 19.0).
Reproduce with `python tools/polearm_test.py` (see `notes/polearm-glitch.md`).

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

## Dependencies

Windows 10/11 x64 and Half Sword from Steam or the Epic Games Store (the free demo is not supported).
Everything else is installed by **`setup.cmd`** (`.\setup.ps1`), which `patch.cmd` runs by itself when something
is missing. Only what is missing is installed:

- **Python with `pefile`** (no administrator rights, nothing changed system-wide):
  - a Python 3.8+ is already installed: a private `.venv` in this folder gets `pefile`;
  - no Python: the official embeddable Python is downloaded from python.org into `.deps\python` (its
    `python.exe` must carry a valid Python Software Foundation signature), with the `pefile` wheel from PyPI
    (SHA-256 pinned).
- **C++ compiler** (only needed to compile `HSPhysOpt.dll`): Microsoft's Visual Studio Build Tools bootstrapper
  (must carry a valid Microsoft signature) installs only the MSVC x64 compiler and the Windows SDK. This is a few GB
  and Windows asks for administrator rights once, so setup asks first (`--yes` skips the question). An existing
  Visual Studio 2019 or newer with the C++ tools is used as is.

`setup.cmd --dry-run` shows what is present and what would be installed; `setup.cmd --help` lists the options.

## After a game update

Run `patch.cmd` again: a Steam update replaces the original exe, and the PhysOpt exe must be regenerated from it.

Manual equivalent (from the repository root):

```powershell
hsphysopt\build.cmd dll                                # only if the DLL source changed
.venv\Scripts\python patcher\make_physopt.py --game-dir "<library>\steamapps\common\Half Sword" --dll build\HSPhysOpt.dll --ini profiles\HSPhysOpt.ini
```
Then start the PhysOpt exe once and check `HSPhysOpt.log`: every `patch ...` line must say it patched.
A patch whose signature no longer matches is skipped (never applied blindly); re-derive it with the
recipes in `notes/` and the tools below.

## Layout

- `hsphysopt/` - the DLL (MSVC, `build.cmd`; MinHook v1.3.3 vendored, BSD-2)
- `patcher/` - creates/verifies the PhysOpt exe from the shipping exe
- `profiles/` - shipped ini
- `CHANGELOG.md` - what changed in each version
- `patch.ps1`/`patch.cmd` - installer; `setup.ps1`/`setup.cmd` - dependency setup; `scripts/deps.ps1` - shared
  dependency detection
- `notes/` - findings, engine internals, benchmark scene, per-build CVar dump
- `tools/` - reverse-engineering (`pe_xref.py`, `disas.py`, `build_index.py`, `analyze_profile.py`) and
  benchmarking (`relaunch.py`, `bench_run.py`, `ab_test.py`, `session_bench.py`, `screen_state.py`, `gamectl.py`)

DLL commands (write lines into `HSPhysOpt.cmd` next to the DLL): `set <cvar> <value>`, `apply`, `dump`,
`bench start <label>` / `bench stop`, `profile start <seconds> [thread prefixes]`,
`count|countdt <rva> [label]`, `poke <rva> <expected-hex> <new-hex>`.
