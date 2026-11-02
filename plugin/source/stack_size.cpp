// Bigger item stacks: raise Item+0x2A (maxStack) after Item::SetDefaults.
// See stack_size.hpp and notes/stack_size.md. Evidence tags: [H] read from the
// disassembly, [M] inferred from it, [L] guess.
#include "stack_size.hpp"
#include "hooks.hpp"
#include "memory.hpp"
#include "perf.hpp"
#include <CTRPluginFramework.hpp>

namespace t3d::stacks
{
    namespace
    {
        // ---- game addresses (v5.6.0, code.bin flat at 0x100000) ----
        // Item::SetDefaults(Item *item, int type, int stack, int flag)    [H]
        //   0x3ADFDC push {r0-r11, lr}; the four arguments are spilled with the
        //   push, nothing is passed on the stack. Returns nothing (callers
        //   never read r0). One entry point: 2870 direct calls, one tail call
        //   (0x3C6808, the netDefaults wrapper 0x3C5C20 with type >= 0).
        //   Default (0x3AE138/0x3AE13C): stack = maxStack = the stack argument
        //   (r7 = r2), then the per-type code overrides maxStack for stackable
        //   types: ~245 stores of the literal 999 (r2/r3 preloaded from
        //   0x3AE310), the rest immediates (30, 99, 100, 25, 50, 75, 14, 7, 5,
        //   4, 3, 2, ...). Item layout: +0x28 s16 stack, +0x2A s16 maxStack,
        //   +0x52 s16 type, +0x84 total.
        constexpr u32 kFnSetDefaults    = 0x003ADFDC;
        constexpr u32 kSetDefaultsInsn  = 0xE92D4FFF; //   push {r0, r1, r2, r3, r4, r5, r6, r7, r8, sb, sl, fp, lr}

        constexpr u32 kItemMaxStack     = 0x2A;       // s16, signed reads (ldrsh) in the merge / pickup code [H]

        // Coins (types 71..74): their cases store maxStack 100 (0x3B164C,
        // 0x3B1694, 0x3B16E8, 0x3B1744 strh r1/r0, [r4, #0x2A]) and the coin
        // slots / shop change-making carry at exactly 100 (0x231494: loops of
        // x100 over the four coin types, SetDefaults(coin, 100, 0) [H]). They
        // keep their stock cap.
        constexpr s32 kCoinFirst = 71, kCoinLast = 74;

        struct Expect { u32 addr; u32 word; const char *what; };
        constexpr Expect kExpect[] = {
            { 0x003ADFDC, 0xE92D4FFF, "SetDefaults entry: push {r0-r3,r4-fp,lr}" },
            { 0x003AE138, 0xE1C472B8, "default stack: strh r7, [r4, #0x28] (r7 = argument 3)" },
            { 0x003AE13C, 0xE1C472BA, "default maxStack: strh r7, [r4, #0x2A]" },
            { 0x003AE31C, 0x003C5A24, "type switch table [0] -> stack = 0 exit" },
            { 0x003AE438, 0x003B1630, "type switch table [71] copper coin case" },
            { 0x003AE43C, 0x003B1678, "type switch table [72] silver coin case" },
            { 0x003AE440, 0x003B16C8, "type switch table [73] gold coin case" },
            { 0x003AE444, 0x003B1728, "type switch table [74] platinum coin case" },
            { 0x003B164C, 0xE1C412BA, "copper coin: strh r1 (100), [r4, #0x2A]" },
            { 0x003B1694, 0xE1C412BA, "silver coin: strh r1 (100), [r4, #0x2A]" },
            { 0x003B16E8, 0xE1C402BA, "gold coin: strh r0 (100), [r4, #0x2A]" },
            { 0x003B1744, 0xE1C412BA, "platinum coin: strh r1 (100), [r4, #0x2A]" },
            { 0x003C76F4, 0xE92D4070, "item merge (src, dst): push {r4-r6,lr}" },
            { 0x003C7748, 0xE1D302FA, "item merge: ldrsh r0, [r3 = dst, #0x2A] (maxStack)" },
            { 0x003C9764, 0xE1D512F8, "NewItem: ldrsh r1, [r5, #0x28] (stack)" },
            { 0x003C9768, 0xE1D502FA, "NewItem: ldrsh r0, [r5, #0x2A]; stack = min(stack, maxStack)" },
        };

