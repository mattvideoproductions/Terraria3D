#pragma once
// Bigger item stacks (PC 1.4.5 style: every stackable item up to 9999).
// Evidence for every address and offset: notes/stack_size.md (v5.6.0).
//
// Where the cap lives: Item+0x2A is a signed 16-bit maxStack, set by
// Item::SetDefaults (0x3ADFDC) per item type (999 for most materials, 30 for
// potions, 100 for coins, ...). Every place that merges, picks up, splits,
// quick-stacks, buys or crafts compares against that field of the item it is
// handling; no hard-coded stack cap was found outside SetDefaults. So the
// whole feature is one hook: after the game's SetDefaults has run, a type
// whose maxStack is above 1 (and that is not a coin) gets max(maxStack, limit).
//
// Items that exist already keep the cap they were created with (it is a plain
// field of the 0x84-byte item and copies with it). Everything that is
// (re)created afterwards gets the new cap: that includes every item of a
// character and a world when they are loaded, so turning the option on or off
// is complete after the next character / world load. Saves hold the stack as
// 16 bits (player and chest data) or a varint (network), so 9999 fits.
//
// What a stock game (without the mod) does with a 9999 stack: it loads it
// unchanged (no clamp), nothing is lost, and the stack stays above that
// type's own cap until merged (see notes/stack_size.md, "Save compatibility").
#include <3ds/types.h>
#include <string>

namespace t3d::stacks
{
    // PatchProcess() (version check passed). False if the hook was refused;
    // the game is then untouched.
    bool    Install();
    bool    Installed();

    // Menu toggle (plugin thread), default ON. Off = new items get the game's
    // own caps again. Already existing items keep their cap until the
    // character / world is loaded again.
    void    SetEnabled(bool on);
    bool    Enabled();

    // Cap for stackable items, clamped to 99..16383 (default 9999; a sum of
    // two stacks must stay below 32768). Applies to items created afterwards.
    void    SetLimit(int limit);
    int     Limit();

    // Plugin thread, every frame: writes queued "stacks:" lines to the log.
    void    FlushLog();

    // Menu text, e.g. "on, cap 9999 (312 item types raised)".
    std::string Status();
}
