/* (c) DDNet TAS mod. FentBot (offline TAS path finder) page of the ClickGUI. */
// This file is compiled as part of menus_settings.cpp (see the #include at the end of that file).
// Do NOT add it to CMakeLists.txt.
#include "menus.h"

#include <base/str.h>

#include <engine/graphics.h>
#include <engine/shared/config.h>

#include <game/client/gameclient.h>
#include <game/client/ui.h>

#include <algorithm>

namespace
{
struct SFentPreset
{
	const char *m_pName;
	const char *m_pHint;
	int m_Beam;
	int m_Branch;
	int m_Segment;
	int m_Budget;
};

const SFentPreset gs_aFentPresets[] = {
	{"Fast", "small beam, quick answers", 24, 24, 8, 20},
	{"Balanced", "default settings", 48, 48, 6, 25},
	{"Quality", "wider beam, finer moves", 128, 64, 5, 40},
	{"Extreme", "very slow, best results", 400, 120, 4, 60},
};
constexpr int NUM_FENT_PRESETS = (int)(sizeof(gs_aFentPresets) / sizeof(gs_aFentPresets[0]));

int FentCurrentPreset()
{
	for(int i = 0; i < NUM_FENT_PRESETS; i++)
	{
		const SFentPreset &P = gs_aFentPresets[i];
		if(g_Config.m_ClFentBeam == P.m_Beam && g_Config.m_ClFentBranch == P.m_Branch && g_Config.m_ClFentSegment == P.m_Segment)
			return i;
	}
	return -1;
}

void FentApplyPreset(int Index)
{
	const SFentPreset &P = gs_aFentPresets[Index];
	g_Config.m_ClFentBeam = P.m_Beam;
	g_Config.m_ClFentBranch = P.m_Branch;
	g_Config.m_ClFentSegment = P.m_Segment;
}

void FentResetDefaults()
{
	g_Config.m_ClFentBeam = 48;
	g_Config.m_ClFentBranch = 48;
	g_Config.m_ClFentSegment = 6;
	g_Config.m_ClFentThreads = 0;
	g_Config.m_ClFentMaxTime = 90;
	g_Config.m_ClFentStagnation = 10;
	g_Config.m_ClFentFreezeCost = 25;
	g_Config.m_ClFentWeapons = 1;
	g_Config.m_ClFentDraw = 1;
}
} // namespace

// sidebar switch: off -> start a search (to the point if one is picked, else to the finish),
// on -> stop and write the best run found so far into the TAS
void CMenus::FentBotQuickToggle()
{
	CFentBot &Bot = GameClient()->m_FentBot;
	if(Bot.IsBusy())
		Bot.StopSearch(true);
	else
		Bot.StartSearch(Bot.HasPoint());
}

