#pragma once

#include <windows.h>
#include <string>

// `objdump [substring]`: writes one line per PrimitiveComponent (owner, class, collision object type,
// enabled mode, response per channel) to HSPhysOpt_objdump.txt and logs a summary. Runs on the game thread.
void ObjDump_Run(HMODULE self, const std::wstring& substring);

// `collresp <substring> <channel> <response>`: SetCollisionResponseToChannel on every non-template
// component matching the substring (same matching as objdump). response: 0 ignore, 1 overlap, 2 block.
void CollResp_Run(const std::wstring& substring, int channel, int response);
