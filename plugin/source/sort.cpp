#include "sort.hpp"

#include <CTRPluginFramework.hpp>

#include <cstdarg>
#include <cstdio>
#include <cstring>
#include <string>

#include "inventory_tap.hpp"
#include "memory.hpp"
#include "perf.hpp"

// Inventory and chest sorting. notes/sorting.md has the evidence ([H] read from
// code, [M] inferred, [L] guess) for every address and offset below.
//
// Where it runs: on the game thread, at the very end of a DSInventoryItemGrid
// Update (inventory_tap's hook 0x254180 calls our observer after the original
// and after the tap handling). That is the same point where tap-to-move acts,
// so no item code of the game is running and no widget is mid-update. No hook
// is installed here.
//
// What the visible grid is, is decided by its data source (grid+0x2C), by the
// vtable pointer its constructor stores:
//   0x5D7F70  player inventory source (ctor 0x255880): count 0x3A = 58,
//             item(i) = localPlayer + 0x9D0 + i*0x84, slot group 0 for i<50,
//             5 (coin) for 50..53, 6 (ammo) for 54..57.
//   0x5D7310  chest source (ctor 0x2235A4, used by DSChestBottom): count 40,
//             item(i) = active chest + i*0x84, where the active chest is
//             s16 player+0x65C0: -3 safe (player+0x3E70), -2 piggy bank
//             (player+0x29C8), else chests[idx] (*0x7BC034, stride 0x14A8).
// Both are read through the source's own vtable (+8 count, +0xC item(i),
// +0x10 slot group), so the piggy bank and safe need no special case.
//
// Item layout (0x84 bytes, plain data: the game copies it with memcpy in
// 0x3C766C / 0x3C76F4): +0x28 s16 stack, +0x2A s16 maxStack, +0x2C s16
// createTile, +0x2E s16 createWall, +0x30 s16 damage, +0x3C/+0x3E/+0x40 u16
// head/body/leg slot (0xFF = none), +0x44 s16 netID, +0x48 s16 ammo class,
// +0x52 s16 type (0 = empty), +0x55 u8 prefix, +0x5D/+0x5E/+0x5F u8
// pick/axe/hammer, +0x75 bit 0x08 accessory, bit 0x20 consumable.
//
// Multiplayer: the chest message (0x20) must be sent per changed slot by us
// (0x188B7C, what every stock chest operation does). Player slots are
// diff-synced by the game itself every tick (Player::Update, loop at 0x40C544:
// 0x3C6F2C compares netID/stack/prefix of each of the 58 slots against the
// last sent copy and calls 0x18F6DC = message 5), when the byte at 0x6328F0
// (netMode) is not 0. We also call 0x18F6DC for each changed slot, which is
// redundant but exactly what the stock loop would do, so a sort is visible to
// the other players at once.

namespace t3d::sorting
{
    namespace
    {
        // ---- game addresses (v5.6.0) ----
        constexpr u32 kFnTurnToAir     = 0x0011EC7C; // Item::TurnToAir(Item*) clears a slot
        constexpr u32 kTurnToAirInsn   = 0xE92D4070; //   push {r4, r5, r6, lr}
        constexpr u32 kFnSendChestSlot = 0x00188B7C; // (chestIdx, slot, mode 0): lock, message 0x20, flush
        constexpr u32 kSendChestInsn   = 0xE92D40F8; //   push {r3, r4, r5, r6, r7, lr}
        constexpr u32 kFnSendPlayerSlot= 0x0018F6DC; // (playerIdx, slot): lock, message 5, flush
        constexpr u32 kSendPlayerInsn  = 0xE92D4038; //   push {r3, r4, r5, lr}
        constexpr u32 kFnInput         = 0x005A3BB4; // input singleton getter (as inventory_tap.cpp)
        constexpr u32 kFnTouch         = 0x001EDA0C; // (input) -> current touch or null
        // Grid: back to normal if in the move (A-carry) state (+0x48 == +0x44); the item never left its
        // slot. Stock callers: chest buttons 0x208CB4/0x208CC8, inventory left bar 0x224E5C.
        constexpr u32 kFnCancelMove    = 0x00252B54;
        constexpr u32 kCancelMoveInsn  = 0xE1C004D4; // ldrd r0, r1, [r0, #0x44]
        // v0.5.7 / v0.8.0: hold A + D-pad Down (Matt). L + Down flipped the tab (L = previous tab).
        constexpr u32 kDefaultChord    = static_cast<u32>(CTRPluginFramework::Key::A) |
                                         static_cast<u32>(CTRPluginFramework::Key::DPadDown);

