#ifndef GAME_CLIENT_COMPONENTS_DISCORD_RPC_H
#define GAME_CLIENT_COMPONENTS_DISCORD_RPC_H
#include <game/client/component.h>

#include <memory>

// Keep Windows IPC headers out of gameclient.h and every client/editor translation unit.
class CDiscordRpc : public CComponent
{
	struct SImpl;
	std::unique_ptr<SImpl> m_pImpl;

public:
	CDiscordRpc();
	~CDiscordRpc() override;
	int Sizeof() const override { return sizeof(*this); }
	void OnInterfacesInit(CGameClient *pClient) override;
	void OnRender() override;
	void OnShutdown() override;
};
#endif
