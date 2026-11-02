#pragma once
// Old 3DS build only (T3D_O3DS). "Extended memory" mode (v0.8.0): notes/memory_modes_research.md.
//
// Luma's loader reads /luma/titles/000400000016A900/exheader.bin (needs
// "Enable game patching") in place of the title's own ExHeader_Info. This
// module writes that file from the RUNNING game's exheader (Luma's custom
// Loader command 0x102) with one nibble changed: Old 3DS system mode 3
// (80 MiB application region) or 4 (72 MiB). No game data is ever shipped;
// the file is made on the console and Disable() deletes it. After a change
// the player restarts Terraria; HOME then soft-reboots the console into the
// new memory layout (like Smash), and again when the game is closed.
//
// Everything here runs on the plugin thread (menu callback; game paused).
#include <3ds/types.h>
#include <string>

#ifdef T3D_O3DS
namespace t3d::o3ds::extmem
{
    constexpr int kModeOff = 0;
    constexpr int kMode80  = 3;     // Old 3DS system mode 3: 80 MiB application region
    constexpr int kMode72  = 4;     // mode 4: 72 MiB

    // Fetches and validates the running exheader, then writes exheader.bin
    // atomically (tmp file, read back, rename). mode: kMode80 or kMode72.
    // On false, `err` says why; no partial exheader.bin is ever left.
    bool Enable(int mode, std::string &err);
    // Removes exheader.bin (and a stray exheader.tmp). The folder stays.
    bool Disable(std::string &err);

    // -1 no file, else the system-mode nibble of byte 0x20E, -2 bad size / unreadable.
    int  FileMode();
    // osGetMemRegionSize(APPLICATION) in MiB: what this session really has.
    int  RunningAppMiB();
    // "on: 80 MB (running 80 MB)", "off (running 64 MB)", "on: 80 MB, restart Terraria to apply"
    std::string Status();
    // Boot-log line: APPMEMTYPE, APPMEMALLOC, app region size, file mode.
    std::string BootLine();
}
#endif
