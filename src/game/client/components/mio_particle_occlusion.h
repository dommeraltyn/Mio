#ifndef GAME_CLIENT_COMPONENTS_MIO_PARTICLE_OCCLUSION_H
#define GAME_CLIENT_COMPONENTS_MIO_PARTICLE_OCCLUSION_H
#include <engine/graphics.h>
#include <array>
#include <cmath>

namespace MioParticleOcclusion
{
struct SPolygon { std::array<vec2,16> m_Points{}; int m_Count=0; };
inline SPolygon Cut(const SPolygon &P,int Axis,float Edge,bool Greater)
{
    SPolygon Out;
    if(!P.m_Count) return Out;
    const auto Value=[&](vec2 V){return Axis?V.y:V.x;};
    vec2 A=P.m_Points[P.m_Count-1];
    bool InsideA=Greater?Value(A)>=Edge:Value(A)<=Edge;
    for(int i=0;i<P.m_Count;++i)
    {
        const vec2 B=P.m_Points[i];
        const bool InsideB=Greater?Value(B)>=Edge:Value(B)<=Edge;
        if(InsideA!=InsideB)
        {
            const float T=(Edge-Value(A))/(Value(B)-Value(A));
            Out.m_Points[Out.m_Count++]=A+(B-A)*T;
        }
        if(InsideB) Out.m_Points[Out.m_Count++]=B;
        A=B; InsideA=InsideB;
    }
    return Out;
}
template<class O,class F> inline void Submit(const IGraphics::CFreeformItem &Q,O &&Occluded,F &&Emit)
{
    const SPolygon Original{{vec2(Q.m_X0,Q.m_Y0),vec2(Q.m_X1,Q.m_Y1),vec2(Q.m_X3,Q.m_Y3),vec2(Q.m_X2,Q.m_Y2)},4};
    vec2 Min=Original.m_Points[0],Max=Min;
    for(int i=1;i<4;++i) { const auto P=Original.m_Points[i]; Min.x=std::min(Min.x,P.x); Min.y=std::min(Min.y,P.y); Max.x=std::max(Max.x,P.x); Max.y=std::max(Max.y,P.y); }
    const int X0=int(std::floor(Min.x/32.f)),X1=int(std::floor(Max.x/32.f));
    const int Y0=int(std::floor(Min.y/32.f)),Y1=int(std::floor(Max.y/32.f));
    bool Touches=false;
    for(int Y=Y0;Y<=Y1 && !Touches;++Y) for(int X=X0;X<=X1;++X) if(Occluded(X,Y)) { Touches=true; break; }
    if(!Touches) { Emit(Q); return; }
    // Clip to empty cells, not a binary whole-particle visibility test.
    for(int Y=Y0;Y<=Y1;++Y) for(int X=X0;X<=X1;++X)
    {
        if(Occluded(X,Y)) continue;
        auto P=Cut(Original,0,X*32.f,true);
        P=Cut(P,0,(X+1)*32.f,false); P=Cut(P,1,Y*32.f,true); P=Cut(P,1,(Y+1)*32.f,false);
        for(int i=1;i+1<P.m_Count;++i)
        {
            const vec2 A=P.m_Points[i]-P.m_Points[0],B=P.m_Points[i+1]-P.m_Points[0];
            if(std::abs(A.x*B.y-A.y*B.x)<.00001f) continue;
            Emit(IGraphics::CFreeformItem(P.m_Points[0],P.m_Points[i],P.m_Points[0],P.m_Points[i+1]));
        }
    }
}
}
#endif
