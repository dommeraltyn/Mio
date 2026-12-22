#ifndef GAME_CLIENT_COMPONENTS_MIO_HUD_LAYOUT_H
#define GAME_CLIENT_COMPONENTS_MIO_HUD_LAYOUT_H
#include <algorithm>
#include <cmath>
namespace MioHud
{
// Screen guides have priority over alignment to nearby HUD elements.
inline float SnapCenter(float Position, float Extent)
{
    return std::abs(Position-Extent*.5f)<=10.f ? Extent*.5f : Position;
}
struct SRect { float m_X, m_Y, m_W, m_H, m_Scale; };
inline SRect Fit(float ScreenW, float ScreenH, float X, float Y, float Width, float Height)
{
	const float Scale = std::min({1.0f, std::max(1.0f, ScreenW - 16) / Width, std::max(1.0f, ScreenH - 16) / Height});
	const float W = Width * Scale, H = Height * Scale;
	return {std::clamp(X, 8.0f, std::max(8.0f, ScreenW - W - 8)), std::clamp(Y, 8.0f, std::max(8.0f, ScreenH - H - 8)), W, H, Scale};
}
inline float CatalogScale(float Width)
{
    return std::max(.3f,Width/1190.f*.90f);
}
inline SRect Properties(float W,float H,float X,float Y)
{
    const float S=std::max(.3f,std::min({W/1190.f*.84f,(W-16)/240.f,(H-16)/232.f}));
    const float Width=240*S,Height=232*S;
    return {std::clamp(X,8.f,std::max(8.f,W-Width-8)),std::clamp(Y,8.f,std::max(8.f,H-Height-8)),Width,Height,S};
}
inline SRect AddMenu(float W, float H, float X, float Y)
{
    const float S=CatalogScale(W);
    const float Height=std::min(341.f*S,std::max(1.f,H-32.f));
    return {std::clamp(X*S,8.f,std::max(8.f,W-160.f*S-8.f)),std::clamp(Y*S,5.f,std::max(5.f,H-Height-8.f)),160.f*S,Height,S};
}
}
#endif
