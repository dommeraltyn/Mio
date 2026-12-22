#ifndef GAME_CLIENT_COMPONENTS_MIO_LOADING_ANIMATION_H
#define GAME_CLIENT_COMPONENTS_MIO_LOADING_ANIMATION_H
#include <algorithm>
#include <cmath>
namespace MioLoading
{
inline float Ease(float T)
{
	T = std::clamp(T, 0.0f, 1.0f);
	return T * T * T * (T * (T * 6 - 15) + 10);
}
class CAnimation
{
	float m_Velocity = 0;
	float m_Elapsed = 0, m_FinishElapsed = 0, m_FinishColor = 0, m_FinishProgress = 0;
public:
	float m_Progress = 0, m_Color = 0, m_Opacity = 1;
	bool m_Finishing = false, m_Visible = false;
	void Start() { *this = CAnimation(); m_Visible = true; }
	void Finish()
	{
		if(!m_Visible || m_Finishing) return;
		m_Finishing = true;
		m_FinishColor = m_Color;
		m_FinishProgress = m_Progress;
	}
	void Update(float Dt, float Target)
	{
		if(!m_Visible) return;
		Dt = std::clamp(Dt, 0.f, 1.f / 30.f);
		if(m_Finishing)
		{
			m_FinishElapsed += Dt;
			m_Color = m_FinishElapsed < .7f ? m_FinishColor + (1 - m_FinishColor) * Ease(m_FinishElapsed / .7f) : 1 - Ease((m_FinishElapsed - .7f) / .8f);
			const float Duration = std::max(.85f, (1 - m_FinishProgress) * 1.875f / .7f);
			m_Progress = m_FinishProgress + (1 - m_FinishProgress) * Ease(m_FinishElapsed / Duration);
			const float FadeStart = std::max(1.5f, Duration + .15f);
			m_Opacity = 1 - Ease((m_FinishElapsed - FadeStart) / .5f);
			if(m_FinishElapsed >= FadeStart + .5f) { m_Visible = false; m_Finishing = false; }
		}
		else
		{
			m_Elapsed += Dt;
			constexpr float Pi = 3.14159265358979323846f;
			m_Color = .5f - .5f * std::cos(m_Elapsed * Pi / 1.4f);
			Target = std::clamp(Target, m_Progress, 1.f);
			// Critically damped motion, capped in screen-distance per presented frame.
			// A long resource task must not cause the next frame to jump forwards.
			constexpr float Response = 7.f, MaxSpeed = .7f;
			const float Difference = m_Progress - Target;
			const float Decay = std::exp(-Response * Dt);
			const float Temp = (m_Velocity + Response * Difference) * Dt;
			const float Next = Target + (Difference + Temp) * Decay;
			m_Velocity = std::clamp((m_Velocity - Response * Temp) * Decay, 0.f, MaxSpeed);
			m_Progress += std::clamp(Next - m_Progress, 0.f, MaxSpeed * Dt);
		}
	}
};
}
#endif
