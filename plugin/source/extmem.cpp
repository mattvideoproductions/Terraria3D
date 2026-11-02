// Old 3DS build only: extended-memory exheader.bin writer. See extmem.hpp.
#include "extmem.hpp"

#ifdef T3D_O3DS

#include <CTRPluginFramework.hpp>
#include <cstring>
extern "C" {
#include <3ds/srv.h>        // no extern "C" guard of its own
}

#include "perf.hpp"

using namespace CTRPluginFramework;

namespace t3d::o3ds::extmem
{
    namespace
    {
        constexpr const char *kDir     = "/luma/titles/000400000016A900";
        constexpr const char *kFile    = "/luma/titles/000400000016A900/exheader.bin";
        constexpr const char *kTmp     = "/luma/titles/000400000016A900/exheader.tmp";
#ifdef T3D_TEST_EXHEADER_FILE
        // EMULATOR TEST BUILDS ONLY: Azahar has no Luma loader, so the
        // "running exheader" comes from a file the tester put on the SD.
        constexpr const char *kTestSrc = "/t3d_test_exheader.bin";
#endif

        constexpr u32 kInfoSize   = 0x400;      // ExHeader_Info (SCI + ACI)
        constexpr u32 kOffTitle   = 0x200;      // u64 title id (ACI)
        constexpr u32 kOffFlag1   = 0x20C;      // 804 MHz + L2
        constexpr u32 kOffFlag2   = 0x20D;      // New 3DS mode
        constexpr u32 kOffFlag0   = 0x20E;      // affinity mask (low nibble) + Old 3DS system mode (high nibble)
        constexpr u32 kOffPrio    = 0x20F;
        constexpr u32 kOffText    = 0x10;       // text segment address (SCI)
        constexpr u64 kTitleId    = 0x000400000016A900ull;
        // CRC32 of the v5.6.0 update's exheader (system mode normalised to 0).
        constexpr u32 kKnownCrc   = 0x3E646FC6;
        constexpr u32 kLoaderCmdGetLastAppInfo = 0x102;     // Luma custom command
        constexpr u32 kErrUnknownCmd = 0xD900182F;          // stock loader, unknown command

        // Static, not stack: the plugin thread's stack is small, and the
        // kernel writes the reply straight into `s_info`.
        alignas(8) u8 s_info[kInfoSize];
        alignas(8) u8 s_check[kInfoSize];
        int s_bootFileMode = -3;                // FileMode() at boot (BootLine), -3 = not read

        u32 Crc32(const u8 *p, u32 n)
        {
            u32 c = 0xFFFFFFFFu;
            for (u32 i = 0; i < n; i++)
            {
                c ^= p[i];
                for (int k = 0; k < 8; k++)
                    c = (c >> 1) ^ (0xEDB88320u & (0u - (c & 1u)));
            }
            return ~c;
        }

        template <typename T> T RdLe(const u8 *p) { T v; memcpy(&v, p, sizeof(T)); return v; }

        void Log(const std::string &s) { perf::LogNow("extmem: " + s); }

        bool Fail(std::string &err, const std::string &why)
        {
            err = why;
            Log("FAILED: " + why);
            return false;
        }

