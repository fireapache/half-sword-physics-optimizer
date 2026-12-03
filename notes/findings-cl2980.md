# Performance findings (CL-2980, EA 0.7.0.1), Ryzen 7 1800X + RX 9060 XT, 1280x720 low settings

Scene: Free Mode -> Fight: N Knight foes + Carnage, player backing off (see benchmark-scene.md).

## Baseline (stock settings, frame cap lifted)
| scene | fps | frame ms | notes |
|---|---|---|---|
| 5 knights + player | ~11 | ~85-93 | 16 physics steps/frame (cap) -> sim time ~0.85x real time |
| 4 knights + player | ~19-20 | ~50 | ~10.5 physics steps/frame, sim time ~1.0x |

## Where the time goes
- Physics is async Chaos with a fixed step: ~4.75-4.9 ms dt (~205 Hz). Evolution step `0x1d1d230(this, double dt, FSubStepInfo&)`.
- Step cost: ~2.9 ms (4 knights), ~4.7 ms (5 knights). Breakdown (5 knights, per step):
  narrow-phase parallel-for `0x1d22700` 2.4 ms (55%), phases `0x1e93130` 0.54, `0x1b3ca40` 0.4,
  `0x1cb5bd0` 0.25, acceleration structure `0x1d02590` 0.21; ~29 PhysicsParallelFor calls per step.
- Narrow phase lives in the 0x1e2xxxx collision code (UnionBVH / MaxShapePairs / manifold / GJK area):
  armored bodies are unions of many convex shapes.
- The game thread blocks on physics every frame (`p.AsyncPhysicsBlockMode=0`, wait in UWorld::Tick
  tick-group barrier, ~75-80% of GT time). Its own work is ~20 ms/frame: ~40% Blueprint VM (game data),
  ~30% component moves -> overlap updates / AABB-tree dirty updates.
- Frame ~= G / (1 - c/h) with G = GT work, c = step cost, h = step dt: extremely sensitive to c.

## Experiments
| change | result | verdict |
|---|---|---|
| `p.Chaos.Collision.UseGJK2=1` | -6.5% +/- 12% (noise) | no gain |
| `-foregroundworkers=6` (cmdline injection) | 11.0 vs 11.8 fps | no gain: not worker-starved |
| `p.AsyncPhysicsBlockMode=2` | 46-56 fps BUT simulated/wall time 0.64 (slow motion) | REJECTED (breaks playability) |
| `p.AsyncPhysicsBlockMode=1` | 16-19 fps | no gain |

## The fix: physics pipelining without dropping time (2026-12-02)
`FPhysicsSolverBase::AdvanceAndDispatch_External` (`0x1e8dd10`): NumSteps = floor(Accumulated / AsyncDt) and the
time is subtracted up front; with `AsyncPhysicsBlockMode==2` it then clamps NumSteps to `3 - InFlight`
(`mov ecx,3` at `0x1e8de26`) and the clamped time is lost -> slow motion. Patch: cap 3 -> 8
(signature `F0 41 0F B1 9D ?? ?? 00 00 B9 03 00 00 00 2B C8 44 3B C1 44 0F 4F C1`, imm at +10) together with
`p.AsyncPhysicsBlockMode=2` at startup.

| 4 knights + player, Carnage, paired A/B in one fight | fps (5 windows) | mean |
|---|---|---|
| stock (mode 0) | 12.3 10.7 12.9 11.3 13.9 | 12.2 |
| PhysOpt (mode 2 + cap 8) | 38.5 42.3 41.8 41.1 43.2 | 41.4 (+241%) |

Simulated/wall time with the patch: 0.94-0.98 (stock 0.95-1.00). Same fixed physics step and solver work;
the game thread no longer waits for each step (physics may queue up to 8 steps ahead).

## Root cause of "fresh fights stay slow" (fixed)
FConsoleVariableRef only writes its backing global (what engine code reads) when Set runs on the GAME
THREAD; from our worker thread only the shadow value and OnChanged delegates were updated. The
AsyncPhysicsBlockMode delegate wrote the live solvers' copy (solver+0x258), so mid-fight toggles worked,
but every new solver copied the stale global (0). Fix: HSPhysOpt hooks UGameEngine::Tick (found via the
"UGameEngine::Tick.ViewportClosed" string) and runs all CVar work on the game thread; plus a patch makes
the three dispatch reads use the CVar global directly. Earlier "no effect" CVar experiments (e.g.
UseGJK2) were done with the broken off-thread set and must be redone.

