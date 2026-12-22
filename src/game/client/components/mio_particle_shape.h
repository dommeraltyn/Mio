#ifndef GAME_CLIENT_COMPONENTS_MIO_PARTICLE_SHAPE_H
#define GAME_CLIENT_COMPONENTS_MIO_PARTICLE_SHAPE_H
#include <engine/graphics.h>
#include <base/math.h>
// Caller owns a single untextured quad batch for the whole particle pass.
template<class F> inline void MioParticleGeometry(vec2 Pos,float Size,int Shape,float Rotation,F &&Emit)
{
    if(Shape == 5)
    {
        struct SPoint { float x, y, z; };
        const auto Rotate = [&](SPoint P) {
            const float AX=Rotation*.43f, AY=Rotation*.55f, AZ=Rotation*.31f;
            const float Y=P.y*std::cos(AX)-P.z*std::sin(AX), Z=P.y*std::sin(AX)+P.z*std::cos(AX);
            const float X=P.x*std::cos(AY)+Z*std::sin(AY), Z2=-P.x*std::sin(AY)+Z*std::cos(AY);
            return SPoint{X*std::cos(AZ)-Y*std::sin(AZ),X*std::sin(AZ)+Y*std::cos(AZ),Z2};
        };
        vec2 Points[8];
        for(int i=0;i<8;++i)
        {
            const auto P=Rotate({(i&1)?.5f:-.5f,(i&2)?.5f:-.5f,(i&4)?.5f:-.5f});
            Points[i]=Pos+vec2(P.x,P.y)*Size;
        }
        const float Width=std::clamp(Size*.055f,.65f,1.25f);
        for(int i=0;i<8;++i) for(int Bit:{1,2,4})
        {
            if(i&Bit) continue;
            const vec2 From=Points[i], To=Points[i|Bit], Delta=To-From;
            if(length(Delta)<.001f) continue;
            const vec2 N=normalize(vec2(-Delta.y,Delta.x))*Width*.5f;
            IGraphics::CFreeformItem Edge(From-N,To-N,From+N,To+N);
            Emit(Edge);
        }

    }
    else if(Shape == 3 || Shape == 4) {
        const int N = Shape == 3 ? 10 : 24;
        auto Point = [&](int Index) {
            const float A = Index * 2.f * pi / N;
            vec2 P;
            if(Shape == 3) P = direction(A - pi / 2.f) * Size * (Index % 2 ? .23f : .6f);
            else { const float S = std::sin(A); P = vec2(16.f*S*S*S, -(13.f*std::cos(A)-5.f*std::cos(2*A)-2.f*std::cos(3*A)-std::cos(4*A))) * (Size / 30.f); }
            return Pos + vec2(P.x*std::cos(Rotation)-P.y*std::sin(Rotation), P.x*std::sin(Rotation)+P.y*std::cos(Rotation));
        };
        for(int i = 0; i < N; ++i) { IGraphics::CFreeformItem Triangle(Pos, Point(i), Pos, Point((i+1)%N)); Emit(Triangle); }
    }
    else if(Shape==0) for(int i=0;i<16;++i)
    {
        const vec2 A=Pos+direction(i*2.f*pi/16.f)*Size*.5f;
        const vec2 B=Pos+direction((i+1)*2.f*pi/16.f)*Size*.5f;
        Emit(IGraphics::CFreeformItem(Pos,A,Pos,B));
    }
    else if(Shape==2) {
        const vec2 U=direction(Rotation)*Size*.65f,V=vec2(-U.y,U.x)*.6f;
        IGraphics::CFreeformItem Diamond(Pos-U,Pos+V,Pos-V,Pos+U);
        Emit(Diamond);
    } else {
        const auto Rect=[&](float W,float H) {
            const vec2 U=direction(Rotation)*W*.5f, V=vec2(-std::sin(Rotation),std::cos(Rotation))*H*.5f;
            Emit(IGraphics::CFreeformItem(Pos-U-V,Pos+U-V,Pos-U+V,Pos+U+V));
        };
        if(Shape==1) Rect(Size,Size);
        else { Rect(Size*1.5f,Size*.22f); Rect(Size*.22f,Size*1.5f); }
    }
}
inline void MioParticleShape(IGraphics *pGraphics,vec2 Pos,float Size,int Shape,float Rotation,ColorRGBA Color=ColorRGBA(1,1,1,1))
{
    if(Shape==5) pGraphics->SetColor(Color);
    MioParticleGeometry(Pos,Size,Shape,Rotation,[&](const IGraphics::CFreeformItem &Q){pGraphics->QuadsDrawFreeform(&Q,1);});
}
#endif
