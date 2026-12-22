#ifndef GAME_CLIENT_COMPONENTS_MIO_COMMAND_COMPLETION_H
#define GAME_CLIENT_COMPONENTS_MIO_COMMAND_COMPLETION_H
#include <string>
#include <string_view>
namespace MioCommands
{
inline bool Prefix(std::string_view Text, std::string_view Candidate)
{
    if(Text.size()>=Candidate.size()) return false;
    for(size_t i=0;i<Text.size();++i) {
        const auto Lower=[](char c) { return c>='A' && c<='Z' ? char(c-'A'+'a') : c; };
        if(Lower(Text[i])!=Lower(Candidate[i])) return false;
    }
    return true;
}
inline std::string Suggest(std::string_view Text)
{
    if(Text.size()<2 || Text[0]!=':' || Text[1]==':') return {};
    static constexpr std::string_view Names[]={":miohelp", ":irc", ":mio_irc_connect", ":mio_irc_disconnect", ":tas_track", ":tas_dummy_spawn",":loadconfig",":fakeplayer",":fakeplayer spawn",":fakeplayer fight",":fakeplayer attack",":fakeplayer move",":fakeplayer hook",":fakeplayer jump",":fakeplayer remove",":mio_practice",":mio_practice_restart",":mio_world_scan",":mio_perf_status",":mio_render_status"};
    for(auto Name:Names) if(Prefix(Text,Name)) return std::string(Name);
    return {};
}
}
#endif