        // Data sources (vtable pointer stored by the constructor, and the two
        // vtable words we call; checked in Install()).
        constexpr u32 kInvSourceVt     = 0x005D7F70;
        constexpr u32 kInvCountFn      = 0x00524E10; // vt+8:  mov r0, #0x3A
        constexpr u32 kInvItemFn       = 0x00255864; // vt+0xC: localPlayer + 0x9D0 + i*0x84
        constexpr u32 kChestSourceVt   = 0x005D7310;
        constexpr u32 kChestCountFn    = 0x00524AF8; // vt+8:  mov r0, #0x28
        constexpr u32 kChestItemFn     = 0x002234D4; // vt+0xC: chest from player+0x65C0
        constexpr u32 kVtCount         = 0x08;
        constexpr u32 kVtItem          = 0x0C;
        constexpr u32 kVtGroup         = 0x10;
        constexpr int kInvCount        = 58;
        constexpr int kChestCount      = 40;
        constexpr int kInvSortLo       = 10;         // 0..9 hotbar
        constexpr int kInvSortHi       = 50;         // 50..53 coins, 54..57 ammo
        constexpr u32 kItemSize        = 0x84;
        constexpr int kMaxSort         = 50;

        // Grid (DSInventoryItemGrid, notes/inventory.md)
        constexpr u32 kGridSource      = 0x2C;
        constexpr u32 kGridNormal      = 0x40;
        constexpr u32 kGridState       = 0x48;

        // Globals
        constexpr u32 kNetMode         = 0x006328F0; // u8, 0 = single player (Player::Update tests it at 0x40C528)
        constexpr u32 kPlayerArray     = 0x008B4080; // Player *[]
        constexpr u32 kMyPlayer        = 0x00633408; // s32 local player index
        constexpr u32 kUiGuard         = 0x00639888; // bit 0: UI object constructed
        constexpr u32 kUiPage          = 0x008D4AE8 + 0x22;
        constexpr u32 kUiPageTarget    = 0x008D4AE8 + 0x23;
        constexpr u8  kPageBuildView   = 0, kPagePause = 6, kPageMiniInv = 9;

        // Player
        constexpr u32 kPlayerSelected  = 0x2C2;      // s8 selected slot
        constexpr u32 kPlayerWho       = 0x3D5;      // u8 own index (0x3F4988, 0x40C4DC)
        constexpr u32 kPlayerChest     = 0x65C0;     // s16 active chest (-1 none, -2 piggy, -3 safe)

        // Item
        constexpr u32 kItStack         = 0x28;
        constexpr u32 kItMaxStack      = 0x2A;
        constexpr u32 kItCreateTile    = 0x2C;
        constexpr u32 kItCreateWall    = 0x2E;
        constexpr u32 kItDamage        = 0x30;
        constexpr u32 kItHeadSlot      = 0x3C;
        constexpr u32 kItBodySlot      = 0x3E;
        constexpr u32 kItLegSlot       = 0x40;
        constexpr u32 kItNetId         = 0x44;
        constexpr u32 kItAmmo          = 0x48;
        constexpr u32 kItType          = 0x52;
        constexpr u32 kItPrefix        = 0x55;
        constexpr u32 kItPick          = 0x5D;
        constexpr u32 kItAxe           = 0x5E;
        constexpr u32 kItHammer        = 0x5F;
        constexpr u32 kItFlags75       = 0x75;       // bit 0x08 accessory, 0x20 consumable
        constexpr u32 kItFlags76       = 0x76;       // bit 0x40 melee [M]
        constexpr u32 kItFlags77       = 0x77;       // bit 0x01 ranged [M]

