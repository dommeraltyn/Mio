#include <engine/shared/mio_hud_tint.h>
#include "mio_chat_style.h"
#include "zz_clickgui.h"

#include "mio_gate.h"
#include "mio_input_actions.h"
#include "mio_bots.h"
#include "clickgui_config.h"
#include "mio_hud_layout.h"
#include "mio_reference_ui.h"
#include "sounds.h"
#include <generated/protocol.h>
#include <base/time.h>

#include <base/color.h>
#include <base/str.h>

#include <engine/client.h>
#include <engine/font_icons.h>
#include <engine/graphics.h>
#include <engine/keys.h>
#include <engine/shared/config.h>
#include <engine/textrender.h>

#include <game/client/components/binds.h>
#include <game/client/components/console.h>
#include <game/client/gameclient.h>
#include <game/client/ui_scrollregion.h>
#include <game/client/zz_glass.h>
#include <game/client/zz_mio.h>
#include <game/version.h>

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <numeric>
#include <charconv>
#include <set>
#include <map>

namespace
{
enum class ERowType
{
    TOGGLE,
    SLIDER,
    MODE,
    KEYBIND,
    COLOR,
    TEXT,
    ACTION,
    GROUP,
};

struct SRow
{
    ERowType m_Type;
    const char *m_pName;
    int CConfig::*m_pValue;
    int m_Min;
    int m_Max;
    int m_Step;
    const char *const *m_ppOptions;
    int m_NumOptions;
    bool m_Experimental = false;
    // External storage (e.g. the Mio bot settings that live outside CConfig/config.h).
    // When set it takes priority over m_pValue.
    int *m_pExt = nullptr;
};

// Row value access: CConfig member pointer or external int storage.
inline int &RowVal(const SRow &Row)
{
    return Row.m_pExt ? *Row.m_pExt : g_Config.*(Row.m_pValue);
}

ColorRGBA ToggleRowFill(const ColorRGBA &Base, const ColorRGBA &Accent, float Toggle)
{
    return ZZThemeLerp(Base, Accent, 0.30f * Toggle);
}



// Slider value text. Some sliders store a scaled integer (e.g. milliseconds)
// and need a custom display format.
void FormatSliderText(int CConfig::*pValue, int Value, char *pBuf, int BufSize)
{
    if(pValue == &CConfig::m_ClMioEdgeBlockDistance || pValue == &CConfig::m_ClMioShaderWidth)
        str_format(pBuf, BufSize, "%.2f", Value / 100.0);
    else if(pValue == &CConfig::m_ClZzAntiAfkSeconds)
        str_format(pBuf, BufSize, "%.3f", (double)Value / 1000.0);
    else
        str_format(pBuf, BufSize, "%d", Value);
}

// Slider value text for rows that may use external storage (m_pExt).
void FormatRowSliderText(const SRow &Row, int Value, char *pBuf, int BufSize)
{
    if(Row.m_pValue==&CConfig::m_ClMioGuiBorderWidth)
        str_format(pBuf,BufSize,"%.2fpx",Value/100.f);
    else if(Row.m_pExt == &g_MioBots.m_PortalDurationMs)
        str_format(pBuf, BufSize, "%.1f", (double)Value / 1000.0);
    else
        FormatSliderText(Row.m_pValue, Value, pBuf, BufSize);
}

constexpr float RowHeight(ERowType Type)
{
    if(Type == ERowType::TEXT)
        return 44.0f;
    if(Type == ERowType::SLIDER)
        return 34.0f;
    if(Type == ERowType::COLOR)
        return 60.0f;
    return 20.0f;
}

constexpr float SubCardHeight(ERowType Type)
{
    if(Type == ERowType::TEXT)
        return 44.0f;
    if(Type == ERowType::MODE)
        return 34.f;
    if(Type == ERowType::TOGGLE)
        return 18.f;
    if(Type == ERowType::SLIDER)
        return 24.f;
    return 20.0f;
}

int *s_pInlineColor = nullptr;
float SubCardHeight(const SRow &Row) { return SubCardHeight(Row.m_Type) + (Row.m_Type == ERowType::COLOR && s_pInlineColor == &RowVal(Row) ? 132.f : 0.f); }
vec2 HudPreviewSize(int Type, float TextW, float FontSize, float Scale) {
    if(Type == 13) return vec2(MusicWidget::Width,MusicWidget::Height(g_Config.m_ClMioMusicLyrics)) * Scale;
    if(Type >= 14) return vec2(std::max(140.f,TextW/Scale+16.f),40.f) * Scale;
    return vec2(TextW+16.f*Scale,FontSize+10.f*Scale);
}
constexpr float BIND_CARD_HEIGHT = 20.0f;
constexpr float SUB_CARD_GAP = 0.0f;
constexpr float SEARCH_INPUT_HEIGHT = 22.0f;

static const float s_aHudHues[] = {0.0f, 0.11f, 0.33f, 0.5f, 0.62f, 0.83f};
constexpr int HUD_HUE_COUNT = (int)(sizeof(s_aHudHues) / sizeof(s_aHudHues[0]));

static const char *const s_apAimModes[] = {"Light", "Medium", "Strong"};
static const char *const s_apFakeAimModes[] = {"Random", "Robot", "Spin", "Lag", "Chaos"};
static const char *const s_apThemes[] = {"Custom", "Violet", "Ruby", "Emerald", "Cyber", "Mono"};
static const char *const s_apGuiStyles[] = {"Classic", "Modern (Liquid Glass)"};
static const char *const s_apTargetModes[] = {"Aim", "Hooked", "Both"};
static const char *const s_apWatermarkStyles[] = {"Minimal", "Stats"}; // Compact = единая капсула, см. RenderZzWatermark

static SRow s_aFakeAimSubs[] = {
    {ERowType::MODE, "Mode", &CConfig::m_KxFakeAimMode, 0, 4, 1, s_apFakeAimModes, 5},
    {ERowType::TOGGLE, "Show for me", &CConfig::m_KxFakeAimShowForMe, 0, 1, 1, nullptr, 0},
    {ERowType::SLIDER, "Speed", &CConfig::m_KxFakeAimSpeed, 1, 100, 1, nullptr, 0},
};

static int s_AimTargetsOpen=0;
static SRow s_aAimbotSubs[] = {

    {ERowType::TOGGLE, "Edge scanner", &CConfig::m_ClZzAimbotEdgeScanner, 0, 1, 1, nullptr, 0},
    {ERowType::SLIDER, "Aim FOV", &CConfig::m_ClZzAimbotFov, 1, 180, 1, nullptr, 0},
    {ERowType::TOGGLE, "Prefer frozen", &CConfig::m_ClZzAimbotPreferFrozen, 0, 1, 1, nullptr, 0},
    {ERowType::TOGGLE, "Silent aim", &CConfig::m_ClZzAimbotSilent, 0, 1, 1, nullptr, 0},
    {ERowType::TOGGLE, "Show FOV", &CConfig::m_ClZzAimbotShowFov, 0, 1, 1, nullptr, 0},
    {ERowType::COLOR, "FOV color", &CConfig::m_ClMioAimbotFovColor, 0, 0, 1, nullptr, 0},
    {ERowType::GROUP,"Targets",nullptr,8,1,1,nullptr,0,false,&s_AimTargetsOpen},

};

static const char *const s_apFngModes[] = {"Auto 360", "Aim on LMB", "Trigger"};
static SRow s_aFngSubs[] = {

    {ERowType::MODE, "Mode", &CConfig::m_ClMioFngMode, 0, 2, 1, s_apFngModes, 3},
    {ERowType::SLIDER, "Trigger distance", &CConfig::m_ClZzFngTriggerDistance, 1, 26, 1, nullptr, 0},
    {ERowType::TOGGLE, "Decision indicator", &CConfig::m_ClZzFngShowDecision, 0, 1, 1, nullptr, 0},
#ifndef CONF_MIO_FREE
    {ERowType::TOGGLE, "Auto Shoot", &CConfig::m_ClZzAutoShoot, 0, 1, 1, nullptr, 0},
#endif
    {ERowType::TOGGLE, "Ricochets", &CConfig::m_ClZzFngAutoLaserBounce, 0, 1, 1, nullptr, 0},
    {ERowType::TOGGLE, "Ping mode", &CConfig::m_ClZzFngPingMode, 0, 1, 1, nullptr, 0},
    {ERowType::TOGGLE, "Fast mode", &CConfig::m_ClZzFngFastMode, 0, 1, 1, nullptr, 0},
    {ERowType::MODE, "Aim mode", &CConfig::m_ClZzFngAimMode, 0, 2, 1, s_apAimModes, 3},
    {ERowType::SLIDER, "Rays per tick", &CConfig::m_ClZzFngAutoLaserRaysPerTick, 1, 64, 1, nullptr, 0},
    {ERowType::SLIDER, "Max bounces", &CConfig::m_ClZzFngAutoLaserMaxBounces, 0, 8, 1, nullptr, 0},
    {ERowType::COLOR, "Path color", &CConfig::m_ClMioFngPathColor, 0, 0, 1, nullptr, 0},
    {ERowType::COLOR, "Trigger color", &CConfig::m_ClMioFngTriggerColor, 0, 0, 1, nullptr, 0},
    {ERowType::COLOR, "Bounce color", &CConfig::m_ClMioFngBounceColor, 0, 0, 1, nullptr, 0},
};

static SRow s_aHammerGunSubs[] = {
    {ERowType::TOGGLE, "Safe hammer gun", &CConfig::m_ClZzHammerGunAutoDisableExtraWeapons, 0, 1, 1, nullptr, 0},
};

static SRow s_aLaserUnfreezeSubs[] = {
    {ERowType::TOGGLE, "Takeover escape", &CConfig::m_ClUnfreezeTakeover, 0, 1, 1, nullptr, 0},
    {ERowType::TOGGLE, "Unfreeze teammates", &CConfig::m_ClUnfreezeTeammates, 0, 1, 1, nullptr, 0},
    {ERowType::TOGGLE, "Show laser path", &CConfig::m_ClUnfreezeDebug, 0, 1, 1, nullptr, 0},
    {ERowType::SLIDER, "Lookahead ticks", &CConfig::m_ClUnfreezeLookahead, 10, 120, 5, nullptr, 0},
    {ERowType::SLIDER, "Compute budget", &CConfig::m_ClUnfreezeBudget, 100, 3000, 100, nullptr, 0},
};

static SRow s_aAntiAfkSubs[] = {
    // Значение хранится в миллисекундах: 1452 => 1.452 сек (шаг 0.001 сек)
    {ERowType::SLIDER, "Seconds", &CConfig::m_ClZzAntiAfkSeconds, 1, 100000, 1, nullptr, 0},
};

static SRow s_aAutoRespawnSubs[] = {
    {ERowType::SLIDER, "After (seconds)", &CConfig::m_ClZzAutoRespawnSeconds, 1, 120, 1, nullptr, 0},
};

static SRow s_aFlySubs[] = {
    {ERowType::TOGGLE, "Relaxed server", &CConfig::m_ClZzPseudoFlyRelaxed, 0, 1, 1, nullptr, 0},
};

static SRow s_aCompanionSubs[] = {
    {ERowType::TOGGLE,"Hook owner to follow",&CConfig::m_ClMioCompanionHookOwner,0,1,1,nullptr,0},
    {ERowType::TOGGLE,"Dummy Unfreeze",&CConfig::m_ClMioDummyUnfreeze,0,1,1,nullptr,0},
    {ERowType::SLIDER, "Follow tiles", &CConfig::m_ClZzCompanionFollowTiles, 0, 30, 1, nullptr, 0},
};

static SRow s_aBubbleSubs[] = {
    {ERowType::SLIDER, "Bubble duration", &CConfig::m_ClZzChatBubbleDuration, 2, 10, 1, nullptr, 0},
};

static SRow s_aGlowSubs[] = {
    {ERowType::SLIDER, "Glow speed", &CConfig::m_ClZzWeaponGlowSpeed, 10, 100, 5, nullptr, 0},
};

static SRow s_aGuiAnimSubs[] = {
    {ERowType::SLIDER, "Animation speed", &CConfig::m_ClZzAnimationSpeed, 25, 200, 5, nullptr, 0},
};

static SRow s_aVisFxSubs[] = {
    {ERowType::SLIDER, "Effects intensity", &CConfig::m_ClZzVisualEffectsIntensity, 0, 100, 5, nullptr, 0},
};

static SRow s_aTargetHudSubs[] = {
    {ERowType::MODE, "Mode", &CConfig::m_ClZzTargetHudMode, 0, 2, 1, s_apTargetModes, 3},
    {ERowType::SLIDER, "Size", &CConfig::m_ClZzTargetHudSize, 50, 200, 5, nullptr, 0},
    {ERowType::SLIDER, "Position X", &CConfig::m_ClZzTargetHudPosX, 0, 100, 1, nullptr, 0},
    {ERowType::SLIDER, "Position Y", &CConfig::m_ClZzTargetHudPosY, 0, 100, 1, nullptr, 0},
    {ERowType::SLIDER, "Bg Opacity", &CConfig::m_ClZzTargetHudAlpha, 10, 100, 5, nullptr, 0},
    {ERowType::TOGGLE, "Show Tee", &CConfig::m_ClZzTargetHudShowSkin, 0, 1, 1, nullptr, 0},
    {ERowType::TOGGLE, "Show Clan", &CConfig::m_ClZzTargetHudShowClan, 0, 1, 1, nullptr, 0},
    {ERowType::TOGGLE, "Show Ping", &CConfig::m_ClZzTargetHudShowPing, 0, 1, 1, nullptr, 0},
    {ERowType::TOGGLE, "Show Distance", &CConfig::m_ClZzTargetHudShowDistance, 0, 1, 1, nullptr, 0},
};

static const char *const s_apBlurAreas[] = {"Whole background", "GUI panels only"};
static SRow s_aBlurSubs[] = {
    {ERowType::MODE, "Blur area", &CConfig::m_ClMioBlurArea, 0, 1, 1, s_apBlurAreas, 2},
    {ERowType::SLIDER, "Blur strength", &CConfig::m_ClZzVisualBlurStrength, 0, 100, 5, nullptr, 0},
};

// Mio render pack 1
static SRow s_aGlassSubs[] = {
    {ERowType::SLIDER, "Refraction", &CConfig::m_ClZzGlassRefraction, 0, 100, 5, nullptr, 0},
    {ERowType::SLIDER, "Chromatic", &CConfig::m_ClZzGlassChromatic, 0, 100, 5, nullptr, 0},
    {ERowType::SLIDER, "Rim light", &CConfig::m_ClZzGlassRim, 0, 100, 5, nullptr, 0},
    {ERowType::TOGGLE, "Music plate glass", &CConfig::m_ClZzMusicGlass, 0, 1, 1, nullptr, 0},
};

static SRow s_aLyricsSubs[] = {
    {ERowType::SLIDER, "Sync offset (ms)", &CConfig::m_ClMioLyricsOffset, -5000, 5000, 50, nullptr, 0},
    {ERowType::SLIDER, "Text size", &CConfig::m_ClMioLyricsSize, 12, 48, 1, nullptr, 0},
    {ERowType::SLIDER, "Height above tee", &CConfig::m_ClMioLyricsHeight, 40, 200, 5, nullptr, 0},
    {ERowType::COLOR, "Text color", &CConfig::m_ClMioLyricsColor, 0, 0, 1, nullptr, 0},
};
static SRow s_aProxySubs[] = {
    {ERowType::TEXT,"SOCKS5 pool (semicolon separated)",&CConfig::m_ClMioProxyEnabled,0,0,1,nullptr,0},
    {ERowType::TOGGLE,"Next proxy on ban",&CConfig::m_ClMioProxyRotate,0,1,1,nullptr,0},
};
static SRow s_aIrcSubs[] = {
    {ERowType::TEXT, "Server", &CConfig::m_ClMioIrcEnabled, 0, 0, 1, nullptr, 0},
    {ERowType::TEXT, "Channel", &CConfig::m_ClMioIrcEnabled, 1, 1, 1, nullptr, 0},
    {ERowType::TEXT, "Nickname", &CConfig::m_ClMioIrcEnabled, 2, 2, 1, nullptr, 0},
    {ERowType::TEXT, "Port", &CConfig::m_ClMioIrcPort, 0, 0, 1, nullptr, 0},
    {ERowType::TOGGLE, "TLS encryption", &CConfig::m_ClMioIrcTls, 0, 1, 1, nullptr, 0},
};
static SRow s_aActiveListSubs[] = {
    {ERowType::TOGGLE, "FPS / ping", &CConfig::m_ClZzVisualHudStats, 0, 1, 1, nullptr, 0},
    {ERowType::SLIDER, "Scale", &CConfig::m_ClMioActiveListScale, 60, 160, 5, nullptr, 0},
    {ERowType::SLIDER, "Background opacity", &CConfig::m_ClMioActiveListOpacity, 0, 100, 5, nullptr, 0},
    {ERowType::TOGGLE, "Rainbow", &CConfig::m_ClMioActiveListRainbow, 0, 1, 1, nullptr, 0},
};
static SRow s_aBloomSubs[] = {
	{ERowType::SLIDER, "Threshold", &CConfig::m_ClZzBloomThreshold, 0, 100, 1, nullptr, 0},
	{ERowType::SLIDER, "Intensity", &CConfig::m_ClZzBloomIntensity, 0, 200, 5, nullptr, 0},
	{ERowType::SLIDER, "Radius", &CConfig::m_ClZzBloomPasses, 1, 3, 1, nullptr, 0},
};

// ── Better Chat sub-settings ──
static SRow s_aBetterChatSubs[] = {
    {ERowType::TOGGLE, "Keep draft on ESC", &CConfig::m_ClMioChatKeepDraft, 0, 1, 1, nullptr, 0},
    {ERowType::TOGGLE, "Show time", &CConfig::m_ClZzBetterChatShowTime, 0, 1, 1, nullptr, 0},
    {ERowType::TOGGLE, "Echo report", &CConfig::m_ClZzBetterChatEchoReport, 0, 1, 1, nullptr, 0},
};

// ── Better Tips sub-settings ──
// Descriptions appear immediately; only pointer following is smoothed.
static SRow s_aBetterTipsSubs[] = {
    {ERowType::SLIDER, "FollowSpeed", &CConfig::m_ClMioGuiTipSpeed, 8, 40, 1, nullptr, 0},
};

static const char *const s_apAvoidModes[] = {"Strict", "Smart"};

static SRow s_aAvoidSubs[] = {
    {ERowType::MODE, "Mode", &CConfig::m_ClZzAvoidMode, 0, 1, 1, s_apAvoidModes, 2},
    {ERowType::TOGGLE, "Freeze", &CConfig::m_ClZzAvoidFreeze, 0, 1, 1, nullptr, 0},
    {ERowType::TOGGLE, "Tele", &CConfig::m_ClZzAvoidTele, 0, 1, 1, nullptr, 0},
    {ERowType::TOGGLE, "Kill", &CConfig::m_ClZzAvoidKill, 0, 1, 1, nullptr, 0},
    // Explicit permissions are respected by both modes.
    {ERowType::TOGGLE, "Override dir", &CConfig::m_ClZzAvoidDir, 0, 1, 1, nullptr, 0},
    {ERowType::TOGGLE, "Override jump", &CConfig::m_ClZzAvoidJumpOverride, 0, 1, 1, nullptr, 0},
    {ERowType::TOGGLE, "Override hook", &CConfig::m_ClZzAvoidHook, 0, 1, 1, nullptr, 0},
    {ERowType::TOGGLE, "Override aim", &CConfig::m_ClZzAvoidAim, 0, 1, 1, nullptr, 0},
    {ERowType::TOGGLE, "Silent aim", &CConfig::m_ClZzAvoidAimSilent, 0, 1, 1, nullptr, 0},
    {ERowType::SLIDER, "Aim FOV", &CConfig::m_ClZzAvoidAimFov, 30, 360, 10, nullptr, 0},
    {ERowType::SLIDER, "Aim angles", &CConfig::m_ClZzAvoidAimAngles, 1, 36, 1, nullptr, 0},
    // Hook search requires both Hook and Aim permissions.
    {ERowType::TOGGLE, "Hook Assist", &CConfig::m_ClZzAvoidHookAssist, 0, 1, 1, nullptr, 0},
    {ERowType::SLIDER, "Prediction ticks", &CConfig::m_ClZzAvoidLookahead, 4, 32, 1, nullptr, 0},
};
static const char *s_apWFlyTechniques[] = {"Auto", "Hammerfly", "Pseudofly", "Kinta", "Speedfly", "Hookfly", "Hammerhitfly", "Deepfly", "Rocketfly", "Shotgunfly", "Jetpack"};
static const char *const s_apFlyKeyModes[]={"Hold","Toggle"};
static SRow s_aJetKeySubs[]={
    {ERowType::KEYBIND,"Bind",&CConfig::m_ClMioJetFlyKey,0,511,1,nullptr,0},
    {ERowType::MODE,"KeyMode",&CConfig::m_ClMioJetFlyKeyMode,0,1,1,s_apFlyKeyModes,2},
    {ERowType::TOGGLE,"Auto",&CConfig::m_ClMioAutoFlyAlways,0,1,1,nullptr,0}};
static SRow s_aHookKeySubs[]={
    {ERowType::KEYBIND,"Bind",&CConfig::m_ClMioHookRideKey,0,511,1,nullptr,0},
    {ERowType::MODE,"KeyMode",&CConfig::m_ClMioHookRideKeyMode,0,1,1,s_apFlyKeyModes,2},
    {ERowType::TOGGLE,"Auto",&CConfig::m_ClMioAutoFlyAlways,0,1,1,nullptr,0}};
static SRow s_aWFlySubs[] = {
    {ERowType::KEYBIND,"Bind",&CConfig::m_ClMioAutoFlyKey,0,511,1,nullptr,0},
    {ERowType::MODE,"KeyMode",&CConfig::m_ClMioAutoFlyKeyMode,0,1,1,s_apFlyKeyModes,2},
    {ERowType::TOGGLE,"Auto",&CConfig::m_ClMioAutoFlyAlways,0,1,1,nullptr,0},
    {ERowType::MODE, "Technique", &CConfig::m_ClZzWFlyTechnique, 0, 10, 1, s_apWFlyTechniques, 11},
#ifndef CONF_MIO_FREE
    {ERowType::TOGGLE, "Aled", &CConfig::m_ClZzAutoFlyAled, 0, 1, 1, nullptr, 0},
#endif
    {ERowType::TOGGLE, "Triple Fly", &CConfig::m_ClZzAutoFlyTripleFly, 0, 1, 1, nullptr, 0},
    {ERowType::SLIDER, "Render Width", &CConfig::m_ClZzAutoFlyRenderWidth, 1, 100, 1, nullptr, 0},
    {ERowType::SLIDER, "Render Length", &CConfig::m_ClZzAutoFlyRenderLength, 1, 100, 1, nullptr, 0},
};

static SRow s_aFreezeEdgeSubs[] = {
    {ERowType::SLIDER,"Lookahead",&CConfig::m_ClMioFreezeEdgeHorizon,4,32,1,nullptr,0},
    {ERowType::SLIDER,"Margin",&CConfig::m_ClMioFreezeEdgeMargin,0,12,1,nullptr,0},
};
static SRow s_aDodgeSubs[] = {
    {ERowType::TOGGLE,"Hooks",&CConfig::m_ClMioDodgeHooks,0,1,1,nullptr,0},
    {ERowType::TOGGLE,"Freeze",&CConfig::m_ClMioDodgeFreeze,0,1,1,nullptr,0},
    {ERowType::SLIDER,"Lookahead",&CConfig::m_ClMioDodgeHorizon,4,32,1,nullptr,0},
    {ERowType::TOGGLE,"Jump",&CConfig::m_ClMioDodgeJump,0,1,1,nullptr,0},
    {ERowType::TOGGLE,"OwnShots",&CConfig::m_ClMioDodgeOwn,0,1,1,nullptr,0},
};
static SRow s_aAuraSubs[] = {
    {ERowType::TOGGLE,"Hit frozen",&CConfig::m_ClMioAuraFrozen,0,1,1,nullptr,0},
    {ERowType::TOGGLE,"Ignore friends",&CConfig::m_ClMioAuraFriends,0,1,1,nullptr,0},
};
static const char *const s_apAutoClickModes[]={"Hold","Always"};
static SRow s_aAutoClickerSubs[] = {
    {ERowType::MODE,"Mode",&CConfig::m_ClMioAutoClickerMode,0,1,1,s_apAutoClickModes,2},
    {ERowType::SLIDER,"CPS",&CConfig::m_ClMioAutoClickerCps,1,50,1,nullptr,0},
};
static SRow s_aCombatRows[] = {
    {ERowType::TOGGLE, "Aimbot", &CConfig::m_ClZzAimbotEnabled, 0, 1, 1, nullptr, 0},
    {ERowType::TOGGLE, "Hammer assist", &CConfig::m_ClZzHammerAssistEnabled, 0, 1, 1, nullptr, 0},
    {ERowType::TOGGLE, "FNG Laser", &CConfig::m_ClZzFngTriggerLaser, 0, 1, 1, nullptr, 0},
    {ERowType::TOGGLE, "Fake Aim", &CConfig::m_KxFakeAim, 0, 1, 1, nullptr, 0},
#ifndef CONF_MIO_FREE
    {ERowType::TOGGLE, "Spawn Block", nullptr, 0, 1, 1, nullptr, 0, false, &g_MioBots.m_SpawnBlock},
#endif
#ifndef CONF_MIO_FREE
	{ERowType::TOGGLE, "Auto hold jump", &CConfig::m_ClMioAutoHoldJump, 0, 1, 1, nullptr, 0},
#endif
	{ERowType::TOGGLE, "Auto rehook", nullptr, 0, 1, 1, nullptr, 0, false, &g_MioBots.m_AutoRehook},
    {ERowType::TOGGLE,"NoHitDelay",&CConfig::m_ClMioNoHitDelay,0,1,1,nullptr,0},
#ifndef CONF_MIO_FREE
    {ERowType::TOGGLE,"DodgeBot",&CConfig::m_ClMioDodgeBot,0,1,1,nullptr,0},
#endif
    {ERowType::TOGGLE,"Aura",&CConfig::m_ClMioAura,0,1,1,nullptr,0},
    {ERowType::TOGGLE,"AutoClicker",&CConfig::m_ClMioAutoClicker,0,1,1,nullptr,0},
};

static SRow s_aRehookSubs[] = {
    {ERowType::TOGGLE, "On miss", &CConfig::m_ClMioRehookOnMiss, 0, 1, 1, nullptr, 0},
    {ERowType::TOGGLE, "On release", &CConfig::m_ClMioRehookOnRelease, 0, 1, 1, nullptr, 0},
    {ERowType::SLIDER, "Retries", &CConfig::m_ClMioRehookAttempts, 0, 20, 1, nullptr, 0},
    {ERowType::SLIDER, "Delay (ticks)", &CConfig::m_ClMioRehookDelay, 1, 25, 1, nullptr, 0},
    {ERowType::SLIDER, "Timeout (s)", &CConfig::m_ClMioRehookTimeout, 1, 10, 1, nullptr, 0},
    {ERowType::TOGGLE, "After fire", &CConfig::m_ClMioRehookAfterFire, 0, 1, 1, nullptr, 0},
};
static SRow s_aSpawnBlockSubs[] = {
	{ERowType::SLIDER, "Frozen reset (seconds)", nullptr, 1, 10, 1, nullptr, 0, false, &g_MioBots.m_SpawnBlockFreezeReset},
	{ERowType::SLIDER, "Range", nullptr, 64, 800, 16, nullptr, 0, false, &g_MioBots.m_SpawnBlockRange},
};

static const char *const s_apSpoofModes[] = {"Off", "DDNet20.1", "DDNet20.0", "BestClient", "Cactus", "TClient", "EClient", "RClient", "Chillerbot-ux", "InfClass", "DDNet-sm64", "StA", "FeX", "AllTheHaxx"};
static SRow s_aSpoofSubs[]={{ERowType::MODE,"Version",&CConfig::m_ClZzSpoofIdentity,0,13,1,s_apSpoofModes,14}};
// Misc layout: all ANTI modules on top, then all AUTO modules right below them.
static SRow s_aFakeLagSubs[] = {{ERowType::SLIDER, "Interval (ms)", &CConfig::m_ClMioFakeLagMs, 20, 400, 10, nullptr, 0}};
static SRow s_aDeathTextSubs[] = {
    {ERowType::TEXT, "Respawn chat message", &CConfig::m_ClMioDeathText, 0, 0, 1, nullptr, 0},
};
static SRow s_aSwingSubs[] = {
    {ERowType::SLIDER, "Speed (%)", &CConfig::m_ClMioSwingSpeed, 25, 250, 5, nullptr, 0},
};
static SRow s_aEdgeBlockSubs[] = {
    {ERowType::SLIDER, "Lookahead (tiles)", &CConfig::m_ClMioEdgeBlockDistance, 0, 200, 1, nullptr, 0},
};
static const char *const s_apVoteChoices[] = {"Yes (F3)", "No (F4)"};
static SRow s_aAutoVoteSubs[] = {
    {ERowType::MODE, "Vote", &CConfig::m_ClMioAutoVoteChoice, 0, 1, 1, s_apVoteChoices, 2},
    {ERowType::SLIDER, "Delay (seconds)", &CConfig::m_ClMioAutoVoteDelay, 0, 10, 1, nullptr, 0},
};
static SRow s_aAutoAnswerSubs[] = {
    {ERowType::TEXT, "Reply message", &CConfig::m_ClMioAutoAnswer, 0, 0, 1, nullptr, 0},
    {ERowType::SLIDER, "Cooldown (seconds)", &CConfig::m_ClMioAutoAnswerCooldown, 5, 300, 5, nullptr, 0},
};
static SRow s_aSpammerSubs[] = {
    {ERowType::TEXT, "Message", &CConfig::m_ClMioSpammer, 0, 0, 1, nullptr, 0},
    {ERowType::SLIDER, "Interval (seconds)", &CConfig::m_ClMioSpammerInterval, 1, 120, 1, nullptr, 0},
};
static SRow s_aTrajectorySubs[] = {

    {ERowType::TOGGLE, "Show ricochets", &CConfig::m_ClMioTrajectoriesRicochet, 0, 1, 1, nullptr, 0},
    {ERowType::TOGGLE,"Own movement",&CConfig::m_ClMioTrajectoriesMovement,0,1,1,nullptr,0},
    {ERowType::COLOR, "Weapon color", &CConfig::m_ClMioTrajectoryColor, 0, 0, 1, nullptr, 0},
    {ERowType::COLOR, "Highlight color", &CConfig::m_ClMioTrajectoryHighlight, 0, 0, 1, nullptr, 0},
    {ERowType::COLOR, "Movement color", &CConfig::m_ClMioMovementPathColor, 0, 0, 1, nullptr, 0},
};
static const char *const s_apPreviewCorners[] = {"Top right", "Top left", "Bottom right", "Bottom left"};
static SRow s_aDummyPreviewSubs[] = {
    {ERowType::MODE, "Corner", &CConfig::m_ClMioDummyPreviewCorner, 0, 3, 1, s_apPreviewCorners, 4},
    {ERowType::SLIDER, "Dummy slot (0 = active)", &CConfig::m_ClMioDummyPreviewSlot, 0, 63, 1, nullptr, 0},
    {ERowType::SLIDER, "Size", &CConfig::m_ClMioDummyPreviewSize, 15, 40, 1, nullptr, 0},
};
static const char *const s_apGhostTargets[]={"Tiles","Players","Both"};
static const char *const s_apFlickerModes[]={"Skin","Colors","Both"};
static const char *const s_apComboWeapons[]={"Hammer","Gun","Shotgun","Grenade","Laser"};
static SRow s_aGhostSubs[]={
    {ERowType::MODE,"Target",&CConfig::m_ClMioGhostTarget,0,2,1,s_apGhostTargets,3},
    {ERowType::SLIDER,"Range",&CConfig::m_ClMioGhostRange,32,800,16,nullptr,0},
    {ERowType::SLIDER,"Cycle (ticks)",&CConfig::m_ClMioGhostRelease,2,25,1,nullptr,0},
};
static SRow s_aFlickerSubs[]={
    {ERowType::MODE,"Mode",&CConfig::m_ClMioSkinFlickerMode,0,2,1,s_apFlickerModes,3},
    {ERowType::SLIDER,"Interval (s)",&CConfig::m_ClMioSkinFlickerDelay,5,30,1,nullptr,0},
};
static SRow s_aMiddleSubs[]={
    {ERowType::MODE,"First",&CConfig::m_ClMioMiddleFirst,0,4,1,s_apComboWeapons,5},
    {ERowType::MODE,"Second",&CConfig::m_ClMioMiddleSecond,0,4,1,s_apComboWeapons,5},
    {ERowType::SLIDER,"Delay (ticks)",&CConfig::m_ClMioMiddleDelay,2,50,1,nullptr,0},
};
static const char *const s_apKillStyles[] = {"Burst", "Ring", "Fountain", "Off"};
static const char *const s_apKillSounds[] = {"Off", "Roblox", "Re:Zero", "Neverlose", "Gush", "GMod", "Fortnite"};
static int s_KillTargetsOpen = 0, s_KillPlayersOpen = 0;
static SRow s_aKillEffectPage[20];
static const char *const s_apVelocityModes[] = {"Strict", "Smart"};
static SRow s_aKillEffectSubs[] = {
    {ERowType::MODE, "Effect", &CConfig::m_ClMioKillEffectStyle, 0, 3, 1, s_apKillStyles, 4},
    {ERowType::MODE, "Sound", &CConfig::m_ClMioKillEffectSound, 0, 6, 1, s_apKillSounds, 7},
    {ERowType::COLOR, "Color", &CConfig::m_ClMioKillEffectColor, 0, 0, 1, nullptr, 0},
    {ERowType::SLIDER, "Lifetime (ms)", &CConfig::m_ClMioKillEffectDuration, 200, 5000, 1, nullptr, 0},
    {ERowType::SLIDER, "Volume", &CConfig::m_ClMioKillEffectVolume, 0, 100, 1, nullptr, 0},
};
static SRow s_aUnfocusedSubs[] = {
    {ERowType::SLIDER, "Background FPS", &CConfig::m_ClMioUnfocusedFpsLimit, 5, 120, 1, nullptr, 0},
};
static const char *const s_apTimerModes[]={"1: Classic","2: Continuous"};
static SRow s_aSprintSubs[]={
    {ERowType::SLIDER,"Speed (%)",&CConfig::m_ClMioSprintBoost,100,200,5,nullptr,0},
    {ERowType::TOGGLE,"Downward hook",&CConfig::m_ClMioSprintHook,0,1,1,nullptr,0},
};
static SRow s_aTimerSubs[] = {
    {ERowType::MODE,"Mode",&CConfig::m_ClMioTimerMode,0,1,1,s_apTimerModes,2},
    {ERowType::SLIDER, "Speed (%)", &CConfig::m_ClMioTimerSpeed, 25, 300, 1, nullptr, 0},
};
static const char *const s_apShotgunTargets[]={"Self","Players"};
static SRow s_aShotgunSubs[]={
    {ERowType::MODE,"Target",&CConfig::m_ClMioShotgunTarget,0,1,1,s_apShotgunTargets,2},
};
static SRow s_aVelocitySubs[] = {
    {ERowType::MODE, "Mode", &CConfig::m_ClMioVelocityMode, 0, 1, 1, s_apVelocityModes, 2},
};
static SRow s_aNameProtectSubs[] = {
    {ERowType::TEXT,"Display name",&CConfig::m_ClMioNameProtect,0,0,1,nullptr,0},
    {ERowType::TEXT,"Display skin",&CConfig::m_ClMioNameProtect,1,0,1,nullptr,0},
};
static SRow s_aFastFallSubs[] = {
    {ERowType::SLIDER,"Gravity (%)",&CConfig::m_ClMioFastFallGravity,100,1000,25,nullptr,0},
};
static SRow s_aStepSubs[] = {
    {ERowType::SLIDER,"Height (tiles)",&CConfig::m_ClMioStepHeight,1,4,1,nullptr,0},
};
static SRow s_aMiscRows[] = {

	// ── ANTI ──
	{ERowType::TOGGLE, "Anti AFK", &CConfig::m_ClZzAntiAfk, 0, 1, 1, nullptr, 0},
	// ── AUTO ──
	{ERowType::TOGGLE, "Auto Respawn", &CConfig::m_ClZzAutoRespawn, 0, 1, 1, nullptr, 0},
#ifndef CONF_MIO_FREE
	{ERowType::TOGGLE, "Auto shotgun", &CConfig::m_ClZzAutoShotgun, 0, 1, 1, nullptr, 0},
#endif
	{ERowType::TOGGLE, "Auto aled", &CConfig::m_ClZzAutoAled, 0, 1, 1, nullptr, 0},
#ifndef CONF_MIO_FREE
	{ERowType::TOGGLE, "Auto drag", &CConfig::m_ClMioAutoDrag, 0, 1, 1, nullptr, 0},
#endif
	// ── остальное ──
	{ERowType::TOGGLE, "Laser unfreeze", &CConfig::m_ClUnfreezeBot, 0, 1, 1, nullptr, 0},
#ifndef CONF_MIO_FREE
	{ERowType::TOGGLE, "Companion", &CConfig::m_ClZzCompanionEnabled, 0, 1, 1, nullptr, 0},
#endif
	{ERowType::TOGGLE, "Hammer gun", &CConfig::m_ClZzHammerGun, 0, 1, 1, nullptr, 0},
	{ERowType::TOGGLE, "Rapid fire", &CConfig::m_KxRapidFire, 0, 1, 1, nullptr, 0},
#ifndef CONF_MIO_FREE
    {ERowType::TOGGLE, "Swing", &CConfig::m_ClMioSwing, 0, 1, 1, nullptr, 0},
#endif
    {ERowType::TOGGLE, "Spammer", &CConfig::m_ClMioSpammer, 0, 1, 1, nullptr, 0},
    {ERowType::TOGGLE, "Auto Vote", &CConfig::m_ClMioAutoVote, 0, 1, 1, nullptr, 0},
    {ERowType::TOGGLE, "Auto Answer", &CConfig::m_ClMioAutoAnswer, 0, 1, 1, nullptr, 0},
    {ERowType::TOGGLE, "Dummy Preview", &CConfig::m_ClMioDummyPreview, 0, 1, 1, nullptr, 0},
    {ERowType::TOGGLE, "Death text", &CConfig::m_ClMioDeathText, 0, 1, 1, nullptr, 0},
    {ERowType::TOGGLE,"SkinFlicker",&CConfig::m_ClMioSkinFlicker,0,1,1,nullptr,0},
    {ERowType::TOGGLE,"MiddleClick",&CConfig::m_ClMioMiddleClick,0,1,1,nullptr,0},
    {ERowType::TOGGLE, "Kill Effects", &CConfig::m_ClMioKillEffects, 0, 1, 1, nullptr, 0},
    {ERowType::TOGGLE, "UnfocusedFPS", &CConfig::m_ClMioUnfocusedFps, 0, 1, 1, nullptr, 0},
    {ERowType::TOGGLE, "ModDetector", &CConfig::m_ClMioModDetector, 0, 1, 1, nullptr, 0},
    {ERowType::TOGGLE, "AntiSpam", &CConfig::m_ClMioAntiSpam, 0, 1, 1, nullptr, 0},
    {ERowType::TOGGLE,"NameProtect",&CConfig::m_ClMioNameProtect,0,1,1,nullptr,0},
    {ERowType::TOGGLE,"NoNarrator",&CConfig::m_ClMioNoNarrator,0,1,1,nullptr,0},
    {ERowType::TOGGLE,"NoRotate",&CConfig::m_ClMioNoRotate,0,1,1,nullptr,0},
};

static const char *const s_apMioShapes[] = {"Circle", "Square", "Crystal", "Star", "Heart", "Wire Cube"};
static const char *const s_apMioCosmetics[] = {"Off", "Hat", "Glasses", "Hat + glasses", "Crown", "Headphones", "Horns", "Wizard hat", "Visor", "Angel"};
static const char *const s_apMioAspects[] = {"Auto", "4:3", "5:4", "16:9", "16:10", "21:9", "4:5", "32:9"};
static SRow s_aMioJumpCirclesSubs[] = {
    {ERowType::TOGGLE, "Self only", &CConfig::m_ClMioJumpSelf, 0, 1, 1, nullptr, 0},
    {ERowType::COLOR, "Color", &CConfig::m_ClMioPortalColor, 0, 0, 1, nullptr, 0},
    {ERowType::SLIDER, "Refraction", &CConfig::m_ClMioPortalRefraction, 0, 500, 5, nullptr, 0},
    {ERowType::SLIDER, "Chromatic", &CConfig::m_ClMioPortalChromatic, 0, 500, 5, nullptr, 0},
    {ERowType::SLIDER, "Duration (s)", nullptr, 300, 10000, 100, nullptr, 0, false, &g_MioBots.m_PortalDurationMs},
};
static SRow s_aMioParticlesSubs[] = {
    {ERowType::TOGGLE, "Behind tiles", &CConfig::m_ClMioParticleBehindTiles, 0, 1, 1, nullptr, 0},
    {ERowType::MODE, "Shape", &CConfig::m_ClMioParticleShape, 0, 5, 1, s_apMioShapes, 6},
    {ERowType::SLIDER, "Amount", &CConfig::m_ClMioParticleCount, 0, 500, 1, nullptr, 0},
    {ERowType::COLOR, "Color", &CConfig::m_ClMioParticleColor, 0, 0, 1, nullptr, 0},
    {ERowType::SLIDER, "Size", &CConfig::m_ClMioParticleSize, 1, 32, 1, nullptr, 0},
    {ERowType::SLIDER, "Speed", &CConfig::m_ClMioParticleSpeed, 0, 400, 10, nullptr, 0},
    {ERowType::SLIDER,"Chaos",&CConfig::m_ClMioParticleChaos,0,100,5,nullptr,0},
    {ERowType::SLIDER, "Opacity", &CConfig::m_ClMioParticleOpacity, 0, 100, 5, nullptr, 0},
};
static SRow s_aMioCosmeticSubs[] = {
    {ERowType::TOGGLE, "Self only", &CConfig::m_ClMioCosmeticSelf, 0, 1, 1, nullptr, 0},
    {ERowType::COLOR, "Color", &CConfig::m_ClMioCosmeticColor, 0, 0, 1, nullptr, 0},
};
static SRow s_aMioFogSubs[] = {
    {ERowType::COLOR, "Color", &CConfig::m_ClMioFogColor, 0, 0, 1, nullptr, 0},
    {ERowType::SLIDER, "Opacity", &CConfig::m_ClMioFogAlpha, 0, 100, 1, nullptr, 0},
};
static SRow s_aMioChamsSubs[] = {
    {ERowType::TOGGLE, "Self only", &CConfig::m_ClMioChamsSelf, 0, 1, 1, nullptr, 0},
    {ERowType::COLOR, "Color", &CConfig::m_ClMioChamsColor, 0, 0, 1, nullptr, 0},
    {ERowType::SLIDER, "Opacity", &CConfig::m_ClMioChamsAlpha, 0, 100, 1, nullptr, 0},
    {ERowType::SLIDER, "Tee size", &CConfig::m_ClMioChamsSize, 50, 200, 1, nullptr, 0},
};
static SRow s_aMioTargetHitSubs[] = {
    {ERowType::TOGGLE, "Only my hits", &CConfig::m_ClMioTargetOwnHits, 0, 1, 1, nullptr, 0},
    {ERowType::COLOR, "Crystal color", &CConfig::m_ClMioHitColor, 0, 0, 1, nullptr, 0},
};
static const char *const s_apMioStormStyles[] = {"Forked", "Twin strike", "Spiral"};
static const char *const s_apMioStormTriggers[] = {"Deep freeze only", "Any freeze"};
static SRow s_aMioFreezeStormSubs[] = {
    {ERowType::MODE, "Trigger", &CConfig::m_ClMioStormTrigger, 0, 1, 1, s_apMioStormTriggers, 2},
    {ERowType::MODE, "Lightning type", &CConfig::m_ClMioStormStyle, 0, 2, 1, s_apMioStormStyles, 3},
    {ERowType::TOGGLE, "Self only", &CConfig::m_ClMioStormSelf, 0, 1, 1, nullptr, 0},
    {ERowType::SLIDER, "Size", &CConfig::m_ClMioStormSize, 50, 200, 1, nullptr, 0},
    {ERowType::SLIDER, "Sparks", &CConfig::m_ClMioStormSparks, 0, 100, 1, nullptr, 0},
    {ERowType::COLOR, "Color", &CConfig::m_ClMioStormColor, 0, 0, 1, nullptr, 0},
    {ERowType::SLIDER, "Opacity", &CConfig::m_ClMioStormAlpha, 0, 100, 1, nullptr, 0},
    {ERowType::SLIDER, "Screen shake", &CConfig::m_ClMioStormShake, 0, 100, 1, nullptr, 0},
};
static SRow s_aMioCursorBlurSubs[] = {
    {ERowType::SLIDER,"Trail (ms)",&CConfig::m_ClMioCursorTrail,50,1000,10,nullptr,0},
    {ERowType::SLIDER, "Strength", &CConfig::m_ClMioCursorBlurStrength, 0, 100, 1, nullptr, 0},
};
static SRow s_aMioWorldScanSubs[] = {
	{ERowType::TOGGLE, "Scan on freeze", &CConfig::m_ClMioScanOnFreeze, 0, 1, 1, nullptr, 0},
	{ERowType::COLOR, "Color", &CConfig::m_ClMioScanColor, 0, 0, 1, nullptr, 0},
	{ERowType::TOGGLE, "Scan on jump", &CConfig::m_ClMioScanOnJump, 0, 1, 1, nullptr, 0},
};
static const char *const s_apTeeGlintStyles[] = {"Shimmer", "Enchant", "Tinted"};
static int s_ShaderTargetsOpen = 0;
static SRow s_aShaderTargetSubs[] = {
    {ERowType::TOGGLE,"Self only",&CConfig::m_ClMioShaderSelf,0,1,1,nullptr,0},
    {ERowType::TOGGLE,"Players",&CConfig::m_ClMioShaderPlayers,0,1,1,nullptr,0},
    {ERowType::TOGGLE,"Weapons",&CConfig::m_ClMioShaderWeapons,0,1,1,nullptr,0},
    {ERowType::TOGGLE,"Hook",&CConfig::m_ClMioShaderHook,0,1,1,nullptr,0},
    {ERowType::TOGGLE,"Hands",&CConfig::m_ClMioShaderHands,0,1,1,nullptr,0},
};
static SRow s_aShaderPage[24];
static SRow s_aMioTeeGlintSubs[] = {
	{ERowType::MODE, "Style", &CConfig::m_ClMioGlintStyle, 0, 2, 1, s_apTeeGlintStyles, 3},
    {ERowType::GROUP,"Target",nullptr,5,1,1,nullptr,0,false,&s_ShaderTargetsOpen},
	{ERowType::COLOR, "Glint color", &CConfig::m_ClMioGlintColor, 0, 0, 1, nullptr, 0},
	{ERowType::SLIDER, "Glint opacity", &CConfig::m_ClMioGlintAlpha, 0, 100, 1, nullptr, 0},
	{ERowType::TOGGLE, "Outline", &CConfig::m_ClMioShaderOutline, 0, 1, 1, nullptr, 0},
	{ERowType::SLIDER, "Outline (px)", &CConfig::m_ClMioShaderWidth, 25, 800, 25, nullptr, 0},
    {ERowType::SLIDER, "Glow opacity", &CConfig::m_ClMioShaderGlow, 0, 100, 1, nullptr, 0},
    {ERowType::COLOR, "Outline color", &CConfig::m_ClMioShaderOutlineColor, 0, 0, 1, nullptr, 0},
	{ERowType::TOGGLE, "Transparent fill", &CConfig::m_ClMioShaderFill, 0, 1, 1, nullptr, 0},
	{ERowType::COLOR, "Fill color", &CConfig::m_ClMioShaderFillColor, 0, 0, 1, nullptr, 0},
	{ERowType::SLIDER, "Fill opacity", &CConfig::m_ClMioShaderFillAlpha, 0, 100, 1, nullptr, 0},
};

static const char *const s_apGlintStyles[] = {"Shimmer", "Enchantment"};
static SRow s_aSkySubs[] = {
	{ERowType::SLIDER, "Map lighting", &CConfig::m_ClMioAmbienceStrength, 0, 100, 1, nullptr, 0},
	{ERowType::TOGGLE, "Gradient", &CConfig::m_ClMioSkyGradient, 0, 1, 1, nullptr, 0},
	{ERowType::COLOR, "Bottom color", &CConfig::m_ClMioSkyColor, 0, 0, 1, nullptr, 0},
	{ERowType::COLOR, "Top color", &CConfig::m_ClMioSkyTopColor, 0, 0, 1, nullptr, 0},
};
static SRow s_aLogoutSubs[] = {{ERowType::TOGGLE, "Self only", &CConfig::m_ClMioLogoutSelf, 0, 1, 1, nullptr, 0},{ERowType::SLIDER, "Lifetime (seconds)", &CConfig::m_ClMioLogoutSeconds, 10, 600, 10, nullptr, 0}};
static SRow s_aNameplateSubs[] = {
	{ERowType::TOGGLE, "Show own name", &CConfig::m_ClNamePlatesOwn, 0, 1, 1, nullptr, 0},
	{ERowType::TOGGLE, "Always visible", &CConfig::m_ClNamePlatesAlways, 0, 1, 1, nullptr, 0},
	{ERowType::COLOR, "Gradient start", &CConfig::m_ClMioNameplateColor, 0, 0, 1, nullptr, 0},
	{ERowType::COLOR, "Gradient end", &CConfig::m_ClMioNameplateColor2, 0, 0, 1, nullptr, 0},
	{ERowType::SLIDER, "Size", &CConfig::m_ClMioNameplateSize, 50, 200, 5, nullptr, 0},
	{ERowType::TOGGLE, "Ping", &CConfig::m_ClMioNameplatePing, 0, 1, 1, nullptr, 0},
	{ERowType::TOGGLE, "Known weapons", &CConfig::m_ClMioNameplateWeapons, 0, 1, 1, nullptr, 0},
};
static SRow s_aFakePingSubs[] = {{ERowType::SLIDER, "Target ping ", &CConfig::m_ClMioFakePingValue, 0, 999, 1, nullptr, 0}};
static SRow s_aNoRenderSubs[] = {
    {ERowType::TOGGLE, "Hammer hit", &CConfig::m_ClMioHideHit, 0, 1, 1, nullptr, 0},
    {ERowType::TOGGLE, "Air jump", &CConfig::m_ClMioHideJump, 0, 1, 1, nullptr, 0},
    {ERowType::TOGGLE, "Spawn", &CConfig::m_ClMioHideSpawn, 0, 1, 1, nullptr, 0},
    {ERowType::TOGGLE, "Death", &CConfig::m_ClMioHideDeath, 0, 1, 1, nullptr, 0},
    {ERowType::TOGGLE, "Explosion", &CConfig::m_ClMioHideExplosion, 0, 1, 1, nullptr, 0},
    {ERowType::TOGGLE, "Trails", &CConfig::m_ClMioHideTrails, 0, 1, 1, nullptr, 0},
};
static const char *const s_apSoulFlights[] = {"Straight", "Random"};
static SRow s_aHeavenSubs[] = {
    {ERowType::MODE, "Mode", &CConfig::m_ClMioSoulFlight, 0, 1, 1, s_apSoulFlights, 2},
    {ERowType::TOGGLE, "Only my hits", &CConfig::m_ClMioSoulOwnHits, 0, 1, 1, nullptr, 0},
    {ERowType::TOGGLE, "Self only (death)", &CConfig::m_ClMioSoulSelf, 0, 1, 1, nullptr, 0},
    {ERowType::SLIDER, "Flight (ms)", &CConfig::m_ClMioSoulDuration, 500, 10000, 100, nullptr, 0},
    {ERowType::COLOR, "Color", &CConfig::m_ClMioSoulColor, 0, 0, 1, nullptr, 0},
    {ERowType::SLIDER, "Opacity", &CConfig::m_ClMioSoulOpacity, 0, 100, 1, nullptr, 0},
    {ERowType::TOGGLE, "On hit", &CConfig::m_ClMioSoulOnHit, 0, 1, 1, nullptr, 0},
};
static SRow s_aRenderRows[] = {
    {ERowType::TOGGLE, "NoRender", &CConfig::m_ClMioNoRender, 0, 1, 1, nullptr, 0},
    {ERowType::TOGGLE, "Trajectories", &CConfig::m_ClMioTrajectories, 0, 1, 1, nullptr, 0},
	{ERowType::TOGGLE, "Ambience / Sky color", &CConfig::m_ClMioSky, 0, 1, 1, nullptr, 0},
#ifndef CONF_MIO_FREE
	{ERowType::TOGGLE, "Logout spots", &CConfig::m_ClMioLogoutSpots, 0, 1, 1, nullptr, 0},
#endif
	{ERowType::TOGGLE, "Better nameplates", &CConfig::m_ClMioBetterNameplates, 0, 1, 1, nullptr, 0},
	{ERowType::TOGGLE, "Jump Circles", &CConfig::m_ClMioJumpCircles, 0, 1, 1, nullptr, 0},
	{ERowType::TOGGLE, "Map particles", &CConfig::m_ClMioParticles, 0, 1, 1, nullptr, 0},
	{ERowType::MODE, "Cosmetics", &CConfig::m_ClMioCosmetic, 0, 9, 1, s_apMioCosmetics, 10},
	{ERowType::TOGGLE, "Smooth animation", &CConfig::m_ClMioSmooth, 0, 1, 1, nullptr, 0},
	{ERowType::TOGGLE, "World fog", &CConfig::m_ClMioFog, 0, 1, 1, nullptr, 0},
	{ERowType::TOGGLE, "Chams", &CConfig::m_ClMioChams, 0, 1, 1, nullptr, 0},
	{ERowType::TOGGLE, "Target hit crystals", &CConfig::m_ClMioTargetHit, 0, 1, 1, nullptr, 0},
	{ERowType::TOGGLE, "Freeze storm", &CConfig::m_ClMioFreezeStorm, 0, 1, 1, nullptr, 0},
	{ERowType::MODE, "Aspect ratio", &CConfig::m_TcRenderAspectRatio, 0, 7, 1, s_apMioAspects, 8},
	{ERowType::TOGGLE, "Cursor motion blur", &CConfig::m_ClMioCursorBlur, 0, 1, 1, nullptr, 0},
	{ERowType::TOGGLE, "World Scan", &CConfig::m_ClMioWorldScan, 0, 1, 1, nullptr, 0},
	{ERowType::TOGGLE, "Shader", &CConfig::m_ClMioTeeGlint, 0, 1, 1, nullptr, 0},
#ifndef CONF_MIO_FREE
	{ERowType::TOGGLE, "Heaven", &CConfig::m_ClMioDeathSoul, 0, 1, 1, nullptr, 0},
#endif

	{ERowType::TOGGLE, "Chat bubbles", &CConfig::m_ClZzChatBubbles, 0, 1, 1, nullptr, 0},
#ifndef CONF_MIO_FREE
	{ERowType::TOGGLE, "Weapon glow", &CConfig::m_ClZzWeaponGlow, 0, 1, 1, nullptr, 0},
#endif
	{ERowType::TOGGLE, "ESP", &CConfig::m_ClZzEspEnabled, 0, 1, 1, nullptr, 0},
	{ERowType::TOGGLE, "Hit Color", &CConfig::m_ClZzHitColorEnabled, 0, 1, 1, nullptr, 0},
#ifndef CONF_MIO_FREE
	{ERowType::TOGGLE, "Target HUD", &CConfig::m_ClZzTargetHud, 0, 1, 1, nullptr, 0},
#endif
};

static_assert(std::size(s_aRenderRows) <= 32, "Render panel animation arrays must fit all modules");

static SRow s_aTideSubs[] = {
    {ERowType::SLIDER, "Wave distance", &CConfig::m_ClZzTideWaveDistance, 100, 600, 20, nullptr, 0},
    {ERowType::SLIDER, "Wave width", &CConfig::m_ClZzTideWaveWidth, 60, 320, 10, nullptr, 0},
};

static const char *const s_apDragBindModes[] = {"Toggle", "Hold"};
static SRow s_aAutoDragSubs[] = {
    {ERowType::SLIDER,"Body zone",&CConfig::m_ClMioAutoDragDeadzone,14,80,1,nullptr,0},
	{ERowType::MODE, "Bind mode", &CConfig::m_ClMioAutoDragBindMode, 0, 1, 1, s_apDragBindModes, 2},
	{ERowType::SLIDER, "Range", &CConfig::m_ClMioAutoDragRange, 32, 800, 16, nullptr, 0},
	{ERowType::SLIDER, "Field of view", &CConfig::m_ClMioAutoDragFov, 1, 360, 5, nullptr, 0},
};
static SRow s_aHoldJumpSubs[] = {
	{ERowType::SLIDER, "Hold ticks", &CConfig::m_ClMioHoldJumpTicks, 2, 25, 1, nullptr, 0},
};

static SRow s_aMovementRows[] = {

    {ERowType::TOGGLE, "Fake lag", &CConfig::m_ClMioFakeLag, 0, 1, 1, nullptr, 0},
	{ERowType::TOGGLE, "Fast practice (local)", &CConfig::m_ClMioFastPractice, 0, 1, 1, nullptr, 0},
	{ERowType::TOGGLE, "All dummy copy", &CConfig::m_ClMioAllDummyCopy, 0, 1, 1, nullptr, 0},
	{ERowType::TOGGLE, "4+DummyFly", &CConfig::m_ClMioChainFly, 0, 1, 1, nullptr, 0},
	{ERowType::TOGGLE, "Avoid Tiles", &CConfig::m_ClZzAvoidEnabled, 0, 1, 1, nullptr, 0},
	{ERowType::TOGGLE, "Autofly", &CConfig::m_ClZzWFlyEnabled, 0, 1, 1, nullptr, 0},
    {ERowType::TOGGLE, "Jet Fly", &CConfig::m_ClMioJetFly, 0, 1, 1, nullptr, 0},
    {ERowType::TOGGLE, "Hook Ride", &CConfig::m_ClMioHookRide, 0, 1, 1, nullptr, 0},
	{ERowType::TOGGLE, "Triple Fly", &CConfig::m_ClZzTripleFly, 0, 1, 1, nullptr, 0},
	{ERowType::TOGGLE, "Pseudo Fly", &CConfig::m_ClZzPseudoFlyEnabled, 0, 1, 1, nullptr, 0},
	{ERowType::TOGGLE, "Hook Fly", &CConfig::m_ClZzHookFly, 0, 1, 1, nullptr, 0},
	{ERowType::TOGGLE, "Balance bot", &CConfig::m_ClZzBalanceBot, 0, 1, 1, nullptr, 0},
	{ERowType::TOGGLE, "Edge Block", nullptr, 0, 1, 1, nullptr, 0, false, &g_MioBots.m_EdgeBlock},
#ifndef CONF_MIO_FREE
    {ERowType::TOGGLE,"FreezeEdge",&CConfig::m_ClMioFreezeEdge,0,1,1,nullptr,0},
#endif
    {ERowType::TOGGLE,"GhostMove",&CConfig::m_ClMioGhostMove,0,1,1,nullptr,0},
    {ERowType::TOGGLE, "Velocity", &CConfig::m_ClMioVelocity, 0, 1, 1, nullptr, 0},
    {ERowType::TOGGLE, "Sprint", &CConfig::m_ClMioSprint, 0, 1, 1, nullptr, 0},
    {ERowType::TOGGLE, "NoJumpDelay", &CConfig::m_ClMioNoJumpDelay, 0, 1, 1, nullptr, 0},
    {ERowType::TOGGLE,"Fast Fall",&CConfig::m_ClMioFastFall,0,1,1,nullptr,0},
    {ERowType::TOGGLE,"Step",&CConfig::m_ClMioStep,0,1,1,nullptr,0},
    {ERowType::TOGGLE, "FastStop", &CConfig::m_ClMioFastStop, 0, 1, 1, nullptr, 0},
};

static SRow s_aUnfreezeSubs[] = {
    {ERowType::TOGGLE, "Takeover", &CConfig::m_ClUnfreezeTakeover, 0, 1, 1, nullptr, 0},
    {ERowType::TOGGLE, "Teammates", &CConfig::m_ClUnfreezeTeammates, 0, 1, 1, nullptr, 0},
    {ERowType::SLIDER, "Lookahead", &CConfig::m_ClUnfreezeLookahead, 10, 60, 1, nullptr, 0},
    {ERowType::SLIDER, "Budget ms", &CConfig::m_ClUnfreezeBudget, 1, 30, 1, nullptr, 0},
};

static SRow s_aTasSubs[] = {
    {ERowType::TOGGLE, "W hammer support", &CConfig::m_ClTasHammerFly, 0, 1, 1, nullptr, 0},
    {ERowType::TOGGLE, "Manager dummies", &CConfig::m_ClTasManagedDummies, 0, 1, 1, nullptr, 0},
    {ERowType::SLIDER, "Speed %", &CConfig::m_ClTasSpeed, 1, 400, 5, nullptr, 0},
    {ERowType::SLIDER, "Rewind speed %", &CConfig::m_ClTasRewindSpeed, 10, 1000, 10, nullptr, 0},
    {ERowType::SLIDER, "Preview ticks", &CConfig::m_ClTasPreviewTicks, 5, 250, 5, nullptr, 0},
    {ERowType::TOGGLE, "Show path", &CConfig::m_ClTasShowPath, 0, 1, 1, nullptr, 0},
    {ERowType::TOGGLE, "Projectiles", &CConfig::m_ClTasShowProjectiles, 0, 1, 1, nullptr, 0},
    {ERowType::TOGGLE, "Solo TAS", &CConfig::m_ClTasSolo, 0, 1, 1, nullptr, 0},
    {ERowType::TOGGLE, "Start paused", &CConfig::m_ClTasStartPaused, 0, 1, 1, nullptr, 0},
    {ERowType::TOGGLE, "Auto pause", &CConfig::m_ClTasAutoPause, 0, 1, 1, nullptr, 0},
};

static SRow s_aFentSubs[] = {
	{ERowType::SLIDER, "Beam width", &CConfig::m_ClFentBeam, 4, 1000, 10, nullptr, 0},
	{ERowType::SLIDER, "Branching", &CConfig::m_ClFentBranch, 8, 200, 4, nullptr, 0},
	{ERowType::SLIDER, "Threads", &CConfig::m_ClFentThreads, 0, 16, 1, nullptr, 0},
	{ERowType::SLIDER, "Max time (s)", &CConfig::m_ClFentMaxTime, 5, 900, 5, nullptr, 0},
	{ERowType::SLIDER, "Freeze cost", &CConfig::m_ClFentFreezeCost, 0, 500, 5, nullptr, 0},
	{ERowType::TOGGLE, "Use weapons", &CConfig::m_ClFentWeapons, 0, 1, 1, nullptr, 0},
};

static const char *const s_apJungleAccents[] = {"Jungle", "Lagoon", "Moss", "Orchid", "Mango", "Hibiscus", "Lotus", "Rainbow"};

static SRow s_aJungleSubs[] = {
    {ERowType::MODE, "Accent", &CConfig::m_ClClickGuiAccent, 0, 7, 1, s_apJungleAccents, 8},
    {ERowType::SLIDER, "Opacity", &CConfig::m_ClClickGuiOpacity, 40, 100, 5, nullptr, 0},
    {ERowType::TOGGLE, "Particles", &CConfig::m_ClClickGuiParticles, 0, 1, 1, nullptr, 0},
    {ERowType::TOGGLE, "Theme weapons", &CConfig::m_ClThemeWeapons, 0, 1, 1, nullptr, 0},
};

static SRow s_aBotRows[] = {
    {ERowType::TOGGLE, "TAS Engine", &CConfig::m_ClTasPreview, 0, 1, 1, nullptr, 0},
    {ERowType::TOGGLE, "TAS Show Path", &CConfig::m_ClTasShowPath, 0, 1, 1, nullptr, 0},
    {ERowType::TOGGLE, "TAS Projectiles", &CConfig::m_ClTasShowProjectiles, 0, 1, 1, nullptr, 0},
    {ERowType::TOGGLE, "TAS HUD", &CConfig::m_ClTasHud, 0, 1, 1, nullptr, 0},
    {ERowType::TOGGLE, "FentBot Planner", &CConfig::m_ClFentDraw, 0, 1, 1, nullptr, 0},
    {ERowType::TOGGLE, "FentBot Weapons", &CConfig::m_ClFentWeapons, 0, 1, 1, nullptr, 0},
    {ERowType::TOGGLE, "Jungle Theme", &CConfig::m_ClJungleTheme, 0, 1, 1, nullptr, 0},
    {ERowType::TOGGLE, "Theme Weapons", &CConfig::m_ClThemeWeapons, 0, 1, 1, nullptr, 0},
};

const char* GetToggleConfigName(int CConfig::* pValue) {
    if(pValue==&CConfig::m_ClMioFreezeEdge) return "cl_mio_freeze_edge";
    if(pValue==&CConfig::m_ClMioDodgeBot) return "cl_mio_dodge_bot";
    if(pValue == &CConfig::m_ClMioNoHitDelay) return "cl_mio_no_hit_delay";
    if(pValue == &CConfig::m_ClMioAura) return "cl_mio_aura";
    if(pValue == &CConfig::m_ClMioAutoClicker) return "cl_mio_auto_clicker";
    if(pValue == &CConfig::m_ClMioFastStop) return "cl_mio_fast_stop";
    if(pValue == &CConfig::m_ClMioGhostMove) return "cl_mio_ghost_move";
    if(pValue == &CConfig::m_ClMioSkinFlicker) return "cl_mio_skin_flicker";
    if(pValue == &CConfig::m_ClMioMiddleClick) return "cl_mio_middle_click";
    if(pValue == &CConfig::m_ClMioMultiTask) return "cl_mio_multi_task";
    if(pValue == &CConfig::m_ClMioKillEffects) return "cl_mio_kill_effects";
    if(pValue == &CConfig::m_ClMioUnfocusedFps) return "cl_mio_unfocused_fps";
    if(pValue==&CConfig::m_ClMioNameProtect) return "cl_mio_name_protect";
    if(pValue==&CConfig::m_ClMioNoRotate) return "cl_mio_no_rotate";
    if(pValue==&CConfig::m_ClMioNoNarrator) return "cl_mio_no_narrator";
    if(pValue == &CConfig::m_ClMioModDetector) return "cl_mio_mod_detector";
    if(pValue == &CConfig::m_ClMioAntiSpam) return "cl_mio_anti_spam";
    if(pValue == &CConfig::m_ClMioFastFall) return "cl_mio_fast_fall";
    if(pValue == &CConfig::m_ClMioStep) return "cl_mio_step";
    if(pValue == &CConfig::m_ClMioTimer) return "cl_mio_timer";
    if(pValue == &CConfig::m_ClMioVelocity) return "cl_mio_velocity";
    if(pValue == &CConfig::m_ClMioSprint) return "cl_mio_sprint";
    if(pValue == &CConfig::m_ClMioNoJumpDelay) return "cl_mio_no_jump_delay";
    if(pValue == &CConfig::m_ClMioIllegalDisconnect) return "cl_mio_illegal_disconnect";
    if(pValue == &CConfig::m_ClMioJetFly) return "cl_mio_jet_fly";
    if(pValue == &CConfig::m_ClMioProxyEnabled) return "cl_mio_proxy_enabled";
    if(pValue == &CConfig::m_ClMioHookRide) return "cl_mio_hook_ride";
    if(pValue == &CConfig::m_ClMioBubbleChatSpoof) return "cl_mio_bubble_chat_spoof";
    if(pValue == &CConfig::m_ClMioRender) return "cl_mio_render";
    if(pValue == &CConfig::m_ClMioFastPractice)
	    return "cl_mio_fast_practice";
    if(pValue == &CConfig::m_ClMioAllDummyCopy)
	    return "cl_mio_all_dummy_copy";
    if(pValue == &CConfig::m_ClMioChainFly)
	    return "cl_mio_chain_fly";
    if(pValue == &CConfig::m_ClMioSky)
	    return "cl_mio_sky";
    if(pValue == &CConfig::m_ClMioLogoutSpots)
	    return "cl_mio_logout_spots";
    if(pValue == &CConfig::m_ClMioBetterNameplates)
	    return "cl_mio_better_nameplates";
    if(pValue == &CConfig::m_ClZzSpoofIdentity)
	    return "cl_zz_spoof_identity";
    if(pValue == &CConfig::m_ClMioFakePing)
	    return "cl_mio_fake_ping";
    if(pValue == &CConfig::m_ClMioCheatDetector)
	    return "cl_mio_cheat_detector";
    if(pValue == &CConfig::m_ClMioJumpCircles) return "cl_mio_jump_circles";
    if(pValue == &CConfig::m_ClMioPortalRefraction) return "cl_mio_portal_refraction";
    if(pValue == &CConfig::m_ClMioPortalChromatic) return "cl_mio_portal_chromatic";
    if(pValue == &CConfig::m_ClMioParticles) return "cl_mio_particles";
    if(pValue == &CConfig::m_ClMioParticleCount) return "cl_mio_particle_count";
    if(pValue == &CConfig::m_ClMioParticleShape) return "cl_mio_particle_shape";
    if(pValue == &CConfig::m_ClMioCosmetic) return "cl_mio_cosmetic";
    if(pValue == &CConfig::m_ClMioCosmeticSelf) return "cl_mio_cosmetic_self";
    if(pValue == &CConfig::m_ClMioSmooth) return "cl_mio_smooth";
    if(pValue == &CConfig::m_ClMioFog) return "cl_mio_fog";
    if(pValue == &CConfig::m_ClMioFogAlpha) return "cl_mio_fog_alpha";
    if(pValue == &CConfig::m_ClMioChams) return "cl_mio_chams";
    if(pValue == &CConfig::m_ClMioChamsAlpha) return "cl_mio_chams_alpha";
    if(pValue == &CConfig::m_ClMioChamsSize) return "cl_mio_chams_size";
    if(pValue == &CConfig::m_ClMioStormTrigger) return "cl_mio_storm_trigger";
    if(pValue == &CConfig::m_ClMioTargetHit) return "cl_mio_target_hit";
    if(pValue == &CConfig::m_ClMioFreezeStorm) return "cl_mio_freeze_storm";
    if(pValue == &CConfig::m_ClMioStormStyle) return "cl_mio_storm_style";
    if(pValue == &CConfig::m_ClMioStormSize) return "cl_mio_storm_size";
    if(pValue == &CConfig::m_ClMioStormSparks) return "cl_mio_storm_sparks";
    if(pValue == &CConfig::m_ClMioStormAlpha) return "cl_mio_storm_alpha";
    if(pValue == &CConfig::m_ClMioStormShake) return "cl_mio_storm_shake";
    if(pValue == &CConfig::m_ClMioCursorBlur) return "cl_mio_cursor_blur";
    if(pValue == &CConfig::m_ClMioCursorBlurStrength) return "cl_mio_cursor_blur_strength";
    if(pValue == &CConfig::m_ClMioWorldScan) return "cl_mio_world_scan";
    if(pValue == &CConfig::m_ClMioScanOnJump) return "cl_mio_scan_on_jump";
    if(pValue == &CConfig::m_ClMioTeeGlint) return "cl_mio_tee_glint";
    if(pValue == &CConfig::m_ClMioDeathSoul) return "cl_mio_death_soul";
    if(pValue == &CConfig::m_ClMioRenderBloom) return "cl_mio_render_bloom";

    if(pValue == &CConfig::m_ClZzAimbotEnabled) return "cl_zz_aimbot_enabled";
    if(pValue == &CConfig::m_ClZzHammerAssistEnabled) return "cl_zz_hammer_assist_enabled";
    if(pValue == &CConfig::m_ClZzFngTriggerLaser) return "cl_zz_fng_trigger_laser";
    if(pValue == &CConfig::m_KxFakeAim) return "kx_fake_aim";
    if(pValue == &CConfig::m_ClZzAvoidEnabled) return "cl_zz_avoid_enabled";
    if(pValue == &CConfig::m_ClMioAutoDrag)
	    return "cl_mio_auto_drag";
    if(pValue == &CConfig::m_ClMioAutoHoldJump)
	    return "cl_mio_auto_hold_jump";
    if(pValue == &CConfig::m_ClZzLaserUnfreeze) return "cl_zz_laser_unfreeze";
    if(pValue == &CConfig::m_ClZzAutoShotgun) return "cl_zz_auto_shotgun";
    if(pValue == &CConfig::m_ClMioNoDummyDelay) return "cl_mio_no_dummy_delay";
    if(pValue == &CConfig::m_ClMioDeathText) return "cl_mio_death_text";
    if(pValue == &CConfig::m_ClMioNoRender) return "cl_mio_no_render";
    if(pValue == &CConfig::m_ClMioFakeLag) return "cl_mio_fake_lag";
    if(pValue == &CConfig::m_ClMioSwing) return "cl_mio_swing";
    if(pValue == &CConfig::m_ClMioSpammer) return "cl_mio_spammer";
    if(pValue == &CConfig::m_ClMioTrajectories) return "cl_mio_trajectories";
    if(pValue == &CConfig::m_ClZzHammerGun) return "cl_zz_hammer_gun";
    if(pValue == &CConfig::m_ClZzPseudoFlyEnabled)
	    return "cl_zz_pseudo_fly_enabled";
    if(pValue == &CConfig::m_ClZzHookFly) return "cl_zz_hook_fly";
    if(pValue == &CConfig::m_ClZzAvoidHookAssist) return "cl_zz_avoid_hook_assist";
    if(pValue == &CConfig::m_ClZzAvoidJump) return "cl_zz_avoid_jump";
    if(pValue == &CConfig::m_ClZzAntiAfk) return "cl_zz_anti_afk";
    if(pValue == &CConfig::m_ClZzAutoRespawn) return "cl_zz_auto_respawn";
    if(pValue == &CConfig::m_ClMioDiscordRpc) return "cl_mio_discord_rpc";
    if(pValue == &CConfig::m_ClZzWFlyTechnique) return "cl_zz_wfly_technique";
    if(pValue == &CConfig::m_ClZzWFlyEnabled) return "cl_zz_wfly_enabled";
    if(pValue == &CConfig::m_ClZzBalanceBot) return "cl_zz_balance_bot";
    if(pValue == &CConfig::m_ClZzCompanionEnabled) return "cl_zz_companion_enabled";
    if(pValue == &CConfig::m_ClZzAutoAled) return "cl_zz_auto_aled";
    if(pValue == &CConfig::m_KxRapidFire) return "kx_rapid_fire";
    if(pValue == &CConfig::m_ClZzChatBubbles) return "cl_zz_chat_bubbles";
    if(pValue == &CConfig::m_ClZzWeaponGlow)
	    return "zz_weapon_glow";
    if(pValue == &CConfig::m_ClZzEspEnabled) return "cl_zz_esp_enabled";
    if(pValue == &CConfig::m_ClZzTidePopper) return "cl_zz_tide_popper";
    if(pValue == &CConfig::m_ClZzHammerSlash) return "cl_zz_hammer_slash";
    if(pValue == &CConfig::m_ClZzTripleFly) return "cl_zz_triple_fly";
    if(pValue == &CConfig::m_ClZzTargetHud) return "cl_zz_target_hud";
    if(pValue == &CConfig::m_ClZzHitColorEnabled) return "cl_zz_hit_color_enabled";
    if(pValue == &CConfig::m_ClZzHitColorSelfHit) return "cl_zz_hit_color_self_hit";
    if(pValue == &CConfig::m_ClZzAutoFlyTripleFly)
	    return "cl_zz_autofly_triple_fly";
    if(pValue == &CConfig::m_ClZzAutoFlyAled)
	    return "cl_zz_autofly_aled";
    if(pValue == &CConfig::m_ClUnfreezeBot) return "cl_unfreeze_bot";
    if(pValue == &CConfig::m_ClZzForceZoom) return "cl_zz_force_zoom";
    if(pValue == &CConfig::m_ClMioAutoVote) return "cl_mio_auto_vote";
    if(pValue == &CConfig::m_ClMioAutoAnswer) return "cl_mio_auto_answer";
    if(pValue == &CConfig::m_ClMioDummyPreview) return "cl_mio_dummy_preview";
    if(pValue == &CConfig::m_ClUnfreezeTakeover) return "cl_unfreeze_takeover";
    if(pValue == &CConfig::m_ClUnfreezeTeammates) return "cl_unfreeze_teammates";
    if(pValue == &CConfig::m_ClTasPreview) return "cl_tas_preview";
    if(pValue == &CConfig::m_ClTasShowPath) return "cl_tas_show_path";
    if(pValue == &CConfig::m_ClTasShowProjectiles) return "cl_tas_show_projectiles";
    if(pValue == &CConfig::m_ClTasHud) return "cl_tas_hud";
    if(pValue == &CConfig::m_ClFentDraw) return "cl_fent_draw";
    if(pValue == &CConfig::m_ClFentWeapons) return "cl_fent_weapons";
    if(pValue == &CConfig::m_ClJungleTheme) return "cl_jungle_theme";
    if(pValue == &CConfig::m_ClThemeWeapons) return "cl_theme_weapons";
    return nullptr;
}

// Bindable toggle names for external rows; Client modules are settings only.
bool IsClientModule(const SRow &Row);
const char* GetToggleConfigName(const SRow &Row)
{
    if(IsClientModule(Row) || Row.m_pValue==&CConfig::m_ClZzWFlyEnabled || Row.m_pValue==&CConfig::m_ClMioJetFly || Row.m_pValue==&CConfig::m_ClMioHookRide) return nullptr;

    if(Row.m_pExt == &g_MioBots.m_EdgeBlock) return "cl_mio_edge_block";
    if(Row.m_pExt == &g_MioBots.m_AutoRehook)
	    return "cl_mio_auto_rehook";
    if(Row.m_pExt == &g_MioBots.m_SpawnBlock) return "cl_mio_spawn_block";
    return GetToggleConfigName(Row.m_pValue);
}

static void BuildModuleBind(char *pBuffer, int Size, const char *pConfig)
{
	if(pConfig && str_comp(pConfig, "cl_mio_auto_drag") == 0 && g_Config.m_ClMioAutoDragBindMode)
		str_copy(pBuffer, "+mio_auto_drag", Size);
	else if(pConfig && str_comp(pConfig, "cl_mio_edge_block") == 0)
		str_copy(pBuffer, "+mio_edge_block", Size);
	else if(pConfig && str_comp(pConfig, "cl_mio_spawn_block") == 0)
		str_copy(pBuffer, "+mio_spawn_block", Size);
	else
		str_format(pBuffer, Size, "toggle %s 1 0", pConfig ? pConfig : "");
}

static SRow s_aWatermarkSubs[] = {
    {ERowType::MODE, "Watermark Style", &CConfig::m_ClZzWatermarkStyle, 0, 1, 1, s_apWatermarkStyles, 2},
    {ERowType::TOGGLE, "Background", &CConfig::m_ClMioWatermarkBackground, 0, 1, 1, nullptr, 0},
    {ERowType::SLIDER, "Scale", &CConfig::m_ClZzWatermarkScale, 50, 150, 5, nullptr, 0},
    {ERowType::TOGGLE, "Rainbow RGB", &CConfig::m_ClZzWatermarkRainbow, 0, 1, 1, nullptr, 0},
    {ERowType::TOGGLE, "Liquid glass", &CConfig::m_ClZzWatermarkGlass, 0, 1, 1, nullptr, 0},
    {ERowType::TOGGLE, "Rain drops", &CConfig::m_ClZzWatermarkDroplets, 0, 1, 1, nullptr, 0},
};

static SRow s_aVisualRows[] = {
	{ERowType::MODE, "ClickGUI Style", &CConfig::m_ClZzClickGuiStyle, 0, 1, 1, s_apGuiStyles, 2},
	{ERowType::MODE, "Theme", &CConfig::m_ClZzTheme, 0, 5, 1, s_apThemes, 6},
	{ERowType::SLIDER, "Modern GUI scale", &CConfig::m_ClZzModernGuiScale, 50, 200, 5, nullptr, 0},
	{ERowType::TOGGLE, "Click GUI animations", &CConfig::m_ClZzClickGuiAnimations, 0, 1, 1, nullptr, 0},
	{ERowType::TOGGLE, "Visual effects", &CConfig::m_ClZzVisualEffects, 0, 1, 1, nullptr, 0},
	{ERowType::TOGGLE, "Liquid Glass", &CConfig::m_ClZzGlassShader, 0, 1, 1, nullptr, 0},
	{ERowType::TOGGLE, "Bloom", &CConfig::m_ClZzBloom, 0, 1, 1, nullptr, 0},
	{ERowType::TOGGLE, "Song lyrics", &CConfig::m_ClMioMusicLyrics, 0, 1, 1, nullptr, 0},
	{ERowType::SLIDER, "Panel opacity", &CConfig::m_ClZzClickGuiGlassAlpha, 10, 100, 5, nullptr, 0},
    {ERowType::TOGGLE, "Custom palette", &CConfig::m_ClMioGuiCustom, 0, 1, 1, nullptr, 0},
    {ERowType::COLOR, "Accent", &CConfig::m_ClMioGuiAccent, 0, 0, 1, nullptr, 0},
    {ERowType::COLOR, "Header", &CConfig::m_ClMioGuiHeader, 0, 0, 1, nullptr, 0},
    {ERowType::COLOR, "Panel", &CConfig::m_ClMioGuiPanel, 0, 0, 1, nullptr, 0},
    {ERowType::COLOR, "Text", &CConfig::m_ClMioGuiText, 0, 0, 1, nullptr, 0},
    {ERowType::TOGGLE, "Text enabled", &CConfig::m_ClMioTextEnabled, 0, 1, 1, nullptr, 0},
    {ERowType::TOGGLE, "Map text", &CConfig::m_ClTextEntities, 0, 1, 1, nullptr, 0},
    {ERowType::SLIDER, "Animation speed", &CConfig::m_ClZzAnimationSpeed, 25, 200, 5, nullptr, 0},

};

// One scale control follows the selected layout in rendering, search and input.
static void UpdateGuiScaleRow()
{
	const bool Modern = g_Config.m_ClZzClickGuiStyle == 1;
	s_aVisualRows[2] = {ERowType::SLIDER, Modern ? "Modern GUI scale" : "Classic GUI scale",
		Modern ? &CConfig::m_ClZzModernGuiScale : &CConfig::m_ClZzClassicGuiScale,
		50, Modern ? 200 : 120, 5, nullptr, 0};
}

static SRow s_aEspSubs[] = {
    {ERowType::TOGGLE, "Boxes", &CConfig::m_ClZzEspBoxes, 0, 1, 1, nullptr, 0},
    {ERowType::TOGGLE, "Tracers", &CConfig::m_ClZzEspTracers, 0, 1, 1, nullptr, 0},
    {ERowType::TOGGLE, "Nametags", &CConfig::m_ClZzEspNametags, 0, 1, 1, nullptr, 0},
    {ERowType::COLOR, "Color", &CConfig::m_ClZzEspColor, 0, 0, 0, nullptr, 0},
    {ERowType::TOGGLE, "Rainbow", &CConfig::m_ClZzEspRainbow, 0, 1, 1, nullptr, 0},
};

static const char *s_apClientFonts[256]{"Default"};
static int s_ConfigActionStorage = 0;
static SRow s_aAppearanceRows[] = {
    {ERowType::TOGGLE, "Rounded corners", &CConfig::m_ClMioGuiRounded, 0, 1, 1, nullptr, 0},
    {ERowType::SLIDER, "Corner radius", &CConfig::m_ClMioGuiRadius, 1, 16, 1, nullptr, 0},
    {ERowType::TOGGLE, "Borders", &CConfig::m_ClMioGuiBorders, 0, 1, 1, nullptr, 0},
    {ERowType::TOGGLE, "LinkHeaderBorders", &CConfig::m_ClMioGuiBorderLinked, 0, 1, 1, nullptr, 0},
    {ERowType::SLIDER, "BorderWidth", &CConfig::m_ClMioGuiBorderWidth, 100, 400, 5, nullptr, 0},
    {ERowType::COLOR, "ActiveText", &CConfig::m_ClMioGuiActiveText, 0, 0, 1, nullptr, 0},
    {ERowType::COLOR, "Border color", &CConfig::m_ClMioGuiBorderColor, 0, 0, 1, nullptr, 0},
    {ERowType::TOGGLE, "Aero highlights", &CConfig::m_ClMioGuiAero, 0, 1, 1, nullptr, 0},
    {ERowType::SLIDER, "Aero opacity", &CConfig::m_ClMioGuiAeroOpacity, 0, 40, 1, nullptr, 0},
    {ERowType::SLIDER, "Header opacity", &CConfig::m_ClMioGuiHeaderOpacity, 10, 100, 5, nullptr, 0},
    {ERowType::SLIDER, "Selection opacity", &CConfig::m_ClMioGuiSelectionOpacity, 0, 60, 5, nullptr, 0},
};
static const char *const s_apGuiSections[] = {"Layout", "Colors", "Effects", "Glass", "Music"};
static const char *const s_apSettingsLabel[] = {"..."};
static int s_ClientGuiStorage = 0, s_ClientGuiSection = 0;
static int s_aUiGroups[5]{};
static int *s_pFlyKeyCapture=nullptr;
static const char *ModeOptionLabel(const SRow &Row, int Value, char *pBuffer, int Size)
{
    const char *pOption = Row.m_ppOptions[std::clamp(Value, 0, Row.m_NumOptions - 1)];
    if(Row.m_pExt == &s_ClientGuiSection)
    {
        str_format(pBuffer, Size, "%s >", pOption);
        return pBuffer;
    }
    return pOption;
}
static SRow s_aClientGuiPage[48];
static SRow s_aExploitRows[] = {

    {ERowType::TOGGLE, "BubbleChatSpoof", &CConfig::m_ClMioBubbleChatSpoof, 0, 1, 1, nullptr, 0},
	{ERowType::MODE, "Spoof", &CConfig::m_ClZzSpoofIdentity, 0, 13, 1, s_apSpoofModes, 14},
    {ERowType::TOGGLE, "PingSpoof", &CConfig::m_ClMioFakePing, 0, 1, 1, nullptr, 0},
    {ERowType::TOGGLE, "Zoom Lock Bypass", &CConfig::m_ClZzForceZoom, 0, 1, 1, nullptr, 0},
    {ERowType::TOGGLE, "NoDummy delay", &CConfig::m_ClMioNoDummyDelay, 0, 1, 1, nullptr, 0},
    {ERowType::TOGGLE,"MultiTask",&CConfig::m_ClMioMultiTask,0,1,1,nullptr,0},
    {ERowType::TOGGLE,"IllegalDisconnect",&CConfig::m_ClMioIllegalDisconnect,0,1,1,nullptr,0},
    {ERowType::TOGGLE, "Timer", &CConfig::m_ClMioTimer, 0, 1, 1, nullptr, 0},
};
static_assert(std::size(s_aMiscRows) <= 32);
static_assert(std::size(s_aMovementRows) <= 32);
static_assert(std::size(s_aExploitRows) <= 32);
static SRow s_aClientRows[] = {
	{ERowType::MODE, "Fonts", &CConfig::m_ClMioFontChoice, 0, 0, 1, s_apClientFonts, 1},
#ifndef CONF_MIO_FREE
	{ERowType::TOGGLE, "Cheat detector", &CConfig::m_ClMioCheatDetector, 0, 1, 1, nullptr, 0},
#endif
#ifndef CONF_MIO_FREE
	{ERowType::TOGGLE, "Discord", &CConfig::m_ClMioDiscordRpc, 0, 1, 1, nullptr, 0},
#endif
    {ERowType::TOGGLE, "IRC", &CConfig::m_ClMioIrcEnabled, 0, 1, 1, nullptr, 0},
    {ERowType::TOGGLE, "Proxy", &CConfig::m_ClMioProxyEnabled, 0, 1, 1, nullptr, 0},
#ifndef CONF_MIO_FREE

#endif
	{ERowType::TOGGLE, "Blur", &CConfig::m_ClZzVisualBlur, 0, 1, 1, nullptr, 0},
	{ERowType::TOGGLE, "Custom HUD", &CConfig::m_ClZzCustomHud, 0, 1, 1, nullptr, 0},
	{ERowType::TOGGLE, "HUD Maker", &CConfig::m_ClZzHudEditorActive, 0, 1, 1, nullptr, 0},
    {ERowType::MODE, "UI", nullptr, 0, 0, 1, s_apSettingsLabel, 1, false, &s_ClientGuiStorage},
    {ERowType::TOGGLE, "Better Tab", &CConfig::m_ClMioBetterTab, 0, 1, 1, nullptr, 0},
	{ERowType::TOGGLE, "Better Chat", &CConfig::m_ClZzBetterChat, 0, 1, 1, nullptr, 0},
	{ERowType::TOGGLE, "Better Tips", &CConfig::m_ClZzBetterTips, 0, 1, 1, nullptr, 0},
	{ERowType::ACTION, "Copy config", nullptr, 0, 0, 1, nullptr, 0, false, &s_ConfigActionStorage},
	{ERowType::ACTION, "Paste config", nullptr, 1, 1, 1, nullptr, 0, false, &s_ConfigActionStorage},
};

bool IsClientModule(const SRow &Row)
{
    for(const auto &ClientRow : s_aClientRows)
        if((Row.m_pValue && Row.m_pValue == ClientRow.m_pValue) ||
           (Row.m_pExt && Row.m_pExt == ClientRow.m_pExt))
            return true;
    return false;
}

static SRow s_aSearchRows[1] = {};

struct SPanel
{
    const char *m_pTitle;
    SRow *m_pRows;
    int m_NumRows;
};

static SPanel s_aPanels[] = {
	{"Combat", s_aCombatRows, (int)std::size(s_aCombatRows)},
	{"Movement", s_aMovementRows, (int)std::size(s_aMovementRows)},
	{"Render", s_aRenderRows, (int)std::size(s_aRenderRows)},
	{"Bots", s_aBotRows, (int)std::size(s_aBotRows)},
	{"Misc", s_aMiscRows, (int)std::size(s_aMiscRows)},
	{"Exploits", s_aExploitRows, (int)std::size(s_aExploitRows)},
	{"Client", s_aClientRows, (int)std::size(s_aClientRows)},
	{"Search", s_aSearchRows, 0},
};

// Shared configuration references keep rendering, hit-testing and sliders in sync.
// One change watcher covers both GUI styles, console toggles and key bindings.
// State is updated while reporting is off, so enabling reports never dumps a backlog.
template<typename F> void TrackModuleChanges(bool Emit,F &&Report)
{
    static bool Initialized=false;
    static int Previous[7][32]{};
    for(int Panel=0;Panel<7;++Panel) for(int Row=0;Row<s_aPanels[Panel].m_NumRows;++Row)
    {
        const auto &Module=s_aPanels[Panel].m_pRows[Row];
        if(Module.m_Type!=ERowType::TOGGLE) continue;
        const int Enabled=!!RowVal(Module);
        if(Initialized && Emit && Previous[Panel][Row]!=Enabled) Report(Module.m_pName,Enabled!=0);
        Previous[Panel][Row]=Enabled;
    }
    Initialized=true;
}

static int s_LayoutTab=0;
static const char *const s_apLayoutTabs[]={"Combat","Movement","Render","Bots","Misc","Exploits","Client","Search"};
static int CConfig::*const s_aTabX[]={&CConfig::m_ClMioTab0X,&CConfig::m_ClMioTab1X,&CConfig::m_ClMioTab2X,&CConfig::m_ClMioTab3X,&CConfig::m_ClMioTab4X,&CConfig::m_ClMioTab5X,&CConfig::m_ClMioTab6X,&CConfig::m_ClMioTab7X};
static int CConfig::*const s_aTabY[]={&CConfig::m_ClMioTab0Y,&CConfig::m_ClMioTab1Y,&CConfig::m_ClMioTab2Y,&CConfig::m_ClMioTab3Y,&CConfig::m_ClMioTab4Y,&CConfig::m_ClMioTab5Y,&CConfig::m_ClMioTab6Y,&CConfig::m_ClMioTab7Y};
static int CConfig::*const s_aTabWidth[]={&CConfig::m_ClMioTab0Width,&CConfig::m_ClMioTab1Width,&CConfig::m_ClMioTab2Width,&CConfig::m_ClMioTab3Width,&CConfig::m_ClMioTab4Width,&CConfig::m_ClMioTab5Width,&CConfig::m_ClMioTab6Width,&CConfig::m_ClMioTab7Width};
static int CConfig::*const s_aTabHeight[]={&CConfig::m_ClMioTab0Height,&CConfig::m_ClMioTab1Height,&CConfig::m_ClMioTab2Height,&CConfig::m_ClMioTab3Height,&CConfig::m_ClMioTab4Height,&CConfig::m_ClMioTab5Height,&CConfig::m_ClMioTab6Height,&CConfig::m_ClMioTab7Height};
static float TabWidth(int) { return g_Config.m_ClMioGuiAllWidth; }
static vec2 LayoutOffset(int Panel)
{
    int Slot=Panel==1?4:Panel==4?1:Panel;
    if(Slot>3) --Slot;
    return vec2(float(g_Config.m_ClMioGuiOffsetX)+Slot*(g_Config.m_ClMioGuiAllWidth-160+g_Config.m_ClMioGuiGap-1),float(g_Config.m_ClMioGuiOffsetY));
}
static const void *s_pUiHovered=nullptr,*s_pUiLastHovered=nullptr;
static void UiSound(CGameClient *pGame,int Event)
{
    if(!g_Config.m_ClMioGuiSounds || !g_Config.m_SndEnable || g_Config.m_ClMioGuiSoundVolume<=0) return;
    if(Event==2 || Event==3) { pGame->m_Sounds.PlayMenuSound(Event==2 ? 0 : 1); return; }
    static int64_t LastHover=0;
    const auto Now=time_get();
    if(Event==0 && Now-LastHover<time_freq()/12) return;
    if(Event==0) LastHover=Now;
    if(Event==1 || Event==4)
    {
        pGame->m_Sounds.PlayGuiClick(Event==4, g_Config.m_ClMioGuiSoundVolume/100.f);
        return;
    }
    pGame->m_Sounds.Play(CSounds::CHN_GUI,Event==0?SOUND_CHAT_CLIENT:Event==2?SOUND_CHAT_HIGHLIGHT:SOUND_WEAPON_SWITCH,
        g_Config.m_ClMioGuiSoundVolume/100.f*.65f);
}
static unsigned s_FillEpoch=1;
static unsigned s_SearchCtrlMask=0;
static bool s_HudCatalogDragging=false,s_HudCatalogScrolling=false;
static vec2 s_HudCatalogDragOffset=vec2(0,0);
static float SmoothSlider(const void *pKey,float Target,float Dt)
{
    struct SValue { float Amount=0; unsigned Epoch=0; };
    static std::map<const void *,SValue> Values;
    auto &Value=Values[pKey];
    if(Value.Epoch!=s_FillEpoch) { Value.Amount=0; Value.Epoch=s_FillEpoch; }
    Value.Amount+=(Target-Value.Amount)*(g_Config.m_ClZzClickGuiAnimations?1.f-std::exp(-20.f*std::max(0.f,Dt)):1.f);
    return Value.Amount;
}
static float SliderFill(int *pValue,int Min,int Max,float Dt)
{
    return SmoothSlider(pValue,Max==Min?0.f:std::clamp(float(*pValue-Min)/(Max-Min),0.f,1.f),Dt);
}
static void ToggleUiGroup(int Group)
{
    if(Group == 8) { s_AimTargetsOpen = !s_AimTargetsOpen; ++s_FillEpoch; return; }
    if(Group == 6) { s_KillTargetsOpen = !s_KillTargetsOpen; ++s_FillEpoch; return; }
    if(Group == 7) { s_KillPlayersOpen = !s_KillPlayersOpen; ++s_FillEpoch; return; }
    if(Group == 5) { s_ShaderTargetsOpen = !s_ShaderTargetsOpen; ++s_FillEpoch; return; }
    if(Group < 0 || Group >= int(std::size(s_aUiGroups))) return;
    const bool Open=!s_aUiGroups[Group];
    std::fill(std::begin(s_aUiGroups),std::end(s_aUiGroups),0);
    s_aUiGroups[Group]=Open?1:0;
    ++s_FillEpoch;
}
static bool AnchoredSetting(int *pValue)
{
    if(pValue==&g_Config.m_ClZzClassicGuiScale || pValue==&g_Config.m_ClMioGuiAllWidth || pValue==&g_Config.m_ClMioGuiAllHeight || pValue==&g_Config.m_ClMioGuiOffsetX || pValue==&g_Config.m_ClMioGuiOffsetY || pValue==&g_Config.m_ClMioGuiGap) return true;
    for(int i=0;i<8;++i)
        if(pValue==&(g_Config.*s_aTabX[i]) || pValue==&(g_Config.*s_aTabY[i]) || pValue==&(g_Config.*s_aTabWidth[i]) || pValue==&(g_Config.*s_aTabHeight[i])) return true;
    return false;
}


// Presentation order only; module IDs stay stable for settings and bindings.
constexpr int PanelDisplaySlot(int Panel)
{
    return Panel == 1 ? 4 : Panel == 4 ? 1 : Panel;
}


bool s_aCatalogExpanded[7][32]{};
float s_aCatalogExpansion[7][32]{}, s_aCatalogDetailsHeight[7][32]{}, s_aCatalogHover[7][32]{}, s_aCatalogToggle[7][32]{};

struct SHudFlyoutState {
    bool Open = false;
    bool PendingClick=false;
    vec2 ClickPos=vec2(0,0);
    int Panel = -1;
    int Row = -1;
    vec2 Pos;
    int DragSliderIndex = -1;
    float Anim = 0.0f;
    float aToggleAnim[32] = {0};
    float aSliderAnim[32] = {0};
    float aHoverAnim[32] = {0};
} s_HudFlyout;
CLineInput s_HudTextInput;
CLineInput s_SpammerTextInput(g_Config.m_ClMioSpammerText, sizeof(g_Config.m_ClMioSpammerText));
CLineInput s_ProtectNameInput(g_Config.m_ClMioNameProtectName,sizeof(g_Config.m_ClMioNameProtectName));
CLineInput s_ProtectSkinInput(g_Config.m_ClMioNameProtectSkin,sizeof(g_Config.m_ClMioNameProtectSkin));
CLineInput s_AutoAnswerTextInput(g_Config.m_ClMioAutoAnswerText, sizeof(g_Config.m_ClMioAutoAnswerText));
CLineInput s_DeathTextInput(g_Config.m_ClMioDeathMessage, sizeof(g_Config.m_ClMioDeathMessage));
CLineInput *s_pModuleTextInput = &s_SpammerTextInput;
char s_aIrcPortText[6] = "6697";
CLineInput s_IrcPortInput(s_aIrcPortText, sizeof(s_aIrcPortText));
int s_LastIrcPort = -1;
void SyncIrcPort() {
    if(s_LastIrcPort != g_Config.m_ClMioIrcPort) { char aPort[6]; str_format(aPort, sizeof(aPort), "%d", g_Config.m_ClMioIrcPort); s_IrcPortInput.Set(aPort); s_LastIrcPort = g_Config.m_ClMioIrcPort; }
    int Port = 0;
    if(s_aIrcPortText[0] && str_toint(s_aIrcPortText, &Port) && Port >= 1 && Port <= 65535) { g_Config.m_ClMioIrcPort = Port; s_LastIrcPort = Port; }
}
CLineInput s_ProxyPoolInput(g_Config.m_ClMioProxyList,sizeof(g_Config.m_ClMioProxyList));
CLineInput s_IrcServerInput(g_Config.m_ClMioIrcServer,sizeof(g_Config.m_ClMioIrcServer));
CLineInput s_IrcChannelInput(g_Config.m_ClMioIrcChannel,sizeof(g_Config.m_ClMioIrcChannel));
CLineInput s_IrcNickInput(g_Config.m_ClMioIrcNick,sizeof(g_Config.m_ClMioIrcNick));
CLineInput &ModuleTextInput(const SRow &Setting) {
    if(Setting.m_pValue==&CConfig::m_ClMioNameProtect) return Setting.m_Min==0?s_ProtectNameInput:s_ProtectSkinInput;
    if(Setting.m_pValue == &CConfig::m_ClMioAutoAnswer) return s_AutoAnswerTextInput;
    if(Setting.m_pValue==&CConfig::m_ClMioProxyEnabled) {
        if(!s_ProxyPoolInput.IsActive() && s_ProxyPoolInput.GetLength()!=size_t(str_length(g_Config.m_ClMioProxyList))) {
            const std::string Saved=g_Config.m_ClMioProxyList; s_ProxyPoolInput.Set(Saved.c_str());
        }
        return s_ProxyPoolInput;
    }
    if(Setting.m_pValue==&CConfig::m_ClMioIrcPort) return s_IrcPortInput;
    if(Setting.m_pValue==&CConfig::m_ClMioIrcEnabled) return Setting.m_Min==0?s_IrcServerInput:(Setting.m_Min==1?s_IrcChannelInput:s_IrcNickInput);
    return Setting.m_pValue == &CConfig::m_ClMioDeathText ? s_DeathTextInput : s_SpammerTextInput;
}
bool s_EditingSpammerText = false;

struct SMioButtonState {
    bool Expanded = false;
    float Anim = 0.0f;
} s_MioButton;

// ── Better Tips: tooltip state for feature descriptions ──
struct STooltipState {
    float HoverTime = 0.0f;      // How long cursor has been on current row
    int LastPanel = -1;           // Which panel was hovered
    int LastRow = -1;            // Which row was hovered
    float Anim = 0.0f;           // Fade-in animation (0→1)
    int HoverPanel = -1;
    int HoverRow = -1;
    vec2 Position=vec2(0,0);
    bool HasPosition=false;
    bool Shown = false;          // Whether tooltip is currently visible
} s_Tooltip;

const char *GetFeatureDescription(int Panel, int Row)
{
    if(Panel < 0 || Panel >= 7 || Row < 0 || Row >= s_aPanels[Panel].m_NumRows) return nullptr;
    const auto Value = s_aPanels[Panel].m_pRows[Row].m_pValue;
    if(Value == &CConfig::m_ClMioProxyEnabled) return "SOCKS5 proxies with UDP ASSOCIATE. Separate pool entries with semicolons. Reconnect to apply. Automatic retries stop after one pool pass.";
    if(Value == &CConfig::m_ClMioKillEffects) return "Separate death particles and overlapping sounds for each player.";
    if(Value == &CConfig::m_ClMioUnfocusedFps) return "Limit FPS while the game is in the background.";
    if(Value==&CConfig::m_ClMioNameProtect) return "Replace your main and dummy names and skins visually, including chat, HUD and scoreboard. Server identity stays unchanged.";
    if(Value==&CConfig::m_ClMioNoRotate) return "Smooth short visual position corrections. This does not discard server updates or bypass server collision.";
    if(Value==&CConfig::m_ClMioNoNarrator) return "Hide server chat messages. Player chat and local Mio feedback remain visible.";
    if(Value == &CConfig::m_ClMioModDetector) return "Local chat alerts for staff nickname matches. A name match does not verify moderator privileges.";
    if(Value == &CConfig::m_ClMioAntiSpam) return "Merge messages with at least 90% Unicode text similarity within 15 seconds. Keeps chat channels and private conversations separate.";
    if(Value == &CConfig::m_ClMioFastFall) return "Directly accelerate local downward physics, including Fast Practice. May assist with a downward hook; server snapshots can correct online movement.";
    if(Value == &CConfig::m_ClMioStep) return "Step the local body upwards without jumping, including Fast Practice. Hook assistance remains available; server snapshots can correct online movement.";
    if(Value == &CConfig::m_ClMioTimer) return "Classic scales prediction rate. Continuous scales local player movement with a normal input clock. Server corrections still apply.";
    if(Value == &CConfig::m_ClMioVelocity) return "Strict countersteers against impulses; Smart preserves your movement keys. Both can briefly hook a nearby opposing tile. Server physics still apply.";
    if(Value == &CConfig::m_ClMioSprint) return "Boost client-predicted ground speed, optionally adding short downward hooks. Manual hooks keep priority.";
    if(Value == &CConfig::m_ClMioNoJumpDelay) return "Rearm held jump on landing. Server jump counts and physics still apply.";
    if(Value==&CConfig::m_ClMioAura) return "Automatically aim and hammer the nearest player in reach. Choose whether to hit frozen players.";
    if(Value==&CConfig::m_ClMioAutoClicker) return "Repeat weapon clicks while holding attack or continuously. Server reload times still apply.";
    if(Value == &CConfig::m_ClMioFastStop) return "Brake when you release left or right at speed.";
    if(Value==&CConfig::m_ClMioGhostMove) return "Automatically hook the nearest reachable tile or player; choose targets, range and hook cycle.";
    if(Value==&CConfig::m_ClMioSkinFlicker) return "Cycle skins and colors on your main connection. Server appearance cooldowns apply.";
    if(Value==&CConfig::m_ClMioMiddleClick) return "Middle mouse plays the selected two-weapon combo using owned weapons and normal reload times.";
    if(Value==&CConfig::m_ClMioMultiTask) return "Move, jump, aim, fire and hook while typing. Hold LMB + RMB to alternate hammer and your ranged weapon while keeping the hook. Weapon cooldowns still apply.";
    if(Value==&CConfig::m_ClMioIllegalDisconnect) return "Disconnect your own connection once, then reset the toggle.";
    if(Value == &CConfig::m_ClMioFreezeEdge) return "Brake before predicted freeze contact, preserving manual aim, jump and hook.";
    if(Value == &CConfig::m_ClMioDodgeBot) return "Dodge visible incoming hooks, projectiles and predicted freeze contacts.";
    if(Value == &CConfig::m_ClMioNoHitDelay) return "Queue the next held hammer attack as soon as ready; server reload tuning still applies.";
    if(Value == &CConfig::m_ClMioDummyPreview) return "Live map view centered on the selected dummy; choose a corner, slot and size";
    if(Value == &CConfig::m_ClZzForceZoom) return "Keeps manual zoom available when the server locks zoom";
    if(Value == &CConfig::m_ClZzVisualBlur) return "Blur the whole background, including chat input, or only the GUI panels";
    if(s_aPanels[Panel].m_pRows[Row].m_pExt == &s_ClientGuiStorage) return "Layout, colors, effects and glass settings";
    if(Value == &CConfig::m_ClMioFakeLag) return "Hold outgoing gameplay controls for the selected interval on main and dummy connections. Snapshot acknowledgements stay responsive.";
    if(Value == &CConfig::m_ClMioFakePing) return "Adjust the reported ping using delayed ping replies";
    if(Value == &CConfig::m_ClMioBetterTab) return "Smoothly reveal and hide the scoreboard";
    if(Value == &CConfig::m_ClMioDeathText) return "Show your own message when your tee dies";
    if(Value == &CConfig::m_ClMioMusicLyrics) return "Loads synced lyrics from LRCLIB and fades words above your tee. Line-only timing is approximate; adjust Sync offset if needed.";
    if(Value == &CConfig::m_ClMioMusicPlayer) return "Animated system music player. ESC > Game: playback controls and seeking when supported by your player.";
    // Panel 0: Combat
    if(Panel == 0 && Row == 0) return "Automatically aims at the nearest enemy tee within your FOV";
    if(Panel == 0 && Row == 1) return "Assists with hammer swings by aiming at nearby enemies";
    if(Panel == 0 && Row == 2)
#ifdef CONF_MIO_FREE
        return "FNG laser mode — aims the laser at unfrozen enemies; fire manually";
#else
        return "FNG laser mode — auto-aims and fires laser at unfrozen enemies";
#endif
    if(Panel == 0 && Row == 3) return "Displays a fake aim direction to confuse other players";
    if(Panel == 0 && s_aCombatRows[Row].m_pExt == &g_MioBots.m_SpawnBlock)
	    return "Spawn Block: deliberate movement, native freeze/edge avoidance and a configurable frozen respawn timer; own dummies are never targets.";

    // Panel 1: Movement
    if(Panel == 1 && s_aMovementRows[Row].m_pValue == &CConfig::m_ClMioJetFly)
        return "Use the configured activation key (W by default); move the mouse to fly toward the free camera with jetpack recoil. Requires a server-granted jetpack; no dummy needed.";
    if(Panel == 1 && s_aMovementRows[Row].m_pValue == &CConfig::m_ClMioHookRide)
        return "Use the configured activation key (W by default); move the mouse to automatically hook nearby solid tiles toward the camera centre. No dummy needed; nohook tiles are skipped.";
    if(Panel == 1 && s_aMovementRows[Row].m_pValue == &CConfig::m_ClZzAvoidEnabled)
	    return "Smart avoidance — automatically avoids freeze, tele, and kill tiles";
    if(Panel == 1 && s_aMovementRows[Row].m_pValue == &CConfig::m_ClZzWFlyEnabled)
	    return "Water fly — advanced fly mode with Aled and Triple Fly support";
    if(Panel == 1 && s_aMovementRows[Row].m_pValue == &CConfig::m_ClZzTripleFly)
	    return "Triple fly — performs three consecutive fly moves for extra distance";
    if(Panel == 1 && s_aMovementRows[Row].m_pValue == &CConfig::m_ClZzPseudoFlyEnabled)
	    return "Pseudo fly — allows flying movement even on strict servers";
    if(Panel == 1 && s_aMovementRows[Row].m_pValue == &CConfig::m_ClZzHookFly)
	    return "Hook fly — uses hook to lift the dummy and fly together";
    if(Panel == 1 && s_aMovementRows[Row].m_pValue == &CConfig::m_ClZzBalanceBot)
	    return "Balance bot — stabilizes the local tee while standing on another tee";
	if(Panel == 1 && s_aMovementRows[Row].m_pExt == &g_MioBots.m_EdgeBlock)
	    return "Edge Block — forbids falling off an edge: when you hold a direction that would walk your tee off, the move is neutralized (jumps and hooks are not touched)";


    // Panel 2: Render
    if(Panel == 2 && s_aRenderRows[Row].m_pValue == &CConfig::m_ClZzChatBubbles) return "Shows animated chat bubbles above player tees for recent messages";
    if(Panel == 2 && s_aRenderRows[Row].m_pValue == &CConfig::m_ClZzWeaponGlow) return "Adds a glowing effect to your weapons that pulses over time";
    if(Panel == 2 && s_aRenderRows[Row].m_pValue == &CConfig::m_ClZzEspEnabled) return "ESP overlay — shows player positions through walls with boxes and tracers";
    if(Panel == 2 && s_aRenderRows[Row].m_pValue == &CConfig::m_ClZzTidePopper) return "Tide popper — auto-pops unfreeze tees near you";
    if(Panel == 2 && s_aRenderRows[Row].m_pValue == &CConfig::m_ClZzHammerSlash) return "Hammer slash — performs a hammer+slash combo attack";
    if(Panel == 2 && s_aRenderRows[Row].m_pValue == &CConfig::m_ClZzHitColorEnabled) return "Highlights hits with a custom color flash effect";
    if(Panel == 2 && s_aRenderRows[Row].m_pValue == &CConfig::m_ClZzTargetHud) return "Displays a custom target HUD showing info about your aim target";

    // Panel 3: Bots
    if(Panel == 3) {
        int CConfig::* pVal = s_aPanels[3].m_pRows[Row].m_pValue;
        if(pVal == &CConfig::m_ClTasPreview) return "TAS Engine — predicts and records inputs for Tool-Assisted Speedruns";
        if(pVal == &CConfig::m_ClTasShowPath) return "Visualizes the recorded TAS trajectory on screen";
        if(pVal == &CConfig::m_ClTasShowProjectiles) return "Visualizes projectile physics and lasers in the TAS world";
        if(pVal == &CConfig::m_ClTasHud) return "Displays TAS control status, speed and key shortcuts overlay";
        if(pVal == &CConfig::m_ClFentDraw) return "FentBot — offline TAS pathfinder that searches optimal routes to the finish";
        if(pVal == &CConfig::m_ClFentWeapons) return "Enables rocket, shotgun and laser acceleration in FentBot path planning";
        if(pVal == &CConfig::m_ClJungleTheme) return "Jungle theme — tropical vines, flowers and fireflies decoration";
        if(pVal == &CConfig::m_ClThemeWeapons) return "Decorates weapons, projectiles and lasers in botanical jungle style";
    }

    // Panel 4: Misc
    if(Panel == 4) {
        int CConfig::* pVal = s_aPanels[4].m_pRows[Row].m_pValue;
        if(pVal == &CConfig::m_ClZzAntiAfk) return "Prevents AFK kick by automatically pressing movement keys. Switch interval supports 0.001s precision (e.g. 1.452)";
        if(pVal == &CConfig::m_ClZzAutoRespawn) return "Auto Respawn — resets the tee automatically after it stays frozen for the configured seconds";
        if(pVal == &CConfig::m_ClMioAutoDrag) return "Hooks and drags a tee in your aim cone. Choose Toggle/Hold before assigning its bind. LMB also toggles the module.";
        if(pVal == &CConfig::m_ClMioAutoHoldJump) return "After knockback toward freeze, holds jump and brakes against the horizontal impulse. TAS and Autofly keep priority.";
        if(pVal == &CConfig::m_ClUnfreezeBot) return "Laser autounfreeze — shoots bouncing lasers to unfreeze yourself when frozen";
        if(pVal == &CConfig::m_ClZzCompanionEnabled) return "Companion — follows safe waypoints and rescues you; Dummy Unfreeze uses laser only after you leave freeze tiles";
        if(pVal == &CConfig::m_ClZzAutoShotgun) return "Auto shotgun — corrects your manual shots: Self ricochets back to you; Players aims at nearby players";
        if(pVal == &CConfig::m_ClZzHammerGun) return "Hammer gun — enhanced hammer with auto-aim capabilities";
        if(pVal == &CConfig::m_ClZzAutoAled) return "Automatically hits frozen teammates with hammer to unfreeze them";
        if(pVal == &CConfig::m_KxRapidFire) return "Spams fire button automatically for rapid weapon shooting";
    }

    // Panel 6: Client
    if(Panel == 6)
    {
	    int CConfig::*pVal = s_aPanels[Panel].m_pRows[Row].m_pValue;
	    if(pVal == &CConfig::m_ClMioCheatDetector)
		    return "Observe visible movement, aim and hooks. Local echo reports; heuristics are not proof.";
	    if(pVal == &CConfig::m_ClMioDiscordRpc)
		    return g_Config.m_ClMioDiscordAppId[0] ? "Discord activity: Mio Client, map, server and play time" : "Discord placeholder — Application ID is not configured";
	    if(pVal == &CConfig::m_ClZzSpoofIdentity)
		    return "Spoofs the client identity version used on reconnect";
    }

    // Panel 5: Visual
    if(Panel == 5 || Panel == 6)
    {
	    int CConfig::*pVal = s_aPanels[Panel].m_pRows[Row].m_pValue;
	    if(pVal == &CConfig::m_ClZzClickGuiStyle)
		    return "Switch between Classic (multi-panel) and Modern ClickGUI layout";
	    if(pVal == &CConfig::m_ClZzTheme)
		    return "Choose the color theme for the ClickGUI panels and accents";
	    if(pVal == &CConfig::m_ClZzClassicGuiScale)
		    return "Adjusts the scale of the Classic ClickGUI interface";
	    if(pVal == &CConfig::m_ClZzClickGuiAnimations)
		    return "Enables smooth opening and accordion folding animations";
	    if(pVal == &CConfig::m_ClZzVisualEffects)
		    return "Enables visual effects like backdrop glows and borders";
	    if(pVal == &CConfig::m_ClZzForceZoom)
		    return "Forces a specific zoom level regardless of server limits";
	    if(pVal == &CConfig::m_ClZzBetterChat)
		    return "Better Chat — preserves unsent text, timestamps and toggle reports";
	    if(pVal == &CConfig::m_ClZzBetterTips)
		    return "Better Tips — displays feature tooltips on hover";
	    if(pVal == &CConfig::m_ClZzVisualBlur)
		    return "Real blur of the world behind the ClickGUI (OpenGL backend)";
	    if(pVal == &CConfig::m_ClZzGlassShader)
		    return "Liquid glass across complete UI panels (OpenGL and Vulkan)";
	    if(pVal == &CConfig::m_ClZzBloom)
		    return "Bloom glow on bright parts of the game (OpenGL backend)";
	    if(pVal == &CConfig::m_ClZzShowActiveList)
		    return "Shows a list of currently active cheat modules";
	    if(pVal == &CConfig::m_ClZzShowWatermark)
		    return "Client watermark display — expand for Style and Rainbow options";
	    if(pVal == &CConfig::m_ClZzCustomHud)
		    return "Enables the custom on-screen HUD elements";
	    if(pVal == &CConfig::m_ClZzHudEditorActive)
		    return "Opens the interactive HUD editor to reposition widgets";
	    if(pVal == &CConfig::m_ClZzClickGuiGlassAlpha)
		    return "Panel background opacity, independent of Liquid Glass";
    }
    return nullptr;
}

static int BuildUiSection(int Section,SRow *pRows)
{
    int Count=0;
        auto Add = [&](int CConfig::*pValue) {
            for(const auto &Setting : s_aVisualRows)
                if(Setting.m_pValue == pValue) { pRows[Count++] = Setting; return; }
        };
        if(Section == 0) {
            pRows[Count++]={ERowType::TOGGLE,"Gear",&CConfig::m_ClMioGuiGear,0,1,1,nullptr,0};
            pRows[Count++]={ERowType::SLIDER,"PositionX",&CConfig::m_ClMioGuiOffsetX,-400,1200,1,nullptr,0};
            pRows[Count++]={ERowType::SLIDER,"PositionY",&CConfig::m_ClMioGuiOffsetY,-100,700,1,nullptr,0};
            pRows[Count++]={ERowType::SLIDER,"Width",&CConfig::m_ClMioGuiAllWidth,100,360,1,nullptr,0};
            pRows[Count++]={ERowType::SLIDER,"Height",&CConfig::m_ClMioGuiAllHeight,80,1200,1,nullptr,0};
            pRows[Count++]={ERowType::SLIDER,"Gap",&CConfig::m_ClMioGuiGap,2,20,1,nullptr,0};
            pRows[Count++]={ERowType::SLIDER,"TextOffsetX",&CConfig::m_ClMioGuiTextOffset,-8,8,1,nullptr,0};
            for(auto Value : {&CConfig::m_ClZzClickGuiStyle, &CConfig::m_ClZzTheme,
                s_aVisualRows[2].m_pValue, &CConfig::m_ClZzClickGuiAnimations, &CConfig::m_ClMioTextEnabled,
                &CConfig::m_ClTextEntities, &CConfig::m_ClZzAnimationSpeed}) Add(Value);
        }
        else if(Section == 1) {
            Add(&CConfig::m_ClZzClickGuiGlassAlpha);
            pRows[Count++]={ERowType::COLOR,"ConfigBg",&CConfig::m_ClMioGuiSettingsColor,0,0,1,nullptr,0};
            for(auto Value : {&CConfig::m_ClMioGuiCustom, &CConfig::m_ClMioGuiAccent, &CConfig::m_ClMioGuiHeader,
                &CConfig::m_ClMioGuiPanel, &CConfig::m_ClMioGuiText}) Add(Value);
            for(auto &Setting : s_aAppearanceRows) pRows[Count++] = Setting;
        }
        else if(Section == 2) {
            pRows[Count++]={ERowType::TOGGLE,"UISounds",&CConfig::m_ClMioGuiSounds,0,1,1,nullptr,0};
            pRows[Count++]={ERowType::SLIDER,"SoundVolume",&CConfig::m_ClMioGuiSoundVolume,0,100,1,nullptr,0};
            Add(&CConfig::m_ClZzVisualEffects); Add(&CConfig::m_ClZzBloom);
            pRows[Count++] = s_aVisFxSubs[0];
            for(auto &Setting : s_aBloomSubs) pRows[Count++] = Setting;
        }
        else if(Section == 3) {
            Add(&CConfig::m_ClZzGlassShader);
            for(auto &Setting : s_aGlassSubs) pRows[Count++] = Setting;
        }
        else { Add(&CConfig::m_ClMioMusicLyrics); for(auto &Setting : s_aLyricsSubs) pRows[Count++] = Setting; }
    return Count;
}

bool GetRawSubRows(int Panel, int Row, const SRow** ppOut, int* pCount) {
    if(Panel>=0 && Panel<7 && Row>=0 && Row<s_aPanels[Panel].m_NumRows && s_aPanels[Panel].m_pRows[Row].m_pValue==&CConfig::m_ClZzSpoofIdentity) { *ppOut=s_aSpoofSubs; *pCount=std::size(s_aSpoofSubs); return true; }
	if(Panel < 0 || Panel >= 7 || Row < 0 || Row >= s_aPanels[Panel].m_NumRows)
		return false;
	const auto Value = s_aPanels[Panel].m_pRows[Row].m_pValue;
    if(Value==&CConfig::m_ClMioAura) { *ppOut=s_aAuraSubs; *pCount=std::size(s_aAuraSubs); return true; }
    if(Value==&CConfig::m_ClMioAutoClicker) { *ppOut=s_aAutoClickerSubs; *pCount=std::size(s_aAutoClickerSubs); return true; }
    if(Value==&CConfig::m_ClMioFastFall) { *ppOut=s_aFastFallSubs; *pCount=std::size(s_aFastFallSubs); return true; }
    if(Value==&CConfig::m_ClMioStep) { *ppOut=s_aStepSubs; *pCount=std::size(s_aStepSubs); return true; }
    if(Value==&CConfig::m_ClMioGhostMove) { *ppOut=s_aGhostSubs; *pCount=std::size(s_aGhostSubs); return true; }
    if(Value==&CConfig::m_ClMioSkinFlicker) { *ppOut=s_aFlickerSubs; *pCount=std::size(s_aFlickerSubs); return true; }
    if(Value==&CConfig::m_ClMioMiddleClick) { *ppOut=s_aMiddleSubs; *pCount=std::size(s_aMiddleSubs); return true; }
    if(Value == &CConfig::m_ClMioFreezeEdge) { *ppOut=s_aFreezeEdgeSubs; *pCount=std::size(s_aFreezeEdgeSubs); return true; }
    if(Value == &CConfig::m_ClMioDodgeBot) { *ppOut=s_aDodgeSubs; *pCount=std::size(s_aDodgeSubs); return true; }
    if(Value == &CConfig::m_ClZzVisualBlur) { *ppOut = s_aBlurSubs; *pCount = std::size(s_aBlurSubs); return true; }
    if(Value == &CConfig::m_ClMioProxyEnabled) { *ppOut=s_aProxySubs; *pCount=std::size(s_aProxySubs); return true; }
    if(Value == &CConfig::m_ClMioIrcEnabled) { *ppOut=s_aIrcSubs; *pCount=std::size(s_aIrcSubs); return true; }
    if(s_aPanels[Panel].m_pRows[Row].m_pExt == &s_ClientGuiStorage) {
        int Count=0;
        for(int Group=0;Group<5;++Group)
        {
            s_aClientGuiPage[Count++]={ERowType::GROUP,s_apGuiSections[Group],nullptr,Group,1,1,nullptr,0,false,&s_aUiGroups[Group]};
            if(s_aUiGroups[Group]) Count+=BuildUiSection(Group,s_aClientGuiPage+Count);
        }
        *ppOut=s_aClientGuiPage; *pCount=Count; return true;
    }
    if(Value==&CConfig::m_ClMioJetFly) { *ppOut=s_aJetKeySubs; *pCount=std::size(s_aJetKeySubs); return true; }
    if(Value==&CConfig::m_ClMioHookRide) { *ppOut=s_aHookKeySubs; *pCount=std::size(s_aHookKeySubs); return true; }
    if(Value == &CConfig::m_ClMioAutoVote) { *ppOut = s_aAutoVoteSubs; *pCount = std::size(s_aAutoVoteSubs); return true; }
    if(Value==&CConfig::m_ClMioNameProtect) { *ppOut=s_aNameProtectSubs; *pCount=std::size(s_aNameProtectSubs); return true; }
    if(Value == &CConfig::m_ClMioAutoAnswer) { *ppOut = s_aAutoAnswerSubs; *pCount = std::size(s_aAutoAnswerSubs); return true; }
    if(Value == &CConfig::m_ClMioDummyPreview) { *ppOut = s_aDummyPreviewSubs; *pCount = std::size(s_aDummyPreviewSubs); return true; }
    if(Value == &CConfig::m_ClMioNoRender) { *ppOut = s_aNoRenderSubs; *pCount = std::size(s_aNoRenderSubs); return true; }
    if(Value == &CConfig::m_ClMioDeathSoul) { *ppOut = s_aHeavenSubs; *pCount = std::size(s_aHeavenSubs); return true; }
    if(Value == &CConfig::m_ClMioFakeLag) { *ppOut = s_aFakeLagSubs; *pCount = std::size(s_aFakeLagSubs); return true; }
    if(Value == &CConfig::m_ClMioDeathText) { *ppOut = s_aDeathTextSubs; *pCount = std::size(s_aDeathTextSubs); return true; }

	if(Value == &CConfig::m_ClMioMusicLyrics) { *ppOut = s_aLyricsSubs; *pCount = std::size(s_aLyricsSubs); return true; }
	if(Value == &CConfig::m_ClZzShowActiveList) { *ppOut = s_aActiveListSubs; *pCount = std::size(s_aActiveListSubs); return true; }

    if(s_aPanels[Panel].m_pRows[Row].m_pExt == &g_MioBots.m_EdgeBlock) { *ppOut = s_aEdgeBlockSubs; *pCount = std::size(s_aEdgeBlockSubs); return true; }
    if(Value == &CConfig::m_ClMioSwing) { *ppOut = s_aSwingSubs; *pCount = std::size(s_aSwingSubs); return true; }
    if(Value == &CConfig::m_ClMioSpammer) { *ppOut = s_aSpammerSubs; *pCount = std::size(s_aSpammerSubs); return true; }
    if(Value == &CConfig::m_ClMioKillEffects)
    {
        int Count = 0;
        for(const auto &Setting : s_aKillEffectSubs) s_aKillEffectPage[Count++] = Setting;
        s_aKillEffectPage[Count++] = {ERowType::GROUP,"Targets",nullptr,6,1,1,nullptr,0,false,&s_KillTargetsOpen};
        if(s_KillTargetsOpen)
        {
            s_aKillEffectPage[Count++] = {ERowType::TOGGLE,"Self",&CConfig::m_ClMioKillSelf,0,1,1,nullptr,0};
            s_aKillEffectPage[Count++] = {ERowType::TOGGLE,"Players",&CConfig::m_ClMioKillPlayers,0,1,1,nullptr,0};
            s_aKillEffectPage[Count++] = {ERowType::GROUP,"Players settings",nullptr,7,1,1,nullptr,0,false,&s_KillPlayersOpen};
            if(s_KillPlayersOpen)
            {
                s_aKillEffectPage[Count++] = {ERowType::SLIDER,"Range",&CConfig::m_ClMioKillRange,64,3000,16,nullptr,0};
                s_aKillEffectPage[Count++] = {ERowType::SLIDER,"Sound interval (ms)",&CConfig::m_ClMioKillCooldown,100,10000,100,nullptr,0};
            }
        }
        s_aKillEffectPage[Count++] = {ERowType::SLIDER,"Max sounds",&CConfig::m_ClMioKillMaxVoices,1,8,1,nullptr,0};
        *ppOut=s_aKillEffectPage; *pCount=Count; return true;
    }
    if(Value == &CConfig::m_ClMioUnfocusedFps) { *ppOut = s_aUnfocusedSubs; *pCount = std::size(s_aUnfocusedSubs); return true; }
    if(Value == &CConfig::m_ClMioSprint) { *ppOut=s_aSprintSubs; *pCount=std::size(s_aSprintSubs); return true; }
    if(Value == &CConfig::m_ClMioTimer) { *ppOut = s_aTimerSubs; *pCount = std::size(s_aTimerSubs); return true; }
    if(Value == &CConfig::m_ClZzAutoShotgun) { *ppOut=s_aShotgunSubs; *pCount=std::size(s_aShotgunSubs); return true; }
    if(Value == &CConfig::m_ClMioVelocity) { *ppOut = s_aVelocitySubs; *pCount = std::size(s_aVelocitySubs); return true; }
    if(Value == &CConfig::m_ClMioTrajectories) { *ppOut = s_aTrajectorySubs; *pCount = std::size(s_aTrajectorySubs); return true; }
	if(Value == &CConfig::m_ClMioAutoDrag)
	{
		*ppOut = s_aAutoDragSubs;
		*pCount = std::size(s_aAutoDragSubs);
		return true;
	}
	if(Value == &CConfig::m_ClMioAutoHoldJump)
	{
		*ppOut = s_aHoldJumpSubs;
		*pCount = std::size(s_aHoldJumpSubs);
		return true;
	}
	if(Value == &CConfig::m_ClMioFakePing)
	{
		*ppOut = s_aFakePingSubs;
		*pCount = std::size(s_aFakePingSubs);
		return true;
	}
    if(Panel == 0 && Row == 0) {
        static SRow Rows[24]; int Count=0;
        for(const auto &Setting : s_aAimbotSubs) Rows[Count++]=Setting;
        if(s_AimTargetsOpen) {
            Rows[Count++]={ERowType::TOGGLE,"Hook",&CConfig::m_ClMioAimHook,0,1,1,nullptr,0};
            Rows[Count++]={ERowType::TOGGLE,"Hammer",&CConfig::m_ClMioAimHammer,0,1,1,nullptr,0};
            Rows[Count++]={ERowType::TOGGLE,"Pistol",&CConfig::m_ClMioAimGun,0,1,1,nullptr,0};
            Rows[Count++]={ERowType::TOGGLE,"Shotgun",&CConfig::m_ClMioAimShotgun,0,1,1,nullptr,0};
            Rows[Count++]={ERowType::TOGGLE,"Grenade",&CConfig::m_ClMioAimGrenade,0,1,1,nullptr,0};
            Rows[Count++]={ERowType::TOGGLE,"Laser",&CConfig::m_ClMioAimLaser,0,1,1,nullptr,0};
            Rows[Count++]={ERowType::TOGGLE,"Ninja",&CConfig::m_ClMioAimNinja,0,1,1,nullptr,0};
        }
        *ppOut=Rows; *pCount=Count; return true;
    }
    if(Panel == 0 && Row == 2) { *ppOut = s_aFngSubs; *pCount = std::size(s_aFngSubs); return true; }
    if(Panel == 0 && Row == 3) { *ppOut = s_aFakeAimSubs; *pCount = std::size(s_aFakeAimSubs); return true; }
    if(Panel == 0 && s_aCombatRows[Row].m_pExt == &g_MioBots.m_AutoRehook) { *ppOut = s_aRehookSubs; *pCount = std::size(s_aRehookSubs); return true; }
    if(Panel == 0 && s_aCombatRows[Row].m_pExt == &g_MioBots.m_SpawnBlock) { *ppOut = s_aSpawnBlockSubs; *pCount = std::size(s_aSpawnBlockSubs); return true; }
    if(Panel == 1 && s_aMovementRows[Row].m_pValue == &CConfig::m_ClZzAvoidEnabled)
    {
	    *ppOut = s_aAvoidSubs;
	    *pCount = std::size(s_aAvoidSubs);
	    return true;
    }
    if(Panel == 1 && s_aMovementRows[Row].m_pValue == &CConfig::m_ClZzWFlyEnabled)
    {
	    *ppOut = s_aWFlySubs;
	    *pCount = std::size(s_aWFlySubs);
	    return true;
    }
    if(Panel == 1 && s_aMovementRows[Row].m_pValue == &CConfig::m_ClZzPseudoFlyEnabled)
    {
	    *ppOut = s_aFlySubs;
	    *pCount = std::size(s_aFlySubs);
	    return true;
    }
    if(Panel == 2 && s_aRenderRows[Row].m_pValue == &CConfig::m_ClZzChatBubbles) { *ppOut = s_aBubbleSubs; *pCount = std::size(s_aBubbleSubs); return true; }
    if(Panel == 2 && s_aRenderRows[Row].m_pValue == &CConfig::m_ClZzWeaponGlow) { *ppOut = s_aGlowSubs; *pCount = std::size(s_aGlowSubs); return true; }
    if(Panel == 2 && s_aRenderRows[Row].m_pValue == &CConfig::m_ClZzEspEnabled) { *ppOut = s_aEspSubs; *pCount = std::size(s_aEspSubs); return true; }
    if(Panel == 2 && s_aRenderRows[Row].m_pValue == &CConfig::m_ClZzTidePopper) { *ppOut = s_aTideSubs; *pCount = std::size(s_aTideSubs); return true; }
    if(Panel == 2 && s_aRenderRows[Row].m_pValue == &CConfig::m_ClZzTargetHud) { *ppOut = s_aTargetHudSubs; *pCount = std::size(s_aTargetHudSubs); return true; }
    if(Panel == 2) {
        const auto pVal = s_aRenderRows[Row].m_pValue;
	if(pVal == &CConfig::m_ClMioSky)
	{
		*ppOut = s_aSkySubs;
		*pCount = std::size(s_aSkySubs);
		return true;
	}
	if(pVal == &CConfig::m_ClMioLogoutSpots)
	{
		*ppOut = s_aLogoutSubs;
		*pCount = std::size(s_aLogoutSubs);
		return true;
	}
	if(pVal == &CConfig::m_ClMioBetterNameplates)
	{
		*ppOut = s_aNameplateSubs;
		*pCount = std::size(s_aNameplateSubs);
		return true;
	}
	if(pVal == &CConfig::m_ClMioFakePing)
	{
		*ppOut = s_aFakePingSubs;
		*pCount = std::size(s_aFakePingSubs);
		return true;
	}
	if(pVal == &CConfig::m_ClMioJumpCircles)
	{
		*ppOut = s_aMioJumpCirclesSubs;
		*pCount = std::size(s_aMioJumpCirclesSubs);
		return true;
	}
	if(pVal == &CConfig::m_ClMioParticles)
	{
		*ppOut = s_aMioParticlesSubs;
		*pCount = std::size(s_aMioParticlesSubs);
		return true;
	}
	if(pVal == &CConfig::m_ClMioCosmetic)
	{
		*ppOut = s_aMioCosmeticSubs;
		*pCount = std::size(s_aMioCosmeticSubs);
		return true;
	}
	if(pVal == &CConfig::m_ClMioFog)
	{
		*ppOut = s_aMioFogSubs;
		*pCount = std::size(s_aMioFogSubs);
		return true;
	}
	if(pVal == &CConfig::m_ClMioChams)
	{
		*ppOut = s_aMioChamsSubs;
		*pCount = std::size(s_aMioChamsSubs);
		return true;
	}
	if(pVal == &CConfig::m_ClMioTargetHit)
	{
		*ppOut = s_aMioTargetHitSubs;
		*pCount = std::size(s_aMioTargetHitSubs);
		return true;
	}
	if(pVal == &CConfig::m_ClMioFreezeStorm) { *ppOut = s_aMioFreezeStormSubs; *pCount = std::size(s_aMioFreezeStormSubs); return true; }
        if(pVal == &CConfig::m_ClMioCursorBlur) { *ppOut = s_aMioCursorBlurSubs; *pCount = std::size(s_aMioCursorBlurSubs); return true; }
        if(pVal == &CConfig::m_ClMioWorldScan) { *ppOut = s_aMioWorldScanSubs; *pCount = std::size(s_aMioWorldScanSubs); return true; }
        if(pVal == &CConfig::m_ClMioTeeGlint) {
            int Count=0;
            for(const auto &Setting : s_aMioTeeGlintSubs) {
                s_aShaderPage[Count++]=Setting;
                if(Setting.m_Type==ERowType::GROUP && s_ShaderTargetsOpen)
                    for(const auto &Target : s_aShaderTargetSubs) s_aShaderPage[Count++]=Target;
            }
            *ppOut=s_aShaderPage; *pCount=Count; return true;
        }
    }
    if(Panel == 3) {
        int CConfig::* pVal = s_aPanels[3].m_pRows[Row].m_pValue;
        if(pVal == &CConfig::m_ClTasPreview) { *ppOut = s_aTasSubs; *pCount = std::size(s_aTasSubs); return true; }
        if(pVal == &CConfig::m_ClFentDraw) { *ppOut = s_aFentSubs; *pCount = std::size(s_aFentSubs); return true; }
        if(pVal == &CConfig::m_ClJungleTheme) { *ppOut = s_aJungleSubs; *pCount = std::size(s_aJungleSubs); return true; }
    }
    if(Panel == 4) {
        int CConfig::* pVal = s_aPanels[4].m_pRows[Row].m_pValue;
        if(pVal == &CConfig::m_ClZzHammerGun) { *ppOut = s_aHammerGunSubs; *pCount = std::size(s_aHammerGunSubs); return true; }
        if(pVal == &CConfig::m_ClZzCompanionEnabled) { *ppOut = s_aCompanionSubs; *pCount = std::size(s_aCompanionSubs); return true; }
        if(pVal == &CConfig::m_ClZzAntiAfk) { *ppOut = s_aAntiAfkSubs; *pCount = std::size(s_aAntiAfkSubs); return true; }
        if(pVal == &CConfig::m_ClZzAutoRespawn) { *ppOut = s_aAutoRespawnSubs; *pCount = std::size(s_aAutoRespawnSubs); return true; }
        if(pVal == &CConfig::m_ClUnfreezeBot) { *ppOut = s_aUnfreezeSubs; *pCount = std::size(s_aUnfreezeSubs); return true; }
    }
    if(Panel == 5 || Panel == 6)
    {
	    int CConfig::*pVal = s_aPanels[Panel].m_pRows[Row].m_pValue;
	    if(pVal == &CConfig::m_ClZzClickGuiAnimations)
	    {
		    *ppOut = s_aGuiAnimSubs;
		    *pCount = std::size(s_aGuiAnimSubs);
		    return true;
	    }
	    if(pVal == &CConfig::m_ClZzVisualEffects)
	    {
		    *ppOut = s_aVisFxSubs;
		    *pCount = std::size(s_aVisFxSubs);
		    return true;
	    }
	    if(pVal == &CConfig::m_ClZzBetterChat)
	    {
		    *ppOut = s_aBetterChatSubs;
		    *pCount = std::size(s_aBetterChatSubs);
		    return true;
	    }
	    if(pVal == &CConfig::m_ClZzBetterTips)
	    {
		    *ppOut = s_aBetterTipsSubs;
		    *pCount = std::size(s_aBetterTipsSubs);
		    return true;
	    }
	    if(pVal == &CConfig::m_ClZzVisualBlur)
	    {
		    *ppOut = s_aBlurSubs;
		    *pCount = std::size(s_aBlurSubs);
		    return true;
	    }
	    if(pVal == &CConfig::m_ClZzGlassShader)
	    {
		    *ppOut = s_aGlassSubs;
		    *pCount = std::size(s_aGlassSubs);
		    return true;
	    }
	    if(pVal == &CConfig::m_ClZzBloom)
	    {
		    *ppOut = s_aBloomSubs;
		    *pCount = std::size(s_aBloomSubs);
		    return true;
	    }
	    if(pVal == &CConfig::m_ClZzShowWatermark)
	    {
		    *ppOut = s_aWatermarkSubs;
		    *pCount = std::size(s_aWatermarkSubs);
		    return true;
	    }
    }
    return false;
}

bool GetSubRows(int Panel, int Row, const SRow **ppOut, int *pCount)
{
    if(!GetRawSubRows(Panel, Row, ppOut, pCount)) return false;
    // Groups manage their own child placement; keep their structure intact.
    for(int i=0; i<*pCount; ++i) if((*ppOut)[i].m_Type==ERowType::GROUP) return true;
    static SRow Rows[128];
    if(*pCount > 128) return true;
    std::copy_n(*ppOut, *pCount, Rows);
    std::stable_sort(Rows, Rows+*pCount, [](const SRow &A,const SRow &B) {
        return (A.m_Type==ERowType::MODE) > (B.m_Type==ERowType::MODE);
    });
    *ppOut=Rows; return true;
}


int GetModuleSettings(int Panel, int Row, SRow aOutSettings[32])
{
	int Count = 0;
	const SRow *pSubs = nullptr;
	int SubCount = 0;
	if(GetSubRows(Panel, Row, &pSubs, &SubCount))
	{
		for(int i = 0; i < SubCount && Count < 32; ++i)
			aOutSettings[Count++] = pSubs[i];
	}

	if(s_aPanels[Panel].m_pRows[Row].m_pValue == &CConfig::m_ClZzWeaponGlow)
	{
		aOutSettings[Count++] = {ERowType::TOGGLE, "Enchantment", &CConfig::m_ClMioWeaponEnchantment, 0, 1, 1, nullptr, 0};
		aOutSettings[Count++] = {ERowType::TOGGLE, "Rainbow", &CConfig::m_ClZzWeaponGlowRainbow, 0, 1, 1, nullptr, 0};
		aOutSettings[Count++] = {ERowType::COLOR, "Color", &CConfig::m_ClZzWeaponGlowColor, 0, 0, 0, nullptr, 0};
		aOutSettings[Count++] = {ERowType::SLIDER, "Opacity", &CConfig::m_ClZzWeaponGlowAlpha, 0, 100, 5, nullptr, 0};
		aOutSettings[Count++] = {ERowType::TOGGLE, "Pulse", &CConfig::m_ClZzWeaponGlowSweep, 0, 1, 1, nullptr, 0};
	}
	if(s_aPanels[Panel].m_pRows[Row].m_pValue == &CConfig::m_ClZzHitColorEnabled)
	{
		aOutSettings[Count++] = {ERowType::TOGGLE, "Only my hits", &CConfig::m_ClMioHitOwnHits, 0, 1, 1, nullptr, 0};
		aOutSettings[Count++] = {ERowType::COLOR, "Color", &CConfig::m_ClZzHitColorColor, 0, 0, 0, nullptr, 0};
        aOutSettings[Count++] = {ERowType::MODE, "Particle shape", &CConfig::m_ClMioHitParticleShape, 0, 4, 1, s_apMioShapes, 5};
        aOutSettings[Count++] = {ERowType::SLIDER, "Particle size", &CConfig::m_ClMioHitParticleSize, 1, 24, 1, nullptr, 0};
        aOutSettings[Count++] = {ERowType::SLIDER, "Particle count", &CConfig::m_ClMioHitParticleCount, 1, 24, 1, nullptr, 0};
        aOutSettings[Count++] = {ERowType::SLIDER, "Burst speed", &CConfig::m_ClMioHitParticleSpeed, 0, 300, 10, nullptr, 0};
        aOutSettings[Count++] = {ERowType::SLIDER, "Falling speed", &CConfig::m_ClMioHitParticleGravity, -200, 400, 10, nullptr, 0};
        aOutSettings[Count++] = {ERowType::SLIDER, "Particle opacity", &CConfig::m_ClMioHitParticleOpacity, 0, 100, 5, nullptr, 0};
        aOutSettings[Count++] = {ERowType::TOGGLE, "Rainbow", &CConfig::m_ClMioHitParticleRainbow, 0, 1, 1, nullptr, 0};
		aOutSettings[Count++] = {ERowType::SLIDER, "Intensity", &CConfig::m_ClZzHitColorIntensity, 0, 200, 5, nullptr, 0};
		aOutSettings[Count++] = {ERowType::SLIDER, "Duration", &CConfig::m_ClZzHitColorDuration, 200, 2000, 50, nullptr, 0};
		aOutSettings[Count++] = {ERowType::TOGGLE, "Self Hit", &CConfig::m_ClZzHitColorSelfHit, 0, 1, 1, nullptr, 0};
	}
	return Count;
}


struct SSharedSetting
{
    const SConfigVariable *m_pVariable = nullptr;
    int *m_pExternal = nullptr;
    int m_Min = 0, m_Max = 1;
};
static std::string s_ConfigStatus;
static int64_t s_ConfigStatusUntil = 0;
static int s_ConfigLastAction = -1;

static const char *ConfigActionLabel(const SRow &Row)
{
    return s_ConfigLastAction == Row.m_Min && time_get() < s_ConfigStatusUntil ? s_ConfigStatus.c_str() : Row.m_pName;
}

static void RunConfigAction(CGameClient *pClient, int Action)
{
    std::set<const void *> Pointers;
    std::map<const void *, std::pair<int, int>> RowBounds;
    for(int Panel = 0; Panel < 7; ++Panel)
        for(int Row = 0; Row < s_aPanels[Panel].m_NumRows; ++Row)
        {
            const auto Add = [&](const SRow &Setting) {
                if(Setting.m_Type != ERowType::ACTION && Setting.m_pValue)
                {
                    const void *pAddress = &(g_Config.*Setting.m_pValue);
                    Pointers.insert(pAddress);
                    if(Setting.m_Type == ERowType::TOGGLE || Setting.m_Type == ERowType::SLIDER || Setting.m_Type == ERowType::MODE)
                        RowBounds[pAddress] = {Setting.m_Min, Setting.m_Max};
                }
            };
            Add(s_aPanels[Panel].m_pRows[Row]);
            SRow Settings[32];
            const int Count = GetModuleSettings(Panel, Row, Settings);
            for(int Sub = 0; Sub < Count; ++Sub) Add(Settings[Sub]);
        }
    for(int Section=0;Section<5;++Section)
    {
        SRow Rows[32]; const int Count=BuildUiSection(Section,Rows);
        for(int i=0;i<Count;++i) if(Rows[i].m_pValue)
        {
            Pointers.insert(&(g_Config.*Rows[i].m_pValue));
            if(Rows[i].m_Type==ERowType::SLIDER) RowBounds[&(g_Config.*Rows[i].m_pValue)]={Rows[i].m_Min,Rows[i].m_Max};
        }
    }
    for(const auto &Setting : s_aVisualRows) if(Setting.m_pValue) Pointers.insert(&(g_Config.*Setting.m_pValue));
    std::map<std::string, SSharedSetting> Settings;
    struct SContext { std::set<const void *> *m_pPointers; decltype(RowBounds) *m_pBounds; decltype(Settings) *m_pSettings; } Context{&Pointers, &RowBounds, &Settings};
    pClient->ConfigManager()->PossibleConfigVariables("", CFGFLAG_CLIENT, [](const SConfigVariable *pVar, void *pData) {
        auto &C = *static_cast<SContext *>(pData);
        const std::string Key = pVar->m_pScriptName;
        if(pVar->m_ReadOnly || Key == "cl_zz_click_gui" || Key == "cl_zz_hud_editor_active" || Key == "cl_mio_illegal_disconnect") return;
        bool Include = false;
        int Min = 0, Max = 1;
        if(pVar->m_Type == SConfigVariable::VAR_INT)
        {
            const auto *p = static_cast<const SIntConfigVariable *>(pVar);
            Include = C.m_pPointers->count(p->m_pVariable) || Key.rfind("cl_zz_", 0) == 0 || Key.rfind("cl_mio_", 0) == 0;
            Min = p->m_Min == p->m_Max ? INT32_MIN : p->m_Min;
            Max = p->m_Min == p->m_Max || !p->m_Max ? INT32_MAX : p->m_Max;
            const auto Bounds = C.m_pBounds->find(p->m_pVariable);
            if(Bounds != C.m_pBounds->end()) { Min = std::min(Min, Bounds->second.first); Max = std::max(Max, Bounds->second.second); }
        }
        else if(pVar->m_Type == SConfigVariable::VAR_COLOR)
            Include = C.m_pPointers->count(static_cast<const SColorConfigVariable *>(pVar)->m_pVariable) || Key.rfind("cl_mio_", 0) == 0;
        else
            Include = Key == "cl_zz_hud_layout" || Key == "cl_mio_spammer_text" || Key == "cl_mio_death_message" || Key == "tc_custom_font";
        if(Include) C.m_pSettings->emplace(Key, SSharedSetting{pVar, nullptr, Min, Max});
    }, &Context);
    Settings.emplace("ext_edge_block", SSharedSetting{nullptr, &g_MioBots.m_EdgeBlock, 0, 1});
#ifndef CONF_MIO_FREE
    Settings.emplace("ext_spawn_block", SSharedSetting{nullptr, &g_MioBots.m_SpawnBlock, 0, 1});
#endif
    Settings.emplace("ext_auto_rehook", SSharedSetting{nullptr, &g_MioBots.m_AutoRehook, 0, 1});
#ifndef CONF_MIO_FREE
    Settings.emplace("ext_spawn_block_range", SSharedSetting{nullptr, &g_MioBots.m_SpawnBlockRange, 32, 1200});
    Settings.emplace("ext_spawn_block_freeze_reset", SSharedSetting{nullptr, &g_MioBots.m_SpawnBlockFreezeReset, 1, 10});
    Settings.emplace("ext_spawn_block_both", SSharedSetting{nullptr, &g_MioBots.m_SpawnBlockBoth, 0, 1});
#endif
    Settings.emplace("ext_portal_duration", SSharedSetting{nullptr, &g_MioBots.m_PortalDurationMs, 100, 10000});
    const auto BindCommands = [] {
        std::map<std::string, std::string> Commands;
        for(int Panel = 0; Panel < 7; ++Panel)
            for(int Row = 0; Row < s_aPanels[Panel].m_NumRows; ++Row)
            {
                const auto &Feature = s_aPanels[Panel].m_pRows[Row];
                if(Feature.m_Type != ERowType::TOGGLE) continue;
                const char *pName = GetToggleConfigName(Feature);
                if(!pName) continue;
                char Command[128];
                BuildModuleBind(Command, sizeof(Command), pName);
                Commands.emplace(std::string("bind_") + pName, Command);
            }
        return Commands;
    };
    const auto OldCommands = BindCommands();
    const auto Report = [&](const char *pMessage) {
        s_ConfigStatus = pMessage;
        s_ConfigLastAction = Action;
        s_ConfigStatusUntil = time_get() + time_freq() * 4;
        pClient->Console()->Print(IConsole::OUTPUT_LEVEL_STANDARD, "clickgui/config", pMessage);
    };
    if(Action == 0)
    {
        ClickGuiConfig::TValues Values;
        for(const auto &[Key, Setting] : Settings)
        {
            const auto *p = Setting.m_pVariable;
            if(Setting.m_pExternal) Values[Key] = std::to_string(*Setting.m_pExternal);
            else if(p->m_Type == SConfigVariable::VAR_INT) Values[Key] = std::to_string(*static_cast<const SIntConfigVariable *>(p)->m_pVariable);
            else if(p->m_Type == SConfigVariable::VAR_COLOR) Values[Key] = std::to_string(*static_cast<const SColorConfigVariable *>(p)->m_pVariable);
            else Values[Key] = static_cast<const SStringConfigVariable *>(p)->m_pStr;
        }
        for(const auto &[Key, Command] : OldCommands)
        {
            int Encoded = -1;
            for(int Mod = 0; Mod < KeyModifier::COMBINATION_COUNT; ++Mod)
                for(int KeyId = KEY_FIRST; KeyId < KEY_LAST; ++KeyId)
                    if(Encoded == -1 && str_comp(pClient->m_Binds.Get(KeyId, Mod), Command.c_str()) == 0) Encoded = Mod * KEY_LAST + KeyId;
            Values[Key] = std::to_string(Encoded);
        }
        const auto Code = ClickGuiConfig::Encode(Values);
        if(Code.empty()) { Report("Config is too large"); return; }
        pClient->Input()->SetClipboardText(Code.c_str());
        Report("Config copied!");
        return;
    }
    ClickGuiConfig::TValues Values;
    if(!ClickGuiConfig::Decode(pClient->Input()->GetClipboardText(), Values)) { Report("Invalid config in clipboard"); return; }
    std::map<std::string, int64_t> Numbers;
    int Count = 0;
    // Validate the complete document before changing any setting. Unknown keys
    // are ignored for cross-version sharing; clipboard text is never executed.
    for(const auto &[Key, Value] : Values)
    {
        if(OldCommands.count(Key))
        {
            int64_t Encoded;
            if(!ClickGuiConfig::Number(Value, -1, KEY_LAST * KeyModifier::COMBINATION_COUNT - 1, Encoded) || (Encoded >= 0 && Encoded % KEY_LAST < KEY_FIRST)) { Report("Invalid module key binding"); return; }
            Numbers[Key] = Encoded;
            ++Count;
            continue;
        }
        const auto It = Settings.find(Key);
        if(It == Settings.end()) continue;
        const auto &Setting = It->second;
        const auto *p = Setting.m_pVariable;
        if(p && p->m_Type == SConfigVariable::VAR_STRING)
        {
            if(Value.size() >= static_cast<const SStringConfigVariable *>(p)->m_MaxSize) { Report("Config text is too long"); return; }
        }
        else
        {
            int64_t Number;
            int64_t Min = 0, Max = UINT32_MAX;
            if(Setting.m_pExternal) { Min = Setting.m_Min; Max = Setting.m_Max; }
            else if(p->m_Type == SConfigVariable::VAR_INT)
            {
                Min = Setting.m_Min; Max = Setting.m_Max;
            }
            if(!ClickGuiConfig::Number(Value, Min, Max, Number)) { Report("Config value out of range"); return; }
            Numbers[Key] = Number;
        }
        ++Count;
    }
    if(!Count) { Report("No matching ClickGUI settings"); return; }
    for(const auto &[Key, Value] : Values)
    {
        const auto It = Settings.find(Key);
        if(It == Settings.end()) continue;
        const auto &Setting = It->second;
        const auto *p = Setting.m_pVariable;
        if(Setting.m_pExternal) *Setting.m_pExternal = int(Numbers[Key]);
        else if(p->m_Type == SConfigVariable::VAR_INT) *static_cast<const SIntConfigVariable *>(p)->m_pVariable = int(Numbers[Key]);
        else if(p->m_Type == SConfigVariable::VAR_COLOR) *static_cast<const SColorConfigVariable *>(p)->m_pVariable = unsigned(Numbers[Key]);
        else
        {
            auto *pString = static_cast<const SStringConfigVariable *>(p);
            str_copy(pString->m_pStr, Value.c_str(), pString->m_MaxSize);
        }
    }
    const auto NewCommands = BindCommands();
    // Only module binds are transferred; no arbitrary console text is imported.
    for(const auto &[Key, Command] : OldCommands)
        if(Values.count(Key))
            for(int Mod = 0; Mod < KeyModifier::COMBINATION_COUNT; ++Mod)
                for(int KeyId = KEY_FIRST; KeyId < KEY_LAST; ++KeyId)
                    if(str_comp(pClient->m_Binds.Get(KeyId, Mod), Command.c_str()) == 0) pClient->m_Binds.Bind(KeyId, "", false, Mod);
    for(const auto &[Key, Command] : NewCommands)
        if(Values.count(Key) && Numbers[Key] >= 0)
            pClient->m_Binds.Bind(int(Numbers[Key] % KEY_LAST), Command.c_str(), false, int(Numbers[Key] / KEY_LAST));
    pClient->ApplyZZTheme();
    Report("Config pasted!");
}

bool HasFeatureFlyout(int Panel, int Row)
{
    const SRow &Feature = s_aPanels[Panel].m_pRows[Row];
    if(Feature.m_Type == ERowType::ACTION) return false;
    const SRow *pSubs = nullptr;
    int SubCount = 0;
    bool HasSubs = GetSubRows(Panel, Row, &pSubs, &SubCount);
    // Visual panel: allow sub-settings flyout but not keybind flyout
    if(Panel == 5) return HasSubs;
    return HasSubs || GetToggleConfigName(Feature) != nullptr;
}

static void FormatGuiLabel(const char *pText,char (&Label)[1024],bool UseAliases=true)
{
    int Length=0;
    bool NewWord=false;
    for(const char *p=pText; *p && Length<int(sizeof(Label))-1; ++p)
    {
        if(*p==' ' || *p=='\t') { if(Length>0 && Label[Length-1]==':') Label[Length++]=' '; NewWord=true; continue; }
        char Character=*p;
        if(NewWord && Character>='a' && Character<='z') Character-=('a'-'A');
        Label[Length++]=Character; NewWord=false;
    }
    Label[Length]=0;
    struct SAlias { const char *From,*To; };
    static const SAlias Aliases[]={{"BubbleChatSpoof","ChatSpoof"},{"ZoomLockBypass","ZoomBypass"},{"BetterNameplates","Nameplates"},{"LaserUnfreeze","Unfreeze"},{"SmoothAnimation","SmoothAnim"},{"TargetHitCrystals","HitCrystals"},{"CursorMotionBlur","CursorBlur"},{"ClientGUI","GUI"},{"Settings","Config"},{"Cosmetics","Looks"},{"AspectRatio","Ratio"},{"HeaderOpacity","HeadAlpha"},{"AeroOpacity","AeroAlpha"},{"BorderWidth","EdgeWidth"},{"ClassicGUIScale","GUIScale"},{"ModernGUIScale","GUIScale"}, {"LinkHeaderBorders","HeadBorder"},{"EffectsIntensity","Intensity"},{"AnimationSpeed","AnimSpeed"},{"SelectionOpacity","SelAlpha"},{"ClickGUIAnimations","Animations"},{"BackgroundOpacity","BgOpacity"},{"FastPractice(local)","Practice"},{"AllDummyChainFly","4+DummyFly"},{"Ambience/SkyColor","SkyColor"} };
    if(UseAliases) for(const auto &Alias:Aliases) if(str_comp(Label,Alias.From)==0) { str_copy(Label,Alias.To); break; }
}

bool ContainsNoCase(const char *pHaystack,const char *pNeedle)
{
    if(!pNeedle[0] || str_find_nocase(pHaystack,pNeedle)) return true;
    char Name[1024],Query[1024];
    FormatGuiLabel(pHaystack,Name,false); FormatGuiLabel(pNeedle,Query,false);
    if(str_find_nocase(Name,Query)) return true;
    FormatGuiLabel(pHaystack,Name,true);
    return str_find_nocase(Name,Query)!=nullptr;
}

char HudTextKeyToChar(int Key, bool Shift)
{
    if(Key >= KEY_A && Key <= KEY_Z)
    {
        char c = (char)('a' + (Key - KEY_A));
        return Shift ? (char)(c - 32) : c;
    }
    if(Key >= KEY_1 && Key <= KEY_9)
    {
        if(!Shift) return (char)('1' + (Key - KEY_1));
        static const char aShiftDigits[] = {'!', '@', '#', '$', '%', '^', '&', '*', '('};
        return aShiftDigits[Key - KEY_1];
    }
    if(Key == KEY_0) return Shift ? ')' : '0';
    if(Key == KEY_SPACE) return ' ';
    if(Key == KEY_MINUS) return Shift ? '_' : '-';
    if(Key == KEY_EQUALS) return Shift ? '+' : '=';
    if(Key == KEY_COMMA) return Shift ? '<' : ',';
    if(Key == KEY_PERIOD) return Shift ? '>' : '.';
    if(Key == KEY_SLASH) return Shift ? '?' : '/';
    if(Key == KEY_SEMICOLON) return Shift ? ':' : ';';
    if(Key == KEY_APOSTROPHE) return Shift ? '"' : '\'';
    if(Key == KEY_LEFTBRACKET) return Shift ? '{' : '[';
    if(Key == KEY_RIGHTBRACKET) return Shift ? '}' : ']';
    if(Key == KEY_BACKSLASH) return Shift ? '|' : '\\';
    if(Key == KEY_GRAVE) return Shift ? '~' : '`';
    return 0;
}

char SearchKeyToChar(int Key)
{
    if(Key >= KEY_A && Key <= KEY_Z) return (char)('a' + (Key - KEY_A));
    if(Key >= KEY_1 && Key <= KEY_9) return (char)('1' + (Key - KEY_1));
    if(Key == KEY_0) return '0';
    if(Key == KEY_SPACE) return ' ';
    if(Key == KEY_MINUS) return '-';
    return 0;
}

float SmoothFactor(float DeltaTime, float Response)
{
    return 1.0f - std::exp(-std::max(DeltaTime, 0.0f) * Response);
}

float SmoothValue(float Current, float Target, float DeltaTime, float Response)
{
    return Current + (Target - Current) * SmoothFactor(DeltaTime, Response);
}

vec2 SmoothPosition(vec2 Current, vec2 Target, float DeltaTime, float Response)
{
    return Current + (Target - Current) * SmoothFactor(DeltaTime, Response);
}
}

bool CZZClickGui::IsCapturingInput() const
{
	if(MioLocked())
		return false;
	if(g_Config.m_ClZzClickGuiStyle == 1)
		return false;
	return g_Config.m_ClZzClickGui != 0;
}

float CZZClickGui::PanelBodyHeight(int Panel) const
{
    if(Panel == NUM_PANELS - 1)
    {
        float Height = BODY_PADDING + SEARCH_INPUT_HEIGHT + 4.0f;
        if(m_NumSearchResults == 0 && m_aSearchBuf[0]) Height += 20.0f + 4.0f;
        else
        {
            for(int i = 0; i < m_NumSearchResults; ++i)
                Height += RowHeight(s_aPanels[m_aSearchResultPanel[i]].m_pRows[m_aSearchResultRow[i]].m_Type) + ROW_GAP;
        }
        return Height + 2.f*BODY_PADDING;
    }

    float Height = 0.0f;
    for(int i = 0; i < s_aPanels[Panel].m_NumRows; ++i) {
        Height += RowHeight(s_aPanels[Panel].m_pRows[i].m_Type) + ROW_GAP;
        if (m_ExpandAnim[Panel][i] > 0.01f) {
		SRow aSettings[32];
		int SettingCount = GetModuleSettings(Panel, i, aSettings);
		bool HasBind = GetToggleConfigName(s_aPanels[Panel].m_pRows[i]) != nullptr;
		if(SettingCount > 0 || HasBind)
		{
			float SubH = 0.0f;
			for(int s = 0; s < SettingCount; ++s)
				SubH += SubCardHeight(aSettings[s]) + SUB_CARD_GAP;
			if(HasBind)
				SubH += BIND_CARD_HEIGHT + SUB_CARD_GAP;
			Height += SubH * m_ExpandAnim[Panel][i];
		}
	}
    }
    return Height + 2.f*BODY_PADDING;
}

void CZZClickGui::OnConsoleInit()
{
    // Mio phone: the Insert key does not exist on touch screens — these
    // commands let the touch controls open the GUI and drive flight.
    Console()->Register("mio_clickgui", "", CFGFLAG_CLIENT, [](IConsole::IResult *, void *data) {
        auto *p = static_cast<CZZClickGui *>(data);
        if(g_Config.m_ClZzClickGuiStyle == 0)
        {
            g_Config.m_ClZzClickGui ^= 1;
            if(!p->GameClient()->m_GameConsole.IsActive())
            {
                if(g_Config.m_ClZzClickGui)
                    p->Input()->MouseModeAbsolute();
                else
                    p->Input()->MouseModeRelative();
            }
        }
        else
            p->GameClient()->m_Menus.SetClickGuiActive(!p->GameClient()->m_Menus.IsClickGuiActive());
    }, this, "Toggle the Mio click GUI (touch button)");
    Console()->Register("+mio_fly", "", CFGFLAG_CLIENT, [](IConsole::IResult *pResult, void *) {
        MioInputActions::TouchFlyDown() = pResult->GetInteger(0) != 0;
    }, this, "Fly activation from the touch Fly button (hold)");
    Console()->Register("mio_fly_mode", "i[0=off 1=jet 2=hookride]", CFGFLAG_CLIENT, [](IConsole::IResult *pResult, void *) {
        const int Raw = pResult->GetInteger(0);
        const int Mode = Raw < 0 ? 0 : (Raw > 2 ? 2 : Raw);
        g_Config.m_ClMioJetFly = Mode == 1 ? 1 : 0;
        g_Config.m_ClMioHookRide = Mode == 2 ? 1 : 0;
    }, this, "Select fly mode: 0 off, 1 Jet Fly, 2 Hook Ride");
    Console()->Register("loadconfig", "r[file]", CFGFLAG_CLIENT, [](IConsole::IResult *r, void *data) {
        auto *p = static_cast<CZZClickGui *>(data);
        const bool Ok = p->Console()->ExecuteFile(r->GetString(0), -1, true);
        p->GameClient()->Echo(Ok ? "Config loaded." : "Config could not be loaded.");
    }, this, "Load a client config file, e.g. :loadconfig configs/practice.cfg");
    Console()->Register("miohelp", "", CFGFLAG_CLIENT, [](IConsole::IResult *, void *data) {
        auto *p = static_cast<CZZClickGui *>(data);
        p->GameClient()->Echo(":loadconfig <file> | :exec <file> | :toggle <setting> 0 1 | :bind <key> <command>");
        p->GameClient()->Echo(":fakeplayer spawn [0/1] | :fakeplayer attack [-1..4] [id] | :fakeplayer remove");
        p->GameClient()->Echo(":fakeplayer move [-1/0/1] [id] | :fakeplayer hook [0/1] [id] | :fakeplayer jump [0/1] [id]");
        p->GameClient()->Echo(":mio_practice_restart | :mio_practice 0 exits the playground");
        p->GameClient()->Echo(":tas_dummy_spawn <slot> | :tas_track <1-based track> | :tas_track 0 follows cl_dummy");
        p->GameClient()->Echo(":mio_irc_connect | :irc <message> | :mio_irc_disconnect");
        p->GameClient()->Echo(":cl_mio_death_message <text> | :: sends a normal message starting with a colon");
    }, this, "List local Mio commands");

    Console()->Register("mio_perf_status", "", CFGFLAG_CLIENT, [](IConsole::IResult *, void *pUser) {
        auto *p = static_cast<CZZClickGui *>(pUser);
        char aText[256];
        str_format(aText, sizeof(aText), "frame=%.2fms textures=%.2fMiB buffers=%.2fMiB streamed=%.2fMiB wfly=%.2fms candidates=%d prediction_events=%d lyrics=%s",
            p->Client()->RenderFrameTime() * 1000.f, p->Graphics()->TextureMemoryUsage() / 1048576.0,
            p->Graphics()->BufferMemoryUsage() / 1048576.0, p->Graphics()->StreamedMemoryUsage() / 1048576.0,
            p->GameClient()->m_WFlyController.Result().m_Milliseconds, p->GameClient()->m_WFlyController.Result().m_Candidates,
            (int)p->GameClient()->m_RegularPredictedWorld.m_PredictedEvents.size(), p->GameClient()->m_MusicSMTC.LyricsStatus());
        p->Console()->Print(IConsole::OUTPUT_LEVEL_STANDARD, "mio/perf", aText);
    }, this, "Report frame time, GPU memory and WFly search cost");

	Console()->Register("mio_palette_preview", "i[panel] i[row] i[setting]", CFGFLAG_CLIENT, [](IConsole::IResult *pResult, void *pData) {
		auto *p = static_cast<CZZClickGui *>(pData);
		if(MioLocked()) return;
		const int Panel = pResult->GetInteger(0), Row = pResult->GetInteger(1), Setting = pResult->GetInteger(2);
		if(Panel < 0 || Panel >= NUM_PANELS - 1 || Row < 0 || Row >= s_aPanels[Panel].m_NumRows) return;
		SRow Settings[32];
		const int Count = GetModuleSettings(Panel, Row, Settings);
		if(Setting < 0 || Setting >= Count || Settings[Setting].m_Type != ERowType::COLOR) return;
		g_Config.m_ClZzClickGuiStyle = 0;
		g_Config.m_ClZzClickGui = 1;
		p->GameClient()->m_Menus.SetClickGuiActive(false);
		p->m_pColorPickerTarget = &RowVal(Settings[Setting]);
		p->m_pPickerLastTarget = nullptr;
		p->m_ColorPickerPos = vec2(360.f, 100.f);
		p->m_DraggingSV = p->m_DraggingHue = false;
		p->m_ColorPickerOpen = true; }, this, "Open a catalog color palette for inspection (panel/row/setting are zero-based)");
	Console()->Register("mio_palette_set", "i[hue] i[saturation] i[value]", CFGFLAG_CLIENT, [](IConsole::IResult *pResult, void *pData) {
		auto *p = static_cast<CZZClickGui *>(pData);
		if(MioLocked() || !p->m_ColorPickerOpen || !p->m_pColorPickerTarget) return;
		p->SetPickerHsv(pResult->GetInteger(0) / 100.f, pResult->GetInteger(1) / 100.f, pResult->GetInteger(2) / 100.f);
		const auto Rgb = color_cast<ColorRGBA>(ColorHSLA(*p->m_pColorPickerTarget));
		char Text[160];
		str_format(Text, sizeof(Text), "packed=%d hsv=%.3f,%.3f,%.3f rgb=%d,%d,%d", *p->m_pColorPickerTarget,
			p->m_PickerHue, p->m_PickerSaturation, p->m_PickerValue, round_to_int(Rgb.r * 255), round_to_int(Rgb.g * 255), round_to_int(Rgb.b * 255));
		p->Console()->Print(IConsole::OUTPUT_LEVEL_STANDARD, "mio/palette", Text); }, this, "Adjust the open palette using the same HSV path as mouse dragging (0-100)");
	Console()->Register("mio_ui_status", "", CFGFLAG_CLIENT, [](IConsole::IResult *, void *pData) {
		auto *p = static_cast<CZZClickGui *>(pData);
		char Text[256];
		str_format(Text, sizeof(Text), "version=%s locked=%d classic=%d modern=%d console=%d editor=%d page=%d panels=%d properties=%d search=%d query=%s", UI_CLIENT_RELEASE_VERSION, MioLocked(), g_Config.m_ClZzClickGui, p->GameClient()->m_Menus.IsClickGuiActive(), p->GameClient()->m_GameConsole.IsActive(), g_Config.m_ClZzHudEditorActive, p->GameClient()->m_Menus.m_ClickGuiPage, NUM_PANELS,p->m_PropertiesOpen,p->m_SearchFocused,p->m_aSearchBuf);
		p->Console()->Print(IConsole::OUTPUT_LEVEL_STANDARD, "mio/ui", Text);
		for(int Panel = 0; Panel < NUM_PANELS - 1; ++Panel)
			for(int Row = 0; Row < s_aPanels[Panel].m_NumRows; ++Row)
			{
				SRow Settings[32];
				const int Count = GetModuleSettings(Panel, Row, Settings);
				str_format(Text, sizeof(Text), "panel=%s module=%s settings=%d first=%s", s_aPanels[Panel].m_pTitle, s_aPanels[Panel].m_pRows[Row].m_pName, Count, Count ? Settings[0].m_pName : "none");
				p->Console()->Print(IConsole::OUTPUT_LEVEL_STANDARD, "mio/ui", Text);
			} }, this, "Report UI gate state and module setting ownership");
	Console()->Register("mio_gate_probe", "", CFGFLAG_CLIENT, [](IConsole::IResult *, void *pData) {
		auto *p = static_cast<CZZClickGui *>(pData);
		if(!MioLocked()) return;
		for(int Key : {KEY_INSERT, KEY_RSHIFT, KEY_F1, KEY_F2})
		{
			IInput::CEvent Event{};
			Event.m_Key = Key; Event.m_Flags = IInput::FLAG_PRESS;
			p->OnInput(Event);
			p->GameClient()->m_Menus.OnInput(Event);
		}
		p->GameClient()->m_Menus.SetClickGuiActive(true);
		p->GameClient()->m_GameConsole.Toggle(CGameConsole::CONSOLETYPE_LOCAL);
		p->GameClient()->m_GameConsole.Toggle(CGameConsole::CONSOLETYPE_REMOTE);
		p->EnterHudEditor();
		p->Console()->ExecuteLine("mio_ui_status", -1); }, this, "Check that the locked auth gate rejects all overlay opening paths");
	Console()->Register("mio_hud_editor", "i[open]", CFGFLAG_CLIENT, [](IConsole::IResult *pResult, void *pData) {
        auto *p=static_cast<CZZClickGui *>(pData);
        if(pResult->GetInteger(0)) p->EnterHudEditor(); else p->ExitHudEditor(true); }, this, "Open or save/close HUD Maker");
	Console()->Register("mio_hud_status", "", CFGFLAG_CLIENT, [](IConsole::IResult *, void *pData) {
        auto *p=static_cast<CZZClickGui *>(pData); char Text[256];
        str_format(Text,sizeof(Text),"editor=%d elements=%d loaded=%d scale=%.2f catalog=%.1f,%.1f scroll=%.1f",g_Config.m_ClZzHudEditorActive,p->m_NumHudElements,p->m_HudLayoutLoaded,p->m_UiScale,p->m_HudAddMenuPos.x,p->m_HudAddMenuPos.y,p->m_HudCatalogScroll);
        p->Console()->Print(IConsole::OUTPUT_LEVEL_STANDARD,"mio/hud",Text);
        for(int i=0;i<p->m_NumHudElements;++i)
        {
            const auto &E=p->m_aHudElements[i]; char Value[96]; p->HudElementPreviewText(E.m_Type,E.m_aText,Value,sizeof(Value));
            str_format(Text,sizeof(Text),"element=%d type=%d enabled=%d xy=%.1f,%.1f scale=%.0f color=%d value=%s",i+1,E.m_Type,E.m_Enabled,E.m_X,E.m_Y,E.m_Scale,E.m_Color,Value);
            p->Console()->Print(IConsole::OUTPUT_LEVEL_STANDARD,"mio/hud",Text);
        } }, this, "Report HUD layout and live values");
}

void CZZClickGui::OnNewSnapshot()
{
	const bool Enabled = g_Config.m_ClMioCheatDetector && Client()->State() == IClient::STATE_ONLINE && !MioLocked();
	if(!Enabled || !m_BehaviorEnabled || m_BehaviorConnection != g_Config.m_ClDummy)
	{
		m_aBehaviorObservers = {};
		m_aBehaviorReported = {};
		m_aBehaviorIdentity = {};
		m_BehaviorLastReport = 0;
		m_BehaviorNextClient = 0;
		if(Enabled && !m_BehaviorEnabled)
			GameClient()->Echo("[[yellow]][!][[white]] Cheat detector: наблюдение за игроками. Итог основан на видимом поведении.");
	}
	m_BehaviorEnabled = Enabled;
	m_BehaviorConnection = g_Config.m_ClDummy;
	if(!Enabled)
		return;
	const int Tick = Client()->GameTick(g_Config.m_ClDummy);
	const int TickSpeed = Client()->GameTickSpeed();
    std::array<bool,MAX_CLIENTS> Owned{};
    const int LocalId=GameClient()->m_Snap.m_LocalClientId;
    if(LocalId>=0 && LocalId<MAX_CLIENTS) Owned[LocalId]=true;
    for(int Id:GameClient()->m_aLocalIds) if(Id>=0 && Id<MAX_CLIENTS) Owned[Id]=true;
    for(int Slot=1;Slot<=MIO_DUMMY_LIMIT;++Slot) { if(Client()->DummyManagerState(Slot)!=2) continue; const int Id=Client()->DummyManagerClientId(Slot); if(Id>=0 && Id<MAX_CLIENTS) Owned[Id]=true; }
	for(int Id = 0; Id < MAX_CLIENTS; ++Id)
	{
		auto &Observer = m_aBehaviorObservers[Id];
        if(Owned[Id]) { Observer.Reset(); m_aBehaviorReported[Id]=0; continue; }
		const int Identity = int(str_quickhash(GameClient()->m_aClients[Id].m_aName));
		if(!GameClient()->m_Snap.m_aCharacters[Id].m_Active || !GameClient()->m_aClients[Id].m_Active || Identity != m_aBehaviorIdentity[Id])
		{
			Observer.Reset();
			m_aBehaviorReported[Id] = 0;
			m_aBehaviorIdentity[Id] = Identity;
		}
		if(!GameClient()->m_Snap.m_aCharacters[Id].m_Active || !GameClient()->m_aClients[Id].m_Active)
			continue;
		const auto &Character = GameClient()->m_Snap.m_aCharacters[Id].m_Cur;
		MioBehavior::SSample Sample;
		Sample.m_Tick = Tick;
		Sample.m_X = Character.m_X;
		Sample.m_Y = Character.m_Y;
		Sample.m_Angle = Character.m_Angle / 256.0f;
		Sample.m_HookState = Character.m_HookState;
		Sample.m_HookedPlayer = Character.m_HookedPlayer;
		Sample.m_Direction = Character.m_Direction;
		for(int Target = 0; Target < MAX_CLIENTS; ++Target)
		{
			if(Target == Id || !GameClient()->m_Snap.m_aCharacters[Target].m_Active)
				continue;
			const auto &Other = GameClient()->m_Snap.m_aCharacters[Target].m_Cur;
			const float Dx = Other.m_X - Sample.m_X, Dy = Other.m_Y - Sample.m_Y;
			const float Distance = std::hypot(Dx, Dy);
			if(Distance < 32 || Distance > 400)
				continue;
			const float Error = std::abs(std::remainder(std::atan2(Dy, Dx) - Sample.m_Angle, 2.0f * pi));
			if(Sample.m_TargetError < 0 || Error < Sample.m_TargetError)
				Sample.m_TargetError = Error;
		}
		Observer.Add(Sample, TickSpeed);
	}
	if(Tick - m_BehaviorLastReport < TickSpeed * 3)
		return;
	for(int Offset = 0; Offset < MAX_CLIENTS; ++Offset)
	{
		const int Id = (m_BehaviorNextClient + Offset) % MAX_CLIENTS;
        if(Owned[Id]) continue;
		auto &Observer = m_aBehaviorObservers[Id];
		if(!Observer.Ready(Tick, TickSpeed) || Tick - m_aBehaviorReported[Id] < TickSpeed * 20)
			continue;
		char aName[64], aReport[384];
		str_copy(aName, GameClient()->m_aClients[Id].m_aName);
		str_sanitize_cc(aName);
        str_format(aReport,sizeof(aReport),"[[yellow]][!][[white]] Cheat detector: #%d %s — Итог: %s. Хуки %d, точных %d, резких наведений %d (%.0f с)",
            Id,aName,MioBehavior::Verdict(Observer.Suspicious()),Observer.m_Hooks,Observer.m_PreciseHooks,Observer.m_AimSnaps,Observer.m_Seconds);
		// This is the exact local chat path used by echo, with no command parsing of player names.
		GameClient()->Echo(aReport);
		Observer.Reset();
		m_aBehaviorReported[Id] = Tick;
		m_BehaviorLastReport = Tick;
		m_BehaviorNextClient = (Id + 1) % MAX_CLIENTS;
		break;
	}
}

void CZZClickGui::OnReset()
{
	m_aBehaviorObservers = {};
	m_aBehaviorReported = {};
	m_aBehaviorIdentity = {};
	m_BehaviorEnabled = false;
	m_BehaviorLastReport = 0;
	m_BehaviorConnection = -1;
	m_BehaviorNextClient = 0;
	s_HudTextInput.Deactivate();
	m_ColorPickerOpen = false;
	m_pColorPickerTarget = nullptr;
	m_Anim = 0.0f;
	m_WasOpen = false;
	m_PositionsInitialized = false;
    m_DragScrollPanel = -1; s_pInlineColor = nullptr;
    std::fill(std::begin(m_aPanelScroll), std::end(m_aPanelScroll), 0.f);
    std::fill(std::begin(m_aPanelScrollTarget), std::end(m_aPanelScrollTarget), 0.f);
	m_DraggingPanel = false;
	m_DragPanel = -1;
	m_DragSliderPanel = -1;
	m_DragSliderRow = -1;
	m_WaitingForBind = false;
	m_ThemePulse = 0.0f;
	m_LastTheme = g_Config.m_ClZzTheme;
	m_RenderPalette = GetZZThemePalette(g_Config.m_ClZzTheme, color_cast<ColorRGBA>(ColorHSLA(g_Config.m_UiColor, true)));
	m_WeaponGlowExpanded = false;
	m_WeaponGlowExpandAnim = 0.0f;
	m_DraggingSV = false;
	m_DraggingHue = false;
	s_HudFlyout = {};
	s_MioButton = {};
	s_Tooltip = {};

	m_aSearchBuf[0] = '\0';
	m_SearchFocused = false;
	m_NumSearchResults = 0;
	m_DragSearchSliderIndex = -1;
	for(int i = 0; i < MAX_SEARCH_RESULTS; ++i)
	{
		m_aSearchHoverAnim[i] = 0.0f;
		m_aSearchToggleAnim[i] = 0.0f;
		m_aSearchSliderAnim[i] = 0.0f;
	}

    m_NumHudElements = 0;
    m_HudLayoutLoaded = false;
    m_HudAddMenuOpen = false;
    m_HudAddMenuPos=vec2(12,5);
    m_HudAddMenuAnim = 0;
    std::fill(std::begin(m_HudAddHover), std::end(m_HudAddHover), 0.f);
    m_DraggingHudElement = -1;
    m_ResizingHudElement = -1;
    m_SelectedHudElement = -1;
    m_EditingHudText = false;
    g_Config.m_ClZzHudEditorActive = 0;

    for(int i = 0; i < NUM_PANELS; ++i)
    {
        m_aCollapsed[i] = false;
        m_aZOrder[i] = i;
        m_aCollapseAnim[i] = 1.0f;
        m_aPanelHoverAnim[i] = 0.0f;
        for(int Row = 0; Row < MAX_PANEL_ROWS; ++Row)
        {
            m_aaRowHoverAnim[i][Row] = 0.0f;
            m_aaArrowAnim[i][Row] = 0.0f;
            if(Row < s_aPanels[i].m_NumRows)
            {
                const SRow &R = s_aPanels[i].m_pRows[Row];
                m_aaToggleAnim[i][Row] = R.m_Type == ERowType::TOGGLE ? (float)(RowVal(R) != 0) : 0.0f;
                m_aaSliderAnim[i][Row] = R.m_Type == ERowType::SLIDER ? (R.m_Max == R.m_Min ? 0.0f : (float)((RowVal(R)) - R.m_Min) / (float)(R.m_Max - R.m_Min)) : 0.0f;
            }
            else
            {
                m_aaToggleAnim[i][Row] = 0.0f;
                m_aaSliderAnim[i][Row] = 0.0f;
            }
        }
    }

    m_ModernActiveCat = 0;
    m_ModernActiveCatY = 0.0f;
    m_ModernTabSwitchAnim = 1.0f;
    m_ModernScroll = 0.0f;
    m_ModernScrollTarget = 0.0f;
    m_ModernDragging = false;
    m_ModernWinPos = vec2(0.0f, 0.0f);
    m_ModernWinTargetPos = vec2(0.0f, 0.0f);
    m_ModernSearchHoverAnim = 0.0f;
    m_ModernSearchFocusAnim = 0.0f;
    m_ModernThemeHoverAnim = 0.0f;
    for(int i = 0; i < NUM_PANELS; ++i) {
        m_ModernCatHoverAnim[i] = 0.0f;
        m_ModernCatAnim[i] = (i == 0 ? 1.0f : 0.0f);
        for(int Row = 0; Row < MAX_PANEL_ROWS; ++Row) {
            m_ModernCardHoverAnim[i][Row] = 0.0f;
            m_ModernCardToggleAnim[i][Row] = 0.0f;
            m_ModernChevronAnim[i][Row] = 0.0f;
        }
    }

    m_ExpandedPanel = -1;
    m_ExpandedRow = -1;
    m_WaitingForInlineBind = false;
    m_InlineBindPanel = -1;
    m_InlineBindRow = -1;
    m_pDragSettingValue = nullptr;
    for(int i=0; i<NUM_PANELS; ++i) {
        for(int j=0; j<MAX_PANEL_ROWS; ++j) {
            m_ExpandAnim[i][j] = 0.0f;
        }
    }
	LoadHudLayout();
}

void CZZClickGui::InitializePositions(float ScreenW,float ScreenH)
{
    for(int i=0;i<NUM_PANELS;++i)
        m_aPanelPos[i]=m_aPanelRenderPos[i]=vec2(g_Config.*s_aTabX[i],g_Config.*s_aTabY[i])+LayoutOffset(i);
    m_PositionsInitialized=true;
}

bool CZZClickGui::PointInRect(vec2 Point, float X, float Y, float W, float H) const
{
    return Point.x >= X && Point.x <= X + W && Point.y >= Y && Point.y <= Y + H;
}

void CZZClickGui::BringToFront(int Panel)
{
    const int OldOrder = m_aZOrder[Panel];
    for(int i = 0; i < NUM_PANELS; ++i)
        if(m_aZOrder[i] > OldOrder) --m_aZOrder[i];
    m_aZOrder[Panel] = NUM_PANELS - 1;
}

void CZZClickGui::DrawText(float X,float Y,float Size,const char *pText,const ColorRGBA &Color,bool RightAligned,float MaxWidth)
{
    const auto PreviousText=TextRender()->GetTextColor(), PreviousOutline=TextRender()->GetTextOutlineColor();
    const unsigned PreviousFlags=TextRender()->GetRenderFlags();
    TextRender()->SetCustomFace(g_Config.m_TcCustomFont);
    TextRender()->SetRenderFlags((PreviousFlags & ~TEXT_RENDER_FLAG_NO_PIXEL_ALIGNMENT) | TEXT_RENDER_FLAG_ONE_TIME_USE);
    char Label[1024];
    FormatGuiLabel(pText,Label);
    const float RequestedSize=(g_Config.m_ClZzHudEditorActive || m_HudEditorClosing)?Size:14.f;
    Size=RequestedSize;
    if(m_RenderingPanel>=0)
    {
        const float Left=m_aPanelRenderPos[m_RenderingPanel].x;
        X=std::clamp(X+float(g_Config.m_ClMioGuiTextOffset),Left+2.f,Left+TabWidth(m_RenderingPanel)-3.f);
        const float Available=RightAligned?X-Left-6.f:Left+TabWidth(m_RenderingPanel)-23.f-X;
        MaxWidth=MaxWidth>0?std::min(MaxWidth,Available):Available;
    }
    if(MaxWidth>0 && TextRender()->TextWidth(Size,Label)>MaxWidth)
    {
        char Original[1024]; str_copy(Original,Label);
        while(str_length(Original)>0)
        {
            Original[str_utf8_rewind(Original,str_length(Original))]=0;
            str_format(Label,sizeof(Label),"%s...",Original);
            if(TextRender()->TextWidth(Size,Label)<=MaxWidth) break;
        }
    }
    if(RightAligned) X-=TextRender()->TextWidth(Size,Label);
    CTextCursor Cursor;
    Cursor.SetPosition(vec2(std::round(X*m_UiScale)/m_UiScale,std::round((Y+(RequestedSize-Size)*.5f)*m_UiScale)/m_UiScale));
    Cursor.m_FontSize=Size;
    TextRender()->TextColor(Color);
    TextRender()->TextOutlineColor(0,0,0,0);
    STextContainerIndex Container;
    TextRender()->CreateTextContainer(Container,&Cursor,Label,-1);
    if(Container.Valid())
    {
        TextRender()->RenderTextContainer(Container,ColorRGBA(1,1,1,1),ColorRGBA(0,0,0,0));
        TextRender()->DeleteTextContainer(Container);
    }
    TextRender()->SetRenderFlags(PreviousFlags);
    TextRender()->TextColor(PreviousText);
    TextRender()->TextOutlineColor(PreviousOutline);
}

float CZZClickGui::PanelViewportHeight(int Panel) const
{
    return std::min(PanelBodyHeight(Panel), std::clamp(Graphics()->ScreenHeight() / std::max(.1f, m_UiScale) - m_aPanelRenderPos[Panel].y - HEADER_HEIGHT - 16.f, 80.f, float(g_Config.m_ClMioGuiAllHeight)));
}
void CZZClickGui::RenderPanelScrollbar(int Panel, vec2 Pos, float Alpha)
{
    const float H = PanelViewportHeight(Panel), Full = PanelBodyHeight(Panel);
    if(Full <= H + 1.f) return;
    const float Thumb = std::max(20.f, H * H / Full);
    const float Y = Pos.y + HEADER_HEIGHT + m_aPanelScroll[Panel] / (Full - H) * (H - Thumb);
    Graphics()->DrawRect(Pos.x + TabWidth(Panel) - 5.f, Pos.y + HEADER_HEIGHT, 3.f, H, m_RenderPalette.m_Text.WithAlpha(.06f * Alpha), IGraphics::CORNER_ALL, 1.5f);
    Graphics()->DrawRect(Pos.x + TabWidth(Panel) - 5.f, Y, 3.f, Thumb, m_RenderPalette.m_Accent.WithAlpha(.65f * Alpha), IGraphics::CORNER_ALL, 1.5f);
}
void CZZClickGui::RenderInlineColor(int &Packed, float X, float Y, float W, float Alpha)
{
    auto Hsv = color_cast<ColorHSVA>(ColorHSLA(Packed));
    static int *s_pLast = nullptr;
    static float s_Hue = 0;
    if(s_pLast != &Packed || Hsv.s > .001f) { s_Hue = Hsv.h; s_pLast = &Packed; }
    const float SVW = W - 24.f, H = 110.f;
    bool InBody = g_Config.m_ClZzClickGuiStyle == 0 || Ui()->MouseInsideClip();
    if(m_RenderingPanel >= 0 && g_Config.m_ClZzClickGuiStyle == 0) {
        const vec2 Pos = m_aPanelRenderPos[m_RenderingPanel];
        InBody = PointInRect(m_MousePos, Pos.x, Pos.y + HEADER_HEIGHT, TabWidth(m_RenderingPanel) - 7.f, PanelViewportHeight(m_RenderingPanel));
    }
    if(Input()->KeyIsPressed(KEY_MOUSE_1) && InBody && m_DragScrollPanel < 0) {
        bool Changed = false;
        if(PointInRect(m_MousePos, X, Y, SVW, H)) { Hsv.s = std::clamp((m_MousePos.x-X)/SVW,0.f,1.f); Hsv.v = 1.f-std::clamp((m_MousePos.y-Y)/H,0.f,1.f); Changed = true; }
        if(PointInRect(m_MousePos, X+W-16.f, Y, 16.f, H)) { s_Hue = std::clamp((m_MousePos.y-Y)/H,0.f,.9999f); Changed = true; }
        if(Changed) Packed = color_cast<ColorHSLA>(ColorHSVA(s_Hue,Hsv.s,Hsv.v)).Pack(false);
    }
    if(g_Config.m_ClMioGuiBorders) MioReferenceUI::Stroke(Graphics(),X-1,Y-1,W+2,H+2,1.f/m_UiScale,MioReferenceUI::Edge(Alpha));
    const auto Hue = color_cast<ColorRGBA>(ColorHSVA(s_Hue,1,1));
    Graphics()->DrawRect4(X,Y,SVW,H,ColorRGBA(1,1,1,Alpha),Hue.WithAlpha(Alpha),ColorRGBA(1,1,1,Alpha),Hue.WithAlpha(Alpha),0,0);
    Graphics()->DrawRect4(X,Y,SVW,H,ColorRGBA(0,0,0,0),ColorRGBA(0,0,0,0),ColorRGBA(0,0,0,Alpha),ColorRGBA(0,0,0,Alpha),0,0);
    for(int i=0;i<6;++i) { const auto A=color_cast<ColorRGBA>(ColorHSVA(i/6.f,1,1)), B=color_cast<ColorRGBA>(ColorHSVA((i+1)/6.f,1,1)); Graphics()->DrawRect4(X+W-12.f,Y+i*H/6.f,12,H/6.f,A.WithAlpha(Alpha),A.WithAlpha(Alpha),B.WithAlpha(Alpha),B.WithAlpha(Alpha),0,0); }
    const float MarkerX=std::clamp(X+Hsv.s*SVW,X+3,X+SVW-3),MarkerY=std::clamp(Y+(1-Hsv.v)*H,Y+3,Y+H-3);
    Graphics()->DrawRect(MarkerX-3,MarkerY-3,6,6,ColorRGBA(0,0,0,Alpha),IGraphics::CORNER_ALL,3);
    Graphics()->DrawRect(MarkerX-2,MarkerY-2,4,4,ColorRGBA(1,1,1,Alpha),IGraphics::CORNER_ALL,2);
    Graphics()->DrawRect(X+W-13,Y+std::clamp(s_Hue*H,1.f,H-3.f),14,2,ColorRGBA(1,1,1,Alpha),0,0);
}

void CZZClickGui::RenderSettingCard(const void *pSettingVoid, float X, float Y, float W, float Alpha)
{
    const SRow &Setting = *static_cast<const SRow*>(pSettingVoid);
    int &Value = RowVal(Setting);
    const float CardH = SubCardHeight(Setting);
    if(PointInRect(m_MousePos,X,Y,W,CardH) && (m_RenderingPanel<0 || PointInRect(m_MousePos,m_aPanelRenderPos[m_RenderingPanel].x,m_aPanelRenderPos[m_RenderingPanel].y+HEADER_HEIGHT,TabWidth(m_RenderingPanel),PanelViewportHeight(m_RenderingPanel)))) s_pUiHovered=&Value;
    if(Setting.m_Type==ERowType::GROUP)
    {
        Graphics()->DrawRect(X,Y,W,CardH,MioReferenceUI::Header(1).WithAlpha((Value?.65f:.22f)*Alpha),0,0);
        DrawText(X+5,Y+3,12,Setting.m_pName,MioReferenceUI::Text(Alpha),false,W-28);
        DrawText(X+W-7,Y+3,12,"...",MioReferenceUI::Text(Alpha),true);
        return;
    }
    if(Setting.m_Type==ERowType::KEYBIND)
    {
        char Label[128]; str_format(Label,sizeof(Label),"Bind: %s",s_pFlyKeyCapture==&Value?"PressKey":Input()->KeyName(Value));
        DrawText(X+5,Y+3,12,Label,MioReferenceUI::Text(Alpha),false,W-10); return;
    }


    if(Setting.m_Type==ERowType::TOGGLE)
        Graphics()->DrawRect(X,Y,W*SliderFill(&Value,0,1,Client()->RenderFrameTime()),CardH-1.f/m_UiScale,MioReferenceUI::Control(Alpha),0,0);
    if(Setting.m_Type==ERowType::SLIDER)
        Graphics()->DrawRect(X,Y,W*SliderFill(&Value,Setting.m_Min,Setting.m_Max,Client()->RenderFrameTime()),CardH-1.f/m_UiScale,MioReferenceUI::Control(Alpha),0,0);
    Graphics()->DrawRect(X,Y+CardH-1.f/m_UiScale,W,1.f/m_UiScale,MioReferenceUI::Divider(Alpha),0,0);

    if(Setting.m_Type == ERowType::TEXT)
    {
        auto &TextInput = ModuleTextInput(Setting);
        TextInput.SetEmptyText(Setting.m_pValue==&CConfig::m_ClMioProxyEnabled?"socks5://host:1080; ...":"Enter message...");
        DrawText(X + 7.f, Y + 2.f, 11.f, Setting.m_pName, MioReferenceUI::Text(Alpha),false,W-14.f);
        CUIRect Box = {X + 5.f, Y + 17.f, W - 10.f, 24.f};
        MioReferenceUI::Stroke(Graphics(),Box.x,Box.y,Box.w,Box.h,1.f/m_UiScale,MioReferenceUI::Edge(Alpha));
        CUIRect Text = {Box.x + 4.f, Box.y + 4.f, Box.w - 8.f, 16.f};
        if(s_EditingSpammerText && s_pModuleTextInput == &TextInput)
            TextInput.Activate(EInputPriority::UI);
        TextRender()->TextColor(MioReferenceUI::Text(Alpha));
        TextInput.Render(&Text, 14.f, TEXTALIGN_ML, false, Text.w, 0.f);
        TextRender()->TextColor(1.f, 1.f, 1.f, 1.f);
        return;
    }
    if(Setting.m_Type == ERowType::TOGGLE)
    {
        bool Active = Value != 0;
        DrawText(X + 7.0f, Y + 3.0f, 11.5f, Setting.m_pName, MioReferenceUI::Text(Alpha),false,W-14.f);

    }
    else if(Setting.m_Type == ERowType::SLIDER)
    {
        char aBuf[32]; FormatRowSliderText(Setting, Value, aBuf, sizeof(aBuf));
        DrawText(X + 7.0f, Y + 5.f, 11.0f, Setting.m_pName, MioReferenceUI::Text(Alpha),false,W-TextRender()->TextWidth(14.f,aBuf)-24.f);
        DrawText(X + W - 7.0f, Y + 5.f, 11.0f, aBuf, MioReferenceUI::Text(Alpha), true,W*.32f);


    }
    else if(Setting.m_Type == ERowType::MODE)
    {
        char ModeBuffer[64],Name[1024]; FormatGuiLabel(Setting.m_pName,Name);
        const char *pName=str_comp(Name,"Version")==0?"Ver":str_comp(Name,"WatermarkStyle")==0 || str_comp(Name,"ClickGUIStyle")==0?"Style":str_comp(Name,"Technique")==0?"Mode":str_comp(Name,"KeyMode")==0?"Mode":Name;
        DrawText(X+7,Y+2,10,pName,MioReferenceUI::Text(Alpha*.7f),false,W-14);
        Graphics()->DrawRect(X+5,Y+15,W-10,17,MioReferenceUI::Control(Alpha*.45f),IGraphics::CORNER_ALL,3.f);
        DrawText(X+9,Y+17,11,ModeOptionLabel(Setting,Value,ModeBuffer,sizeof(ModeBuffer)),MioReferenceUI::Text(Alpha),false,W-24);
        DrawText(X+W-9,Y+17,10,">",MioReferenceUI::Text(Alpha*.6f),true);
    }
    else if(Setting.m_Type == ERowType::COLOR)
    {
        DrawText(X + 7.0f, Y + 3.0f, 11.5f, Setting.m_pName, MioReferenceUI::Text(Alpha),false,W-14.f);
        ColorRGBA Col = color_cast<ColorRGBA>(ColorHSLA(Value, true));
        Graphics()->DrawRect(X + W - 22.0f, Y + 3.0f, 15.0f, 14.0f, Col.WithAlpha(Alpha), 0, 0);
        if(s_pInlineColor == &Value) RenderInlineColor(Value, X + 7.f, Y + 25.f, W - 14.f, Alpha);
    }
}

// ============================================================================
//  Header glare v2 — премиальный блик без прозрачных слоёв.
//  (Без изменений в этой правке — логика та же, что и раньше.)
// ============================================================================

struct SPanelGlareState
{
        bool m_Active = false;
        bool m_Initialized = false;
        float m_Age = 0.0f;        // время с начала текущего прохода блика
        float m_NextSpawnIn = 0.0f; // сколько осталось ждать до следующего блика (когда неактивен)
};

void CZZClickGui::RenderBindCard(int Panel, int Row, const void *pMainRowVoid, float X, float Y, float W, float Alpha)
{
        const SRow &MainRow = *static_cast<const SRow*>(pMainRowVoid);
        Graphics()->DrawRect(X,Y+BIND_CARD_HEIGHT-1.f/m_UiScale,W,1.f/m_UiScale,MioReferenceUI::Divider(Alpha),0,0);

        DrawText(X + 7.0f, Y + 3.0f, 11.5f, "Bind", MioReferenceUI::Text(Alpha));

        const char* pBindCmd = GetToggleConfigName(MainRow);
	BuildModuleBind(m_aFlyoutBindCmd, sizeof(m_aFlyoutBindCmd), pBindCmd);
	int BoundKey = FindKeyForBind(m_aFlyoutBindCmd);

	const char *pBindText = (m_WaitingForInlineBind && m_InlineBindPanel == Panel && m_InlineBindRow == Row) ? "Press key..." : (BoundKey ? Input()->KeyName(BoundKey) : "None");
	ColorRGBA KeyCol = BoundKey ? MioReferenceUI::Text(Alpha) : ColorRGBA(0.55f, 0.50f, 0.65f, 0.75f * Alpha);
	DrawText(X + W - 7.0f, Y + 3.0f, 11.5f, pBindText, KeyCol, true);
}

void CZZClickGui::RenderPanel(int Panel, vec2 Pos, float Alpha)
{
        const SPanel &PanelData = s_aPanels[Panel];
        const SZZThemePalette &Palette = m_RenderPalette;
        const bool Animate = g_Config.m_ClZzClickGuiAnimations != 0;
        const float DeltaTime = std::max(Client()->RenderFrameTime(), 0.0f);
        const float Response = 13.0f * (g_Config.m_ClZzAnimationSpeed / 100.0f);
        const float AnimationBlend = Animate ? SmoothFactor(DeltaTime, Response) : 1.0f;
        auto Approach = [AnimationBlend](float Current, float Target) { return Current + (Target - Current) * AnimationBlend; };

        m_aCollapseAnim[Panel] = Approach(m_aCollapseAnim[Panel], m_aCollapsed[Panel] ? 0.0f : 1.0f);
        m_RenderingPanel = Panel;
        const float FullBodyHeight = PanelViewportHeight(Panel);
        const float BodyHeight = FullBodyHeight * m_aCollapseAnim[Panel];
        const bool PanelHovered = PointInRect(m_MousePos, Pos.x, Pos.y, TabWidth(Panel), HEADER_HEIGHT + BodyHeight);
        m_aPanelHoverAnim[Panel] = Approach(m_aPanelHoverAnim[Panel], PanelHovered ? 1.0f : 0.0f);
        ZZGlass::DrawPanelBlur(Graphics(),Pos.x,Pos.y,TabWidth(Panel),HEADER_HEIGHT+BodyHeight,Alpha);
        Graphics()->BlendNormal();
        Graphics()->TextureClear();
        Graphics()->DrawRect(Pos.x,Pos.y,TabWidth(Panel),HEADER_HEIGHT,MioReferenceUI::Header(Alpha),BodyHeight>.1f?IGraphics::CORNER_T:IGraphics::CORNER_ALL,g_Config.m_ClMioGuiRounded?g_Config.m_ClMioGuiRadius:0.f);
        MioReferenceUI::Aero(Graphics(),Pos.x,Pos.y,TabWidth(Panel),HEADER_HEIGHT,Alpha);

        DrawText(Pos.x+3.f,Pos.y+3.f,12.f,PanelData.m_pTitle,MioReferenceUI::Text(Alpha));
        // The header remains draggable and right-click collapsible. The Java
        // reference has no extra collapse button in its title strip.
        if(m_aCollapseAnim[Panel] <= 0.01f) { MioReferenceUI::Stroke(Graphics(),Pos.x,Pos.y,TabWidth(Panel),HEADER_HEIGHT+BodyHeight,1.f/m_UiScale,MioReferenceUI::Edge(Alpha)); m_RenderingPanel=-1; return; }

        Graphics()->ClipEnable((int)(Pos.x * m_UiScale), (int)((Pos.y + HEADER_HEIGHT) * m_UiScale), (int)(TabWidth(Panel) * m_UiScale), (int)((BodyHeight + 2.0f) * m_UiScale));

        if(Panel == NUM_PANELS - 1)
        {
                RenderSearchPanel(Pos, Alpha);
                Graphics()->ClipDisable();


                MioReferenceUI::Stroke(Graphics(),Pos.x,Pos.y,TabWidth(Panel),HEADER_HEIGHT+BodyHeight,1.f/m_UiScale,MioReferenceUI::Edge(Alpha));
                RenderPanelScrollbar(Panel, Pos, Alpha);
                m_RenderingPanel=-1;
                return;
        }

        const bool SearchActive = m_aSearchBuf[0] != '\0';

        float Y = Pos.y + HEADER_HEIGHT + BODY_PADDING - m_aPanelScroll[Panel];
        for(int RowIndex = 0; RowIndex < PanelData.m_NumRows; ++RowIndex)
        {
                const SRow &Row = PanelData.m_pRows[RowIndex];
                int &Value = RowVal(Row);
                const float Height = RowHeight(Row.m_Type);
                const bool Hovered = PointInRect(m_MousePos, Pos.x, Pos.y + HEADER_HEIGHT, TabWidth(Panel), PanelViewportHeight(Panel)) && PointInRect(m_MousePos, Pos.x + BODY_PADDING, Y, TabWidth(Panel) - BODY_PADDING * 2.0f, Height);
                m_aaRowHoverAnim[Panel][RowIndex] = Approach(m_aaRowHoverAnim[Panel][RowIndex], Hovered ? 1.0f : 0.0f);
                const float Hover = m_aaRowHoverAnim[Panel][RowIndex];
                if(Hovered) s_pUiHovered=&Row;
                const float Stagger=m_aCollapseAnim[Panel];

                const bool Matches = !SearchActive || ContainsNoCase(Row.m_pName, m_aSearchBuf);
                const float SearchDim = SearchActive ? (Matches ? 1.0f : 0.22f) : 1.0f;

                const float RowAlpha = Alpha * Stagger * SearchDim;

                if(g_Config.m_ClZzBetterTips && Hovered) {
                        m_AnyRowHovered = true;
                        s_Tooltip.HoverPanel = Panel;
                        s_Tooltip.HoverRow = RowIndex;
                }

                const float DrawY = Y;
                const float RowX = Pos.x + BODY_PADDING;
                const float RowW = TabWidth(Panel) - BODY_PADDING * 2.0f;
                const float Bottom=Pos.y+HEADER_HEIGHT+BodyHeight-BODY_PADDING;
                const float PaintH=std::clamp(Bottom-DrawY,0.f,Height);
                const int RowCorners=g_Config.m_ClMioGuiRounded && DrawY+Height>=Bottom-.01f?IGraphics::CORNER_B:0;
                const float RowRadius=std::max(0.f,float(g_Config.m_ClMioGuiRadius)-BODY_PADDING);

                if(Row.m_Type == ERowType::TOGGLE || Row.m_pValue==&CConfig::m_ClZzSpoofIdentity)
                {
                        const bool HasFlyout = HasFeatureFlyout(Panel, RowIndex);
                        bool IsOpen = (m_ExpandedPanel == Panel && m_ExpandedRow == RowIndex) || (m_PropertiesOpen && m_PropertiesPanel==Panel && m_PropertiesRow==RowIndex);

                        m_aaToggleAnim[Panel][RowIndex] = Approach(m_aaToggleAnim[Panel][RowIndex], Value ? 1.0f : 0.0f);
                        const float Toggle = m_aaToggleAnim[Panel][RowIndex];

                        auto Idle=MioReferenceUI::Body(RowAlpha),Active=MioReferenceUI::Active(RowAlpha);
                        Idle.r=std::min(1.f,Idle.r+.025f*Hover); Idle.g=std::min(1.f,Idle.g+.025f*Hover); Idle.b=std::min(1.f,Idle.b+.025f*Hover);
                        const float Filled=RowW*std::clamp(Toggle,0.f,1.f);
                        Graphics()->DrawRect(RowX+Filled,DrawY,RowW-Filled,PaintH,Idle,Filled<=.01f?RowCorners:(RowCorners&IGraphics::CORNER_BR),RowRadius);
                        Graphics()->DrawRect(RowX,DrawY,Filled,PaintH,Active,Filled>=RowW-.01f?RowCorners:(RowCorners&IGraphics::CORNER_BL),RowRadius);
                        if(HasFlyout) MioReferenceUI::Expand(Graphics(),RowX+RowW-12.f,DrawY+Height*.5f,IsOpen,m_UiScale,RowAlpha);
                        char Name[128];
                        str_copy(Name,Row.m_pName);
                        TextRender()->SetCustomFace(g_Config.m_TcCustomFont);
                        TextRender()->SetCustomFace(g_Config.m_TcCustomFont);
                        DrawText(RowX+3.f,DrawY+3.f-1.25f*Hover,12.f,Name,ZZThemeLerp(MioReferenceUI::Text(RowAlpha),MioReferenceUI::ActiveText(RowAlpha),Toggle));
		}
		else if(Row.m_Type == ERowType::ACTION)
                {
                    Graphics()->DrawRect(RowX, DrawY, RowW, PaintH, MioReferenceUI::Body(RowAlpha), RowCorners, RowRadius);
                    DrawText(RowX + 5.f, DrawY + 3.f-1.25f*Hover, 11.f, ConfigActionLabel(Row), MioReferenceUI::Text(RowAlpha));
                }
                else if(Row.m_Type == ERowType::MODE)
                {
                        Graphics()->DrawRect(RowX,DrawY,RowW,PaintH,MioReferenceUI::Body(RowAlpha),RowCorners,RowRadius);

                        char aModeLabel[64];
                        const char *pOpt = ModeOptionLabel(Row, Value, aModeLabel, sizeof(aModeLabel));
                        TextRender()->SetCustomFace(g_Config.m_TcCustomFont);
                        TextRender()->SetCustomFace(g_Config.m_TcCustomFont);
                        DrawText(RowX + 4.f, DrawY + 3.5f-1.25f*Hover, 12.f, Row.m_pName, MioReferenceUI::Text(RowAlpha),false,RowW*.36f);
                        DrawText(RowX + RowW - 6.f, DrawY + 3.5f-1.25f*Hover, 12.f, pOpt, MioReferenceUI::Text(RowAlpha), true,RowW*.56f);
                }
                else if(Row.m_Type == ERowType::KEYBIND)
                {
                        Graphics()->DrawRect(RowX,DrawY,RowW,PaintH,MioReferenceUI::Body(RowAlpha),RowCorners,RowRadius);

                        DrawText(RowX + 4.0f, DrawY + 3.5f-1.25f*Hover, 12.0f, Row.m_pName, MioReferenceUI::Text(RowAlpha),false,RowW*.35f);
                        const char *pKey = m_WaitingForBind ? "Press key..." : (Value ? Input()->KeyName(Value) : "None");
                        DrawText(RowX + RowW - 6.0f, DrawY + 3.5f-1.25f*Hover, 12.0f, pKey, MioReferenceUI::Text(RowAlpha), true);
                }
                else if(Row.m_Type == ERowType::SLIDER)
                {
                    Graphics()->DrawRect(RowX,DrawY,RowW,PaintH,MioReferenceUI::Body(RowAlpha),RowCorners,RowRadius);
                    Graphics()->DrawRect(RowX,DrawY,RowW*SliderFill(&Value,Row.m_Min,Row.m_Max,DeltaTime),Height-1.f/m_UiScale,MioReferenceUI::Header(RowAlpha).WithAlpha(.52f*RowAlpha),0,0);
                    char Buffer[32]; FormatRowSliderText(Row,Value,Buffer,sizeof(Buffer));
                    DrawText(RowX+4,DrawY+7.f-1.25f*Hover,11.5f,Row.m_pName,MioReferenceUI::Text(RowAlpha),false,RowW*.6f);
                    DrawText(RowX+RowW-6,DrawY+7.f-1.25f*Hover,11.5f,Buffer,MioReferenceUI::Text(RowAlpha),true,RowW*.30f);
                }

                bool IsExpanded = (m_ExpandedPanel == Panel && m_ExpandedRow == RowIndex);
                float ExpResp = 20.0f * (g_Config.m_ClZzAnimationSpeed / 100.0f);
                m_ExpandAnim[Panel][RowIndex] = SmoothValue(m_ExpandAnim[Panel][RowIndex], IsExpanded ? 1.0f : 0.0f, DeltaTime, ExpResp);
                float ExpandAnim = m_ExpandAnim[Panel][RowIndex];

                if (ExpandAnim > 0.01f) {
			SRow aSettings[32];
			int SettingCount = GetModuleSettings(Panel, RowIndex, aSettings);
			bool HasBind = GetToggleConfigName(Row) != nullptr;

                        if (SettingCount > 0 || HasBind) {
                                float SubStartY = Y + Height + 1.0f;
                                float SubAlpha = RowAlpha * ExpandAnim;

                                float SubTotalH = 0.0f;
                                for(int s=0; s<SettingCount; ++s) SubTotalH += SubCardHeight(aSettings[s]) + SUB_CARD_GAP;
                                if(HasBind) SubTotalH += BIND_CARD_HEIGHT + SUB_CARD_GAP;

                                float SubX = RowX + 2.0f;
                                float SubW = RowW - 4.0f;
                                float SubY = SubStartY;

                                ColorRGBA SubBg=MioReferenceUI::Settings(SubAlpha);
                                ColorRGBA SubBorder(0,0,0,0);
                                DrawShaderRoundRect(RowX, SubY, RowW, SubTotalH * ExpandAnim, SubBg, 0, 0.f, 0.f, SubBorder);

                                const float ClipTop=std::max(SubY,Pos.y+HEADER_HEIGHT);
                                const float ClipBottom=std::min(SubY+SubTotalH*ExpandAnim,Pos.y+HEADER_HEIGHT+BodyHeight);
                                Graphics()->ClipEnable(int(SubX*m_UiScale),int(ClipTop*m_UiScale),int(SubW*m_UiScale),int(std::max(0.f,ClipBottom-ClipTop)*m_UiScale));
                                for(int s = 0; s < SettingCount; ++s) {
                                        RenderSettingCard((const void*)&aSettings[s], SubX + 2.0f, SubY, SubW - 4.0f, SubAlpha);
                                        SubY += SubCardHeight(aSettings[s]) + SUB_CARD_GAP;
                                }
                                if (HasBind) {
                                        RenderBindCard(Panel, RowIndex, (const void*)&Row, SubX + 2.0f, SubY, SubW - 4.0f, SubAlpha);
                                        SubY += BIND_CARD_HEIGHT + SUB_CARD_GAP;
                                }
                                Graphics()->ClipEnable(int(Pos.x*m_UiScale),int((Pos.y+HEADER_HEIGHT)*m_UiScale),int(TabWidth(Panel)*m_UiScale),int((BodyHeight+2)*m_UiScale));
                                Y += SubTotalH * ExpandAnim;
                        }
                }

                Graphics()->DrawRect(RowX,Y+Height-1.f/m_UiScale,RowW,1.f/m_UiScale,MioReferenceUI::Divider(RowAlpha),0,0);
                Y += Height + ROW_GAP;
        }
        Graphics()->ClipDisable();
                MioReferenceUI::Stroke(Graphics(),Pos.x,Pos.y,TabWidth(Panel),HEADER_HEIGHT+BodyHeight,1.f/m_UiScale,MioReferenceUI::Edge(Alpha));
                RenderPanelScrollbar(Panel, Pos, Alpha);
                m_RenderingPanel=-1;

        // Tooltip reset / anim update / drawing is now handled by RenderClassicTooltip(),
        // which is called once AFTER the full panel loop so later panels can't draw over the tooltip.
}

void CZZClickGui::RenderClassicTooltip(float Alpha,float ScreenW,float ScreenH)
{
    if(!g_Config.m_ClZzBetterTips) { s_Tooltip.HasPosition=false; return; }
    const bool Hovered=m_AnyRowHovered && s_Tooltip.HoverPanel>=0 && s_Tooltip.HoverPanel<7;
    const float Dt=std::max(0.f,Client()->RenderFrameTime());
    if(Hovered)
    {
        s_Tooltip.LastPanel=s_Tooltip.HoverPanel; s_Tooltip.LastRow=s_Tooltip.HoverRow;
        s_Tooltip.Anim=1.f;
    }
    else s_Tooltip.Anim=std::max(0.f,s_Tooltip.Anim-Dt/.10f);
    if(s_Tooltip.Anim<=0 || s_Tooltip.LastPanel<0) { s_Tooltip.HasPosition=false; return; }
    const char *pDescription=GetFeatureDescription(s_Tooltip.LastPanel,s_Tooltip.LastRow);
    char Fallback[256];
    if(!pDescription)
    {
        str_format(Fallback,sizeof(Fallback),"%s: click to toggle or select; right-click to configure.",s_aPanels[s_Tooltip.LastPanel].m_pRows[s_Tooltip.LastRow].m_pName);
        pDescription=Fallback;
    }
    TextRender()->SetCustomFace(g_Config.m_TcCustomFont);
    const auto PreviousText=TextRender()->GetTextColor();
    const auto PreviousFlags=TextRender()->GetRenderFlags();
    TextRender()->TextColor(1,1,1,Alpha*s_Tooltip.Anim);
    TextRender()->SetRenderFlags(PreviousFlags|TEXT_RENDER_FLAG_ONE_TIME_USE);
    CTextCursor Cursor;
    Cursor.m_FontSize=11.f;
    Cursor.m_LineWidth=std::max(30.f,std::min(300.f,ScreenW-24.f));
    Cursor.SetPosition(vec2(0,0));
    STextContainerIndex Text;
    TextRender()->CreateTextContainer(Text,&Cursor,pDescription);
    const float W=std::min(Cursor.m_LineWidth,std::max(1.f,Cursor.m_LongestLineWidth))+8.f;
    const float H=std::max(11.f,Cursor.m_Y-Cursor.m_StartY+Cursor.m_AlignedFontSize)+8.f;
    const vec2 Target(std::clamp(m_MousePos.x+12.f,4.f,std::max(4.f,ScreenW-W-4.f)),std::clamp(m_MousePos.y+16.f,4.f,std::max(4.f,ScreenH-H-4.f)));
    s_Tooltip.Position=s_Tooltip.HasPosition?SmoothPosition(s_Tooltip.Position,Target,Dt,float(g_Config.m_ClMioGuiTipSpeed)):Target;
    s_Tooltip.HasPosition=true;
    const vec2 P=s_Tooltip.Position;
    Graphics()->DrawRect(P.x,P.y,W,H,ColorRGBA(0,0,0,.75f*Alpha*s_Tooltip.Anim),0,0);
    if(Text.Valid())
    {
        TextRender()->RenderTextContainer(Text,ColorRGBA(1,1,1,1),ColorRGBA(0,0,0,0),P.x+4.f,P.y+4.f);
        TextRender()->DeleteTextContainer(Text);
    }
    TextRender()->SetRenderFlags(PreviousFlags);
    TextRender()->TextColor(PreviousText);
}

void CZZClickGui::RenderSearchPanel(vec2 Pos,float Alpha)
{
    const int SearchPanel=NUM_PANELS-1;
    const float X=Pos.x+BODY_PADDING,W=TabWidth(SearchPanel)-2*BODY_PADDING;
    float Y=Pos.y+HEADER_HEIGHT+BODY_PADDING-m_aPanelScroll[SearchPanel];
    const float Bottom=Pos.y+HEADER_HEIGHT+PanelViewportHeight(SearchPanel)*m_aCollapseAnim[SearchPanel];
    Graphics()->DrawRect(X,Y,W,SEARCH_INPUT_HEIGHT+3,MioReferenceUI::Body(Alpha),0,0);
    char Buffer[80]; str_copy(Buffer,m_aSearchBuf[0]?m_aSearchBuf:"Search...");
    if(m_SearchFocused && fmodf(LocalTime(),1.f)<.5f) str_append(Buffer,"|");
    DrawText(X+3,Y+3,12,Buffer,MioReferenceUI::Text(Alpha));
    Graphics()->DrawRect(X,Y+SEARCH_INPUT_HEIGHT-1.f/m_UiScale,W,1.f/m_UiScale,MioReferenceUI::Divider(Alpha),0,0);
    Y+=SEARCH_INPUT_HEIGHT+3;
    if(m_NumSearchResults==0)
    {
        if(Bottom>Y) Graphics()->DrawRect(X,Y,W,Bottom-Y,MioReferenceUI::Body(Alpha),0,0);
        if(m_aSearchBuf[0]) DrawText(X+3,Y+3,12.f,"NoResults",MioReferenceUI::Text(Alpha));
        return;
    }
    for(int i=0;i<m_NumSearchResults;++i)
    {
        const int Panel=m_aSearchResultPanel[i],Index=m_aSearchResultRow[i];
        const auto &Row=s_aPanels[Panel].m_pRows[Index];
        const int Value=RowVal(Row);
        const float H=RowHeight(Row.m_Type);
        Graphics()->DrawRect(X,Y,W,H,Row.m_Type==ERowType::TOGGLE && Value?MioReferenceUI::Active(Alpha):MioReferenceUI::Body(Alpha),0,0);
        const bool Settings=HasFeatureFlyout(Panel,Index);
        if(Settings)
            MioReferenceUI::Expand(Graphics(),X+W-12,Y+H*.5f,(m_ExpandedPanel==Panel && m_ExpandedRow==Index)||(m_PropertiesOpen && m_PropertiesPanel==Panel && m_PropertiesRow==Index),m_UiScale,Alpha);
        DrawText(X+3,Y+3,12,Row.m_pName,MioReferenceUI::Text(Alpha));
        Graphics()->DrawRect(X,Y+H-1.f/m_UiScale,W,1.f/m_UiScale,MioReferenceUI::Divider(Alpha),0,0);
        if(PointInRect(m_MousePos,X,Y,W,H))
        {
            m_AnyRowHovered=true;
            s_Tooltip.HoverPanel=Panel; s_Tooltip.HoverRow=Index;
        }
        Y+=H+ROW_GAP;
    }
    if(Bottom>Y) Graphics()->DrawRect(X,Y,W,Bottom-Y,MioReferenceUI::Body(Alpha),0,0);
}

void CZZClickGui::RefreshSearchResults()
{
	UpdateGuiScaleRow();
    m_NumSearchResults = 0;
    if(m_aSearchBuf[0] == '\0') return;
    for(int p = 0; p < (int)std::size(s_aPanels) - 1 && m_NumSearchResults < MAX_SEARCH_RESULTS; ++p)
    {
        if(g_Config.m_ClZzClickGuiStyle == 0 && p == 3) continue;
        for(int r = 0; r < s_aPanels[p].m_NumRows && m_NumSearchResults < MAX_SEARCH_RESULTS; ++r)
        {
            if(ContainsNoCase(s_aPanels[p].m_pRows[r].m_pName, m_aSearchBuf))
            {
                m_aSearchResultPanel[m_NumSearchResults] = p;
                m_aSearchResultRow[m_NumSearchResults] = r;
                ++m_NumSearchResults;
            }
        }
    }
}

void CZZClickGui::HandleSearchPanelRightClick(vec2 Pos)
{
    const int Panel = NUM_PANELS - 1;
    float Y = Pos.y + HEADER_HEIGHT + BODY_PADDING - m_aPanelScroll[Panel];
    const float InputW = TabWidth(NUM_PANELS-1) - BODY_PADDING * 2.0f;
    Y += SEARCH_INPUT_HEIGHT + 3.0f;

    for(int i = 0; i < m_NumSearchResults; ++i)
    {
        const int Panel = m_aSearchResultPanel[i];
        const int RowIndex = m_aSearchResultRow[i];
        SRow &Row = s_aPanels[Panel].m_pRows[RowIndex];
        const float Height = RowHeight(Row.m_Type);
        if(PointInRect(m_MousePos, Pos.x + BODY_PADDING, Y, InputW, Height))
        {
            if (HasFeatureFlyout(Panel, RowIndex)) {
                if (m_ExpandedPanel == Panel && m_ExpandedRow == RowIndex) {
                    m_ExpandedPanel = -1;
                    m_ExpandedRow = -1;
                } else {
                    m_ExpandedPanel = Panel;
                    m_ExpandedRow = RowIndex;
                }
            }
            return;
        }
        Y += Height + ROW_GAP;
    }
}

void CZZClickGui::HandleSearchPanelClick(vec2 Pos)
{
    const int Panel = NUM_PANELS - 1;
    float Y = Pos.y + HEADER_HEIGHT + BODY_PADDING - m_aPanelScroll[Panel];
    const float InputX = Pos.x + BODY_PADDING;
    const float InputW = TabWidth(Panel) - BODY_PADDING * 2.0f;
    if(PointInRect(m_MousePos, InputX, Y, InputW, SEARCH_INPUT_HEIGHT))
    {
        m_SearchFocused = true;
        return;
    }
    m_SearchFocused = false;
    Y += SEARCH_INPUT_HEIGHT + 3.0f;

    for(int i = 0; i < m_NumSearchResults; ++i)
    {
        const int Panel = m_aSearchResultPanel[i];
        const int RowIndex = m_aSearchResultRow[i];
        SRow &Row = s_aPanels[Panel].m_pRows[RowIndex];
        const float Height = RowHeight(Row.m_Type);
        if(PointInRect(m_MousePos, Pos.x + BODY_PADDING, Y, TabWidth(Panel) - BODY_PADDING * 2.0f, Height))
        {
            if(Row.m_pExt == &s_ClientGuiStorage) { m_ExpandedPanel = Panel; m_ExpandedRow = RowIndex; return; }
            if(Row.m_pValue == &CConfig::m_ClZzHudEditorActive)
            {
                if(g_Config.m_ClZzHudEditorActive) ExitHudEditor(true);
                else EnterHudEditor();
                return;
            }
            int &Value = RowVal(Row);
            if(Row.m_Type == ERowType::ACTION) { RunConfigAction(GameClient(), Row.m_Min); return; }
            else if(Row.m_Type == ERowType::TOGGLE) {
                Value = Value ? 0 : 1;
            }
            else if(Row.m_Type == ERowType::MODE) { Value = (Value + 1) % Row.m_NumOptions; if(Row.m_pValue == &CConfig::m_ClZzTheme) GameClient()->ApplyZZTheme(); }
            else if(Row.m_Type == ERowType::KEYBIND) m_WaitingForBind = true;
            else if(Row.m_Type == ERowType::SLIDER)
            {
                m_DragSearchSliderIndex = i;
                const float TrackX = Pos.x + BODY_PADDING + 5.0f; const float TrackW = TabWidth(Panel) - BODY_PADDING * 2.0f - 10.0f;
                const float Percent = std::clamp((m_MousePos.x - TrackX) / TrackW, 0.0f, 1.0f);
                int NewValue = Row.m_Min + (int)std::round((Percent * (Row.m_Max - Row.m_Min)) / Row.m_Step) * Row.m_Step;
                Value = std::clamp(NewValue, Row.m_Min, Row.m_Max);
                if(Row.m_pValue == &CConfig::m_ClZzClassicGuiScale)
                {
                    m_ScaleDragStartVal = Value;
                    m_ScaleDragStartNativeX = Input()->NativeMousePos().x;
                    m_ScaleDragStartTrackW = TrackW * m_UiScale;
                }
            }
            return;
        }
        Y += Height + ROW_GAP;
    }
}

int CZZClickGui::FindKeyForBind(const char *pBindCmd) const
{
    if(!pBindCmd || !pBindCmd[0]) return 0;
    for(int Key = KEY_FIRST; Key < KEY_LAST; ++Key)
    {
        const char *pBound = GameClient()->m_Binds.Get(Key, 0);
        if(pBound && pBound[0] && str_comp(pBound, pBindCmd) == 0)
            return Key;
    }
    return 0;
}

void CZZClickGui::RenderHudFlyout(float Alpha)
{
    static bool WasOpen=false;
    static int LastSelected=-1;
    if(s_HudFlyout.Open && (!WasOpen || LastSelected!=m_SelectedHudElement)) ++s_FillEpoch;
    WasOpen=s_HudFlyout.Open; LastSelected=m_SelectedHudElement;
    const SZZThemePalette &Palette = m_RenderPalette;
    const float GlassAlpha = std::clamp(g_Config.m_ClZzClickGuiGlassAlpha / 100.0f, 0.10f, 1.0f);

    if(!s_HudFlyout.Open && s_HudFlyout.Anim <= 0.001f) return;

    const float DeltaTime = std::max(Client()->RenderFrameTime(), 0.0f);
    const float SpeedScale = g_Config.m_ClZzAnimationSpeed / 100.0f;
    s_HudFlyout.Anim = g_Config.m_ClZzClickGuiAnimations ? MioReferenceUI::Fade(s_HudFlyout.Anim,s_HudFlyout.Open,DeltaTime) : (s_HudFlyout.Open?1.f:0.f);
    const float Ease = s_HudFlyout.Anim * s_HudFlyout.Anim * (3.0f - 2.0f * s_HudFlyout.Anim);
    const float DrawAlpha = Alpha * Ease;
    vec2 Pos = s_HudFlyout.Pos;
    // Fade without changing the stored position or interactive bounds.

    if(s_HudFlyout.Panel == -2)
    {
        if(m_SelectedHudElement<0 || m_SelectedHudElement>=m_NumHudElements) return;
        auto &Hud=m_aHudElements[m_SelectedHudElement];
        const auto R=MioHud::Properties(Graphics()->ScreenWidth(),Graphics()->ScreenHeight(),Pos.x,Pos.y);
        const float S=R.m_Scale, X=R.m_X, Y0=R.m_Y, W=R.m_W;
        s_HudFlyout.Pos=vec2(X,Y0);
        ZZGlass::DrawPanelBlur(Graphics(),X,Y0,W,R.m_H,DrawAlpha);
        MioReferenceUI::Window(Graphics(),X,Y0,W,R.m_H,21*S,1,DrawAlpha);
        DrawText(X+3*S,Y0+3*S,12*S,HudElementTypeName(Hud.m_Type),MioReferenceUI::Text(DrawAlpha),false,W-26*S);
        DrawText(X+W-12*S,Y0+3*S,12*S,"x",MioReferenceUI::Text(DrawAlpha));
        const bool Held=Input()->KeyIsPressed(KEY_MOUSE_1);
        const vec2 HitMouse=s_HudFlyout.PendingClick && !Held?s_HudFlyout.ClickPos:m_MousePos;
        const bool Pressed=s_HudFlyout.Open && (Held || s_HudFlyout.PendingClick) && !m_ColorPickerOpen && g_Config.m_ClZzHudEditorActive;
        if(!Input()->KeyIsPressed(KEY_MOUSE_1)) { m_FlyoutConsumedClick=false; s_HudFlyout.DragSliderIndex=-1; }
        if(Pressed && !m_FlyoutConsumedClick && PointInRect(HitMouse,X+W-20*S,Y0,20*S,21*S))
        {
            s_HudFlyout.Open=false; m_FlyoutConsumedClick=true;
            s_HudTextInput.Deactivate(); m_EditingHudText=false; SaveHudLayout();
        }
        const float RowX=X+4*S,RowW=W-8*S;
        float Y=Y0+22*S;
        const auto Divider=[&](float At) { Graphics()->DrawRect(X+1,At,W-2,1,MioReferenceUI::Divider(DrawAlpha),0,0); };
        const auto ColorRow=[&](const char *pLabel,int &Packed,bool Background) {
            DrawText(RowX,Y+3*S,11*S,pLabel,MioReferenceUI::Text(DrawAlpha),false,RowW*.60f);
            const ColorRGBA Preview=Packed==-2?color_cast<ColorRGBA>(ColorHSLA(fmodf(LocalTime()*.15f,1.f),.8f,.6f)):
                Packed==-1?(Background?MioReferenceUI::Body(1):MioReferenceUI::Text(1)):color_cast<ColorRGBA>(ColorHSLA(Packed));
            Graphics()->DrawRect(X+W-20*S,Y+4*S,12*S,12*S,Preview.WithAlpha(DrawAlpha),0,0);
            DrawText(X+W-26*S,Y+3*S,10*S,Packed==-2?"Rainbow":Packed==-1?"Theme":"Custom",MioReferenceUI::Text(DrawAlpha),true);
            if(Pressed && !m_FlyoutConsumedClick && PointInRect(HitMouse,X+W-22*S,Y,22*S,20*S))
            {
                m_pColorPickerTarget=&Packed; m_ColorPickerOpen=true;
                m_ColorPickerPos=vec2(X+W+2,Y0); m_FlyoutConsumedClick=true;
            }
            else if(Pressed && !m_FlyoutConsumedClick && PointInRect(HitMouse,X+W-84*S,Y,62*S,20*S))
            {
                Packed=Packed==-2?-1:-2; m_FlyoutConsumedClick=true;
            }
            Y+=20*S; Divider(Y-1);
        };
        ColorRow("Text color",Hud.m_Color,false);
        ColorRow("Background",Hud.m_BgColor,true);
        const auto Slider=[&](const char *pLabel,float Value,float Min,float Max,int Id) {
            const void *pKey=Id==101?static_cast<const void *>(&Hud.m_BgAlpha):Id==102?static_cast<const void *>(&Hud.m_Scale):Id==103?static_cast<const void *>(&Hud.m_X):static_cast<const void *>(&Hud.m_Y);
            if(Pressed && !m_FlyoutConsumedClick && PointInRect(HitMouse,RowX,Y,RowW,26*S))
            {
                s_HudFlyout.DragSliderIndex=Id; m_FlyoutConsumedClick=true;
            }
            if(Pressed && s_HudFlyout.DragSliderIndex==Id)
                Value=Min+std::clamp((HitMouse.x-RowX)/RowW,0.f,1.f)*(Max-Min);
            const float T=SmoothSlider(pKey,std::clamp((Value-Min)/(Max-Min),0.f,1.f),DeltaTime);
            Graphics()->DrawRect(RowX,Y,RowW*T,26*S-1,MioReferenceUI::Control(DrawAlpha),0,0);
            DrawText(RowX+3*S,Y+7*S,11*S,pLabel,MioReferenceUI::Text(DrawAlpha),false,RowW*.60f);
            char Buffer[24]; str_format(Buffer,sizeof(Buffer),"%.0f%%",Value);
            DrawText(RowX+RowW-3*S,Y+7*S,11*S,Buffer,MioReferenceUI::Text(DrawAlpha),true,RowW*.30f);
            Y+=26*S; Divider(Y-1);
            return Value;
        };
        Hud.m_BgAlpha=int(std::round(Slider("Background opacity",Hud.m_BgAlpha,0,100,101)));
        Hud.m_Scale=Slider("Scale",Hud.m_Scale,50,300,102);
        Hud.m_X=Slider("Position X",Hud.m_X,0,100,103);
        Hud.m_Y=Slider("Position Y",Hud.m_Y,0,100,104);
        if(Hud.m_Type == 24)
        {
            DrawText(RowX,Y+3*S,11*S,"Style",MioReferenceUI::Text(DrawAlpha));
            DrawText(RowX+RowW,Y+3*S,11*S,s_apWatermarkStyles[g_Config.m_ClZzWatermarkStyle],MioReferenceUI::Text(DrawAlpha),true);
            if(Pressed && !m_FlyoutConsumedClick && PointInRect(HitMouse,RowX,Y,RowW,20*S))
            { g_Config.m_ClZzWatermarkStyle ^= 1; m_FlyoutConsumedClick=true; }
            Y+=20*S;
            DrawText(RowX,Y+3*S,11*S,g_Config.m_ClZzWatermarkRainbow?"Rainbow: On":"Rainbow: Off",MioReferenceUI::Text(DrawAlpha));
            if(Pressed && !m_FlyoutConsumedClick && PointInRect(HitMouse,RowX,Y,RowW,20*S))
            { g_Config.m_ClZzWatermarkRainbow ^= 1; m_FlyoutConsumedClick=true; }
            Y+=22*S;
        }
        else
        {
        DrawText(RowX,Y+2*S,10*S,"Text / {name} {fps} {ping} {time}",MioReferenceUI::Text(DrawAlpha));
        Y+=18*S;
        const bool TextHover=PointInRect(HitMouse,RowX,Y,RowW,22*S);
        MioReferenceUI::Stroke(Graphics(),RowX,Y,RowW,22*S,1,MioReferenceUI::Edge(DrawAlpha));
        if(Pressed && TextHover && !m_FlyoutConsumedClick)
        {
            m_EditingHudText=true;
            s_HudTextInput.SetBuffer(Hud.m_aText,sizeof(Hud.m_aText));
            s_HudTextInput.SetEmptyText(HudElementTypeName(Hud.m_Type));
            s_HudTextInput.Activate(EInputPriority::UI);
            s_HudTextInput.SetCursorOffset(str_length(Hud.m_aText));
            m_FlyoutConsumedClick=true;
        }
        if(m_EditingHudText)
        {
            CUIRect TextRect={RowX+3*S,Y+3*S,RowW-6*S,18*S};
            TextRender()->SetCustomFace(g_Config.m_TcCustomFont);
            TextRender()->TextColor(MioReferenceUI::Text(DrawAlpha));
            s_HudTextInput.Render(&TextRect,14*S,TEXTALIGN_ML,false,TextRect.w,0);
            TextRender()->SetCustomFace(g_Config.m_TcCustomFont);
        }
        else
        {
            Graphics()->ClipEnable(int(RowX),int(Y),int(RowW),int(22*S));
            DrawText(RowX+3*S,Y+3*S,11*S,Hud.m_aText[0]?Hud.m_aText:HudElementTypeName(Hud.m_Type),MioReferenceUI::Text(DrawAlpha));
            Graphics()->ClipDisable();
        }
        Y+=24*S;
        }
        DrawText(RowX,Y+3*S,11*S,"Delete element",MioReferenceUI::Text(DrawAlpha));
        if(Pressed && !m_FlyoutConsumedClick && PointInRect(HitMouse,RowX,Y,RowW,20*S))
        {
            s_HudTextInput.Deactivate(); m_EditingHudText=false;
            m_ColorPickerOpen=false; m_pColorPickerTarget=nullptr;
            if(Hud.m_Type==25) g_Config.m_ClZzShowActiveList=0;
            if(Hud.m_Type==24) g_Config.m_ClZzShowWatermark=0;
            for(int i=m_SelectedHudElement;i<m_NumHudElements-1;++i) m_aHudElements[i]=m_aHudElements[i+1];
            --m_NumHudElements; m_SelectedHudElement=-1;
            s_HudFlyout.Open=false; m_FlyoutConsumedClick=true; SaveHudLayout();
        }
        MioReferenceUI::Stroke(Graphics(),X,Y0,W,R.m_H,1,MioReferenceUI::Edge(DrawAlpha));
        if(s_HudFlyout.PendingClick) SaveHudLayout();
        s_HudFlyout.PendingClick=false;
        if(!Held) { m_FlyoutConsumedClick=false; s_HudFlyout.DragSliderIndex=-1; }
        return;
    }

}

void CZZClickGui::UpdateSlider(int Panel, int RowIndex)
{
    SRow &Row = s_aPanels[Panel].m_pRows[RowIndex]; if(Row.m_Type != ERowType::SLIDER) return;
    if(Row.m_pValue == &CConfig::m_ClZzClassicGuiScale)
    {
        const vec2 NativeMouse = Input()->NativeMousePos();
        const float DeltaX = NativeMouse.x - m_ScaleDragStartNativeX;
        const float TrackW = std::max(1.0f, m_ScaleDragStartTrackW);
        const float DeltaPercent = DeltaX / TrackW;
        const int Step = std::max(1, Row.m_Step);
        int Value = m_ScaleDragStartVal + (int)std::round((DeltaPercent * (Row.m_Max - Row.m_Min)) / Step) * Step;
        g_Config.m_ClZzClassicGuiScale = std::clamp(Value, Row.m_Min, Row.m_Max);
        return;
    }
    const float TrackX = m_aPanelRenderPos[Panel].x + BODY_PADDING + 5.0f;
    const float TrackW = std::max(1.0f, TabWidth(Panel) - BODY_PADDING * 2.0f - 10.0f);
    const float Percent = std::clamp((m_MousePos.x - TrackX) / TrackW, 0.0f, 1.0f);
    const int Step = std::max(1, Row.m_Step);
    int Value = Row.m_Min + (int)std::round((Percent * (Row.m_Max - Row.m_Min)) / Step) * Step;
    RowVal(Row) = std::clamp(Value, Row.m_Min, Row.m_Max);
}

void CZZClickGui::SetPickerHsv(float Hue, float Saturation, float Value)
{
	if(!m_pColorPickerTarget)
		return;
	m_PickerHue = std::clamp(Hue, 0.f, .9999f);
	m_PickerSaturation = std::clamp(Saturation, 0.f, 1.f);
	m_PickerValue = std::clamp(Value, 0.f, 1.f);
	*m_pColorPickerTarget = color_cast<ColorHSLA>(ColorHSVA(m_PickerHue, m_PickerSaturation, m_PickerValue)).Pack(false);
	m_pPickerLastTarget = m_pColorPickerTarget;
	m_PickerLastPacked = *m_pColorPickerTarget;
	if(m_pColorPickerTarget == &g_Config.m_ClZzEspColor)
		g_Config.m_ClZzEspRainbow = 0;
	if(m_pColorPickerTarget == &g_Config.m_ClZzWeaponGlowColor)
		g_Config.m_ClZzWeaponGlowRainbow = 0;
}

void CZZClickGui::RenderColorPickerFlyout(float Alpha)
{
    if(!m_ColorPickerOpen || !m_pColorPickerTarget) return;
    const int Packed = std::max(0, *m_pColorPickerTarget);
    if(m_pPickerLastTarget != m_pColorPickerTarget || m_PickerLastPacked != Packed)
    {
	    const auto Hsv = color_cast<ColorHSVA>(ColorHSLA(Packed));
	    m_PickerHue = Hsv.h;
	    m_PickerSaturation = Hsv.s;
	    m_PickerValue = Hsv.v;
	    m_pPickerLastTarget = m_pColorPickerTarget;
	    m_PickerLastPacked = Packed;
    }
    const float ScreenW = Graphics()->ScreenWidth() / m_UiScale, ScreenH = Graphics()->ScreenHeight() / m_UiScale;
    m_PickerScale = 1.f;
    if(!g_Config.m_ClZzHudEditorActive && g_Config.m_ClZzClickGuiStyle == 0 && m_ExpandedPanel >= 0) {
        const vec2 Tab = m_aPanelRenderPos[m_ExpandedPanel];
        m_PickerScale = std::min(1.f, (TabWidth(m_ExpandedPanel) - 16.f) / 252.f);
        m_ColorPickerPos = vec2(Tab.x + 8.f, std::max(8.f, Tab.y + HEADER_HEIGHT + 6.f));
    } else if(!g_Config.m_ClZzHudEditorActive && g_Config.m_ClZzClickGuiStyle == 1) {
        m_ColorPickerPos.x = std::clamp(m_ColorPickerPos.x, m_ModernWinPos.x + 232.f, m_ModernWinPos.x + 920.f - 264.f);
        m_ColorPickerPos.y = std::clamp(m_ColorPickerPos.y, m_ModernWinPos.y + 70.f, m_ModernWinPos.y + 600.f - 258.f);
    }
    m_ColorPickerPos.x = std::clamp(m_ColorPickerPos.x, 8.f, std::max(8.f, ScreenW - 252.f * m_PickerScale - 8.f));
    m_ColorPickerPos.y = std::clamp(m_ColorPickerPos.y, 8.f, std::max(8.f, ScreenH - 246.f * m_PickerScale - 8.f));
    const vec2 P = m_ColorPickerPos / m_PickerScale;
    const vec2 Mouse = m_MousePos / m_PickerScale;
    float Saved[4];
    Graphics()->GetScreen(&Saved[0], &Saved[1], &Saved[2], &Saved[3]);
    Graphics()->MapScreen(Saved[0] / m_PickerScale, Saved[1] / m_PickerScale, Saved[2] / m_PickerScale, Saved[3] / m_PickerScale);
    const bool Held = Input()->KeyIsPressed(KEY_MOUSE_1);
    if(!Held)
	    m_DraggingSV = m_DraggingHue = false;
    if(Held && (m_DraggingSV || m_DraggingHue))
    {
	    if(m_DraggingSV)
	    {
		    m_PickerSaturation = std::clamp((Mouse.x - P.x - 14.f) / 202.f, 0.f, 1.f);
		    m_PickerValue = 1.f - std::clamp((Mouse.y - P.y - 46.f) / 148.f, 0.f, 1.f);
	    }
	    if(m_DraggingHue)
		    m_PickerHue = std::clamp((Mouse.y - P.y - 46.f) / 148.f, 0.f, .9999f);
	    SetPickerHsv(m_PickerHue, m_PickerSaturation, m_PickerValue);
    }
    const auto Preview = color_cast<ColorRGBA>(ColorHSVA(m_PickerHue, m_PickerSaturation, m_PickerValue));
    ZZGlass::DrawPanelBlur(Graphics(),P.x,P.y,252,246,Alpha);
    MioReferenceUI::Window(Graphics(),P.x,P.y,252,246,30,1.f/m_UiScale,Alpha);
    DrawText(P.x + 14, P.y + 13, 14, "Color", m_RenderPalette.m_Text.WithAlpha(Alpha));
    Graphics()->DrawRect(P.x + 210, P.y + 12, 26, 22, Preview.WithAlpha(Alpha), IGraphics::CORNER_ALL, 5);
    const auto Hue = color_cast<ColorRGBA>(ColorHSVA(m_PickerHue, 1, 1));
    Graphics()->DrawRect4(P.x + 14, P.y + 46, 202, 148, ColorRGBA(1, 1, 1, Alpha), Hue.WithAlpha(Alpha), ColorRGBA(1, 1, 1, Alpha), Hue.WithAlpha(Alpha), 0, 0);
    Graphics()->DrawRect4(P.x + 14, P.y + 46, 202, 148, ColorRGBA(0, 0, 0, 0), ColorRGBA(0, 0, 0, 0), ColorRGBA(0, 0, 0, Alpha), ColorRGBA(0, 0, 0, Alpha), 0, 0);
    for(int i = 0; i < 6; ++i)
    {
	    const auto A = color_cast<ColorRGBA>(ColorHSVA(i / 6.f, 1, 1)), B = color_cast<ColorRGBA>(ColorHSVA((i + 1) / 6.f, 1, 1));
	    Graphics()->DrawRect4(P.x + 226, P.y + 46 + i * 148.f / 6, 12, 148.f / 6, A.WithAlpha(Alpha), A.WithAlpha(Alpha), B.WithAlpha(Alpha), B.WithAlpha(Alpha), 0, 0);
    }
    const float X = P.x + 14 + m_PickerSaturation * 202, Y = P.y + 46 + (1 - m_PickerValue) * 148;
    Graphics()->DrawRect(X - 4, Y - 4, 8, 8, ColorRGBA(0, 0, 0, Alpha), IGraphics::CORNER_ALL, 4);
    Graphics()->DrawRect(X - 3, Y - 3, 6, 6, ColorRGBA(1, 1, 1, Alpha), IGraphics::CORNER_ALL, 3);
    Graphics()->DrawRect(P.x + 222, P.y + 44 + m_PickerHue * 148, 20, 4, ColorRGBA(1, 1, 1, Alpha), IGraphics::CORNER_ALL, 2);
    char Hex[48];
    str_format(Hex, sizeof(Hex), "#%02X%02X%02X   Drag to pick", round_to_int(Preview.r * 255), round_to_int(Preview.g * 255), round_to_int(Preview.b * 255));
    DrawText(P.x + 14, P.y + 209, 12, Hex, m_RenderPalette.m_Text.WithAlpha(Alpha));
    Graphics()->MapScreen(Saved[0], Saved[1], Saved[2], Saved[3]);
}

void CZZClickGui::HandleColorPickerMouseDown()
{
	if(!m_pColorPickerTarget)
		return;
	const vec2 P = m_ColorPickerPos / m_PickerScale;
    const vec2 Mouse = m_MousePos / m_PickerScale;
	m_DraggingSV = PointInRect(Mouse, P.x + 14, P.y + 46, 202, 148);
	m_DraggingHue = PointInRect(Mouse, P.x + 222, P.y + 42, 20, 156);
	if(!PointInRect(Mouse, P.x, P.y, 252, 246))
	{
		m_ColorPickerOpen = false;
		m_pPickerLastTarget = nullptr;
		m_DraggingSV = m_DraggingHue = false;
	}
}

void CZZClickGui::HandleMouseDown()
{
    UiSound(GameClient(),1);
    if(g_Config.m_ClZzClickGuiStyle == 1) { HandleModernClick(); return; }

    if(m_ColorPickerOpen) { HandleColorPickerMouseDown(); return; }
    if(HandleModulePropertiesClick()) return;
    if(s_HudFlyout.Open && s_HudFlyout.Anim > 0.5f)
    {
        const SRow *pSubs = nullptr; int SubCount = 0;
        GetSubRows(s_HudFlyout.Panel, s_HudFlyout.Row, &pSubs, &SubCount);
        const float Padding = 12.0f; const float FlyoutW = 210.0f;

        const float Ease = s_HudFlyout.Anim * s_HudFlyout.Anim * (3.0f - 2.0f * s_HudFlyout.Anim);
        vec2 FlyoutPos = s_HudFlyout.Pos;
        FlyoutPos.x += (1.0f - Ease) * 24.0f;

        float BodyH = Padding * 2.0f;
        for(int i = 0; i < SubCount; i++) BodyH += RowHeight(pSubs[i].m_Type) + ROW_GAP;

        bool ClickedInsideFlyout = PointInRect(m_MousePos, FlyoutPos.x, FlyoutPos.y, FlyoutW, BodyH);

        if(ClickedInsideFlyout)
        {
            float Y = FlyoutPos.y + Padding;
            for(int i = 0; i < SubCount; i++)
            {
                const SRow &Row = pSubs[i]; const float Height = RowHeight(Row.m_Type);
                if(PointInRect(m_MousePos, FlyoutPos.x + Padding, Y, FlyoutW - Padding * 2.0f, Height))
                {
                    int &Value = RowVal(Row);
                    if(Row.m_Type == ERowType::TOGGLE) Value = Value ? 0 : 1;
                    else if(Row.m_Type == ERowType::SLIDER) {
                        s_HudFlyout.DragSliderIndex = i;
                        const float TrackX = FlyoutPos.x + Padding + 5.0f; const float TrackW = FlyoutW - Padding * 2.0f - 10.0f;
                        const float Percent = std::clamp((m_MousePos.x - TrackX) / TrackW, 0.0f, 1.0f);
                        Value = Row.m_Min + (int)std::round((Percent * (Row.m_Max - Row.m_Min)) / Row.m_Step) * Row.m_Step;
                        RowVal(Row) = std::clamp(Value, Row.m_Min, Row.m_Max);
                    }
                    else if(Row.m_Type == ERowType::MODE) Value = (Value + 1) % Row.m_NumOptions;
                    return;
                }
                Y += Height + ROW_GAP;
            }
            return;
        }
        else
        {
            s_HudFlyout.Open = false;
            return;
        }
    }

    m_SearchFocused = false;

    int Order[NUM_PANELS];
    std::iota(std::begin(Order), std::end(Order), 0);
    std::sort(std::begin(Order), std::end(Order), [this](int A, int B) { return m_aZOrder[A] > m_aZOrder[B]; });

    for(int Index = 0; Index < NUM_PANELS; ++Index)
    {
        const int Panel = Order[Index];
        if(Panel == 3) continue;
        const vec2 Pos = m_aPanelRenderPos[Panel];
        if(PointInRect(m_MousePos, Pos.x, Pos.y, TabWidth(Panel), HEADER_HEIGHT)) {
            BringToFront(Panel);
            if(m_MousePos.x >= Pos.x + TabWidth(Panel) - 38.0f) m_aCollapsed[Panel] = !m_aCollapsed[Panel];
            else { m_DraggingPanel = true; m_DragPanel = Panel; m_DragOffset = m_MousePos - Pos; }
            return;
        }

        if(m_aCollapsed[Panel]) continue;

        if(PointInRect(m_MousePos, Pos.x, Pos.y + HEADER_HEIGHT, TabWidth(Panel), PanelViewportHeight(Panel)))
        {
            BringToFront(Panel);
            if(m_MousePos.x >= Pos.x + TabWidth(Panel) - 8.f && PanelBodyHeight(Panel) > PanelViewportHeight(Panel)) { m_DragScrollPanel = Panel; return; }
            if(Panel == NUM_PANELS - 1) { HandleSearchPanelClick(Pos); return; }
            float Y = Pos.y + HEADER_HEIGHT + BODY_PADDING - m_aPanelScroll[Panel];
            for(int RowIndex = 0; RowIndex < s_aPanels[Panel].m_NumRows; ++RowIndex)
            {
                SRow &Row = s_aPanels[Panel].m_pRows[RowIndex];
                int &Value = RowVal(Row);
                const float Height = RowHeight(Row.m_Type);

                float RowHitboxH = Height;
                if (m_ExpandAnim[Panel][RowIndex] > 0.01f) {
			SRow aSettings[32];
			int SettingCount = GetModuleSettings(Panel, RowIndex, aSettings);
			bool HasBind = GetToggleConfigName(Row) != nullptr;
			if(SettingCount > 0 || HasBind)
			{
				float SubH = 0.0f;
				for(int s = 0; s < SettingCount; ++s)
					SubH += SubCardHeight(aSettings[s]) + SUB_CARD_GAP;
				if(HasBind)
					SubH += BIND_CARD_HEIGHT + SUB_CARD_GAP;
				RowHitboxH += SubH * m_ExpandAnim[Panel][RowIndex];
			}
		}

                // 1. Click directly on main row header
                if(PointInRect(m_MousePos, Pos.x + BODY_PADDING, Y, TabWidth(Panel) - BODY_PADDING * 2.0f, Height)) {
                    bool HasFlyout = HasFeatureFlyout(Panel, RowIndex);
                    if(HasFlyout && m_MousePos.x >= Pos.x + TabWidth(Panel) - BODY_PADDING - 28.0f) {
                        if(m_ExpandedPanel == Panel && m_ExpandedRow == RowIndex) {
                            m_ExpandedPanel = -1;
                            m_ExpandedRow = -1;
                        } else {
                            m_ExpandedPanel = Panel;
                            m_ExpandedRow = RowIndex;
                        }
                        return;
                    }

                    if(Row.m_pValue==&CConfig::m_ClZzSpoofIdentity) { m_ExpandedPanel=Panel; m_ExpandedRow=RowIndex; return; }
                    if(Row.m_pExt == &s_ClientGuiStorage) { m_ExpandedPanel = Panel; m_ExpandedRow = RowIndex; return; }
            if(Row.m_pValue == &CConfig::m_ClZzHudEditorActive) {
                        if(g_Config.m_ClZzHudEditorActive) ExitHudEditor(true);
                        else EnterHudEditor();
                        return;
                    }

                    if(Row.m_Type == ERowType::ACTION) { RunConfigAction(GameClient(), Row.m_Min); return; }
            else if(Row.m_Type == ERowType::TOGGLE) {
                        Value = Value ? 0 : 1;
                    } else if(Row.m_Type == ERowType::MODE) {
                        Value = (Value + 1) % Row.m_NumOptions;
                        if(Row.m_pValue == &CConfig::m_ClZzTheme) GameClient()->ApplyZZTheme();
                    } else if(Row.m_Type == ERowType::KEYBIND) {
                        m_WaitingForBind = true;
                    } else if(Row.m_Type == ERowType::SLIDER) {
                        m_DragSliderPanel = Panel; m_DragSliderRow = RowIndex;
                        if(Row.m_pValue == &CConfig::m_ClZzClassicGuiScale)
                        {
                            const float TrackX = m_aPanelRenderPos[Panel].x + BODY_PADDING + 5.0f;
                            const float TrackW = std::max(1.0f, TabWidth(Panel) - BODY_PADDING * 2.0f - 10.0f);
                            const float Percent = std::clamp((m_MousePos.x - TrackX) / TrackW, 0.0f, 1.0f);
                            const int Step = std::max(1, Row.m_Step);
                            int InitialVal = Row.m_Min + (int)std::round((Percent * (Row.m_Max - Row.m_Min)) / Step) * Step;
                            g_Config.m_ClZzClassicGuiScale = std::clamp(InitialVal, Row.m_Min, Row.m_Max);
                            m_ScaleDragStartVal = g_Config.m_ClZzClassicGuiScale;
                            m_ScaleDragStartNativeX = Input()->NativeMousePos().x;
                            m_ScaleDragStartTrackW = TrackW * m_UiScale;
                        }
                        else
                        {
                            UpdateSlider(Panel, RowIndex);
                        }
                    }
                    return;
                }

                // 2. Click inside expanded sub-settings
                if(m_ExpandAnim[Panel][RowIndex] > 0.1f && m_MousePos.y>=Y+Height && m_MousePos.y<Y+RowHitboxH) {
			SRow aSettings[32];
			int SettingCount = GetModuleSettings(Panel, RowIndex, aSettings);
			bool HasBind = GetToggleConfigName(Row) != nullptr;

			float SubY = Y + Height + 1.0f;
			float SubX = Pos.x + BODY_PADDING + 4.0f;
			float SubW = TabWidth(Panel) - BODY_PADDING * 2.0f - 8.0f;

			for(int i = 0; i < SettingCount; ++i)
			{
				float H = SubCardHeight(aSettings[i]);
				if(PointInRect(m_MousePos, SubX, SubY, SubW, H))
				{
					int &SubVal = RowVal(aSettings[i]);
                    if(aSettings[i].m_Type == ERowType::TEXT)
                    {
                        s_EditingSpammerText = true;
                        s_pModuleTextInput = &ModuleTextInput(aSettings[i]);
                        s_pModuleTextInput->Activate(EInputPriority::UI);
                        s_pModuleTextInput->SetCursorOffset(str_length(s_pModuleTextInput->GetString()));
                        return;
                    }
                    if(aSettings[i].m_Type==ERowType::GROUP) { ToggleUiGroup(aSettings[i].m_Min); return; }
                    if(aSettings[i].m_Type==ERowType::KEYBIND) { s_pFlyKeyCapture=&SubVal; return; }
					if(aSettings[i].m_Type == ERowType::TOGGLE)
						SubVal = SubVal ? 0 : 1;
					else if(aSettings[i].m_Type == ERowType::MODE)
						SubVal = (SubVal + 1) % aSettings[i].m_NumOptions;
					else if(aSettings[i].m_Type == ERowType::COLOR)
					{
						if(m_MousePos.y < SubY + 20.f) s_pInlineColor = s_pInlineColor == &SubVal ? nullptr : &SubVal;
						if(aSettings[i].m_pValue == &CConfig::m_ClZzEspColor)
							g_Config.m_ClZzEspRainbow = 0;
						if(aSettings[i].m_pValue == &CConfig::m_ClZzWeaponGlowColor)
							g_Config.m_ClZzWeaponGlowRainbow = 0;
					}
					else if(aSettings[i].m_Type == ERowType::SLIDER)
					{
						m_pDragSettingValue = &SubVal;
						m_DragSettingMin = aSettings[i].m_Min;
						m_DragSettingMax = aSettings[i].m_Max;
						m_DragSettingStep = aSettings[i].m_Step;
						m_DragSettingTrackX = SubX;
						m_DragSettingTrackW = SubW;
						float P = std::clamp((m_MousePos.x - m_DragSettingTrackX) / m_DragSettingTrackW, 0.0f, 1.0f);
						SubVal = m_DragSettingMin + (int)std::round((P * (m_DragSettingMax - m_DragSettingMin)) / m_DragSettingStep) * m_DragSettingStep;
						SubVal = std::clamp(SubVal, m_DragSettingMin, m_DragSettingMax);
						if(AnchoredSetting(m_pDragSettingValue))
						{
							m_ScaleDragStartVal = SubVal;
							m_ScaleDragStartNativeX = Input()->NativeMousePos().x;
							m_ScaleDragStartTrackW = m_DragSettingTrackW * m_UiScale;
						}
					}
					return;
				}
				SubY += H + SUB_CARD_GAP;
			}
		    if(HasBind) {
                        if(PointInRect(m_MousePos, SubX, SubY, SubW, BIND_CARD_HEIGHT)) {
                            m_WaitingForInlineBind = true;
                            m_InlineBindPanel = Panel;
                            m_InlineBindRow = RowIndex;
                            const char* pBindCmd = GetToggleConfigName(Row);
			    BuildModuleBind(m_aFlyoutBindCmd, sizeof(m_aFlyoutBindCmd), pBindCmd);
			    return;
			}
			SubY += BIND_CARD_HEIGHT + SUB_CARD_GAP;
		    }
                    // Consume click if inside expanded sub-settings area so it doesn't fall through
                    float SubAreaH = SubY - (Y + Height);
                    if(PointInRect(m_MousePos, Pos.x + BODY_PADDING, Y + Height, TabWidth(Panel) - BODY_PADDING * 2.0f, SubAreaH))
                        return;
                }
                Y += Height + ROW_GAP;

                if (m_ExpandAnim[Panel][RowIndex] > 0.01f) {
			SRow aSettings[32];
			int SettingCount = GetModuleSettings(Panel, RowIndex, aSettings);
			bool HasBind = GetToggleConfigName(Row) != nullptr;
			if(SettingCount > 0 || HasBind)
			{
				float SubH = 0.0f;
				for(int s = 0; s < SettingCount; ++s)
					SubH += SubCardHeight(aSettings[s]) + SUB_CARD_GAP;
				if(HasBind)
					SubH += BIND_CARD_HEIGHT + SUB_CARD_GAP;
				Y += SubH * m_ExpandAnim[Panel][RowIndex];
			}
		}
            }
        }
    }
}

void CZZClickGui::HandleRightClick()
{
    UiSound(GameClient(),4);
    if(g_Config.m_ClZzClickGuiStyle == 1) { HandleModernRightClick(); return; }

    if(s_HudFlyout.Open) {
        s_HudFlyout.Open = false;
        return;
    }

    if(g_Config.m_ClZzHudEditorActive) {
        bool HoveredAny = false;
        for(int i = 0; i < m_NumHudElements; ++i) {
            SHudElement &Hud = m_aHudElements[i];
        if(!Hud.m_Enabled) continue;
            char aBuf[64];
            HudElementPreviewText(Hud.m_Type, Hud.m_aText, aBuf, sizeof(aBuf));

            float ScreenX = Graphics()->ScreenWidth() * (Hud.m_X / 100.0f);
            float ScreenY = Graphics()->ScreenHeight() * (Hud.m_Y / 100.0f);
            float FontSize = 14.0f * (Hud.m_Scale / 100.0f);
            float TextW = TextRender()->TextWidth(FontSize, aBuf);
            float PadX = 8.0f * (Hud.m_Scale / 100.0f);
            float PadY = 5.0f * (Hud.m_Scale / 100.0f);
            const vec2 Size = HudPreviewSize(Hud.m_Type,TextW,FontSize,Hud.m_Scale/100.f);
            float BoxW = Size.x, BoxH = Size.y;
	    float X = std::clamp(ScreenX - BoxW * .5f, 0.f, std::max(0.f, Graphics()->ScreenWidth() - BoxW));
	    float Y = std::clamp(ScreenY - BoxH * .5f, 0.f, std::max(0.f, Graphics()->ScreenHeight() - BoxH));

	    if(PointInRect(m_MousePos, X, Y, BoxW, BoxH))
	    {
		    m_SelectedHudElement = i;
		    s_HudFlyout.Open = true;
		    s_HudFlyout.Panel = -2;
		    s_HudFlyout.Row = -2;
		    s_HudFlyout.Pos = m_MousePos;
		    s_HudFlyout.Anim = 0.0f;
		    s_HudFlyout.DragSliderIndex = -1;
		    HoveredAny = true;
		    break;
	    }
	}
	if(!HoveredAny)
		s_HudFlyout.Open = false;
	return;
    }

    {
        const int SearchPanel = NUM_PANELS - 1;
        if(!m_aCollapsed[SearchPanel]) {
            const vec2 SearchPos = m_aPanelRenderPos[SearchPanel];
            if(PointInRect(m_MousePos, SearchPos.x, SearchPos.y + HEADER_HEIGHT, TabWidth(SearchPanel), PanelViewportHeight(SearchPanel))) {
                BringToFront(SearchPanel);
                HandleSearchPanelRightClick(SearchPos);
                return;
            }
        }
    }

    int Order[NUM_PANELS];
    std::iota(std::begin(Order), std::end(Order), 0);
    std::sort(std::begin(Order), std::end(Order), [this](int A, int B) { return m_aZOrder[A] > m_aZOrder[B]; });

    for(int Index = 0; Index < NUM_PANELS; ++Index) {
        const int Panel = Order[Index];
        if(Panel == 3) continue;
        const vec2 Pos = m_aPanelRenderPos[Panel];
        if(PointInRect(m_MousePos,Pos.x,Pos.y,TabWidth(Panel),HEADER_HEIGHT))
        {
            m_aCollapsed[Panel]=!m_aCollapsed[Panel];
            return;
        }
        if(m_aCollapsed[Panel]) continue;

        if(PointInRect(m_MousePos, Pos.x, Pos.y + HEADER_HEIGHT, TabWidth(Panel), PanelViewportHeight(Panel))) {
            BringToFront(Panel);
            if(Panel == NUM_PANELS - 1) return;

            float Y = Pos.y + HEADER_HEIGHT + BODY_PADDING - m_aPanelScroll[Panel];
            for(int RowIndex = 0; RowIndex < s_aPanels[Panel].m_NumRows; ++RowIndex) {
                SRow &Row = s_aPanels[Panel].m_pRows[RowIndex];
                const float Height = RowHeight(Row.m_Type);

                float RowHitboxH = Height;
                if (m_ExpandAnim[Panel][RowIndex] > 0.01f) {
			SRow aSettings[32];
			int SettingCount = GetModuleSettings(Panel, RowIndex, aSettings);
			bool HasBind = GetToggleConfigName(Row) != nullptr;
			if(SettingCount > 0 || HasBind)
			{
				float SubH = 0.0f;
				for(int s = 0; s < SettingCount; ++s)
					SubH += SubCardHeight(aSettings[s]) + SUB_CARD_GAP;
				if(HasBind)
					SubH += BIND_CARD_HEIGHT + SUB_CARD_GAP;
				RowHitboxH += SubH * m_ExpandAnim[Panel][RowIndex];
			}
		}

                if(PointInRect(m_MousePos, Pos.x + BODY_PADDING, Y, TabWidth(Panel) - BODY_PADDING * 2.0f, Height)) {
                    if (HasFeatureFlyout(Panel, RowIndex)) {
                        const bool Close=m_ExpandedPanel==Panel && m_ExpandedRow==RowIndex;
                        m_ExpandedPanel=Close?-1:Panel;
                        m_ExpandedRow=Close?-1:RowIndex;
                        m_PropertiesOpen=false;
                    }
                    return;
                }
                if(m_ExpandAnim[Panel][RowIndex]>.1f && m_MousePos.y>=Y+Height && m_MousePos.y<Y+RowHitboxH)
                {
                    SRow Settings[32]; const int Count=GetModuleSettings(Panel,RowIndex,Settings);
                    float At=Y+Height+1;
                    for(int i=0;i<Count;++i) {
                        const float H=SubCardHeight(Settings[i]);
                        if(Settings[i].m_Type==ERowType::GROUP && PointInRect(m_MousePos,Pos.x+5,At,TabWidth(Panel)-10,H)) { ToggleUiGroup(Settings[i].m_Min); return; }
                        At+=H+SUB_CARD_GAP;
                    }
                }
                if(m_ExpandAnim[Panel][RowIndex] > 0.01f) {
                    float SubAreaH = RowHitboxH - Height;
                    if(PointInRect(m_MousePos, Pos.x + BODY_PADDING, Y + Height, TabWidth(Panel) - BODY_PADDING * 2.0f, SubAreaH))
                        return;
                }
                Y += Height + ROW_GAP;
                if (m_ExpandAnim[Panel][RowIndex] > 0.01f) {
			SRow aSettings[32];
			int SettingCount = GetModuleSettings(Panel, RowIndex, aSettings);
			bool HasBind = GetToggleConfigName(Row) != nullptr;
			if(SettingCount > 0 || HasBind)
			{
				float SubH = 0.0f;
				for(int s = 0; s < SettingCount; ++s)
					SubH += SubCardHeight(aSettings[s]) + SUB_CARD_GAP;
				if(HasBind)
					SubH += BIND_CARD_HEIGHT + SUB_CARD_GAP;
				Y += SubH * m_ExpandAnim[Panel][RowIndex];
			}
		}
            }
        }
    }
}

void CZZClickGui::HandleMouseUp()
{
    m_PropertiesDragging=false;
    m_DragScrollPanel = -1;
    m_DraggingPanel = false; m_DragPanel = -1; m_DragSliderPanel = -1; m_DragSliderRow = -1; s_HudFlyout.DragSliderIndex = -1;
    m_DragSearchSliderIndex = -1;
    m_DraggingSV = m_DraggingHue = false;
    m_ModernDragging = false;
    m_pDragSettingValue = nullptr;
}

void CZZClickGui::LoadHudLayout()
{
	if(m_HudLayoutLoaded && str_comp(m_aLoadedHudLayout, g_Config.m_ClZzHudLayout) == 0 && str_comp(m_aLoadedHudEnabled,g_Config.m_ClMioHudEnabled)==0 && g_Config.m_ClMioHudWelcomeInitialized >= 2 && g_Config.m_ClMioHudMusicMigrated && g_Config.m_ClMioHudActiveListMigrated)
		return;
	const bool InstallWelcome = g_Config.m_ClMioHudWelcomeInitialized < 2;
	str_copy(m_aLoadedHudLayout, g_Config.m_ClZzHudLayout, sizeof(m_aLoadedHudLayout));
	str_copy(m_aLoadedHudEnabled,g_Config.m_ClMioHudEnabled,sizeof(m_aLoadedHudEnabled));
	m_NumHudElements = 0;
	const char *pCursor = g_Config.m_ClZzHudLayout;
	while(*pCursor && m_NumHudElements < MAX_HUD_ELEMENTS)
	{
		const char *pSemi = strchr(pCursor, ';');
		int ElemLen = pSemi ? (int)(pSemi - pCursor) : (int)str_length(pCursor);
		char aElem[160];
		ElemLen = std::clamp(ElemLen, 0, (int)sizeof(aElem) - 1);
		memcpy(aElem, pCursor, ElemLen);
		aElem[ElemLen] = '\0';

		if(aElem[0])
		{
			char *aFields[8] = {nullptr, nullptr, nullptr, nullptr, nullptr, nullptr, nullptr, nullptr};
			int NumFields = 0;
			aFields[NumFields++] = aElem;
			for(char *p = aElem; *p && NumFields < 8; ++p)
			{
				if(*p == ',')
				{
					*p = '\0';
					aFields[NumFields++] = p + 1;
				}
			}
			const int Type = NumFields > 0 ? str_toint(aFields[0]) : 0;
			const int X = NumFields > 1 ? str_toint(aFields[1]) : 500;
			const int Y = NumFields > 2 ? str_toint(aFields[2]) : 500;
			const int Scale = NumFields > 3 ? str_toint(aFields[3]) : 100;
			const int Color = NumFields > 4 ? str_toint(aFields[4]) : -1;
			const int BgAlpha = NumFields > 5 ? str_toint(aFields[5]) : 85;
			const int BgColor = NumFields > 6 ? str_toint(aFields[6]) : -1;
			const char *pText = NumFields > 7 ? aFields[7] : "";

			SHudElement &E = m_aHudElements[m_NumHudElements++];
			E.m_Type = std::clamp(Type, 0, 31);
            const int EnabledIndex=m_NumHudElements-1;
            E.m_Enabled=EnabledIndex>=str_length(g_Config.m_ClMioHudEnabled) || g_Config.m_ClMioHudEnabled[EnabledIndex]!='0';
			E.m_X = std::clamp(X / 10.0f, 0.0f, 100.0f);
			E.m_Y = std::clamp(Y / 10.0f, 0.0f, 100.0f);
			E.m_Scale = std::clamp((float)Scale, 50.0f, 300.0f);
			E.m_Color = std::clamp(Color, -2, 0xFFFFFF);
			E.m_BgAlpha = std::clamp(BgAlpha, 0, 100);
			E.m_BgColor = std::clamp(BgColor, -2, 0xFFFFFF);
			str_copy(E.m_aText, pText, sizeof(E.m_aText));
		}

		if(!pSemi)
			break;
		pCursor = pSemi + 1;
	}
    if(!g_Config.m_ClMioHudMusicMigrated) {
        g_Config.m_ClMioHudMusicMigrated = 1;
        if(g_Config.m_ClMioMusicPlayer && m_NumHudElements < MAX_HUD_ELEMENTS) {
            auto &Music = m_aHudElements[m_NumHudElements++]; Music = SHudElement();
            Music.m_Type = 13; Music.m_X = 15; Music.m_Y = 85; Music.m_BgAlpha = 90;
            g_Config.m_ClZzCustomHud = 1;
            SaveHudLayout();
        }
        g_Config.m_ClMioMusicPlayer = 0;
    }
    if(!g_Config.m_ClMioHudActiveListMigrated) {
        bool Found=false;
        for(int i=0;i<m_NumHudElements;++i) if(m_aHudElements[i].m_Type==25) {
            auto &H=m_aHudElements[i]; Found=true;
            if(H.m_X==80 && H.m_Y==35 && H.m_BgAlpha==50) { H.m_X=98; H.m_Y=3; H.m_BgAlpha=0; }
        }
        if(!Found && m_NumHudElements<MAX_HUD_ELEMENTS) {
            auto &H=m_aHudElements[m_NumHudElements++]; H=SHudElement();
            H.m_Type=25; H.m_X=98; H.m_Y=3; H.m_BgAlpha=0;
        }
        g_Config.m_ClMioHudActiveListMigrated=1;
        g_Config.m_ClZzShowActiveList=1; g_Config.m_ClZzCustomHud=1;
        SaveHudLayout();
    }
    m_HudLayoutLoaded = true;
    if(InstallWelcome)
    {
        bool HasGreeting = false;
        for(int i = 0; i < m_NumHudElements; ++i)
            HasGreeting |= m_aHudElements[i].m_Type == 4 && str_find(m_aHudElements[i].m_aText, "{name}");
        if(!HasGreeting && m_NumHudElements < MAX_HUD_ELEMENTS)
        {
            auto &Greeting = m_aHudElements[m_NumHudElements++];
            Greeting = SHudElement();
            Greeting.m_Type = 4;
            Greeting.m_X = 50;
            Greeting.m_Y = 95;
            Greeting.m_BgAlpha = 0;
            str_copy(Greeting.m_aText, "Hello {name}");
            g_Config.m_ClZzCustomHud = 1;
            SaveHudLayout();
        }
        g_Config.m_ClMioHudWelcomeInitialized = 2;
    }
}

void CZZClickGui::SaveHudLayout()
{
	char aOut[4096] = "";
    char Enabled[33]{};
	for(int i = 0; i < m_NumHudElements; ++i)
	{
		const SHudElement &E = m_aHudElements[i];
        Enabled[i]=E.m_Enabled?'1':'0';
		char aElem[192];
		str_format(aElem, sizeof(aElem), "%s%d,%d,%d,%d,%d,%d,%d,%s",
			i == 0 ? "" : ";",
			E.m_Type,
			(int)std::round(E.m_X * 10.0f),
			(int)std::round(E.m_Y * 10.0f),
			(int)std::round(E.m_Scale),
			E.m_Color,
			E.m_BgAlpha,
			E.m_BgColor,
			E.m_aText);
		// Text is the final field, commas are safe; semicolons delimit elements.
		char *pText = aElem;
		int Fields = 0;
		for(; *pText && Fields < 7; ++pText)
			Fields += *pText == ',';
		for(char *p = pText; *p; ++p)
			if(*p == ';' || *p == '\n' || *p == '\r')
				*p = ' ';
		str_append(aOut, aElem, sizeof(aOut));
	}
    str_copy(g_Config.m_ClMioHudEnabled,Enabled,sizeof(g_Config.m_ClMioHudEnabled));
    str_copy(m_aLoadedHudEnabled,Enabled,sizeof(m_aLoadedHudEnabled));
    str_copy(g_Config.m_ClZzHudLayout, aOut, sizeof(g_Config.m_ClZzHudLayout));
    str_copy(m_aLoadedHudLayout, aOut, sizeof(m_aLoadedHudLayout));
}

void CZZClickGui::EnterHudEditor()
{
	if(MioLocked())
		return;
	GameClient()->m_Menus.SetClickGuiActive(false);
	s_HudTextInput.Deactivate();
	LoadHudLayout();
	g_Config.m_ClZzHudEditorActive = 1;
    m_HudEditorClosing=false;
    m_HudCatalogScroll=0;
    ++s_FillEpoch;
    s_HudCatalogDragging=s_HudCatalogScrolling=false;
    m_HudSpawnPos=vec2(Graphics()->ScreenWidth()/2.f,Graphics()->ScreenHeight()/2.f);
	m_HudAddMenuOpen = true;
	m_HudAddMenuAnim = 0;
	m_DraggingHudElement = -1;
	m_ResizingHudElement = -1;
	m_SelectedHudElement = -1;
	m_EditingHudText = false;
	s_HudFlyout.Open = false;
	m_ColorPickerOpen = false;
	m_pColorPickerTarget = nullptr;
	if(!GameClient()->m_GameConsole.IsActive())
		Input()->MouseModeAbsolute();
}

void CZZClickGui::ExitHudEditor(bool Save)
{
	s_HudTextInput.Deactivate();
	if(Save)
	{
		SaveHudLayout();
		if(m_NumHudElements > 0)
			g_Config.m_ClZzCustomHud = 1;
	}
	g_Config.m_ClZzHudEditorActive = 0;
    m_HudEditorClosing=true;
	m_EditingHudText = false;
	m_DraggingHudElement = -1;
	m_ResizingHudElement = -1;
	m_HudAddMenuOpen = true;
	m_HudAddMenuAnim = 0;
	s_HudFlyout.Open = false;
	m_ColorPickerOpen = false;
	m_pColorPickerTarget = nullptr;
	if(!g_Config.m_ClZzClickGui && !GameClient()->m_GameConsole.IsActive())
		Input()->MouseModeRelative();
}

const char *CZZClickGui::HudElementTypeName(int Type) const
{
    switch(Type)
    {
    case 0: return "FPS Counter";
    case 1: return "Ping";
    case 2: return "Clock";
    case 3: return "Coordinates";
    case 4: return "Custom Text";
    case 5: return "Zoom %";
    case 6: return "Speed";
    case 7: return "Health";
    case 8: return "Ammo";
    case 9: return "Kills";
    case 10: return "Deaths";
    case 11: return "DDRace Time";
    case 12: return "Jumps";
    case 13: return "Music player";
    case 14: return "Health / ammo HUD";
    case 15: return "Game timer HUD";
    case 16: return "Score HUD";
    case 17: return "Jumps / weapons HUD";
    case 18: return "Movement HUD";
    case 19: return "Race records HUD";
    case 20: return "Spectator HUD";
    case 21: return "Dummy actions HUD";
    case 22: return "Local time HUD";
    case 23: return "Vote HUD";
    case 24: return "Watermark HUD";
    case 25: return "Active list HUD";
    case 26: return "FPS / ping HUD";
    case 27: return "Chat HUD";
    case 28: return "Kill / finish feed";
    case 29: return "Race effects HUD";
    case 30: return "Spectator count HUD";
    case 31: return "Game notices HUD";
    default: return "Unknown";
    }
}

void CZZClickGui::HudElementPreviewText(int Type, const char *pCustomText, char *pOut, int OutSize) const
{
    const char *pFmt = (pCustomText && pCustomText[0]) ? pCustomText : "";
    if(!pFmt[0]) {
        switch(Type) {
            case 0: pFmt = "{fps} FPS"; break;
            case 1: pFmt = "{ping} ms"; break;
            case 2: pFmt = "{time}"; break;
            case 3: pFmt = "X:{x} Y:{y}"; break;
            case 4: pFmt = "Custom Text"; break;
            case 5: pFmt = "Zoom {zoom}%"; break;
            case 6: pFmt = "{speed} u/s"; break;
            case 7: pFmt = "HP: {health}"; break;
            case 8: pFmt = "Ammo: {ammo}"; break;
            case 9: pFmt = "Kills: {kills}"; break;
            case 10: pFmt = "Deaths: {deaths}"; break;
            case 11: pFmt = "Time: {ddracetime}"; break;
            case 12: pFmt = "Jumps: {jumps}"; break;
            case 13: pFmt = "Music player / title / artist / progress"; break;
            default: pFmt = HudElementTypeName(Type); break;
        }
    }

    const int Id = GameClient()->m_aLocalIds[g_Config.m_ClDummy];
    const bool HasTee = Id >= 0 && Id < MAX_CLIENTS && GameClient()->m_Snap.m_aCharacters[Id].m_Active;
    const auto *pChar = HasTee ? &GameClient()->m_aClients[Id].m_RenderCur : nullptr;
    vec2 Pos = HasTee ? GameClient()->m_aClients[Id].m_RenderPos / 32.f : vec2(0, 0);
    char Values[14][64]{};
    str_format(Values[0], sizeof(Values[0]), "%d", int(1.f / std::max(Client()->FrameTimeAverage(), .001f)));
    str_format(Values[1], sizeof(Values[1]), "%d", GameClient()->m_Snap.m_pLocalInfo ? GameClient()->m_Snap.m_pLocalInfo->m_Latency : 0);
    str_timestamp_format(Values[2], sizeof(Values[2]), "%H:%M:%S");
    str_format(Values[3], sizeof(Values[3]), "%.1f", Pos.x);
    str_format(Values[4], sizeof(Values[4]), "%.1f", Pos.y);
    str_format(Values[5], sizeof(Values[5]), "%d", int(GameClient()->m_Camera.m_Zoom * 100));
    str_format(Values[6], sizeof(Values[6]), "%d", pChar ? int(length(vec2(pChar->m_VelX, pChar->m_VelY)) / 256.f * SERVER_TICK_SPEED) : 0);
    str_format(Values[7], sizeof(Values[7]), "%d", pChar ? pChar->m_Health : 0);
    if(pChar && pChar->m_AmmoCount < 0)
	    str_copy(Values[8], "∞", sizeof(Values[8]));
    else
	    str_format(Values[8], sizeof(Values[8]), "%d", pChar ? pChar->m_AmmoCount : 0);
    str_format(Values[9], sizeof(Values[9]), "%d", HasTee ? GameClient()->m_aStats[Id].m_Frags : 0);
    str_format(Values[10], sizeof(Values[10]), "%d", HasTee ? GameClient()->m_aStats[Id].m_Deaths : 0);
    const int RaceTime = std::max(0, GameClient()->CurrentRaceTime());
    str_format(Values[11], sizeof(Values[11]), "%02d:%02d", RaceTime / 60, RaceTime % 60);
    str_format(Values[12], sizeof(Values[12]), "%d", HasTee ? GameClient()->m_aClients[Id].m_Predicted.m_JumpedTotal : 0);
    str_copy(Values[13], Client()->PlayerName(), sizeof(Values[13]));
    const char *const Tags[] = {"fps", "ping", "time", "x", "y", "zoom", "speed", "health", "ammo", "kills", "deaths", "ddracetime", "jumps", "name"};
    const char *p = pFmt;
    int out_idx = 0;
    while(*p && out_idx < OutSize - 1) {
        if(*p == '{') {
            const char *pEnd = strchr(p, '}');
            if(pEnd) {
                int len = pEnd - p - 1;
                char tag[32] = {0};
                str_copy(tag, p + 1, std::min(len + 1, (int)sizeof(tag)));
		const char *pReplacement = nullptr;
		for(int i = 0; i < (int)std::size(Tags); ++i)
			if(str_comp(tag, Tags[i]) == 0)
				pReplacement = Values[i];
		if(!pReplacement)
		{
			pOut[out_idx++] = *p++;
			continue;
		}

		while(*pReplacement && out_idx < OutSize - 1)
		{
			pOut[out_idx++] = *pReplacement++;
		}
		p = pEnd + 1;
		continue;
	    }
	}
	pOut[out_idx++] = *p++;
    }
    pOut[out_idx] = '\0';
}

void CZZClickGui::RenderModuleProperties(float Alpha)
{
    const float Dt = std::max(0.f, Client()->RenderFrameTime());
    m_PropertiesAnim = g_Config.m_ClZzClickGuiAnimations ? MioReferenceUI::Fade(m_PropertiesAnim,m_PropertiesOpen,Dt) : (m_PropertiesOpen?1.f:0.f);
    if(m_PropertiesAnim < .001f || m_PropertiesPanel < 0) return;
    SRow aSettings[32];
    const int Count = GetModuleSettings(m_PropertiesPanel, m_PropertiesRow, aSettings);
    const auto &Module = s_aPanels[m_PropertiesPanel].m_pRows[m_PropertiesRow];
    const bool HasBind = GetToggleConfigName(Module) != nullptr;
    float FullH = 24.f;
    for(int i = 0; i < Count; ++i) FullH += SubCardHeight(aSettings[i]) + SUB_CARD_GAP;
    if(HasBind) FullH += BIND_CARD_HEIGHT;
    if(m_PropertiesDragging)
    {
        if(!Input()->KeyIsPressed(KEY_MOUSE_1)) m_PropertiesDragging=false;
        else m_PropertiesPos=m_MousePos-m_PropertiesDragOffset;
    }
    const float W = 210.f, H = std::min(FullH + 4.f, Graphics()->ScreenHeight() / m_UiScale - 48.f);
    const float X = std::clamp(m_PropertiesPos.x, 4.f, std::max(4.f, Graphics()->ScreenWidth() / m_UiScale - W - 4));
    const float Y = std::clamp(m_PropertiesPos.y, 34.f / m_UiScale, std::max(34.f / m_UiScale, Graphics()->ScreenHeight() / m_UiScale - H - 4));
    m_PropertiesPos = vec2(X,Y);
    m_PropertiesScroll = std::clamp(m_PropertiesScroll, 0.f, std::max(0.f, FullH + 4.f - H));
    const float A = Alpha * MioReferenceUI::Ease(m_PropertiesAnim);
    ZZGlass::DrawPanelBlur(Graphics(), X,Y,W,H,A);
    MioReferenceUI::Window(Graphics(),X,Y,W,H,21.f,1.f/m_UiScale,A);
    DrawText(X+6,Y+4,12,Module.m_pName,MioReferenceUI::Text(A));
    DrawText(X+W-14,Y+4,12,"x",ColorRGBA(1,1,1,A));
    Graphics()->ClipEnable(int(X*m_UiScale), int((Y+23)*m_UiScale), int(W*m_UiScale), int(std::max(0.f,H-24)*m_UiScale));
    float RowY = Y + 24 - m_PropertiesScroll;
    m_RenderingPanel = -1;
    for(int i=0;i<Count;++i)
    {
        RenderSettingCard(&aSettings[i],X+3,RowY,W-6,A);
        RowY += SubCardHeight(aSettings[i]) + SUB_CARD_GAP;
    }
    if(HasBind) RenderBindCard(m_PropertiesPanel,m_PropertiesRow,&Module,X+3,RowY,W-6,A);
    Graphics()->ClipDisable();
}

bool CZZClickGui::HandleModulePropertiesClick()
{
    if(!m_PropertiesOpen || m_PropertiesPanel < 0) return false;
    const float X=m_PropertiesPos.x, Y=m_PropertiesPos.y, W=210;
    SRow BoundsSettings[32];
    const int BoundsCount=GetModuleSettings(m_PropertiesPanel,m_PropertiesRow,BoundsSettings);
    float BoundsH=28.f;
    for(int i=0;i<BoundsCount;++i) BoundsH+=SubCardHeight(BoundsSettings[i])+SUB_CARD_GAP;
    if(GetToggleConfigName(s_aPanels[m_PropertiesPanel].m_pRows[m_PropertiesRow])) BoundsH+=BIND_CARD_HEIGHT;
    BoundsH=std::min(BoundsH,Graphics()->ScreenHeight()/m_UiScale-48.f);
    if(!PointInRect(m_MousePos,X,Y,W,BoundsH)) return false;
    if(m_MousePos.y < Y+23)
    {
        if(m_MousePos.x > X+W-24) m_PropertiesOpen=false;
        else { m_PropertiesDragging=true; m_PropertiesDragOffset=m_MousePos-m_PropertiesPos; }
        return true;
    }
    SRow aSettings[32];
    const int Count=GetModuleSettings(m_PropertiesPanel,m_PropertiesRow,aSettings);
    float SubY=Y+24-m_PropertiesScroll, SubX=X+3, SubW=W-6;
    for(int i=0;i<Count;++i)
    {
        const float H=SubCardHeight(aSettings[i]);
        if(PointInRect(m_MousePos,SubX,SubY,SubW,H))
        {
            int &Value=RowVal(aSettings[i]);
            if(aSettings[i].m_Type == ERowType::GROUP) { ToggleUiGroup(aSettings[i].m_Min); return true; }
            switch(aSettings[i].m_Type)
            {
            case ERowType::TOGGLE: Value=!Value; break;
            case ERowType::MODE: Value=(Value+1)%aSettings[i].m_NumOptions; break;
            case ERowType::COLOR:
                if(m_MousePos.y<SubY+20) s_pInlineColor=s_pInlineColor==&Value?nullptr:&Value;
                break;
            case ERowType::TEXT:
                s_EditingSpammerText=true;
                s_pModuleTextInput=&ModuleTextInput(aSettings[i]);
                s_pModuleTextInput->Activate(EInputPriority::UI);
                break;
            case ERowType::SLIDER:
                m_pDragSettingValue=&Value;
                m_DragSettingMin=aSettings[i].m_Min;
                m_DragSettingMax=aSettings[i].m_Max;
                m_DragSettingStep=std::max(1,aSettings[i].m_Step);
                m_DragSettingTrackX=SubX+7;
                m_DragSettingTrackW=SubW-14;
                if(AnchoredSetting(m_pDragSettingValue))
                {
                    m_ScaleDragStartVal=Value;
                    m_ScaleDragStartNativeX=Input()->NativeMousePos().x;
                    m_ScaleDragStartTrackW=m_DragSettingTrackW*m_UiScale;
                }
                break;
            default: break;
            }
            return true;
        }
        SubY+=H+SUB_CARD_GAP;
    }
    if(PointInRect(m_MousePos,SubX,SubY,SubW,BIND_CARD_HEIGHT))
    {
        const auto &Module=s_aPanels[m_PropertiesPanel].m_pRows[m_PropertiesRow];
        const char *pCmd=GetToggleConfigName(Module);
        if(pCmd)
        {
            m_WaitingForInlineBind=true;
            m_InlineBindPanel=m_PropertiesPanel;
            m_InlineBindRow=m_PropertiesRow;
            BuildModuleBind(m_aFlyoutBindCmd,sizeof(m_aFlyoutBindCmd),pCmd);
        }
    }
    return true;
}

void CZZClickGui::RenderHudEditor(float ScreenW, float ScreenH)
{
    const SZZThemePalette &Palette = m_RenderPalette;

    const float EditorAlpha=MioReferenceUI::Ease(m_HudEditorAnim);
    const float HintScale=MioHud::CatalogScale(ScreenW);
    DrawText(12,ScreenH-20*HintScale,10*HintScale,"Drag elements  |  Shift: free move  |  Esc: save",MioReferenceUI::Text(EditorAlpha));
    if(g_Config.m_ClZzHudEditorActive && m_DraggingHudElement != -1)
    {
        SHudElement &Hud = m_aHudElements[m_DraggingHudElement];
        float NewX = m_MousePos.x + m_HudDragOffset.x;
        float NewY = m_MousePos.y + m_HudDragOffset.y;
        if(!Input()->KeyIsPressed(KEY_LSHIFT) && !Input()->KeyIsPressed(KEY_RSHIFT))
        {
            if(std::abs(NewX - ScreenW / 2) < 8) NewX = ScreenW / 2;
            if(std::abs(NewY - ScreenH / 2) < 8) NewY = ScreenH / 2;
            for(int i=0;i<m_NumHudElements;++i)
            {
                if(i==m_DraggingHudElement || !m_aHudElements[i].m_Enabled) continue;
                const float X=ScreenW*m_aHudElements[i].m_X/100.f,Y=ScreenH*m_aHudElements[i].m_Y/100.f;
                if(std::abs(NewX-X)<6) NewX=X;
                if(std::abs(NewY-Y)<6) NewY=Y;
            }
            NewX=MioHud::SnapCenter(NewX,ScreenW);
            NewY=MioHud::SnapCenter(NewY,ScreenH);
        }


        Hud.m_X = std::clamp((NewX / Graphics()->ScreenWidth()) * 100.0f, 0.0f, 100.0f);
        Hud.m_Y = std::clamp((NewY / Graphics()->ScreenHeight()) * 100.0f, 0.0f, 100.0f);

        if(s_HudFlyout.Open && s_HudFlyout.Panel == -2 && m_SelectedHudElement == m_DraggingHudElement)
        {
            const float ScreenX = Graphics()->ScreenWidth() * (Hud.m_X / 100.0f);
            const float ScreenY = Graphics()->ScreenHeight() * (Hud.m_Y / 100.0f);
            s_HudFlyout.Pos = vec2(ScreenX, ScreenY) + m_HudFlyoutDragOffset;
        }
    }

    bool SnapX=false,SnapY=false;
    if(m_DraggingHudElement>=0 && m_DraggingHudElement<m_NumHudElements &&
        !Input()->KeyIsPressed(KEY_LSHIFT) && !Input()->KeyIsPressed(KEY_RSHIFT))
    {
        const auto &Dragged=m_aHudElements[m_DraggingHudElement];
        SnapX=std::abs(Dragged.m_X-50.f)<.001f;
        SnapY=std::abs(Dragged.m_Y-50.f)<.001f;
    }
    Graphics()->TextureClear();
    // Persistent screen-centre guides brighten independently when an element snaps.
    Graphics()->DrawRect(ScreenW*.5f-1.f,0.f,2.f,ScreenH,
        Palette.m_Accent.WithAlpha((SnapX?.85f:.24f)*EditorAlpha),0,0);
    Graphics()->DrawRect(0.f,ScreenH*.5f-1.f,ScreenW,2.f,
        Palette.m_Accent.WithAlpha((SnapY?.85f:.24f)*EditorAlpha),0,0);


    for(int i = 0; i < m_NumHudElements; ++i)
    {
        SHudElement &Hud = m_aHudElements[i];
        if(!Hud.m_Enabled) continue;
        char aBuf[128];
        HudElementPreviewText(Hud.m_Type, Hud.m_aText, aBuf, sizeof(aBuf));

        float ScreenX = Graphics()->ScreenWidth() * (Hud.m_X / 100.0f);
        float ScreenY = Graphics()->ScreenHeight() * (Hud.m_Y / 100.0f);
        float SafeScale = std::clamp(Hud.m_Scale, 50.0f, 300.0f);
        float FontSize = 14.0f * (SafeScale / 100.0f);
        float TextW = TextRender()->TextWidth(FontSize, aBuf);
        float PadX = 8.0f * (SafeScale / 100.0f);
        float PadY = 5.0f * (SafeScale / 100.0f);
        const vec2 Size = HudPreviewSize(Hud.m_Type,TextW,FontSize,Hud.m_Scale/100.f);
        float BoxW = Size.x, BoxH = Size.y;

	float X = std::clamp(ScreenX - BoxW * .5f, 0.f, std::max(0.f, Graphics()->ScreenWidth() - BoxW));
	float Y = std::clamp(ScreenY - BoxH * .5f, 0.f, std::max(0.f, Graphics()->ScreenHeight() - BoxH));

	float BgAlpha01 = std::clamp(Hud.m_BgAlpha / 100.0f, 0.0f, 1.0f)*EditorAlpha;
	if(Hud.m_Type!=13 && BgAlpha01 > 0.01f)
	{
		ColorRGBA BgCol = ColorRGBA(0.01f, 0.01f, 0.02f, 1.0f);
		if(Hud.m_BgColor == -2)
			BgCol = color_cast<ColorRGBA>(ColorHSLA(fmodf(LocalTime() * 0.15f, 1.0f), 0.85f, 0.32f));
		else if(Hud.m_BgColor != -1)
			BgCol = color_cast<ColorRGBA>(ColorHSLA(Hud.m_BgColor));
		if(!ZZGlass::DrawGlass(Graphics(), X, Y, BoxW, BoxH, 6.f, IGraphics::CORNER_ALL, BgAlpha01, BgCol.WithAlpha(.35f)))
			Graphics()->DrawRect(X, Y, BoxW, BoxH, BgCol.WithAlpha(BgAlpha01), IGraphics::CORNER_ALL, 6.0f);
	}

	bool Hover = PointInRect(m_MousePos, X, Y, BoxW, BoxH);
	if(i == m_SelectedHudElement || Hover)
	{
		const float Border = i == m_SelectedHudElement ? 1.5f : 1.f;
		Graphics()->DrawRect(X - Border, Y - Border, BoxW + 2 * Border, Border, Palette.m_Accent.WithAlpha(.9f), 0, 0);
		Graphics()->DrawRect(X - Border, Y + BoxH, BoxW + 2 * Border, Border, Palette.m_Accent.WithAlpha(.9f), 0, 0);
		Graphics()->DrawRect(X - Border, Y, Border, BoxH, Palette.m_Accent.WithAlpha(.9f), 0, 0);
		Graphics()->DrawRect(X + BoxW, Y, Border, BoxH, Palette.m_Accent.WithAlpha(.9f), 0, 0);
		char aLabel[96];
		str_format(aLabel, sizeof(aLabel), "%s  /  %.0f%%", HudElementTypeName(Hud.m_Type), Hud.m_Scale);
		DrawText(X, std::max(0.f, Y - 17*HintScale), 10*HintScale, aLabel, Palette.m_Accent);
	}
	if(Hud.m_Type!=13) Graphics()->DrawRect4(X + 1, Y + 1, BoxW - 2, 1, ColorRGBA(1, 1, 1, .16f * BgAlpha01), ColorRGBA(1, 1, 1, .04f * BgAlpha01), ColorRGBA(1, 1, 1, 0), ColorRGBA(1, 1, 1, 0), 0, 0);

	ColorRGBA TextCol = color_cast<ColorRGBA>(ColorHSLA(g_Config.m_ClMioTextColor));
	if(Hud.m_Color == -2) TextCol = color_cast<ColorRGBA>(ColorHSLA(fmodf(LocalTime() * 0.15f, 1.0f), 1.0f, 0.55f));
	else if(Hud.m_Color != -1)
		TextCol = color_cast<ColorRGBA>(ColorHSLA(Hud.m_Color));

	TextRender()->TextColor(TextCol.WithAlpha(EditorAlpha));
	if(Hud.m_Type == 13) GameClient()->m_MusicSMTC.RenderHudWidget(X,Y,Hud.m_Scale/100.f,EditorAlpha,Hud.m_BgAlpha/100.f,Hud.m_Color,Hud.m_BgColor);
    else TextRender()->Text(X + PadX, Y + PadY, FontSize, aBuf);
    }
    TextRender()->TextColor(TextRender()->DefaultTextColor());

    if(s_HudCatalogDragging && Input()->KeyIsPressed(KEY_MOUSE_1))
    {
        const float Scale=MioHud::CatalogScale(ScreenW);
        m_HudAddMenuPos=(m_MousePos-s_HudCatalogDragOffset)/Scale;
    }
    const auto Menu=MioHud::AddMenu(ScreenW,ScreenH,m_HudAddMenuPos.x,m_HudAddMenuPos.y);
    const float S=Menu.m_Scale,A=EditorAlpha;
    const float MaxScroll=std::max(0.f,32.f*20.f*S-(Menu.m_H-21.f*S));
    if(s_HudCatalogScrolling && Input()->KeyIsPressed(KEY_MOUSE_1))
        m_HudCatalogScroll=std::clamp((m_MousePos.y-Menu.m_Y-21*S)/(Menu.m_H-21*S),0.f,1.f)*MaxScroll;
    m_HudCatalogScroll=std::clamp(m_HudCatalogScroll,0.f,MaxScroll);
    ZZGlass::DrawPanelBlur(Graphics(),Menu.m_X,Menu.m_Y,Menu.m_W,Menu.m_H,A);
    Graphics()->DrawRect(Menu.m_X,Menu.m_Y,Menu.m_W,21*S,MioReferenceUI::Header(A),0,0);
    MioReferenceUI::Aero(Graphics(),Menu.m_X,Menu.m_Y,Menu.m_W,21*S,A);
    DrawText(Menu.m_X+3*S,Menu.m_Y+3*S,12*S,"HUD Maker",MioReferenceUI::Text(A));
    Graphics()->ClipEnable(int(Menu.m_X),int(Menu.m_Y+21*S),int(Menu.m_W),int(Menu.m_H-21*S));
    for(int Type=0;Type<32;++Type)
    {
        const float Y=Menu.m_Y+21*S+Type*20*S-m_HudCatalogScroll;
        bool Enabled=false,Expanded=false;
        for(int i=0;i<m_NumHudElements;++i) if(m_aHudElements[i].m_Type==Type)
        {
            Enabled|=m_aHudElements[i].m_Enabled;
            Expanded|=s_HudFlyout.Open && m_SelectedHudElement==i;
        }
        const float Filled=Menu.m_W*SmoothSlider(HudElementTypeName(Type),Enabled?1.f:0.f,Client()->RenderFrameTime());
        Graphics()->DrawRect(Menu.m_X+Filled,Y,Menu.m_W-Filled,20*S,MioReferenceUI::Body(A),0,0);
        Graphics()->DrawRect(Menu.m_X,Y,Filled,20*S,MioReferenceUI::Active(A),0,0);
        Graphics()->DrawRect(Menu.m_X,Y+20*S-1,Menu.m_W,1,MioReferenceUI::Divider(A),0,0);
        char Name[96];
        str_copy(Name,HudElementTypeName(Type));
        TextRender()->SetCustomFace(g_Config.m_TcCustomFont);
        DrawText(Menu.m_X+3*S,Y+3*S,12*S,Name,Enabled?MioReferenceUI::ActiveText(A):MioReferenceUI::Text(A),false,Menu.m_W-31*S);
        MioReferenceUI::Expand(Graphics(),Menu.m_X+Menu.m_W-17*S,Y+10*S,Expanded,1.f/S,A);
    }
    Graphics()->ClipDisable();
    if(MaxScroll>0)
    {
        const float View=Menu.m_H-21*S,Thumb=View*View/(32*20*S);
        Graphics()->DrawRect(Menu.m_X+Menu.m_W-6*S,Menu.m_Y+21*S,4*S,View,ColorRGBA(0,0,0,.4f*A),0,0);
        Graphics()->DrawRect(Menu.m_X+Menu.m_W-6*S,Menu.m_Y+21*S+(View-Thumb)*m_HudCatalogScroll/MaxScroll,4*S,Thumb,MioReferenceUI::Header(A).WithAlpha(A),0,0);
    }
    MioReferenceUI::Stroke(Graphics(),Menu.m_X,Menu.m_Y,Menu.m_W,Menu.m_H,1,MioReferenceUI::Edge(A));
    if(s_HudFlyout.Open || s_HudFlyout.Anim > 0.001f)
    {
        RenderHudFlyout(EditorAlpha);
    }
}

void CZZClickGui::RenderHudPropWindow(float Alpha)
{
    if(!m_HudPropWindow.Open || m_HudPropWindow.Index < 0) return;

    const SZZThemePalette &Palette = m_RenderPalette;
    const float WinW = 250.0f, WinH = 320.0f;
    vec2 Pos = m_HudPropWindow.Pos;

    if(Pos.x + WinW > Graphics()->ScreenWidth()) Pos.x = Graphics()->ScreenWidth() - WinW - 10;
    if(Pos.y + WinH > Graphics()->ScreenHeight()) Pos.y = Graphics()->ScreenHeight() - WinH - 10;

    Graphics()->DrawRect(Pos.x, Pos.y, WinW, WinH, Palette.m_Background.WithAlpha(0.95f * Alpha), IGraphics::CORNER_ALL, 6.0f);
    DrawText(Pos.x + 10.0f, Pos.y + 8.0f, 16.0f, "HUD Element Settings", Palette.m_Text.WithAlpha(Alpha));
}

void CZZClickGui::HandleHudEditorRightClick()
{
    if(m_ColorPickerOpen)
    {
        m_ColorPickerOpen = false;
        m_pColorPickerTarget = nullptr;
        return;
    }
    if(s_HudFlyout.Open && s_HudFlyout.Panel == -2)
    {
        const auto R = MioHud::Properties(Graphics()->ScreenWidth(), Graphics()->ScreenHeight(), s_HudFlyout.Pos.x, s_HudFlyout.Pos.y);
        if(PointInRect(m_MousePos, R.m_X, R.m_Y, R.m_W, R.m_H)) return;
    }
    s_HudTextInput.Deactivate();
    m_EditingHudText = false;
    m_DraggingHudElement = -1;
    for(int i = m_NumHudElements - 1; i >= 0; --i)
    {
        const auto &Hud = m_aHudElements[i];
        if(!Hud.m_Enabled) continue;
        char aText[128]; HudElementPreviewText(Hud.m_Type, Hud.m_aText, aText, sizeof(aText));
        const float S = std::clamp(Hud.m_Scale, 50.f, 300.f) / 100.f;
        const vec2 Size=HudPreviewSize(Hud.m_Type,TextRender()->TextWidth(14*S,aText),14*S,S);
        const float W=Size.x,H=Size.y;
        const float X = std::clamp(Graphics()->ScreenWidth() * Hud.m_X / 100.f - W / 2, 0.f, std::max(0.f, Graphics()->ScreenWidth() - W));
        const float Y = std::clamp(Graphics()->ScreenHeight() * Hud.m_Y / 100.f - H / 2, 0.f, std::max(0.f, Graphics()->ScreenHeight() - H));
        if(!PointInRect(m_MousePos, X, Y, W, H)) continue;
        m_SelectedHudElement = i;
        s_HudFlyout.Open = true;
        s_HudFlyout.Panel = s_HudFlyout.Row = -2;
        s_HudFlyout.Pos = m_MousePos;
        s_HudFlyout.DragSliderIndex = -1;
        m_FlyoutConsumedClick = true;
        return;
    }
    s_HudFlyout.Open = false;
    m_SelectedHudElement = -1;
    m_HudAddMenuOpen = true;
}

void CZZClickGui::HandleHudEditorMouseDown()
{
    const bool WasPropertiesOpen=s_HudFlyout.Open && s_HudFlyout.Panel==-2;
    const int PreviousSelected=m_SelectedHudElement;
	if(m_ColorPickerOpen)
	{
		HandleColorPickerMouseDown();
		return;
	}
	if(s_HudFlyout.Open && s_HudFlyout.Panel == -2)
	{
		const auto R = MioHud::Properties(Graphics()->ScreenWidth(), Graphics()->ScreenHeight(), s_HudFlyout.Pos.x, s_HudFlyout.Pos.y);
		if(PointInRect(m_MousePos,R.m_X,R.m_Y,R.m_W,R.m_H))
        {
            s_HudFlyout.PendingClick=true;
            s_HudFlyout.ClickPos=m_MousePos;
            m_FlyoutConsumedClick=false;
            return;
        }
		s_HudFlyout.Open = false;
		s_HudTextInput.Deactivate();
		m_EditingHudText = false;
		SaveHudLayout();
	}
    const auto Menu=MioHud::AddMenu(Graphics()->ScreenWidth(),Graphics()->ScreenHeight(),m_HudAddMenuPos.x,m_HudAddMenuPos.y);
    const float S=Menu.m_Scale;
    if(PointInRect(m_MousePos,Menu.m_X,Menu.m_Y,Menu.m_W,Menu.m_H))
    {
        if(m_MousePos.y<Menu.m_Y+21*S) { s_HudCatalogDragging=true; s_HudCatalogDragOffset=m_MousePos-vec2(Menu.m_X,Menu.m_Y); return; }
        if(m_MousePos.x>Menu.m_X+Menu.m_W-7*S) { s_HudCatalogScrolling=true; return; }
        const int Type=int((m_MousePos.y-Menu.m_Y-21*S+m_HudCatalogScroll)/(20*S));
        if(Type<0 || Type>=32) return;
        const bool Properties=m_MousePos.x>=Menu.m_X+Menu.m_W-20*S;
        int Found=-1;
        for(int i=0;i<m_NumHudElements;++i) if(m_aHudElements[i].m_Type==Type) { Found=i; break; }
        if(Found<0 && m_NumHudElements<MAX_HUD_ELEMENTS)
        {
            Found=m_NumHudElements++;
            auto &Hud=m_aHudElements[Found];
            Hud=SHudElement(); Hud.m_Type=Type;
            Hud.m_X=50; Hud.m_Y=50; Hud.m_BgAlpha=Type==4?0:45;
            if(Type==4) str_copy(Hud.m_aText,"Hello {name}");
            const int i=Type;
                if(i == 14) g_Config.m_ClShowhudHealthAmmo = 1;
                if(i == 15) g_Config.m_ClShowhudTimer = 1;
                if(i == 16) g_Config.m_ClShowhudScore = 1;
                if(i == 17) g_Config.m_ClShowhudDDRace = 1;
                if(i == 24) g_Config.m_ClZzShowWatermark = 1;
                if(i == 25) g_Config.m_ClZzShowActiveList = 1;
                if(i == 26) g_Config.m_ClZzVisualHudStats = 1;
                if(i == 28) g_Config.m_ClShowKillMessages = 1;
                g_Config.m_ClZzCustomHud = 1;
        }
        else if(Found>=0 && !Properties) m_aHudElements[Found].m_Enabled=!m_aHudElements[Found].m_Enabled;
        if(Found<0) return;
        m_SelectedHudElement=Found;
        if(Properties)
        {
            s_HudFlyout.Open=!(WasPropertiesOpen && PreviousSelected==Found);
            s_HudFlyout.Panel=s_HudFlyout.Row=-2;
            s_HudFlyout.Pos=vec2(Menu.m_X+Menu.m_W+2,Menu.m_Y);
            s_HudFlyout.DragSliderIndex=-1;
            m_FlyoutConsumedClick=true;
        }
        SaveHudLayout();
        return;
    }

    for(int i = 0; i < m_NumHudElements; ++i)
    {
        SHudElement &Hud = m_aHudElements[i];
        if(!Hud.m_Enabled) continue;
        char aBuf[128];
        HudElementPreviewText(Hud.m_Type, Hud.m_aText, aBuf, sizeof(aBuf));

        float ScreenX = Graphics()->ScreenWidth() * (Hud.m_X / 100.0f);
        float ScreenY = Graphics()->ScreenHeight() * (Hud.m_Y / 100.0f);
        float SafeScale = std::clamp(Hud.m_Scale, 50.0f, 300.0f);
        float FontSize = 14.0f * (SafeScale / 100.0f);
        float TextW = TextRender()->TextWidth(FontSize, aBuf);
        float PadX = 8.0f * (SafeScale / 100.0f);
        float PadY = 5.0f * (SafeScale / 100.0f);
        const vec2 Size = HudPreviewSize(Hud.m_Type,TextW,FontSize,Hud.m_Scale/100.f);
        float BoxW = Size.x, BoxH = Size.y;

	float X = std::clamp(ScreenX - BoxW * .5f, 0.f, std::max(0.f, Graphics()->ScreenWidth() - BoxW));
	float Y = std::clamp(ScreenY - BoxH * .5f, 0.f, std::max(0.f, Graphics()->ScreenHeight() - BoxH));

	if(PointInRect(m_MousePos, X, Y, BoxW, BoxH))
	{
		m_DraggingHudElement = i;
		m_SelectedHudElement = i;
		m_HudDragOffset = vec2(X + BoxW * .5f, Y + BoxH * .5f) - m_MousePos;
		if(s_HudFlyout.Open && s_HudFlyout.Panel == -2)
			m_HudFlyoutDragOffset = s_HudFlyout.Pos - vec2(ScreenX, ScreenY);
		return;
	}
    }
}

void CZZClickGui::HandleHudEditorMouseUp()
{
    if(s_HudCatalogDragging) m_HudAddMenuPos=(m_MousePos-s_HudCatalogDragOffset)/MioHud::CatalogScale(Graphics()->ScreenWidth());
    s_HudCatalogDragging=s_HudCatalogScrolling=false;
    if(m_DraggingHudElement>=0 && m_DraggingHudElement<m_NumHudElements)
    {
        auto &Hud=m_aHudElements[m_DraggingHudElement];
        vec2 Center=m_MousePos+m_HudDragOffset;
        if(!Input()->KeyIsPressed(KEY_LSHIFT) && !Input()->KeyIsPressed(KEY_RSHIFT))
        {
            const float W=Graphics()->ScreenWidth(),H=Graphics()->ScreenHeight();
            if(std::abs(Center.x-W*.5f)<8) Center.x=W*.5f;
            if(std::abs(Center.y-H*.5f)<8) Center.y=H*.5f;
            for(int i=0;i<m_NumHudElements;++i)
            {
                if(i==m_DraggingHudElement || !m_aHudElements[i].m_Enabled) continue;
                const vec2 Other(W*m_aHudElements[i].m_X/100.f,H*m_aHudElements[i].m_Y/100.f);
                if(std::abs(Center.x-Other.x)<6) Center.x=Other.x;
                if(std::abs(Center.y-Other.y)<6) Center.y=Other.y;
            }
            Center.x=MioHud::SnapCenter(Center.x,W);
            Center.y=MioHud::SnapCenter(Center.y,H);
        }
        Hud.m_X=std::clamp(Center.x/Graphics()->ScreenWidth()*100.f,0.f,100.f);
        Hud.m_Y=std::clamp(Center.y/Graphics()->ScreenHeight()*100.f,0.f,100.f);
    }
    SaveHudLayout();
    m_DraggingHudElement = -1;
    m_ResizingHudElement = -1;
    m_DraggingSV = m_DraggingHue = false;
    s_HudFlyout.DragSliderIndex = -1;
    m_FlyoutConsumedClick = false;
}

bool CZZClickGui::HandleHudEditorInput(const IInput::CEvent &Event)
{
    if((Event.m_Flags & IInput::FLAG_PRESS) && (Event.m_Key==KEY_MOUSE_WHEEL_UP || Event.m_Key==KEY_MOUSE_WHEEL_DOWN))
    {
        const auto R=MioHud::AddMenu(Graphics()->ScreenWidth(),Graphics()->ScreenHeight(),m_HudAddMenuPos.x,m_HudAddMenuPos.y);
        if(PointInRect(m_MousePos,R.m_X,R.m_Y,R.m_W,R.m_H))
            m_HudCatalogScroll+=(Event.m_Key==KEY_MOUSE_WHEEL_UP?-60.f:60.f)*R.m_Scale;
        return true;
    }
	if(Event.m_Key == KEY_MOUSE_1)
	{
		if(Event.m_Flags & IInput::FLAG_PRESS)
			HandleHudEditorMouseDown();
		else if(Event.m_Flags & IInput::FLAG_RELEASE)
			HandleHudEditorMouseUp();
		return true;
	}
	if(Event.m_Key == KEY_MOUSE_2)
	{
		if(Event.m_Flags & IInput::FLAG_PRESS) HandleHudEditorRightClick();
		return true;
	}
	if((Event.m_Flags & IInput::FLAG_PRESS) && Event.m_Key == KEY_ESCAPE)
	{
		if(m_ColorPickerOpen)
		{
			m_ColorPickerOpen = false;
			m_pColorPickerTarget = nullptr;
		}
		else if(s_HudFlyout.Open && !m_EditingHudText)
		{
			s_HudFlyout.Open = false;
			SaveHudLayout();
		}
		else if(m_EditingHudText)
		{
			m_EditingHudText = false;
			s_HudTextInput.Deactivate();
		}
		else
			ExitHudEditor(true);
		return true;
	}
	if(m_ColorPickerOpen)
		return true;
	if(m_EditingHudText && m_SelectedHudElement >= 0 && m_SelectedHudElement < m_NumHudElements)
	{
		if((Event.m_Flags & IInput::FLAG_PRESS) && Event.m_Key == KEY_RETURN)
		{
			m_EditingHudText = false;
			s_HudTextInput.Deactivate();
			return true;
		}
		s_HudTextInput.ProcessInput(Event);
		m_HudTextCursorPos = int(s_HudTextInput.GetCursorOffset());
		m_HudTextSelected = s_HudTextInput.HasSelection();
	}
    return true;
}

bool CZZClickGui::OnInput(const IInput::CEvent &Event)
{
    if(!g_Config.m_ClZzClickGui) s_pFlyKeyCapture=nullptr;
    if(s_pFlyKeyCapture && (Event.m_Flags&IInput::FLAG_PRESS))
    {
        if(Event.m_Key!=KEY_ESCAPE && Event.m_Key!=KEY_MOUSE_1 && Event.m_Key!=KEY_MOUSE_2) *s_pFlyKeyCapture=(Event.m_Key==KEY_BACKSPACE || Event.m_Key==KEY_DELETE)?KEY_W:Event.m_Key;
        s_pFlyKeyCapture=nullptr; return true;
    }
    if(Event.m_Key==KEY_LCTRL || Event.m_Key==KEY_RCTRL)
    {
        const unsigned Bit=Event.m_Key==KEY_LCTRL?1u:2u;
        if(Event.m_Flags&IInput::FLAG_PRESS) s_SearchCtrlMask|=Bit;
        if(Event.m_Flags&IInput::FLAG_RELEASE) s_SearchCtrlMask&=~Bit;
    }
	UpdateGuiScaleRow();
    const float WinW=Graphics()->WindowWidth(),WinH=Graphics()->WindowHeight();
    if(WinW>0 && WinH>0)
    {
        const vec2 Native=Input()->NativeMousePos();
        const float S=g_Config.m_ClZzHudEditorActive?1.f:std::max(.01f,m_UiScale);
        m_MousePos=vec2(Native.x/WinW*Graphics()->ScreenWidth(),Native.y/WinH*Graphics()->ScreenHeight())/S;
    }

	if(MioLocked())
	{
		g_Config.m_ClZzClickGui = 0;
		g_Config.m_ClZzHudEditorActive = 0;
		GameClient()->m_Menus.SetClickGuiActive(false);
		return false;
	}
    if(g_Config.m_ClZzClickGui && g_Config.m_ClZzClickGuiStyle == 0 && !g_Config.m_ClZzHudEditorActive && !m_ColorPickerOpen && (Event.m_Flags & IInput::FLAG_PRESS) &&
       (Event.m_Key == KEY_MOUSE_WHEEL_UP || Event.m_Key == KEY_MOUSE_WHEEL_DOWN))
    {
        const float Step = Event.m_Key == KEY_MOUSE_WHEEL_UP ? -48.f : 48.f;
        if(m_PropertiesOpen && PointInRect(m_MousePos,m_PropertiesPos.x,m_PropertiesPos.y,210.f,Graphics()->ScreenHeight()/m_UiScale-m_PropertiesPos.y))
        {
            m_PropertiesScroll=std::max(0.f,m_PropertiesScroll+Step);
            return true;
        }
        int Top = -1;
        for(int i = 0; i < NUM_PANELS; ++i) if(i != 3 && !m_aCollapsed[i] && PointInRect(m_MousePos, m_aPanelRenderPos[i].x, m_aPanelRenderPos[i].y + HEADER_HEIGHT, TabWidth(i), PanelViewportHeight(i)) && (Top < 0 || m_aZOrder[i] > m_aZOrder[Top])) Top = i;
        if(Top >= 0) m_aPanelScrollTarget[Top] = std::clamp(m_aPanelScrollTarget[Top] + Step, 0.f, std::max(0.f, PanelBodyHeight(Top) - PanelViewportHeight(Top)));
        return true;
    }
    if(s_EditingSpammerText)
    {
        if(!g_Config.m_ClZzClickGui || ((Event.m_Flags & IInput::FLAG_PRESS) &&
            (Event.m_Key == KEY_ESCAPE || Event.m_Key == KEY_RETURN || Event.m_Key == KEY_KP_ENTER || Event.m_Key == KEY_MOUSE_1 || Event.m_Key == KEY_MOUSE_2)))
        {
            s_EditingSpammerText = false;
            s_pModuleTextInput->Deactivate();
            if(Event.m_Key == KEY_ESCAPE || Event.m_Key == KEY_RETURN || Event.m_Key == KEY_KP_ENTER)
                return true;
        }
        else
        {
            s_pModuleTextInput->ProcessInput(Event);
            return true;
        }
    }
    if(g_Config.m_ClZzClickGui && m_WaitingForInlineBind && (Event.m_Flags & IInput::FLAG_PRESS)) {
        m_WaitingForInlineBind = false;
        if(Event.m_Key == KEY_MOUSE_1 || Event.m_Key == KEY_MOUSE_2) return true;
        if(Event.m_Key == KEY_ESCAPE || Event.m_Key == KEY_DELETE) {
            const int OldKey = FindKeyForBind(m_aFlyoutBindCmd);
            if(OldKey != 0) GameClient()->m_Binds.Bind(OldKey, "", false, 0);
            return true;
        }
        if(Event.m_Key >= KEY_FIRST && Event.m_Key < KEY_LAST) {
            const int OldKey = FindKeyForBind(m_aFlyoutBindCmd);
            if(OldKey != 0 && OldKey != Event.m_Key) GameClient()->m_Binds.Bind(OldKey, "", false, 0);
            GameClient()->m_Binds.Bind(Event.m_Key, m_aFlyoutBindCmd, false, 0);
        }
        return true;
    }

    if((GameClient()->m_Chat.IsActive() || GameClient()->m_GameConsole.IsActive()) && !m_WaitingForBind) return false;

    if(g_Config.m_ClZzHudEditorActive)
        return HandleHudEditorInput(Event);

    if(g_Config.m_ClZzClickGui && m_WaitingForBind && (Event.m_Flags & IInput::FLAG_PRESS) && Event.m_Key != KEY_MOUSE_1) {
        m_WaitingForBind = false;
        if(Event.m_Key == KEY_ESCAPE) { g_Config.m_ClZzClickGui = 0; if(!GameClient()->m_GameConsole.IsActive()) Input()->MouseModeRelative(); return true; }
        if(Event.m_Key >= KEY_FIRST && Event.m_Key < KEY_LAST) { g_Config.m_ClZzClickGuiKey = Event.m_Key; g_Config.m_ClZzClickGuiMod = CBinds::GetModifierMask(Input()) & ~CBinds::GetModifierMaskOfKey(Event.m_Key); }
        return true;
    }

    if(g_Config.m_ClZzClickGui && !g_Config.m_ClZzHudEditorActive && (Event.m_Flags&IInput::FLAG_PRESS) && Event.m_Key==KEY_F && (s_SearchCtrlMask || Input()->KeyIsPressed(KEY_LCTRL)||Input()->KeyIsPressed(KEY_RCTRL)))
    {
        m_SearchFocused=true; m_aCollapsed[NUM_PANELS-1]=false;
        BringToFront(NUM_PANELS-1); RefreshSearchResults(); return true;
    }
    if(g_Config.m_ClZzClickGui && m_SearchFocused && Event.m_Key != KEY_MOUSE_1 && Event.m_Key != KEY_MOUSE_2)
    {
        if(Event.m_Flags & IInput::FLAG_PRESS)
        {
            if(Event.m_Key == KEY_ESCAPE || Event.m_Key == KEY_RETURN) { m_SearchFocused=false; if(Event.m_Key==KEY_ESCAPE) { m_aSearchBuf[0]=0; RefreshSearchResults(); } return true; }
            if(Event.m_Key == KEY_BACKSPACE)
            {
                const int Len = str_length(m_aSearchBuf);
                if(Len > 0) m_aSearchBuf[Len - 1] = '\0';
                RefreshSearchResults();
                return true;
            }
            const char c = SearchKeyToChar(Event.m_Key);
            if(c)
            {
                const int Len = str_length(m_aSearchBuf);
                if(Len < (int)sizeof(m_aSearchBuf) - 1) { m_aSearchBuf[Len] = c; m_aSearchBuf[Len + 1] = '\0'; RefreshSearchResults(); }
            }
        }
        return true;
    }

    const int EventModifierMask = CBinds::GetModifierMask(Input()) & ~CBinds::GetModifierMaskOfKey(Event.m_Key);
    int LegacyGuiKey = Input()->FindKeyByName(g_Config.m_ClClickGuiKey);
    if(LegacyGuiKey <= KEY_FIRST || LegacyGuiKey >= KEY_LAST)
        LegacyGuiKey = KEY_INSERT;
    const bool ConfiguredGuiKey = g_Config.m_ClZzClickGuiKey != KEY_UNKNOWN && Event.m_Key == g_Config.m_ClZzClickGuiKey && EventModifierMask == g_Config.m_ClZzClickGuiMod;
    const bool LegacyGuiToggle = Event.m_Key == LegacyGuiKey && EventModifierMask == 0;
    if((Event.m_Flags & IInput::FLAG_PRESS) && (ConfiguredGuiKey || LegacyGuiToggle)) {
        g_Config.m_ClZzClickGui ^= 1;
        if(g_Config.m_ClZzClickGuiStyle == 1)
            GameClient()->m_Menus.SetClickGuiActive(g_Config.m_ClZzClickGui != 0);
        m_WaitingForBind = false;
        if(!g_Config.m_ClZzClickGui && !GameClient()->m_GameConsole.IsActive())
            Input()->MouseModeRelative();
        else if(g_Config.m_ClZzClickGui && !GameClient()->m_GameConsole.IsActive())
        {
            if(g_Config.m_ClZzClickGuiStyle == 1)
                Input()->MouseModeRelative();
            else
                Input()->MouseModeAbsolute();
        }
        return true;
    }
    if(g_Config.m_ClZzClickGuiStyle == 1 && !g_Config.m_ClZzHudEditorActive)
        return false;
    if(!g_Config.m_ClZzClickGui && !g_Config.m_ClZzHudEditorActive && m_Anim <= 0.0f) return false;
    if((Event.m_Flags & IInput::FLAG_PRESS) && Event.m_Key == KEY_ESCAPE) { if(m_PropertiesOpen) { m_PropertiesOpen=false; return true; } g_Config.m_ClZzClickGui = 0; m_WaitingForBind = false; if(!GameClient()->m_GameConsole.IsActive()) Input()->MouseModeRelative(); return true; }
    if(!g_Config.m_ClZzClickGui) return false;
    if((Event.m_Flags & IInput::FLAG_PRESS) && Event.m_Key == KEY_MOUSE_1) { HandleMouseDown(); return true; }
    if((Event.m_Flags & IInput::FLAG_PRESS) && Event.m_Key == KEY_MOUSE_2) { HandleRightClick(); return true; }
    if((Event.m_Flags & IInput::FLAG_RELEASE) && Event.m_Key == KEY_MOUSE_1) { HandleMouseUp(); return true; }

    return g_Config.m_ClZzClickGui != 0 || g_Config.m_ClZzHudEditorActive != 0;
}

bool CZZClickGui::OnCursorMove(float x, float y, IInput::ECursorType CursorType)
{
	if(MioLocked())
		return false;
	if(g_Config.m_ClZzHudEditorActive)
		return true;
	if(g_Config.m_ClZzClickGuiStyle == 1)
		return false;
	return g_Config.m_ClZzClickGui != 0;
}

// Mio phone: always-available on-screen buttons. One tap opens the ClickGUI
// or toggles the fly function. They are drawn outside every control layout,
// so they work the same with touch controls, direct touch, mouse and gamepad.
// Touches do not generate mouse events on Android (SDL_TOUCH_MOUSE_EVENTS=0),
// so the finger state and the mouse state are combined manually. The buttons
// live on the left screen edge, vertically centered, in framebuffer pixels.
void CZZClickGui::MioRenderTouchButtons()
{
    if(g_Config.m_ClZzHudEditorActive)
        return; // the HUD editor drags its own elements
    if(GameClient()->m_Menus.IsActive() || GameClient()->m_GameConsole.IsActive() || GameClient()->m_Chat.IsActive())
        return;
    const bool GuiShown = g_Config.m_ClMioTouchGuiButton != 0;
    const bool FlyShown = g_Config.m_ClMioTouchFlyButton != 0 && !g_Config.m_ClZzClickGui;
    if(!GuiShown && !FlyShown)
        return;

    const float RawW = (float)Graphics()->ScreenWidth();
    const float RawH = (float)Graphics()->ScreenHeight();
    const float WinW = (float)Graphics()->WindowWidth();
    const float WinH = (float)Graphics()->WindowHeight();
    const vec2 Native = Input()->NativeMousePos();
    const vec2 MousePx = (WinW > 0.0f && WinH > 0.0f) ? vec2(Native.x / WinW * RawW, Native.y / WinH * RawH) : Native;
    const auto &vFingers = Input()->TouchFingerStates();
    vec2 PointerPx = MousePx;
    bool AnyPressed = Input()->KeyIsPressed(KEY_MOUSE_1);
    if(!vFingers.empty())
    {
        PointerPx = vec2(vFingers.front().m_Position.x * RawW, vFingers.front().m_Position.y * RawH);
        AnyPressed = true;
    }

    const float Size = std::max(48.0f, RawH * 0.045f);
    const float Center = RawH * 0.5f;
    const float Gap = 6.0f;

    Graphics()->MapScreen(0.0f, 0.0f, RawW, RawH);

    if(FlyShown)
    {
        const float FlyY = Center - (GuiShown ? (Size + Gap) * 0.5f : Size * 0.5f);
        const bool Flying = GameClient()->m_WFlyViewActive || GameClient()->m_SoloFlyViewActive;
        if(MioTouchButton("FLY", FlyY, Size, Flying, m_TouchFlyBtnPressed, AnyPressed, PointerPx))
        {
            if(Flying)
            {
                // One tap stops every fly mode; the tees keep their place.
                g_Config.m_ClZzWFlyEnabled = 0;
                g_Config.m_ClMioJetFly = 0;
                g_Config.m_ClMioHookRide = 0;
            }
            else
            {
                // Autofly: with cl_mio_auto_fly_always the flight starts right
                // away, without the activation key. The tees stay in game and
                // fly toward the camera goal (drag anywhere to steer).
                g_Config.m_ClZzWFlyEnabled = 1;
            }
        }
    }
    if(GuiShown)
    {
        const float GuiY = Center + (FlyShown ? (Size + Gap) * 0.5f : -Size * 0.5f);
        if(MioTouchButton("GUI", GuiY, Size, g_Config.m_ClZzClickGui != 0, m_TouchGuiBtnPressed, AnyPressed, PointerPx))
        {
            g_Config.m_ClZzClickGui ^= 1;
            if(g_Config.m_ClZzClickGuiStyle == 1)
                GameClient()->m_Menus.SetClickGuiActive(g_Config.m_ClZzClickGui != 0);
            m_WaitingForBind = false;
            if(!g_Config.m_ClZzClickGui)
            {
                if(!GameClient()->m_GameConsole.IsActive())
                    Input()->MouseModeRelative();
            }
            else if(g_Config.m_ClZzClickGuiStyle == 1)
                Input()->MouseModeRelative();
            else
                Input()->MouseModeAbsolute();
        }
    }
    TextRender()->TextColor(1.0f, 1.0f, 1.0f, 1.0f);
}

bool CZZClickGui::MioTouchButton(const char *pLabel, float Y, float Size, bool Active, bool &WasPressed, bool AnyPressed, const vec2 &MousePx)
{
    const float X = 10.0f;
    const bool Inside = MousePx.x >= X && MousePx.x < X + Size && MousePx.y >= Y && MousePx.y < Y + Size;
    bool Clicked = false;
    if(!AnyPressed)
        WasPressed = false;
    else if(!WasPressed)
    {
        WasPressed = true;
        Clicked = Inside;
    }

    const ColorRGBA Border = Active ? CUi::ms_ClickGuiAccent.WithAlpha(0.85f) : ColorRGBA(0.62f, 0.72f, 0.92f, 0.38f);
    const ColorRGBA Background = Active ? ColorRGBA(0.09f, 0.16f, 0.29f, 0.88f) : ColorRGBA(0.04f, 0.06f, 0.11f, 0.82f);
    const ColorRGBA Text = Active ? ColorRGBA(0.62f, 0.93f, 1.0f, 1.0f) : ColorRGBA(0.84f, 0.89f, 1.0f, 0.92f);
    Graphics()->DrawRect(X - 1.5f, Y - 1.5f, Size + 3.0f, Size + 3.0f, Border, IGraphics::CORNER_ALL, Size * 0.30f);
    Graphics()->DrawRect(X, Y, Size, Size, Background, IGraphics::CORNER_ALL, Size * 0.28f);
    CUIRect LabelRect{X, Y, Size, Size};
    TextRender()->TextColor(Text);
    Ui()->DoLabel(&LabelRect, pLabel, Size * 0.30f, TEXTALIGN_MC);
    return Clicked;
}

void CZZClickGui::OnRender()
{
    TrackModuleChanges(g_Config.m_ClZzBetterChatEchoReport,[&](const char *pName,bool Enabled) {
        GameClient()->m_Chat.Echo(MioChatStyle::Toggle(pName,Enabled).c_str());
    });
    if(!Input()->KeyIsPressed(KEY_LCTRL) && !Input()->KeyIsPressed(KEY_RCTRL)) s_SearchCtrlMask=0;
    SyncIrcPort();
    m_HudEditorAnim=g_Config.m_ClZzClickGuiAnimations?MioReferenceUI::Fade(m_HudEditorAnim,g_Config.m_ClZzHudEditorActive!=0,Client()->RenderFrameTime()):(g_Config.m_ClZzHudEditorActive?1.f:0.f);
    if(m_HudEditorAnim<=0) { m_HudEditorClosing=false; }
    if(s_EditingSpammerText && !g_Config.m_ClZzClickGui)
    {
        s_EditingSpammerText = false;
        s_pModuleTextInput->Deactivate();
    }
	UpdateGuiScaleRow();
	if(MioLocked())
	{
		g_Config.m_ClZzClickGui = 0;
		g_Config.m_ClZzHudEditorActive = 0;
		GameClient()->m_Menus.SetClickGuiActive(false);
		return;
	}
	MioRenderTouchButtons();
	if(!g_Config.m_ClZzClickGui && !g_Config.m_ClZzHudEditorActive && !m_WasOpen &&
		m_Anim <= 0.0f && !m_HudEditorClosing && !GameClient()->m_Menus.IsClickGuiActive())
		return;
	const auto &FontFaces = *TextRender()->GetCustomFaces();
	const int FontCount = std::min(int(FontFaces.size()), 256);
	static int s_LastFont = -1;
	for(int i = 0; i < FontCount; ++i)
		s_apClientFonts[i] = FontFaces[i].c_str();
	if(FontCount > 0)
	{
		for(auto &Row:s_aClientRows) if(Row.m_pValue==&CConfig::m_ClMioFontChoice) { Row.m_Max=FontCount-1; Row.m_NumOptions=FontCount; }
		if(s_LastFont < 0)
			for(int i = 0; i < FontCount; ++i)
				if(str_comp(g_Config.m_TcCustomFont, FontFaces[i].c_str()) == 0)
					g_Config.m_ClMioFontChoice = i;
		g_Config.m_ClMioFontChoice = std::clamp(g_Config.m_ClMioFontChoice, 0, FontCount - 1);
		if(s_LastFont >= 0 && s_LastFont != g_Config.m_ClMioFontChoice)
		{
			str_copy(g_Config.m_TcCustomFont, FontFaces[g_Config.m_ClMioFontChoice].c_str());
			TextRender()->SetCustomFace(g_Config.m_TcCustomFont);
		}
		s_LastFont = g_Config.m_ClMioFontChoice;
	}
    const bool Open = g_Config.m_ClZzClickGui != 0;
    if(Open!=m_WasOpen) UiSound(GameClient(),Open?2:3);
    static int LastExpandedPanel=-1,LastExpandedRow=-1;
    if((Open && !m_WasOpen) || (m_ExpandedPanel>=0 && (LastExpandedPanel!=m_ExpandedPanel || LastExpandedRow!=m_ExpandedRow)))
    {
        ++s_FillEpoch;
        if(Open && !m_WasOpen) for(auto &Panel:m_aaToggleAnim) for(float &Value:Panel) Value=0;
    }
    LastExpandedPanel=m_ExpandedPanel; LastExpandedRow=m_ExpandedRow;

    if(g_Config.m_ClZzClickGuiStyle == 1 && !g_Config.m_ClZzHudEditorActive)
    {
        if(Open != GameClient()->m_Menus.IsClickGuiActive())
            GameClient()->m_Menus.SetClickGuiActive(Open);
        if(!Open)
        {
            if(m_WasOpen && !GameClient()->m_GameConsole.IsActive())
                Input()->MouseModeRelative();
            m_WasOpen = false;
        }
        else
        {
            m_WasOpen = true;
            if(!GameClient()->m_GameConsole.IsActive())
                Input()->MouseModeRelative();
        }
        return;
    }
    if(!Open && m_WasOpen)
    {
        if(!GameClient()->m_GameConsole.IsActive()) Input()->MouseModeRelative();
        m_aSearchBuf[0] = '\0';
        m_SearchFocused = false;
        m_NumSearchResults = 0;
        m_DragSearchSliderIndex = -1;
    }
    m_WasOpen = Open;
    const bool Animate = g_Config.m_ClZzClickGuiAnimations != 0;
    const float DeltaTime = std::max(Client()->RenderFrameTime(), 0.0f);
    const float SpeedScale = g_Config.m_ClZzAnimationSpeed / 100.0f;
    m_Anim = Animate ? MioReferenceUI::Fade(m_Anim,Open,DeltaTime,SpeedScale*.5f) : (Open ? 1.0f : 0.0f);
    if(std::abs(m_Anim - (Open ? 1.0f : 0.0f)) < 0.001f) m_Anim = Open ? 1.0f : 0.0f;
    if(!g_Config.m_ClZzHudEditorActive && !m_HudEditorClosing && m_Anim <= 0.0f && !Open) { if(!GameClient()->m_GameConsole.IsActive()) Input()->MouseModeRelative(); return; }

    const float RawScreenW = (float)Graphics()->ScreenWidth();
    const float RawScreenH = (float)Graphics()->ScreenHeight();

    // Smooth real-time Classic GUI scale interpolation (limit 50-120)
    static float s_SmoothClassicScale = 100.0f;
    static bool s_ClassicScaleInited = false;
    const float TargetScale = (float)std::clamp(g_Config.m_ClZzClassicGuiScale, 50, 120);
    if(!s_ClassicScaleInited)
    {
        s_SmoothClassicScale = TargetScale;
        s_ClassicScaleInited = true;
    }
    else
    {
        s_SmoothClassicScale = SmoothValue(s_SmoothClassicScale, TargetScale, DeltaTime, 14.0f * SpeedScale);
        if(std::abs(s_SmoothClassicScale - TargetScale) < 0.05f)
            s_SmoothClassicScale = TargetScale;
    }
    const float FitScale=MioReferenceUI::FitScale(RawScreenW);
    m_UiScale=std::max(.25f,FitScale*std::min(1.f,s_SmoothClassicScale/90.f));
    // HUD coordinates and typography use the same framebuffer pixels as the live HUD.
    if(g_Config.m_ClZzHudEditorActive || m_HudEditorClosing)
	    m_UiScale = 1.f;

    const float ScreenW = RawScreenW / m_UiScale;
    const float ScreenH = RawScreenH / m_UiScale;
    const float WinW = (float)Graphics()->WindowWidth();
    const float WinH = (float)Graphics()->WindowHeight();
    if(WinW > 0.0f && WinH > 0.0f)
    {
        const vec2 NativeMouse = Input()->NativeMousePos();
        m_MousePos = vec2((NativeMouse.x / WinW) * RawScreenW, (NativeMouse.y / WinH) * RawScreenH) * (1.0f / m_UiScale);
    }
    else
    {
        m_MousePos = Input()->NativeMousePos() * (1.0f / m_UiScale);
    }

    if(!m_PositionsInitialized) InitializePositions(ScreenW, ScreenH);
    if((Open || g_Config.m_ClZzHudEditorActive) && !GameClient()->m_GameConsole.IsActive()) Input()->MouseModeAbsolute();

    for(int p=0;p<NUM_PANELS;++p) {
        const float Max = std::max(0.f, PanelBodyHeight(p) - PanelViewportHeight(p));
        if(m_DragScrollPanel == p) {
            if(!Input()->KeyIsPressed(KEY_MOUSE_1)) m_DragScrollPanel = -1;
            else m_aPanelScrollTarget[p] = (m_MousePos.y - m_aPanelRenderPos[p].y - HEADER_HEIGHT) / std::max(1.f,PanelViewportHeight(p)) * Max;
        }
        m_aPanelScrollTarget[p] = std::clamp(m_aPanelScrollTarget[p],0.f,Max);
        m_aPanelScroll[p] = std::clamp(SmoothValue(m_aPanelScroll[p],m_aPanelScrollTarget[p],DeltaTime,20.f),0.f,Max);
    }
    if(m_pDragSettingValue) {
        if(AnchoredSetting(m_pDragSettingValue)) {
            const vec2 NativeMouse = Input()->NativeMousePos();
            const float DeltaX = NativeMouse.x - m_ScaleDragStartNativeX;
            const float TrackW = std::max(1.0f, m_ScaleDragStartTrackW);
            const float DeltaPercent = DeltaX / TrackW;
            const int Step = std::max(1, m_DragSettingStep);
            int Val = m_ScaleDragStartVal + (int)std::round((DeltaPercent * (m_DragSettingMax - m_DragSettingMin)) / Step) * Step;
            *m_pDragSettingValue = std::clamp(Val, m_DragSettingMin, m_DragSettingMax);
        } else {
            const float TrackW = std::max(1.0f, m_DragSettingTrackW);
            const int Step = std::max(1, m_DragSettingStep);
            float P = std::clamp((m_MousePos.x - m_DragSettingTrackX) / TrackW, 0.0f, 1.0f);
            int Val = m_DragSettingMin + (int)std::round((P * (m_DragSettingMax - m_DragSettingMin)) / Step) * Step;
            *m_pDragSettingValue = std::clamp(Val, m_DragSettingMin, m_DragSettingMax);
        }
    }
    if(m_DragSearchSliderIndex >= 0 && m_DragSearchSliderIndex < m_NumSearchResults)
    {
        const int Panel = m_aSearchResultPanel[m_DragSearchSliderIndex];
        const int RowIndex = m_aSearchResultRow[m_DragSearchSliderIndex];
        const SRow &Row = s_aPanels[Panel].m_pRows[RowIndex];
        if(Row.m_pValue == &CConfig::m_ClZzClassicGuiScale)
        {
            const vec2 NativeMouse = Input()->NativeMousePos();
            const float DeltaX = NativeMouse.x - m_ScaleDragStartNativeX;
            const float TrackW = std::max(1.0f, m_ScaleDragStartTrackW);
            const float DeltaPercent = DeltaX / TrackW;
            const int Step = std::max(1, Row.m_Step);
            int Value = m_ScaleDragStartVal + (int)std::round((DeltaPercent * (Row.m_Max - Row.m_Min)) / Step) * Step;
            g_Config.m_ClZzClassicGuiScale = std::clamp(Value, Row.m_Min, Row.m_Max);
        }
        else
        {
            const vec2 SearchPos = m_aPanelRenderPos[NUM_PANELS - 1];
            const float TrackX = SearchPos.x + BODY_PADDING + 5.0f;
            const float TrackW = std::max(1.0f, TabWidth(Panel) - BODY_PADDING * 2.0f - 10.0f);
            const float Percent = std::clamp((m_MousePos.x - TrackX) / TrackW, 0.0f, 1.0f);
            const int Step = std::max(1, Row.m_Step);
            int Value = Row.m_Min + (int)std::round((Percent * (Row.m_Max - Row.m_Min)) / Step) * Step;
            RowVal(Row) = std::clamp(Value, Row.m_Min, Row.m_Max);
        }
    }

    if(g_Config.m_ClZzHudEditorActive)
    {
        if(m_DraggingHudElement >= 0 && m_DraggingHudElement < m_NumHudElements)
        {
            SHudElement &E = m_aHudElements[m_DraggingHudElement];
	    const vec2 NewCenter = m_MousePos + m_HudDragOffset;
	    E.m_X = std::clamp(NewCenter.x / ScreenW * 100.0f, 0.0f, 100.0f);
	    E.m_Y = std::clamp(NewCenter.y / ScreenH * 100.0f, 0.0f, 100.0f);
	}
	if(m_ResizingHudElement >= 0 && m_ResizingHudElement < m_NumHudElements)
	{
		SHudElement &E = m_aHudElements[m_ResizingHudElement];
		const vec2 Center(ScreenW * (E.m_X / 100.0f), ScreenH * (E.m_Y / 100.0f));
		const float Dist = distance(m_MousePos, Center);
		E.m_Scale = std::clamp(Dist * 2.0f, 50.0f, 300.0f);
	}
    }

    const float MioW = std::min(ScreenW-28.f,std::max(280.f,TextRender()->TextWidth(14.f,"Donate: dalink.to/axelmiorix")+20.f)); const float MioH = 26.0f;
    const float MioX = 14.f;
    const float MioBaseY = ScreenH - 14.0f - MioH;
    const float MioHoverY0 = MioBaseY - 56.0f - 4.0f;
    const float MioHoverY1 = MioBaseY + MioH + 4.0f;
    const bool MioHovered = Open && !g_Config.m_ClZzHudEditorActive && PointInRect(m_MousePos, MioX - 4.0f, MioHoverY0, MioW + 8.0f, MioHoverY1 - MioHoverY0);
    s_MioButton.Expanded = MioHovered;

    for(int i=0;i<NUM_PANELS;++i)
        if(!m_DraggingPanel || i!=m_DragPanel) m_aPanelPos[i]=vec2(std::clamp(float(g_Config.*s_aTabX[i])+LayoutOffset(i).x,0.f,ScreenW-30.f),std::clamp(float(g_Config.*s_aTabY[i])+LayoutOffset(i).y,0.f,ScreenH-HEADER_HEIGHT));
    if(m_DraggingPanel && m_DragPanel >= 0) {
        vec2 NewPos = m_MousePos - m_DragOffset;
        m_aPanelPos[m_DragPanel] = vec2(std::clamp(NewPos.x, 0.f, ScreenW - 55.0f), std::clamp(NewPos.y, 0.0f, ScreenH - HEADER_HEIGHT));
        g_Config.*s_aTabX[m_DragPanel]=int(std::round(m_aPanelPos[m_DragPanel].x-LayoutOffset(m_DragPanel).x));
        g_Config.*s_aTabY[m_DragPanel]=int(std::round(m_aPanelPos[m_DragPanel].y-LayoutOffset(m_DragPanel).y));
    }
    for(int Panel = 0; Panel < NUM_PANELS; ++Panel) { const float DragResponse = Panel == m_DragPanel ? 28.0f : 18.0f; m_aPanelRenderPos[Panel] = Animate ? SmoothPosition(m_aPanelRenderPos[Panel], m_aPanelPos[Panel], DeltaTime, DragResponse * SpeedScale) : m_aPanelPos[Panel]; }
    if(m_DragSliderPanel >= 0 && m_DragSliderRow >= 0) UpdateSlider(m_DragSliderPanel, m_DragSliderRow);

    if(m_LastTheme != g_Config.m_ClZzTheme) { m_LastTheme = g_Config.m_ClZzTheme; m_ThemePulse = 1.0f; }
    m_ThemePulse = Animate ? SmoothValue(m_ThemePulse, 0.0f, DeltaTime, 4.5f * SpeedScale) : 0.0f;

    SZZThemePalette TargetPalette = GetZZThemePalette(g_Config.m_ClZzTheme, color_cast<ColorRGBA>(ColorHSLA(g_Config.m_UiColor, true)));
    if(g_Config.m_ClMioGuiCustom) {
        TargetPalette.m_Accent = color_cast<ColorRGBA>(ColorHSLA(g_Config.m_ClMioGuiAccent));
        TargetPalette.m_AccentAlt = TargetPalette.m_Accent;
        TargetPalette.m_Panel = color_cast<ColorRGBA>(ColorHSLA(g_Config.m_ClMioGuiPanel));
        TargetPalette.m_Background = TargetPalette.m_Panel;
        TargetPalette.m_Text = color_cast<ColorRGBA>(ColorHSLA(g_Config.m_ClMioGuiText));
    }
    const float ThemeBlend = Animate ? SmoothFactor(DeltaTime, 7.0f * SpeedScale) : 1.0f;
    m_RenderPalette.m_pName = TargetPalette.m_pName;
    m_RenderPalette.m_Accent = ZZThemeLerp(m_RenderPalette.m_Accent, TargetPalette.m_Accent, ThemeBlend);
    m_RenderPalette.m_AccentAlt = ZZThemeLerp(m_RenderPalette.m_AccentAlt, TargetPalette.m_AccentAlt, ThemeBlend);
    m_RenderPalette.m_Background = ZZThemeLerp(m_RenderPalette.m_Background, TargetPalette.m_Background, ThemeBlend);
    m_RenderPalette.m_Panel = ZZThemeLerp(m_RenderPalette.m_Panel, TargetPalette.m_Panel, ThemeBlend);
    m_RenderPalette.m_PanelHover = ZZThemeLerp(m_RenderPalette.m_PanelHover, TargetPalette.m_PanelHover, ThemeBlend);
    m_RenderPalette.m_Text = ZZThemeLerp(m_RenderPalette.m_Text, TargetPalette.m_Text, ThemeBlend);
    m_RenderPalette.m_TextMuted = ZZThemeLerp(m_RenderPalette.m_TextMuted, TargetPalette.m_TextMuted, ThemeBlend);

    const SZZThemePalette &Palette = m_RenderPalette;
    const float Eased = Animate ? m_Anim * m_Anim * (3.0f - 2.0f * m_Anim) : m_Anim;
    Graphics()->MapScreen(0.0f, 0.0f, ScreenW, ScreenH); Graphics()->TextureClear();
    const float BackdropSoftness = std::clamp(g_Config.m_ClZzClickGuiBackdropSoftness / 100.0f, 0.0f, 1.0f);
    Graphics()->DrawRect(0.0f, 0.0f, ScreenW, ScreenH, ColorRGBA(0.0f, 0.0f, 0.0f, 1.0f).WithAlpha(0.0f * Eased), IGraphics::CORNER_NONE, 0.0f);

    // Mio: real background blur behind the ClickGUI. It is rendered before any panel,
    // so only the world behind the GUI gets blurred, never the GUI itself.
    {
        bool Captured = false;
        if(std::max(Eased,m_HudEditorAnim)>0.f && g_Config.m_ClZzVisualBlur != 0)
        {
            Captured = ZZGlass::Capture(Graphics(), g_Config.m_ClZzVisualBlurStrength);
            if(Captured && g_Config.m_ClMioBlurArea == 0)
                ZZGlass::DrawFullscreenBlur(Graphics(), ScreenW, ScreenH, Eased);
            else if(!Captured && g_Config.m_ClMioBlurArea == 0) // fallback for backends without backdrop support: simple dim
                Graphics()->DrawRect(0.0f, 0.0f, ScreenW, ScreenH, ColorRGBA(0.01f, 0.01f, 0.03f, std::clamp(g_Config.m_ClZzVisualBlurStrength / 100.0f, 0.0f, 0.6f) * Eased), IGraphics::CORNER_NONE, 0.0f);
        }
        // Refraction uses the sharp capture; only the Blur switch builds a blur chain.
        if(!Captured && std::max(Eased,m_HudEditorAnim)>0.f && ZZGlass::Active(Graphics()))
            ZZGlass::CaptureSharp(Graphics());
    }

    if(g_Config.m_ClZzHudEditorActive || m_HudEditorClosing)
    {
        if(!m_HudLayoutLoaded) LoadHudLayout();
        RenderHudEditor(ScreenW, ScreenH);
        if(m_ColorPickerOpen) RenderColorPickerFlyout(1.0f);
        TextRender()->TextColor(1.0f, 1.0f, 1.0f, 1.0f);
        return;
    }

    if (g_Config.m_ClZzClickGuiStyle == 1) {
        RenderModernGUI(Eased);
        if(m_ColorPickerOpen) RenderColorPickerFlyout(Eased);
        TextRender()->TextColor(1.0f, 1.0f, 1.0f, 1.0f);
        return;
    }

    int Order[NUM_PANELS]; std::iota(std::begin(Order), std::end(Order), 0);
    std::sort(std::begin(Order), std::end(Order), [this](int A, int B) { return m_aZOrder[A] < m_aZOrder[B]; });
    s_pUiHovered=nullptr;
    m_AnyRowHovered = false; // Reset before the panel loop; RenderPanel sets it true when a row is hovered
    for(int Index = 0; Index < NUM_PANELS; ++Index) {
        const int Panel = Order[Index];
        if(Panel == 3) continue;
        vec2 Pos = m_aPanelRenderPos[Panel];
        if(PointInRect(m_MousePos, Pos.x, Pos.y, TabWidth(Panel), HEADER_HEIGHT + PanelViewportHeight(Panel) * m_aCollapseAnim[Panel]))
        {
            m_AnyRowHovered = false;
            s_Tooltip.HoverPanel = s_Tooltip.HoverRow = -1;
        }
        const float PanelPhase=Eased;
        const float PanelEase = Animate ? 1.0f - std::pow(1.0f - PanelPhase, 3.0f) : PanelPhase;
	// Fade on open without moving the interactive tab bounds.
	RenderPanel(Panel, Pos, Eased);
    }

    if(s_pUiHovered && s_pUiHovered!=s_pUiLastHovered && Open) UiSound(GameClient(),0);
    s_pUiLastHovered=s_pUiHovered;
    RenderModuleProperties(Eased);

    // Better Tips: draw the tooltip AFTER all panels so subsequent panels can't paint over it
    RenderClassicTooltip(Eased, ScreenW, ScreenH);

    s_MioButton.Anim = SmoothValue(s_MioButton.Anim, s_MioButton.Expanded ? 1.0f : 0.0f, DeltaTime, 12.0f * SpeedScale);
    const float MioOffsetY = -s_MioButton.Anim * 56.0f;
    const float MioDrawY = MioBaseY + MioOffsetY;
    const float GlassAlpha = std::clamp(g_Config.m_ClZzClickGuiGlassAlpha / 100.0f, 0.10f, 1.0f);

    DrawShaderRoundRect(MioX, MioDrawY, MioW, MioH, ColorRGBA(0,0,0,.70f*Eased), IGraphics::CORNER_ALL, 4.0f, 1.0f, Palette.m_Accent.WithAlpha(0.40f * Eased));
    DrawText(MioX + 10.0f, MioDrawY + 5.0f, 12.5f, "Mio Client " UI_CLIENT_VERSION_LABEL, Palette.m_Text.WithAlpha(Eased));

    if(s_MioButton.Anim > 0.01f) {
        const float LinkH = 46.0f; const float LinkY = MioDrawY + MioH + 4.0f;
        DrawShaderRoundRect(MioX, LinkY, MioW, LinkH, ColorRGBA(0,0,0,.70f*Eased*s_MioButton.Anim), IGraphics::CORNER_ALL, 4.0f, 1.0f, Palette.m_Accent.WithAlpha(0.30f * Eased * s_MioButton.Anim));
        DrawText(MioX + 8.0f, LinkY + 7.0f, 11.0f, "TG: t.me/ddnetsam", ColorRGBA(1,1,1,1).WithAlpha(Eased * s_MioButton.Anim));
        DrawText(MioX + 8.0f, LinkY + 25.0f, 11.0f, "Donate: dalink.to/axelmiorix", ColorRGBA(1,1,1,1).WithAlpha(Eased * s_MioButton.Anim));
    }

    {
        const char *Hint="Ctrl + F to activate search";
        const float Pulse=.35f+.65f*(.5f+.5f*std::sin(LocalTime()*2.4f));
        TextRender()->TextColor(Pulse,Pulse,Pulse,Eased);
        CTextCursor HintCursor; HintCursor.SetPosition(vec2(ScreenW-TextRender()->TextWidth(14.f,Hint)-14.f,ScreenH-22.f)); HintCursor.m_FontSize=14.f;
        const unsigned HintFlags=TextRender()->GetRenderFlags();
        TextRender()->SetRenderFlags(HintFlags|TEXT_RENDER_FLAG_ONE_TIME_USE);
        STextContainerIndex HintText;
        TextRender()->CreateTextContainer(HintText,&HintCursor,Hint);
        if(HintText.Valid()) { TextRender()->RenderTextContainer(HintText,ColorRGBA(1,1,1,1),ColorRGBA(0,0,0,0)); TextRender()->DeleteTextContainer(HintText); }
        TextRender()->SetRenderFlags(HintFlags);
    }

    if(m_ColorPickerOpen) RenderColorPickerFlyout(1.0f);

    TextRender()->TextColor(1.0f, 1.0f, 1.0f, 1.0f);
}

void CZZClickGui::DrawShaderShadow(float X, float Y, float W, float H, float Radius, float ShadowSize, float ShadowAlpha)
{
    if(ShadowAlpha <= 0.001f || ShadowSize <= 0.0f)
        return;

    const int Passes = 5;
    for(int i = Passes; i >= 1; --i)
    {
        float Progress = (float)i / (float)Passes;
        float Spread = ShadowSize * Progress;
        float Alpha = (ShadowAlpha / (float)Passes) * (1.0f - Progress * 0.45f);
        float OffsetY = Spread * 0.35f;
        Graphics()->DrawRect(X - Spread, Y - Spread * 0.65f + OffsetY, W + Spread * 2.0f, H + Spread * 2.0f,
            ColorRGBA(0.0f, 0.0f, 0.0f, Alpha), IGraphics::CORNER_ALL, Radius + Spread * 0.5f);
    }
}

void CZZClickGui::DrawLiquidGlassRect(float X, float Y, float W, float H, const ColorRGBA &BaseColor, const ColorRGBA &AccentColor, float Radius, float BorderWidth, const ColorRGBA &BorderColor, float RimIntensity, float GlassVolume)
{
    Radius = g_Config.m_ClMioGuiRounded ? float(g_Config.m_ClMioGuiRadius) : 0.f;
    if(!g_Config.m_ClMioGuiBorders) BorderWidth=0.f;
    if(W <= 0.0f || H <= 0.0f)
        return;

    const float Alpha = BaseColor.a;
    if(Alpha <= 0.001f && (BorderWidth <= 0.0f || BorderColor.a <= 0.001f))
        return;

    const float DepthR = std::clamp(Radius, 0.0f, std::min(W, H) * 0.5f);

    // 1. Soft Ambient Drop Shadow under the glass body (iOS 26 deep elevation)
    if(Alpha > 0.05f)
    {
        const float ShadowSpread = std::clamp(DepthR * 0.45f, 3.0f, 16.0f);
        const float ShadowAlpha = 0.22f * Alpha * GlassVolume;
        Graphics()->DrawRect(X - ShadowSpread * 0.5f, Y - ShadowSpread * 0.3f + 3.0f,
            W + ShadowSpread, H + ShadowSpread,
            ColorRGBA(0.0f, 0.0f, 0.0f, ShadowAlpha), IGraphics::CORNER_ALL, DepthR + ShadowSpread * 0.4f);
    }

    // Mio: real liquid glass shader for panel sized rectangles (small widgets keep the light-weight version)
    if(ZZGlass::Active(Graphics()) && W >= 40.0f && H >= 22.0f && Alpha > 0.02f)
    {
        IGraphics::SBackdropRect Glass = ZZGlass::Style(X, Y, W, H, DepthR, IGraphics::CORNER_ALL, std::clamp(Alpha * 1.1f, 0.0f, 1.0f));
        Glass.m_Tint = ColorRGBA(BaseColor.r, BaseColor.g, BaseColor.b, std::clamp(0.28f + 0.20f * GlassVolume, 0.0f, 0.65f));
        Glass.m_RimLight *= std::clamp(RimIntensity, 0.0f, 1.0f);
        // Shade the complete rounded perimeter in the existing lens pass.
        // A separate top strip made only the title edge appear outlined.
        Glass.m_BorderWidth = BorderWidth > 0.1f ? std::clamp(BorderWidth, 0.8f, 2.0f) : 0.0f;
        Glass.m_BorderColor = BorderColor;
        if(ZZGlass::Draw(Graphics(), Glass))
            return;
    }

    // 2. Translucent Base Glass Body with Volumetric Depth Gradient
    // Deep frosted backdrop layer
    Graphics()->DrawRect(X, Y, W, H, BaseColor.WithAlpha(BaseColor.a * 0.88f), IGraphics::CORNER_ALL, DepthR);

    // Subtle internal optical lens core (simulates glass thickness light transmission)
    if(GlassVolume > 0.05f && W > 12.0f && H > 12.0f)
    {
        const float CoreInsetX = std::max(1.0f, W * 0.035f);
        const float CoreInsetY = std::max(1.0f, H * 0.055f);
        ColorRGBA LensCore = ZZThemeLerp(BaseColor, AccentColor, 0.12f * GlassVolume);
        Graphics()->DrawRect(X + CoreInsetX, Y + CoreInsetY, W - CoreInsetX * 2.0f, H - CoreInsetY * 2.0f,
            LensCore.WithAlpha(BaseColor.a * 0.22f * GlassVolume), IGraphics::CORNER_ALL, std::max(1.0f, DepthR - 1.5f));
    }

    // 3. Volumetric Rim-Light (Top-Left Lens Bevel Highlight)
    // Real liquid glass catches light rays with maximum refraction on top and left borders
    if(RimIntensity > 0.02f)
    {
        const float RimAlpha = 0.34f * RimIntensity * Alpha;
        // Top primary rim highlight
        Graphics()->DrawRect(X + 1.0f, Y + 0.8f, W - 2.0f, std::max(1.5f, DepthR * 0.40f),
            ColorRGBA(1.0f, 1.0f, 1.0f, RimAlpha * 0.85f), IGraphics::CORNER_T, DepthR);
        // Left rim highlight
        Graphics()->DrawRect(X + 0.8f, Y + 1.0f, std::max(1.5f, DepthR * 0.35f), H - 2.0f,
            ColorRGBA(1.0f, 1.0f, 1.0f, RimAlpha * 0.50f), IGraphics::CORNER_L, DepthR);
        // Bottom-right subtle ambient bounce
        Graphics()->DrawRect(X + 2.0f, Y + H - std::max(1.2f, DepthR * 0.25f), W - 4.0f, std::max(1.2f, DepthR * 0.25f),
            AccentColor.WithAlpha(RimAlpha * 0.18f), IGraphics::CORNER_B, DepthR);
    }

    // 4. Subtle Top Surface Gloss Sheen (iOS 26 Specular Sweep)
    if(H > 18.0f)
    {
        const float SheenH = std::min(H * 0.38f, 28.0f);
        Graphics()->DrawRect(X + 1.0f, Y + 1.0f, W - 2.0f, SheenH,
            ColorRGBA(1.0f, 1.0f, 1.0f, 0.065f * Alpha), IGraphics::CORNER_T, DepthR);
    }

    // 5. Ultra-thin 1.0 - 1.5px Gradient Border (Micro-Bevel Edge Separation)
    if(BorderWidth > 0.1f && BorderColor.a > 0.01f)
    {
        const float Bw = std::clamp(BorderWidth, 0.8f, 2.0f);

        // Base outer border line
        Graphics()->DrawRect(X - Bw * 0.5f, Y - Bw * 0.5f, W + Bw, H + Bw,
            BorderColor.WithAlpha(BorderColor.a * 0.45f), IGraphics::CORNER_ALL, DepthR + Bw * 0.5f);

        // Top-left bright stroke (creates directional gradient)
        Graphics()->DrawRect(X - Bw * 0.5f, Y - Bw * 0.5f, W + Bw, std::max(Bw, 1.4f),
            ColorRGBA(1.0f, 1.0f, 1.0f, BorderColor.a * 0.95f), IGraphics::CORNER_T, DepthR + Bw * 0.5f);
        Graphics()->DrawRect(X - Bw * 0.5f, Y - Bw * 0.5f, std::max(Bw, 1.4f), H + Bw,
            ColorRGBA(1.0f, 1.0f, 1.0f, BorderColor.a * 0.65f), IGraphics::CORNER_L, DepthR + Bw * 0.5f);
    }
}

void CZZClickGui::DrawShaderRoundRect(float X, float Y, float W, float H, const ColorRGBA &Color, int Corners, float Radius, float BorderWidth, const ColorRGBA &BorderColor)
{
    const float B=BorderWidth>0?1.f/std::max(.01f,m_UiScale):0.f;
    MioReferenceUI::Surface(Graphics(),X,Y,W,H,Color,B,BorderColor);
}

float CZZClickGui::GetModernModuleHeight(int Panel, int Row) const
{
    if(Panel < 0 || Panel >= NUM_PANELS || Row < 0 || Row >= s_aPanels[Panel].m_NumRows)
        return 76.0f;

    const float BaseH = 76.0f;
    SRow aSettings[32];
    int SettingCount = GetModuleSettings(Panel, Row, aSettings);
    bool HasBind = GetToggleConfigName(s_aPanels[Panel].m_pRows[Row]) != nullptr;
    if(SettingCount == 0 && !HasBind)
        return BaseH;

    float SubsH = 0.0f;
    for(int s = 0; s < SettingCount; ++s)
        SubsH += (aSettings[s].m_Type == ERowType::SLIDER || aSettings[s].m_Type == ERowType::TEXT ? 50.0f : 36.0f) + 8.0f;
    if(HasBind)
        SubsH += 36.0f + 8.0f;

    float Anim = m_ExpandAnim[Panel][Row];
    return BaseH + (SubsH + 6.0f) * Anim;
}

void CZZClickGui::RenderModernGUI(float Alpha)
{
    const SZZThemePalette &Palette = m_RenderPalette;
    const float DeltaTime = std::max(Client()->RenderFrameTime(), 0.0f);
    const float Response = 14.0f * (g_Config.m_ClZzAnimationSpeed / 100.0f);

    m_ModernScroll = SmoothValue(m_ModernScroll, m_ModernScrollTarget, DeltaTime, Response);

    if(m_ModernWinTargetPos.x == 0.0f && m_ModernWinTargetPos.y == 0.0f) {
        m_ModernWinTargetPos = vec2((Graphics()->ScreenWidth() - 920.0f) * 0.5f, (Graphics()->ScreenHeight() - 600.0f) * 0.5f);
    }
    m_ModernWinPos = SmoothPosition(m_ModernWinPos, m_ModernWinTargetPos, DeltaTime, 15.0f * Response / 14.0f);

    if(m_ModernDragging) {
        m_ModernWinTargetPos = m_MousePos - m_ModernDragOffset;
    }

    const float WinW = 920.0f;
    const float WinH = 600.0f;
    const float WinX = m_ModernWinPos.x;
    const float WinY = m_ModernWinPos.y;
    const float HeaderH = 58.0f;
    ZZGlass::DrawPanelBlur(Graphics(), WinX, WinY, WinW, WinH, Alpha);
    const float SideW = 220.0f;

    // Ambient drop shadow
    DrawShaderShadow(WinX, WinY, WinW, WinH, 14.0f, 26.0f, 0.35f * Alpha);

    // Main window background
    ColorRGBA WinBg = Palette.m_Panel.WithAlpha(g_Config.m_ClMioGuiHeaderOpacity / 100.f * Alpha);
    ColorRGBA WinBorder = ColorRGBA(1.0f, 1.0f, 1.0f, 0.06f * Alpha);
    DrawShaderRoundRect(WinX, WinY, WinW, WinH, WinBg, IGraphics::CORNER_ALL, 14.0f, 1.0f, WinBorder);
    struct SGlassContentsScope
    {
        bool &m_Flag;
        ~SGlassContentsScope() { m_Flag = false; }
    } GlassContentsScope{m_RenderingGlassContents};
    m_RenderingGlassContents = ZZGlass::Active(Graphics());

    // Subtle top light edge highlight
    Graphics()->DrawRect(WinX + 4.0f, WinY + 1.0f, WinW - 8.0f, 1.0f, ColorRGBA(1.0f, 1.0f, 1.0f, 0.08f * Alpha), IGraphics::CORNER_NONE, 0.0f);

    // Keep the full-window lens visible through the header and sidebar.
    // Nested lenses would replace its sampling and add overlapping shader work.
    Graphics()->DrawRect(WinX, WinY, WinW, HeaderH,
        (g_Config.m_ClMioGuiCustom ? color_cast<ColorRGBA>(ColorHSLA(g_Config.m_ClMioGuiHeader)) : ColorRGBA(.048f, .048f, .068f, 1)).WithAlpha(.96f * Alpha), IGraphics::CORNER_T, 14.0f);
    Graphics()->DrawRect(WinX + 20.0f, WinY + HeaderH - 1.0f, WinW - 40.0f, 1.0f,
        Palette.m_Accent.WithAlpha(0.20f * Alpha), IGraphics::CORNER_NONE, 0.0f);

    // Header Brand & Breadcrumb
    {
        const float IcoS = 28.0f;
        const float IcoX = WinX + 22.0f;
        const float IcoY = WinY + 15.0f;
        DrawShaderRoundRect(IcoX, IcoY, IcoS, IcoS, Palette.m_Accent.WithAlpha(0.92f * Alpha), IGraphics::CORNER_ALL, 7.0f);

        TextRender()->SetFontPreset(EFontPreset::ICON_FONT);
        DrawText(IcoX + 7.5f, IcoY + 7.0f, 14.0f, FontIcon::FLASK, ColorRGBA(1.0f, 1.0f, 1.0f, 0.98f * Alpha));
        TextRender()->SetFontPreset(EFontPreset::DEFAULT_FONT);

        const float TitleSize = 17.0f;
        const float TitleX = WinX + 60.0f;
        const float TitleY = WinY + 18.0f;
        DrawText(TitleX, TitleY, TitleSize, "Mio", ColorRGBA(1.0f, 1.0f, 1.0f, 0.95f * Alpha));
        float MioW = TextRender()->TextWidth(TitleSize, "Mio ");
        DrawText(TitleX + MioW, TitleY, TitleSize, "Client", Palette.m_Accent.WithAlpha(Alpha));

        float CrumbX = TitleX + MioW + TextRender()->TextWidth(TitleSize, "Client") + 20.0f;
        float CrumbY = WinY + 17.0f;
        char aCrumb[64];
        str_format(aCrumb, sizeof(aCrumb), "%s   |   " UI_CLIENT_VERSION_LABEL, s_aPanels[m_ModernActiveCat].m_pTitle);
        float CrumbTextW = TextRender()->TextWidth(11.0f, aCrumb);
        float CrumbW = CrumbTextW + 24.0f;
        DrawShaderRoundRect(CrumbX, CrumbY, CrumbW, 24.0f, ColorRGBA(1.0f, 1.0f, 1.0f, 0.05f * Alpha), IGraphics::CORNER_ALL, 12.0f, 1.0f, ColorRGBA(1.0f, 1.0f, 1.0f, 0.04f * Alpha));
        DrawText(CrumbX + 12.0f, CrumbY + 5.0f, 11.0f, aCrumb, Palette.m_TextMuted.WithAlpha(0.75f * Alpha));
    }

    // Theme Switcher in Header
    {
        float ThemeX = WinX + WinW - 176.0f;
        float ThemeY = WinY + 15.0f;
        DrawShaderRoundRect(ThemeX, ThemeY, 154.0f, 28.0f, ColorRGBA(0.06f, 0.06f, 0.09f, 0.85f * Alpha), IGraphics::CORNER_ALL, 7.0f, 1.0f, ColorRGBA(1.0f, 1.0f, 1.0f, 0.06f * Alpha));

        DrawText(ThemeX + 12.0f, ThemeY + 6.0f, 12.5f, s_apThemes[g_Config.m_ClZzTheme], Palette.m_Accent.WithAlpha(Alpha));

        float BtnPrevX = ThemeX + 108.0f;
        float BtnNextX = ThemeX + 128.0f;
        float BtnY = ThemeY + 4.0f;

        bool PrevHover = PointInRect(m_MousePos, BtnPrevX, BtnY, 18.0f, 20.0f);
        if(PrevHover)
            DrawShaderRoundRect(BtnPrevX, BtnY, 18.0f, 20.0f, ColorRGBA(1.0f, 1.0f, 1.0f, 0.08f * Alpha), IGraphics::CORNER_ALL, 4.0f);

        bool NextHover = PointInRect(m_MousePos, BtnNextX, BtnY, 18.0f, 20.0f);
        if(NextHover)
            DrawShaderRoundRect(BtnNextX, BtnY, 18.0f, 20.0f, ColorRGBA(1.0f, 1.0f, 1.0f, 0.08f * Alpha), IGraphics::CORNER_ALL, 4.0f);

        TextRender()->SetFontPreset(EFontPreset::ICON_FONT);
        DrawText(BtnPrevX + 5.0f, BtnY + 4.0f, 10.0f, FontIcon::CHEVRON_LEFT, (PrevHover ? Palette.m_Text : Palette.m_TextMuted).WithAlpha(Alpha));
        DrawText(BtnNextX + 5.0f, BtnY + 4.0f, 10.0f, FontIcon::CHEVRON_RIGHT, (NextHover ? Palette.m_Text : Palette.m_TextMuted).WithAlpha(Alpha));
        TextRender()->SetFontPreset(EFontPreset::DEFAULT_FONT);
    }

    // Sidebar
    Graphics()->DrawRect(WinX, WinY + HeaderH, SideW, WinH - HeaderH,
        ColorRGBA(0.028f, 0.028f, 0.040f, (ZZGlass::Active(Graphics()) ? 0.14f : 0.70f) * Alpha), IGraphics::CORNER_BL, 14.0f);
    Graphics()->DrawRect(WinX + SideW - 1.0f, WinY + HeaderH, 1.0f, WinH - HeaderH,
        Palette.m_Accent.WithAlpha(0.12f * Alpha), IGraphics::CORNER_NONE, 0.0f);

    // Search Box in Sidebar
    float SearchY = WinY + HeaderH + 18.0f;
    float SearchX = WinX + 16.0f;
    float SearchW = SideW - 32.0f;
    float SearchH = 34.0f;

    bool SearchHover = PointInRect(m_MousePos, SearchX, SearchY, SearchW, SearchH);
    m_ModernSearchHoverAnim = SmoothValue(m_ModernSearchHoverAnim, SearchHover ? 1.0f : 0.0f, DeltaTime, Response);
    m_ModernSearchFocusAnim = SmoothValue(m_ModernSearchFocusAnim, m_SearchFocused ? 1.0f : 0.0f, DeltaTime, Response);

    ColorRGBA SearchBorder = ZZThemeLerp(ColorRGBA(1.0f, 1.0f, 1.0f, 0.05f * Alpha), Palette.m_Accent.WithAlpha(0.55f * Alpha), m_ModernSearchFocusAnim);
    DrawShaderRoundRect(SearchX, SearchY, SearchW, SearchH, ColorRGBA(0.06f, 0.06f, 0.09f, 0.92f * Alpha), IGraphics::CORNER_ALL, 8.0f, 1.0f, SearchBorder);

    TextRender()->SetFontPreset(EFontPreset::ICON_FONT);
    DrawText(SearchX + 10.0f, SearchY + 10.0f, 12.0f, FontIcon::MAGNIFYING_GLASS, Palette.m_TextMuted.WithAlpha((0.50f + 0.40f * m_ModernSearchFocusAnim) * Alpha));
    TextRender()->SetFontPreset(EFontPreset::DEFAULT_FONT);

    const bool HasText = m_aSearchBuf[0] != '\0';
    char aDisplay[80];
    if(HasText)
        str_copy(aDisplay, m_aSearchBuf, sizeof(aDisplay));
    else
        str_copy(aDisplay, "Search modules...", sizeof(aDisplay));

    if(m_SearchFocused && fmodf(LocalTime(), 1.0f) < 0.5f)
        str_append(aDisplay, "|", sizeof(aDisplay));

    DrawText(SearchX + 30.0f, SearchY + 9.0f, 12.5f, aDisplay,
        HasText ? Palette.m_Text.WithAlpha(Alpha) : Palette.m_TextMuted.WithAlpha(0.55f * Alpha));

    DrawText(WinX + 18.0f, SearchY + 50.0f, 10.0f, "CATEGORIES", Palette.m_TextMuted.WithAlpha(0.40f * Alpha));

    // Category Buttons with smooth sliding indicator pill
    float TargetCatY = WinY + HeaderH + 82.0f + PanelDisplaySlot(m_ModernActiveCat) * 44.0f;
    if(m_ModernActiveCatY <= 0.0f)
        m_ModernActiveCatY = TargetCatY;
    m_ModernActiveCatY = SmoothValue(m_ModernActiveCatY, TargetCatY, DeltaTime, Response * 1.3f);

    if(m_aSearchBuf[0] == '\0')
    {
        DrawShaderRoundRect(WinX + 14.0f, m_ModernActiveCatY, SideW - 28.0f, 38.0f,
            Palette.m_Accent.WithAlpha(0.12f * Alpha), IGraphics::CORNER_ALL, 8.0f, 1.0f, Palette.m_Accent.WithAlpha(0.25f * Alpha));
        DrawShaderRoundRect(WinX + 14.0f, m_ModernActiveCatY + 9.0f, 3.5f, 20.0f,
            Palette.m_Accent.WithAlpha(0.95f * Alpha), IGraphics::CORNER_ALL, 1.75f);
    }

    auto DrawModernCatIcon = [&](float X, float Y, int Cat, const ColorRGBA &Col) {
        TextRender()->SetFontPreset(EFontPreset::ICON_FONT);
        const char *pIcon = FontIcon::STAR;
        if(Cat == 0) pIcon = FontIcon::FLASK;
        else if(Cat == 1) pIcon = FontIcon::GEAR;
        else if(Cat == 2) pIcon = FontIcon::EYE;
        else if(Cat == 3) pIcon = FontIcon::FORWARD;
        else if(Cat == 4) pIcon = FontIcon::LAYER_GROUP;
        DrawText(X, Y, 13.0f, pIcon, Col);
        TextRender()->SetFontPreset(EFontPreset::DEFAULT_FONT);
    };

    for(int i = 0; i < NUM_PANELS - 1; ++i)
    {
        float CatY = WinY + HeaderH + 82.0f + PanelDisplaySlot(i) * 44.0f;
        bool Hovered = PointInRect(m_MousePos, WinX + 14.0f, CatY, SideW - 28.0f, 38.0f);
        m_ModernCatHoverAnim[i] = SmoothValue(m_ModernCatHoverAnim[i], Hovered ? 1.0f : 0.0f, DeltaTime, Response);
        m_ModernCatAnim[i] = SmoothValue(m_ModernCatAnim[i], (m_ModernActiveCat == i && m_aSearchBuf[0] == '\0') ? 1.0f : 0.0f, DeltaTime, Response * 1.5f);

        float Hover = m_ModernCatHoverAnim[i];
        float ActiveAnim = m_ModernCatAnim[i];

        if(Hover > 0.01f && ActiveAnim < 0.95f)
        {
            DrawShaderRoundRect(WinX + 14.0f, CatY, SideW - 28.0f, 38.0f,
                ColorRGBA(1.0f, 1.0f, 1.0f, 0.04f * Hover * Alpha), IGraphics::CORNER_ALL, 8.0f);
        }

        ColorRGBA IconCol = ZZThemeLerp(Palette.m_TextMuted.WithAlpha(0.6f), Palette.m_Accent, ActiveAnim).WithAlpha(Alpha);
        DrawModernCatIcon(WinX + 26.0f, CatY + 11.0f, i, IconCol);

        ColorRGBA TextCol = ZZThemeLerp(Palette.m_TextMuted, Palette.m_Text, ActiveAnim).WithAlpha(Alpha);
        DrawText(WinX + 50.0f, CatY + 10.0f, 13.5f, s_aPanels[i].m_pTitle, TextCol);
    }

    // Sidebar User Profile Footer
    {
        float InfoY = WinY + WinH - 58.0f;
        float InfoX = WinX + 14.0f;
        float InfoW = SideW - 28.0f;
        float InfoH = 42.0f;
        DrawShaderRoundRect(InfoX, InfoY, InfoW, InfoH,
            ColorRGBA(0.05f, 0.05f, 0.075f, 0.85f * Alpha), IGraphics::CORNER_ALL, 8.0f, 1.0f, ColorRGBA(1.0f, 1.0f, 1.0f, 0.04f * Alpha));

        float AvaS = 26.0f;
        float AvaX = InfoX + 8.0f;
        float AvaY = InfoY + (InfoH - AvaS) * 0.5f;
        DrawShaderRoundRect(AvaX, AvaY, AvaS, AvaS,
            Palette.m_Accent.WithAlpha(0.20f * Alpha), IGraphics::CORNER_ALL, AvaS * 0.5f, 1.0f, Palette.m_Accent.WithAlpha(0.40f * Alpha));

        TextRender()->SetFontPreset(EFontPreset::ICON_FONT);
        DrawText(AvaX + 8.0f, AvaY + 6.0f, 12.0f, FontIcon::USER, Palette.m_Accent.WithAlpha(0.9f * Alpha));
        TextRender()->SetFontPreset(EFontPreset::DEFAULT_FONT);

        const char *pName = Client()->PlayerName();
        DrawText(InfoX + 42.0f, InfoY + 8.0f, 12.0f, (pName && pName[0] != '\0') ? pName : "Player", Palette.m_Text.WithAlpha(Alpha));

        DrawShaderRoundRect(InfoX + 42.0f, InfoY + 25.0f, 6.0f, 6.0f, ColorRGBA(0.2f, 0.85f, 0.4f, 0.9f * Alpha), IGraphics::CORNER_ALL, 3.0f);
        DrawText(InfoX + 52.0f, InfoY + 23.0f, 10.0f, "Connected", Palette.m_TextMuted.WithAlpha(0.6f * Alpha));
    }

    // Main Content Area
    Graphics()->ClipEnable((int)(WinX + SideW), (int)(WinY + HeaderH), (int)(WinW - SideW), (int)(WinH - HeaderH));

    m_ModernTabSwitchAnim = SmoothValue(m_ModernTabSwitchAnim, 1.0f, DeltaTime, Response * 1.5f);
    const float TabOffsetY = 0.f;
    float ContentAlpha = Alpha * (0.35f + 0.65f * m_ModernTabSwitchAnim);

    float ModXStart = WinX + SideW + 24.0f;
    float ModW = WinW - SideW - 48.0f;
    float CardGapX = 16.0f;
    float CardGapY = 14.0f;
    float CardW = (ModW - CardGapX) * 0.5f;
    float ModY = WinY + HeaderH + 20.0f - m_ModernScroll + TabOffsetY;

    int Panel = m_ModernActiveCat;
    if(m_aSearchBuf[0] != '\0') Panel = NUM_PANELS - 1;

    int TotalRows = (Panel == NUM_PANELS - 1) ? m_NumSearchResults : s_aPanels[Panel].m_NumRows;

    float ColY[2] = { ModY, ModY };
    bool AnyModuleHovered = false;
    for(int r = 0; r < TotalRows; ++r)
    {
        int col = r % 2;
        int ActualPanel = Panel;
        int ActualRow = r;
        if(Panel == NUM_PANELS - 1)
        {
            ActualPanel = m_aSearchResultPanel[r];
            ActualRow = m_aSearchResultRow[r];
        }

        float x = ModXStart + col * (CardW + CardGapX);
        float y = ColY[col];
        RenderModernModule(ActualPanel, ActualRow, x, y, CardW, ContentAlpha);

        float CardH = GetModernModuleHeight(ActualPanel, ActualRow);
        ColY[col] += CardH + CardGapY;

        if(PointInRect(m_MousePos, x, y, CardW, CardH))
            AnyModuleHovered = true;
    }
    float MaxColY = std::max(ColY[0], ColY[1]);

    // Scrollbar
    float ContentH = MaxColY - (WinY + HeaderH + 20.0f - m_ModernScroll);
    float ViewH = WinH - HeaderH - 24.0f;
    float MaxScroll = std::max(0.0f, ContentH - ViewH);
    if(m_ModernScrollTarget > MaxScroll)
        m_ModernScrollTarget = MaxScroll;

    if(MaxScroll > 0.0f && ContentH > 0.0f)
    {
        float ScrollBarH = std::max(36.0f, (ViewH / ContentH) * ViewH);
        float ScrollBarY = WinY + HeaderH + 20.0f + (m_ModernScroll / MaxScroll) * (ViewH - ScrollBarH);
        float ScrollBarX = WinX + WinW - 8.0f;
        DrawShaderRoundRect(ScrollBarX, ScrollBarY, 4.0f, ScrollBarH, Palette.m_Accent.WithAlpha(0.40f * Alpha), IGraphics::CORNER_ALL, 2.0f);
    }

    Graphics()->ClipDisable();

    // Global tooltip reset if nothing hovered
    if(g_Config.m_ClZzBetterTips && !AnyModuleHovered && s_Tooltip.LastPanel >= 0)
    {
        s_Tooltip.Shown = false;
        s_Tooltip.Anim = 0.0f;
        s_Tooltip.HoverTime = 0.0f;
        s_Tooltip.LastPanel = -1;
        s_Tooltip.LastRow = -1;
    }

    // Modern Tooltips
    if(g_Config.m_ClZzBetterTips && s_Tooltip.LastPanel >= 0 && s_Tooltip.LastRow >= 0)
    {
        const float DelayMs = (float)g_Config.m_ClZzBetterTipsDelay;
        const float DelaySec = DelayMs / 1000.0f;
        const char *pDesc = GetFeatureDescription(s_Tooltip.LastPanel, s_Tooltip.LastRow);

        if(pDesc && s_Tooltip.HoverTime >= DelaySec)
        {
            s_Tooltip.Anim = SmoothValue(s_Tooltip.Anim, 1.0f, DeltaTime, 15.0f);
            s_Tooltip.Shown = true;

            if(s_Tooltip.Anim > 0.01f)
            {
                const float TipAlpha = s_Tooltip.Anim * Alpha;
                const float ViewW = Graphics()->ScreenWidth() / m_UiScale;
                const float ViewH = Graphics()->ScreenHeight() / m_UiScale;
                const float TipW = std::min(ViewW - 16.f, TextRender()->TextWidth(11.f, pDesc) + 20.f);
                const float TipX = std::clamp(m_MousePos.x + 12.f, 8.f, std::max(8.f, ViewW - TipW - 8.f));
                const float TipY = std::clamp(m_MousePos.y + 18.f, 8.f, std::max(8.f, ViewH - 32.f));
                Graphics()->DrawRect(TipX, TipY, TipW, 25.f, Palette.m_Panel.WithAlpha(.96f * TipAlpha), IGraphics::CORNER_ALL, 4.f);
                CTextCursor Tip;
                Tip.SetPosition(vec2(TipX + 10.f, TipY + 7.f));
                Tip.m_FontSize = 11.f;
                Tip.m_LineWidth = TipW - 20.f;
                Tip.m_Flags = TEXTFLAG_RENDER | TEXTFLAG_STOP_AT_END;
                TextRender()->TextColor(Palette.m_Text.WithAlpha(TipAlpha));
                TextRender()->TextEx(&Tip, pDesc);
            }
        }
    }
}

void CZZClickGui::RenderModernModule(int Panel, int Row, float X, float Y, float W, float Alpha)
{
    const SZZThemePalette &Palette = m_RenderPalette;
    const float DeltaTime = std::max(Client()->RenderFrameTime(), 0.0f);
    const float Response = 14.0f * (g_Config.m_ClZzAnimationSpeed / 100.0f);

    const SRow &RowData = s_aPanels[Panel].m_pRows[Row];
    int &Value = RowVal(RowData);

    SRow aSettings[32];
    int SettingCount = GetModuleSettings(Panel, Row, aSettings);
    bool HasBind = GetToggleConfigName(RowData) != nullptr;
    bool CanExpand = SettingCount > 0 || HasBind;

    const float BaseH = 76.0f;
    float SubsH = 0.0f;
    if(CanExpand)
    {
        for(int s = 0; s < SettingCount; ++s)
            SubsH += (aSettings[s].m_Type == ERowType::SLIDER || aSettings[s].m_Type == ERowType::TEXT ? 50.0f : 36.0f) + 8.0f;
        if(HasBind)
            SubsH += 36.0f + 8.0f;
    }

    float ExpResp = 20.0f * (g_Config.m_ClZzAnimationSpeed / 100.0f);
    m_ExpandAnim[Panel][Row] = SmoothValue(m_ExpandAnim[Panel][Row],
        (Row == m_ExpandedRow && Panel == m_ExpandedPanel) ? 1.0f : 0.0f, DeltaTime, ExpResp);
    float ExpandAnim = m_ExpandAnim[Panel][Row];
    float CardH = BaseH + (SubsH + 6.0f) * ExpandAnim;

    bool IsToggle = (RowData.m_Type == ERowType::TOGGLE);
    bool IsOn = IsToggle && Value != 0;

    // Card hover animation
    bool CardHovered = PointInRect(m_MousePos, X, Y, W, CardH);
    m_ModernCardHoverAnim[Panel][Row] = SmoothValue(m_ModernCardHoverAnim[Panel][Row],
        CardHovered ? 1.0f : 0.0f, DeltaTime, Response);
    float CardHover = m_ModernCardHoverAnim[Panel][Row];

    // Card toggle animation
    m_ModernCardToggleAnim[Panel][Row] = SmoothValue(m_ModernCardToggleAnim[Panel][Row],
        IsOn ? 1.0f : 0.0f, DeltaTime, Response * 1.5f);
    float ToggleAnim = m_ModernCardToggleAnim[Panel][Row];

    // Card Shell with shader rounded corners
    ColorRGBA CardBg = ZZThemeLerp(ColorRGBA(0.045f, 0.045f, 0.065f, 0.94f * Alpha), ColorRGBA(0.065f, 0.065f, 0.095f, 0.96f * Alpha), CardHover);
    ColorRGBA BorderCol = ZZThemeLerp(ColorRGBA(1.0f, 1.0f, 1.0f, 0.05f * Alpha), Palette.m_Accent.WithAlpha(0.45f * Alpha), CardHover * 0.4f + ToggleAnim * 0.6f);

    if(ToggleAnim > 0.02f || CardHover > 0.02f)
    {
        DrawShaderShadow(X, Y, W, CardH, 10.0f, 10.0f, 0.16f * (ToggleAnim * 0.7f + CardHover * 0.3f) * Alpha);
    }

    DrawShaderRoundRect(X, Y, W, CardH, CardBg, IGraphics::CORNER_ALL, 10.0f, 1.0f, BorderCol);

    if(ToggleAnim > 0.01f)
    {
        DrawShaderRoundRect(X + 12.0f, Y, W - 24.0f, 2.0f, Palette.m_Accent.WithAlpha(0.85f * ToggleAnim * Alpha), IGraphics::CORNER_ALL, 1.0f);
    }

    // Neon glowing perimeter effect when active
    if(IsOn)
    {
        float Perimeter = 2.0f * (W + CardH);
        float LineLen = 60.0f;
        float Pos = fmodf(LocalTime() * 120.0f, Perimeter);
        Graphics()->BlendAdditive();
        Graphics()->TextureClear();
        Graphics()->QuadsBegin();
        for(float i = 0; i < LineLen; i += 2.0f)
        {
            float p = Pos + i;
            if(p > Perimeter) p -= Perimeter;
            float px, py;
            if(p < W) { px = X + p; py = Y; }
            else if(p < W + CardH) { px = X + W; py = Y + (p - W); }
            else if(p < 2.0f * W + CardH) { px = X + W - (p - W - CardH); py = Y + CardH; }
            else { px = X; py = Y + CardH - (p - 2.0f * W - CardH); }
            float alpha = (1.0f - std::abs(i / LineLen - 0.5f) * 2.0f) * Alpha;
            Graphics()->SetColor(Palette.m_Accent.WithAlpha(alpha));
            IGraphics::CQuadItem Spark(px - 2.0f, py - 2.0f, 4.0f, 4.0f);
            Graphics()->QuadsDraw(&Spark, 1);
        }
        Graphics()->QuadsEnd();
        Graphics()->BlendNormal();
    }

    // Module Name & Subtitle
    ColorRGBA TextCol = ZZThemeLerp(Palette.m_Text, ColorRGBA(1.0f, 1.0f, 1.0f, 1.0f), ToggleAnim * 0.25f);
    DrawText(X + 18.0f, Y + 17.0f, 14.5f, RowData.m_pName, TextCol.WithAlpha(Alpha));

    if(RowData.m_Type == ERowType::ACTION)
    {
        DrawText(X + 18.f, Y + 40.f, 11.5f, ConfigActionLabel(RowData), Palette.m_Accent.WithAlpha(Alpha));
    }
    else if(RowData.m_Type == ERowType::MODE)
    {
        char aModeLabel[64];
        const char *pOpt = ModeOptionLabel(RowData, Value, aModeLabel, sizeof(aModeLabel));
        DrawText(X + 18.0f, Y + 40.0f, 11.5f, pOpt, Palette.m_AccentAlt.WithAlpha(0.85f * Alpha));
    }
    else if(RowData.m_Type == ERowType::SLIDER)
    {
        char aBuf[32];
        FormatRowSliderText(RowData, Value, aBuf, sizeof(aBuf));
        DrawText(X + 18.0f, Y + 40.0f, 11.5f, aBuf, Palette.m_AccentAlt.WithAlpha(0.85f * Alpha));
    }
    else if(RowData.m_Type == ERowType::KEYBIND)
    {
        const char *pKey = m_WaitingForBind ? "Press key..." : (Value ? Input()->KeyName(Value) : "None");
        DrawText(X + 18.0f, Y + 40.0f, 11.5f, pKey, Palette.m_AccentAlt.WithAlpha(0.85f * Alpha));
    }
    else if(IsToggle)
    {
        DrawText(X + 18.0f, Y + 40.0f, 11.0f, IsOn ? "Active" : "Disabled",
            IsOn ? Palette.m_Accent.WithAlpha(0.85f * Alpha) : Palette.m_TextMuted.WithAlpha(0.50f * Alpha));
    }

    // Toggle Switch Pill with animated sliding knob
    float SwitchW = 38.0f;
    float SwitchH = 20.0f;
    float SwitchX = X + W - 18.0f - SwitchW;
    float SwitchY = Y + 18.0f;

    if(IsToggle)
    {
        ColorRGBA TrackCol = ZZThemeLerp(ColorRGBA(0.16f, 0.16f, 0.22f, 0.90f * Alpha), Palette.m_Accent.WithAlpha(0.95f * Alpha), ToggleAnim);
        DrawShaderRoundRect(SwitchX, SwitchY, SwitchW, SwitchH, TrackCol, IGraphics::CORNER_ALL, SwitchH * 0.5f);

        float KnobSize = SwitchH - 4.0f;
        float KnobX = SwitchX + 2.0f + ToggleAnim * (SwitchW - KnobSize - 4.0f);
        float KnobY = SwitchY + 2.0f;
        ColorRGBA KnobCol = ZZThemeLerp(ColorRGBA(0.72f, 0.72f, 0.78f, 0.95f * Alpha), ColorRGBA(1.0f, 1.0f, 1.0f, 1.0f * Alpha), ToggleAnim);
        DrawShaderRoundRect(KnobX, KnobY, KnobSize, KnobSize, KnobCol, IGraphics::CORNER_ALL, KnobSize * 0.5f);
    }

    // Gear controls only the settings glyph; settings remain accessible.
    if(CanExpand && g_Config.m_ClMioGuiGear)
    {
        float ChevronBtnW = 24.0f;
        float ChevronBtnH = 24.0f;
        float ChevronX = IsToggle ? (SwitchX - ChevronBtnW - 8.0f) : (X + W - 18.0f - ChevronBtnW);
        float ChevronY = Y + 16.0f;

        bool Expanded = (Row == m_ExpandedRow && Panel == m_ExpandedPanel);
        m_ModernChevronAnim[Panel][Row] = SmoothValue(m_ModernChevronAnim[Panel][Row],
            Expanded ? 1.0f : 0.0f, DeltaTime, Response * 1.5f);
        float ChevAnim = m_ModernChevronAnim[Panel][Row];

        bool ChevHover = PointInRect(m_MousePos, ChevronX, ChevronY, ChevronBtnW, ChevronBtnH);
        if(ChevHover)
            DrawShaderRoundRect(ChevronX, ChevronY, ChevronBtnW, ChevronBtnH, ColorRGBA(1.0f, 1.0f, 1.0f, 0.07f * Alpha), IGraphics::CORNER_ALL, 6.0f);

        TextRender()->SetFontPreset(EFontPreset::ICON_FONT);
        const char *pChevIcon = (ChevAnim > 0.5f) ? FontIcon::CHEVRON_DOWN : FontIcon::CHEVRON_RIGHT;
        ColorRGBA ChevCol = ZZThemeLerp(Palette.m_TextMuted, Palette.m_Accent, ChevAnim).WithAlpha((ChevHover ? 0.95f : 0.60f) * Alpha);
        DrawText(ChevronX + 6.0f, ChevronY + 5.0f, 11.0f, pChevIcon, ChevCol);
        TextRender()->SetFontPreset(EFontPreset::DEFAULT_FONT);
    }

    // Expanded Sub-Settings
    if(ExpandAnim > 0.01f && CanExpand)
    {
        float SubY = Y + BaseH + 6.0f;
        float ExpandAlpha = Alpha * ExpandAnim;
        float SubX = X + 16.0f;
        float SubW = W - 32.0f;

        Graphics()->DrawRect(X + 14.0f, Y + BaseH - 1.0f, W - 28.0f, 1.0f,
            Palette.m_Accent.WithAlpha(0.18f * ExpandAlpha), IGraphics::CORNER_NONE, 0.0f);

        Graphics()->DrawRect(SubX - 4.0f, SubY, 2.0f, SubsH * ExpandAnim - 4.0f,
            Palette.m_Accent.WithAlpha(0.35f * ExpandAlpha), IGraphics::CORNER_ALL, 1.0f);

        for(int s = 0; s < SettingCount; ++s)
        {
            RenderSettingCard((const void*)&aSettings[s], SubX, SubY, SubW, ExpandAlpha);
            SubY += (aSettings[s].m_Type == ERowType::SLIDER || aSettings[s].m_Type == ERowType::TEXT ? 50.0f : 36.0f) + 8.0f;
        }
        if(HasBind)
        {
            RenderBindCard(Panel, Row, (const void*)&RowData, SubX, SubY, SubW, ExpandAlpha);
            SubY += 36.0f + 8.0f;
        }
    }

    // Tooltip tracking
    if(g_Config.m_ClZzBetterTips && CardHovered)
    {
        s_Tooltip.LastPanel = Panel;
        s_Tooltip.LastRow = Row;
        s_Tooltip.HoverTime += DeltaTime;
    }
    else if(g_Config.m_ClZzBetterTips && s_Tooltip.LastPanel == Panel && s_Tooltip.LastRow == Row)
    {
        s_Tooltip.Shown = false;
        s_Tooltip.Anim = 0.0f;
        s_Tooltip.HoverTime = 0.0f;
        s_Tooltip.LastPanel = -1;
        s_Tooltip.LastRow = -1;
    }
}

void CZZClickGui::HandleModernClick()
{
    if(m_ColorPickerOpen) { HandleColorPickerMouseDown(); return; }
    const float WinW = 920.0f;
    const float WinH = 600.0f;
    const float WinX = m_ModernWinPos.x;
    const float WinY = m_ModernWinPos.y;
    const float SideW = 220.0f;
    const float HeaderH = 58.0f;

    // Header interaction
    if(m_MousePos.y >= WinY && m_MousePos.y <= WinY + HeaderH && m_MousePos.x >= WinX && m_MousePos.x <= WinX + WinW)
    {
        float ThemeX = WinX + WinW - 176.0f;
        float ThemeY = WinY + 15.0f;
        float BtnPrevX = ThemeX + 108.0f;
        float BtnNextX = ThemeX + 128.0f;
        float BtnY = ThemeY + 4.0f;

        const int NumThemes = (int)std::size(s_apThemes);
        if(PointInRect(m_MousePos, BtnPrevX, BtnY, 18.0f, 20.0f))
        {
            g_Config.m_ClZzTheme = (g_Config.m_ClZzTheme - 1 + NumThemes) % NumThemes;
            GameClient()->ApplyZZTheme();
            return;
        }
        if(PointInRect(m_MousePos, BtnNextX, BtnY, 18.0f, 20.0f))
        {
            g_Config.m_ClZzTheme = (g_Config.m_ClZzTheme + 1) % NumThemes;
            GameClient()->ApplyZZTheme();
            return;
        }
        if(PointInRect(m_MousePos, ThemeX, ThemeY, 108.0f, 28.0f))
        {
            g_Config.m_ClZzTheme = (g_Config.m_ClZzTheme + 1) % NumThemes;
            GameClient()->ApplyZZTheme();
            return;
        }

        m_ModernDragging = true;
        m_ModernDragOffset = m_MousePos - m_ModernWinTargetPos;
        return;
    }

    // Sidebar interaction
    if(m_MousePos.x < WinX + SideW && m_MousePos.y > WinY + HeaderH)
    {
        float SearchY = WinY + HeaderH + 18.0f;
        float SearchX = WinX + 16.0f;
        float SearchW = SideW - 32.0f;
        if(PointInRect(m_MousePos, SearchX, SearchY, SearchW, 34.0f))
        {
            m_SearchFocused = true;
            return;
        }
        m_SearchFocused = false;

        for(int i = 0; i < NUM_PANELS - 1; ++i)
        {
            float CatY = WinY + HeaderH + 82.0f + PanelDisplaySlot(i) * 44.0f;
            if(PointInRect(m_MousePos, WinX + 14.0f, CatY, SideW - 28.0f, 38.0f))
            {
                if(m_ModernActiveCat != i || m_aSearchBuf[0] != '\0')
                {
                    m_ModernActiveCat = i;
                    m_ModernTabSwitchAnim = 0.0f;
                    m_ModernScroll = 0.0f;
                    m_ModernScrollTarget = 0.0f;
                    m_aSearchBuf[0] = '\0';
                    m_NumSearchResults = 0;
                }
                return;
            }
        }
        return;
    }

    m_SearchFocused = false;

    // Content area cards
    float ModXStart = WinX + SideW + 24.0f;
    float ModW = WinW - SideW - 48.0f;
    float CardGapX = 16.0f;
    float CardGapY = 14.0f;
    float CardW = (ModW - CardGapX) * 0.5f;
    float ModY = WinY + HeaderH + 20.0f - m_ModernScroll;

    int Panel = m_ModernActiveCat;
    if(m_aSearchBuf[0] != '\0') Panel = NUM_PANELS - 1;

    int TotalRows = (Panel == NUM_PANELS - 1) ? m_NumSearchResults : s_aPanels[Panel].m_NumRows;

    float ColY[2] = { ModY, ModY };
    for(int r = 0; r < TotalRows; ++r)
    {
        int col = r % 2;
        int ActualPanel = Panel;
        int ActualRow = r;
        if(Panel == NUM_PANELS - 1)
        {
            ActualPanel = m_aSearchResultPanel[r];
            ActualRow = m_aSearchResultRow[r];
        }

        float x = ModXStart + col * (CardW + CardGapX);
        float y = ColY[col];
        float CardH = GetModernModuleHeight(ActualPanel, ActualRow);
        ColY[col] += CardH + CardGapY;

        if(PointInRect(m_MousePos, x, y, CardW, CardH))
        {
            const float BaseH = 76.0f;
	    SRow aSettings[32];
	    int SettingCount = GetModuleSettings(ActualPanel, ActualRow, aSettings);
	    bool HasBind = GetToggleConfigName(s_aPanels[ActualPanel].m_pRows[ActualRow]) != nullptr;
            bool CanExpand = SettingCount > 0 || HasBind;

            // 1. If expanded, check sub-settings first
            if(ActualRow == m_ExpandedRow && ActualPanel == m_ExpandedPanel && CanExpand)
            {
                float SubY = y + BaseH + 6.0f;
                float SubX = x + 16.0f;
                float SubW = CardW - 32.0f;

                for(int s = 0; s < SettingCount; ++s)
                {
                    float ItemH = (aSettings[s].m_Type == ERowType::SLIDER || aSettings[s].m_Type == ERowType::TEXT) ? 50.0f : 36.0f;
                    if(PointInRect(m_MousePos, SubX, SubY, SubW, ItemH))
                    {
                        int &SubVal = RowVal(aSettings[s]);
                        if(aSettings[s].m_Type == ERowType::TEXT) {
                            s_EditingSpammerText = true;
                            s_pModuleTextInput = &ModuleTextInput(aSettings[s]);
                            s_pModuleTextInput->Activate(EInputPriority::UI);
                        }
                        else if(aSettings[s].m_Type == ERowType::TOGGLE)
                        {
                            SubVal = SubVal ? 0 : 1;
                        }
                        else if(aSettings[s].m_Type == ERowType::MODE)
                        {
                            SubVal = (SubVal + 1) % aSettings[s].m_NumOptions;
                        }
                        else if(aSettings[s].m_Type == ERowType::COLOR)
                        {
                            m_pColorPickerTarget = &SubVal;
                            m_ColorPickerPos = m_MousePos + vec2(8, 8);
                            m_ColorPickerOpen = true;
                            if(aSettings[s].m_pValue == &CConfig::m_ClZzEspColor) g_Config.m_ClZzEspRainbow = 0;
                            if(aSettings[s].m_pValue == &CConfig::m_ClZzWeaponGlowColor) g_Config.m_ClZzWeaponGlowRainbow = 0;
                        }
                        else if(aSettings[s].m_Type == ERowType::SLIDER)
                        {
                            m_pDragSettingValue = &SubVal;
                            m_DragSettingMin = aSettings[s].m_Min;
                            m_DragSettingMax = aSettings[s].m_Max;
                            m_DragSettingStep = aSettings[s].m_Step;
                            m_DragSettingTrackX = SubX + 12.0f;
                            m_DragSettingTrackW = SubW - 24.0f;
                            float P = std::clamp((m_MousePos.x - m_DragSettingTrackX) / m_DragSettingTrackW, 0.0f, 1.0f);
                            SubVal = m_DragSettingMin + (int)std::round((P * (m_DragSettingMax - m_DragSettingMin)) / m_DragSettingStep) * m_DragSettingStep;
                            SubVal = std::clamp(SubVal, m_DragSettingMin, m_DragSettingMax);
                        }
                        return;
                    }
                    SubY += ItemH + 8.0f;
                }

                if(HasBind)
                {
                    if(PointInRect(m_MousePos, SubX, SubY, SubW, 36.0f))
                    {
                        m_WaitingForInlineBind = true;
                        m_InlineBindPanel = ActualPanel;
                        m_InlineBindRow = ActualRow;
                        const char *pBindCmd = GetToggleConfigName(s_aPanels[ActualPanel].m_pRows[ActualRow]);
			BuildModuleBind(m_aFlyoutBindCmd, sizeof(m_aFlyoutBindCmd), pBindCmd);
			return;
		    }
		}
	    }

            // 2. Check expand chevron button
            if(CanExpand)
            {
                float SwitchW = 38.0f;
                float ChevronBtnW = 24.0f;
                float ChevronBtnH = 24.0f;
                float ChevX = (s_aPanels[ActualPanel].m_pRows[ActualRow].m_Type == ERowType::TOGGLE)
                    ? (x + CardW - 18.0f - SwitchW - ChevronBtnW - 8.0f)
                    : (x + CardW - 18.0f - ChevronBtnW);
                float ChevY = y + 16.0f;

                if(PointInRect(m_MousePos, ChevX, ChevY, ChevronBtnW, ChevronBtnH))
                {
                    if(m_ExpandedPanel == ActualPanel && m_ExpandedRow == ActualRow)
                    {
                        m_ExpandedPanel = -1;
                        m_ExpandedRow = -1;
                    }
                    else
                    {
                        m_ExpandedPanel = ActualPanel;
                        m_ExpandedRow = ActualRow;
                    }
                    return;
                }
            }

            // 3. Card interaction (toggle or mode activation)
            SRow &Row = s_aPanels[ActualPanel].m_pRows[ActualRow];
            int &Val = RowVal(Row);

            if(Row.m_Type == ERowType::ACTION) { RunConfigAction(GameClient(), Row.m_Min); return; }
            else if(Row.m_Type == ERowType::TOGGLE)
            {
                Val = Val ? 0 : 1;
            }
            else if(Row.m_Type == ERowType::MODE)
            {
                Val = (Val + 1) % Row.m_NumOptions;
            }
            else if(Row.m_Type == ERowType::KEYBIND)
            {
                m_WaitingForBind = true;
            }
            else if(Row.m_Type == ERowType::SLIDER)
            {
                m_DragSliderPanel = ActualPanel;
                m_DragSliderRow = ActualRow;
                UpdateSlider(ActualPanel, ActualRow);
            }
            return;
        }
    }
}

void CZZClickGui::HandleModernRightClick()
{
    const float WinW = 920.0f;
    const float WinH = 600.0f;
    const float WinX = m_ModernWinPos.x;
    const float WinY = m_ModernWinPos.y;
    const float SideW = 220.0f;
    const float HeaderH = 58.0f;

    float ModXStart = WinX + SideW + 24.0f;
    float ModW = WinW - SideW - 48.0f;
    float CardGapX = 16.0f;
    float CardGapY = 14.0f;
    float CardW = (ModW - CardGapX) * 0.5f;
    float ModY = WinY + HeaderH + 20.0f - m_ModernScroll;

    int Panel = m_ModernActiveCat;
    if(m_aSearchBuf[0] != '\0') Panel = NUM_PANELS - 1;

    int TotalRows = (Panel == NUM_PANELS - 1) ? m_NumSearchResults : s_aPanels[Panel].m_NumRows;

    float ColY[2] = { ModY, ModY };
    for(int r = 0; r < TotalRows; ++r)
    {
        int col = r % 2;
        int ActualPanel = Panel;
        int ActualRow = r;
        if(Panel == NUM_PANELS - 1)
        {
            ActualPanel = m_aSearchResultPanel[r];
            ActualRow = m_aSearchResultRow[r];
        }

        float x = ModXStart + col * (CardW + CardGapX);
        float y = ColY[col];
        float CardH = GetModernModuleHeight(ActualPanel, ActualRow);
        ColY[col] += CardH + CardGapY;

        if(PointInRect(m_MousePos, x, y, CardW, CardH))
        {
            const float BaseH = 76.0f;
	    SRow aSettings[32];
	    int SettingCount = GetModuleSettings(ActualPanel, ActualRow, aSettings);
	    bool HasBind = GetToggleConfigName(s_aPanels[ActualPanel].m_pRows[ActualRow]) != nullptr;
            bool CanExpand = SettingCount > 0 || HasBind;

            // Ignore RMB if clicking inside expanded sub-settings
            if(ActualRow == m_ExpandedRow && ActualPanel == m_ExpandedPanel && CanExpand)
            {
                float SubY = y + BaseH + 6.0f;
                float SubX = x + 16.0f;
                float SubW = CardW - 32.0f;
                for(int s = 0; s < SettingCount; ++s)
                {
                    float ItemH = (aSettings[s].m_Type == ERowType::SLIDER || aSettings[s].m_Type == ERowType::TEXT) ? 50.0f : 36.0f;
                    if(PointInRect(m_MousePos, SubX, SubY, SubW, ItemH))
                        return;
                    SubY += ItemH + 8.0f;
                }
                if(HasBind)
                {
                    if(PointInRect(m_MousePos, SubX, SubY, SubW, 36.0f))
                        return;
                }
            }

            if(CanExpand)
            {
                if(m_ExpandedPanel == ActualPanel && m_ExpandedRow == ActualRow)
                {
                    m_ExpandedPanel = -1;
                    m_ExpandedRow = -1;
                }
                else
                {
                    m_ExpandedPanel = ActualPanel;
                    m_ExpandedRow = ActualRow;
                }
            }
            return;
        }
    }
}
// Both styles consume the same feature/setting descriptors. Modern's native
// UI provides clipping, dropdowns, color popups and key binding capture.
void CZZClickGui::RenderCatalogPage(CUIRect View, int Panel, bool IncludeBots)
{
	UpdateGuiScaleRow();
	if(Panel < 0 || Panel >= 7)
		return;
	auto &Menu = GameClient()->m_Menus;
	const int Modules[] = {CMenus::CLICKGUI_COMBAT, CMenus::CLICKGUI_MOVEMENT, CMenus::CLICKGUI_RENDER, CMenus::CLICKGUI_MISC, CMenus::CLICKGUI_MISC, CMenus::CLICKGUI_VISUAL, CMenus::CLICKGUI_CLIENT};
	Menu.ClickGuiHeader(&View, Modules[Panel], s_aPanels[Panel].m_pTitle,
		Menu.LText("Enable a feature, then open its settings.", "Включите функцию и откройте её настройки."), nullptr);
	Menu.ClickGuiBeginBody(&View);
	CUIRect Left, Right;
	Menu.ClickGuiColumns(View, &Left, &Right);
	struct SFeature
	{
		int m_Panel, m_Row;
	};
	std::vector<SFeature> Features;
	for(int Row = 0; Row < s_aPanels[Panel].m_NumRows; ++Row)
		Features.push_back({Panel, Row});
	if(IncludeBots)
		for(int Row = 0; Row < s_aPanels[3].m_NumRows; ++Row)
			Features.push_back({3, Row});

	static CButtonContainer s_aColors[7][32][32], s_aKeys[7][32], s_aClearKeys[7][32];
	const char *pSearch = Menu.m_ClickGuiSearchInput.GetString();
	if(pSearch[0] && !ContainsNoCase(s_aPanels[Panel].m_pTitle, pSearch))
		Features.erase(std::remove_if(Features.begin(), Features.end(), [&](const SFeature &Item) {
			const auto &Feature = s_aPanels[Item.m_Panel].m_pRows[Item.m_Row];
			if(ContainsNoCase(Feature.m_pName, pSearch))
				return false;
			SRow Settings[32];
			const int Count = GetModuleSettings(Item.m_Panel, Item.m_Row, Settings);
			for(int i = 0; i < Count; ++i)
				if(ContainsNoCase(Settings[i].m_pName, pSearch))
					return false;
			return true;
		}),
			Features.end());
	const int Split = (int(Features.size()) + 1) / 2;
	for(int Index = 0; Index < int(Features.size()); ++Index)
	{
		const auto [Category, Row] = Features[Index];
		if(Index == Split)
			Menu.ClickGuiNextColumn(Left, &Right);
		auto &Column = Index < Split ? Left : Right;
		const SRow &Feature = s_aPanels[Category].m_pRows[Row];
		CUIRect Card = Menu.ClickGuiBeginCard(&Column, Feature.m_pName);
		auto DrawSetting = [&](const SRow &Setting, int SettingIndex) {
			int *pValue = &RowVal(Setting);
			switch(Setting.m_Type)
			{
            case ERowType::GROUP:
            {
                char Label[64]; str_format(Label,sizeof(Label),"%s ...",Setting.m_pName);
                CUIRect Hit=Card; Hit.h=26;
                if(Menu.ClickGuiActionButton(pValue,Label,&Card) || (Input()->KeyPress(KEY_MOUSE_2) && Ui()->MouseHovered(&Hit))) ToggleUiGroup(Setting.m_Min);
                break;
            }
            case ERowType::ACTION:
                if(Menu.ClickGuiActionButton(&s_aPanels[Category].m_pRows[Row], ConfigActionLabel(Setting), &Card)) RunConfigAction(GameClient(), Setting.m_Min);
                break;
            case ERowType::TEXT:
            {
                Menu.ClickGuiText(&Card, Setting.m_pName);
                CUIRect Message;
                Card.HSplitTop(24.f, &Message, &Card);
                Card.HSplitTop(6.f, nullptr, &Card);
                Ui()->DoEditBox(&ModuleTextInput(Setting), &Message, 11.f);
                break;
            }
			case ERowType::TOGGLE:
				if(Menu.ClickGuiSwitch(&Card, pValue, Setting.m_pName) && pValue == &g_Config.m_ClZzHudEditorActive && *pValue)
				{
					Menu.SetClickGuiActive(false);
					g_Config.m_ClZzClickGui = 1;
					EnterHudEditor();
				}
				break;
			case ERowType::MODE:
				if(Menu.ClickGuiChoice(&Card, pValue, Setting.m_pName, Setting.m_ppOptions, Setting.m_NumOptions) && pValue == &g_Config.m_ClZzClickGuiStyle && *pValue == 0)
				{
					Menu.SetClickGuiActive(false);
					g_Config.m_ClZzClickGui = 1;
				}
				break;
            case ERowType::KEYBIND:
            {
                char Label[96]; str_format(Label,sizeof(Label),"Bind: %s",s_pFlyKeyCapture==pValue?"Press key":Input()->KeyName(*pValue));
                if(Menu.ClickGuiActionButton(pValue,Label,&Card)) s_pFlyKeyCapture=pValue;
                break;
            }
			case ERowType::SLIDER:
                if(Setting.m_pValue == &CConfig::m_ClMioEdgeBlockDistance)
                    Menu.ClickGuiSlider(&Card, pValue, Setting.m_pName, Setting.m_Min, Setting.m_Max, "", &CUi::ms_LinearScrollbarScale, nullptr, 100);
                else
                    Menu.ClickGuiSlider(&Card, pValue, Setting.m_pName, Setting.m_Min, Setting.m_Max);
				break;
            case ERowType::COLOR:
            {
                if(Menu.ClickGuiActionButton(&s_aColors[Category][Row][SettingIndex], Setting.m_pName, &Card)) s_pInlineColor = s_pInlineColor == pValue ? nullptr : pValue;
                if(s_pInlineColor == pValue) {
                    CUIRect Palette; Card.HSplitTop(137.f, &Palette, &Card);
                    const vec2 PreviousMouse = m_MousePos; m_MousePos = Ui()->MousePos();
                    m_RenderingPanel = -1;
                    RenderInlineColor(*pValue, Palette.x+6.f, Palette.y+4.f, Palette.w-12.f, 1.f);
                    m_MousePos = PreviousMouse;
                }
                break;
            }
			}
		};
		bool &Expanded = s_aCatalogExpanded[Category][Row];
		CUIRect ModuleHeader = Column;
		ModuleHeader.h = Card.y - Column.y + (Feature.m_Type == ERowType::TOGGLE ? 22.f : 0.f);
		const int ModuleClick = Ui()->DoButtonLogic(&s_aCatalogExpanded[Category][Row], 0, &ModuleHeader, BUTTONFLAG_LEFT | BUTTONFLAG_RIGHT);
		if(ModuleClick == 2 || (ModuleClick == 1 && Feature.m_pExt == &s_ClientGuiStorage))
			Expanded = !Expanded;
		const float Dt = std::clamp(Client()->RenderFrameTime(), 0.f, .1f);
		float &Hover = s_aCatalogHover[Category][Row];
		Hover = g_Config.m_ClZzClickGuiAnimations ? SmoothValue(Hover, Ui()->MouseHovered(&ModuleHeader) ? 1.f : 0.f, Dt, 13.f) : (Ui()->MouseHovered(&ModuleHeader) ? 1.f : 0.f);
		if(Hover > .01f)
			ModuleHeader.Draw(CUi::ms_ClickGuiAccent.WithAlpha(Hover * .09f), IGraphics::CORNER_ALL, 8.f);
		if(Feature.m_Type == ERowType::TOGGLE)
		{
			int &Enabled = RowVal(Feature);
			if(ModuleClick == 1)
			{
				Enabled ^= 1;
				if(Feature.m_pValue == &CConfig::m_ClZzHudEditorActive && Enabled)
				{
					Menu.SetClickGuiActive(false);
					g_Config.m_ClZzClickGui = 1;
					EnterHudEditor();
				}
			}
			CUIRect State;
			Card.HSplitTop(22.f, &State, &Card);
			Ui()->DoLabel(&State, Enabled ? Menu.LText("Enabled", "Включено") : Menu.LText("Disabled", "Выключено"), 11.f, TEXTALIGN_ML);
			CUIRect Indicator = State;
			Indicator.x += Indicator.w - 10.f;
			Indicator.w = Indicator.h = 6.f;
			Indicator.y += 8.f;
			float &Toggle = s_aCatalogToggle[Category][Row];
			Toggle = g_Config.m_ClZzClickGuiAnimations ? SmoothValue(Toggle, Enabled ? 1.f : 0.f, Dt, 14.f) : (Enabled ? 1.f : 0.f);
			Indicator.Draw(ZZThemeLerp(ColorRGBA(.4f, .4f, .45f, .5f), CUi::ms_ClickGuiAccent, Toggle), IGraphics::CORNER_ALL, 3.f);
		}
		else
			DrawSetting(Feature, 0);
		SRow Settings[32];
		const int Count = GetModuleSettings(Category, Row, Settings);
		const char *pConfig = Feature.m_Type == ERowType::TOGGLE ? GetToggleConfigName(Feature) : nullptr;
		float &Expansion = s_aCatalogExpansion[Category][Row];
		Expansion = g_Config.m_ClZzClickGuiAnimations ? SmoothValue(Expansion, Expanded ? 1.f : 0.f, Dt, 12.f) : (Expanded ? 1.f : 0.f);
		if(std::abs(Expansion - (Expanded ? 1.f : 0.f)) < .001f)
			Expansion = Expanded ? 1.f : 0.f;
		if(Expanded || Expansion > .001f)
		{
			const float DetailsY = Card.y;
			CUIRect Reveal = Card;
			const float OldHeight = s_aCatalogDetailsHeight[Category][Row];
			Reveal.h = (OldHeight > 0 ? OldHeight : Count * 42.f + (pConfig ? 31.f : 0.f)) * Expansion;
			Ui()->ClipEnable(&Reveal);
			for(int Setting = 0; Setting < Count; ++Setting)
				DrawSetting(Settings[Setting], Setting);
			if(Feature.m_pValue == &CConfig::m_ClMioDiscordRpc)
			{
				Menu.ClickGuiText(&Card, g_Config.m_ClMioDiscordAppId[0] ? "Discord Application ID" : "Placeholder: add a Discord Application ID to enable activity");
				static CLineInput s_DiscordAppId(g_Config.m_ClMioDiscordAppId, sizeof(g_Config.m_ClMioDiscordAppId));
				CUIRect AppId;
				Card.HSplitTop(24.f, &AppId, &Card);
				Card.HSplitTop(6.f, nullptr, &Card);
				Ui()->DoEditBox(&s_DiscordAppId, &AppId, 11.f);
			}
			if(pConfig)
			{
				char Command[96];
				if(Feature.m_pValue == &CConfig::m_ClMioAutoDrag || Feature.m_pValue == &CConfig::m_ClMioAutoHoldJump)
					BuildModuleBind(Command, sizeof(Command), pConfig);
				else
					str_format(Command, sizeof(Command), "toggle %s 0 1", pConfig);
				CBindSlot Current = EMPTY_BIND_SLOT;
				for(int Mod = 0; Mod < KeyModifier::COMBINATION_COUNT; ++Mod)
					for(int Key = KEY_FIRST; Key < KEY_LAST; ++Key)
						if(Current == EMPTY_BIND_SLOT && str_comp(GameClient()->m_Binds.Get(Key, Mod), Command) == 0)
							Current = CBindSlot(Key, Mod);
				CUIRect Line, KeyRect;
				Card.HSplitTop(26, &Line, &Card);
				Card.HSplitTop(5, nullptr, &Card);
				Line.VSplitMid(&Line, &KeyRect, 8);
				Ui()->DoLabel(&Line, Menu.LText("Key bind", "Клавиша"), 11, TEXTALIGN_ML);
				const auto Result = GameClient()->m_KeyBinder.DoKeyReader(&s_aKeys[Category][Row], &s_aClearKeys[Category][Row], &KeyRect, Current, false);
				if(!Result.m_Aborted && Result.m_Bind != Current)
				{
					if(Current.m_Key != KEY_UNKNOWN)
						GameClient()->m_Binds.Bind(Current.m_Key, "", false, Current.m_ModifierMask);
					if(Result.m_Bind.m_Key != KEY_UNKNOWN)
						GameClient()->m_Binds.Bind(Result.m_Bind.m_Key, Command, false, Result.m_Bind.m_ModifierMask);
				}
			}
			Ui()->ClipDisable();
			s_aCatalogDetailsHeight[Category][Row] = Card.y - DetailsY;
			Card.y = DetailsY + s_aCatalogDetailsHeight[Category][Row] * Expansion;
		}
		Menu.ClickGuiEndCard(&Column, Card, Feature.m_pName);
	}
	Menu.ClickGuiEndBody();
}

bool CZZClickGui::CatalogMatches(int Panel, const char *pSearch) const
{
	UpdateGuiScaleRow();
	if(Panel < 0 || Panel >= 7)
		return false;
	if(ContainsNoCase(s_aPanels[Panel].m_pTitle, pSearch))
		return true;
	for(int Row = 0; Row < s_aPanels[Panel].m_NumRows; ++Row)
	{
		if(ContainsNoCase(s_aPanels[Panel].m_pRows[Row].m_pName, pSearch))
			return true;
		SRow Settings[32];
		const int Count = GetModuleSettings(Panel, Row, Settings);
		for(int i = 0; i < Count; ++i)
			if(ContainsNoCase(Settings[i].m_pName, pSearch))
				return true;
	}
	return false;
}
void CZZClickGui::OpenCatalogSettings(int Panel, int Row)
{
	if(Panel >= 0 && Panel < 7 && Row >= 0 && Row < s_aPanels[Panel].m_NumRows)
	{
		s_aCatalogExpanded[Panel][Row] = true;
		GameClient()->m_Menus.m_ClickGuiSearchInput.Set(s_aPanels[Panel].m_pRows[Row].m_pName);
	}
}

bool CZZClickGui::CustomHudUsesGlass()
{
	if(!g_Config.m_ClZzCustomHud || g_Config.m_ClZzHudEditorActive || !ZZGlass::Active(Graphics()))
		return false;
	LoadHudLayout();
	for(int i = 0; i < m_NumHudElements; ++i)
		if(m_aHudElements[i].m_Enabled && m_aHudElements[i].m_BgAlpha > 0)
			return true;
	return false;
}

void CZZClickGui::RenderCustomHud(float ScreenW, float ScreenH, float Alpha)
{
	LoadHudLayout();
	if(!g_Config.m_ClZzCustomHud || g_Config.m_ClZzHudEditorActive || m_HudEditorClosing) return;
	for(int i = 0; i < m_NumHudElements; ++i)
	{
		const auto &Hud = m_aHudElements[i];
        if(!Hud.m_Enabled) continue;
        if(Hud.m_Type >= 14) continue;
        if(Hud.m_Type == 13) {
            const float S = Hud.m_Scale/100.f;
            const float Width=MusicWidget::Width*S,Height=MusicWidget::Height(g_Config.m_ClMioMusicLyrics)*S;
            GameClient()->m_MusicSMTC.RenderHudWidget(std::clamp(ScreenW*Hud.m_X/100.f-Width*.5f,0.f,std::max(0.f,ScreenW-Width)), std::clamp(ScreenH*Hud.m_Y/100.f-Height*.5f,0.f,std::max(0.f,ScreenH-Height)), S, Alpha, Hud.m_BgAlpha / 100.f, Hud.m_Color, Hud.m_BgColor);
            continue;
        }
		char Text[256];
		HudElementPreviewText(Hud.m_Type, Hud.m_aText, Text, sizeof(Text));
		const float Scale = Hud.m_Scale / 100.f, Font = 14.f * Scale;
		const float Width = TextRender()->TextWidth(Font, Text) + 16.f * Scale, Height = Font + 10.f * Scale;
		const float X = std::clamp(ScreenW * Hud.m_X / 100.f - Width / 2.f, 0.f, std::max(0.f, ScreenW - Width));
		const float Y = std::clamp(ScreenH * Hud.m_Y / 100.f - Height / 2.f, 0.f, std::max(0.f, ScreenH - Height));
		const auto Color = [&](int Packed, bool Background) {
			if(Packed == -2)
				return color_cast<ColorRGBA>(ColorHSLA(fmodf(LocalTime() * .15f, 1.f), Background ? .85f : 1.f, Background ? .32f : .55f));
			if(Packed == -1)
				return Background ? ColorRGBA(.01f, .01f, .02f, 1) : color_cast<ColorRGBA>(ColorHSLA(g_Config.m_ClMioTextColor));
			return color_cast<ColorRGBA>(ColorHSLA(Packed));
		};
		const float Opacity = Hud.m_BgAlpha / 100.f * Alpha;
		if(!ZZGlass::DrawGlass(Graphics(), X, Y, Width, Height, 6.f * Scale, IGraphics::CORNER_ALL, Opacity, Color(Hud.m_BgColor, true).WithAlpha(.35f)))
			Graphics()->DrawRect(X, Y, Width, Height, Color(Hud.m_BgColor, true).WithAlpha(Opacity), IGraphics::CORNER_ALL, 6.f * Scale);
		Graphics()->DrawRect4(X + 1, Y + 1, Width - 2, 1.f, ColorRGBA(1, 1, 1, .18f * Opacity), ColorRGBA(1, 1, 1, .04f * Opacity), ColorRGBA(1, 1, 1, 0), ColorRGBA(1, 1, 1, 0), 0, 0);
		TextRender()->TextColor(Color(Hud.m_Color, false).WithAlpha(Alpha));
		TextRender()->Text(X + 8.f * Scale, Y + 5.f * Scale, Font, Text);
	}
	TextRender()->TextColor(TextRender()->DefaultTextColor());
}

ColorRGBA CZZClickGui::HudWidgetColor(int Type,ColorRGBA Fallback)
{
    LoadHudLayout();
    for(int i=0;i<m_NumHudElements;++i) if(m_aHudElements[i].m_Type==Type)
    {
        const int Color=m_aHudElements[i].m_Color;
        if(Color==-2) return color_cast<ColorRGBA>(ColorHSLA(fmodf(LocalTime()*.15f,1.f),1.f,.55f));
        if(Color!=-1) return color_cast<ColorRGBA>(ColorHSLA(Color));
        break;
    }
    return Fallback;
}

void CZZClickGui::WithHudWidget(int Type, vec2 Origin, const std::function<void()> &Draw)
{
    LoadHudLayout();
    if(g_Config.m_ClZzCustomHud) for(int i=0;i<m_NumHudElements;++i) if(m_aHudElements[i].m_Type == Type) {
        const auto &H = m_aHudElements[i];
        if(!H.m_Enabled) return;
        float Old[4]; Graphics()->GetScreen(&Old[0],&Old[1],&Old[2],&Old[3]);
        const float S = std::clamp(H.m_Scale/100.f,.5f,3.f);
        const vec2 Target(Old[0]+(Old[2]-Old[0])*H.m_X/100.f,Old[1]+(Old[3]-Old[1])*H.m_Y/100.f);
        Graphics()->MapScreen((Old[0]-Target.x)/S+Origin.x,(Old[1]-Target.y)/S+Origin.y,(Old[2]-Target.x)/S+Origin.x,(Old[3]-Target.y)/S+Origin.y);
        const int OldOpacity=g_Config.m_ClMioActiveListOpacity;
        if(Type==25) g_Config.m_ClMioActiveListOpacity=H.m_BgAlpha;
        const std::optional<ColorRGBA> Tint=H.m_Color==-1 || Type==24 ? std::nullopt : std::optional<ColorRGBA>(HudWidgetColor(Type,ColorRGBA(1,1,1,1)));
        const MioHudTint::CScope ColorScope(Tint);
        Draw();
        g_Config.m_ClMioActiveListOpacity=OldOpacity;
        Graphics()->MapScreen(Old[0],Old[1],Old[2],Old[3]); return;
    }
    if(Type!=25 && Type!=24) Draw();
}
