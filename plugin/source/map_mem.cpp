// World-map memory: release the chunk textures while the map is closed, and
// refuse chunk builds the device heap cannot pay for. See map_mem.hpp and
// notes/worldmap_memory_research.md (sections 2, 3 and 7).
#include "map_mem.hpp"
#include "hooks.hpp"
#include "perf.hpp"
#include "stereo_layers.hpp"
#ifdef T3D_O3DS
#include "o3ds.hpp"
#else
#include "n3ds_memory.hpp"
#endif
#include <CTRPluginFramework.hpp>

using namespace CTRPluginFramework;

namespace t3d::mapmem
{
    namespace
    {
        // Map object *(0x8D83A0) (= Main 0x8D75E4 + 0xDBC, main heap):
        // +0x18 chunk count, +0x1C/+0x20 vector<Texture*> begin/end,
        // +0x28 builder idle (1 = no job in flight), +0x60/+0x64 dirty list.
        constexpr u32 kMapPtr        = 0x008D83A0;
        constexpr u32 kMapCount      = 0x18, kMapVecBegin = 0x1C, kMapVecEnd = 0x20;
        constexpr u32 kMapIdle       = 0x28, kMapDirtyBegin = 0x60, kMapDirtyEnd = 0x64;
        constexpr u32 kTexMgr        = 0x008D4EF8;
        constexpr u32 kFnTexRelease  = 0x00206710;      // TexMgr::Release(mgr, tex)
        constexpr u32 kFnMarkDirty   = 0x00472CA8;      // all chunks dirty
        constexpr u32 kFnKick        = 0x00473C84;      // start a chunk job (map update 0x474A5C)
        constexpr u32 kKickInsn      = 0xE92D41F0;      // push {r4-r8, lr}
        constexpr u32 kReleaseInsn   = 0xE92D4030;      // push {r4, r5, lr}
        constexpr u32 kMarkDirtyInsn = 0xE92D4038;      // push {r3, r4, r5, lr}
        // Bottom-screen UI 0x8D4AE8 (guard 0x639888): +0x22 page; 3 = world map.
        constexpr u32 kUiGuard       = 0x00639888;
        constexpr u32 kUiPage        = 0x008D4AE8 + 0x22;
        constexpr u8  kPageMap       = 3;

        // The GPU may read a texture up to ~2 frames after its last draw;
        // 30 also covers the page slide.
        constexpr u32 kClosedFrames  = 30;
        constexpr u32 kWorldGrace    = 10;              // frames since the last world draw
        // One chunk: 32 KiB + ExpHeap header + 0x80 alignment. Keep a
        // reserve for everything else the game allocates there in play.
        constexpr u32 kChunkBytes    = 0x8000 + 0x100;
        constexpr u32 kReserve       = 256 * 1024;
        // Release only while the device heap is below this with the map in
        // it. Old 3DS sits at 0.5-1.3 MiB (always releases; a rebuild takes
        // ~2 s). New 3DS has ~3 MiB left with an 85-chunk Expanded map, and
        // that rebuild takes 14-20 s, so it keeps its map until something
        // else eats the headroom (Azahar, 2026-11-01).
        constexpr u32 kReleaseBelow  = 2u << 20;

        template <typename T> inline T Rd(u32 a) { return *reinterpret_cast<const volatile T *>(a); }
        inline bool InMain(u32 p) { return p >= 0x08000000 && p < 0x10000000 && (p & 3) == 0; }

        hook::FunctionHook s_kickHook;
        bool s_installed = false;
        volatile bool s_releaseOn = true;

        // Game thread state
        u32  s_frame = 0, s_lastMapFrame = 0, s_lastWorldFrame = 0, s_lastWorldDraws = 0;
        bool s_mapWasOpen = false;
        volatile bool s_keptLastCheck = false;  // map kept: enough memory
        bool s_released = false;                // released since the map was last open
        bool s_rebuildTiming = false;           // reopened after a release: time the rebuild
        u64  s_rebuildStart = 0;
        u32  s_refusedThisOpen = 0;
        bool s_refuseLogged = false;

        // Plugin-thread readable summary
        volatile u32 s_lastFreed = 0, s_totalReleases = 0, s_totalRefused = 0;
        volatile u32 s_lastGainKiB = 0;

        // Game thread -> plugin thread log queue
        enum EvType : u8 { kEvFreed, kEvRebuilt, kEvRefused, kEvBadMap, kEvBallast };
        struct Event { u8 type; u8 pad[3]; u32 a, b, c, d; };
        constexpr u32 kEvCount = 16;
        Event s_ev[kEvCount];
        u32   s_evHead = 0, s_evTail = 0;

        void Push(EvType t, u32 a = 0, u32 b = 0, u32 c = 0, u32 d = 0)
        {
            const u32 head = s_evHead;
            if (head - __atomic_load_n(&s_evTail, __ATOMIC_ACQUIRE) >= kEvCount)
                return;
            s_ev[head % kEvCount] = Event{ t, {0, 0, 0}, a, b, c, d };
            __atomic_store_n(&s_evHead, head + 1, __ATOMIC_RELEASE);
        }