| 4 knights + player, Carnage, fresh fight, final build | fps | sim/wall |
|---|---|---|
| PhysOpt | 58.2 / 59.5 (5 s windows), p99 20-22 ms | 1.000 |
| same fight A/B: stock mode 0 vs PhysOpt | 29.4 vs 54.5 (+86%) | |

Physics dt follows the frame time (~frame/ceil(frame/5ms)): 4.2 ms at 60 fps, 4.85 ms at 20 fps, same rule as stock.

## Tooling facts
- `t.MaxFPS` is set by the game at Console priority (frame-rate option); HSPhysOpt falls back to it.
- `TaskGraph.NumForegroundWorkers` CVar is ignored; `-foregroundworkers=N` works (ExtraCommandLine).
- Solver constructor `0x1e8d250` copies `p.AsyncPhysicsBlockMode` into solver field +0x258.

## Armor / data investigation (2026-12-03)
Pak index is AES-encrypted; assets were NOT extracted (no key extraction). Measured at runtime instead.

Per physics step (narrow phase counters, patched build):
| scene | shape-pair calls | convex manifolds | step ms | fps |
|---|---|---|---|---|
| 4 Beggars + player | 704 | 54 | 1.4 | 59-65 |
| 4 Knights + player | 5,344 | 1,923 | 2.8-2.9 | 39-43 |
| 1 lone Knight walking | ~29 | 0 | 0.54 | ~100 |

- Not tri-mesh "complex collision" (UseConvexTriMesh path ~1% of worker time); cost is the count of convex
  shape pairs. Armor does NOT collide with its own wearer (lone knight: 0 manifolds); contacts come from
  armored bodies touching each other and the ground.
- Physics now has headroom (pipelined); the game thread is the limit. Knights vs Beggars GT: 24.2 vs
  15.1 ms/frame. Extra: ~4.2 ms kinematic/attached body moves -> game-thread scene-query AABB tree updates
  (~700 element updates/frame, ~7 us each, 45% via deferred kinematic updates at StartPhysics),
  ~3.5 ms Blueprint VM, physics push. Hit events only ~0.9 ms/frame (78 dispatches/frame).

| experiment (4 knights, paired A/B) | result |
|---|---|
| p.Chaos.Collision.MaxManifoldPoints 4 (vs -1) | +4.6% +/- 2.5 (changes contact detail slightly) |
| p.aabbtree.DynamicTreeBoundingBoxPadding 15 | +1.2% +/- 1.4 |
| p.aabbtree.DirtyElementMaxCellCapacity 256 | -3.0% +/- 3.5 |
| p.aabbtree.DirtyElementGridCellSize 200 | 0.0% +/- 2.5 |
| P.Chaos.SyncKinematicOnGameThread 0 (live and fresh fight) | no change (~700 updates/frame remain) |

## Option 2 (armor collision filtering) - tested 2026-12-03: no gain
Live fight dump (notes/dumps/cl2980-objdump-fight-*.txt): fighters are `Willie_BP_*`; body skeletal mesh
`CharacterMesh0` objtype 16; armor collision = `CM_Armor_*` StaticMeshComponents objtype 20 (QueryAndPhysics):
profile A (147) blocks 3,9-13,15,20,25,27; profile B (48) also blocks 0,5,14,16. Weapons objtype 14/28/5.
Body base meshes `CM_Basemesh_*` share objtype 20.

| test (4 knights, fresh fights) | manifolds/step | fps |
|---|---|---|
| baseline | 1530-1830 | 40.7 |
| armor ignores 20 | 1470-1760 | 41.2 |
| armor ignores 20+0 | 1540-1850 | 39.0 |
| armor ignores ALL channels (mid-fight) | 2110 -> 2320 | 41.9 -> 40.2 |
| weapons / sheath capsules ignore all | no drop | |
| CharacterMesh0 ignores all (bodies fall through floor: proves collresp reaches physics) | 1923 -> 1042 | |

Armor collision components do not take part in physics contacts (kinematic query shapes; hit traces use
query channels 3/25/27). Body ragdolls are ~45% of contacts; the rest is not armor/weapons/sheaths.
[ArmorCollision] stays Enabled=0. The armor cost on the game thread is the ~700 per-frame kinematic
component moves (scene-query tree updates), not collision.

