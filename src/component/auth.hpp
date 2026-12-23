#pragma once

namespace auth
{
    void install();     // hook BattleNet_BeginAuth and the online-status checks
    void run_frame();   // call once per frame from the R_EndFrame hook
    bool stats_ready(); // player stats are initialised (menus may continue)
}
