#ifndef GAME_CLIENT_ZZ_GLASS_H
#define GAME_CLIENT_ZZ_GLASS_H

// Mio render pack 1: helpers around IGraphics backdrop effects
// (real blur, liquid glass, bloom). Every helper returns false when the
// effect is not available so callers can fall back to the old flat drawing.

#include <base/color.h>
#include <base/time.h>

#include <engine/graphics.h>
#include <engine/shared/config.h>

#include <algorithm>
#include <cmath>

namespace ZZGlass
{
// true when the current backend can render real backdrop effects
inline bool Supported(IGraphics *pGraphics)
{
	return pGraphics != nullptr && pGraphics->IsBackdropSupported();
}

// true when liquid glass should be used (supported + enabled by the user)
inline bool Active(IGraphics *pGraphics)
{
	return g_Config.m_ClZzGlassShader != 0 && Supported(pGraphics);
}

inline float Time()
{
	return (float)std::fmod((double)time_get() / (double)time_freq(), 3600.0);
}

// StrengthPct 0..100 -> number of dual kawase passes and sample spread
inline int BlurPasses(int StrengthPct)
{
	return std::clamp(1 + StrengthPct / 70, 1, 2);
}

inline float BlurSpread(int StrengthPct)
{
	return 0.35f + std::clamp(StrengthPct, 0, 100) / 100.0f * 0.8f;
}

// grab what has been rendered so far and blur it; must be called before Draw*()
inline bool Capture(IGraphics *pGraphics, int StrengthPct)
{
	if(!g_Config.m_ClZzVisualBlur || !Supported(pGraphics))
		return false;
	pGraphics->BackdropCapture(BlurPasses(StrengthPct), BlurSpread(StrengthPct));
	return true;
}

// Glass and droplets sample only the sharp backdrop; skip the blur pyramid.
inline bool CaptureSharp(IGraphics *pGraphics)
{
	if(!Supported(pGraphics))
		return false;
	pGraphics->BackdropCapture(0, 0.0f);
	return true;
}

// default liquid glass look, tuned by the cl_zz_glass_* settings
inline IGraphics::SBackdropRect Style(float X, float Y, float W, float H, float Rounding, int Corners, float Opacity)
{
	IGraphics::SBackdropRect Rect;
	Rect.m_X = X;
	Rect.m_Y = Y;
	Rect.m_W = W;
	Rect.m_H = H;
	Rect.m_Rounding = Rounding;
	Rect.m_Corners = Corners;
	Rect.m_Opacity = std::clamp(Opacity, 0.0f, 1.0f);
	Rect.m_BlurMix = g_Config.m_ClZzVisualBlur && g_Config.m_ClMioBlurArea == 1 ? .85f : 0.f;
	Rect.m_Saturation = 1.0f;
	Rect.m_Brightness = 1.0f;
	Rect.m_Tint = ColorRGBA(1.0f, 1.0f, 1.0f, 0.06f);
	Rect.m_Refraction = std::clamp(g_Config.m_ClZzGlassRefraction / 100.0f, 0.0f, 1.0f) * 1.25f;
	Rect.m_Chromatic = std::clamp(g_Config.m_ClZzGlassChromatic / 100.0f, 0.0f, 1.0f);
	Rect.m_RimLight = std::clamp(g_Config.m_ClZzGlassRim / 100.0f, 0.0f, 1.0f);
	Rect.m_BorderColor = ColorRGBA(1.0f, 1.0f, 1.0f, 0.10f);
	Rect.m_BorderWidth = 1.0f;
	Rect.m_Time = Time();
	return Rect;
}

inline bool Draw(IGraphics *pGraphics, const IGraphics::SBackdropRect &Rect)
{
	if(!Active(pGraphics))
		return false;
	pGraphics->DrawBackdropRect(Rect);
	return true;
}

inline bool DrawGlass(IGraphics *pGraphics, float X, float Y, float W, float H, float Rounding, int Corners, float Opacity, ColorRGBA Tint = ColorRGBA(1.0f, 1.0f, 1.0f, 0.06f))
{
	if(!Active(pGraphics) || Opacity <= 0.0f || W <= 0.0f || H <= 0.0f)
		return false;
	IGraphics::SBackdropRect Rect = Style(X, Y, W, H, Rounding, Corners, Opacity);
	Rect.m_Tint = Tint;
	return Draw(pGraphics, Rect);
}

// blurred copy of the whole screen (used behind the ClickGUI). Does not need cl_zz_glass_shader.
inline bool DrawFullscreenBlur(IGraphics *pGraphics, float ScreenW, float ScreenH, float Opacity)
{
	if(!g_Config.m_ClZzVisualBlur || !Supported(pGraphics) || Opacity <= 0.0f)
		return false;
	IGraphics::SBackdropRect Rect;
	Rect.m_X = 0.0f;
	Rect.m_Y = 0.0f;
	Rect.m_W = ScreenW;
	Rect.m_H = ScreenH;
	Rect.m_Rounding = 0.0f;
	Rect.m_Corners = IGraphics::CORNER_NONE;
	Rect.m_Opacity = std::clamp(Opacity, 0.0f, 1.0f);
	Rect.m_BlurMix = 0.65f;
	Rect.m_Saturation = 1.0f;
	Rect.m_Brightness = 1.0f;
	Rect.m_Tint = ColorRGBA(0, 0, 0, 0);
	pGraphics->DrawBackdropRect(Rect);
	return true;
}

// The capture is shared by all panels; this path also works with glass disabled.
inline bool DrawPanelBlur(IGraphics *pGraphics, float X, float Y, float W, float H, float Alpha)
{
    if(((!g_Config.m_ClZzVisualBlur || g_Config.m_ClMioBlurArea != 1) && !Active(pGraphics)) || !Supported(pGraphics) || Alpha <= 0.f)
        return false;
    IGraphics::SBackdropRect Rect;
    Rect.m_X = X; Rect.m_Y = Y; Rect.m_W = W; Rect.m_H = H;
    Rect.m_Rounding = 0.f;
    Rect.m_Corners = IGraphics::CORNER_ALL;
    Rect.m_Opacity = Alpha;
    Rect.m_BlurMix = g_Config.m_ClZzVisualBlur ? .65f : 0.f;
    Rect.m_Brightness=1.f; Rect.m_Saturation=1.f;
    Rect.m_BorderWidth=0.f; Rect.m_RimLight=0.f;
    if(Active(pGraphics))
    {
        Rect.m_Refraction=std::clamp(g_Config.m_ClZzGlassRefraction/100.f,0.f,1.f)*1.25f;
        Rect.m_Chromatic=std::clamp(g_Config.m_ClZzGlassChromatic/100.f,0.f,1.f);
        Rect.m_Time=Time();
    }
    pGraphics->BlendNormal();
    Rect.m_Tint = ColorRGBA(0, 0, 0, 0);
    pGraphics->DrawBackdropRect(Rect);
    return true;
}

// bloom over everything rendered so far
inline bool ApplyBloom(IGraphics *pGraphics)
{
	if(g_Config.m_ClZzBloom == 0 || g_Config.m_ClZzBloomIntensity <= 0 || !Supported(pGraphics))
		return false;
	pGraphics->ApplyBloom(g_Config.m_ClZzBloomThreshold / 100.0f, g_Config.m_ClZzBloomIntensity / 100.0f, g_Config.m_ClZzBloomPasses);
	return true;
}
} // namespace ZZGlass

#endif
