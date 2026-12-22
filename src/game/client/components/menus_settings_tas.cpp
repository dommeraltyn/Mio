/* (c) DDNet TAS mod. See licence.txt in the root of the distribution for more information. */
#include "menus.h"

#include <base/str.h>

#include <engine/keys.h>
#include <engine/shared/config.h>

#include <game/client/gameclient.h>
#include <game/client/lineinput.h>
#include <game/client/ui.h>
#include <game/localization.h>

#include <algorithm>
#include <iterator>
#include <vector>

// one scan over all binds: the key bound to each command (first one found)
static void TasFindBinds(const CBinds &Binds, const char *const *ppCommands, int NumCommands, CBindSlot *pResult)
{
	for(int i = 0; i < NumCommands; i++)
		pResult[i] = EMPTY_BIND_SLOT;
	for(int Modifier = KeyModifier::NONE; Modifier < KeyModifier::COMBINATION_COUNT; Modifier++)
	{
		for(int Key = KEY_FIRST; Key < KEY_LAST; Key++)
		{
			const char *pBind = Binds.Get(Key, Modifier);
			if(!pBind || !pBind[0])
				continue;
			for(int i = 0; i < NumCommands; i++)
				if(pResult[i] == EMPTY_BIND_SLOT && str_comp(pBind, ppCommands[i]) == 0)
					pResult[i] = CBindSlot(Key, Modifier);
		}
	}
}

