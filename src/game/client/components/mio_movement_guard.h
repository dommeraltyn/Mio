#ifndef GAME_CLIENT_COMPONENTS_MIO_MOVEMENT_GUARD_H
#define GAME_CLIENT_COMPONENTS_MIO_MOVEMENT_GUARD_H
#include <generated/protocol.h>
class CGameWorld;
namespace MioMovement
{
struct SOptions
{
	bool m_FreezeEdge = false, m_Dodge = false, m_Jump = true, m_DodgeOwn = false;
    bool m_DodgeHooks=true, m_DodgeFreeze=true;
	int m_EdgeHorizon = 28, m_DodgeHorizon = 16, m_Margin = 3;
	bool operator==(const SOptions &) const = default;
};
struct SResult
{
	bool m_EdgeChanged = false, m_DodgeChanged = false;
	int m_Threats = 0, m_Simulations = 0;
};
class CGuard
{
	int m_LastTick = -1, m_LastId = -1, m_WorldTick = -1, m_EdgeDirection = 0;
	SOptions m_Options{};
	CNetObj_PlayerInput m_Input{}, m_Output{};
	SResult m_Result{};
public:
	void Reset();
	void Invalidate() { m_LastTick = -1; }
	SResult Apply(CGameWorld &World, int Id, int Tick, CNetObj_PlayerInput &Input, const SOptions &Options);
};
}
#endif
