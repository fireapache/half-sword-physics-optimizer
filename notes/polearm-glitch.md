# Polearm freeze / fly-away glitch (PhysOpt only) - fixed 2026-12-05

## Symptom
With PhysOpt, polearms froze in mid air for up to seconds (sometimes for good) and sometimes flew away.
Stock stepping (`AsyncInFlightSteps=0`, `p.AsyncPhysicsBlockMode=0`) does not show it.

## Detection (`tools/weapon_glitch.py` on a `weapmon` capture)
Only weapons that a fighter held at some point are judged.
- STUCK: pose exactly constant for 0.25 s or more while the body reports a speed above 150 cm/s.
- FREEZE: not held, pose constant for 1 s or more, origin more than 40 cm above the floor.
- FLY: speed above 4000 cm/s, a jump above 300 cm in one frame while not held, far from every fighter or high up.

## Reproduction (`tools/polearm_test.py`, hands-off, off-screen window)
Free Mode, 4 foes, Man at Arms tier, Carnage, `Free Mode Opponents Weapons Type` = 7 (Polearms; 5 one-handed,
6 two-handed), fights of 90 s restarted with `RestartLevel`.

| config | fights | STUCK | FREEZE | FLY |
|---|---|---|---|---|
| stock stepping | 3 | 0 | 0 | 1 (shield speed spike while held) |
| PhysOpt, no fix | 3 | 8 (0.4-3.3 s each) | 0 | 1 (polearm 5 m up) |
| PhysOpt, no fix, traced | 2 | 6 | 1 | 1 |
| PhysOpt + TeleportSync | 3 + 3 | 0 | 3 candidates, judged normal rests (see below) | 0 |

Random weapons (`--type 0`), 3 fights of 100 s each: stock 0 / 0 / 0; PhysOpt without the fix STUCK 4 (halberds and a
two-handed axe: the same per-frame writes happen to other long two-handed weapons); PhysOpt + TeleportSync STUCK 0 on
those weapons.

FREEZE candidates with the fix: a pavise (stands upright by design) and a dropped 172 cm polearm lying still for 2.7 s
at 37 degrees with its centre ~55 cm up (one end on the ground, the other propped), then nudged. No live velocity.

Open observations (not confirmed as glitches, not seen often enough to compare with stock):
- random fight with the fix: a shield just taken from the back stayed 20 s at the downed fighter's body (height pinned,
  reported speed at terminal velocity 649 cm/s, no Blueprint transform calls), then dropped to the ground;
- random fight with the fix: an axe lying on the ground became a fighter's right-hand weapon and went up at ~10 m/s
  (ballistic afterwards, no Blueprint calls on it). 1 event in 4 fights; 0 in 3 stock fights.
- the first capture (no fix) ended with a polearm static for 104 s at 62 degrees, ~120 cm up, right after a stuck burst.
  The FREEZE rule cannot tell a planted or propped weapon from one hanging in the air (it has no ground query).

## Root cause
Call tracing (`weapmon` swaps `UFunction::Func` of 65 Blueprint-callable natives): during every stuck window the
game's Blueprint calls `K2_SetWorldTransform` (twice), `K2_SetWorldLocation` and `K2_SetWorldRotation` on the
polearm's simulating root (`BaseMesh`) every frame; outside those bursts it does not. Only polearms get such
bursts (14-160 frames each; other weapons 1-3 writes at spawn). Bursts cover 1.4-8.8 % of the frames.

The engine stamps every game-thread transform write and ignores pulled physics results that are older than the
stamp (`FSingleParticlePhysicsProxy::PullFromPhysicsState`, OverWriteX/R). Stock stepping waits for physics
every frame, so the write is simulated and read back at once. With `p.AsyncPhysicsBlockMode=2` and steps in
flight, every result that arrives during a burst is older than the latest write: the pose stays at the written
value (which the Blueprint derived from the stale pose), the simulation is reset to it every step, and the hand
constraint builds up velocity (seen: up to 8876 cm/s) that is released when the burst ends.

## Fix (`hsphysopt/telesync.cpp`, ini `TeleportSync=1`)
The native entries of the Blueprint transform setters (25 functions on SceneComponent and Actor) are wrapped.
A write on a body that simulates physics sets the block mode global to 0 (wait for physics, as stock does) for
that frame and the next; then the configured mode returns. 11-16 % of the frames of a polearm fight wait.

Frame rate, same fight, alternating 10 s windows (`tools/telesync_ab.py --stock`): fix on 40.1 fps, fix off
38.5 fps, stock stepping 19.0 fps.