        constexpr u64 kTicksPerSec     = 268111856ull;        // SYSCLOCK_ARM11
        constexpr u64 kSessionGapTicks = kTicksPerSec / 4;    // no grid update this long = a new page session
        constexpr u32 kMinStableUpdates= 10;                  // grid updates in a row before we act (about 1/6 s)
        constexpr u32 kHotkeyArmSecs   = 2;
        constexpr u32 kMenuArmSecs     = 30;

        using FnVoidPtr  = void (*)(void *);
        using FnSendChest= void (*)(int chest, int slot, int mode);
        using FnSendPlayer = void (*)(int player, int slot);
        using FnInput    = void *(*)();
        using FnTouch    = void *(*)(void *input);
        using FnCount    = int (*)(void *src);
        using FnItem     = void *(*)(void *src, int i);
        using FnGroup    = u32 (*)(void *src, int i);

        enum class Kind : u8 { None, Inventory, Chest };

        // ---- state ----
        volatile bool s_installed = false;
        volatile bool s_hotkeyOn = true;
        volatile u32  s_hotkeyKeys = 0;                  // 0 = default
        volatile u32  s_menuExpire = 0;                  // plugin thread arms (seconds on Now32 clock), 0 = none
        u32           s_hotExpire = 0;                   // game thread
        u64           s_lastGridTick = 0;
        u32           s_stable = 0;
        bool          s_prevChord = true;
        // A also picks up the slot under the cursor (stock A-carry). A carry that this A press
        // started is put back when the chord fires, so holding A + Down never moves an item.
        bool          s_prevA = false, s_prevCarry = false, s_carryAtAPress = true;
        // D-pad Down held, then A: the chord is seen before the game starts the A-carry, which lands
        // one or two updates later (Azahar, New 3DS). Watch this many grid updates after the chord.
        u32           s_putBackWindow = 0;
        constexpr u32 kPutBackUpdates = 15;
        const char   *s_lastBlock = nullptr;             // last refusal logged for the current request
        std::string   s_status = "not installed";        // plugin thread
        std::string   s_last;                            // plugin thread: last result line

        // ---- game-thread -> plugin-thread message ring ----
        constexpr u32 kMsgSlots = 8;
        constexpr u32 kMsgLen   = 140;
        struct Msg { char text[kMsgLen]; bool osd; };
        Msg           s_ring[kMsgSlots];
        volatile u32  s_head = 0, s_tail = 0, s_dropped = 0;

        __attribute__((format(printf, 2, 3))) void Post(bool osd, const char *fmt, ...)
        {
            const u32 head = s_head;
            if (head - s_tail >= kMsgSlots)
            {
                s_dropped = s_dropped + 1;
                return;
            }
            Msg &m = s_ring[head % kMsgSlots];
            va_list ap;
            va_start(ap, fmt);
            vsnprintf(m.text, kMsgLen, fmt, ap);
            va_end(ap);
            m.osd = osd;
            __sync_synchronize();
            s_head = head + 1;
        }

        void LogLine(const std::string &s)
        {
#ifdef T3D_O3DS
            perf::LogNow(s);        // events are written at once on the Old 3DS build
#else
            perf::Log(s);
#endif
        }

        u32 Now32() { return static_cast<u32>(svcGetSystemTick() / kTicksPerSec); }

        template <typename T>
        inline T Rd(const void *obj, u32 off) { return *reinterpret_cast<const T *>(static_cast<const u8 *>(obj) + off); }
        template <typename T>
        inline void Wr(void *obj, u32 off, T v) { *reinterpret_cast<T *>(static_cast<u8 *>(obj) + off) = v; }
        inline u32  Word(u32 addr) { return *reinterpret_cast<const volatile u32 *>(addr); }
        inline u8   Byte(u32 addr) { return *reinterpret_cast<const volatile u8 *>(addr); }

