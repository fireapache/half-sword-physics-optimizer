#pragma once

// Teleport sync: keeps p.AsyncPhysicsBlockMode=2 (the game thread does not wait for physics) from breaking
// Blueprint code that repositions a simulating body every frame (Half Sword does this to polearms).
//
// The engine ignores physics results that are older than the game thread's last write to a body's transform.
// Stock stepping waits for physics each frame, so a write is consumed at once. With steps left in flight, a
// body that is rewritten every frame never receives a result newer than its last write: its pose stops
// following the simulation (weapon frozen in the air) while the simulation keeps being reset to the stale
// pose and builds up velocity (weapon flies away when the writes stop).
//
// Fix: every Blueprint transform write on a simulating body switches the block mode global to 0 (wait, the
// stock behaviour) for that frame and the next one; afterwards the configured mode comes back.
//
// blockModeGlobal: the int behind p.AsyncPhysicsBlockMode that the dispatch code reads (nullptr = feature off).
// Call once; the hooks are installed later on the game thread, when the engine's reflection data exists.
void TeleSync_Setup(int* blockModeGlobal, bool enabled);
// Command `telesync on|off`: runtime switch for A/B tests (any thread; takes effect on the next frame).
void TeleSync_Enable(bool enabled);
