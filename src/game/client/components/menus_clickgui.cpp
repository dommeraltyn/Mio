/* (c) DDNet bots mod. ClickGUI: opens with the Insert key and contains all the bots. */
// This file is compiled as part of menus_settings.cpp (see the #include at the end of that file).
// Do NOT add it to CMakeLists.txt.
#include "jungle_theme.h"
#include "menus.h"
#include "mio_gate.h"

#include <base/str.h>

#include <engine/font_icons.h>
#include <engine/keys.h>
#include <engine/shared/config.h>
#include <engine/textrender.h>

#include <game/client/gameclient.h>
#include <game/client/ui.h>
#include <game/client/ui_scrollregion.h>
#include <game/client/zz_glass.h>

#include <algorithm>
#include <cmath>

bool CMenus::CanOpenClickGui()
{
	return !MioLocked();
}

void CMenus::SetClickGuiActive(bool Active)
{
	if(Active && !CanOpenClickGui())
		Active = false;
	if(Active == m_ClickGuiActive)
		return;

	Ui()->SetHotItem(nullptr);
	Ui()->SetActiveItem(nullptr);
	m_ClickGuiActive = Active;
	m_ClickGuiOpenTime = Client()->LocalTime();
	m_ClickGuiIndicatorY = -1.0f;
	m_FentPickMode = false;

	// release all held keys: while the ClickGUI is open it eats the input, so a key that is
	// released in the meantime would otherwise stay pressed forever
	if(Client()->State() == IClient::STATE_ONLINE)
		GameClient()->OnRelease();

	if(!Active && !GameClient()->m_GameConsole.IsActive())
		Input()->MouseModeRelative();
	else if(Active && !GameClient()->m_GameConsole.IsActive())
	{
		Input()->MouseModeRelative();
		const vec2 WindowCenter((float)Graphics()->WindowWidth() * 0.5f, (float)Graphics()->WindowHeight() * 0.5f);
		Ui()->SetMousePos(WindowCenter);
	}

	if(g_Config.m_ClZzClickGuiStyle == 1)
		g_Config.m_ClZzClickGui = Active ? 1 : 0;
}

bool CMenus::ClickGuiModuleEnabled(int Module)
{
	switch(Module)
	{
	case CLICKGUI_COMBAT: return g_Config.m_ClZzAimbotEnabled != 0;
	case CLICKGUI_MOVEMENT: return (g_Config.m_ClZzAvoidEnabled || g_Config.m_ClZzWFlyEnabled || g_Config.m_ClZzTripleFly || g_Config.m_ClZzPseudoFlyEnabled);
	case CLICKGUI_RENDER: return (g_Config.m_ClZzEspEnabled || MioPremiumFeature(g_Config.m_ClZzWeaponGlow) || g_Config.m_ClZzChatBubbles);
	case CLICKGUI_AUTOUNFREEZE: return g_Config.m_ClUnfreezeBot != 0;
	case CLICKGUI_TAS: return GameClient()->m_Tas.State() != CTas::STATE_OFF;
	case CLICKGUI_FENTBOT: return GameClient()->m_FentBot.IsBusy();
	case CLICKGUI_MISC: return (g_Config.m_ClUnfreezeBot || g_Config.m_ClZzHammerGun || MioPremiumFeature(g_Config.m_ClZzCompanionEnabled));
	case CLICKGUI_VISUAL: return (g_Config.m_ClMioFakePing != 0);
	case CLICKGUI_THEMES: return (g_Config.m_ClJungleTheme != 0 || g_Config.m_ClZzTheme != 0);
	}
	return false;
}

int *CMenus::ClickGuiModuleConfig(int Module)
{
	switch(Module)
	{
	case CLICKGUI_COMBAT: return &g_Config.m_ClZzAimbotEnabled;
	case CLICKGUI_MOVEMENT: return &g_Config.m_ClZzAvoidEnabled;
	case CLICKGUI_RENDER: return &g_Config.m_ClZzEspEnabled;
	case CLICKGUI_AUTOUNFREEZE: return &g_Config.m_ClUnfreezeBot;
	case CLICKGUI_MISC: return &g_Config.m_ClUnfreezeBot;
	case CLICKGUI_VISUAL: return &g_Config.m_ClMioFakePing;
	case CLICKGUI_THEMES: return &g_Config.m_ClJungleTheme;
	}
	return nullptr; // TAS / FentBot have no simple on/off config, they are controlled from their pages
}

void CMenus::RenderClickGuiFrame()
{
	Ui()->StartCheck();
	UpdateColors();
	ms_ColorTabbarInactive = ms_ColorTabbarInactiveIngame;
	ms_ColorTabbarActive = ms_ColorTabbarActiveIngame;
	ms_ColorTabbarHover = ms_ColorTabbarHoverIngame;

	Ui()->MapScreen();
	Ui()->Update();
	Ui()->SetMouseSlow(false);

	RenderClickGui(*Ui()->Screen());
	CUi::ms_ClickGuiStyle = true; // popups (dropdowns) of the pages in the same look
	Ui()->RenderPopupMenus();
	CUi::ms_ClickGuiStyle = false;

	RenderTools()->RenderCursor(Ui()->MousePos(), 24.0f);

	if(Ui()->ConsumeHotkey(CUi::HOTKEY_ESCAPE))
		SetClickGuiActive(false);

	Ui()->FinishCheck();
	Ui()->ClearHotkeys();
}

ColorRGBA CMenus::ClickGuiAccentColor(int Index, float Time)
{
    if(g_Config.m_ClMioGuiCustom) return color_cast<ColorRGBA>(ColorHSLA(g_Config.m_ClMioGuiAccent));
	static const ColorRGBA s_aAccents[] = {
		ColorRGBA(0.56f, 0.90f, 0.30f, 1.0f), // jungle (lime leaves)
		ColorRGBA(0.26f, 0.86f, 0.74f, 1.0f), // lagoon
		ColorRGBA(0.42f, 0.70f, 0.30f, 1.0f), // moss
		ColorRGBA(1.0f, 0.45f, 0.70f, 1.0f), // orchid
		ColorRGBA(1.0f, 0.68f, 0.26f, 1.0f), // mango
		ColorRGBA(1.0f, 0.40f, 0.32f, 1.0f), // hibiscus
		ColorRGBA(0.80f, 0.56f, 1.0f, 1.0f), // lotus
	};
	if(Index == 7) // rainbow
		return color_cast<ColorRGBA>(ColorHSLA(std::fmod(Time * 0.06f, 1.0f), 0.75f, 0.68f, 1.0f));
	if(Index >= 0 && Index < 7)
		return s_aAccents[Index];
	return s_aAccents[0];
}

static void ClickGuiCircle(float x, float y, float r, ColorRGBA Color)
{
	CUIRect Rect;
	Rect.x = x - r;
	Rect.y = y - r;
	Rect.w = Rect.h = 2.0f * r;
	Rect.Draw(Color, IGraphics::CORNER_ALL, r);
}

void CMenus::RenderClickGuiBackdrop(const CUIRect &Screen, float Fade, const CUIRect *pAvoid, int NumAvoid)
{
	const bool JungleStyle = g_Config.m_ClJungleTheme != 0;
	const int Decor = g_Config.m_ClClickGuiDecorStyle;

	// Mio: real background blur (only the world behind the GUI is blurred, the GUI stays sharp)
	{
		bool Captured = false;
		if(g_Config.m_ClZzVisualBlur != 0 && Fade > 0.0f)
		{
			Captured = ZZGlass::Capture(Graphics(), g_Config.m_ClZzVisualBlurStrength);
			if(Captured && g_Config.m_ClMioBlurArea == 0)
				ZZGlass::DrawFullscreenBlur(Graphics(), Screen.x + Screen.w, Screen.y + Screen.h, Fade);
			else if(!Captured && g_Config.m_ClMioBlurArea == 0)
				Screen.Draw(ColorRGBA(0.01f, 0.01f, 0.03f, std::clamp(g_Config.m_ClZzVisualBlurStrength / 100.0f, 0.0f, 0.6f) * Fade), IGraphics::CORNER_NONE, 0.0f);
		}
		if(!Captured && Fade > 0.0f && ZZGlass::Active(Graphics()))
			ZZGlass::CaptureSharp(Graphics());
	}

	for(int i = 0; i < NumAvoid; ++i)
		ZZGlass::DrawPanelBlur(Graphics(), pAvoid[i].x, pAvoid[i].y, pAvoid[i].w, pAvoid[i].h, Fade);

	if(g_Config.m_ClClickGuiDim)
	{
		if(JungleStyle)
		{
			  if(Decor == 1) // Liquid Glass: sleek frosted glass vignette dim
				Screen.Draw4(ColorRGBA(0.02f, 0.04f, 0.08f, 0.45f * Fade), ColorRGBA(0.03f, 0.05f, 0.10f, 0.45f * Fade), ColorRGBA(0.01f, 0.015f, 0.03f, 0.60f * Fade), ColorRGBA(0.01f, 0.02f, 0.04f, 0.60f * Fade), IGraphics::CORNER_NONE, 0.0f);
			else
				Screen.Draw4(ColorRGBA(0.0f, 0.06f, 0.02f, 0.42f * Fade), ColorRGBA(0.0f, 0.06f, 0.02f, 0.42f * Fade), ColorRGBA(0.0f, 0.02f, 0.0f, 0.55f * Fade), ColorRGBA(0.0f, 0.02f, 0.0f, 0.55f * Fade), IGraphics::CORNER_NONE, 0.0f);
		}
		else
			Screen.Draw(ColorRGBA(0.0f, 0.0f, 0.02f, 0.30f * Fade), IGraphics::CORNER_NONE, 0.0f);
	}
	if(JungleStyle)
	{
		const int Decor = g_Config.m_ClClickGuiDecorStyle;
		const float JTime = Client()->LocalTime();
		IGraphics *pG = Graphics();
		if(Decor != 1) // Liquid Glass doesn't need jungle light rays
		{
			Jungle::Begin(pG);
			Jungle::LightRays(pG, Screen.x, Screen.y, Screen.w, Screen.h, JTime, Fade * 0.8f);
			Jungle::End(pG);
		}
		if(Decor == 0) // Only in Jungle do we draw hanging lianas and tropical foreground
		{
			Jungle::SceneLianas(pG, Screen.x, Screen.y, Screen.w, Screen.h, JTime, Fade, 0.55f);
			Jungle::SceneForeground(pG, Screen.x, Screen.y, Screen.w, Screen.h, JTime, Fade, 0.7f);
		}
		if(g_Config.m_ClClickGuiParticles)
			Jungle::SceneAmbient(pG, Screen.x, Screen.y, Screen.w, Screen.h, JTime, Fade, 34, 16, Decor);
		return;
	}
	if(!g_Config.m_ClClickGuiParticles)
		return;

	// glowing rings floating slowly upwards
	const float Time = Client()->LocalTime();
	const ColorRGBA Accent = CUi::ms_ClickGuiAccent;
	for(int i = 0; i < 34; i++)
	{
		const float Seed1 = std::fmod(std::sin(i * 12.9898f) * 43758.5453f, 1.0f);
		const float Seed2 = std::fmod(std::sin(i * 78.233f) * 12543.123f, 1.0f);
		const float r1 = std::fabs(Seed1), r2 = std::fabs(Seed2);
		const float Speed = 6.0f + r2 * 14.0f;
		const float x = Screen.x + r1 * Screen.w + std::sin(Time * (0.3f + r2 * 0.4f) + i) * 18.0f;
		const float y = Screen.y + Screen.h - std::fmod(Time * Speed + r2 * Screen.h * 1.3f, Screen.h + 40.0f) + 20.0f;
		const float Radius = 3.0f + r2 * 5.0f;
		const float Pulse = 0.65f + 0.35f * std::sin(Time * 2.0f + i * 1.7f);
		bool Hidden = false; // not behind the panels
		for(int k = 0; k < NumAvoid && !Hidden; k++)
			Hidden = x > pAvoid[k].x - 12.0f && x < pAvoid[k].x + pAvoid[k].w + 12.0f && y > pAvoid[k].y - 12.0f && y < pAvoid[k].y + pAvoid[k].h + 12.0f;
		if(Hidden)
			continue;
		ClickGuiCircle(x, y, Radius + 4.0f, Accent.WithAlpha(0.07f * Fade * Pulse));
		ClickGuiCircle(x, y, Radius, Accent.WithAlpha(0.75f * Fade * Pulse));
		ClickGuiCircle(x, y, Radius - 1.6f, ColorRGBA(0.04f, 0.04f, 0.08f, 0.85f * Fade));
	}
}

// ---------------------------------------------------------------------------------------------
// page kit: header, status line, cards, switches, sliders, choices. Everything is measured, long
// text is wrapped or ends with "...", and the body scrolls inside the window.
// ---------------------------------------------------------------------------------------------

static ColorRGBA s_ClickGuiTextColor(0.92f, 0.98f, 0.88f, 1.0f); // jungle: warm leaf white
static ColorRGBA s_ClickGuiDimColor(0.60f, 0.72f, 0.58f, 1.0f); // jungle: moss grey

static ColorRGBA ClickGuiMix(const ColorRGBA &A, const ColorRGBA &B, float t)
{
	return ColorRGBA(A.r + (B.r - A.r) * t, A.g + (B.g - A.g) * t, A.b + (B.b - A.b) * t, A.a + (B.a - A.a) * t);
}