        void *LocalPlayer()
        {
            const s32 idx = *reinterpret_cast<const volatile s32 *>(kMyPlayer);
            if (idx < 0 || idx > 255)
                return nullptr;
            return reinterpret_cast<void *>(Word(kPlayerArray + 4 * static_cast<u32>(idx)));
        }

        // ---- item classification ----
        enum Cat : u8 { kWeapon, kTool, kArmor, kAccessory, kAmmo, kPlaceable, kConsumable, kMaterial, kMisc, kCatCount };

        u8 Category(const u8 *it, u8 &sub)
        {
            sub = 0;
            const bool tool = Rd<u8>(it, kItPick) || Rd<u8>(it, kItAxe) || Rd<u8>(it, kItHammer);
            if (tool)
            {
                sub = Rd<u8>(it, kItPick) ? 0 : Rd<u8>(it, kItAxe) ? 1 : 2;
                return kTool;
            }
            const s16 createTile = Rd<s16>(it, kItCreateTile), createWall = Rd<s16>(it, kItCreateWall);
            const bool placeable = createTile >= 0 || createWall >= 0;
            const s16 ammo = Rd<s16>(it, kItAmmo);
            if (Rd<s16>(it, kItDamage) > 0 && ammo <= 0 && !placeable)
            {
                sub = (Rd<u8>(it, kItFlags76) & 0x40) ? 0 : (Rd<u8>(it, kItFlags77) & 0x01) ? 1 : 2;   // melee, ranged, other [M]
                return kWeapon;
            }
            if (Rd<u16>(it, kItHeadSlot) != 0xFF) { sub = 0; return kArmor; }
            if (Rd<u16>(it, kItBodySlot) != 0xFF) { sub = 1; return kArmor; }
            if (Rd<u16>(it, kItLegSlot)  != 0xFF) { sub = 2; return kArmor; }
            const u8 flags = Rd<u8>(it, kItFlags75);
            if (flags & 0x08)
                return kAccessory;
            if (ammo > 0)
                return kAmmo;
            if (placeable)
            {
                sub = createTile >= 0 ? 0 : 1;      // blocks and furniture before walls
                return kPlaceable;
            }
            if (flags & 0x20)
                return kConsumable;
            if (Rd<s16>(it, kItMaxStack) > 1 || Rd<s16>(it, kItStack) > 1)
                return kMaterial;
            return kMisc;
        }

        struct Entry
        {
            s16  type, netId, stack, maxStack;
            u8   prefix, cat, sub;
            bool dead, sel;
            u8   orig;
        };
        alignas(4) u8 s_buf[kMaxSort][kItemSize];
        Entry         s_ent[kMaxSort];
        u8            s_order[kMaxSort];
        bool          s_changed[kMaxSort];

        bool Less(const Entry &a, const Entry &b)
        {
            if (a.cat != b.cat)       return a.cat < b.cat;
            if (a.sub != b.sub)       return a.sub < b.sub;
            if (a.type != b.type)     return a.type < b.type;
            if (a.prefix != b.prefix) return a.prefix < b.prefix;
            if (a.stack != b.stack)   return a.stack > b.stack;
            return a.orig < b.orig;
        }

        struct Result
        {
            int  items = 0, merged = 0, moved = 0;
            int  selFrom = -1, selTo = -1;     // absolute slot of the selected item before / after
            bool ok = false;
            const char *why = "";
        };

