#pragma once
#include <3ds/types.h>

namespace t3d::paths
{
    // Called before EarlyBoot and any boot-time SD access.
    void Initialize(u64 titleId);
    extern char PluginDir[64];
    extern char Log[96];
    extern char OldLog[96];
    extern char No3d[96];
    extern char TitleDir[64];
    extern char Exheader[96];
    extern char ExheaderTmp[96];
}
