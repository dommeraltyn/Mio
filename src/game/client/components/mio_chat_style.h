#ifndef GAME_CLIENT_COMPONENTS_MIO_CHAT_STYLE_H
#define GAME_CLIENT_COMPONENTS_MIO_CHAT_STYLE_H
#include <string>
#include <string_view>
namespace MioChatStyle
{
inline std::string Toggle(std::string_view Name,bool Enabled)
{
    return "[[white]]"+std::string(Name)+(Enabled?" [[green]][+]":" [[red]][-]");
}
inline std::string Moderator(std::string_view Name)
{
    return "[[yellow]][!][[white]] "+std::string(Name)+" - Moderator!";
}
inline bool HideServerLine(bool NoNarrator,int ClientId,int ServerId)
{
    return NoNarrator && ClientId==ServerId;
}
}
#endif