        bool DevHeap(u32 &freeBytes, u32 &largest)
        {
#ifdef T3D_O3DS
            return o3ds::DeviceHeapFree(freeBytes, largest);
#else
            return n3ds::DeviceHeapFree(freeBytes, largest);
#endif
        }

        bool UiOnMap()
        {
            return (Rd<u8>(kUiGuard) & 1) != 0 && Rd<u8>(kUiPage) == kPageMap;
        }

        // The map object and its vector, sanity-checked. 0 if unusable.
        u32 MapObj(u32 &count, u32 &begin)
        {
            const u32 map = Rd<u32>(kMapPtr);
            if (!InMain(map))
                return 0;
            count = Rd<u32>(map + kMapCount);
            begin = Rd<u32>(map + kMapVecBegin);
            const u32 end = Rd<u32>(map + kMapVecEnd);
            if (count == 0 || count > 128 || !InMain(begin) || end < begin || (end - begin) / 4 != count)
                return 0;
            return map;
        }

        u32 CountBuilt(u32 begin, u32 count)
        {
            u32 n = 0;
            for (u32 i = 0; i < count; i++)
                if (Rd<u32>(begin + i * 4))
                    n++;
            return n;
        }

        // Chunk-build kick (game thread, from the map update). Building into
        // an existing texture allocates nothing; a missing one needs a new
        // FCRAM texture, which the game cannot survive failing.
        void Hooked_Kick(u32 map)
        {
            u32 count = 0, begin = 0;
            if (MapObj(count, begin) == map && CountBuilt(begin, count) < count)
            {
                u32 freeBytes = 0, largest = 0;
                if (DevHeap(freeBytes, largest) && (largest < kChunkBytes || freeBytes < kChunkBytes + kReserve))
                {
                    s_refusedThisOpen++;
                    s_totalRefused = s_totalRefused + 1;
                    if (!s_refuseLogged)
                    {
                        s_refuseLogged = true;
                        Push(kEvRefused, CountBuilt(begin, count), count, freeBytes, largest);
                    }
                    return;
                }
            }
            hook::FunctionHook::CallOriginal<void>(map);
        }

#ifdef T3D_TEST_MAP_BALLAST
        // EMULATOR TEST ONLY. Once, in a world with the map closed and idle,
        // take blocks from the game's device heap (0x162540(size, 1, align),
        // = 0x143680 with r3 = 0) until ~0.3 MiB stays free. Never freed.
        bool s_ballastDone = false;
        u32  s_ballastWaitFrames = 0;
        void TestBallast()
        {
            if (s_ballastDone)
                return;
            if (++s_ballastWaitFrames < 1500)       // ~25 s of world after boot
                return;
            s_ballastDone = true;
            constexpr u32 kTarget = 0x4C000;        // ~0.30 MiB
            auto alloc = reinterpret_cast<u32 (*)(u32, u32, u32)>(0x00162540);
            u32 taken = 0, blocks = 0;
            for (int i = 0; i < 64; i++)
            {
                u32 freeBytes = 0, largest = 0;
                if (!DevHeap(freeBytes, largest) || freeBytes <= kTarget)
                    break;
                u32 size = largest > 0x200 ? largest - 0x200 : 0;
                if (size > freeBytes - kTarget)
                    size = freeBytes - kTarget;
                size &= ~0x7Fu;
                if (size < 0x1000)
                    break;
                if (!alloc(size, 1, 0x20))
                    break;
                taken += size;
                blocks++;
            }
            u32 f = 0, l = 0;
            DevHeap(f, l);
            Push(kEvBallast, taken / 1024, blocks, f / 1024, l / 1024);
        }
#endif

        void Release(u32 map, u32 begin, u32 count)
        {
            u32 free0 = 0, largest0 = 0, free1 = 0, largest1 = 0;
            DevHeap(free0, largest0);
            auto texRelease = reinterpret_cast<void (*)(u32, u32)>(kFnTexRelease);
            auto markDirty  = reinterpret_cast<void (*)(u32)>(kFnMarkDirty);
            u32 freed = 0;
            for (u32 i = 0; i < count; i++)
            {
                const u32 slot = begin + i * 4;
                const u32 tex = Rd<u32>(slot);
                if (!tex)
                    continue;
                *reinterpret_cast<volatile u32 *>(slot) = 0;
                if (!InMain(tex))
                    continue;                   // never seen; drop the pointer, do not touch it
                texRelease(kTexMgr, tex);
                freed++;
            }
            markDirty(map);
            DevHeap(free1, largest1);
            s_lastFreed = freed;
            s_lastGainKiB = free1 > free0 ? (free1 - free0) / 1024 : 0;
            s_totalReleases = s_totalReleases + 1;
            Push(kEvFreed, freed, free0, free1, largest1);
        }
    }

