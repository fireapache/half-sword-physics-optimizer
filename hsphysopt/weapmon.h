#pragma once

#include <windows.h>
#include <string>

// Weapon monitor (diagnostics for weapon physics glitches): after every engine tick, samples each live
// ModularWeaponBP_C actor (location, rotation, velocity, physics/held flags) and each Willie_BP_C fighter
// (location) into HSPhysOpt_weapons.csv. Game thread only; started and stopped by command:
//   weapmon start [label]   truncate the csv and start sampling
//   weapmon stop            stop and close the csv
void WeapMon_Command(HMODULE self, const std::wstring& action, const std::wstring& label);
