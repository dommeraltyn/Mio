#ifndef GAME_CLIENT_COMPONENTS_MIO_CHAT_AUTOMATION_H
#define GAME_CLIENT_COMPONENTS_MIO_CHAT_AUTOMATION_H
#include <base/str.h>

namespace MioChat
{
inline bool Mentioned(const char *pMessage, const char *pName)
{
    if(!pMessage || !pName || !pName[0]) return false;
    const int Length = str_length(pName);
    for(const char *pHit = str_utf8_find_nocase(pMessage, pName); pHit; pHit = str_utf8_find_nocase(pHit + 1, pName))
    {
        const char Next = pHit[Length];
        const bool Left = pHit == pMessage || pHit[-1] == ' ' || pHit[-1] == '\t' || pHit[-1] == '@';
        const bool Right = Next == 0 || Next == ' ' || Next == '.' || Next == '!' || Next == ',' || Next == '?' || Next == ':' || Next == '\t';
        if(Left && Right) return true;
    }
    return false;
}
}
#endif
