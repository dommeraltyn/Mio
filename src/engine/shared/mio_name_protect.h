#ifndef ENGINE_SHARED_MIO_NAME_PROTECT_H
#define ENGINE_SHARED_MIO_NAME_PROTECT_H
#include <algorithm>
#include <string>
#include <string_view>
#include <vector>

// Presentation only. Never mutate network names, inputs, configuration or logs.
namespace MioNameProtect
{
struct SState
{
    bool m_Enabled=false;
    std::string m_Alias="Streamer";
    std::vector<std::string> m_Names;
};
inline SState g_State;
inline bool Configure(bool Enabled,std::string_view Alias,const std::vector<std::string> &Names)
{
    const std::string Replacement=Alias.empty()?"Streamer":std::string(Alias);
    bool Changed=g_State.m_Enabled!=Enabled || g_State.m_Alias!=Replacement;
    g_State.m_Enabled=Enabled;
    g_State.m_Alias=Replacement;
    // Keep earlier names too, so old chat and kill messages remain protected.
    for(const auto &Name:Names)
        if(!Name.empty() && std::find(g_State.m_Names.begin(),g_State.m_Names.end(),Name)==g_State.m_Names.end())
        {
            g_State.m_Names.push_back(Name);
            Changed|=Enabled;
        }
    std::stable_sort(g_State.m_Names.begin(),g_State.m_Names.end(),[](const auto &A,const auto &B){return A.size()>B.size();});
    return Changed;
}
inline bool Word(unsigned char C) { return C>=128 || (C>='a' && C<='z') || (C>='A' && C<='Z') || (C>='0' && C<='9') || C=='_'; }
inline std::string Filter(std::string_view Text)
{
    if(!g_State.m_Enabled) return std::string(Text);
    std::string Out;
    Out.reserve(Text.size());
    for(size_t Pos=0;Pos<Text.size();)
    {
        // Already protected strings may be measured/rendered again.
        if(Text.substr(Pos,g_State.m_Alias.size())==g_State.m_Alias)
        { Out+=g_State.m_Alias; Pos+=g_State.m_Alias.size(); continue; }
        bool Matched=false;
        for(const auto &Name:g_State.m_Names)
        {
            if(Text.substr(Pos,Name.size())!=Name) continue;
            if(Pos && Word(Name.front()) && Word(Text[Pos-1])) continue;
            const size_t End=Pos+Name.size();
            if(End<Text.size() && Word(Name.back()) && Word(Text[End])) continue;
            Out+=g_State.m_Alias; Pos=End; Matched=true; break;
        }
        if(!Matched) Out+=Text[Pos++];
    }
    return Out;
}
}
#endif
