#ifndef GAME_CLIENT_PREDICTION_MIO_CORRECTION_SMOOTHING_H
#define GAME_CLIENT_PREDICTION_MIO_CORRECTION_SMOOTHING_H
#include <base/vmath.h>
#include <algorithm>
#include <cmath>
namespace MioCorrection
{
class CSmoother
{
    bool m_Ready=false;
    int m_Id=-1,m_Tick=-1;
    vec2 m_Last=vec2(0,0),m_Offset=vec2(0,0);
public:
    void Reset() { *this=CSmoother{}; }
    vec2 Update(vec2 Target,vec2 ExpectedMotion,float Dt,int Id,int Tick)
    {
        if(!m_Ready || Id!=m_Id || Tick<m_Tick || Tick-m_Tick>10 || distance(Target,m_Last)>128.f || Dt>.1f)
        { Reset();m_Ready=true;m_Id=Id;m_Tick=Tick;m_Last=Target;return Target; }
        const vec2 Correction=Target-m_Last-ExpectedMotion;
        const float Error=length(Correction);
        if(Error>3.f && Error<=64.f) m_Offset-=Correction;
        if(length(m_Offset)>32.f) m_Offset=normalize(m_Offset)*32.f;
        m_Offset*=std::exp(-std::max(0.f,Dt)/.075f);
        m_Last=Target;m_Tick=Tick;
        return Target+m_Offset;
    }
};
}
#endif
