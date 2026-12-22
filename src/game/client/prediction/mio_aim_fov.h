#ifndef GAME_CLIENT_PREDICTION_MIO_AIM_FOV_H
#define GAME_CLIENT_PREDICTION_MIO_AIM_FOV_H
#include <base/vmath.h>
#include <algorithm>
#include <cmath>
namespace MioAimFov
{
// The visible sector and target selection share the real mouse direction.
inline vec2 Direction(vec2 Mouse)
{
    return length(Mouse) > .001f ? normalize(Mouse) : vec2(1,0);
}
inline bool Contains(vec2 Origin, vec2 Target, vec2 Mouse, float HalfAngle)
{
    const vec2 Delta=Target-Origin;
    if(length(Delta)<.001f) return false;
    return std::acos(std::clamp(dot(Direction(Mouse),normalize(Delta)),-1.f,1.f)) <= HalfAngle;
}
inline bool PreserveHookAim(bool Enabled, int Hook) { return Enabled && Hook != 0; }
}
#endif
