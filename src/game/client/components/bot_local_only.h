/* (c) DDNet bot mod. The helper bots (AutoFighterBot, AvoidFreezeBot, AutoUnfreezeBot, TAS playback)
 * and the race bot (AutoPilot) play on every server, also in multiplayer.
 *
 * NOTE: the former local-only restriction (server on this computer / LAN / rcon login) has been
 * removed on purpose. BotLocalOnly::Allowed() now only checks that we are connected to a server.
 * The address helpers below are kept for reference but are no longer used as a gate. */
#ifndef GAME_CLIENT_COMPONENTS_BOT_LOCAL_ONLY_H
#define GAME_CLIENT_COMPONENTS_BOT_LOCAL_ONLY_H

#include <base/net.h>
#include <base/types.h>

#include <engine/client.h>

namespace BotLocalOnly
{
inline bool IsLoopback(const NETADDR &Addr)
{
	if(Addr.type & (NETTYPE_IPV4 | NETTYPE_WEBSOCKET_IPV4))
		return Addr.ip[0] == 127;
	if(Addr.type & (NETTYPE_IPV6 | NETTYPE_WEBSOCKET_IPV6))
	{
		for(int i = 0; i < 15; i++)
			if(Addr.ip[i] != 0)
				return false;
		return Addr.ip[15] == 1;
	}
	return false;
}

inline bool IsLocalOrLan(const NETADDR &Addr)
{
	if(Addr.type == NETTYPE_INVALID)
		return false;
	return IsLoopback(Addr) || net_addr_is_local(&Addr);
}

inline bool Allowed(IClient *pClient)
{
	return pClient && pClient->State() == IClient::STATE_ONLINE;
}

inline const char *NotAllowedText()
{
	return "Bot: connect to a server first";
}
} // namespace BotLocalOnly

#endif
