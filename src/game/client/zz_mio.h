#ifndef GAME_CLIENT_ZZ_THEME_H
#define GAME_CLIENT_ZZ_THEME_H

#include <base/color.h>

#include <algorithm>

struct SZZThemePalette
{
	const char *m_pName;
	ColorRGBA m_Accent;
	ColorRGBA m_AccentAlt;
	ColorRGBA m_Background;
	ColorRGBA m_Panel;
	ColorRGBA m_PanelHover;
	ColorRGBA m_Text;
	ColorRGBA m_TextMuted;
};

inline ColorRGBA ZZThemeLerp(const ColorRGBA &A, const ColorRGBA &B, float Amount)
{
	return ColorRGBA(
		A.r + (B.r - A.r) * Amount,
		A.g + (B.g - A.g) * Amount,
		A.b + (B.b - A.b) * Amount,
		A.a + (B.a - A.a) * Amount);
}

inline SZZThemePalette GetZZThemePalette(int Theme, ColorRGBA CustomAccent = ColorRGBA(0.66f, 0.36f, 0.94f, 1.0f))
{
	switch(std::clamp(Theme, 0, 5))
	{
	case 0:
	{
		CustomAccent.a = 1.0f;
		const ColorRGBA AccentAlt = ZZThemeLerp(CustomAccent, ColorRGBA(1.0f, 1.0f, 1.0f, 1.0f), 0.32f);
		return {"Custom", CustomAccent, AccentAlt, ColorRGBA(CustomAccent.r * 0.055f, CustomAccent.g * 0.055f, CustomAccent.b * 0.055f, 0.0f), ColorRGBA(CustomAccent.r * 0.13f, CustomAccent.g * 0.13f, CustomAccent.b * 0.13f, 1.0f), ColorRGBA(CustomAccent.r * 0.28f, CustomAccent.g * 0.28f, CustomAccent.b * 0.28f, 1.0f), ColorRGBA(0.96f, 0.95f, 0.98f, 1.0f), ColorRGBA(0.76f, 0.74f, 0.80f, 1.0f)};
	}
	case 2:
		return {"Ruby", ColorRGBA(0.80f, 0.19f, 0.32f, 1.0f), ColorRGBA(0.85f, 0.47f, 0.21f, 1.0f), ColorRGBA(0.065f, 0.018f, 0.027f, 0.0f), ColorRGBA(0.11f, 0.03f, 0.04f, 1.0f), ColorRGBA(0.23f, 0.06f, 0.09f, 1.0f), ColorRGBA(1.0f, 0.94f, 0.95f, 1.0f), ColorRGBA(0.84f, 0.72f, 0.74f, 1.0f)};
	case 3:
		return {"Emerald", ColorRGBA(0.13f, 0.68f, 0.47f, 1.0f), ColorRGBA(0.17f, 0.61f, 0.82f, 1.0f), ColorRGBA(0.012f, 0.052f, 0.041f, 0.0f), ColorRGBA(0.021f, 0.089f, 0.068f, 1.0f), ColorRGBA(0.05f, 0.20f, 0.14f, 1.0f), ColorRGBA(0.92f, 1.0f, 0.97f, 1.0f), ColorRGBA(0.68f, 0.84f, 0.77f, 1.0f)};
	case 4:
		return {"Cyber", ColorRGBA(0.09f, 0.66f, 0.83f, 1.0f), ColorRGBA(0.83f, 0.26f, 0.65f, 1.0f), ColorRGBA(0.010f, 0.038f, 0.060f, 0.0f), ColorRGBA(0.017f, 0.0663f, 0.102f, 1.0f), ColorRGBA(0.04f, 0.14f, 0.21f, 1.0f), ColorRGBA(0.92f, 0.98f, 1.0f, 1.0f), ColorRGBA(0.66f, 0.80f, 0.86f, 1.0f)};
	case 5:
		return {"Mono", ColorRGBA(0.66f, 0.70f, 0.75f, 1.0f), ColorRGBA(0.43f, 0.48f, 0.56f, 1.0f), ColorRGBA(0.032f, 0.034f, 0.038f, 0.0f), ColorRGBA(0.064f, 0.068f, 0.077f, 1.0f), ColorRGBA(0.14f, 0.14f, 0.16f, 1.0f), ColorRGBA(0.97f, 0.97f, 0.98f, 1.0f), ColorRGBA(0.73f, 0.75f, 0.79f, 1.0f)};
	case 1:
	default:
		return {"Violet", ColorRGBA(0.56f, 0.31f, 0.80f, 1.0f), ColorRGBA(0.80f, 0.31f, 0.70f, 1.0f), ColorRGBA(0.040f, 0.022f, 0.057f, 0.0f), ColorRGBA(0.0765f, 0.0425f, 0.102f, 1.0f), ColorRGBA(0.17f, 0.09f, 0.23f, 1.0f), ColorRGBA(0.97f, 0.94f, 1.0f, 1.0f), ColorRGBA(0.79f, 0.72f, 0.84f, 1.0f)};
	}
}

#endif