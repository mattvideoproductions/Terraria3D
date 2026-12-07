#include "region.hpp"
#include "text_page_crcs.hpp"
#include <cstdio>

namespace t3d::region
{
    bool IsSupportedTitle(u64 titleId)
    {
        return titleId == kUsaTitleId;
    }

    const char *BuildName(u64 titleId)
    {
        if (titleId == kUsaTitleId) return "USA v5.6.0";
        return "unsupported title";
    }

    u32 ExheaderCrc(u64 titleId)
    {
        if (titleId == kUsaTitleId) return 0x3E646FC6;
        return 0;
    }

    u32 TextPageCrc(u64 titleId, u32 pageIndex)
    {
        if (!IsSupportedTitle(titleId) || pageIndex >= game::kTextPageCount)
            return 0;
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