        // ---- state ----
        // Plugin thread writes s_enabled / s_limit; the game threads read them.
        volatile bool s_enabled   = true;
        volatile s32  s_limit     = 9999;
        bool          s_installed = false;
        hook::FunctionHook s_hook;

        // Per item type: what the game's own SetDefaults says about it.
        // 0 = unknown, 1 = stackable (natural maxStack > 1), 2 = single.
        constexpr u32 kCacheTypes = 8192;       // the game has item types up to 5076 (cheat "heads" loops 5078)
        constexpr u8  kUnknown = 0, kStackable = 1, kSingle = 2;
        u8            s_class[kCacheTypes];

        volatile u32  s_calls = 0, s_raised = 0, s_probes = 0, s_types = 0;

        // Game thread -> plugin thread log queue (no SD access in the hook).
        struct Event { s32 type; s32 oldMax; s32 newMax; u32 probe; };
        constexpr u32 kEvCount = 32;
        constexpr u32 kEvMaxLogged = 24;      // first raises are logged, then the counters in Status()
        Event         s_ev[kEvCount];
        u32           s_evHead = 0, s_evTail = 0, s_evLogged = 0;

        void Push(s32 type, s32 oldMax, s32 newMax, u32 probe)
        {
            const u32 head = s_evHead;
            if (head - __atomic_load_n(&s_evTail, __ATOMIC_ACQUIRE) >= kEvCount)
                return;
            s_ev[head % kEvCount] = Event{ type, oldMax, newMax, probe };
            __atomic_store_n(&s_evHead, head + 1, __ATOMIC_RELEASE);
        }

        void LogLine(const std::string &line)
        {
#ifdef T3D_O3DS
            perf::LogNow(line);
#else
            perf::Log(line);
#endif
        }

        inline s16 MaxStack(u32 item)
        {
            return *reinterpret_cast<volatile s16 *>(item + kItemMaxStack);
        }

        // Item::SetDefaults(item, type, stack, flag), hooked (game threads).
        //
        // The game sets maxStack = the stack argument unless the type's own
        // case overrides it, so "maxStack > 1" alone is not proof that a type
        // is stackable (the recipe tables call SetDefaults(item, type, count)
        // for every ingredient). The natural cap is therefore read where it
        // is unambiguous:
        //   stack argument <= 1, or maxStack != stack argument -> the value is
        //   the type's own (an override, or the default 1);
        //   maxStack == stack argument > 1 -> ambiguous: ask the game again
        //   with stack 1 (same item, same type; SetDefaults is re-run on live
        //   items by the game itself), then run the real call once more.
        // The answer is cached per type, so a probe happens once per type.
        u32 Hooked_SetDefaults(u32 item, s32 type, s32 stack, u32 flag)
        {
            CTRPluginFramework::HookContext &ctx = CTRPluginFramework::HookContext::GetCurrent();
            u32 ret = ctx.OriginalFunction<u32>(item, type, stack, flag);
            if (!s_enabled || !item || type <= 0 || (type >= kCoinFirst && type <= kCoinLast))
                return ret;
            s_calls = s_calls + 1;

            u8 cls = type < static_cast<s32>(kCacheTypes) ? s_class[type] : kUnknown;
            u32 probed = 0;
            if (cls == kUnknown)
            {
                const s16 ms = MaxStack(item);
                const s16 st = static_cast<s16>(stack);
                if (st <= 1 || ms != st)
                {
                    cls = ms > 1 ? kStackable : kSingle;
                }
                else
                {
                    ctx.OriginalFunction<u32>(item, type, 1, flag);
                    const s16 nat = MaxStack(item);
                    ret = ctx.OriginalFunction<u32>(item, type, stack, flag);
                    cls = nat > 1 ? kStackable : kSingle;
                    probed = 1;
                    s_probes = s_probes + 1;
                }
                if (type < static_cast<s32>(kCacheTypes))
                {
                    s_class[type] = cls;
                    if (cls == kStackable)
                        s_types = s_types + 1;
                }
            }

            if (cls == kStackable)
            {
                const s32 limit = s_limit;
                const s16 cur = MaxStack(item);
                if (cur > 1 && cur < limit)
                {
                    *reinterpret_cast<volatile s16 *>(item + kItemMaxStack) = static_cast<s16>(limit);
                    s_raised = s_raised + 1;
                    if (probed || s_evHead < kEvMaxLogged)
                        Push(type, cur, limit, probed);
                }
            }
            return ret;
        }
    }