void CMenus::ClickGuiUse(const CUIRect &Rect)
{
	m_ClickGuiContentBottom = std::max(m_ClickGuiContentBottom, Rect.y + Rect.h);
}

float CMenus::ClickGuiTextHeight(const char *pText, float Size, float Width)
{
	if(!pText || !pText[0])
		return 0.0f;
	return TextRender()->TextBoundingBox(Size, pText, -1, std::max(Width, 10.0f)).m_H;
}

void CMenus::ClickGuiLabel(const CUIRect &Rect, const char *pText, float Size, ColorRGBA Color, int Align)
{
	// one line: shrinks a little, then ends with "..." - never leaves its rect
	SLabelProperties Props;
	Props.m_MaxWidth = Rect.w;
	Props.m_EllipsisAtEnd = true;
	Props.m_MinimumFontSize = std::max(5.0f, Size - 1.5f);
	TextRender()->TextColor(Color);
	Ui()->DoLabel(&Rect, pText, Size, Align, Props);
	TextRender()->TextColor(TextRender()->DefaultTextColor());
}

void CMenus::ClickGuiText(CUIRect *pView, const char *pText, float Size)
{
	// wrapped text (as many lines as it needs)
	CUIRect Rect;
	pView->HSplitTop(ClickGuiTextHeight(pText, Size, pView->w) + 3.0f, &Rect, pView);
	SLabelProperties Props;
	Props.m_MaxWidth = Rect.w;
	Props.m_EnableWidthCheck = false;
	TextRender()->TextColor(s_ClickGuiDimColor);
	Ui()->DoLabel(&Rect, pText, Size, TEXTALIGN_TL, Props);
	TextRender()->TextColor(TextRender()->DefaultTextColor());
	ClickGuiUse(Rect);
}

void CMenus::ClickGuiDrawModuleIcon(int Module, const CUIRect &Rect, float Size, ColorRGBA Color)
{
	static const char *s_apIcons[CLICKGUI_NUM_MODULES + 1] = {
		FontIcon::STAR, // Combat
		FontIcon::FORWARD_FAST, // Movement
		FontIcon::EYE, // Render
		FontIcon::HEART, // AutoUnfreeze
		FontIcon::FILM, // TAS
		FontIcon::MAP, // FentBot
		FontIcon::FLASK, // Misc
		FontIcon::IMAGE, // Visual
		FontIcon::EYE_DROPPER, // Themes
		FontIcon::GEAR, // Client
		FontIcon::GEAR, // settings
	};
	if(Module < 0 || Module > CLICKGUI_NUM_MODULES || !s_apIcons[Module])
		return;
	TextRender()->SetFontPreset(EFontPreset::ICON_FONT);
	TextRender()->SetRenderFlags(ETextRenderFlags::TEXT_RENDER_FLAG_ONLY_ADVANCE_WIDTH | ETextRenderFlags::TEXT_RENDER_FLAG_NO_X_BEARING | ETextRenderFlags::TEXT_RENDER_FLAG_NO_Y_BEARING | ETextRenderFlags::TEXT_RENDER_FLAG_NO_PIXEL_ALIGNMENT | ETextRenderFlags::TEXT_RENDER_FLAG_NO_OVERSIZE);
	TextRender()->TextColor(Color);
	Ui()->DoLabel(&Rect, s_apIcons[Module], Size, TEXTALIGN_MC);
	TextRender()->SetRenderFlags(0);
	TextRender()->SetFontPreset(EFontPreset::DEFAULT_FONT);
	TextRender()->TextColor(TextRender()->DefaultTextColor());
}

void CMenus::ClickGuiHeader(CUIRect *pView, int Module, const char *pTitle, const char *pDesc, int *pEnable)
{
	(void)pEnable;
	const ColorRGBA Accent = CUi::ms_ClickGuiAccent;
	CUIRect Head = *pView;
	Head.VSplitRight(30.0f, &Head, nullptr); // the close button of the window lives there

	CUIRect Icon, Text;
	const float IconSize = 36.0f;
	Head.VSplitLeft(IconSize, &Icon, &Text);
	Text.VSplitLeft(10.0f, nullptr, &Text);

	const float DescH = (pDesc && pDesc[0]) ? ClickGuiTextHeight(pDesc, 10.0f, Text.w) : 0.0f;
	const float H = std::max(IconSize, (pDesc && pDesc[0]) ? 22.0f + DescH : 24.0f);
    if(g_Config.m_ClMioGuiCustom) { CUIRect Back = Head; Back.h = H; Back.Draw(color_cast<ColorRGBA>(ColorHSLA(g_Config.m_ClMioGuiHeader)).WithAlpha(.9f), IGraphics::CORNER_ALL, 5.f); }

	// icon tile
	Icon.h = IconSize;
	if(g_Config.m_ClJungleTheme)
	{
		CUIRect IconRing;
		Icon.Margin(-1.0f, &IconRing);
		IconRing.Draw(Accent.WithAlpha(0.45f), IGraphics::CORNER_ALL, 11.0f);
		Icon.Draw4(Jungle::Mix(Accent, Jungle::LEAF_DARK, 0.55f).WithAlpha(0.9f), Jungle::Mix(Accent, Jungle::LEAF_DARK, 0.65f).WithAlpha(0.9f), Jungle::A(Jungle::LEAF_DARK, 0.95f), Jungle::Mix(Accent, Jungle::LEAF_DARK, 0.75f).WithAlpha(0.9f), IGraphics::CORNER_ALL, 10.0f);
		const float JTime = Client()->LocalTime();
		Jungle::Begin(Graphics());
		Jungle::Leaf(Graphics(), vec2(Icon.x + Icon.w - 3.0f, Icon.y + 3.0f), -0.6f + std::sin(JTime * 1.8f) * 0.08f, 12.0f, 4.0f, Jungle::LEAF_DARK, Jungle::LEAF_LIGHT);
		Jungle::Flower(Graphics(), vec2(Icon.x + Icon.w - 3.0f, Icon.y + 3.0f), 4.5f, Jungle::PetalColor(Module), JTime * 0.5f, 1.0f, 5);
		Jungle::End(Graphics());
	}
	else
		Icon.Draw(Accent.WithAlpha(0.16f), IGraphics::CORNER_ALL, 10.0f);

	ClickGuiDrawModuleIcon(Module, Icon, 14.0f, ClickGuiMix(Accent, ColorRGBA(1.0f, 1.0f, 1.0f, 1.0f), 0.25f));

	// title + description
	CUIRect Title, Desc;
	if(pDesc && pDesc[0])
	{
		Text.HSplitTop(20.0f, &Title, &Desc);
		ClickGuiLabel(Title, pTitle, 16.0f, s_ClickGuiTextColor, TEXTALIGN_ML);
		SLabelProperties Props;
		Props.m_MaxWidth = Desc.w;
		Props.m_EnableWidthCheck = false;
		TextRender()->TextColor(s_ClickGuiDimColor);
		Ui()->DoLabel(&Desc, pDesc, 9.5f, TEXTALIGN_TL, Props);
		TextRender()->TextColor(TextRender()->DefaultTextColor());
	}
	else
	{
		Title = Text;
		Title.h = IconSize;
		ClickGuiLabel(Title, pTitle, 17.0f, s_ClickGuiTextColor, TEXTALIGN_ML);
	}

	pView->HSplitTop(H + 8.0f, nullptr, pView);
}

void CMenus::ClickGuiStatus(CUIRect *pView, const char *pText, bool Active)
{
	CUIRect Row;
	pView->HSplitTop(26.0f, &Row, pView);
	pView->HSplitTop(8.0f, nullptr, pView);
	if(g_Config.m_ClJungleTheme)
		Row.Draw4(ColorRGBA(0.3f, 0.7f, 0.25f, 0.10f), ColorRGBA(0.3f, 0.7f, 0.25f, 0.03f), ColorRGBA(0.1f, 0.4f, 0.1f, 0.08f), ColorRGBA(0.1f, 0.4f, 0.1f, 0.02f), IGraphics::CORNER_ALL, 8.0f);
	else
		Row.Draw(ColorRGBA(1.0f, 1.0f, 1.0f, 0.035f), IGraphics::CORNER_ALL, 8.0f);
	CUIRect Dot, Text;
	Row.VSplitLeft(22.0f, &Dot, &Text);
	if(g_Config.m_ClJungleTheme && Active)
	{
		Jungle::Begin(Graphics());
		Jungle::Glow(Graphics(), vec2(Dot.x + 12.0f, Dot.y + Dot.h / 2.0f), 12.0f, Jungle::FIREFLY, 4);
		Jungle::End(Graphics());
	}
	Text.VSplitRight(8.0f, &Text, nullptr);
	const float Pulse = Active ? 0.75f + 0.25f * std::sin(Client()->LocalTime() * 3.0f) : 1.0f;
	const ColorRGBA DotColor = Active ? ColorRGBA(0.35f, 0.92f, 0.52f, Pulse) : ColorRGBA(0.6f, 0.62f, 0.7f, 0.6f);
	if(Active)
		ClickGuiCircle(Dot.x + 12.0f, Dot.y + Dot.h / 2.0f, 6.5f, DotColor.WithAlpha(0.18f));
	ClickGuiCircle(Dot.x + 12.0f, Dot.y + Dot.h / 2.0f, 3.5f, DotColor);
	ClickGuiLabel(Text, pText, 11.5f, Active ? s_ClickGuiTextColor : s_ClickGuiDimColor, TEXTALIGN_ML);
}

void CMenus::ClickGuiBeginBody(CUIRect *pView)
{
	static CScrollRegion s_aScroll[CLICKGUI_NUM_MODULES + 1];
	static vec2 s_aScrollOffset[CLICKGUI_NUM_MODULES + 1];
	m_pClickGuiScroll = &s_aScroll[std::clamp(m_ClickGuiPage, 0, (int)CLICKGUI_NUM_MODULES)];
	vec2 *pOffset = &s_aScrollOffset[std::clamp(m_ClickGuiPage, 0, (int)CLICKGUI_NUM_MODULES)];
	const ColorRGBA Accent = CUi::ms_ClickGuiAccent;
	CScrollRegionParams Params;
	Params.m_ScrollbarWidth = 10.0f;
	Params.m_ScrollbarMargin = 2.0f;
	Params.m_ScrollbarNoMarginRight = true;
	Params.m_ScrollUnit = 45.0f;
	Params.m_SliderMinHeight = 32.0f;
	Params.m_RailBgColor = ColorRGBA(1.0f, 1.0f, 1.0f, 0.08f);
	Params.m_SliderColor = ColorRGBA(1.0f, 1.0f, 1.0f, 0.35f);
	Params.m_SliderColorHover = Accent.WithAlpha(0.85f);
	Params.m_SliderColorGrabbed = Accent.WithAlpha(1.0f);
	m_pClickGuiScroll->Begin(pView, pOffset, &Params);
	pView->y += pOffset->y;
	m_ClickGuiBodyTop = pView->y;
	m_ClickGuiBodyX = pView->x;
	m_ClickGuiContentBottom = pView->y;
	m_ClickGuiSingleColumn = false;
	pView->h = 100000.0f; // the pages only split from the top, the real height comes from ClickGuiUse

	if(Ui()->MouseHovered(pView))
		Ui()->SetHotScrollRegion(m_pClickGuiScroll);
}

void CMenus::ClickGuiEndBody()
{
	if(!m_pClickGuiScroll)
		return;
	CUIRect Used;
	Used.x = m_ClickGuiBodyX;
	Used.y = m_ClickGuiBodyTop;
	Used.w = 1.0f;
	Used.h = m_ClickGuiContentBottom - m_ClickGuiBodyTop + 10.0f;
	m_pClickGuiScroll->AddRect(Used);
	m_pClickGuiScroll->End();
	m_pClickGuiScroll = nullptr;
}

struct SModernTooltip
{
	const char *m_pTitle = nullptr;
	const char *m_pDesc = nullptr;
	vec2 m_Pos = vec2(0.0f, 0.0f);
	const void *m_pLastItem = nullptr;
	int64_t m_HoverStartTime = 0;
};
static SModernTooltip s_ModernTooltip;
static bool s_ModernItemHoveredThisFrame = false;

