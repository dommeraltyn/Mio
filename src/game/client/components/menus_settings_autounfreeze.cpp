/* (c) DDNet autopilot mod. AutoUnfreezeBot settings page. */
#include "menus.h"

#include <base/str.h>

#include <engine/shared/config.h>

#include <game/client/gameclient.h>
#include <game/client/ui.h>
#include <game/localization.h>

void CMenus::RenderSettingsAutoUnfreeze(CUIRect MainView)
{
	CAutoUnfreeze &Bot = GameClient()->m_AutoUnfreeze;
	ClickGuiHeader(&MainView, CLICKGUI_AUTOUNFREEZE, LText("Laser unfreeze", "Лазер-Анфриз"), LText("Before you touch freeze the bot shoots a bouncing laser that comes back and unfreezes you (you need a laser).", "Перед касанием фриза бот выпускает лазер рикошетом, который размораживает вас."), &g_Config.m_ClUnfreezeBot);
	char aBuf[256];
	str_format(aBuf, sizeof(aBuf), "%s", Bot.StatusText());
	ClickGuiStatus(&MainView, aBuf, g_Config.m_ClUnfreezeBot != 0);

	ClickGuiBeginBody(&MainView);
	CUIRect Left, Right;
	ClickGuiColumns(MainView, &Left, &Right);

	CUIRect Card = ClickGuiBeginCard(&Left, LText("BEHAVIOUR", "ПОВЕДЕНИЕ"));
	ClickGuiSwitch(&Card, &g_Config.m_ClUnfreezeTakeover, LText("Take over after unfreeze", "Перехват после анфриза"), LText("Jump / hook out, shoot again when laser is reloaded", "Прыжок / хук для побега, повторный выстрел при перезарядке"));
	ClickGuiSwitch(&Card, &g_Config.m_ClUnfreezeTeammates, LText("Unfreeze teammates", "Анфриз тиммейтов"), LText("Also unfreezes teammates in line of sight", "Также стреляет в замороженных тиммейтов в поле видимости"));
	ClickGuiEndCard(&Left, Card, LText("BEHAVIOUR", "ПОВЕДЕНИЕ"));

	ClickGuiNextColumn(Left, &Right);
	Card = ClickGuiBeginCard(&Right, LText("TIMING", "ТАЙМИНГИ"));
	ClickGuiSlider(&Card, &g_Config.m_ClUnfreezeLookahead, LText("React to freeze within", "Реакция до фриза за"), 10, 60, LText(" ticks", " тиков"));
	ClickGuiSlider(&Card, &g_Config.m_ClUnfreezeBudget, LText("CPU time per tick", "Время ЦП на тик"), 1, 30, LText(" ms", " мс"));
	ClickGuiEndCard(&Right, Card, LText("TIMING", "ТАЙМИНГИ"));

	Card = ClickGuiBeginCard(&Right, LText("STATS", "СТАТИСТИКА"));
	str_format(aBuf, sizeof(aBuf), "%d", Bot.NumShots());
	ClickGuiInfo(&Card, LText("Shots", "Выстрелов"), aBuf);
	str_format(aBuf, sizeof(aBuf), "%d", Bot.NumRescues());
	ClickGuiInfo(&Card, LText("Unfreezes", "Разморозок"), aBuf);
	Card.HSplitTop(4.0f, nullptr, &Card);
	ClickGuiText(&Card, LText("A frozen tee can't shoot, and a hit inside freeze tiles refreezes at once - the bot plans for that. Tip: bind f8 toggle cl_unfreeze_bot 0 1", "Замороженный ти не может стрелять, а попадание внутри фриз-тайлов замораживает снова - бот это учитывает. Совет: bind f8 toggle cl_unfreeze_bot 0 1"));
	ClickGuiEndCard(&Right, Card, LText("STATS", "СТАТИСТИКА"));
	ClickGuiEndBody();
}
