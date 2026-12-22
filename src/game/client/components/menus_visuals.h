#ifndef GAME_CLIENT_COMPONENTS_MENUS_VISUALS_H
#define GAME_CLIENT_COMPONENTS_MENUS_VISUALS_H

#include <base/color.h>
#include <base/system.h>
#include <engine/shared/config.h>
#include <game/client/ui_rect.h>
#include <game/client/zz_mio.h>

#include <algorithm>
#include <chrono>
#include <cmath>
#include <map>
#include <utility>
#include <engine/graphics.h>

inline ColorRGBA MenuAccent()
{
	return GetZZThemePalette(g_Config.m_ClZzTheme, color_cast<ColorRGBA>(ColorHSLA(g_Config.m_UiColor, true))).m_Accent;
}

inline ColorRGBA MixColor(const ColorRGBA &A, const ColorRGBA &B, float T)
{
	T = std::clamp(T, 0.0f, 1.0f);
	return ColorRGBA(A.r + (B.r - A.r) * T, A.g + (B.g - A.g) * T, A.b + (B.b - A.b) * T, A.a + (B.a - A.a) * T);
}

inline bool MenuFx()
{
	return (g_Config.m_ClMioSmooth) || (g_Config.m_ClZzVisualEffects && g_Config.m_ClZzVisualEffectsMenu);
}

// Плавное значение 0..1 для любого элемента (id + слот)
inline float MenuSmooth(const void *pId, bool Target, float Speed = 14.0f, int Slot = 0)
{
	struct SAnim
	{
		float m_Value = 0.0f;
		std::chrono::nanoseconds m_Last{0};
	};
	static std::map<std::pair<const void *, int>, SAnim> s_Anims;
	// Transient widget IDs must not leave animation records alive forever.
	static std::chrono::nanoseconds s_LastPrune{0};
	const auto PruneTime = time_get_nanoseconds();
	if(PruneTime - s_LastPrune > std::chrono::seconds(10))
	{
		for(auto It = s_Anims.begin(); It != s_Anims.end();)
			if(PruneTime - It->second.m_Last > std::chrono::seconds(30)) It = s_Anims.erase(It);
			else ++It;
		s_LastPrune = PruneTime;
	}
	if(s_Anims.size() >= 4096 && !s_Anims.count({pId, Slot})) s_Anims.clear();
	SAnim &Anim = s_Anims[{pId, Slot}];

	const std::chrono::nanoseconds Now = time_get_nanoseconds();
	const float Dt = Anim.m_Last.count() == 0 ? 0.0f : std::clamp((float)((Now - Anim.m_Last).count() / 1000000000.0), 0.0f, 0.05f);
	Anim.m_Last = Now;

	const float Goal = Target ? 1.0f : 0.0f;
	if(!MenuFx())
		return Anim.m_Value = Goal;

	const float Response = Speed * (std::clamp(g_Config.m_ClZzAnimationSpeed, 25, 200) / 100.0f);
	Anim.m_Value += (Goal - Anim.m_Value) * (1.0f - std::exp(-Dt * Response));
	if(std::abs(Goal - Anim.m_Value) < 0.002f)
		Anim.m_Value = Goal;
	return Anim.m_Value;
}

// Карточка: фон + тонкая акцентная линия сверху
inline void MenuCard(const CUIRect &Rect, float Alpha = 0.25f, float Rounding = 10.0f, float Appear = 1.0f)
{
	Rect.Draw(ColorRGBA(1.0f, 1.0f, 1.0f, Alpha * Appear), IGraphics::CORNER_ALL, Rounding);
	CUIRect Line = Rect;
	Line.HSplitTop(2.0f, &Line, nullptr);
	Line.VMargin(Rounding, &Line);
	Line.Draw(MenuAccent().WithAlpha(0.55f * Appear), IGraphics::CORNER_ALL, 1.0f);
}

#endif