static const char *GetModernBetterTip(const char *pName)
{
	const bool Ru = (g_Config.m_ClClickGuiLanguage == 1);
	if(!pName) return nullptr;

	if(str_find_nocase(pName, "Aimbot") || str_find_nocase(pName, "Аим"))
		return Ru ? "Автоматическое наведение прицела на ближайших противников." : "Automatically aims at nearest enemies.";
	if(str_find_nocase(pName, "Silent Aim") || str_find_nocase(pName, "Скрытый"))
		return Ru ? "Стрельба без перемещения вашего реального курсора на экране." : "Shoots without moving your visible crosshair on screen.";
	if(str_find_nocase(pName, "Ignore Friends") || str_find_nocase(pName, "друзей"))
		return Ru ? "Игнорировать союзников и игроков из списка друзей." : "Ignore teammates and players in your friend list.";
	if(str_find_nocase(pName, "Prefer Frozen") || str_find_nocase(pName, "заморож"))
		return Ru ? "Приоритетно целиться в замороженных игроков." : "Prioritize targeting frozen tees first.";
	if(str_find_nocase(pName, "FOV") || str_find_nocase(pName, "Радиус обзора"))
		return Ru ? "Угол сектора видимости для поиска целей аимботом." : "Field of view angle for targeting.";

	if(str_find_nocase(pName, "Laser unfreeze") || str_find_nocase(pName, "Лазер-анфриз") || str_find_nocase(pName, "Анфриз"))
		return Ru ? "Расчёт рикошетов лазера от стен для мгновенной саморазморозки." : "Simulates laser bounces against walls to unfreeze you instantly.";
	if(str_find_nocase(pName, "Unfreeze teammates") || str_find_nocase(pName, "тиммейт"))
		return Ru ? "Автоматически стрелять лазером для спасения замороженных тиммейтов." : "Automatically shoots laser to rescue frozen teammates.";
	if(str_find_nocase(pName, "Takeover") || str_find_nocase(pName, "Перехват"))
		return Ru ? "Полный контроль движения при попытке спасения из зоны фриза." : "Full movement takeover when escaping freeze.";

	if(str_find_nocase(pName, "Hammer Gun") || str_find_nocase(pName, "Хаммер-ган"))
		return Ru ? "Автоматический удар молотом при стрельбе из пистолета вблизи." : "Fast hammer strike combo when firing pistol in close combat.";
	if(str_find_nocase(pName, "Auto Shotgun") || str_find_nocase(pName, "Авто-шотган"))
		return Ru ? "Автоматическая стрельба из дробовика при появлении врага." : "Automatic shotgun fire when enemies are lined up.";
	if(str_find_nocase(pName, "Balance Bot") || str_find_nocase(pName, "Баланс"))
		return Ru ? "Помощник балансирования и выравнивания положения тишки." : "Balances position and movement stability automatically.";
	if(str_find_nocase(pName, "FNG Laser") || str_find_nocase(pName, "FNG"))
		return Ru ? "Автоматический выстрел лазером при наведении на цель в режиме FNG." : "Auto-fires laser when crosshair is on targets in FNG mode.";
	if(str_find_nocase(pName, "Anti-AFK") || str_find_nocase(pName, "Анти-AFK"))
		return Ru ? "Имитирует случайные микро-движения, чтобы сервер не кикал за AFK." : "Performs subtle inputs periodically to avoid AFK kicks.";
	if(str_find_nocase(pName, "Companion") || str_find_nocase(pName, "Компаньон"))
		return Ru ? "Автоматическое управление вашим dummy-ботом." : "Controls your connected dummy bot automatically.";

	if(str_find_nocase(pName, "Show Watermark") || str_find_nocase(pName, "Вотермарка"))
		return Ru ? "Стильная плашка клиента со статусом, FPS, пингом и временем." : "Displays client watermark badge with FPS, ping, and time.";
	if(str_find_nocase(pName, "Watermark Scale") || str_find_nocase(pName, "Размер вотермарки"))
		return Ru ? "Масштабирование размера вотермарки (от 50% до 150%)." : "Adjusts watermark badge scale from 50% to 150%.";
	if(str_find_nocase(pName, "Watermark Style") || str_find_nocase(pName, "Стиль вотермарки"))
		return Ru ? "Переключение между стилем Classic (бейджи) и Compact (капсула)." : "Switch between Classic badges and Minimal pill capsule.";
	if(str_find_nocase(pName, "Rainbow RGB") || str_find_nocase(pName, "Радужный"))
		return Ru ? "Динамический радужный перелив цветов акцентов и текста." : "Dynamic smooth rainbow RGB color cycle effect.";
	if(str_find_nocase(pName, "Target HUD") || str_find_nocase(pName, "Таргет"))
		return Ru ? "Панель с информацией о текущей цели (ник, клан, скин, пинг)." : "Informational card showing target player skin, stats, and ping.";
	if(str_find_nocase(pName, "ESP") || str_find_nocase(pName, "Боксы"))
		return Ru ? "Отображение рамок вокруг других игроков сквозь стены." : "Draws 2D boxes around players visible through walls.";
	if(str_find_nocase(pName, "HUD Maker") || str_find_nocase(pName, "HUD"))
		return Ru ? "Визуальный редактор расположения и стилей виджетов на экране." : "Visual interactive editor to reposition on-screen HUD widgets.";
	if(str_find_nocase(pName, "Better Tips") || str_find_nocase(pName, "Подсказки"))
		return Ru ? "Показывает подробные подсказки при наведении курсора на функции." : "Displays detailed descriptions when hovering over options.";
	if(str_find_nocase(pName, "Tooltip Delay") || str_find_nocase(pName, "Задержка подсказок"))
		return Ru ? "Время задержки перед показом всплывающей подсказки (в мс)." : "Delay in milliseconds before tooltip appears.";
	if(str_find_nocase(pName, "Custom HUD") || str_find_nocase(pName, "Кастомный HUD"))
		return Ru ? "Включение кастомных панелей и индикаторов Mio-Client." : "Enables custom Mio-Client on-screen HUD widgets.";
	if(str_find_nocase(pName, "Active Modules") || str_find_nocase(pName, "Список активных"))
		return Ru ? "Отображает список всех включённых чит-модулей сбоку экрана." : "Displays a list of currently active cheat modules on screen.";
	if(str_find_nocase(pName, "Blur") || str_find_nocase(pName, "Размытие"))
		return Ru ? "Красивый эффект матового стекла и размытия фона меню." : "Frosted glass blur effect behind menus.";

	return nullptr;
}

static void TrackModernTooltip(CUi *pUi, const CUIRect &Row, const void *pItem, const char *pName)
{
	if(!g_Config.m_ClZzBetterTips || !pUi || !pName) return;
	if(pUi->MouseHovered(&Row))
	{
		s_ModernItemHoveredThisFrame = true;
		const char *pDesc = GetModernBetterTip(pName);
		if(pDesc)
		{
			if(s_ModernTooltip.m_pLastItem != pItem)
			{
				s_ModernTooltip.m_pLastItem = pItem;
				s_ModernTooltip.m_HoverStartTime = time_get();
			}
			s_ModernTooltip.m_pTitle = pName;
			s_ModernTooltip.m_pDesc = pDesc;
			s_ModernTooltip.m_Pos = vec2(pUi->MouseX(), pUi->MouseY());
		}
	}
}

bool CMenus::ClickGuiActionButton(const void *pId, const char *pText, CUIRect *pView)
{
	CUIRect Row;
	pView->HSplitTop(26.0f, &Row, pView);
	pView->HSplitTop(4.0f, nullptr, pView);
	ClickGuiUse(Row);
	TrackModernTooltip(Ui(), Row, pId, pText);

	const bool Hot = Ui()->HotItem() == pId;
	const ColorRGBA Accent = CUi::ms_ClickGuiAccent;
	Row.Draw(Hot ? Accent.WithAlpha(0.24f) : ColorRGBA(1.0f, 1.0f, 1.0f, 0.06f), IGraphics::CORNER_ALL, 6.0f);
	CUIRect Border;
	Row.Margin(-1.0f, &Border);
	Border.Draw(Hot ? Accent.WithAlpha(0.80f) : ColorRGBA(1.0f, 1.0f, 1.0f, 0.12f), IGraphics::CORNER_ALL, 7.0f);
	ClickGuiLabel(Row, pText, 11.5f, Hot ? ColorRGBA(1.0f, 1.0f, 1.0f, 1.0f) : s_ClickGuiTextColor, TEXTALIGN_MC);
	return Ui()->DoButtonLogic(pId, 0, &Row, BUTTONFLAG_LEFT) != 0;
}

void CMenus::ClickGuiColumns(const CUIRect &View, CUIRect *pLeft, CUIRect *pRight)
{
	m_ClickGuiSingleColumn = View.w < 440.0f;
	if(m_ClickGuiSingleColumn)
	{
		*pLeft = View;
		*pRight = View;
	}
	else
		View.VSplitMid(pLeft, pRight, 10.0f);
}

void CMenus::ClickGuiNextColumn(const CUIRect &Left, CUIRect *pRight)
{
	// narrow window: the right column goes under the left one
	if(m_ClickGuiSingleColumn)
		pRight->y = Left.y;
}

CUIRect CMenus::ClickGuiBeginCard(CUIRect *pColumn, const char *pTitle)
{
	// the card is drawn with the height it had last frame (it is measured in ClickGuiEndCard)
	char aKey[160];
	str_format(aKey, sizeof(aKey), "%d:%s", m_ClickGuiPage, pTitle ? pTitle : "");
	const auto It = m_ClickGuiCardHeights.find(aKey);
	if(It != m_ClickGuiCardHeights.end() && It->second > 0.0f)
	{
		CUIRect Card = *pColumn;
		Card.h = It->second;
		CUIRect Border;
		Card.Margin(-1.0f, &Border);
		const bool GlassStyle = ZZGlass::Active(Graphics());
		// Use the world's shared frame capture; capturing here would blur the
		// window and previously drawn controls back into each card.
		if(GlassStyle)
		{
			// The full window already provides the refracted backdrop. Avoid a
			// second lens per settings card, which would overwrite that image.
			Card.Draw(ColorRGBA(.045f, .065f, .10f, .14f), IGraphics::CORNER_ALL, 10.f);
			CUIRect Gloss = Card;
			Gloss.h = std::min(Gloss.h * .25f, 14.f);
			Gloss.Draw4(ColorRGBA(1, 1, 1, .10f), ColorRGBA(1, 1, 1, .06f), ColorRGBA(1, 1, 1, 0), ColorRGBA(1, 1, 1, 0), IGraphics::CORNER_T, 10.f);
		}
		else if(g_Config.m_ClJungleTheme)
		{
			const int Decor = g_Config.m_ClClickGuiDecorStyle;
			  if(Decor == 1) // Liquid Glass
			{
				Border.Draw(ColorRGBA(1.0f, 1.0f, 1.0f, 0.16f), IGraphics::CORNER_ALL, 11.0f);
				Card.Draw4(ColorRGBA(0.08f, 0.11f, 0.16f, 0.82f), ColorRGBA(0.06f, 0.09f, 0.14f, 0.82f), ColorRGBA(0.02f, 0.035f, 0.07f, 0.88f), ColorRGBA(0.025f, 0.04f, 0.08f, 0.88f), IGraphics::CORNER_ALL, 10.0f);
				CUIRect Gloss = Card;
				Gloss.h = std::min(Gloss.h * 0.45f, 16.0f);
				Gloss.Draw4(ColorRGBA(1.0f, 1.0f, 1.0f, 0.12f), ColorRGBA(1.0f, 1.0f, 1.0f, 0.08f), ColorRGBA(1.0f, 1.0f, 1.0f, 0.0f), ColorRGBA(1.0f, 1.0f, 1.0f, 0.0f), IGraphics::CORNER_T, 10.0f);
			}
			else // Jungle
			{
				Border.Draw4(Jungle::A(Jungle::LIME, 0.22f), Jungle::A(Jungle::MOSS, 0.14f), Jungle::A(Jungle::MOSS, 0.10f), Jungle::A(Jungle::MOSS, 0.06f), IGraphics::CORNER_ALL, 11.0f);
				Card.Draw4(ColorRGBA(0.06f, 0.15f, 0.08f, 0.88f), ColorRGBA(0.05f, 0.12f, 0.07f, 0.88f), ColorRGBA(0.025f, 0.07f, 0.035f, 0.9f), ColorRGBA(0.03f, 0.08f, 0.04f, 0.9f), IGraphics::CORNER_ALL, 10.0f);
				const float JTime = Client()->LocalTime();
				Jungle::Begin(Graphics());
				const vec2 P(Card.x + Card.w - 6.0f, Card.y + 3.0f);
				Jungle::Leaf(Graphics(), P, 2.5f + std::sin(JTime * 1.5f + Card.y) * 0.07f, 12.0f, 4.0f, Jungle::LEAF_DARK, Jungle::LEAF);
				Jungle::Leaf(Graphics(), P, 1.7f - std::sin(JTime * 1.5f + Card.y) * 0.07f, 9.0f, 3.2f, Jungle::LEAF_DARK, Jungle::LEAF_LIGHT);
				Jungle::End(Graphics());
			}
		}
		else
		{
			Border.Draw(CUi::ms_ClickGuiAccent.WithAlpha(0.16f), IGraphics::CORNER_ALL, 11.0f);
			Card.Draw4(ColorRGBA(0.09f, 0.105f, 0.145f, 0.94f), ColorRGBA(0.075f, 0.085f, 0.12f, 0.94f), ColorRGBA(0.045f, 0.05f, 0.075f, 0.94f), ColorRGBA(0.055f, 0.06f, 0.09f, 0.94f), IGraphics::CORNER_ALL, 10.0f);
		}
	}
	CUIRect Content = *pColumn;
	Content.VMargin(8.0f, &Content);
	Content.HSplitTop(8.0f, nullptr, &Content);
	if(pTitle && pTitle[0])
	{
		CUIRect Title, Bar;
		Content.HSplitTop(16.0f, &Title, &Content);
		Title.VSplitLeft(6.0f, nullptr, &Title);
		Title.VSplitLeft(3.0f, &Bar, &Title);
		Bar.HMargin(3.0f, &Bar);
		if(g_Config.m_ClJungleTheme)
		{
			const int Decor = g_Config.m_ClClickGuiDecorStyle;
			  if(Decor == 1)
			{
				Bar.Draw(CUi::ms_ClickGuiAccent, IGraphics::CORNER_ALL, 1.5f);
				CUIRect BarGlow = Bar;
				BarGlow.Margin(-1.5f, &BarGlow);
				BarGlow.Draw(CUi::ms_ClickGuiAccent.WithAlpha(0.35f), IGraphics::CORNER_ALL, 2.5f);
			}
			else
			{
				Jungle::Begin(Graphics());
				Jungle::Leaf(Graphics(), vec2(Bar.x - 2.0f, Bar.y + Bar.h / 2.0f + 2.0f), -0.55f, 11.0f, 3.6f, Jungle::Mix(CUi::ms_ClickGuiAccent, Jungle::LEAF_DARK, 0.5f), CUi::ms_ClickGuiAccent);
				Jungle::End(Graphics());
			}
		}
		else
			Bar.Draw(CUi::ms_ClickGuiAccent, IGraphics::CORNER_ALL, 1.5f);
		Title.VSplitLeft(7.0f, nullptr, &Title);
		ClickGuiLabel(Title, pTitle, 10.5f, ClickGuiMix(CUi::ms_ClickGuiAccent, ColorRGBA(1.0f, 1.0f, 1.0f, 1.0f), 0.45f), TEXTALIGN_ML);
		Content.HSplitTop(4.0f, nullptr, &Content);
	}
	return Content;
}

