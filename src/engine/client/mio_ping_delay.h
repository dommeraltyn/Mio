#ifndef ENGINE_CLIENT_MIO_PING_DELAY_H
#define ENGINE_CLIENT_MIO_PING_DELAY_H
#include <algorithm>
#include <cstdint>
#include <deque>

// Delay only acknowledgements of snapshots actually received on this socket.
// Inputs retain their original predicted tick and are sent immediately.
class CMioPingDelay
{
	struct SSample
	{
		int m_Tick;
		int64_t m_Time;
	};
	std::deque<SSample> m_vSamples;
	int m_LastSent = -1;

public:
	void Reset()
	{
		m_vSamples.clear();
		m_LastSent = -1;
	}
	int LastSent() const { return m_LastSent; }
	int Select(int Tick, int64_t Now, int64_t Frequency, int DelayMs)
	{
		if(Tick < 0)
		{
			Reset();
			return Tick;
		}
		if(DelayMs <= 0)
		{
			m_vSamples.clear();
			m_LastSent = Tick;
			return Tick;
		}
		if(!m_vSamples.empty() && Tick < m_vSamples.back().m_Tick)
			Reset();
		if(m_vSamples.empty() || Tick > m_vSamples.back().m_Tick)
			m_vSamples.push_back({Tick, Now});
		while(m_vSamples.size() > 1 && Now - m_vSamples.front().m_Time > Frequency * 2)
			m_vSamples.pop_front();
		const int64_t Cutoff = Now - Frequency * std::clamp(DelayMs, 0, 999) / 1000;
		int Ack = m_LastSent < 0 ? m_vSamples.front().m_Tick : m_LastSent;
		for(const auto &Sample : m_vSamples)
		{
			if(Sample.m_Time > Cutoff)
				break;
			Ack = Sample.m_Tick;
		}
		m_LastSent = std::clamp(std::max(Ack, m_LastSent), 0, Tick);
		return m_LastSent;
	}
};
#endif
