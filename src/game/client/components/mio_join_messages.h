#ifndef GAME_CLIENT_COMPONENTS_MIO_JOIN_MESSAGES_H
#define GAME_CLIENT_COMPONENTS_MIO_JOIN_MESSAGES_H
#include <array>
#include <string>
#include <string_view>
namespace MioJoin
{
class CWelcomeGate
{
	bool m_Online = false, m_Shown = false;
public:
	void StateChanged(bool Online)
	{
		if(Online != m_Online) m_Shown = false;
		m_Online = Online;
	}
	bool Claim(bool Online, bool NameReady)
	{
		StateChanged(Online);
		if(!Online || !NameReady || m_Shown) return false;
		m_Shown = true;
		return true;
	}
};
inline constexpr const char *PREFIX = "[[$bd7aff]][MIO][[$ffffff]] ";
inline bool IsNotice(std::string_view Text) { return Text.starts_with(PREFIX); }
inline bool SuppressServerNotice(std::string_view Text)
{
	if(Text.starts_with("*** ")) Text.remove_prefix(4);
	if(Text.starts_with("DDraceNetwork Mod. Version:") || Text.starts_with("please visit DDNet.org or say /info") || Text == "Welcome to DDraceNetwork!") return true;
	if(!Text.starts_with("'")) return false;
	return Text.ends_with("' entered and joined the game") || Text.ends_with("' entered and joined team red") || Text.ends_with("' entered and joined team blue") || Text.ends_with("' entered and joined the red team") || Text.ends_with("' entered and joined the blue team") || Text.ends_with("' entered and joined the spectators");
}
inline std::string Literal(std::string_view Text)
{
	std::string Result;
	for(size_t I = 0; I < Text.size(); ++I)
	{
		if(Text[I] == '[' && I + 1 < Text.size() && Text[I + 1] == '[') Result += "[\xe2\x80\x8b";
		else Result += Text[I];
	}
	return Result;
}
inline std::array<std::string, 3> Welcome(std::string_view Name, std::string_view Bind)
{
	return {std::string(PREFIX) + "Welcome \"" + Literal(Name) + "\"!",
		std::string(PREFIX) + "The UI bind is [[$bd7aff]]" + Literal(Bind) + "[[$ffffff]]",
		std::string(PREFIX) + "The command prefix is :"};
}
}
#endif
