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

## Tooling facts
- `t.MaxFPS` is set by the game at Console priority (frame-rate option); HSPhysOpt falls back to it.
- `TaskGraph.NumForegroundWorkers` CVar is ignored; `-foregroundworkers=N` works (ExtraCommandLine).
- Solver constructor `0x1e8d250` copies `p.AsyncPhysicsBlockMode` into solver field +0x258.