// "pick on map": the window is hidden, the world behind it is visible and the next left click sets the point
void CMenus::RenderFentBotPick(CUIRect Screen)
{
	CFentBot &Bot = GameClient()->m_FentBot;

	// UI cursor -> world position (same mapping as the world rendering: camera center + zoom)
	const CCamera &Camera = GameClient()->m_Camera;
	float aPoints[4];
	Graphics()->MapScreenToWorld(Camera.m_Center.x, Camera.m_Center.y, 100.0f, 100.0f, 100.0f, 0.0f, 0.0f, Graphics()->ScreenAspect(), Camera.m_Zoom, aPoints);
	const vec2 WorldTopLeft(aPoints[0], aPoints[1]);
	const vec2 WorldBottomRight(aPoints[2], aPoints[3]);
	const vec2 Mouse = Ui()->MousePos();
	const vec2 Rel = vec2((Mouse.x - Screen.x) / std::max(Screen.w, 1.0f), (Mouse.y - Screen.y) / std::max(Screen.h, 1.0f));
	const vec2 WorldPos = WorldTopLeft + (WorldBottomRight - WorldTopLeft) * Rel;

	// hint pill at the top
	CUIRect Pill;
	Pill.w = std::min(Screen.w - 40.0f, 560.0f);
	Pill.h = 44.0f;
	Pill.x = Screen.x + (Screen.w - Pill.w) / 2.0f;
	Pill.y = Screen.y + 14.0f;
	Pill.Draw(ColorRGBA(0.08f, 0.08f, 0.10f, 0.85f), IGraphics::CORNER_ALL, 8.0f);
	CUIRect Line1, Line2;
	Pill.Margin(vec2(10.0f, 5.0f), &Pill);
	Pill.HSplitMid(&Line1, &Line2);
	TextRender()->TextColor(1.0f, 0.4f, 1.0f, 1.0f);
	Ui()->DoLabel(&Line1, "FentBot: click on the map to set the target point", 14.0f, TEXTALIGN_MC);
	TextRender()->TextColor(1.0f, 1.0f, 1.0f, 0.7f);
	char aBuf[128];
	str_format(aBuf, sizeof(aBuf), "tile %d %d   |   Right click / Esc - cancel", (int)(WorldPos.x / 32.0f), (int)(WorldPos.y / 32.0f));
	Ui()->DoLabel(&Line2, aBuf, 11.0f, TEXTALIGN_MC);
	TextRender()->TextColor(TextRender()->DefaultTextColor());

	// crosshair at the cursor (radius = goal radius of the planner, 24 world units)
	const float Scale = Screen.w / std::max(WorldBottomRight.x - WorldTopLeft.x, 1.0f);
	const float r = 24.0f * Scale;
	Graphics()->TextureClear();
	Graphics()->LinesBegin();
	Graphics()->SetColor(1.0f, 0.2f, 1.0f, 1.0f);
	IGraphics::CLineItem aLines[26];
	int NumLines = 0;
	for(int k = 0; k < 24; k++)
	{
		const float a0 = k * 2.0f * pi / 24.0f, a1 = (k + 1) * 2.0f * pi / 24.0f;
		aLines[NumLines++] = IGraphics::CLineItem(Mouse.x + std::cos(a0) * r, Mouse.y + std::sin(a0) * r, Mouse.x + std::cos(a1) * r, Mouse.y + std::sin(a1) * r);
	}
	aLines[NumLines++] = IGraphics::CLineItem(Mouse.x - r * 1.6f, Mouse.y, Mouse.x + r * 1.6f, Mouse.y);
	aLines[NumLines++] = IGraphics::CLineItem(Mouse.x, Mouse.y - r * 1.6f, Mouse.x, Mouse.y + r * 1.6f);
	Graphics()->LinesDraw(aLines, NumLines);
	Graphics()->LinesEnd();

	if(Ui()->ConsumeHotkey(CUi::HOTKEY_ESCAPE) || Ui()->MouseButtonClicked(1))
	{
		m_FentPickMode = false;
		return;
	}
	if(Ui()->MouseButtonClicked(0))
	{
		Bot.SetPoint(WorldPos);
		m_FentPickMode = false;
	}
}

