#pragma once

#include <stdint.h>

// Game-thread scene-query update cache ("fat bounds"): skips per-frame acceleration-structure updates of
// moving bodies while their new bounds stay inside the inflated bounds stored at the last real update.
// Queries test the real shapes after the tree's bounds test, so inflated stored bounds keep results exact.
bool SqCache_Install();
// Logs the next 'count' update calls (owner, bounds, payload bytes) to identify a stable element key.
void SqCache_Probe(int count);
