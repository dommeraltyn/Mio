/* (c) Magnus Auvinen. See licence.txt in the root of the distribution for more information. */
/* If you are missing that file, acquire a complete release at teeworlds.com.                */
#include "menus_start.h"
#include <algorithm>
#include <chrono>
#include <cmath>
#include "menus_visuals.h"

#include <engine/client/updater.h>
#include <engine/font_icons.h>
#include <engine/graphics.h>
#include <engine/keys.h>
#include <engine/serverbrowser.h>
#include <engine/shared/config.h>
#include <engine/textrender.h>

#include <generated/client_data.h>

#include <game/client/gameclient.h>
#include <game/client/ui.h>
#include <game/localization.h>
#include <game/version.h>

#if defined(CONF_PLATFORM_ANDROID)
#include <android/android_main.h>
#endif

using namespace std::chrono_literals;

static void RenderWinterDecorations(IGraphics *pGraphics, const CUIRect &View, float Time)
{
	const auto WireY = [&](float T) {
		const float Arc = std::sin(T * 3.141593f * 4.f);
		return View.y + 3.f + 12.f * Arc * Arc;
	};
	pGraphics->TextureClear();
	pGraphics->LinesBegin();
	pGraphics->SetColor(.37f, .47f, .42f, 1.f);
	for(int i = 0; i < 80; ++i)
	{
		const float A = i / 80.f, B = (i + 1) / 80.f;
		IGraphics::CLineItem Line(View.x + A * View.w, WireY(A), View.x + B * View.w, WireY(B));
		pGraphics->LinesDraw(&Line, 1);
	}
	pGraphics->LinesEnd();

	pGraphics->QuadsBegin();
	const ColorRGBA aBulbs[] = {{1.f, .71f, .29f, 1.f}, {.42f, .87f, .78f, 1.f}, {1.f, .43f, .46f, 1.f}};
	const int Count = std::max(8, int(View.w / 24.f));
	for(int i = 0; i < Count; ++i)
	{
		const float T = (i + .5f) / Count;
		const float X = View.x + T * View.w, Y = WireY(T) + 2.f;
		const ColorRGBA C = aBulbs[i % 3];
		pGraphics->SetColor(C.r, C.g, C.b, .14f + .045f * std::sin(Time + i));
		pGraphics->DrawCircle(X, Y, 5.f, 16);
		pGraphics->SetColor(C);
		pGraphics->DrawCircle(X, Y, 2.1f, 12);
	}
	for(int i = 0; i < 95; ++i)
	{
		const float X = std::fmod(i * 127.31f + 5.f * std::sin(Time + i), View.w);
		const float Y = std::fmod(i * 73.53f + Time * (8.f + i % 7), View.h);
		pGraphics->SetColor(.90f, .97f, 1.f, .20f + .10f * (i % 4));
		pGraphics->DrawCircle(View.x + std::abs(X), View.y + Y, .65f + .28f * (i % 5), 8);
	}
	pGraphics->SetColor(1.f, 1.f, 1.f, 1.f);
	pGraphics->QuadsEnd();
}