## Option 1 (game-thread scene-query tree updates) - investigated 2026-12-03
- ~700 element updates/frame (4 knights) cost ~4.8 ms/frame on the GT. Path: component move -> body transform ->
  `0x1d07fe0` -> collection update `0x1cf3720` (calls UpdateElement on every tree of the collection) ->
  `0x1cf80a0` AABB-tree UpdateElement.
- Collections have 4 trees (= Chaos buckets Default/Dynamic/DefaultQueryOnly/DynamicQueryOnly); per fighter
  ~0.65-0.9 ms/frame is ONE tree (static-style), the dynamic tree ~0.08 ms, others ~0.003.
- The expensive update walks the tree from the root testing old bounds against nodes and scans each
  overlapping leaf (`0x1cf3350`) - static-tree behaviour; kinematic bodies are sorted into the Default
  (static) bucket although they move every frame.
- Each update is a distinct shape (bounds differ in 506/512 consecutive calls): no redundancy to coalesce.
- Construction-time CVars tested in fresh fights (tree ms/frame 4.4-5.2 = noise): DirtyElementGridCellSize
  250/0, DirtyElementMaxCellCapacity 256, AABBMaxChildrenInLeaf 32/64, AccelerationStructureCacheOverlappingLeaves 0.
- p.Chaos.AccelerationStructureSplitStaticDynamic=0 at runtime CRASHES the game (access violation). Never set it.
- Remaining lever: route kinematic particles to the Dynamic bucket (bucket-selection code is inlined /
  not yet located). Upper bound ~4 ms/frame (~+10% fps at 40 fps).

## Correction 2026-12-03: the ~4.8 ms are OVERLAP QUERIES, not tree updates
- `sqprobe` (hook on vtable slot `0x1d07fe0`, args this/bounds*/payload*) shows the 'payload' is a stack
  object with a vtable (5-6 distinct visitor types 0x7ff6199348xx) and the 'bounds' are query boxes (many ~2 units).
  Nearly all calls hit one scene-wide collection. `0x1cf3720` = collection overlap (runs the visitor over every
  tree, stops when it returns false); `0x1cf80a0` = AABB-tree overlap traversal.
- Most likely source: UPrimitiveComponent::UpdateOverlaps after each move of components with GenerateOverlapEvents
  (~700 armor/body pieces). Next: confirm the caller chain, then test GenerateOverlapEvents off on CM_Armor_*
  at runtime (reflection, as armorcol does), or throttle/defer UpdateOverlaps in code.

## Overlap events A/B 2026-12-03 (hands-off harness: bg_launch.py + bg_nav.py + overlap_ab.py)
In-fight alternating 10 s windows, 4 knights + player, Carnage, off-screen 1280x720 window, uncapped fps.
| components (match) | count | fps on -> off | overlap queries/frame on -> off |
|---|---|---|---|
| CM_Armor_ | 135 | 46.6->46.1, 50.4->48.7 | 451->354, 508->455 |
| all fighter components (willie) | 1515 | 45.5->52.2, 50.8->58.0 | 622->263, 651->460 |
| NODE_AddStaticMesh (visual armor) | 183 | noise | unchanged |
| DM Sphere* (~220 per fighter) | 1130 | noise | unchanged |
| CharacterMesh (body + head) | 10 | 44.1->50.9, 48.5->54.3 | 506->266, 433->388 |
| CharacterMesh_Head | 5 | noise | unchanged |
- The whole gain is the BODY skeletal mesh (CharacterMesh0 = ACharacter Mesh): per-body overlap queries in UpdateOverlaps.
- Willie_BP binds Mesh ComponentBegin/EndOverlap -> disabling it silences those game events (purpose unknown).
- Other overlap consumers: Constraint_Weapon_Stuck_BP box, AI_BP/Gesture_BP spheres, arena trigger volumes.
- Next: throttle the body mesh's UpdateOverlaps (every 2nd/3rd frame) instead of disabling, keeping events.
- Fight setup via GI_Settings_C: Free Mode Foes Amount (int), Free Mode Tier (byte, 6 used), Free Mode Carnage (bool).
  Main menu: Button_4 = Play Free Mode, Button_3 = Quit, Button = procedural dungeon. Jester FreeMode Button_1 = start, Button = close.