void CMenus::ClickGuiEndCard(CUIRect *pColumn, const CUIRect &Content, const char *pTitle)
{
	char aKey[160];
	str_format(aKey, sizeof(aKey), "%d:%s", m_ClickGuiPage, pTitle ? pTitle : "");
	const float H = Content.y + 6.0f - pColumn->y;
	m_ClickGuiCardHeights[aKey] = H;
	CUIRect Card;
	pColumn->HSplitTop(H, &Card, pColumn);
	pColumn->HSplitTop(12.0f, nullptr, pColumn);
	ClickGuiUse(Card);
}

bool CMenus::ClickGuiSwitch(CUIRect *pView, int *pValue, const char *pName, const char *pHint)
{
	const float TextW = pView->w - 12.0f - 40.0f;
	const float HintH = pHint ? ClickGuiTextHeight(pHint, 10.0f, TextW) : 0.0f;
	CUIRect Row;
	pView->HSplitTop(pHint ? 22.0f + HintH + 5.0f : 26.0f, &Row, pView);
	pView->HSplitTop(2.0f, nullptr, pView);
	TrackModernTooltip(Ui(), Row, pValue, pName);

	// the pill + hover + click for the whole row, the text is drawn here (name + wrapped hint)
	const int Clicked = DoClickGuiSwitch(pValue, "", *pValue ? 1.0f : 0.0f, &Row, BUTTONFLAG_LEFT);
	CUIRect Text;
	Row.VMargin(6.0f, &Text);
	Text.VSplitRight(40.0f, &Text, nullptr);
	if(pHint)
	{
		CUIRect Name, Hint;
		Text.HSplitTop(3.0f, nullptr, &Text);
		Text.HSplitTop(18.0f, &Name, &Hint);
		ClickGuiLabel(Name, pName, 12.5f, s_ClickGuiTextColor, TEXTALIGN_ML);
		SLabelProperties Props;
		Props.m_MaxWidth = Hint.w;
		Props.m_EnableWidthCheck = false;
		TextRender()->TextColor(s_ClickGuiDimColor);
		Ui()->DoLabel(&Hint, pHint, 10.0f, TEXTALIGN_TL, Props);
		TextRender()->TextColor(TextRender()->DefaultTextColor());
	}
	else
		ClickGuiLabel(Text, pName, 12.5f, s_ClickGuiTextColor, TEXTALIGN_ML);
	if(Clicked)
		*pValue = *pValue ? 0 : 1;
	ClickGuiUse(Row);
	return Clicked != 0;
}

void CMenus::ClickGuiSlider(CUIRect *pView, int *pValue, const char *pName, int Min, int Max, const char *pSuffix, const IScrollbarScale *pScale, const char *pZeroText, int DisplayDivisor)
{
	CUIRect Row;
	pView->HSplitTop(36.0f, &Row, pView);
	pView->HSplitTop(2.0f, nullptr, pView);
	TrackModernTooltip(Ui(), Row, pValue, pName);
	const bool Hot = Ui()->HotItem() == pValue || Ui()->CheckActiveItem(pValue);
	if(Hot)
		Row.Draw(ColorRGBA(1.0f, 1.0f, 1.0f, 0.035f), IGraphics::CORNER_ALL, 6.0f);
	CUIRect Inner, Top, Bar, Name, Value;
	Row.Margin(vec2(6.0f, 3.0f), &Inner);
	Inner.HSplitTop(16.0f, &Top, &Bar);

	char aValue[64];
	if(pZeroText && *pValue == 0)
		str_copy(aValue, pZeroText);
	else if(DisplayDivisor > 1)
		str_format(aValue, sizeof(aValue), "%.2f%s", *pValue / float(DisplayDivisor), pSuffix ? pSuffix : "");
	else
		str_format(aValue, sizeof(aValue), "%d%s", *pValue, pSuffix ? pSuffix : "");
	const float ValueW = std::min(Top.w * 0.4f, TextRender()->TextWidth(11.5f, aValue) + 6.0f);
	Top.VSplitRight(ValueW, &Name, &Value);
	ClickGuiLabel(Name, pName, 12.0f, s_ClickGuiTextColor, TEXTALIGN_ML);
	ClickGuiLabel(Value, aValue, 11.5f, ClickGuiMix(CUi::ms_ClickGuiAccent, ColorRGBA(1.0f, 1.0f, 1.0f, 1.0f), 0.35f), TEXTALIGN_MR);

	Bar.HMargin(1.0f, &Bar);
	const float Rel = pScale->ToRelative(std::clamp(*pValue, Min, Max), Min, Max);
	const float NewRel = Ui()->DoScrollbarH(pValue, &Bar, Rel);
	if(Ui()->CheckActiveItem(pValue) && NewRel != Rel)
		*pValue = std::clamp(pScale->ToAbsolute(NewRel, Min, Max), Min, Max);
	ClickGuiUse(Row);
}

bool CMenus::ClickGuiChoice(CUIRect *pView, int *pValue, const char *pName, const char *const *ppOptions, int NumOptions)
{
	if(!ppOptions || NumOptions <= 0)
		return false;
	if(NumOptions > 3)
	{
		// Keep dropdown strings/state alive across frames and popup callbacks.
		struct SChoiceState
		{
			CUi::SDropDownState m_State;
			CScrollRegion m_Scroll;
			std::vector<const char *> m_Names;
		};
		static std::unordered_map<int *, SChoiceState> s_Choices;
		auto &Choice = s_Choices[pValue];
		Choice.m_State.m_SelectionPopupContext.m_pScrollRegion = &Choice.m_Scroll;
		Choice.m_Names.assign(ppOptions, ppOptions + NumOptions);
		CUIRect Row, Label, Select;
		pView->HSplitTop(30, &Row, pView);
		pView->HSplitTop(4, nullptr, pView);
		Row.VMargin(6, &Row);
		Row.VSplitLeft(Row.w * .34f, &Label, &Select);
		ClickGuiLabel(Label, pName, 11.5f, s_ClickGuiTextColor, TEXTALIGN_ML);
		Select.HMargin(5, &Select);
		const int Value = Ui()->DoDropDown(&Select, std::clamp(*pValue, 0, NumOptions - 1), Choice.m_Names.data(), NumOptions, Choice.m_State);
		const bool Changed = Value != *pValue;
		if(Changed)
			*pValue = Value;
		ClickGuiUse(Row);
		return Changed;
	}
	CUIRect Row, Name, Seg;
	pView->HSplitTop(28.0f, &Row, pView);
	pView->HSplitTop(2.0f, nullptr, pView);
	TrackModernTooltip(Ui(), Row, pValue, pName);
	Row.VMargin(6.0f, &Row);
	const float SplitRatio = (NumOptions >= 4) ? 0.31f : 0.38f;
	Row.VSplitLeft(Row.w * SplitRatio, &Name, &Seg);
	ClickGuiLabel(Name, pName, 12.0f, s_ClickGuiTextColor, TEXTALIGN_ML);
	Seg.HMargin(3.0f, &Seg);
	Seg.Draw(ColorRGBA(1.0f, 1.0f, 1.0f, 0.05f), IGraphics::CORNER_ALL, 7.0f);
	Seg.Margin(2.0f, &Seg);
	const float W = Seg.w / NumOptions;
	bool Changed = false;
	const float BaseFontSize = (NumOptions >= 4) ? 9.5f : 11.0f;
	for(int i = 0; i < NumOptions; i++)
	{
		CUIRect Opt;
		Seg.VSplitLeft(W, &Opt, &Seg);
		const void *pId = reinterpret_cast<const char *>(pValue) + i;
		const bool Selected = *pValue == i;
		const bool OptHot = Ui()->HotItem() == pId;
		if(Selected)
			Opt.Draw(CUi::ms_ClickGuiAccent.WithAlpha(0.85f), IGraphics::CORNER_ALL, 5.5f);
		else if(OptHot)
			Opt.Draw(ColorRGBA(1.0f, 1.0f, 1.0f, 0.06f), IGraphics::CORNER_ALL, 5.5f);
		CUIRect OptText;
		Opt.VMargin(2.0f, &OptText);
		ClickGuiLabel(OptText, ppOptions[i], BaseFontSize, Selected ? ColorRGBA(1.0f, 1.0f, 1.0f, 1.0f) : s_ClickGuiDimColor, TEXTALIGN_MC);
		if(Ui()->DoButtonLogic(pId, Selected, &Opt, BUTTONFLAG_LEFT) && !Selected)
		{
			*pValue = i;
			Changed = true;
		}
	}
	ClickGuiUse(Row);
	return Changed;
}

void CMenus::ClickGuiInfo(CUIRect *pView, const char *pKey, const char *pValue)
{
	CUIRect Row, Key, Value;
	pView->HSplitTop(20.0f, &Row, pView);
	Row.VMargin(6.0f, &Row);
	Row.VSplitLeft(std::min(110.0f, Row.w * 0.35f), &Key, &Value);
	ClickGuiLabel(Key, pKey, 11.0f, s_ClickGuiDimColor, TEXTALIGN_ML);
	ClickGuiLabel(Value, pValue, 11.5f, s_ClickGuiTextColor, TEXTALIGN_ML);
	ClickGuiUse(Row);
}

void CMenus::RenderClickGuiCombat(CUIRect MainView)
{
	GameClient()->m_ZZClickGui.RenderCatalogPage(MainView, 0, false);
}

void CMenus::RenderClickGuiMovement(CUIRect MainView)
{
	GameClient()->m_ZZClickGui.RenderCatalogPage(MainView, 1, false);
}

void CMenus::RenderClickGuiRender(CUIRect MainView)
{
	GameClient()->m_ZZClickGui.RenderCatalogPage(MainView, 2, false);
}

void CMenus::RenderClickGuiMisc(CUIRect MainView)
{
	GameClient()->m_ZZClickGui.RenderCatalogPage(MainView, 4, true);
}

void CMenus::RenderClickGuiVisual(CUIRect MainView)
{
	GameClient()->m_ZZClickGui.RenderCatalogPage(MainView, 5, false);
}

