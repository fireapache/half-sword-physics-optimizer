#pragma once

#include <windows.h>

// Signature-based code patches applied by the worker at startup (before gameplay). Each patch scans the
// host exe's .text for a unique byte pattern, verifies it, and rewrites a few bytes. Unknown/changed
// game builds simply skip a patch (logged), they never patch blindly.
//
// async_inflight_cap: FPhysicsSolverBase::AdvanceAndDispatch_External, AsyncPhysicsBlockMode==2 path,
//   clamps new physics steps to (3 - in-flight) and DISCARDS the rest of the accumulated time
//   (simulation falls behind real time -> slow motion). The patch raises the 3 to `inFlightSteps`.
void Patches_Apply(HMODULE self, int inFlightSteps);
// The int behind p.AsyncPhysicsBlockMode that the patched dispatch code reads; nullptr unless the patch applied.
int* Patches_BlockModeGlobal();