    bool Install()
    {
        if (s_installed)
            return true;
        // Everything this feature relies on is checked before the first
        // write: the entry point, the default and override stores, the merge
        // and NewItem reads of maxStack, and the four coin cases.
        for (const Expect &e : kExpect)
        {
            u32 cur = 0;
            if (!mem::Read32(e.addr, cur) || cur != e.word)
            {
                LogLine(std::string("stacks: install refused, 0x") + CTRPluginFramework::Utils::Format("%06lX", e.addr) +
                        " (" + e.what + ") is 0x" + CTRPluginFramework::Utils::Format("%08lX", cur) + ", expected 0x" +
                        CTRPluginFramework::Utils::Format("%08lX", e.word));
                return false;
            }
        }
        const hook::Result r = s_hook.Install(kFnSetDefaults, reinterpret_cast<void *>(Hooked_SetDefaults),
                                              kSetDefaultsInsn);
        if (r != hook::Result::Ok)
        {
            LogLine(std::string("stacks: SetDefaults hook failed: ") + hook::ResultString(r));
            return false;
        }
        s_installed = true;
        LogLine("stacks: SetDefaults 0x3ADFDC hooked, stackable items raised to " + std::to_string(s_limit) +
                " (coins excluded)");
        return true;
    }

    bool Installed() { return s_installed; }

    void SetEnabled(bool on)
    {
        if (s_enabled != on)
            LogLine(std::string("stacks: ") + (on ? "on" : "off"));
        s_enabled = on;
    }

    bool Enabled() { return s_enabled; }

    void SetLimit(int limit)
    {
        if (limit < 99)
            limit = 99;
        if (limit > 16383)
            limit = 16383;
        if (s_limit != limit)
            LogLine("stacks: cap " + std::to_string(limit));
        s_limit = limit;
    }

    int Limit() { return s_limit; }

    void FlushLog()
    {
        for (;;)
        {
            const u32 tail = s_evTail;
            if (tail == __atomic_load_n(&s_evHead, __ATOMIC_ACQUIRE))
                break;
            const Event e = s_ev[tail % kEvCount];
            __atomic_store_n(&s_evTail, tail + 1, __ATOMIC_RELEASE);
            if (s_evLogged >= kEvMaxLogged && !e.probe)
                continue;
            s_evLogged++;
            LogLine("stacks: type " + std::to_string(e.type) + " maxStack " + std::to_string(e.oldMax) + " -> " +
                    std::to_string(e.newMax) + (e.probe ? " (probed: stack argument equalled the cap)" : ""));
        }
    }

    std::string Status()
    {
        if (!s_installed)
            return "unavailable";
        if (!s_enabled)
            return "off (game caps)";
        return "on, cap " + std::to_string(s_limit) + " (" + std::to_string(s_types) + " item types raised)";
    }
}