void CMenus::RenderClickGuiThemes(CUIRect MainView)
{
	ClickGuiHeader(&MainView, CLICKGUI_THEMES, LText("Themes & Styling", "Темы и стили"), LText("Color palettes, seasonal decor, accent colors and glass opacity", "Цветовые палитры, сезонный декор, цвет акцента и прозрачность"), &g_Config.m_ClJungleTheme);
	ClickGuiBeginBody(&MainView);
	CUIRect Left, Right;
	ClickGuiColumns(MainView, &Left, &Right);

	CUIRect Card = ClickGuiBeginCard(&Left, LText("PALETTE PRESETS", "ПРЕСЕТЫ ПАЛИТРЫ"));
	static CButtonContainer s_aThemeButtons[6];
	static const struct {
		const char *m_pNameEn;
		const char *m_pNameRu;
		ColorRGBA m_Accent;
		int m_ThemeId;
	} s_aThemeInfo[6] = {
		{"Violet", "Фиолет", ColorRGBA(0.56f, 0.31f, 0.80f, 1.0f), 1},
		{"Ruby", "Рубин", ColorRGBA(0.80f, 0.19f, 0.32f, 1.0f), 2},
		{"Emerald", "Изумруд", ColorRGBA(0.13f, 0.68f, 0.47f, 1.0f), 3},
		{"Cyber", "Кибер", ColorRGBA(0.09f, 0.66f, 0.83f, 1.0f), 4},
		{"Mono", "Моно", ColorRGBA(0.66f, 0.70f, 0.75f, 1.0f), 5},
		{"Custom", "Свой", ColorRGBA(0.66f, 0.36f, 0.94f, 1.0f), 0},
	};

	CUIRect GridRow1, GridRow2;
	Card.HSplitTop(28.0f, &GridRow1, &Card);
	Card.HSplitTop(4.0f, nullptr, &Card);
	Card.HSplitTop(28.0f, &GridRow2, &Card);
	Card.HSplitTop(6.0f, nullptr, &Card);

	auto DrawThemeButton = [&](int Index, CUIRect Rect) {
		const int ThemeId = s_aThemeInfo[Index].m_ThemeId;
		const bool Selected = g_Config.m_ClZzTheme == ThemeId;
		const bool Hot = Ui()->HotItem() == &s_aThemeButtons[Index];
		const ColorRGBA ThemeAccent = s_aThemeInfo[Index].m_Accent;

		Rect.Draw(Selected ? ThemeAccent.WithAlpha(0.25f) : (Hot ? ColorRGBA(1.0f, 1.0f, 1.0f, 0.08f) : ColorRGBA(1.0f, 1.0f, 1.0f, 0.035f)), IGraphics::CORNER_ALL, 6.0f);
		if(Selected)
		{
			CUIRect Border = Rect;
			Border.Margin(-1.0f, &Border);
			Border.Draw(ThemeAccent.WithAlpha(0.8f), IGraphics::CORNER_ALL, 7.0f);
		}

		CUIRect Pill, Text;
		Rect.VMargin(4.0f, &Pill);
		Pill.VSplitLeft(8.0f, &Pill, &Text);
		Pill.HMargin(4.0f, &Pill);
		Pill.Draw(ThemeAccent, IGraphics::CORNER_ALL, 4.0f);

		Text.VSplitLeft(5.0f, nullptr, &Text);
		const char *pName = (g_Config.m_ClClickGuiLanguage == 1) ? s_aThemeInfo[Index].m_pNameRu : s_aThemeInfo[Index].m_pNameEn;
		ClickGuiLabel(Text, pName, 11.0f, Selected ? ColorRGBA(1.0f, 1.0f, 1.0f, 1.0f) : s_ClickGuiTextColor, TEXTALIGN_ML);

		if(Ui()->DoButtonLogic(&s_aThemeButtons[Index], Selected, &Rect, BUTTONFLAG_LEFT))
		{
			g_Config.m_ClZzTheme = ThemeId;
			UpdateColors();
		}
	};

	const float BtnGap = 4.0f;
	const float BtnW = (GridRow1.w - 3.0f * BtnGap) / 4.0f;
	for(int i = 0; i < 4; i++)
	{
		CUIRect Btn;
		GridRow1.VSplitLeft(BtnW, &Btn, &GridRow1);
		if(i < 3) GridRow1.VSplitLeft(BtnGap, nullptr, &GridRow1);
		DrawThemeButton(i, Btn);
	}
	for(int i = 4; i < 6; i++)
	{
		CUIRect Btn;
		GridRow2.VSplitLeft(BtnW, &Btn, &GridRow2);
		if(i < 5) GridRow2.VSplitLeft(BtnGap, nullptr, &GridRow2);
		DrawThemeButton(i, Btn);
	}

	char aThemeStatus[64];
	const int ActiveIdx = g_Config.m_ClZzTheme == 0 ? 5 : (g_Config.m_ClZzTheme >= 1 && g_Config.m_ClZzTheme <= 5 ? g_Config.m_ClZzTheme - 1 : 0);
	const char *pActiveName = (g_Config.m_ClClickGuiLanguage == 1) ? s_aThemeInfo[ActiveIdx].m_pNameRu : s_aThemeInfo[ActiveIdx].m_pNameEn;
	str_format(aThemeStatus, sizeof(aThemeStatus), "%s", pActiveName);
	ClickGuiInfo(&Card, LText("Active Palette", "Активная"), aThemeStatus);
	ClickGuiEndCard(&Left, Card, LText("PALETTE PRESETS", "ПРЕСЕТЫ ПАЛИТРЫ"));

	Card = ClickGuiBeginCard(&Left, LText("ACCENT COLOR", "ЦВЕТ АКЦЕНТА"));
	{
		static const char *s_apNamesEn[] = {"Jungle", "Lagoon", "Moss", "Orchid", "Mango", "Hibiscus", "Lotus", "Rainbow"};
		static const char *s_apNamesRu[] = {"Джунгли", "Лагуна", "Мох", "Орхидея", "Манго", "Гибискус", "Лотос", "Радуга"};
		CUIRect Chips;
		Card.HSplitTop(30.0f, &Chips, &Card);
		static CButtonContainer s_aChips[8];
		const float Time = Client()->LocalTime();
		const float ChipW = std::min(28.0f, Chips.w / 8.0f);
		for(int i = 0; i < 8; i++)
		{
			CUIRect Chip;
			Chips.VSplitLeft(ChipW, &Chip, &Chips);
			const float cx = Chip.x + Chip.w / 2.0f, cy = Chip.y + Chip.h / 2.0f;
			const bool Selected = g_Config.m_ClClickGuiAccent == i;
			const bool Hot = Ui()->HotItem() == &s_aChips[i];
			const ColorRGBA c = ClickGuiAccentColor(i, Time + i * 0.7f);
			if(Selected)
				ClickGuiCircle(cx, cy, 11.5f, c.WithAlpha(0.35f));
			ClickGuiCircle(cx, cy, Hot || Selected ? 8.5f : 7.5f, c);
			if(i == 7)
				ClickGuiCircle(cx, cy, 3.0f, ColorRGBA(1.0f, 1.0f, 1.0f, 0.9f));
			if(Ui()->DoButtonLogic(&s_aChips[i], Selected, &Chip, BUTTONFLAG_LEFT))
				g_Config.m_ClClickGuiAccent = i;
		}
		char aBuf[64];
		const int AccIdx = std::clamp(g_Config.m_ClClickGuiAccent, 0, 7);
		str_format(aBuf, sizeof(aBuf), "%s", (g_Config.m_ClClickGuiLanguage == 1) ? s_apNamesRu[AccIdx] : s_apNamesEn[AccIdx]);
		ClickGuiInfo(&Card, LText("Selected", "Выбран"), aBuf);
	}
	ClickGuiEndCard(&Left, Card, LText("ACCENT COLOR", "ЦВЕТ АКЦЕНТА"));

	ClickGuiNextColumn(Left, &Right);
	Card = ClickGuiBeginCard(&Right, LText("SEASONAL DECOR", "СЕЗОННЫЙ ДЕКОР"));
	if(ClickGuiSwitch(&Card, &g_Config.m_ClJungleTheme, LText("Enable Decor", "Включить декорации"), LText("Procedural flora, animations and themes", "Процедурные украшения, флора и эффекты")))
		UpdateColors();
	if(g_Config.m_ClJungleTheme != 0)
	{
		static const char *s_apDecorStylesEn[] = {"Jungle", "Liquid Glass"};
		static const char *s_apDecorStylesRu[] = {"Джунгли", "Ликвид Гласс"};
		const char *const *ppDecorStyles = (g_Config.m_ClClickGuiLanguage == 1) ? s_apDecorStylesRu : s_apDecorStylesEn;
		if(ClickGuiChoice(&Card, &g_Config.m_ClClickGuiDecorStyle, LText("Decor Style", "Стиль оформления"), ppDecorStyles, 2))
			UpdateColors();
		ClickGuiSwitch(&Card, &g_Config.m_ClThemeWeapons, LText("Themed Weapons", "Стилизованное оружие"), LText("Custom themed weapons and effects", "Кастомные текстуры оружия под стиль"));
	}
	ClickGuiSwitch(&Card, &g_Config.m_ClClickGuiParticles, LText("Particles", "Частицы"), LText("Drifting leaves, fireflies and embers", "Листопад, светлячки и парящие искры"));
	ClickGuiSwitch(&Card, &g_Config.m_ClClickGuiAnim, LText("Animations", "Анимации"), LText("Smooth transitions and slide effects", "Плавные переходы и эффекты появления"));
	ClickGuiSwitch(&Card, &g_Config.m_ClClickGuiDim, LText("Dim Game", "Затемнение игры"), LText("Darken background world while ClickGUI is open", "Затемняет игровой мир при открытом меню"));
	ClickGuiEndCard(&Right, Card, LText("SEASONAL DECOR", "СЕЗОННЫЙ ДЕКОР"));

	Card = ClickGuiBeginCard(&Right, LText("INTERFACE & LANGUAGE", "ИНТЕРФЕЙС И ЯЗЫК"));
	static const char *s_apLangOptions[] = {"English", "Русский"};
	ClickGuiChoice(&Card, &g_Config.m_ClClickGuiLanguage, LText("Language", "Язык интерфейса"), s_apLangOptions, 2);
	ClickGuiSlider(&Card, &g_Config.m_ClClickGuiOpacity, LText("Glass Opacity", "Прозрачность"), 40, 100, "%");
	ClickGuiSwitch(&Card, &g_Config.m_ClZzVisualBlur, LText("Backdrop Blur", "Размытие фона"), LText("Blur background world behind the interface", "Размывает задний план за интерфейсом"));
	if(g_Config.m_ClZzVisualBlur != 0)
	{
		static const char *const apBlurAreas[] = {"Whole background", "GUI panels only"};
		ClickGuiChoice(&Card, &g_Config.m_ClMioBlurArea, LText("Blur area", "Область размытия"), apBlurAreas, 2);
		ClickGuiSlider(&Card, &g_Config.m_ClZzVisualBlurStrength, LText("Blur Strength", "Сила размытия"), 1, 100, "%");
	}
	ClickGuiSlider(&Card, &g_Config.m_ClZzModernGuiScale, LText("Modern GUI Scale", "Масштаб Modern GUI"), 50, 200, "%");
	ClickGuiSlider(&Card, &g_Config.m_ClZzClassicGuiScale, LText("Classic GUI Scale", "Масштаб Classic GUI"), 50, 120, "%");
	{
		static int s_StyleChoice = 1;
		s_StyleChoice = g_Config.m_ClZzClickGuiStyle;
		if(ClickGuiSwitch(&Card, &s_StyleChoice, LText("Modern Rail Style", "Современный стиль")))
		{
			g_Config.m_ClZzClickGuiStyle = s_StyleChoice ? 1 : 0;
			if(g_Config.m_ClZzClickGuiStyle == 0)
			{
				SetClickGuiActive(false);
				g_Config.m_ClZzClickGui = 1;
			}
		}
	}
	ClickGuiEndCard(&Right, Card, LText("INTERFACE & LANGUAGE", "ИНТЕРФЕЙС И ЯЗЫК"));

	ClickGuiEndBody();
}

