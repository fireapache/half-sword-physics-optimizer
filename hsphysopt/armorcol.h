#pragma once

#include "config.h"

#include <string>

// Sets matching PrimitiveComponents to ignore the configured collision channels, once per component.
// Worker thread: Configure at start and on every ini reload, Tick from the loop (it posts a game-thread
// job every 500 ms while enabled).
void ArmorCol_Configure(const ArmorConfig& config);
void ArmorCol_Tick(double nowMs);

// `armorcol apply|off|on|status`. apply runs one full pass now (even if disabled in the ini);
// off stops further changes without reverting (until the ini is saved again); on re-enables.
void ArmorCol_Command(const std::wstring& args);
