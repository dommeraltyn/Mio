#ifndef ENGINE_SHARED_MIO_CONSOLE_SURFACE_H
#define ENGINE_SHARED_MIO_CONSOLE_SURFACE_H
#include <string_view>
namespace MioConsole {
inline bool HiddenLog(std::string_view System) { return System=="mio_auth"; }
inline bool Equal(std::string_view A,std::string_view B) {
    if(A.size()!=B.size()) return false;
    for(size_t i=0;i<A.size();++i) { const char C=A[i]>='A' && A[i]<='Z'?A[i]-'A'+'a':A[i]; if(C!=B[i]) return false; }
    return true;
}
inline bool Legacy(std::string_view Name) {
    if(Equal(Name.substr(0,3),"tc_") || Equal(Name.substr(0,8),"tclient_")) return true;
    constexpr std::string_view Names[] = {
        "+bg_draw",
        "+bg_draw_erase",
        "+bindwheel",
        "+bindwheel_execute_hover",
        "add_bindwheel",
        "add_profile",
        "add_war_entry",
        "airrescue",
        "bg_draw_load",
        "bg_draw_reset",
        "bg_draw_save",
        "bindchat",
        "bindchatdefaults",
        "bindchats",
        "bindwheel",
        "calc",
        "delete_all_bindwheel_binds",
        "emote_cycle",
        "mumble_reconnect",
        "remove_bindwheel",
        "remove_war_clan",
        "remove_war_clan_index",
        "remove_war_name",
        "remove_war_name_index",
        "spec_id",
        "tc_random_player",
        "translate",
        "translate_id",
        "unbindchat",
        "unbindchatall",
        "update_war_group",
        "war_clan",
        "war_clan_index",
        "war_name",
        "war_name_index",
    };
    for(auto Item:Names) if(Equal(Name,Item)) return true;
    return false;
}
inline bool LegacyLine(std::string_view Line) {
    // Inspect only command tokens; quoted chat/config text is not a command.
    bool Quoted=false,Escape=false; size_t Start=0;
    for(size_t i=0;i<=Line.size();++i) {
        const char C=i<Line.size()?Line[i]:';';
        if(Escape) { Escape=false; continue; }
        if(C=='\\') { Escape=true; continue; }
        if(C=='"') Quoted=!Quoted;
        if(C!=';' || Quoted) continue;
        auto Part=Line.substr(Start,i-Start); Start=i+1;
        while(!Part.empty() && (Part.front()==' ' || Part.front()=='\t')) Part.remove_prefix(1);
        const auto End=Part.find_first_of(" \t");
        auto Name=Part.substr(0,End);
        if(Legacy(Name)) return true;
        if((Name=="toggle" || Name=="+toggle" || Name=="reset") && End!=std::string_view::npos) {
            Part.remove_prefix(End); while(!Part.empty() && (Part.front()==' ' || Part.front()=='\t')) Part.remove_prefix(1);
            if(Legacy(Part.substr(0,Part.find_first_of(" \t")))) return true;
        }
    }
    return false;
}
}
#endif