        // Fills s_info with the running title's ExHeader_Info.
        bool Fetch(std::string &err)
        {
#ifdef T3D_TEST_EXHEADER_FILE
            File f;
            if (File::Open(f, kTestSrc, File::READ) != File::SUCCESS)
                return Fail(err, std::string("TEST: cannot open ") + kTestSrc);
            if (f.GetSize() < kInfoSize || f.Read(s_info, kInfoSize) != File::SUCCESS)
                return Fail(err, std::string("TEST: cannot read 0x400 bytes of ") + kTestSrc);
            Log("TEST BUILD: exheader read from the SD file, not from Luma's loader");
            return true;
#else
            // "Loader" allows 2 sessions and pm holds one. srv:GetServiceHandle
            // with flags bit 0 set: Luma's sm returns 0xD0401834 when the port
            // is full instead of deferring the reply until a session frees
            // (sm services.c), which with the game paused in the menu would
            // freeze the console. libctru's wrappers send flags 0 here.
            memset(s_info, 0, kInfoSize);
            Handle h = 0;
            u32 *cmd = getThreadCommandBuffer();
            cmd[0] = IPC_MakeHeader(0x5, 4, 0);
            cmd[1] = cmd[2] = 0;
            memcpy(&cmd[1], "Loader", 6);
            cmd[3] = 6;
            cmd[4] = 1;
            Result rc = svcSendSyncRequest(*srvGetSessionHandle());
            if (R_SUCCEEDED(rc))
                rc = static_cast<Result>(cmd[1]);
            if (R_SUCCEEDED(rc))
                h = cmd[3];
            if (R_FAILED(rc) || !h)
                return Fail(err, rc == static_cast<Result>(0xD0401834)
                                 ? std::string("the Loader service is busy, try again in a moment")
                                 : Utils::Format("cannot open the Loader service (%08lX)", rc));
            // The reply carries a static buffer; its descriptor lives in this
            // thread's TLS and is restored before anything else runs.
            u32 *sb = getThreadStaticBuffers();
            const u32 save0 = sb[0], save1 = sb[1];
            sb[0] = IPC_Desc_StaticBuffer(kInfoSize, 0);
            sb[1] = reinterpret_cast<u32>(s_info);
            cmd[0] = IPC_MakeHeader(kLoaderCmdGetLastAppInfo, 0, 0);
            rc = svcSendSyncRequest(h);
            const u32 hdr = cmd[0], res = cmd[1], desc = cmd[2], ptr = cmd[3];
            sb[0] = save0;
            sb[1] = save1;
            svcCloseHandle(h);
            if (R_FAILED(rc))
                return Fail(err, Utils::Format("Loader request failed (%08lX)", rc));
            if (hdr != IPC_MakeHeader(kLoaderCmdGetLastAppInfo, 1, 2))
            {
                if (hdr == 0 || res == kErrUnknownCmd)
                    return Fail(err, "this Luma3DS does not support it (needs Luma3DS v13 or newer)");
                return Fail(err, Utils::Format("unexpected Loader reply %08lX %08lX", hdr, res));
            }
            if (R_FAILED(static_cast<Result>(res)))
                return Fail(err, Utils::Format("Loader refused (%08lX)", res));
            // The kernel copied the reply into s_info; Validate() (title, flags,
            // CRC) decides whether it is usable. desc/ptr only go in the log.
            Log(Utils::Format("Loader reply buffer %08lX %08lX", desc, ptr));
            return true;
#endif
        }

        // The exheader must be exactly Terraria USA v5.6.0's (only the
        // system-mode nibble may differ), or we refuse to touch anything.
        bool Validate(std::string &err)
        {
            const u64 tid = RdLe<u64>(s_info + kOffTitle);
            if (tid != kTitleId)
                return Fail(err, Utils::Format("not Terraria (title %08lX%08lX)", static_cast<u32>(tid >> 32), static_cast<u32>(tid)));
            const u8 f1 = s_info[kOffFlag1], f2 = s_info[kOffFlag2], f0 = s_info[kOffFlag0], pr = s_info[kOffPrio];
            const u8 mode = f0 >> 4;
            if (f1 != 0x03 || f2 != 0x01 || (f0 & 0x0F) != 0x04 || pr != 0x30 || (mode != 0 && mode != 3 && mode != 4))
                return Fail(err, Utils::Format("unexpected exheader flags %02X %02X %02X %02X", f1, f2, f0, pr));
            const u32 text = RdLe<u32>(s_info + kOffText);
            if (text != 0x00100000)
                return Fail(err, Utils::Format("unexpected code address %08lX", text));
            s_info[kOffFlag0] = 0x04;               // compare as the stock (mode 0) header
            const u32 crc = Crc32(s_info, kInfoSize);
            s_info[kOffFlag0] = f0;
            if (crc != kKnownCrc)
                return Fail(err, Utils::Format("not Terraria v5.6.0 (exheader CRC %08lX)", crc));
            Log(Utils::Format("running exheader ok: v5.6.0, system mode %u, CRC %08lX", mode, crc));
            return true;
        }

        void RemoveTmp()
        {
            if (File::Exists(kTmp) == 1)
                Log(Utils::Format("removed %s (%d)", kTmp, File::Remove(kTmp)));
        }

        bool EnsureDir(const char *path)
        {
            if (Directory::IsExists(path) == 1)
                return true;
            const int rc = Directory::Create(path);
            Log(Utils::Format("create %s -> %d", path, rc));
            return Directory::IsExists(path) == 1;
        }

        const char *MBName(int nibble)
        {
            switch (nibble)
            {
                case 0: return "64";
                case 3: return "80";
                case 4: return "72";
            }
            return "?";
        }
    }