void CMenusStart::RenderStartMenu(CUIRect MainView)
{
	GameClient()->m_MenuBackground.ChangePosition(CMenuBackground::POS_START);

	// --- Анимация появления: перезапускается, когда меню не рисовалось > 200мс ---
	static std::chrono::nanoseconds s_AnimStart{0}, s_AnimLast{0};
	const std::chrono::nanoseconds AnimNow = time_get_nanoseconds();
	if(AnimNow - s_AnimLast > 200ms)
		s_AnimStart = AnimNow;
	s_AnimLast = AnimNow;

	const bool Fx = g_Config.m_ClZzVisualEffects && g_Config.m_ClZzVisualEffectsMenu && !g_Config.m_ClMioMenuCalm;
	const float SpeedMul = std::clamp(g_Config.m_ClZzAnimationSpeed, 25, 200) / 100.0f;
	const float Elapsed = (float)((AnimNow - s_AnimStart).count() / 1000000000.0) * SpeedMul;

	if(g_Config.m_ClMioWinterMenu)
		RenderWinterDecorations(Graphics(), MainView, Fx ? Elapsed : 0.f);

	// Прогресс элемента 0..1 (ease-out cubic) со ступенчатой задержкой
	const auto Entrance = [&](int Index) {
		if(!Fx)
			return 1.0f;
		const float T = std::clamp((Elapsed - Index * 0.06f) / 0.35f, 0.0f, 1.0f);
		return 1.0f - (1.0f - T) * (1.0f - T) * (1.0f - T);
	};

	// --- Стиль ---

	const float Pad = 40.0f; // отступ от правого края
	const float ColW = 248.0f; // ширина колонки
	const float Gap = 8.0f;
	const float BtnH = 38.0f;
	const ColorRGBA NoBg(0, 0, 0, 0);


	// --- Логотип справа: fade-in + лёгкое парение ---
	const float LogoE = Entrance(0);
	const float Bob = Fx ? std::sin(Elapsed * 1.4f) * 2.5f * LogoE : 0.0f;
	Graphics()->TextureSet(g_pData->m_aImages[IMAGE_BANNER].m_Id);
	Graphics()->QuadsBegin();
	Graphics()->SetColor(1, 1, 1, LogoE);
	IGraphics::CQuadItem QuadItem(MainView.x + MainView.w - Pad - 260.0f + (1.0f - LogoE) * 20.0f, MainView.y + 25.0f + Bob, 270, 105);
	Graphics()->QuadsDrawTL(&QuadItem, 1);
	Graphics()->QuadsEnd();

	// --- Колонка кнопок справа ---
	CUIRect Column;
	MainView.VSplitRight(Pad, &Column, nullptr);
	Column.VSplitRight(ColW, nullptr, &Column);
	Column.HSplitTop(170.0f, nullptr, &Column);

	// Одна кнопка колонки: выезжает справа, без фона
	const auto Btn = [&](int Idx, CButtonContainer *pId, const char *pLabel) {
		CUIRect B;
		Column.HSplitTop(BtnH, &B, &Column);
		Column.HSplitTop(Gap, nullptr, &Column);
		B.x += (1.0f - Entrance(Idx)) * 30.0f;
		const bool Clicked = GameClient()->m_Menus.DoButton_Menu(pId, pLabel, 0, &B, BUTTONFLAG_LEFT, nullptr, IGraphics::CORNER_ALL, 8.0f, 0.5f, NoBg);
		if(g_Config.m_ClMioWinterMenu)
		{
			Graphics()->TextureClear();
			Graphics()->QuadsBegin();
			for(int i = 0; i < 9; ++i)
			{
				Graphics()->SetColor(.86f, .95f, 1.f, (.43f + .09f * (i % 4)) * Entrance(Idx));
				Graphics()->DrawCircle(B.x + B.w - 12.f - (i * 13 % 57), B.y + 4.f + (i * 7 % 10), .8f + .3f * (i % 3), 10);
			}
			Graphics()->QuadsEnd();
		}
		return Clicked;
	};

	int NewPage = -1;

	{
		static CButtonContainer s_Play;
		if(Btn(1, &s_Play, Localize("Play", "Start menu")) || Ui()->ConsumeHotkey(CUi::HOTKEY_ENTER) || CheckHotKey(KEY_P))
			NewPage = g_Config.m_UiPage >= CMenus::PAGE_INTERNET && g_Config.m_UiPage <= CMenus::PAGE_FAVORITE_COMMUNITY_5 ? g_Config.m_UiPage : CMenus::PAGE_INTERNET;
	}
	{
		static CButtonContainer s_Demo;
		if(Btn(2, &s_Demo, Localize("Demos")) || CheckHotKey(KEY_D))
			NewPage = CMenus::PAGE_DEMOS;
	}
	{
		static CButtonContainer s_Editor;
		if(Btn(3, &s_Editor, Localize("Editor")) || CheckHotKey(KEY_E))
		{
			g_Config.m_ClEditor = 1;
			Input()->MouseModeRelative();
		}
	}
	{
		static CButtonContainer s_Server;
		const bool Running = GameClient()->m_LocalServer.IsServerRunning();
		if(Btn(4, &s_Server, Running ? Localize("Stop server") : Localize("Run server")) || CheckHotKey(KEY_R))
		{
			if(Running)
				GameClient()->m_LocalServer.KillServer();
			else
				GameClient()->m_LocalServer.RunServer({});
		}
	}
	{
		static CButtonContainer s_Settings;
		if(Btn(5, &s_Settings, Localize("Settings")) || CheckHotKey(KEY_S))
			NewPage = CMenus::PAGE_SETTINGS;
	}
	{
		static CButtonContainer s_Quit;
		bool UsedEscape = false;
		if(Btn(6, &s_Quit, Localize("Quit")) || (UsedEscape = Ui()->ConsumeHotkey(CUi::HOTKEY_ESCAPE)) || CheckHotKey(KEY_Q))
		{
			if(UsedEscape || GameClient()->Editor()->HasUnsavedData() || (GameClient()->CurrentRaceTime() / 60 >= g_Config.m_ClConfirmQuitTime && g_Config.m_ClConfirmQuitTime >= 0))
				GameClient()->m_Menus.ShowQuitPopup();
			else
				Client()->Quit();
		}
	}

	// --- Ссылки справа над версией: в один ряд, без фона ---
	{
		CUIRect Links, Left, Right;
		MainView.VSplitRight(Pad, &Links, nullptr);
		Links.VSplitRight(ColW, nullptr, &Links);
		Links.HSplitBottom(70.0f, nullptr, &Links);
		Links.HSplitTop(20.0f, &Links, nullptr);
		Links.VSplitMid(&Left, &Right, Gap);
		const float Slide = (1.0f - Entrance(7)) * 30.0f;
		Left.x += Slide;
		Right.x += Slide;

		static CButtonContainer s_Telegram, s_News;
		if(GameClient()->m_Menus.DoButton_Menu(&s_Telegram, Localize("Telegram"), 0, &Left, BUTTONFLAG_LEFT, nullptr, IGraphics::CORNER_ALL, 6.0f, 0.0f, NoBg))
			Client()->ViewLink("https://t.me/ddnetsam");
		if(GameClient()->m_Menus.DoButton_Menu(&s_News, Localize("News"), 0, &Right, BUTTONFLAG_LEFT, nullptr, IGraphics::CORNER_ALL, 6.0f, 0.0f, NoBg) || CheckHotKey(KEY_N))
			Client()->ViewLink("https://t.me/ddnetsam");
	}

	// render version
	CUIRect CurVersion, ConsoleButton;
	MainView.HSplitBottom(45.0f, nullptr, &CurVersion);
	CurVersion.VSplitRight(40.0f, &CurVersion, nullptr);
	CurVersion.HSplitTop(20.0f, &ConsoleButton, &CurVersion);
	CurVersion.HSplitTop(5.0f, nullptr, &CurVersion);
	ConsoleButton.VSplitRight(40.0f, nullptr, &ConsoleButton);
	Ui()->DoLabel(&CurVersion, UI_CLIENT_VERSION_LABEL, 14.0f, TEXTALIGN_MR);

	CUIRect TClientVersion;
	MainView.HSplitTop(15.0f, &TClientVersion, &MainView);
	TClientVersion.VSplitRight(40.0f, &TClientVersion, nullptr);
	char aTBuf[64];
	str_format(aTBuf, sizeof(aTBuf), "%s %s", UI_CLIENT_NAME, UI_CLIENT_VERSION_LABEL);
	Ui()->DoLabel(&TClientVersion, aTBuf, 14.0f, TEXTALIGN_MR);
#if 0 // Legacy base updater is not exposed in Mio.
	CUIRect UpdateToDateText;
	MainView.HSplitTop(15.0f, &UpdateToDateText, nullptr);
	UpdateToDateText.VSplitRight(40.0f, &UpdateToDateText, nullptr);
	if(!GameClient()->m_TClient.NeedUpdate() && GameClient()->m_TClient.m_FetchedTClientInfo)
	{
		Ui()->DoLabel(&UpdateToDateText, TCLocalize("(On Latest)"), 14.0f, TEXTALIGN_MR);
	}
	else
	{
		Ui()->DoLabel(&UpdateToDateText, TCLocalize("(Fetching Update Info)"), 14.0f, TEXTALIGN_MR);
	}
#endif
	static CButtonContainer s_ConsoleButton;
	TextRender()->SetFontPreset(EFontPreset::ICON_FONT);
	TextRender()->SetRenderFlags(ETextRenderFlags::TEXT_RENDER_FLAG_ONLY_ADVANCE_WIDTH | ETextRenderFlags::TEXT_RENDER_FLAG_NO_X_BEARING | ETextRenderFlags::TEXT_RENDER_FLAG_NO_Y_BEARING | ETextRenderFlags::TEXT_RENDER_FLAG_NO_PIXEL_ALIGNMENT | ETextRenderFlags::TEXT_RENDER_FLAG_NO_OVERSIZE);
	if(GameClient()->m_Menus.DoButton_Menu(&s_ConsoleButton, FontIcon::TERMINAL, 0, &ConsoleButton, BUTTONFLAG_LEFT, nullptr, IGraphics::CORNER_ALL, 5.0f, 0.0f, NoBg))
	{
		GameClient()->m_GameConsole.Toggle(CGameConsole::CONSOLETYPE_LOCAL);
	}
	TextRender()->SetRenderFlags(0);
	TextRender()->SetFontPreset(EFontPreset::DEFAULT_FONT);

	// Строка обновления: слева внизу, не пересекается с правой колонкой
	CUIRect VersionUpdate;
	MainView.HSplitBottom(20.0f, nullptr, &VersionUpdate);
	VersionUpdate.VSplitLeft(Pad, nullptr, &VersionUpdate);
	VersionUpdate.VSplitRight(Pad + ColW + 20.0f, &VersionUpdate, nullptr);
#if 0 // Legacy base updater is not exposed in Mio.
	CUIRect UpdateButton;
	VersionUpdate.VSplitRight(100.0f, &VersionUpdate, &UpdateButton);
	VersionUpdate.VSplitRight(10.0f, &VersionUpdate, nullptr);

	char aBuf[128];
	const IUpdater::EUpdaterState State = Updater()->GetCurrentState();
	const bool NeedUpdate = GameClient()->m_TClient.NeedUpdate();

	if(State == IUpdater::CLEAN && NeedUpdate)
	{
		static CButtonContainer s_VersionUpdate;
		if(GameClient()->m_Menus.DoButton_Menu(&s_VersionUpdate, Localize("Update now"), 0, &UpdateButton, BUTTONFLAG_LEFT, 0, IGraphics::CORNER_ALL, 5.0f, 0.0f, ColorRGBA(0.0f, 0.0f, 0.0f, 0.25f)))
		{
			Updater()->InitiateUpdate();
		}
	}
	else if(State == IUpdater::NEED_RESTART)
	{
		static CButtonContainer s_VersionUpdate;
		if(GameClient()->m_Menus.DoButton_Menu(&s_VersionUpdate, Localize("Restart"), 0, &UpdateButton, BUTTONFLAG_LEFT, 0, IGraphics::CORNER_ALL, 5.0f, 0.0f, ColorRGBA(0.0f, 0.0f, 0.0f, 0.25f)))
		{
			Client()->Restart();
		}
	}
	else if(State >= IUpdater::GETTING_MANIFEST && State < IUpdater::NEED_RESTART)
	{
		Ui()->RenderProgressBar(UpdateButton, Updater()->GetCurrentPercent() / 100.0f);
	}

	if(State == IUpdater::CLEAN && NeedUpdate)
	{
		str_format(aBuf, sizeof(aBuf), Localize("TClient %s is out!"), GameClient()->m_TClient.m_aVersionStr);
		TextRender()->TextColor(1.0f, 0.4f, 0.4f, 1.0f);
	}
	else if(State == IUpdater::CLEAN)
	{
		aBuf[0] = '\0';
	}
	else if(State >= IUpdater::GETTING_MANIFEST && State < IUpdater::NEED_RESTART)
	{
		char aCurrentFile[64];
		Updater()->GetCurrentFile(aCurrentFile, sizeof(aCurrentFile));
		str_format(aBuf, sizeof(aBuf), Localize("Downloading %s:"), aCurrentFile);
	}
	else if(State == IUpdater::FAIL)
	{
		str_copy(aBuf, Localize("Update failed! Check log…"));
		TextRender()->TextColor(1.0f, 0.4f, 0.4f, 1.0f);
	}
	else if(State == IUpdater::NEED_RESTART)
	{
		str_copy(aBuf, Localize("DDNet Client updated!"));
		TextRender()->TextColor(1.0f, 0.4f, 0.4f, 1.0f);
	}
	Ui()->DoLabel(&VersionUpdate, aBuf, 14.0f, TEXTALIGN_ML);
	TextRender()->TextColor(TextRender()->DefaultTextColor());
#elif defined(CONF_INFORM_UPDATE)
	if(str_comp(Client()->LatestVersion(), "0") != 0 && false)
	{
		CUIRect DownloadButton;
		VersionUpdate.VSplitRight(100.0f, &VersionUpdate, &DownloadButton);
		VersionUpdate.VSplitRight(10.0f, &VersionUpdate, nullptr);

		static CButtonContainer s_DownloadButton;
		if(GameClient()->m_Menus.DoButton_Menu(&s_DownloadButton, Localize("Download"), 0, &DownloadButton, BUTTONFLAG_LEFT, 0, IGraphics::CORNER_ALL, 5.0f, 0.0f, ColorRGBA(0.0f, 0.0f, 0.0f, 0.25f)))
		{
			Client()->ViewLink("https://ddnet.org/downloads/");
		}

		char aBuf[64];
		str_format(aBuf, sizeof(aBuf), Localize("DDNet %s is out!"), Client()->LatestVersion());
		SLabelProperties UpdateLabelProps;
		UpdateLabelProps.SetColor(ColorRGBA(1.0f, 0.4f, 0.4f, 1.0f));
		Ui()->DoLabel(&VersionUpdate, aBuf, 14.0f, TEXTALIGN_ML, UpdateLabelProps);
	}
#endif


	if(NewPage != -1)
	{
		GameClient()->m_Menus.StartShowBrowserTransition(NewPage);
	}
}

bool CMenusStart::CheckHotKey(int Key) const
{
	return Ui()->Enabled() && !Input()->ShiftIsPressed() && !Input()->ModifierIsPressed() && !Input()->AltIsPressed() && // no modifier
	       Input()->KeyPress(Key) &&
	       !GameClient()->m_GameConsole.IsActive();
}