    bool Install()
    {
        if (s_installed)
            return true;
        // The release and mark-dirty functions are called directly: check
        // they are what the notes say before ever calling them.
        if (Rd<u32>(kFnTexRelease) != kReleaseInsn || Rd<u32>(kFnMarkDirty) != kMarkDirtyInsn)
        {
            perf::Log("map: install refused (release / mark-dirty code differs)");
            return false;
        }
        const hook::Result r = s_kickHook.Install(kFnKick, reinterpret_cast<void *>(Hooked_Kick), kKickInsn);
        if (r != hook::Result::Ok)
        {
            perf::Log(std::string("map: guard hook failed: ") + hook::ResultString(r));
            return false;
        }
        s_installed = true;
        perf::Log("map: memory release + build guard installed");
        return true;
    }

    bool Installed() { return s_installed; }

    void OnFrame()
    {
        if (!s_installed)
            return;
        s_frame++;
        const u32 draws = stereo::layers::WorldDrawCount();
        if (draws != s_lastWorldDraws)
        {
            s_lastWorldDraws = draws;
            s_lastWorldFrame = s_frame;
        }

        const bool open = UiOnMap();
        u32 count = 0, begin = 0;
        if (open)
        {
            if (!s_mapWasOpen)
            {
                s_refusedThisOpen = 0;
                s_refuseLogged = false;
                if (s_released)
                {
                    s_released = false;
                    s_rebuildTiming = true;
                    s_rebuildStart = svcGetSystemTick();
                }
            }
            s_lastMapFrame = s_frame;
            s_mapWasOpen = true;
            if (s_rebuildTiming)
            {
                const u32 map = MapObj(count, begin);
                if (map && Rd<u8>(map + kMapIdle) == 1 && Rd<u32>(map + kMapDirtyBegin) == Rd<u32>(map + kMapDirtyEnd))
                {
                    s_rebuildTiming = false;
                    const u32 ms = static_cast<u32>((svcGetSystemTick() - s_rebuildStart) / (SYSCLOCK_ARM11 / 1000));
                    Push(kEvRebuilt, CountBuilt(begin, count), count, ms);
                }
            }
            return;
        }
        if (s_mapWasOpen)
        {
            s_mapWasOpen = false;
            s_rebuildTiming = false;            // closed before the rebuild finished
        }

#ifdef T3D_TEST_MAP_BALLAST
        if (s_frame - s_lastWorldFrame <= kWorldGrace)
            TestBallast();
#endif
        if (!s_releaseOn)
            return;
        if (s_frame - s_lastMapFrame < kClosedFrames || s_frame - s_lastWorldFrame > kWorldGrace)
            return;
        const u32 map = MapObj(count, begin);
        if (!map || Rd<u8>(map + kMapIdle) != 1)
            return;
        if (CountBuilt(begin, count) == 0)
            return;
        if (s_frame % 30)                       // heap walk twice a second, not every frame
            return;
        u32 freeBytes = 0, largest = 0;
        if (!DevHeap(freeBytes, largest))
            return;
        s_keptLastCheck = freeBytes >= kReleaseBelow;
        if (s_keptLastCheck)
            return;
        Release(map, begin, count);
        s_released = true;
    }

    void SetReleaseEnabled(bool on) { s_releaseOn = on; }

    void FlushEvents()
    {
        for (;;)
        {
            const u32 tail = s_evTail;
            if (tail == __atomic_load_n(&s_evHead, __ATOMIC_ACQUIRE))
                break;
            const Event e = s_ev[tail % kEvCount];
            __atomic_store_n(&s_evTail, tail + 1, __ATOMIC_RELEASE);
            constexpr float M = 1024.0f * 1024.0f;
            switch (e.type)
            {
                case kEvFreed:
                    perf::Log(Utils::Format("map: freed %lu chunk textures, dev free %.2fM -> %.2fM (largest %.2fM)",
                                               e.a, e.b / M, e.c / M, e.d / M));
                    break;
                case kEvRebuilt:
                    perf::Log(Utils::Format("map: rebuilt %lu/%lu chunks in %lu ms", e.a, e.b, e.c));
                    break;
                case kEvRefused:
                    perf::Log(Utils::Format("map: low memory, chunk build skipped (%lu/%lu built, dev free %.2fM largest %.2fM)",
                                               e.a, e.b, e.c / M, e.d / M));
                    break;
#ifdef T3D_TEST_MAP_BALLAST
                case kEvBallast:
                    perf::Log(Utils::Format("map: TEST ballast took %lu KiB in %lu blocks, dev free now %lu KiB largest %lu KiB",
                                               e.a, e.b, e.c, e.d));
                    break;
#endif
                default:
                    break;
            }
        }
    }

    std::string Status()
    {
        if (!s_installed)
            return "unavailable";
        if (!s_releaseOn)
            return s_totalRefused ? Utils::Format("Off (guard skipped %lu builds)", s_totalRefused) : "Off";
        if (s_keptLastCheck)
            return "On (map kept: memory OK)";
        if (!s_totalReleases)
            return "On";
        return Utils::Format("On (last freed %lu, %luK)", s_lastFreed, s_lastGainKiB);
    }
}