    bool Enable(int mode, std::string &err)
    {
        err.clear();
        if (mode != kMode80 && mode != kMode72)
            return Fail(err, "bad mode");
        Log(Utils::Format("enable %s MB mode", MBName(mode)));
        if (!Fetch(err) || !Validate(err))
            return false;
        s_info[kOffFlag0] = static_cast<u8>((mode << 4) | 0x04);

        if (!EnsureDir("/luma/titles") || !EnsureDir(kDir))
            return Fail(err, "cannot create /luma/titles on the SD card");

        // exheader.tmp first, verified, then renamed: Luma svcBreaks on any
        // exheader.bin size other than 0x400 / 0x800 (that would crash the
        // game's launch), so a partial file must never carry that name.
        RemoveTmp();
        {
            File f;
            int rc = File::Open(f, kTmp, File::WRITE | File::CREATE | File::TRUNCATE);
            if (rc != File::SUCCESS)
                return Fail(err, Utils::Format("cannot create exheader.tmp (%d)", rc));
            rc = f.Write(s_info, kInfoSize);
            const int frc = rc == File::SUCCESS ? f.Flush() : rc;
            f.Close();
            if (rc != File::SUCCESS || frc != File::SUCCESS)
            {
                RemoveTmp();
                return Fail(err, Utils::Format("SD write failed (%d, %d)", rc, frc));
            }
        }
        Log("tmp file written");
        {
            File f;
            bool ok = File::Open(f, kTmp, File::READ) == File::SUCCESS && f.GetSize() == kInfoSize
                   && f.Read(s_check, kInfoSize) == File::SUCCESS && memcmp(s_check, s_info, kInfoSize) == 0;
            f.Close();
            if (!ok)
            {
                RemoveTmp();
                return Fail(err, "read-back of exheader.tmp did not match");
            }
        }
        Log("tmp file verified");
        if (File::Exists(kFile) == 1)
            Log(Utils::Format("removed old exheader.bin (%d)", File::Remove(kFile)));
        const int rn = File::Rename(kTmp, kFile);
        Log(Utils::Format("rename tmp -> exheader.bin: %d", rn));
        const int fm = FileMode();
        if (rn != File::SUCCESS || fm != mode)
        {
            RemoveTmp();
            if (File::Exists(kFile) == 1)
                File::Remove(kFile);        // never leave a wrong or wrong-sized file behind
            return Fail(err, Utils::Format("could not install exheader.bin (rename %d, file mode %d); "
                                           "extended memory is now OFF", rn, fm));
        }
        Log(Utils::Format("done: exheader.bin system mode %d (%s MB)", fm, MBName(fm)));
        return true;
    }

    bool Disable(std::string &err)
    {
        err.clear();
        Log("disable");
        // Remove unconditionally: File::Exists() also says "no" on SD errors.
        const int rc1 = File::Remove(kFile);
        Log(Utils::Format("remove exheader.bin: %d", rc1));
        RemoveTmp();
        // Gone only if it can no longer be opened (a failed open could also
        // be an SD error, so trust a successful remove or a clean "absent").
        File f;
        const bool stillThere = File::Open(f, kFile, File::READ) == File::SUCCESS;
        f.Close();
        if (stillThere)
            return Fail(err, Utils::Format("could not delete exheader.bin (%d)", rc1));
        return true;
    }

    int FileMode()
    {
        if (File::Exists(kFile) != 1)
            return -1;
        File f;
        if (File::Open(f, kFile, File::READ) != File::SUCCESS)
            return -2;
        const u64 size = f.GetSize();
        if (size != 0x400 && size != 0x800)
            return -2;
        u8 b[kOffFlag0 + 1];
        if (f.Read(b, sizeof(b)) != File::SUCCESS)
            return -2;
        return b[kOffFlag0] >> 4;
    }

    int RunningAppMiB()
    {
        return static_cast<int>(osGetMemRegionSize(MEMREGION_APPLICATION) >> 20);
    }

    std::string Status()
    {
        const int fm = FileMode(), run = RunningAppMiB();
        if (fm == -2)
            return "exheader.bin has a bad size (choose Off)";
        if (fm == -1 || fm == 0)
        {
            if (run == 64)
                return Utils::Format("off (running %d MB)", run);
            return Utils::Format("off, restart Terraria to apply (running %d MB)", run);
        }
        if (fm != 3 && fm != 4)
            return Utils::Format("exheader.bin has unknown mode %d (running %d MB)", fm, run);
        const int want = fm == 3 ? 80 : 72;
        if (run == want)
            return Utils::Format("on: %d MB (running %d MB)", want, run);
        // The file was already there when this launch started, yet the game
        // runs in another mode: Luma did not apply it.
        if (s_bootFileMode == fm)
            return Utils::Format("NOT applied (running %d MB): turn on Luma game patching", run);
        return Utils::Format("on: %d MB, restart Terraria to apply", want);
    }

    std::string BootLine()
    {
        const u32 type = *reinterpret_cast<volatile u32 *>(0x1FF80030);
        const u32 alloc = *reinterpret_cast<volatile u32 *>(0x1FF80040);
        const int fm = FileMode();
        s_bootFileMode = fm;
        return Utils::Format("extmem: APPMEMTYPE %lu APPMEMALLOC 0x%lX (%lu MiB), app region %d MiB, exheader.bin %s",
                             type, alloc, alloc >> 20, RunningAppMiB(),
                             fm == -1 ? "none" : fm == -2 ? "BAD SIZE" : Utils::Format("system mode %d", fm).c_str());
    }
}

#endif // T3D_O3DS