void CMenus::RenderClickGuiSettings(CUIRect MainView)
{
	ClickGuiHeader(&MainView, CLICKGUI_PAGE_SETTINGS, LText("ClickGUI Settings", "Настройки ClickGUI"), LText("The look of this window. Insert opens / closes it. LMB toggles a module; RMB opens its settings.", "Внешний вид окна. Insert открывает / закрывает. ЛКМ включает модуль, ПКМ открывает настройки."), nullptr);
	ClickGuiBeginBody(&MainView);
	CUIRect Left, Right;
	ClickGuiColumns(MainView, &Left, &Right);

	// accent color chips
	CUIRect Card = ClickGuiBeginCard(&Left, LText("ACCENT COLOR", "ЦВЕТ АКЦЕНТА"));
	{
		static const char *s_apNamesEn[] = {"Jungle", "Lagoon", "Moss", "Orchid", "Mango", "Hibiscus", "Lotus", "Rainbow"};
		static const char *s_apNamesRu[] = {"Джунгли", "Лагуна", "Мох", "Орхидея", "Манго", "Гибискус", "Лотос", "Радуга"};
		CUIRect Chips;
		Card.HSplitTop(30.0f, &Chips, &Card);
		static CButtonContainer s_aChips[8];
		const float Time = Client()->LocalTime();
		const float ChipW = std::min(28.0f, Chips.w / 8.0f);
		for(int i = 0; i < 8; i++)
		{
			CUIRect Chip;
			Chips.VSplitLeft(ChipW, &Chip, &Chips);
			const float cx = Chip.x + Chip.w / 2.0f, cy = Chip.y + Chip.h / 2.0f;
			const bool Selected = g_Config.m_ClClickGuiAccent == i;
			const bool Hot = Ui()->HotItem() == &s_aChips[i];
			const ColorRGBA c = ClickGuiAccentColor(i, Time + i * 0.7f);
			if(Selected)
				ClickGuiCircle(cx, cy, 11.5f, c.WithAlpha(0.35f));
			ClickGuiCircle(cx, cy, Hot || Selected ? 8.5f : 7.5f, c);
			if(i == 7)
				ClickGuiCircle(cx, cy, 3.0f, ColorRGBA(1.0f, 1.0f, 1.0f, 0.9f)); // rainbow marker
			if(Ui()->DoButtonLogic(&s_aChips[i], Selected, &Chip, BUTTONFLAG_LEFT))
				g_Config.m_ClClickGuiAccent = i;
		}
		char aBuf[64];
		const int AccIdx = std::clamp(g_Config.m_ClClickGuiAccent, 0, 7);
		str_format(aBuf, sizeof(aBuf), "%s", (g_Config.m_ClClickGuiLanguage == 1) ? s_apNamesRu[AccIdx] : s_apNamesEn[AccIdx]);
		ClickGuiInfo(&Card, LText("Selected", "Выбран"), aBuf);
	}
	ClickGuiEndCard(&Left, Card, LText("ACCENT COLOR", "ЦВЕТ АКЦЕНТА"));

	Card = ClickGuiBeginCard(&Left, LText("WINDOW & STYLE", "ОКНО И СТИЛЬ"));
	ClickGuiSlider(&Card, &g_Config.m_ClClickGuiOpacity, LText("Window Opacity", "Прозрачность окна"), 40, 100, "%");
	ClickGuiSlider(&Card, &g_Config.m_ClZzModernGuiScale, LText("Modern GUI Scale", "Масштаб Modern GUI"), 50, 200, "%");
	ClickGuiSlider(&Card, &g_Config.m_ClZzClassicGuiScale, LText("Classic GUI Scale", "Масштаб Classic GUI"), 50, 120, "%");
	{
		static int s_StyleChoice = 1;
		s_StyleChoice = g_Config.m_ClZzClickGuiStyle;
		if(ClickGuiSwitch(&Card, &s_StyleChoice, LText("Modern Rail Style", "Современный стиль")))
		{
			g_Config.m_ClZzClickGuiStyle = s_StyleChoice ? 1 : 0;
			if(g_Config.m_ClZzClickGuiStyle == 0)
			{
				SetClickGuiActive(false);
				g_Config.m_ClZzClickGui = 1;
			}
		}
	}
	{
		char aKey[128];
		str_format(aKey, sizeof(aKey), (g_Config.m_ClClickGuiLanguage == 1) ? "Клавиша: %s (консоль F1: cl_clickgui_key f6)" : "Key: %s - change it in F1 console: cl_clickgui_key f6", g_Config.m_ClClickGuiKey);
		ClickGuiText(&Card, aKey);
	}
	ClickGuiEndCard(&Left, Card, LText("WINDOW & STYLE", "ОКНО И СТИЛЬ"));

	ClickGuiNextColumn(Left, &Right);
	Card = ClickGuiBeginCard(&Right, LText("EFFECTS & DECOR", "ЭФФЕКТЫ И ДЕКОР"));
	ClickGuiSwitch(&Card, &g_Config.m_ClClickGuiAnim, LText("Animations", "Анимации"), LText("Opening, page change and the sliding selection", "Плавные переходы и эффекты появления"));
	ClickGuiSwitch(&Card, &g_Config.m_ClClickGuiDim, LText("Darken Game", "Затемнение игры"), LText("Darken background world while ClickGUI is open", "Затемняет игровой мир при открытом меню"));
	ClickGuiSwitch(&Card, &g_Config.m_ClClickGuiParticles, LText("Particles", "Частицы"), LText("Drifting leaves, fireflies and embers", "Листопад, светлячки и парящие искры"));
	if(ClickGuiSwitch(&Card, &g_Config.m_ClJungleTheme, LText("Enable Decor", "Включить декорации"), LText("Procedural flora, animations and themes", "Процедурные украшения, флора и эффекты")))
		UpdateColors();
	if(g_Config.m_ClJungleTheme != 0)
	{
		static const char *s_apDecorStylesEn[] = {"Jungle", "Liquid Glass"};
		static const char *s_apDecorStylesRu[] = {"Джунгли", "Ликвид Гласс"};
		const char *const *ppDecorStyles = (g_Config.m_ClClickGuiLanguage == 1) ? s_apDecorStylesRu : s_apDecorStylesEn;
		if(ClickGuiChoice(&Card, &g_Config.m_ClClickGuiDecorStyle, LText("Decor Style", "Стиль оформления"), ppDecorStyles, 2))
			UpdateColors();
		ClickGuiSwitch(&Card, &g_Config.m_ClThemeWeapons, LText("Themed Weapons", "Стилизованное оружие"), LText("Custom themed weapons and effects", "Кастомные текстуры оружия под стиль"));
	}
	ClickGuiEndCard(&Right, Card, LText("EFFECTS & DECOR", "ЭФФЕКТЫ И ДЕКОР"));
	ClickGuiEndBody();
}

