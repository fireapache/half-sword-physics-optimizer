# make_physopt.py

Creates `HalfSwordUE5-Win64-Shipping-PhysOpt.exe`, a copy of the game exe that also
imports `HSPhysOpt.dll` (symbol `HSPhysOpt_Anchor`), so Windows loads the DLL at startup.

## Usage

    .venv\Scripts\python.exe patcher\make_physopt.py --game-dir "<...>\Half Sword" [--dll build\HSPhysOpt.dll] [--ini <path>] [--out-name NAME.exe] [--out-dir DIR] [--dry-run]
    .venv\Scripts\python.exe patcher\make_physopt.py --verify-only <patched.exe> [--source <original.exe>]

`--out-dir` defaults to the exe's own folder (`HalfswordUE5\Binaries\Win64`). `--dll` is copied
next to the output; `--ini` is copied as `HSPhysOpt.ini` only if none exists (user tuning is never overwritten).
Also writes `<out-name>.patchinfo.json` (hashes, added section, date, version).

## What it changes (in the copy only; the original exe is never touched)

- Appends section `.hsimp` (RW data) holding a new import table: all original descriptors verbatim,
  then the HSPhysOpt.dll descriptor last, then a terminator, plus its thunks, hint/name and DLL name.
- Updates NumberOfSections, SizeOfImage, SizeOfInitializedData, the IMPORT directory, and the checksum.
- Zeroes the BOUND_IMPORT and SECURITY directories, drops any Authenticode blob, clears FORCE_INTEGRITY.
- Fails with a message if there is no spare section-header slot or if non-certificate overlay exists.

After writing, it verifies: import list = original + HSPhysOpt.dll last, every original import identical,
every original section byte-identical, checksum correct.

## Revert

Delete the `-PhysOpt` exe, its `.patchinfo.json`, and `HSPhysOpt.dll` / `HSPhysOpt.ini`.