void CMenus::RenderSettingsFentBot(CUIRect MainView)
{
	const float LineSize = 20.0f;
	const float ButtonHeight = 26.0f;
	const float Spacing = 5.0f;
	CFentBot &Bot = GameClient()->m_FentBot;
	const CFentPlanner &Planner = Bot.Planner();
	CTas &Tas = GameClient()->m_Tas;
	const bool Searching = Bot.IsSearching();
	const bool Busy = Bot.IsBusy();
	char aBuf[256];

	CUIRect Label, Button, Left, Right, Row, A, B, C;
	MainView.HSplitTop(28.0f, &Label, &MainView);
	Ui()->DoLabel(&Label, "FentBot (TAS path finder)", 20.0f, TEXTALIGN_ML);
	ClickGuiBeginBody(&MainView); // the page is taller than the window: scroll it
	ClickGuiText(&MainView, "Searches a full input sequence from the current TAS tick to the finish or a picked point and writes it into the TAS.", 11.0f);
	MainView.HSplitTop(8.0f, nullptr, &MainView);
	MainView.VSplitMid(&Left, &Right, 20.0f);

	// ================= left: control =================

	// ---- status card ----
	{
		CUIRect Card;
		Left.HSplitTop(92.0f, &Card, &Left);
		ColorRGBA StateColor = ColorRGBA(0.6f, 0.6f, 0.6f, 1.0f);
		const char *pState = "IDLE";
		if(Bot.IsPending())
		{
			pState = "STARTING THE TAS...";
			StateColor = ColorRGBA(1.0f, 0.8f, 0.2f, 1.0f);
		}
		else if(Searching)
		{
			pState = "SEARCHING";
			StateColor = ColorRGBA(0.3f, 1.0f, 1.0f, 1.0f);
		}
		else if(Bot.HasLastResult() && Planner.Found())
		{
			pState = "PATH FOUND";
			StateColor = ColorRGBA(0.3f, 1.0f, 0.4f, 1.0f);
		}
		else if(Bot.HasLastResult())
		{
			pState = "PARTIAL RUN";
			StateColor = ColorRGBA(1.0f, 0.6f, 0.1f, 1.0f);
		}
		Card.Draw(ColorRGBA(1.0f, 1.0f, 1.0f, 0.05f), IGraphics::CORNER_ALL, 6.0f);
		CUIRect Stripe;
		Card.VSplitLeft(4.0f, &Stripe, &Card);
		Stripe.Draw(StateColor.WithAlpha(0.9f), IGraphics::CORNER_L, 6.0f);
		Card.Margin(vec2(10.0f, 6.0f), &Card);

		Card.HSplitTop(18.0f, &Row, &Card);
		Row.VSplitMid(&A, &B);
		TextRender()->TextColor(StateColor);
		Ui()->DoLabel(&A, pState, 14.0f, TEXTALIGN_ML);
		TextRender()->TextColor(1.0f, 1.0f, 1.0f, 0.6f);
		const char *pTas = "TAS: off (starts automatically)";
		switch(Tas.State())
		{
		case CTas::STATE_WAIT_SPAWN: pTas = "TAS: waiting for the spawn"; break;
		case CTas::STATE_ACTIVE: pTas = "TAS: active"; break;
		case CTas::STATE_PLAY_WAIT:
		case CTas::STATE_PLAYING: pTas = "TAS: playing on the server"; break;
		default: break;
		}
		str_format(aBuf, sizeof(aBuf), "%s | tick %d", pTas, Tas.CurrentTick());
		Ui()->DoLabel(&B, aBuf, 11.0f, TEXTALIGN_MR);
		TextRender()->TextColor(TextRender()->DefaultTextColor());

		// progress: geodesic distance start -> best
		Card.HSplitTop(4.0f, nullptr, &Card);
		Card.HSplitTop(8.0f, &Row, &Card);
		Row.Draw(ColorRGBA(0.0f, 0.0f, 0.0f, 0.4f), IGraphics::CORNER_ALL, 4.0f);
		float Progress = 0.0f;
		if((Searching || Bot.HasLastResult()) && Planner.StartDist() > 0.0f)
			Progress = std::clamp(1.0f - Planner.BestDist() / Planner.StartDist(), 0.0f, 1.0f);
		if(Bot.HasLastResult() && Planner.Found())
			Progress = 1.0f;
		if(Progress > 0.0f)
		{
			CUIRect Fill = Row;
			Fill.w = std::max(Row.w * Progress, 8.0f);
			Fill.Draw(StateColor.WithAlpha(0.85f), IGraphics::CORNER_ALL, 4.0f);
		}
		Card.HSplitTop(4.0f, nullptr, &Card);

		Card.HSplitTop(14.0f, &Row, &Card);
		if(Searching || Bot.HasLastResult())
			str_format(aBuf, sizeof(aBuf), "%.1f s game time | %.0f -> %.0f tiles | %d nodes | %d sims | %.1f s", Planner.SearchTick() / (float)SERVER_TICK_SPEED, Planner.StartDist(), Planner.BestDist(), Planner.NumNodes(), Planner.NumSims(), Planner.ElapsedMs() / 1000.0f);
		else
			str_copy(aBuf, "Stand anywhere (or pause the TAS on the tick you want) and press a Find button.");
		TextRender()->TextColor(1.0f, 1.0f, 1.0f, 0.75f);
		Ui()->DoLabel(&Row, aBuf, 10.0f, TEXTALIGN_ML);
		TextRender()->TextColor(TextRender()->DefaultTextColor());

		Card.HSplitTop(2.0f, nullptr, &Card);
		SLabelProperties Props;
		Props.m_MaxWidth = Card.w;
		Ui()->DoLabel(&Card, Bot.StatusText(), 10.0f, TEXTALIGN_TL, Props);
	}
	Left.HSplitTop(8.0f, nullptr, &Left);

	// ---- main actions ----
	static CButtonContainer s_FinishButton, s_PointButton, s_ApplyButton, s_CancelButton;
	Left.HSplitTop(ButtonHeight, &Row, &Left);
	if(!Busy)
	{
		Row.VSplitMid(&A, &B, 6.0f);
		if(DoButton_Menu(&s_FinishButton, "Find path to FINISH", 0, &A, BUTTONFLAG_LEFT, nullptr, IGraphics::CORNER_ALL, 5.0f, 0.0f, ColorRGBA(0.2f, 0.7f, 0.3f, 0.6f)))
			Bot.StartSearch(false);
		if(DoButton_Menu(&s_PointButton, Bot.HasPoint() ? "Find path to POINT" : "Find path to POINT (pick one)", 0, &B, BUTTONFLAG_LEFT, nullptr, IGraphics::CORNER_ALL, 5.0f, 0.0f, Bot.HasPoint() ? ColorRGBA(0.7f, 0.2f, 0.7f, 0.6f) : ColorRGBA(1.0f, 1.0f, 1.0f, 0.2f)))
		{
			if(Bot.HasPoint())
				Bot.StartSearch(true);
			else
				m_FentPickMode = true; // no point yet: pick one first
		}
	}
	else
	{
		Row.VSplitMid(&A, &B, 6.0f);
		if(DoButton_Menu(&s_ApplyButton, "Stop & keep best run", 0, &A, BUTTONFLAG_LEFT, nullptr, IGraphics::CORNER_ALL, 5.0f, 0.0f, ColorRGBA(0.2f, 0.7f, 0.3f, 0.6f)))
			Bot.StopSearch(true);
		if(DoButton_Menu(&s_CancelButton, "Cancel (discard)", 0, &B, BUTTONFLAG_LEFT, nullptr, IGraphics::CORNER_ALL, 5.0f, 0.0f, ColorRGBA(0.8f, 0.2f, 0.2f, 0.6f)))
			Bot.StopSearch(false);
	}
	Left.HSplitTop(3.0f, nullptr, &Left);
	Left.HSplitTop(14.0f, &Label, &Left);
	TextRender()->TextColor(1.0f, 1.0f, 1.0f, 0.5f);
	Ui()->DoLabel(&Label, Busy ? "Enter - stop & keep best run" : "Enter - find path (to the point if one is set, else to the finish)", 10.0f, TEXTALIGN_ML);
	TextRender()->TextColor(TextRender()->DefaultTextColor());
	if(Ui()->ConsumeHotkey(CUi::HOTKEY_ENTER))
		FentBotQuickToggle();
	Left.HSplitTop(Spacing, nullptr, &Left);

	// ---- result -> TAS ----
	static CButtonContainer s_PlayResultButton, s_ServerButton, s_UndoButton;
	Left.HSplitTop(ButtonHeight - 4.0f, &Row, &Left);
	Row.VSplitLeft((Row.w - 12.0f) / 3.0f, &A, &Row);
	Row.VSplitLeft(6.0f, nullptr, &Row);
	Row.VSplitLeft((Row.w - 6.0f) / 2.0f, &B, &C);
	C.VSplitLeft(6.0f, nullptr, &C);
	if(DoButton_Menu(&s_PlayResultButton, Tas.IsPaused() ? "Watch in TAS" : "Pause TAS", 0, &A) && !Busy && Tas.State() == CTas::STATE_ACTIVE)
	{
		if(Tas.IsRecordMode())
			Tas.ToggleMode(); // replay mode, so the run is played back and not overwritten
		Tas.TogglePause();
	}
	if(DoButton_Menu(&s_ServerButton, "Replay on server", 0, &B) && !Busy)
		Tas.PlayOnServer();
	if(DoButton_Menu(&s_UndoButton, Tas.CanUndo() ? "Undo in TAS" : "Undo (nothing)", 0, &C) && !Busy)
		Tas.Undo();
	Left.HSplitTop(12.0f, nullptr, &Left);

	// ---- target point ----
	Left.HSplitTop(LineSize, &Label, &Left);
	Ui()->DoLabel(&Label, "Target point", 14.0f, TEXTALIGN_ML);
	Left.HSplitTop(LineSize, &Label, &Left);
	if(Bot.HasPoint())
	{
		const vec2 P = Bot.Point();
		const vec2 TeePos = GameClient()->m_LocalCharacterPos;
		str_format(aBuf, sizeof(aBuf), "tile %d %d  (%.0f, %.0f)  |  %.0f tiles from you", (int)(P.x / 32.0f), (int)(P.y / 32.0f), P.x, P.y, distance(P, TeePos) / 32.0f);
		TextRender()->TextColor(1.0f, 0.5f, 1.0f, 1.0f);
	}
	else
	{
		str_copy(aBuf, "not set - the search goes to the finish");
		TextRender()->TextColor(1.0f, 1.0f, 1.0f, 0.5f);
	}
	Ui()->DoLabel(&Label, aBuf, 12.0f, TEXTALIGN_ML);
	TextRender()->TextColor(TextRender()->DefaultTextColor());
	Left.HSplitTop(2.0f, nullptr, &Left);

	static CButtonContainer s_PickMapButton, s_PickCursorButton, s_ClearPointButton;
	Left.HSplitTop(ButtonHeight - 4.0f, &Row, &Left);
	Row.VSplitLeft((Row.w - 12.0f) / 3.0f, &A, &Row);
	Row.VSplitLeft(6.0f, nullptr, &Row);
	Row.VSplitLeft((Row.w - 6.0f) / 2.0f, &B, &C);
	C.VSplitLeft(6.0f, nullptr, &C);
	if(DoButton_Menu(&s_PickMapButton, "Pick on map", 0, &A))
		m_FentPickMode = true;
	if(DoButton_Menu(&s_PickCursorButton, "At game cursor", 0, &B))
		Bot.PickPoint();
	if(DoButton_Menu(&s_ClearPointButton, "Clear point", 0, &C) && Bot.HasPoint())
		Bot.ClearPoint();
	Left.HSplitTop(10.0f, nullptr, &Left);

	DoButton_CheckBoxAutoVMarginAndSet(&g_Config.m_ClFentDraw, "Draw the search, the result and the point", &g_Config.m_ClFentDraw, &Left, LineSize);
	DoButton_CheckBoxAutoVMarginAndSet(&g_Config.m_ClFentWeapons, "Use grenade / shotgun / laser", &g_Config.m_ClFentWeapons, &Left, LineSize);
	DoButton_CheckBoxAutoVMarginAndSet(&g_Config.m_ClTasMapPickups, "TAS: add all weapons / shields of the map", &g_Config.m_ClTasMapPickups, &Left, LineSize);

	// ================= right: search settings =================
	Right.HSplitTop(LineSize, &Label, &Right);
	Ui()->DoLabel(&Label, "Quality preset", 14.0f, TEXTALIGN_ML);
	Right.HSplitTop(2.0f, nullptr, &Right);
	static CButtonContainer s_aPresetButtons[NUM_FENT_PRESETS];
	const int CurPreset = FentCurrentPreset();
	Right.HSplitTop(ButtonHeight - 2.0f, &Row, &Right);
	const float PresetW = (Row.w - 6.0f * (NUM_FENT_PRESETS - 1)) / NUM_FENT_PRESETS;
	for(int i = 0; i < NUM_FENT_PRESETS; i++)
	{
		Row.VSplitLeft(PresetW, &A, &Row);
		Row.VSplitLeft(6.0f, nullptr, &Row);
		const ColorRGBA Color = CurPreset == i ? ms_GuiColor.WithAlpha(0.8f) : ColorRGBA(1.0f, 1.0f, 1.0f, 0.25f);
		if(DoButton_Menu(&s_aPresetButtons[i], gs_aFentPresets[i].m_pName, 0, &A, BUTTONFLAG_LEFT, nullptr, IGraphics::CORNER_ALL, 5.0f, 0.0f, Color))
			FentApplyPreset(i);
	}
	Right.HSplitTop(14.0f, &Label, &Right);
	TextRender()->TextColor(1.0f, 1.0f, 1.0f, 0.5f);
	if(CurPreset >= 0)
		str_format(aBuf, sizeof(aBuf), "%s: %s", gs_aFentPresets[CurPreset].m_pName, gs_aFentPresets[CurPreset].m_pHint);
	else
		str_copy(aBuf, "Custom settings");
	Ui()->DoLabel(&Label, aBuf, 10.0f, TEXTALIGN_ML);
	TextRender()->TextColor(TextRender()->DefaultTextColor());
	Right.HSplitTop(8.0f, nullptr, &Right);

	Right.HSplitTop(LineSize, &Label, &Right);
	Ui()->DoLabel(&Label, "Search", 14.0f, TEXTALIGN_ML);
	Right.HSplitTop(2.0f, nullptr, &Right);
	Right.HSplitTop(LineSize, &Button, &Right);
	Ui()->DoScrollbarOption(&g_Config.m_ClFentBeam, &g_Config.m_ClFentBeam, &Button, "Beam width", 4, 1000, &CUi::ms_LogarithmicScrollbarScale, 0u, " states");
	Right.HSplitTop(Spacing, nullptr, &Right);
	Right.HSplitTop(LineSize, &Button, &Right);
	Ui()->DoScrollbarOption(&g_Config.m_ClFentBranch, &g_Config.m_ClFentBranch, &Button, "Moves per state", 8, 200, &CUi::ms_LogarithmicScrollbarScale);
	Right.HSplitTop(Spacing, nullptr, &Right);
	Right.HSplitTop(LineSize, &Button, &Right);
	Ui()->DoScrollbarOption(&g_Config.m_ClFentSegment, &g_Config.m_ClFentSegment, &Button, "Ticks per move", 3, 50, &CUi::ms_LinearScrollbarScale, 0u, " ticks");
	Right.HSplitTop(Spacing, nullptr, &Right);
	Right.HSplitTop(LineSize, &Button, &Right);
	Ui()->DoLabel(&Button, LText("Freeze safety: always on", "Защита от фриза: всегда включена"), 12, TEXTALIGN_ML);
	Right.HSplitTop(LineSize, &Button, &Right);
	Ui()->DoScrollbarOption(&g_Config.m_ClFentFreezeCost, &g_Config.m_ClFentFreezeCost, &Button, "Freeze cost", 0, 500, &CUi::ms_LogarithmicScrollbarScale, 0u, " tiles");
	Right.HSplitTop(10.0f, nullptr, &Right);

	Right.HSplitTop(LineSize, &Label, &Right);
	Ui()->DoLabel(&Label, "Limits", 14.0f, TEXTALIGN_ML);
	Right.HSplitTop(2.0f, nullptr, &Right);
	Right.HSplitTop(LineSize, &Button, &Right);
	Ui()->DoScrollbarOption(&g_Config.m_ClFentMaxTime, &g_Config.m_ClFentMaxTime, &Button, "Max run length", 5, 900, &CUi::ms_LogarithmicScrollbarScale, 0u, " s");
	Right.HSplitTop(Spacing, nullptr, &Right);
	Right.HSplitTop(LineSize, &Button, &Right);
	Ui()->DoScrollbarOption(&g_Config.m_ClFentStagnation, &g_Config.m_ClFentStagnation, &Button, "Give up without progress after", 1, 300, &CUi::ms_LogarithmicScrollbarScale, 0u, " s");
	Right.HSplitTop(Spacing, nullptr, &Right);
	Right.HSplitTop(LineSize, &Button, &Right);
	Ui()->DoScrollbarOption(&g_Config.m_ClFentThreads, &g_Config.m_ClFentThreads, &Button, "Search threads (0 = auto)", 0, 32);
	Right.HSplitTop(10.0f, nullptr, &Right);

	static CButtonContainer s_ResetButton;
	Right.HSplitTop(ButtonHeight - 4.0f, &Row, &Right);
	Row.VSplitLeft(160.0f, &A, nullptr);
	if(DoButton_Menu(&s_ResetButton, "Reset to defaults", 0, &A))
		FentResetDefaults();
	Right.HSplitTop(10.0f, nullptr, &Right);

	// console commands for binds
	TextRender()->TextColor(1.0f, 1.0f, 1.0f, 0.5f);
	static const char *s_apHelp[] = {
		"Binds: fent_finish, fent_point, fent_pick, fent_stop [0 = discard]",
		"e.g. bind f6 fent_pick; bind f7 fent_point; bind f8 fent_stop",
		"Sidebar switch: on = start search, off = stop & keep best run"};
	for(const char *pHelp : s_apHelp)
		ClickGuiText(&Right, pHelp, 10.0f);
	TextRender()->TextColor(TextRender()->DefaultTextColor());
	m_ClickGuiContentBottom = std::max({m_ClickGuiContentBottom, Left.y, Right.y});
	ClickGuiEndBody();
}