        // Sort the `count` slots of ptrs[]. `selRel` is the slot (relative to the
        // range) of the selected item, or -1. Only touches item memory at the
        // end, through memcpy and TurnToAir.
        void SortSlots(void *const *ptrs, int count, int selRel, Result &r)
        {
            int n = 0;
            for (int k = 0; k < count; ++k)
            {
                const u8 *it = static_cast<const u8 *>(ptrs[k]);
                if (Rd<s16>(it, kItType) == 0)
                    continue;
                std::memcpy(s_buf[n], it, kItemSize);
                Entry &e = s_ent[n];
                const u8 *c = s_buf[n];
                e.type = Rd<s16>(c, kItType);
                e.netId = Rd<s16>(c, kItNetId);
                e.stack = Rd<s16>(c, kItStack);
                e.maxStack = Rd<s16>(c, kItMaxStack);
                e.prefix = Rd<u8>(c, kItPrefix);
                e.cat = Category(c, e.sub);
                e.dead = false;
                e.sel = (k == selRel);
                e.orig = static_cast<u8>(k);
                ++n;
            }
            r.items = n;

            // 1. Merge partial stacks of the same item. Same rule as the game's
            // 0x3C76F4 (netID, type, prefix equal) but the room is the larger of
            // the two maxStack values read from the items, never a constant, and
            // a stack already over its limit is left alone.
            for (int i = 0; i < n; ++i)
            {
                Entry &a = s_ent[i];
                if (a.dead || a.maxStack <= 1 || a.stack <= 0)
                    continue;
                for (int j = i + 1; j < n; ++j)
                {
                    Entry &b = s_ent[j];
                    if (b.dead || b.type != a.type || b.netId != a.netId || b.prefix != a.prefix)
                        continue;
                    if (b.maxStack <= 1 || b.stack <= 0)
                        continue;
                    const int cap = a.maxStack > b.maxStack ? a.maxStack : b.maxStack;
                    const int room = cap - a.stack;
                    if (room <= 0)
                        break;
                    const int mv = b.stack < room ? b.stack : room;
                    a.stack = static_cast<s16>(a.stack + mv);
                    b.stack = static_cast<s16>(b.stack - mv);
                    a.maxStack = static_cast<s16>(cap);
                    Wr<s16>(s_buf[i], kItStack, a.stack);
                    Wr<s16>(s_buf[i], kItMaxStack, a.maxStack);
                    Wr<s16>(s_buf[j], kItStack, b.stack);
                    if (b.stack == 0)
                    {
                        b.dead = true;
                        a.sel = a.sel || b.sel;
                        ++r.merged;
                    }
                }
            }

            // 2. Order the survivors (insertion sort, n <= 50).
            int m = 0;
            for (int i = 0; i < n; ++i)
                if (!s_ent[i].dead)
                    s_order[m++] = static_cast<u8>(i);
            for (int i = 1; i < m; ++i)
            {
                const u8 v = s_order[i];
                int j = i - 1;
                while (j >= 0 && Less(s_ent[v], s_ent[s_order[j]]))
                {
                    s_order[j + 1] = s_order[j];
                    --j;
                }
                s_order[j + 1] = v;
            }

            // 3. Write back from the first slot, clear the tail.
            for (int k = 0; k < count; ++k)
            {
                u8 *dst = static_cast<u8 *>(ptrs[k]);
                s_changed[k] = false;
                if (k < m)
                {
                    const u8 *src = s_buf[s_order[k]];
                    if (std::memcmp(dst, src, kItemSize) != 0)
                    {
                        std::memcpy(dst, src, kItemSize);
                        s_changed[k] = true;
                    }
                    if (s_ent[s_order[k]].sel)
                        r.selTo = k;
                }
                else if (Rd<s16>(dst, kItType) != 0)
                {
                    reinterpret_cast<FnVoidPtr>(kFnTurnToAir)(dst);
                    s_changed[k] = true;
                }
                if (s_changed[k])
                    ++r.moved;
            }
            r.selFrom = selRel;
            r.ok = true;
        }

        bool TouchActive()
        {
            void *input = reinterpret_cast<FnInput>(kFnInput)();
            return input && reinterpret_cast<FnTouch>(kFnTouch)(input) != nullptr;
        }

        Kind Identify(void *grid, void *&src)
        {
            src = Rd<void *>(grid, kGridSource);
            if (!src)
                return Kind::None;
            const u32 vt = Rd<u32>(src, 0);
            return vt == kInvSourceVt ? Kind::Inventory : vt == kChestSourceVt ? Kind::Chest : Kind::None;
        }

