# Half Sword physics-optimized build

Alternative launch binary for Half Sword (custom UE 5.4.4 fork, "Halfsword+Main") that
optimizes physics CPU cost without touching game data (paks, configs shipped with the game).

Layout:
- `tools/` - reverse-engineering helpers (PE string xrefs, disassembly, signature scans)
- `notes/` - findings per game build (addresses are build-specific; signatures are not)
- `patcher/` - re-applies all changes to a new game release
- `hsphysopt/` - companion DLL loaded only by the optimized exe

Game binaries and data are never committed.