void CMenus::RenderClickGui(CUIRect Screen)
{
	static const char *s_apModuleNamesEn[CLICKGUI_NUM_MODULES + 1] = {
		"Combat",
		"Movement",
		"Render",
		"Laser unfreeze",
		"TAS",
		"FentBot",
		"Misc",
		"Exploits",
		"Themes",
		"Client",
		"ClickGUI settings"};
	static const char *s_apModuleNamesRu[CLICKGUI_NUM_MODULES + 1] = {
		"Бой",
		"Движение",
		"Рендер",
		"Лазер-Анфриз",
		"TAS",
		"FentBot",
		"Разное",
		"Exploits",
		"Темы",
		"Клиент",
		"Настройки"};
	static const char *s_apModuleKeywords[CLICKGUI_NUM_MODULES + 1] = {
		"combat aim aimbot hammer fng laser fake gun rapid fire",
		"movement avoid wfly fly triple hook balance jump",
		"render esp box tracer glow bubble tide popper scythe hit hud",
		"autounfreeze unfreeze laser freeze bot",
		"tas tool assisted speedrun record replay dummy rewind",
		"fentbot fent path finder route search tas",
		"misc laser unfreeze hammer companion aled afk",
		"visual theme gui animation effect blur watermark hud scale",
		"themes theme palette color accent style jungle glass opacity ruby emerald cyber",
		"client ping bypass spoofer fonts hud text watermark",
		"settings clickgui theme accent color opacity look style"};
	static CButtonContainer s_aModuleButtons[CLICKGUI_NUM_MODULES + 1];
	static CButtonContainer s_CloseButton;

	s_ModernItemHoveredThisFrame = false;
	if(m_ClickGuiPage < 0 || m_ClickGuiPage > CLICKGUI_PAGE_SETTINGS)
		m_ClickGuiPage = CLICKGUI_COMBAT;

	// FentBot: "pick on map" hides the whole window until you click on the map
	if(m_FentPickMode)
	{
		RenderFentBotPick(Screen);
		return;
	}

	const float Time = Client()->LocalTime();
	const float Dt = std::clamp(Client()->RenderFrameTime(), 0.0f, 0.1f);
	const bool Anim = g_Config.m_ClClickGuiAnim != 0 && g_Config.m_ClZzClickGuiAnimations != 0;
	CUi::ms_ClickGuiAccent = ClickGuiAccentColor(g_Config.m_ClClickGuiAccent, Time);
    s_ClickGuiTextColor = g_Config.m_ClMioGuiCustom ? color_cast<ColorRGBA>(ColorHSLA(g_Config.m_ClMioGuiText)) : ColorRGBA(.92f, .98f, .88f, 1.f);
    s_ClickGuiDimColor = s_ClickGuiTextColor.WithAlpha(.7f);
	const ColorRGBA Accent = CUi::ms_ClickGuiAccent;
	auto Ease = [](float t) { t = std::clamp(t, 0.0f, 1.0f); return 1.0f - (1.0f - t) * (1.0f - t) * (1.0f - t); };
	const float Open = Anim ? Ease((Time - m_ClickGuiOpenTime) / 0.22f) : 1.0f;
	if(m_ClickGuiLastPage != m_ClickGuiPage)
	{
		m_ClickGuiLastPage = m_ClickGuiPage;
		m_ClickGuiPageTime = Time;
	}
	const float PageIn = Anim ? Ease((Time - m_ClickGuiPageTime) / 0.18f) : 1.0f;
	const float Opacity = std::clamp(g_Config.m_ClClickGuiOpacity / 100.0f, 0.4f, 1.0f);
	const bool JungleStyle = g_Config.m_ClJungleTheme != 0;

	// ---------------------------------------------------------------- layout (scalable)
	const float RequestedScale = std::clamp(g_Config.m_ClZzModernGuiScale, 50, 200) / 100.0f;
	const float Scale = std::max(0.35f, std::min({RequestedScale, Screen.w / 750.f, Screen.h / 470.f}));
	const float RailW = 46.0f * Scale, Gap = 10.0f * Scale, SearchH = 26.0f * Scale;
	const float Width = std::clamp(640.0f * Scale, 380.0f * Scale, Screen.w - 2.0f * (RailW + Gap) - 24.0f);
	const float Height = std::clamp(400.0f * Scale, 260.0f * Scale, Screen.h - SearchH - 3.0f * Gap - 24.0f);
	const float TotalW = RailW + Gap + Width;
	const float Slide = (1.0f - Open) * 16.0f * Scale;
	CUIRect Window;
	Window.x = Screen.x + (Screen.w - TotalW) / 2.0f + RailW + Gap;
	Window.y = Screen.y + (Screen.h - Height - SearchH - Gap) / 2.0f + Slide;
	Window.w = Width;
	Window.h = Height;

	// search filter
	const char *pSearch = m_ClickGuiSearchInput.GetString();
	auto Matches = [&](int i) {
		const int Catalog[] = {0, 1, 2, -1, -1, -1, 4, 5, -1, 6, -1};
		const bool Feature = i >= 0 && i < int(std::size(Catalog)) && GameClient()->m_ZZClickGui.CatalogMatches(Catalog[i], pSearch);
		return Feature || (i == CLICKGUI_MISC && GameClient()->m_ZZClickGui.CatalogMatches(3, pSearch)) || pSearch[0] == '\0' || str_find_nocase(s_apModuleNamesEn[i], pSearch) || str_find_nocase(s_apModuleNamesRu[i], pSearch) || str_find_nocase(s_apModuleKeywords[i], pSearch);
	};
	int NumShown = 0;
	for(int i = 0; i <= CLICKGUI_PAGE_SETTINGS; i++)
		NumShown += Matches(i);

	// icons rail
	const float ItemGap = (NumShown > 10 ? 4.0f : 6.0f) * Scale;
	const float ItemSize = std::clamp((Height + 16.0f * Scale - 24.0f * Scale + ItemGap) / std::max(1, NumShown) - ItemGap, 20.0f * Scale, 34.0f * Scale);
	const float RailH = std::max(1, NumShown) * (ItemSize + ItemGap) - ItemGap + 16.0f * Scale + (Matches(CLICKGUI_PAGE_SETTINGS) && NumShown > 1 ? 8.0f * Scale : 0.0f);
	CUIRect Rail;
	Rail.x = Window.x - Gap - RailW;
	Rail.w = RailW;
	Rail.h = RailH;
	Rail.y = Window.y + (Window.h - RailH) / 2.0f;

	CUIRect Search, Lang;
	{
		const float SearchW = std::min(240.0f * Scale, Window.w * 0.40f);
		const float LangW = 66.0f * Scale;
		const float TotalBarW = SearchW + 8.0f * Scale + LangW;
		CUIRect BarArea;
		BarArea.w = TotalBarW;
		BarArea.h = SearchH;
		BarArea.x = Window.x + (Window.w - TotalBarW) / 2.0f;
		BarArea.y = Window.y + Window.h + Gap;

		BarArea.VSplitLeft(SearchW, &Search, &Lang);
		Lang.VSplitLeft(8.0f * Scale, nullptr, &Lang);

		const CUIRect aAvoid[] = {Window, Rail, BarArea};
		RenderClickGuiBackdrop(Screen, Open, aAvoid, 3);
	}

	auto Panel = [&](const CUIRect &Rect, float Rounding) {
        if(g_Config.m_ClMioGuiCustom) {
            Rect.Draw(color_cast<ColorRGBA>(ColorHSLA(g_Config.m_ClMioGuiPanel)).WithAlpha(Opacity * Open), IGraphics::CORNER_ALL, Rounding);
            return;
        }
		for(int k = 4; k >= 1; k--)
		{
			CUIRect Shadow;
			Rect.Margin(-(float)k * 3.0f, &Shadow);
			Shadow.y += 3.0f;
			Shadow.Draw(ColorRGBA(0.0f, 0.0f, 0.0f, 0.07f * Open), IGraphics::CORNER_ALL, Rounding + k * 3.0f);
		}
		// The master glass toggle applies to the whole panel, for every palette.
		// Draw one lens before its contents instead of just decorating the title.
		if(ZZGlass::DrawGlass(Graphics(), Rect.x, Rect.y, Rect.w, Rect.h,
			Rounding, IGraphics::CORNER_ALL, Open, ColorRGBA(0.045f, 0.06f, 0.09f, 0.18f)))
			return;
		CUIRect Border;
		Rect.Margin(-1.0f, &Border);
		if(JungleStyle)
		{
			const int Decor = g_Config.m_ClClickGuiDecorStyle;
			  if(Decor == 1) // Liquid Glass
			{
				CUIRect Outer;
				Rect.Margin(-2.0f, &Outer);
				Outer.Draw(ColorRGBA(0.02f, 0.04f, 0.08f, 0.45f * Open), IGraphics::CORNER_ALL, Rounding + 2.0f);
				Border.Draw4(ColorRGBA(1.0f, 1.0f, 1.0f, 0.38f * Open), ColorRGBA(0.8f, 0.9f, 1.0f, 0.28f * Open), ColorRGBA(0.3f, 0.5f, 0.8f, 0.15f * Open), ColorRGBA(0.5f, 0.7f, 1.0f, 0.20f * Open), IGraphics::CORNER_ALL, Rounding + 1.0f);
				// Mio: real liquid glass shader, falls back to the flat gradient below
				if(!ZZGlass::DrawGlass(Graphics(), Rect.x, Rect.y, Rect.w, Rect.h, Rounding, IGraphics::CORNER_ALL, Open, ColorRGBA(0.05f, 0.08f, 0.13f, std::clamp(0.25f + Opacity * 0.35f, 0.0f, 0.7f))))
				Rect.Draw4(ColorRGBA(0.06f, 0.09f, 0.14f, Opacity * Open), ColorRGBA(0.05f, 0.08f, 0.12f, Opacity * Open), ColorRGBA(0.02f, 0.035f, 0.065f, Opacity * Open), ColorRGBA(0.025f, 0.04f, 0.075f, Opacity * Open), IGraphics::CORNER_ALL, Rounding);
			}
			else // Jungle
			{
				CUIRect Outer;
				Rect.Margin(-2.0f, &Outer);
				Outer.Draw(ColorRGBA(0.0f, 0.03f, 0.01f, 0.6f * Open), IGraphics::CORNER_ALL, Rounding + 2.0f);
				Border.Draw4(Jungle::A(Jungle::LIME, 0.42f * Open), Jungle::A(Jungle::MOSS, 0.42f * Open), Jungle::A(Jungle::MOSS, 0.22f * Open), Jungle::A(Jungle::LEAF_DARK, 0.3f * Open), IGraphics::CORNER_ALL, Rounding + 1.0f);
				Rect.Draw4(ColorRGBA(0.045f, 0.12f, 0.065f, Opacity * Open), ColorRGBA(0.035f, 0.10f, 0.055f, Opacity * Open), ColorRGBA(0.012f, 0.04f, 0.02f, Opacity * Open), ColorRGBA(0.02f, 0.055f, 0.03f, Opacity * Open), IGraphics::CORNER_ALL, Rounding);
			}
		}
		else
		{
			Border.Draw(ColorRGBA(1.0f, 1.0f, 1.0f, 0.07f * Open), IGraphics::CORNER_ALL, Rounding + 1.0f);
			// Mio: the glass theme uses the real liquid glass shader
			if(g_Config.m_ClZzTheme != 2 || !ZZGlass::DrawGlass(Graphics(), Rect.x, Rect.y, Rect.w, Rect.h, Rounding, IGraphics::CORNER_ALL, Open, ColorRGBA(0.055f, 0.06f, 0.075f, std::clamp(0.25f + Opacity * 0.35f, 0.0f, 0.7f))))
				Rect.Draw(ColorRGBA(0.055f, 0.06f, 0.075f, Opacity * Open), IGraphics::CORNER_ALL, Rounding);
		}
		CUIRect Top = Rect;
		Top.h = std::min(Rect.h, 60.0f);
		Top.Draw4(ColorRGBA(1.0f, 1.0f, 1.0f, 0.035f * Open), ColorRGBA(1.0f, 1.0f, 1.0f, 0.035f * Open), ColorRGBA(1.0f, 1.0f, 1.0f, 0.0f), ColorRGBA(1.0f, 1.0f, 1.0f, 0.0f), IGraphics::CORNER_T, Rounding);
	};

	// ---------------------------------------------------------------- main window
	Panel(Window, 13.0f);
	{
		Ui()->ClipEnable(&Window);
		const float Breath = 0.8f + 0.2f * std::sin(Time * 0.8f);
		for(int k = 0; k < 6; k++)
		{
			const float r = 200.0f - k * 30.0f;
			ClickGuiCircle(Window.x + 35.0f, Window.y + 10.0f, r, Accent.WithAlpha(0.012f * Breath * Open));
		}
		for(int k = 0; k < 4; k++)
		{
			const float r = 160.0f - k * 30.0f;
			ClickGuiCircle(Window.x + Window.w - 30.0f, Window.y + Window.h, r, Accent.WithAlpha(0.008f * Breath * Open));
		}
		Ui()->ClipDisable();
	}
	{
		CUIRect Line = Window;
		Line.h = 2.0f;
		Line.VMargin(Window.w * 0.3f, &Line);
		Line.Draw(Accent.WithAlpha(0.55f * Open), IGraphics::CORNER_ALL, 1.0f);
		CUIRect Glow;
		Line.Margin(-3.0f, &Glow);
		Glow.Draw(Accent.WithAlpha(0.12f * Open), IGraphics::CORNER_ALL, 3.0f);
	}

	// close button + hint (top right)
	{
		CUIRect Close;
		Close.w = Close.h = 20.0f;
		Close.x = Window.x + Window.w - Close.w - 8.0f;
		Close.y = Window.y + 8.0f;
		const bool Hot = Ui()->HotItem() == &s_CloseButton;
		Close.Draw(Hot ? ColorRGBA(0.95f, 0.3f, 0.35f, 0.85f) : (JungleStyle ? (g_Config.m_ClClickGuiDecorStyle == 1 ? ColorRGBA(1.0f, 1.0f, 1.0f, 0.14f) : ColorRGBA(0.3f, 0.7f, 0.25f, 0.12f)) : ColorRGBA(1.0f, 1.0f, 1.0f, 0.06f)), IGraphics::CORNER_ALL, 10.0f);
		if(Hot && JungleStyle)
		{
			const int Decor = g_Config.m_ClClickGuiDecorStyle;
			Jungle::Begin(Graphics());
			  if(Decor == 1)
			{
				Jungle::Circle(Graphics(), vec2(Close.x + 10.0f, Close.y + 10.0f), 8.0f, ColorRGBA(1.0f, 1.0f, 1.0f, 0.35f), 16);
				Jungle::Circle(Graphics(), vec2(Close.x + 8.5f, Close.y + 8.5f), 3.0f, ColorRGBA(1.0f, 1.0f, 1.0f, 0.75f), 12);
			}
			else
			{
				for(int k = 0; k < 5; k++)
				{
					const float Ang = Time * 0.8f + k * 2.0f * Jungle::PI / 5.0f;
					Jungle::Leaf(Graphics(), vec2(Close.x + 10.0f, Close.y + 10.0f) + vec2(std::cos(Ang), std::sin(Ang)) * 8.0f, Ang, 6.5f, 2.8f, ColorRGBA(0.7f, 0.1f, 0.15f, 1.0f), ColorRGBA(1.0f, 0.45f, 0.4f, 1.0f), 0.9f);
				}
			}
			Jungle::End(Graphics());
		}
		TextRender()->SetFontPreset(EFontPreset::ICON_FONT);
		TextRender()->SetRenderFlags(ETextRenderFlags::TEXT_RENDER_FLAG_ONLY_ADVANCE_WIDTH | ETextRenderFlags::TEXT_RENDER_FLAG_NO_X_BEARING | ETextRenderFlags::TEXT_RENDER_FLAG_NO_Y_BEARING | ETextRenderFlags::TEXT_RENDER_FLAG_NO_PIXEL_ALIGNMENT | ETextRenderFlags::TEXT_RENDER_FLAG_NO_OVERSIZE);
		TextRender()->TextColor(1.0f, 1.0f, 1.0f, Hot ? 1.0f : 0.6f);
		Ui()->DoLabel(&Close, FontIcon::XMARK, 9.5f, TEXTALIGN_MC);
		TextRender()->SetRenderFlags(0);
		TextRender()->SetFontPreset(EFontPreset::DEFAULT_FONT);
		TextRender()->TextColor(TextRender()->DefaultTextColor());
		if(Ui()->DoButtonLogic(&s_CloseButton, 0, &Close, BUTTONFLAG_LEFT))
		{
			SetClickGuiActive(false);
			return;
		}

		CUIRect Hint;
		Hint.w = 160.0f;
		Hint.h = SearchH;
		Hint.x = Window.x + Window.w - Hint.w - 6.0f;
		Hint.y = Window.y + Window.h + Gap;
		TextRender()->TextColor(0.6f, 0.63f, 0.72f, 0.7f * Open);
		char aHint[160];
		str_format(aHint, sizeof(aHint), LText("%s / Esc to close", "%s / Esc — закрыть"), Input()->KeyName(g_Config.m_ClZzClickGuiKey));
		Ui()->DoLabel(&Hint, aHint, 10.0f, TEXTALIGN_MR);
		TextRender()->TextColor(TextRender()->DefaultTextColor());
	}

	// ---------------------------------------------------------------- rail with the modules
	Panel(Rail, RailW / 2.0f);
	if(JungleStyle)
	{
		const int Decor = g_Config.m_ClClickGuiDecorStyle;
		Jungle::Begin(Graphics());
		  if(Decor == 1) // Liquid Glass
		{
			const float cx = Rail.x + Rail.w / 2.0f;
			Jungle::Circle(Graphics(), vec2(cx, Rail.y + 8.0f), 4.0f, ColorRGBA(1.0f, 1.0f, 1.0f, 0.4f * Open), 12);
			Jungle::Circle(Graphics(), vec2(cx, Rail.y + Rail.h - 8.0f), 3.0f, ColorRGBA(1.0f, 1.0f, 1.0f, 0.25f * Open), 10);
		}
		else // Jungle: leafy liana
		{
			Jungle::SVineStyle S;
			S.m_Thick = 1.6f;
			S.m_LeafSize = 7.0f;
			S.m_LeafEvery = 15.0f;
			S.m_FlowerChance = 0.0f;
			S.m_Sway = 0.5f;
			S.m_Alpha = 0.55f * Open;
			S.m_Curls = false;
			const float cx = Rail.x + Rail.w / 2.0f;
			Jungle::Vine(Graphics(), vec2(cx + 12.0f, Rail.y + 10.0f), vec2(cx - 22.0f, Rail.y + Rail.h * 0.3f), vec2(cx + 22.0f, Rail.y + Rail.h * 0.7f), vec2(cx - 10.0f, Rail.y + Rail.h - 8.0f), Time, 33, S);
		}
		Jungle::End(Graphics());
	}
	int HoveredItem = -1;
	CUIRect HoveredRect;
	{
		CUIRect Items;
		Rail.Margin(vec2((RailW - ItemSize) / 2.0f, 8.0f), &Items);
		float TargetY = -1.0f;
		std::vector<std::pair<int, CUIRect>> vItems;
		for(int Slot = 0; Slot <= CLICKGUI_PAGE_SETTINGS; Slot++)
		{
			const int i = Slot == CLICKGUI_MOVEMENT ? CLICKGUI_MISC : Slot == CLICKGUI_MISC ? CLICKGUI_MOVEMENT : Slot;
			if(!Matches(i))
				continue;
			if(i == CLICKGUI_PAGE_SETTINGS && NumShown > 1)
			{
				CUIRect Sep;
				Items.HSplitTop(8.0f, &Sep, &Items);
				Sep.HMargin(3.5f, &Sep);
				Sep.VMargin(6.0f, &Sep);
				Sep.Draw(ColorRGBA(1.0f, 1.0f, 1.0f, 0.08f), IGraphics::CORNER_ALL, 0.5f);
			}
			CUIRect Item;
			Items.HSplitTop(ItemSize, &Item, &Items);
			Items.HSplitTop(ItemGap, nullptr, &Items);
			vItems.emplace_back(i, Item);
			if(i == m_ClickGuiPage)
				TargetY = Item.y;
		}

		if(TargetY >= 0.0f)
		{
			if(m_ClickGuiIndicatorY < 0.0f || !Anim)
				m_ClickGuiIndicatorY = TargetY;
			else
				m_ClickGuiIndicatorY += (TargetY - m_ClickGuiIndicatorY) * std::min(1.0f, Dt * 18.0f);
			const float cx = Items.x + ItemSize / 2.0f, cy = m_ClickGuiIndicatorY + ItemSize / 2.0f;
			ClickGuiCircle(cx, cy, ItemSize / 2.0f + 3.5f, Accent.WithAlpha(0.14f * Open));
			if(JungleStyle)
			{
				const int Decor = g_Config.m_ClClickGuiDecorStyle;
				Jungle::Begin(Graphics());
				  if(Decor == 1) // Liquid Glass
				{
					Jungle::Circle(Graphics(), vec2(cx, cy), ItemSize / 2.0f + 5.0f, Accent.WithAlpha(0.22f * Open), 24);
					Jungle::Circle(Graphics(), vec2(cx - 2.0f, cy - 2.0f), ItemSize * 0.25f, ColorRGBA(1.0f, 1.0f, 1.0f, 0.45f * Open), 16);
				}
				else
				{
					const ColorRGBA Deep = Jungle::Mix(Accent, ColorRGBA(0.1f, 0.2f, 0.05f, 1.0f), 0.45f);
					const ColorRGBA Bright = Jungle::Mix(Accent, ColorRGBA(1.0f, 1.0f, 1.0f, 1.0f), 0.35f);
					for(int k = 0; k < 8; k++)
					{
						const float Ang = Time * 0.35f + k * 2.0f * Jungle::PI / 8.0f;
						Jungle::Leaf(Graphics(), vec2(cx, cy) + vec2(std::cos(Ang), std::sin(Ang)) * (ItemSize * 0.30f), Ang, ItemSize * 0.34f, ItemSize * 0.14f, Deep, Bright, 0.95f * Open);
					}
				}
				Jungle::End(Graphics());
			}
			ClickGuiCircle(cx, cy, ItemSize / 2.0f, Accent.WithAlpha(0.92f * Open));
		}

		for(auto &[i, Item] : vItems)
		{
			const bool Selected = i == m_ClickGuiPage;
			const bool Hot = Ui()->HotItem() == &s_aModuleButtons[i];
			const float cx = Item.x + Item.w / 2.0f, cy = Item.y + Item.h / 2.0f;
			if(!Selected)
				ClickGuiCircle(cx, cy, ItemSize / 2.0f, JungleStyle ? ColorRGBA(0.35f, 0.75f, 0.3f, Hot ? 0.22f : 0.08f) : ColorRGBA(1.0f, 1.0f, 1.0f, Hot ? 0.12f : 0.05f));

			const ColorRGBA IconColor = Selected ? ColorRGBA(1.0f, 1.0f, 1.0f, Open) : ColorRGBA(0.78f, 0.8f, 0.88f, (Hot ? 1.0f : 0.75f) * Open);
			ClickGuiDrawModuleIcon(i, Item, Hot && !Selected ? 14.5f : 13.5f, IconColor);

			if(i < CLICKGUI_NUM_MODULES && ClickGuiModuleEnabled(i))
			{
				const float Pulse = 0.75f + 0.25f * std::sin(Time * 3.0f + i);
				ClickGuiCircle(cx + 11.0f, cy - 11.0f, 5.0f, ColorRGBA(0.055f, 0.06f, 0.075f, Open));
				ClickGuiCircle(cx + 11.0f, cy - 11.0f, 3.0f, JungleStyle ? Jungle::FIREFLY.WithAlpha(Pulse * Open) : ColorRGBA(0.35f, 0.92f, 0.52f, Pulse * Open));
			}

			const int Click = Ui()->DoButtonLogic(&s_aModuleButtons[i], Selected, &Item, BUTTONFLAG_LEFT | BUTTONFLAG_RIGHT);
			if(Click == 1)
				m_ClickGuiPage = i;
			else if(Click == 2 && i < CLICKGUI_NUM_MODULES)
			{
				if(int *pConfig = ClickGuiModuleConfig(i))
					*pConfig ^= 1;
				else if(i == CLICKGUI_FENTBOT)
					FentBotQuickToggle();
				else
					m_ClickGuiPage = i;
			}
			if(Hot)
			{
				HoveredItem = i;
				HoveredRect = Item;
			}
		}
	}

	// ---------------------------------------------------------------- search & lang (under the window)
	{
		Panel(Search, SearchH / 2.0f);
		CUIRect Icon, Box;
		Search.VMargin(10.0f, &Box);
		Box.VSplitLeft(16.0f, &Icon, &Box);
		TextRender()->SetFontPreset(EFontPreset::ICON_FONT);
		TextRender()->SetRenderFlags(ETextRenderFlags::TEXT_RENDER_FLAG_ONLY_ADVANCE_WIDTH | ETextRenderFlags::TEXT_RENDER_FLAG_NO_X_BEARING | ETextRenderFlags::TEXT_RENDER_FLAG_NO_Y_BEARING | ETextRenderFlags::TEXT_RENDER_FLAG_NO_PIXEL_ALIGNMENT | ETextRenderFlags::TEXT_RENDER_FLAG_NO_OVERSIZE);
		TextRender()->TextColor(0.7f, 0.73f, 0.82f, 0.8f * Open);
		Ui()->DoLabel(&Icon, FontIcon::MAGNIFYING_GLASS, 10.5f, TEXTALIGN_ML);
		TextRender()->SetRenderFlags(0);
		TextRender()->SetFontPreset(EFontPreset::DEFAULT_FONT);
		TextRender()->TextColor(TextRender()->DefaultTextColor());
		Box.HMargin(3.0f, &Box);
		const char *pEmptyMsg = LText("Search...", "Поиск...");
		m_ClickGuiSearchInput.SetEmptyText(pEmptyMsg);
		CUi::ms_ClickGuiStyle = true;
		Ui()->DoClearableEditBox(&m_ClickGuiSearchInput, &Box, 11.0f);
		CUi::ms_ClickGuiStyle = false;

		// language switcher button [ EN | RU ]
		Panel(Lang, 6.0f);
		CUIRect LangEn, LangRu;
		Lang.VSplitMid(&LangEn, &LangRu);
		const bool EnSelected = g_Config.m_ClClickGuiLanguage == 0;
		const bool RuSelected = g_Config.m_ClClickGuiLanguage == 1;
		if(EnSelected)
			LangEn.Draw(Accent.WithAlpha(0.75f * Open), IGraphics::CORNER_L, 5.0f);
		if(RuSelected)
			LangRu.Draw(Accent.WithAlpha(0.75f * Open), IGraphics::CORNER_R, 5.0f);
		ClickGuiLabel(LangEn, "EN", 10.0f, EnSelected ? ColorRGBA(1, 1, 1, 1) : ColorRGBA(0.7f, 0.7f, 0.75f, 0.7f), TEXTALIGN_MC);
		ClickGuiLabel(LangRu, "RU", 10.0f, RuSelected ? ColorRGBA(1, 1, 1, 1) : ColorRGBA(0.7f, 0.7f, 0.75f, 0.7f), TEXTALIGN_MC);
		static CButtonContainer s_LangEnBtn, s_LangRuBtn;
		if(Ui()->DoButtonLogic(&s_LangEnBtn, EnSelected, &LangEn, BUTTONFLAG_LEFT))
			g_Config.m_ClClickGuiLanguage = 0;
		if(Ui()->DoButtonLogic(&s_LangRuBtn, RuSelected, &LangRu, BUTTONFLAG_LEFT))
			g_Config.m_ClClickGuiLanguage = 1;

		if(Ui()->CheckActiveItem(&m_ClickGuiSearchInput) && pSearch[0] != '\0' && Ui()->ConsumeHotkey(CUi::HOTKEY_ENTER))
		{
			for(int i = 0; i <= CLICKGUI_PAGE_SETTINGS; i++)
				if(Matches(i))
				{
					m_ClickGuiPage = i;
					break;
				}
		}
		if(!Matches(m_ClickGuiPage))
			for(int i = 0; i <= CLICKGUI_PAGE_SETTINGS; i++)
				if(Matches(i))
				{
					m_ClickGuiPage = i;
					break;
				}
	}

	// ---------------------------------------------------------------- the page of the selected module
	CUIRect Content;
	Window.Margin(vec2(16.0f, 14.0f), &Content);
	// Keep the content anchored while switches animate.
	(void)PageIn;
	CUi::ms_ClickGuiStyle = true;
	CUIRect PageClip;
	Window.Margin(vec2(2.0f, 2.0f), &PageClip);
	Ui()->ClipEnable(&PageClip);
	switch(m_ClickGuiPage)
	{
	case CLICKGUI_COMBAT: RenderClickGuiCombat(Content); break;
	case CLICKGUI_MOVEMENT: RenderClickGuiMovement(Content); break;
	case CLICKGUI_RENDER: RenderClickGuiRender(Content); break;
	case CLICKGUI_AUTOUNFREEZE: RenderSettingsAutoUnfreeze(Content); break;
	case CLICKGUI_TAS: RenderSettingsTas(Content); break;
	case CLICKGUI_FENTBOT: RenderSettingsFentBot(Content); break;
	case CLICKGUI_MISC: RenderClickGuiMisc(Content); break;
	case CLICKGUI_VISUAL: RenderClickGuiVisual(Content); break;
	case CLICKGUI_THEMES: RenderClickGuiThemes(Content); break;
	case CLICKGUI_CLIENT: GameClient()->m_ZZClickGui.RenderCatalogPage(Content, 6); break;
	case CLICKGUI_PAGE_SETTINGS: RenderClickGuiSettings(Content); break;
	}
	if(m_pClickGuiScroll)
		ClickGuiEndBody();
	Ui()->ClipDisable();
	CUi::ms_ClickGuiStyle = false;

	// seasonal frame
	if(JungleStyle)
	{
		const int Decor = g_Config.m_ClClickGuiDecorStyle;
		Jungle::VineFrame(Graphics(), Window.x, Window.y, Window.w, Window.h, Time, 21, 1.05f, Open, true, Decor);
		Jungle::VineFrame(Graphics(), Rail.x, Rail.y, Rail.w, Rail.h, Time, 22, 0.70f, Open, false, Decor);
	}

	// ---------------------------------------------------------------- tooltip of the hovered icon
	if(HoveredItem >= 0)
	{
		const char *pName = (g_Config.m_ClClickGuiLanguage == 1) ? s_apModuleNamesRu[HoveredItem] : s_apModuleNamesEn[HoveredItem];
		const bool HasSwitch = HoveredItem < CLICKGUI_NUM_MODULES;
		const char *pSub = !HasSwitch ? "" : (ClickGuiModuleEnabled(HoveredItem) ? LText("On  -  right click: off", "Вкл  -  ПКМ: выкл") : LText("Off  -  right click: on", "Выкл  -  ПКМ: вкл"));
		const float NameW = TextRender()->TextWidth(11.5f, pName);
		const float SubW = TextRender()->TextWidth(9.0f, pSub);
		CUIRect Tip;
		Tip.w = std::max(NameW, SubW) + 22.0f;
		Tip.h = HasSwitch ? 34.0f : 22.0f;
		Tip.x = Rail.x + Rail.w + 8.0f;
		Tip.y = HoveredRect.y + HoveredRect.h / 2.0f - Tip.h / 2.0f;
		CUIRect Shadow = Tip;
		Shadow.Margin(-3.0f, &Shadow);
		Shadow.y += 2.0f;
		Shadow.Draw(ColorRGBA(0.0f, 0.0f, 0.0f, 0.3f), IGraphics::CORNER_ALL, 10.0f);
		if(JungleStyle)
		{
			const int Decor = g_Config.m_ClClickGuiDecorStyle;
			CUIRect TipBorder;
			Tip.Margin(-1.0f, &TipBorder);
			if(Decor == 1) // Liquid Glass
			{
				TipBorder.Draw(ColorRGBA(1.0f, 1.0f, 1.0f, 0.22f), IGraphics::CORNER_ALL, 9.0f);
				Tip.Draw4(ColorRGBA(0.08f, 0.12f, 0.18f, 0.95f), ColorRGBA(0.06f, 0.10f, 0.15f, 0.95f), ColorRGBA(0.02f, 0.04f, 0.08f, 0.97f), ColorRGBA(0.03f, 0.05f, 0.09f, 0.97f), IGraphics::CORNER_ALL, 8.0f);
			}


			else
			{
				TipBorder.Draw(Jungle::A(Jungle::LIME, 0.4f), IGraphics::CORNER_ALL, 9.0f);
				Tip.Draw4(ColorRGBA(0.07f, 0.17f, 0.09f, 0.97f), ColorRGBA(0.07f, 0.17f, 0.09f, 0.97f), ColorRGBA(0.03f, 0.08f, 0.04f, 0.97f), ColorRGBA(0.03f, 0.08f, 0.04f, 0.97f), IGraphics::CORNER_ALL, 8.0f);
			}
		}
		else
			Tip.Draw(ColorRGBA(0.11f, 0.12f, 0.15f, 0.97f), IGraphics::CORNER_ALL, 8.0f);
		CUIRect Bar = Tip;
		Bar.w = 3.0f;
		Bar.HMargin(6.0f, &Bar);
		Bar.x += 4.0f;
		Bar.Draw(Accent, IGraphics::CORNER_ALL, 1.5f);
		CUIRect NameRect, SubRect;
		Tip.VMargin(12.0f, &Tip);
		if(HasSwitch)
		{
			Tip.HMargin(3.0f, &Tip);
			Tip.HSplitMid(&NameRect, &SubRect);
		}
		else
			NameRect = Tip;
		TextRender()->TextColor(0.95f, 0.96f, 1.0f, 1.0f);
		Ui()->DoLabel(&NameRect, pName, 11.5f, TEXTALIGN_ML);
		if(HasSwitch)
		{
			TextRender()->TextColor(0.62f, 0.65f, 0.75f, 1.0f);
			Ui()->DoLabel(&SubRect, pSub, 9.0f, TEXTALIGN_ML);
		}
		TextRender()->TextColor(TextRender()->DefaultTextColor());
	}

	// ---------------------------------------------------------------- Better Tips floating tooltip
	if(HoveredItem < 0 && g_Config.m_ClZzBetterTips && s_ModernTooltip.m_pDesc)
	{
		const int ElapsedMs = (int)((time_get() - s_ModernTooltip.m_HoverStartTime) * 1000 / time_freq());
		if(ElapsedMs >= g_Config.m_ClZzBetterTipsDelay)
		{
            const float TipW = std::min(Window.w - 20.f, TextRender()->TextWidth(10.f, s_ModernTooltip.m_pDesc) + 20.f);
            const float TipX = std::clamp(s_ModernTooltip.m_Pos.x + 12.f, Window.x + 10.f, Window.x + Window.w - TipW - 10.f);
            const float TipY = std::clamp(s_ModernTooltip.m_Pos.y + 14.f, Window.y + 10.f, Window.y + Window.h - 34.f);
            CUIRect TipRect = {TipX, TipY, TipW, 24.f};
            TipRect.Draw(ColorRGBA(.04f, .045f, .06f, .96f), IGraphics::CORNER_ALL, 4.f);
            CTextCursor Tip;
            Tip.SetPosition(vec2(TipX + 10.f, TipY + 7.f));
            Tip.m_FontSize = 10.f;
            Tip.m_LineWidth = TipW - 20.f;
            Tip.m_Flags = TEXTFLAG_RENDER | TEXTFLAG_STOP_AT_END;
            TextRender()->TextColor(.85f, .87f, .91f, 1.f);
            TextRender()->TextEx(&Tip, s_ModernTooltip.m_pDesc);
            TextRender()->TextColor(TextRender()->DefaultTextColor());
		}
	}
	if(!s_ModernItemHoveredThisFrame)
	{
		s_ModernTooltip.m_pDesc = nullptr;
		s_ModernTooltip.m_pLastItem = nullptr;
	}
}
