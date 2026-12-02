# Benchmark scene (Half Sword EA 0.7.0.1)

Path: Main menu -> Play Free Mode -> (tavern) hover/click the jester ("Fight") -> fight setup:
- Foes slider: 5 Foes (4 knights fighting each other + 1 extra, player is lightly armored; drag the diamond, arrow clicks do not register via SendInput)
- Tier slider: far right = Knight
- Carnage: checked (foes fight each other, sustained load while the player stays back)
- Start: "Random Battle" button
Player backs off (hold S) to the fence; the 4 knights fight each other for 30 s+.

The end-of-fight menu ("Next Fight / Battle Setup / To Tavern") and the pause menu pause the game.

## Temporary user-setting changes to RESTORE when done
- Options -> Game -> "Damage to Player": moved from middle to minimum (2026-12-02) for longer runs.
- GameUserSettings FrameRateLimit=30 is the user's own cap (t.MaxFPS=30); benchmarks lift it at runtime
  via HSPhysOpt `set t.MaxFPS 0`, never by editing the user's ini.

## Measurement rules
- Frame cap during benchmarks: `set t.MaxFPS 120` via HSPhysOpt.cmd (runtime only).
- Exit the fight (Esc -> Quit / To Tavern) after each test window.
- User observation: lots of waiting in physics, mostly single-threaded game; CPU% never reaches 100%, so judge by frame time + game-thread stacks, not CPU load.
