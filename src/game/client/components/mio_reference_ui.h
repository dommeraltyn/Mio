#ifndef GAME_CLIENT_COMPONENTS_MIO_REFERENCE_UI_H
#define GAME_CLIENT_COMPONENTS_MIO_REFERENCE_UI_H

#include <base/color.h>
#include <engine/graphics.h>
#include <engine/shared/config.h>
#include <algorithm>
#include <cmath>

namespace MioReferenceUI
{
// Java reference: category header 14, text inset 2, white text centered
// vertically; screen open/close duration 150 ms. DDNet geometry is scaled
// together to keep the same proportions on framebuffer sizes and both APIs.
constexpr float PanelWidth = 160.f;
constexpr float HeaderHeight = 21.f;
constexpr float RowHeight = 20.f;
constexpr float PanelGap = 1.f;
constexpr float Margin = 14.f;
constexpr float Top = 5.f;
constexpr float FadeSeconds = .150f;
inline ColorRGBA UiColor(int Packed,ColorRGBA Default,bool Custom) { return Custom?color_cast<ColorRGBA>(ColorHSLA(Packed)):Default; }
inline ColorRGBA Body(float A) { return UiColor(g_Config.m_ClMioGuiPanel,ColorRGBA(.24f,.22f,.29f,1),g_Config.m_ClMioGuiCustom).WithAlpha(g_Config.m_ClZzClickGuiGlassAlpha/100.f*A); }
inline ColorRGBA Settings(float A) { return color_cast<ColorRGBA>(ColorHSLA(g_Config.m_ClMioGuiSettingsColor)).WithAlpha(.58f*A); }
inline ColorRGBA Header(float A) { return UiColor(g_Config.m_ClMioGuiHeader,ColorRGBA(.50f,.40f,.66f,1),g_Config.m_ClMioGuiCustom).WithAlpha(g_Config.m_ClMioGuiHeaderOpacity/100.f*A); }
inline ColorRGBA Control(float A) { return Header(1.f).WithAlpha(A); }
inline ColorRGBA Active(float A) {
    const auto Base=Body(A), Accent=UiColor(g_Config.m_ClMioGuiAccent,ColorRGBA(.54f,.43f,.69f,1),g_Config.m_ClMioGuiCustom);
    const float Mix=.55f+.45f*g_Config.m_ClMioGuiSelectionOpacity/60.f;
    return ColorRGBA(Base.r+(Accent.r-Base.r)*Mix,Base.g+(Accent.g-Base.g)*Mix,Base.b+(Accent.b-Base.b)*Mix,Base.a+(A-Base.a)*g_Config.m_ClMioGuiSelectionOpacity/100.f);
}
inline ColorRGBA Text(float A) { return UiColor(g_Config.m_ClMioGuiText,ColorRGBA(.96f,.95f,.98f,1),g_Config.m_ClMioGuiCustom).WithAlpha(A); }
inline ColorRGBA ActiveText(float A) { return color_cast<ColorRGBA>(ColorHSLA(g_Config.m_ClMioGuiActiveText)).WithAlpha(A); }
inline ColorRGBA Edge(float A) { return (g_Config.m_ClMioGuiBorderLinked?Header(1):color_cast<ColorRGBA>(ColorHSLA(g_Config.m_ClMioGuiBorderColor))).WithAlpha(g_Config.m_ClMioGuiBorders?A:0.f); }
inline ColorRGBA Divider(float A) { return ColorRGBA(.10f,.09f,.12f,.45f*A); }
inline float FitScale(float W) { return W/1190.f; }
inline float Fade(float Current,bool Open,float Dt,float Speed=1.f)
{
    const float Step=std::max(0.f,Dt)*std::max(.125f,Speed)/FadeSeconds;
    return std::clamp(Current+(Open?Step:-Step),0.f,1.f);
}
inline float Ease(float T) { return T*T*(3.f-2.f*T); }
inline void Stroke(IGraphics *p,float X,float Y,float W,float H,float B,ColorRGBA Color)
{
    B=std::min({B*g_Config.m_ClMioGuiBorderWidth/100.f,W*.5f,H*.5f});
    if(B<=0 || Color.a<=0) return;
    const float R=g_Config.m_ClMioGuiRounded?std::clamp(float(g_Config.m_ClMioGuiRadius),0.f,std::min(W,H)*.5f):0.f;
    if(R>0.f) {
        constexpr int Steps=8, Count=4*(Steps+1);
        vec2 Outer[Count],Inner[Count];
        const float InnerR=std::max(0.f,R-B);
        for(int Corner=0;Corner<4;++Corner) for(int n=0;n<=Steps;++n) {
            const float Angle=(-.5f+Corner*.5f+n*.5f/Steps)*pi;
            const bool Right=Corner<2, Bottom=Corner==1 || Corner==2;
            const vec2 C(X+(Right?W-R:R),Y+(Bottom?H-R:R));
            const vec2 I(X+B+(Right?W-2*B-InnerR:InnerR),Y+B+(Bottom?H-2*B-InnerR:InnerR));
            const vec2 D=direction(Angle); const int Index=Corner*(Steps+1)+n;
            Outer[Index]=C+D*R; Inner[Index]=I+D*InnerR;
        }
        p->TextureClear(); p->QuadsBegin(); p->SetColor(Color);
        for(int n=0;n<Count;++n) { const int Next=(n+1)%Count;
            IGraphics::CFreeformItem Quad(Outer[n],Outer[Next],Inner[n],Inner[Next]);
            p->QuadsDrawFreeform(&Quad,1);
        }
        p->QuadsEnd(); return;
    }
    p->DrawRect(X,Y,W,B,Color,0,0);
    p->DrawRect(X,Y+H-B,W,B,Color,0,0);
    p->DrawRect(X,Y+B,B,H-2*B,Color,0,0);
    p->DrawRect(X+W-B,Y+B,B,H-2*B,Color,0,0);
}
inline void Surface(IGraphics *p,float X,float Y,float W,float H,ColorRGBA Fill,float Border,ColorRGBA EdgeColor)
{
    p->BlendNormal();
    p->TextureClear();
    if(W<=0 || H<=0) return;
    if(Fill.a>0) p->DrawRect(X,Y,W,H,Fill,g_Config.m_ClMioGuiRounded?IGraphics::CORNER_ALL:0,g_Config.m_ClMioGuiRounded?g_Config.m_ClMioGuiRadius:0);
    Stroke(p,X,Y,W,H,Border,EdgeColor);
}
inline void Aero(IGraphics *p,float X,float Y,float W,float H,float A)
{
    if(!g_Config.m_ClMioGuiAero) return;
    const float Opacity=g_Config.m_ClMioGuiAeroOpacity/100.f*A;
    p->DrawRect4(X,Y,W,H*.5f,ColorRGBA(1,1,1,Opacity),ColorRGBA(1,1,1,Opacity),ColorRGBA(1,1,1,0),ColorRGBA(1,1,1,0),0,0);
}
inline void Window(IGraphics *p,float X,float Y,float W,float H,float HeaderH,float Border,float A)
{
    p->BlendNormal(); p->TextureClear();
    const float Radius=g_Config.m_ClMioGuiRounded?g_Config.m_ClMioGuiRadius:0.f;
    p->DrawRect(X,Y,W,HeaderH,Header(A),H>HeaderH?IGraphics::CORNER_T:IGraphics::CORNER_ALL,Radius);
    if(H>HeaderH) p->DrawRect(X,Y+HeaderH,W,H-HeaderH,Body(A),IGraphics::CORNER_B,Radius);
    Aero(p,X,Y,W,HeaderH,A);
    Stroke(p,X,Y,W,H,Border,Edge(A));
}
inline void Expand(IGraphics *p,float X,float Y,bool Open,float Scale,float Alpha)
{
    if(!g_Config.m_ClMioGuiGear) return;
    p->TextureClear();
    const ColorRGBA C(1,1,1,Alpha);
    const float B=2.f/std::max(.01f,Scale), L=8.f;
    p->DrawRect(X-L*.5f,Y-B*.5f,L,B,C,0,0);
    if(!Open) p->DrawRect(X-B*.5f,Y-L*.5f,B,L,C,0,0);
}
}
#endif