        // Why a sort must wait, or null if it may run now.
        const char *Blocker(void *grid, Kind kind, void *player)
        {
            if ((Byte(kUiGuard) & 1) == 0)
                return "ui not ready";
            const u8 page = Byte(kUiPage);
            // The hotkey chord contains L, which the stock tab bar reads as "previous tab", so on the
            // very frame the chord is seen the page target may already differ. A grid that has been
            // updating stably for a while is not mid-open; only block a page that is still opening.
            if (page != Byte(kUiPageTarget) && s_stable < kMinStableUpdates)
                return "page changing";
            if (page == kPageBuildView || page == kPagePause || page == kPageMiniInv)
                return "not an inventory page";
            if (!player)
                return "no local player";
            if (Rd<void *>(grid, kGridState) != Rd<void *>(grid, kGridNormal))
                return "item in hand or being dragged";
            if (inventory_tap::CarryActive())
                return "item in hand (tap carry)";
            if (TouchActive())
                return "finger on the touch screen";
            if (s_stable < kMinStableUpdates)
                return "page just opened";
            if (kind == Kind::Chest && Rd<s16>(player, kPlayerChest) == -1)
                return "no chest open";
            return nullptr;
        }

        // Runs the sort of the grid's container. Game thread, safe point.
        void RunSort(void *grid, void *src, Kind kind, void *player, const char *via)
        {
            const bool inv = kind == Kind::Inventory;
            const u32 *vt = Rd<const u32 *>(src, 0);
            const int count = reinterpret_cast<FnCount>(vt[kVtCount / 4])(src);
            if (count != (inv ? kInvCount : kChestCount))
            {
                Post(false, "sort: %s refused: source reports %d slots", inv ? "inventory" : "chest", count);
                return;
            }
            const int lo = inv ? kInvSortLo : 0, hi = inv ? kInvSortHi : kChestCount;
            const int cnt = hi - lo;
            void *ptrs[kMaxSort];
            for (int i = lo; i < hi; ++i)
            {
                void *p = reinterpret_cast<FnItem>(vt[kVtItem / 4])(src, i);
                const u32 group = reinterpret_cast<FnGroup>(vt[kVtGroup / 4])(src, i);
                if (!p || group != 0)
                {
                    Post(false, "sort: %s refused: slot %d is not a plain item slot (group %u)",
                         inv ? "inventory" : "chest", i, static_cast<unsigned>(group));
                    return;
                }
                ptrs[i - lo] = p;
            }
            int selRel = -1;
            if (inv)
            {
                const int sel = Rd<s8>(player, kPlayerSelected);
                if (sel >= lo && sel < hi)
                    selRel = sel - lo;
            }

            Result r;
            SortSlots(ptrs, cnt, selRel, r);
            if (!r.ok)
                return;

            if (inv && selRel >= 0 && r.selTo >= 0 && r.selTo != selRel)
                Wr<s8>(player, kPlayerSelected, static_cast<s8>(lo + r.selTo));

            // Multiplayer sync (see the header comment).
            int sent = 0;
            if (r.moved > 0 && Byte(kNetMode) != 0)
            {
                if (inv)
                {
                    const int who = Rd<u8>(player, kPlayerWho);
                    for (int k = 0; k < cnt; ++k)
                        if (s_changed[k])
                        {
                            reinterpret_cast<FnSendPlayer>(kFnSendPlayerSlot)(who, lo + k);
                            ++sent;
                        }
                }
                else
                {
                    const int chest = Rd<s16>(player, kPlayerChest);
                    if (chest >= 0)     // -2 piggy bank and -3 safe are local only (0x188B7C skips them too)
                        for (int k = 0; k < cnt; ++k)
                            if (s_changed[k])
                            {
                                reinterpret_cast<FnSendChest>(kFnSendChestSlot)(chest, k, 0);
                                ++sent;
                            }
                }
            }

            const char *name = inv ? "inventory" : (Rd<s16>(player, kPlayerChest) == -2 ? "piggy bank"
                                                    : Rd<s16>(player, kPlayerChest) == -3 ? "safe" : "chest");
            if (r.moved == 0)
            {
                Post(true, "sort: %s already sorted (%d items, %d stacks merged) via %s", name, r.items, r.merged, via);
            }
            else
            {
                char net[32] = "";
                if (sent)
                    snprintf(net, sizeof(net), ", %d net msgs", sent);
                Post(true, "sort: %s %d slots moved, %d stacks merged (%d items%s) via %s", name, r.moved, r.merged,
                     r.items, net, via);
            }
            (void)grid;
        }

