#ifndef GAME_CLIENT_COMPONENTS_MIO_SHADER_H
#define GAME_CLIENT_COMPONENTS_MIO_SHADER_H
#include <base/color.h>
#include <engine/graphics.h>
#include <engine/shared/config.h>

inline bool MioShaderTarget(int Id, int Local, bool Enabled)
{
	return g_Config.m_ClMioTeeGlint && Enabled && (!g_Config.m_ClMioShaderSelf || Id == Local);
}
// Draw each sprite with the same fill, silhouette outline and glint as player bodies.
template<typename F>
void MioShaderSprite(IGraphics *pGraphics, float Time, bool Enabled, F Draw)
{
	if(!Enabled) { Draw(1.f); return; }
	const ColorRGBA Outline = color_cast<ColorRGBA>(ColorHSLA(g_Config.m_ClMioShaderOutlineColor, true));
	if(g_Config.m_ClMioShaderOutline)
	{
		if(g_Config.m_ClMioShaderGlow > 0) { pGraphics->SetGlint(-4.f, Outline); Draw(g_Config.m_ClMioShaderGlow / 100.f); }
		pGraphics->SetGlint(-10.f - g_Config.m_ClMioShaderWidth / 100.f, Outline); Draw(1.f);
	}
	pGraphics->SetGlint(g_Config.m_ClMioShaderFill ? -5.f - g_Config.m_ClMioShaderFillAlpha / 100.f : -1.f,
		color_cast<ColorRGBA>(ColorHSLA(g_Config.m_ClMioShaderFillColor, true)));
	Draw(1.f);
	if(g_Config.m_ClMioGlintAlpha > 0)
	{
		ColorRGBA Color = color_cast<ColorRGBA>(ColorHSLA(g_Config.m_ClMioGlintColor, true));
		if(g_Config.m_ClMioGlintStyle > 0) Color.r = -std::max(.001f, Color.r);
		if(g_Config.m_ClMioGlintStyle == 2) Color.g = -std::max(.001f, Color.g);
		pGraphics->SetGlint(Time, Color); Draw(g_Config.m_ClMioGlintAlpha / 100.f);
	}
	pGraphics->SetGlint(-1.f, ColorRGBA(0, 0, 0, 0));
}
#endif
