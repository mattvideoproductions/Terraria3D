#include "region.hpp"
#include "text_page_crcs.hpp"
#include <cstdio>

namespace t3d::region
{
    bool IsSupportedTitle(u64 titleId)
    {
        return titleId == kUsaTitleId || titleId == kEurTitleId;
    }

    const char *BuildName(u64 titleId)
    {
        if (titleId == kUsaTitleId) return "USA v5.6.0";
        if (titleId == kEurTitleId) return "EUR/Australia v6.6.0";
        return "unsupported title";
    }

    u32 ExheaderCrc(u64 titleId)
    {
        if (titleId == kUsaTitleId) return 0x3E646FC6;
        if (titleId == kEurTitleId) return 0xD021D57B;
        return 0;
    }

    u32 TextPageCrc(u64 titleId, u32 pageIndex)
    {
        if (!IsSupportedTitle(titleId) || pageIndex >= game::kTextPageCount)
            return 0;
        // EUR v6.6.0 has the same layout and 1,214 identical .text pages.
        // Keep strict checks for its three differing pages, including the
        // protected SpriteBatch page; do not treat these as loader changes.
        if (titleId == kEurTitleId)
        {
            switch (pageIndex)
            {
                case 0x00F: return 0x28FA762F; // 0x0010F000
                case 0x2A7: return 0x9E98C61C; // 0x003A7000
                case 0x2A8: return 0x7E65C4C8; // 0x003A8000
            }
        }
        return game::kTextPageCrc[pageIndex];
    }
}

namespace t3d::paths
{
    char PluginDir[64], Log[96], OldLog[96], No3d[96];
    char TitleDir[64], Exheader[96], ExheaderTmp[96];

    void Initialize(u64 titleId)
    {
        const auto hi = static_cast<unsigned int>(titleId >> 32);
        const auto lo = static_cast<unsigned int>(titleId);
        snprintf(PluginDir, sizeof(PluginDir), "/luma/plugins/%08X%08X", hi, lo);
        snprintf(TitleDir, sizeof(TitleDir), "/luma/titles/%08X%08X", hi, lo);
        snprintf(Log, sizeof(Log), "%s/t3d_log.txt", PluginDir);
        snprintf(OldLog, sizeof(OldLog), "%s/t3d_log_old.txt", PluginDir);
        snprintf(No3d, sizeof(No3d), "%s/t3d_no3d.txt", PluginDir);
        snprintf(Exheader, sizeof(Exheader), "%s/exheader.bin", TitleDir);
        snprintf(ExheaderTmp, sizeof(ExheaderTmp), "%s/exheader.tmp", TitleDir);
    }
}
