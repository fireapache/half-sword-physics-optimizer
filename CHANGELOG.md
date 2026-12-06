# Changelog

Versions of the PhysOpt build (`HSPhysOpt.dll` + installer). The DLL writes its version on the first line of
`HSPhysOpt.log`. To update: get the new version of this repository and run `patch.cmd` again.

## 1.1 - 2026-12-06

### Fixed
- **Polearms freezing in mid air or flying away.** With PhysOpt, polearms (and other long two-handed weapons such
  as halberds and two-handed axes) could stop following the simulation for up to seconds and then launch. The game
  teleports such a weapon's physics body every frame during some moves, and the engine ignores physics results
  older than the last such write; with physics no longer awaited, the weapon never received a newer result.
  PhysOpt now waits for physics, as the stock game does, on exactly the frames where the game moves a simulating
  body, and nowhere else. Measured: 6-8 stuck-pose episodes per test run before, 0 in 6 polearm fights after;
  no measurable frame-rate cost (40.1 vs 38.5 fps in the same fight; stock stepping 19.0 fps).

### Added
- `TeleportSync=1` in `HSPhysOpt.ini` (`[General]`, on by default; `0` turns the polearm fix off). An existing
  ini without the line uses the default, so the fix is active after updating.
- Diagnostics: `weapmon start|stop` command (per-frame weapon trace and Blueprint call tracing in
  `HSPhysOpt_weapons.csv`) and `telesync on|off` (runtime switch of the fix for A/B tests).
- Test tools: `tools/polearm_test.py` (hands-off reproduction of the glitch), `tools/weapon_glitch.py` (detector),
  `tools/telesync_ab.py` (frame-rate A/B). Evidence and open observations: `notes/polearm-glitch.md`.

### Changed
- The off-screen test navigation skips the intro pages as soon as each appears.

## 1.0 - 2026-12-04

First distributed version.

- `HalfSwordUE5-Win64-Shipping-PhysOpt.exe`: byte-identical copy of the game exe plus one import of
  `HSPhysOpt.dll`; the original exe is untouched.
- Physics pipelining: the game thread no longer waits for every physics step (`p.AsyncPhysicsBlockMode=2`), and
  the engine's in-flight step cap is raised from 3 to 8 so physics stays real time instead of slow motion.
  25.6 -> 41.9 fps in heavy fights with 4 armored foes.
- Console variables applied on the game thread (`UGameEngine::Tick` hook), settings in `HSPhysOpt.ini` with hot
  reload of `[CVars]`.
- `patch.cmd` / `patch.ps1`: finds the game in Steam or the Epic Games Store (or `--path`), compiles the DLL when
  needed, writes and verifies the PhysOpt exe. `setup.cmd` installs missing dependencies.