        // ---- the observer (game thread, end of every grid Update) ----
        void OnGridUpdate(void *grid)
        {
            const u64 now = svcGetSystemTick();
            const bool newSession = now - s_lastGridTick > kSessionGapTicks;
            s_lastGridTick = now;
            if (newSession)
            {
                s_stable = 0;
                s_lastBlock = nullptr;
                s_prevChord = true;       // a chord held while the page opens is not a press
                s_prevA = true;
                s_prevCarry = false;
                s_carryAtAPress = true;
            }
            else if (s_stable < 0xFFFFFFF0u)
                ++s_stable;

            const u32 t = Now32();
            if (s_hotkeyOn)
            {
                const u32 keys = s_hotkeyKeys;
                const u32 chord = keys ? keys : kDefaultChord;
                const bool down = CTRPluginFramework::Controller::IsKeysDown(chord);
                const bool aNow = CTRPluginFramework::Controller::IsKeyDown(CTRPluginFramework::Key::A);
                const bool carry = Rd<void *>(grid, kGridState) != Rd<void *>(grid, kGridNormal)
                                && !inventory_tap::CarryActive();
                if (aNow && !s_prevA)
                    s_carryAtAPress = s_prevCarry;
                const bool aChord = (chord & static_cast<u32>(CTRPluginFramework::Key::A)) != 0;
                if (down && !s_prevChord && aChord)
                    s_putBackWindow = kPutBackUpdates;
                if (s_putBackWindow)
                {
                    --s_putBackWindow;
                    if (carry && !s_carryAtAPress)
                    {
                        reinterpret_cast<FnVoidPtr>(kFnCancelMove)(grid);
                        Post(false, "sort: put back the item A picked up");
                        s_putBackWindow = 0;
                    }
                }
                if (down && !s_prevChord)
                {
                    s_hotExpire = t + kHotkeyArmSecs;
                    s_lastBlock = nullptr;
                }
                s_prevChord = down;
                s_prevA = aNow;
                s_prevCarry = Rd<void *>(grid, kGridState) != Rd<void *>(grid, kGridNormal)
                           && !inventory_tap::CarryActive();
            }

            const u32 menuExpire = s_menuExpire;
            if (s_hotExpire && t > s_hotExpire)
            {
                Post(false, "sort: hotkey request expired (%s)", s_lastBlock ? s_lastBlock : "no container on screen");
                s_hotExpire = 0;
                s_lastBlock = nullptr;
            }
            if (menuExpire && t > menuExpire)
            {
                s_menuExpire = 0;
                Post(false, "sort: menu request expired (%s)", s_lastBlock ? s_lastBlock : "no container on screen");
                s_lastBlock = nullptr;
            }
            const bool viaHot = s_hotExpire != 0;
            const bool viaMenu = s_menuExpire != 0;
            if (!viaHot && !viaMenu)
                return;

            void *src = nullptr;
            const Kind kind = Identify(grid, src);
            if (kind == Kind::None)
                return;                   // some other grid (shop ...): wait, another grid may be the visible one
            void *player = LocalPlayer();
            const char *why = Blocker(grid, kind, player);
            if (why)
            {
                if (why != s_lastBlock)
                {
                    s_lastBlock = why;
                    Post(false, "sort: waiting (%s)", why);
                }
                return;
            }
            RunSort(grid, src, kind, player, viaHot ? "hotkey" : "menu");
            s_hotExpire = 0;
            s_menuExpire = 0;
            s_lastBlock = nullptr;
        }
    }

