#ifndef ENGINE_SHARED_MIO_HUD_TINT_H
#define ENGINE_SHARED_MIO_HUD_TINT_H
#include <base/color.h>
#include <optional>
namespace MioHudTint
{
inline std::optional<ColorRGBA> g_Color;
class CScope
{
    std::optional<ColorRGBA> m_Previous;
public:
    explicit CScope(std::optional<ColorRGBA> Color):m_Previous(g_Color) { g_Color=Color; }
    ~CScope() { g_Color=m_Previous; }
};
inline ColorRGBA Apply(ColorRGBA Original)
{
    if(g_Color) return ColorRGBA(g_Color->r,g_Color->g,g_Color->b,Original.a*g_Color->a);
    return Original;
}
}
#endif
