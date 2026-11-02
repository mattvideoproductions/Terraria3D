#pragma once
// World-map memory (v0.8.0). Notes: notes/worldmap_memory_research.md.
//
// The world map keeps one 128x128 RGBA5551 texture (32 KiB) per chunk of
// 256x256 tiles in the game's device heap (FCRAM only, 0x26ABF0), created on
// demand while the map page is shown and never freed during a session. On
// Old 3DS (1750x900 worlds: 28 chunks) that is 0.875 MiB of a device heap
// that has ~0.5 MiB left with the map built. A failed chunk create calls the
// game's fatal handler (svcBreak).
//
// 1. Release: while the map is closed (bottom page != 3 for 30 frames, no
//    chunk job in flight, a world drawing) and the device heap is below
//    2 MiB free (always on Old 3DS; New 3DS keeps its map unless short), release every chunk texture
//    through the game's own TexMgr::Release (0x206710) on the game thread,
//    zero the vector and mark all chunks dirty (0x472CA8), so the next map
//    open rebuilds them nearest-first, exactly like the first open after a
//    world load.
// 2. Guard: the chunk-build kick (0x473C84) is skipped while the device heap
//    is too low for one more chunk plus a reserve: the map stays partly
//    drawn instead of the game dying.
#include <3ds/types.h>
#include <string>

namespace t3d::mapmem
{
    // PatchProcess, after the version check.
    bool    Install();
    bool    Installed();

    // Game main thread, once per frame (stereo present OnPreTop).
    void    OnFrame();

    // Plugin thread.
    void    SetReleaseEnabled(bool on);
    void    FlushEvents();              // queued map lines -> SD log
    std::string Status();               // menu: "on (freed 28, 0.88M)"
}