    bool Install()
    {
        if (!mem::PatchingAllowed())
        {
            s_status = "unavailable (version check failed)";
            return false;
        }
        struct Check { u32 addr, expect; };
        const Check checks[] = {
            { kFnTurnToAir,      kTurnToAirInsn },
            { kFnSendChestSlot,  kSendChestInsn },
            { kFnSendPlayerSlot, kSendPlayerInsn },
            { kFnCancelMove,     kCancelMoveInsn },
            { kInvSourceVt + kVtCount,   kInvCountFn },
            { kInvSourceVt + kVtItem,    kInvItemFn },
            { kChestSourceVt + kVtCount, kChestCountFn },
            { kChestSourceVt + kVtItem,  kChestItemFn },
        };
        for (const Check &c : checks)
        {
            u32 w = 0;
            if (!mem::Read32(c.addr, w) || w != c.expect)
            {
                s_status = "unavailable (game code differs)";
                char buf[64];
                snprintf(buf, sizeof(buf), "sort: not installed, word at %08lX is %08lX", static_cast<unsigned long>(c.addr),
                         static_cast<unsigned long>(w));
                LogLine(buf);
                return false;
            }
        }
        if (!inventory_tap::Installed())
        {
            s_status = "unavailable (inventory hooks missing)";
            LogLine("sort: not installed, inventory_tap hooks missing");
            return false;
        }
        inventory_tap::SetGridObserver(OnGridUpdate);
        inventory_tap::SetPollCallback(FlushLog);
        s_installed = true;
        s_status = "ready";
        LogLine("sort: installed (observer on the inventory grid update, no hook of its own)");
        return true;
    }

    void RequestSort()
    {
        if (!s_installed)
        {
            CTRPluginFramework::OSD::Notify("Sort is unavailable (see the log)");
            return;
        }
        s_menuExpire = Now32() + kMenuArmSecs;
        CTRPluginFramework::OSD::Notify("Sort armed: close this menu, then open your inventory or a chest");
        LogLine("sort: armed from the menu (30 s)");
    }

    void SetHotkeyEnabled(bool on) { s_hotkeyOn = on; }
    void SetHotkeyKeys(u32 keys)   { s_hotkeyKeys = keys; }

    u32 HotkeyKeys()
    {
        const u32 k = s_hotkeyKeys;
        return k ? k : kDefaultChord;
    }

    std::string Status()
    {
        if (!s_installed)
            return s_status;
        std::string s = "ready";
        if (s_hotkeyOn)
        {
            const u32 k = HotkeyKeys();
            if (k == kDefaultChord)
                s += " (A + D-pad Down)";
            else
                s += " (custom hotkey)";
        }
        else
            s += " (hotkey off)";
        if (!s_last.empty())
            s += ", last: " + s_last;
        return s;
    }

    void FlushLog()
    {
        while (s_tail != s_head)
        {
            __sync_synchronize();
            const u32 tail = s_tail;
            const Msg &m = s_ring[tail % kMsgSlots];
            const std::string line = m.text;
            const bool osd = m.osd;
            __sync_synchronize();
            s_tail = tail + 1;
            LogLine(line);
            if (osd)
            {
                // "sort: inventory 23 slots moved, ..." -> "Inventory sorted" + detail for the status line
                const size_t colon = line.find(": ");
                s_last = colon == std::string::npos ? line : line.substr(colon + 2);
                const size_t via = s_last.rfind(" via ");
                if (via != std::string::npos)
                    s_last.resize(via);
                const size_t sp = s_last.find(' ');
                std::string what = sp == std::string::npos ? s_last : s_last.substr(0, sp);
                if (s_last.compare(0, 10, "piggy bank") == 0)
                    what = "Piggy bank";
                else if (!what.empty())
                    what[0] = static_cast<char>(what[0] & ~0x20);
                CTRPluginFramework::OSD::Notify(what + (s_last.find("already sorted") != std::string::npos ? " already sorted"
                                                                                                           : " sorted"));
            }
        }
        if (s_dropped)
        {
            LogLine("sort: " + std::to_string(s_dropped) + " log lines dropped (queue full)");
            s_dropped = 0;
        }
    }
}
