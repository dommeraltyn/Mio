#ifndef ENGINE_CLIENT_MIO_TIMER_H
#define ENGINE_CLIENT_MIO_TIMER_H
#include <algorithm>
namespace MioTimer
{
inline float Rate(bool Enabled, int Mode, int Speed)
{
    return Enabled && Mode == 0 ? std::clamp(Speed,25,300)/100.f : 1.f;
}
inline int Margin(int Base, bool Enabled, int Mode, int Speed)
{
    // Continuous acceleration is applied in local physics, not as future input lead.
    return Base;
}
}
#endif
