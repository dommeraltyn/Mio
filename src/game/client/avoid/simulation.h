#ifndef GAME_CLIENT_AVOID_SIMULATION_H
#define GAME_CLIENT_AVOID_SIMULATION_H

#include "blatant.h"

#include <game/client/prediction/gameworld.h>

#include <memory>

class CCharacter;
class CGameClient;

namespace OpenKrx
{
// Simulation backed by real DDNet prediction physics. Each instance owns an
// isolated copy of CGameWorld (CopyWorldClean), so speculative ticks never
// touch the live world. Mio port: probes run sequentially (the phone build
// has no separate job pool for this).
class CGameWorldSimulation final : public IBlatantSimulation
{
public:
	CGameWorldSimulation() = default;

	std::unique_ptr<IBlatantSimulation> Clone() const override;
	bool Valid() const override { return m_pLocal != nullptr; }
	void Tick(const CNetObj_PlayerInput &Input) override;
	bool Frozen() const override;
	bool Dead() const override { return m_pLocal == nullptr; }
	bool OnUnfreezeTile() const override;
	vec2 Position() const override;
	float HookLength() const override;
	std::optional<vec2> HookPoint(vec2 Aim) const override;

	void CopyFrom(const CGameWorld &SourceWorld, int LocalClientId);
	void PreparePlayers(bool PredictPlayers, CGameClient *pGameClient = nullptr);
	// KRX treats tele-ins as terminal hazards when the Teles option is on.
	void SetTeles(bool On) { m_Teles = On; }
	int LocalClientId() const { return m_LocalClientId; }

private:
	CGameWorld m_World;
	CCharacter *m_pLocal = nullptr;
	int m_LocalClientId = -1;
	CGameClient *m_pGameClient = nullptr;
	bool m_Teles = false;
	bool m_TeleLatched = false;
};

// Snapshot of the live game world for the given client id (main or dummy).
std::unique_ptr<IBlatantSimulation> CreateSimulation(CGameClient *pGameClient, int ClientId, bool PredictPlayers);
}

#endif
