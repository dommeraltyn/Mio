#ifndef GAME_CLIENT_COMPONENTS_MIO_BEHAVIOR_ANALYSIS_H
#define GAME_CLIENT_COMPONENTS_MIO_BEHAVIOR_ANALYSIS_H

#include <algorithm>
#include <cmath>

// Snapshot-only statistics. These are observations, never a verdict about a client.
namespace MioBehavior
{
struct SSample
{
	int m_Tick = 0;
	float m_X = 0, m_Y = 0, m_Angle = 0;
	float m_TargetError = -1;
	int m_HookState = 0, m_HookedPlayer = -1, m_Direction = 0;
};

inline const char *Verdict(bool Suspicious) { return Suspicious?"Вероятно читер":"Признаки читов не найдены"; }

class CObserver
{
	SSample m_Previous{};
	bool m_HasPrevious = false;
	int m_FirstTick = 0;
public:
	int m_Samples = 0, m_Hooks = 0, m_PreciseHooks = 0, m_AimSnaps = 0, m_DirectionChanges = 0;
	float m_Seconds = 0, m_Distance = 0, m_Turn = 0;

	void Reset() { *this = CObserver(); }
	void Add(const SSample &Sample, int TickSpeed)
	{
		if(TickSpeed <= 0)
			return;
		if(m_HasPrevious && Sample.m_Tick == m_Previous.m_Tick)
			return;
		const int Gap = Sample.m_Tick - m_Previous.m_Tick;
		const float Distance = std::hypot(Sample.m_X - m_Previous.m_X, Sample.m_Y - m_Previous.m_Y);
		// Snapshot gaps, respawns and teleports cannot be interpreted as movement.
		if(!m_HasPrevious || Gap <= 0 || Gap > TickSpeed / 4 || Distance > 128.0f * Gap)
		{
			Reset();
			m_Previous = Sample;
			m_HasPrevious = true;
			m_FirstTick = Sample.m_Tick;
			return;
		}
		constexpr float Pi = 3.14159265358979323846f;
		const float Turn = std::abs(std::remainder(Sample.m_Angle - m_Previous.m_Angle, 2.0f * Pi));
		m_Distance += Distance;
		m_Turn += Turn;
		m_Seconds += float(Gap) / TickSpeed;
		++m_Samples;
		if(Sample.m_Direction != m_Previous.m_Direction)
			++m_DirectionChanges;
		// Track launches only, not every snapshot of a held hook.
		if(Sample.m_HookState > 0 && m_Previous.m_HookState <= 0)
		{
			++m_Hooks;
			if(Sample.m_TargetError >= 0 && Sample.m_TargetError < 0.035f)
			{
				++m_PreciseHooks;
				if(Turn > 0.8f && Gap <= std::max(1, TickSpeed / 10))
					++m_AimSnaps;
			}
		}
		m_Previous = Sample;
	}
	bool Ready(int Tick, int TickSpeed) const
	{
		return m_Samples >= TickSpeed * 5 && Tick - m_FirstTick >= TickSpeed * 20 && m_Seconds >= 10;
	}
	bool Suspicious() const
	{
		return m_Hooks >= 12 && m_PreciseHooks * 100 >= m_Hooks * 90 && m_AimSnaps >= 6;
	}
};
}
#endif