void CMenus::RenderSettingsTas(CUIRect MainView)
{
	const float LineSize = 20.0f;
	const float ButtonHeight = 22.0f;
	const float Spacing = 4.0f;
	CTas &Tas = GameClient()->m_Tas;
	char aBuf[256];

	CUIRect Label, Button, Left, Right, Row, A, B, C;
	MainView.HSplitTop(28.0f, &Label, &MainView);
	CUIRect Advanced;
	Label.VSplitRight(150.f, &Label, &Advanced);
	DoButton_CheckBoxAutoVMarginAndSet(&g_Config.m_ClTasAdvancedUi, "Advanced TAS", &g_Config.m_ClTasAdvancedUi, &Advanced, 24.f);
	Ui()->DoLabel(&Label, "TAS (tool-assisted speedrun)", 20.0f, TEXTALIGN_ML);
	MainView.HSplitTop(4.0f, nullptr, &MainView);
	ClickGuiBeginBody(&MainView); // the page is taller than the window: scroll it
	MainView.VSplitMid(&Left, &Right, 20.0f);

	if(IsClickGuiActive() && g_Config.m_ClZzClickGuiStyle == 1 && !g_Config.m_ClTasAdvancedUi)
	{
		ClickGuiColumns(MainView, &Left, &Right);
		static CButtonContainer s_aSimple[12];
		CUIRect Control = ClickGuiBeginCard(&Left, "TAS / RECORD & REPLAY");
		ClickGuiText(&Control, Tas.StatusText());
		str_format(aBuf, sizeof(aBuf), "Tick %d / %d    %.2f s", Tas.CurrentTick(), Tas.NumTicks(), Tas.CurrentTick() / float(SERVER_TICK_SPEED));
		ClickGuiText(&Control, aBuf);
		auto Pair = [&](int Index, const char *pA, const char *pB) {
			Control.HSplitTop(26, &Row, &Control);
			Control.HSplitTop(6, nullptr, &Control);
			Row.VSplitMid(&A, &B, 8);
			int Result = DoButton_Menu(&s_aSimple[Index], pA, 0, &A) ? 1 : 0;
			if(DoButton_Menu(&s_aSimple[Index + 1], pB, 0, &B))
				Result = 2;
			return Result;
		};
		switch(Pair(0, Tas.IsRunning() ? "Stop TAS" : "Start TAS", Tas.IsPaused() ? "Resume" : "Pause"))
		{
		case 1: Tas.Toggle(); break;
		case 2: Tas.TogglePause(); break;
		}
		switch(Pair(2, "< Step back", "Step forward >"))
		{
		case 1: Tas.Back(g_Config.m_ClTasStepTicks); break;
		case 2: Tas.Step(g_Config.m_ClTasStepTicks); break;
		}
		switch(Pair(4, "Restart", Tas.IsRecordMode() ? "Mode: record" : "Mode: replay"))
		{
		case 1: Tas.Restart(); break;
		case 2: Tas.ToggleMode(); break;
		}
		const bool Playing = Tas.State() == CTas::STATE_PLAY_WAIT || Tas.State() == CTas::STATE_PLAYING;
		switch(Pair(6, Playing ? "Stop server replay" : "Replay on server", "Bind default keys"))
		{
		case 1:
			if(Playing)
				Tas.StopPlayback("stopped");
			else
				Tas.PlayOnServer();
			break;
		case 2: Tas.BindDefaults(); break;
		}
		ClickGuiSlider(&Control, &g_Config.m_ClTasSpeed, "Speed (%)", 1, 400);
		ClickGuiSwitch(&Control, &g_Config.m_ClTasDummy, "Record main + dummy");
		ClickGuiEndCard(&Left, Control, "TAS / RECORD & REPLAY");
		ClickGuiNextColumn(Left, &Right);
		CUIRect Files = ClickGuiBeginCard(&Right, "FILES & PATH FINDER");
		static CLineInput s_SimpleName(g_Config.m_ClTasName, sizeof(g_Config.m_ClTasName));
		Files.HSplitTop(26, &Row, &Files);
		Files.HSplitTop(8, nullptr, &Files);
		Ui()->DoEditBox(&s_SimpleName, &Row, 12.f);
		Files.HSplitTop(26, &Row, &Files);
		Files.HSplitTop(8, nullptr, &Files);
		Row.VSplitMid(&A, &B, 8);
		if(DoButton_Menu(&s_aSimple[8], "Save run", 0, &A))
			Tas.SaveFile(g_Config.m_ClTasName);
		if(DoButton_Menu(&s_aSimple[9], "Load run", 0, &B))
			Tas.LoadFile(g_Config.m_ClTasName);
		Files.HSplitTop(26, &Row, &Files);
		Files.HSplitTop(8, nullptr, &Files);
		Row.VSplitMid(&A, &B, 8);
		if(DoButton_Menu(&s_aSimple[10], "Find finish", 0, &A))
			Console()->ExecuteLine("fent_finish", IConsole::CLIENT_ID_UNSPECIFIED);
		if(DoButton_Menu(&s_aSimple[11], "Stop search", 0, &B))
			Console()->ExecuteLine("fent_stop", IConsole::CLIENT_ID_UNSPECIFIED);
		ClickGuiText(&Files, "Advanced TAS opens savestates, editing, all search options and individual key binds.");
		ClickGuiEndCard(&Right, Files, "FILES & PATH FINDER");
		ClickGuiEndBody();
		return;
	}

	// ---------------- left: control + settings ----------------
	const char *pState = "off";
	switch(Tas.State())
	{
	case CTas::STATE_OFF: pState = "off"; break;
	case CTas::STATE_WAIT_SPAWN: pState = "waiting for the spawn"; break;
	case CTas::STATE_ACTIVE: pState = Tas.IsPaused() ? "paused" : "running"; break;
	case CTas::STATE_PLAY_WAIT: pState = "playback: waiting for the spawn"; break;
	case CTas::STATE_PLAYING: pState = "playing on the server"; break;
	}
	Left.HSplitTop(LineSize, &Label, &Left);
	str_format(aBuf, sizeof(aBuf), "State: %s   |   %s mode   |   tick %d / %d (%.2f s)", pState, Tas.IsRecordMode() ? "record" : "replay", Tas.CurrentTick(), Tas.NumTicks(), Tas.CurrentTick() / (float)SERVER_TICK_SPEED);
	Ui()->DoLabel(&Label, aBuf, 12.0f, TEXTALIGN_ML);
	Left.HSplitTop(LineSize, &Label, &Left);
	SLabelProperties StatusProps;
	StatusProps.m_MaxWidth = Label.w;
	StatusProps.m_EllipsisAtEnd = true;
	Ui()->DoLabel(&Label, Tas.StatusText(), 11.0f, TEXTALIGN_ML, StatusProps);
	Left.HSplitTop(LineSize, &Label, &Left);
	if(Tas.State() == CTas::STATE_OFF)
		str_copy(aBuf, g_Config.m_ClTasDummy && Client()->DummyConnected() ? "Tees: your tee + your dummy (both are recorded, switch with cl_dummy)" : (g_Config.m_ClTasDummy ? "Tees: your tee (connect the dummy to TAS with it)" : "Tees: only your tee (dummy off)"));
	else if(Tas.NumTees() > 2)
		str_format(aBuf,sizeof(aBuf),"Local TAS: %d tracks | recording %d | tas_track N switches tee",Tas.NumTees(),Tas.ActiveSlot()+1);
	else if(Tas.NumTees() == 2)
		str_format(aBuf, sizeof(aBuf), "Recording: %s   |   main %d ticks, dummy %d ticks   |   cl_dummy = switch", Tas.ActiveSlot() < 0 ? "-" : (Tas.SlotIsDummy(Tas.ActiveSlot()) ? "DUMMY" : "MAIN TEE"),
			Tas.TrackTicks(Tas.SlotIsDummy(0) ? 1 : 0), Tas.TrackTicks(Tas.SlotIsDummy(0) ? 0 : 1));
	else
		str_copy(aBuf, Tas.ActiveSlot() < 0 ? "The tee you control is not part of this TAS (switch back with cl_dummy)" : "Tees: only your tee");
	Ui()->DoLabel(&Label, aBuf, 11.0f, TEXTALIGN_ML, StatusProps);
	Left.HSplitTop(Spacing, nullptr, &Left);

	// row 1: start / pause
	static CButtonContainer s_StartButton, s_PauseButton;
	Left.HSplitTop(ButtonHeight, &Row, &Left);
	Row.VSplitMid(&A, &B, 6.0f);
	if(DoButton_Menu(&s_StartButton, Tas.IsRunning() ? "Stop TAS" : "Start TAS", Tas.IsRunning(), &A))
		Tas.Toggle();
	if(DoButton_Menu(&s_PauseButton, Tas.IsPaused() ? "Resume" : "Pause", 0, &B))
		Tas.TogglePause();
	Left.HSplitTop(Spacing, nullptr, &Left);

	// row 2: back / step / restart
	static CButtonContainer s_BackButton, s_StepButton, s_RestartButton;
	Left.HSplitTop(ButtonHeight, &Row, &Left);
	Row.VSplitLeft((Row.w - 12.0f) / 3.0f, &A, &Row);
	Row.VSplitLeft(6.0f, nullptr, &Row);
	Row.VSplitLeft((Row.w - 6.0f) / 2.0f, &B, &C);
	C.VSplitLeft(6.0f, nullptr, &C);
	str_format(aBuf, sizeof(aBuf), "< Back %d", g_Config.m_ClTasStepTicks);
	if(DoButton_Menu(&s_BackButton, aBuf, 0, &A))
		Tas.Back(g_Config.m_ClTasStepTicks);
	str_format(aBuf, sizeof(aBuf), "Step %d >", g_Config.m_ClTasStepTicks);
	if(DoButton_Menu(&s_StepButton, aBuf, 0, &B))
		Tas.Step(g_Config.m_ClTasStepTicks);
	if(DoButton_Menu(&s_RestartButton, "Restart (tick 0)", 0, &C))
		Tas.Restart();
	Left.HSplitTop(Spacing, nullptr, &Left);

	// row 3: mode / clear
	static CButtonContainer s_ModeButton, s_ClearButton;
	Left.HSplitTop(ButtonHeight, &Row, &Left);
	Row.VSplitMid(&A, &B, 6.0f);
	if(DoButton_Menu(&s_ModeButton, Tas.IsRecordMode() ? "Mode: RECORD (click: replay)" : "Mode: REPLAY (click: record)", 0, &A))
		Tas.ToggleMode();
	if(DoButton_Menu(&s_ClearButton, Tas.NumTees() == 2 ? "Delete this tee's input after here" : "Delete input after this tick", 0, &B))
		Tas.ClearFromHere(false);
	Left.HSplitTop(Spacing, nullptr, &Left);

	// row 3b: undo / redo (every overwrite, delete and savestate load can be undone)
	static CButtonContainer s_UndoButton, s_RedoButton;
	Left.HSplitTop(ButtonHeight, &Row, &Left);
	Row.VSplitMid(&A, &B, 6.0f);
	if(DoButton_Menu(&s_UndoButton, Tas.CanUndo() ? "Undo" : "Undo (nothing)", 0, &A))
		Tas.Undo();
	if(DoButton_Menu(&s_RedoButton, Tas.CanRedo() ? "Redo" : "Redo (nothing)", 0, &B))
		Tas.Redo();
	Left.HSplitTop(Spacing, nullptr, &Left);

	// row 4: playback on the server
	static CButtonContainer s_PlayButton;
	Left.HSplitTop(ButtonHeight, &Row, &Left);
	Row.VSplitMid(&A, &B, 6.0f);
	const bool Playing = Tas.State() == CTas::STATE_PLAYING || Tas.State() == CTas::STATE_PLAY_WAIT;
	if(DoButton_Menu(&s_PlayButton, Playing ? "Stop playback" : "Replay on server", Playing, &A))
	{
		if(Playing)
			Tas.StopPlayback("stopped");
		else
			Tas.PlayOnServer();
	}
	if(Playing || Tas.PlaybackDesync() > 0)
		str_format(aBuf, sizeof(aBuf), "max desync: %d px, corrected %d ticks", Tas.PlaybackDesync(), Tas.NumCorrected());
	else if(!Tas.CanPlayOnServer())
		str_copy(aBuf, "connect to a server first");
	else
		str_copy(aBuf, "ready: you walk to the start spot, the run starts when you stand on it");
	Ui()->DoLabel(&B, aBuf, 11.0f, TEXTALIGN_ML);
	Left.HSplitTop(10.0f, nullptr, &Left);

	// sliders
	Left.HSplitTop(LineSize, &Button, &Left);
	Ui()->DoScrollbarOption(&g_Config.m_ClTasSpeed, &g_Config.m_ClTasSpeed, &Button, "Speed", 1, 400, &CUi::ms_LinearScrollbarScale, 0u, "%");
	Left.HSplitTop(Spacing, nullptr, &Left);
	Left.HSplitTop(LineSize, &Button, &Left);
	Ui()->DoScrollbarOption(&g_Config.m_ClTasStepTicks, &g_Config.m_ClTasStepTicks, &Button, "Ticks per step", 1, 50);
	Left.HSplitTop(Spacing, nullptr, &Left);
	Left.HSplitTop(LineSize, &Button, &Left);
	Ui()->DoScrollbarOption(&g_Config.m_ClTasRewindSpeed, &g_Config.m_ClTasRewindSpeed, &Button, "Hold forward / rewind speed", 10, 1000, &CUi::ms_LinearScrollbarScale, 0u, "%");
	Left.HSplitTop(Spacing, nullptr, &Left);
	Left.HSplitTop(LineSize, &Button, &Left);
	Ui()->DoScrollbarOption(&g_Config.m_ClTasPreviewTicks, &g_Config.m_ClTasPreviewTicks, &Button, "Preview length", 5, 250, &CUi::ms_LinearScrollbarScale, 0u, " ticks");
	Left.HSplitTop(Spacing, nullptr, &Left);
	Left.HSplitTop(LineSize, &Button, &Left);
	Ui()->DoScrollbarOption(&g_Config.m_ClTasStartTolerance, &g_Config.m_ClTasStartTolerance, &Button, "Start spot tolerance", 0, 32, &CUi::ms_LinearScrollbarScale, 0u, " px");
	Left.HSplitTop(8.0f, nullptr, &Left);

	// checkboxes
	DoButton_CheckBoxAutoVMarginAndSet(&g_Config.m_ClTasDummy, "TAS with your dummy (both tees are recorded, cl_dummy switches the tee)", &g_Config.m_ClTasDummy, &Left, LineSize);
	DoButton_CheckBoxAutoVMarginAndSet(&g_Config.m_ClTasFromSpawn, "Start from spawn (kill first; without it playback starts where you stand)", &g_Config.m_ClTasFromSpawn, &Left, LineSize);
	DoButton_CheckBoxAutoVMarginAndSet(&g_Config.m_ClTasSolo, "Remove other players from the TAS world", &g_Config.m_ClTasSolo, &Left, LineSize);
	DoButton_CheckBoxAutoVMarginAndSet(&g_Config.m_ClTasMapPickups, "Add all weapons / shields of the map", &g_Config.m_ClTasMapPickups, &Left, LineSize);
	DoButton_CheckBoxAutoVMarginAndSet(&g_Config.m_ClTasStartPaused, "Start paused (frame by frame) instead of running", &g_Config.m_ClTasStartPaused, &Left, LineSize);
	DoButton_CheckBoxAutoVMarginAndSet(&g_Config.m_ClTasAutoPause, "Pause recording automatically when the tee gets frozen", &g_Config.m_ClTasAutoPause, &Left, LineSize);
	DoButton_CheckBoxAutoVMarginAndSet(&g_Config.m_ClTasPreview, "Show the future path (blue, with the keys you hold)", &g_Config.m_ClTasPreview, &Left, LineSize);
	DoButton_CheckBoxAutoVMarginAndSet(&g_Config.m_ClTasShowPath, "Show the recorded path (green = done, grey = after this tick)", &g_Config.m_ClTasShowPath, &Left, LineSize);
	DoButton_CheckBoxAutoVMarginAndSet(&g_Config.m_ClTasShowProjectiles, "Show TAS projectiles / lasers", &g_Config.m_ClTasShowProjectiles, &Left, LineSize);
	DoButton_CheckBoxAutoVMarginAndSet(&g_Config.m_ClTasHud, "Show the TAS HUD", &g_Config.m_ClTasHud, &Left, LineSize);
	DoButton_CheckBoxAutoVMarginAndSet(&g_Config.m_ClTasHudHelp, "Show the TAS keys in the HUD", &g_Config.m_ClTasHudHelp, &Left, LineSize);
	{
		static CButtonContainer s_ReturnButton;
		static const char *s_apReturnModes[] = {"Start spot: you walk there (exact)", "Start spot: you walk, bot does the last pixels", "Start spot: the bot walks there"};
		Left.HSplitTop(LineSize, &Button, &Left);
		if(DoButton_Menu(&s_ReturnButton, s_apReturnModes[std::clamp(g_Config.m_ClTasAutoReturn, 0, 2)], 0, &Button))
			g_Config.m_ClTasAutoReturn = (g_Config.m_ClTasAutoReturn + 1) % 3;
		Left.HSplitTop(2.0f, nullptr, &Left);
	}
	DoButton_CheckBoxAutoVMarginAndSet(&g_Config.m_ClTasCorrect, "Playback: correct small desyncs (hook aim + walk direction)", &g_Config.m_ClTasCorrect, &Left, LineSize);
	DoButton_CheckBoxAutoVMarginAndSet(&g_Config.m_ClTasRecordDemo, "Record a demo during the playback on the server", &g_Config.m_ClTasRecordDemo, &Left, LineSize);

	// ---------------- right: savestates, file, binds ----------------
	Right.HSplitTop(LineSize, &Label, &Right);
	Ui()->DoLabel(&Label, "Savestates", 14.0f, TEXTALIGN_ML);
	static CButtonContainer s_aSaveButtons[CTas::MAX_SAVESTATES], s_aLoadButtons[CTas::MAX_SAVESTATES];
	for(int RowIndex = 0; RowIndex < CTas::MAX_SAVESTATES / 2; RowIndex++)
	{
		Right.HSplitTop(LineSize, &Row, &Right);
		Right.HSplitTop(2.0f, nullptr, &Right);
		CUIRect aHalf[2];
		Row.VSplitMid(&aHalf[0], &aHalf[1], 12.0f);
		for(int h = 0; h < 2; h++)
		{
			const int Slot = RowIndex * 2 + h;
			CUIRect SlotLabel, SaveButton, LoadButton;
			aHalf[h].VSplitRight(45.0f, &SlotLabel, &LoadButton);
			SlotLabel.VSplitRight(49.0f, &SlotLabel, &SaveButton);
			SaveButton.VSplitRight(45.0f, nullptr, &SaveButton);
			if(Tas.HasSavestate(Slot))
				str_format(aBuf, sizeof(aBuf), "%d: tick %d", Slot + 1, Tas.SavestateTick(Slot));
			else
				str_format(aBuf, sizeof(aBuf), "%d: empty", Slot + 1);
			Ui()->DoLabel(&SlotLabel, aBuf, 11.0f, TEXTALIGN_ML);
			if(DoButton_Menu(&s_aSaveButtons[Slot], "Save", 0, &SaveButton))
				Tas.SaveState(Slot);
			if(DoButton_Menu(&s_aLoadButtons[Slot], "Load", 0, &LoadButton))
				Tas.LoadState(Slot);
		}
	}
	Right.HSplitTop(8.0f, nullptr, &Right);

	Right.HSplitTop(LineSize, &Label, &Right);
	Ui()->DoLabel(&Label, "File (tas/<map>_<name>.tas)", 14.0f, TEXTALIGN_ML);
	static CLineInput s_NameInput(g_Config.m_ClTasName, sizeof(g_Config.m_ClTasName));
	static CButtonContainer s_SaveFileButton, s_LoadFileButton;
	Right.HSplitTop(ButtonHeight, &Row, &Right);
	Row.VSplitRight(70.0f, &Row, &B);
	Row.VSplitRight(4.0f, &Row, nullptr);
	Row.VSplitRight(70.0f, &Row, &A);
	Row.VSplitRight(6.0f, &Row, nullptr);
	Ui()->DoEditBox(&s_NameInput, &Row, 12.0f);
	if(DoButton_Menu(&s_SaveFileButton, "Save", 0, &A))
		Tas.SaveFile(g_Config.m_ClTasName);
	if(DoButton_Menu(&s_LoadFileButton, "Load", 0, &B))
		Tas.LoadFile(g_Config.m_ClTasName);
	Right.HSplitTop(10.0f, nullptr, &Right);

	// key binds
	Right.HSplitTop(LineSize, &Label, &Right);
	{
		CUIRect DefaultsButton;
		Label.VSplitRight(170.0f, &Label, &DefaultsButton);
		Ui()->DoLabel(&Label, "Key binds", 14.0f, TEXTALIGN_ML);
		if(DoButton_Menu(&m_TasBindDefaultsButton, "Bind default keys", 0, &DefaultsButton))
			Tas.BindDefaults();
	}
	Right.HSplitTop(2.0f, nullptr, &Right);
	struct STasBind
	{
		const char *m_pLabel;
		const char *m_pCommand;
	};
	static const STasBind s_aBinds[] = {
		{"Start / stop", "tas_toggle"},
		{"Pause / resume", "tas_pause"},
		{"Step forward", "tas_step"},
		{"Step back", "tas_back"},
		{"Hold: forward", "+tas_forward"},
		{"Hold: rewind", "+tas_rewind"},
		{"Record / replay mode", "tas_mode"},
		{"Undo", "tas_undo"},
		{"Redo", "tas_redo"},
		{"Restart (tick 0)", "tas_restart"},
		{"Savestate 1", "tas_savestate 1"},
		{"Load savestate 1", "tas_loadstate 1"},
		{"Slower", "tas_speed_down"},
		{"Faster", "tas_speed_up"},
		{"Switch tee (main / dummy)", "toggle cl_dummy 0 1"},
		{"Replay on server", "tas_play"},
	};
	constexpr int NumBinds = std::size(s_aBinds);
	static CButtonContainer s_aReaderButtons[NumBinds], s_aClearButtons[NumBinds];
	const char *apCommands[NumBinds];
	for(int i = 0; i < NumBinds; i++)
		apCommands[i] = s_aBinds[i].m_pCommand;
	std::vector<CBindSlot> vCurrent(NumBinds, EMPTY_BIND_SLOT);
	TasFindBinds(GameClient()->m_Binds, apCommands, NumBinds, vCurrent.data());
	for(int i = 0; i < NumBinds; i++)
	{
		Right.HSplitTop(LineSize, &Row, &Right);
		Right.HSplitTop(2.0f, nullptr, &Right);
		CUIRect BindLabel, KeyReader;
		Row.VSplitMid(&BindLabel, &KeyReader, 8.0f);
		Ui()->DoLabel(&BindLabel, s_aBinds[i].m_pLabel, 12.0f, TEXTALIGN_ML);
		const CBindSlot Current = vCurrent[i];
		const CKeyBinder::CKeyReaderResult Result = GameClient()->m_KeyBinder.DoKeyReader(&s_aReaderButtons[i], &s_aClearButtons[i], &KeyReader, Current, false);
		if(!Result.m_Aborted && Result.m_Bind != Current)
		{
			if(Current.m_Key != KEY_UNKNOWN)
				GameClient()->m_Binds.Bind(Current.m_Key, "", false, Current.m_ModifierMask);
			if(Result.m_Bind.m_Key != KEY_UNKNOWN)
				GameClient()->m_Binds.Bind(Result.m_Bind.m_Key, s_aBinds[i].m_pCommand, false, Result.m_Bind.m_ModifierMask);
		}
	}
	Right.HSplitTop(4.0f, nullptr, &Right);
	ClickGuiText(&Right, "Console: tas_goto <tick>, tas_step <n>, tas_savestate <1-10>, tas_clear [all], tas_bind_defaults", 10.0f);
	m_ClickGuiContentBottom = std::max({m_ClickGuiContentBottom, Left.y, Right.y});
	ClickGuiEndBody();
}
