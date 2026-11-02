#pragma once
// Inventory and chest sorting (PC 1.3 "Sort", which the 3DS port lacks).
// Findings, addresses and the test plan: notes/sorting.md (v5.6.0).
//
// What it does, on the game thread at the end of a DSInventoryItemGrid Update
// (through inventory_tap's grid observer, no hook of its own):
//   - the visible grid is the player inventory (58-slot source): slots 10..49
//     are merged and sorted. Hotbar 0..9, coins/ammo 50..57, armor, trash and
//     the selected-item rule are untouched;
//   - the visible grid is the open chest / piggy bank / safe (40-slot chest
//     source): all 40 slots are merged and sorted;
//   - anything else (shop, crafting, no grid on screen): nothing happens.
// Merge first (same type + netID + prefix, up to the item's own maxStack),
// then by category (weapons, tools, armor, accessories, ammo, placeables,
// consumables, materials, misc), item type, prefix, stack descending.
// Refused while an item is in hand (tap carry, A-button carry, touch drag), a
// finger is on the touch screen, the page is changing, or the grid has been on
// screen for less than ~10 frames. Multiplayer: chest slots are sent with the
// game's own message 0x20 sender, player slots with its message 5 sender.
#include <3ds/types.h>
#include <string>

namespace t3d::sorting
{
    // PatchProcess(), AFTER inventory_tap::Install() (it needs that module's
    // grid-update hook). Verifies every game function it calls; installs no
    // hook of its own. Returns false (and Status() says why) if it cannot run.
    bool    Install();

    // Plugin thread (menu action). Arms one sort for the next safe grid update
    // within 30 s: close the CTRPF menu, then open the inventory or a chest.
    void    RequestSort();

    // Plugin thread. Turns the pad chord (default A + D-pad Down, either order) on or off.
    // The chord is only looked at while an inventory/chest grid is updating.
    void    SetHotkeyEnabled(bool on);

    // Optional (plugin thread): change the chord, e.g. from a CTRPF Hotkey
    // (`Hotkey::GetKeys()`, same Key bits). 0 restores the default.
    void    SetHotkeyKeys(u32 keys);
    u32     HotkeyKeys();

    // Plugin thread. One line for the menu entry name / status box, e.g.
    // "ready (A + D-pad Down), last: inventory 23 slots moved, 4 stacks merged".
    std::string Status();

    // Plugin thread: writes the queued "sort:" log lines and OSD notes. Called
    // by inventory_tap::FlushLog() already (PollMenu), calling it again is safe.
    void    FlushLog();
}
