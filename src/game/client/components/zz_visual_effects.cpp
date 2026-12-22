#include "mio_particle_shape.h"
#include "zz_visual_effects.h"
#include <game/client/prediction/entities/character.h>
#include <game/client/prediction/freeze_utils.h>

// ============================================================================
//  ВАЖНО ДЛЯ ИНТЕГРАЦИИ:
//  Добавь в конфиг клиента (там же, где остальные m_ClZz*) новые переменные:
//      int m_ClZzHitColorSelfHit;   // 0 = only others, 1 = also self, default 0
//  Она используется в ProcessHitEvents() для фильтрации попаданий по себе.
// ============================================================================

#include <algorithm>
#include <cstdint>
#include <cstring>
#include <cmath>
#include <vector>

#include <base/color.h>
#include <base/system.h>

#include <engine/client.h>
#include <engine/graphics.h>
#include <engine/input.h>
#include <engine/keys.h>
#include <engine/shared/config.h>

#include <game/client/animstate.h>
#include <game/collision.h>
#include <game/mapitems.h>
#include <game/client/components/menus.h>
#include <game/client/components/mio_bots.h>
#include <game/client/gameclient.h>
#include <game/client/zz_mio.h>

namespace {
    inline float FepHash(float A, float B)
    {
        const float Value = std::sin(A * 12.9898f + B * 78.233f) * 43758.5453f;
        return Value - std::floor(Value);
    }

    inline ColorRGBA FepMixColor(ColorRGBA From, ColorRGBA To, float T)
    {
        return ColorRGBA(
            From.r + (To.r - From.r) * T,
            From.g + (To.g - From.g) * T,
            From.b + (To.b - From.b) * T,
            From.a);
    }

    inline float FepEaseOut(float T)
    {
        const float Inv = 1.0f - std::clamp(T, 0.0f, 1.0f);
        return 1.0f - Inv * Inv * Inv;
    }
}

namespace
{
static const float s_aHudHues[] = {0.0f, 0.11f, 0.33f, 0.5f, 0.62f, 0.83f};
float Hash01(uint32_t Value)
{
    Value ^= Value >> 16;
    Value *= 0x7feb352dU;
    Value ^= Value >> 15;
    Value *= 0x846ca68bU;
    Value ^= Value >> 16;
    return (Value & 0x00ffffffU) / 16777215.0f;
}

float SmoothFactor(float DeltaTime, float Response)
{
    return 1.0f - std::exp(-std::clamp(DeltaTime, 0.0f, 0.05f) * Response);
}

int CollectActiveFeatureNames(CGameClient *pGameClient, const char **ppNames, int Capacity)
{
    int Count = 0;
    const auto Add = [&](bool Enabled, const char *pName) {
        if(!Enabled)
            return;
        if(ppNames && Count < Capacity)
            ppNames[Count] = pName;
        ++Count;
    };

    Add(g_Config.m_ClMioKillEffects, "Kill Effects");
    Add(g_Config.m_ClMioUnfocusedFps, "UnfocusedFPS");
    Add(g_Config.m_ClMioModDetector, "ModDetector");
    Add(g_Config.m_ClMioAntiSpam, "AntiSpam");
    Add(g_Config.m_ClMioNameProtect, "NameProtect");
    Add(g_Config.m_ClMioNoNarrator, "NoNarrator");
    Add(g_Config.m_ClMioNoRotate, "NoRotate");
    Add(g_Config.m_ClMioTimer, "Timer");
    Add(g_Config.m_ClMioVelocity, "Velocity");
    Add(g_Config.m_ClMioFastFall,"Fast Fall");
    Add(g_Config.m_ClMioStep,"Step");
    Add(g_Config.m_ClMioSprint, "Sprint");
    Add(g_Config.m_ClMioNoJumpDelay, "NoJumpDelay");
    Add(g_Config.m_ClMioJetFly, "Jet Fly");
    Add(g_Config.m_ClMioHookRide, "Hook Ride");
    Add(g_Config.m_ClMioGhostMove, "GhostMove");
    Add(g_Config.m_ClMioAura, "Aura");
    Add(g_Config.m_ClMioAutoClicker, "AutoClicker");
    Add(g_Config.m_ClMioMultiTask, "MultiTask");
    Add(g_Config.m_ClMioSkinFlicker, "SkinFlicker");
    Add(g_Config.m_ClMioMiddleClick, "MiddleClick");
    Add(g_Config.m_ClMioBubbleChatSpoof, "BubbleChatSpoof");
    Add(g_Config.m_ClMioFakeLag, "Fake lag");
    Add(g_Config.m_ClMioNoDummyDelay, "NoDummy delay");
    Add(g_Config.m_ClMioFastPractice, "Fast practice");
    Add(g_Config.m_ClMioParticles, "Map particles");
    Add(g_Config.m_ClZzHitColorEnabled, "Hit Color");
    Add(g_Config.m_ClMioNoRender, "NoRender");
    Add(MioPremiumFeature(g_Config.m_ClMioFakePing), "PingSpoof");
    Add(MioPremiumFeature(g_Config.m_ClMioSwing), "Swing");
    Add(g_Config.m_ClMioSpammer, "Spammer");
    Add(g_Config.m_ClMioTrajectories, "Trajectories");
    Add(g_Config.m_ClZzAimbotEnabled, "Aimbot");
    Add(g_Config.m_ClZzHammerAssistEnabled, "Hammer Assist");
    Add(g_Config.m_KxFakeAim, "Fake Aim");
    Add(g_Config.m_KxRapidFire, "Rapid Fire");
    Add(g_Config.m_ClUnfreezeBot, "Laser Unfreeze");
    Add(g_Config.m_ClZzAutoAled, "Auto Aled");
    Add(MioPremiumFeature(g_Config.m_ClZzAutoShotgun), "Auto Shotgun");
    Add(g_Config.m_ClZzHammerGun, "Hammer Gun");
    Add(g_Config.m_ClZzBalanceBot, "Balance Bot");
    Add(g_Config.m_ClZzFngTriggerLaser, "FNG Laser");
    Add(g_Config.m_ClZzPseudoFlyEnabled, "Pseudo Fly");
    Add(g_Config.m_ClZzWFlyEnabled, "W Fly");
    Add(g_Config.m_ClZzHookFly, "Hook Fly");
    Add(g_Config.m_ClZzAvoidEnabled, "Avoid");
    Add(g_Config.m_ClZzFentBotEnabled, "FentBot");
    Add(MioPremiumFeature(g_Config.m_ClZzCompanionEnabled), "Companion");
    Add(MioPremiumFeature(g_MioBots.m_SpawnBlock), "Spawn Block");
    Add(g_MioBots.m_AutoRehook, "Auto Rehook");
    Add(g_MioBots.m_EdgeBlock, "Edge Block");
    Add(g_Config.m_ClMioAllDummyCopy, "All Dummy Copy");
    Add(g_Config.m_ClZzTripleFly, "Triple Fly");
    Add(MioPremiumFeature(g_Config.m_ClMioAutoDrag) || pGameClient->m_Controls.m_aAutoDragHeld[g_Config.m_ClDummy], "Auto Drag");
    Add(MioPremiumFeature(g_Config.m_ClMioAutoHoldJump), "Auto Hold Jump");

    return ppNames ? std::min(Count, Capacity) : Count;
}

}

bool CZZVisualEffects::IsAlive(int ClientId) const
{
    return ClientId >= 0 && ClientId < MAX_CLIENTS && GameClient()->m_Snap.m_aCharacters[ClientId].m_Active;
}

bool CZZVisualEffects::IsFrozen(int ClientId) const
{
    if(ClientId < 0 || ClientId >= MAX_CLIENTS)
        return false;
    const CGameClient::CClientData &Data = GameClient()->m_aClients[ClientId];
    return Data.m_FreezeEnd != 0 || Data.m_DeepFrozen;
}

int CZZVisualEffects::FindNearestTee(vec2 Pos, float MaxDistance) const
{
    int Best = -1;
    float BestDistance = MaxDistance;
    for(int i = 0; i < MAX_CLIENTS; ++i)
    {
        if(!IsAlive(i))
            continue;
        const float Distance = distance(GetSnapPos(i), Pos);
        if(Distance < BestDistance)
        {
            BestDistance = Distance;
            Best = i;
        }
    }
    return Best;
}

vec2 CZZVisualEffects::GetSnapPos(int ClientId) const
{
    const CNetObj_Character &Char = GameClient()->m_Snap.m_aCharacters[ClientId].m_Cur;
    return vec2(Char.m_X, Char.m_Y);
}

void CZZVisualEffects::DoHit(int ClientId, vec2 From)
{
    if(!IsAlive(ClientId))
        return;

    if(g_Config.m_ClMioHitOwnHits && !GameClient()->m_MioRender.IsOwnHit(ClientId))
        return;
    auto &Tint = m_aHits[ClientId];
    const float Span = std::max(.05f, g_Config.m_ClZzHitColorDuration / 1000.f);
    // Snapshot damage and hammer events can describe the same impact.
    if(Tint.m_Life > 0 && Span - Tint.m_Life < .05f)
        return;
    Tint.m_Span = Tint.m_Life = Span;
    auto It = std::find_if(m_aHitBursts.begin(), m_aHitBursts.end(), [](const SHit &Burst) { return Burst.m_Life <= 0; });
    if(It == m_aHitBursts.end())
        return;
    SHit &Hit = *It;
    Hit = {};
    Hit.m_ClientId = ClientId;
    // 1 second by default, pulled from your config
    Hit.m_Span = std::max(0.05f, g_Config.m_ClZzHitColorDuration / 1000.0f);

    Hit.m_Life = Hit.m_Span;
    Hit.m_Count = std::clamp(g_Config.m_ClMioHitParticleCount,1,MAX_HIT_SPARKS);

    const vec2 Pos = GetSnapPos(ClientId);
    Hit.m_Pos=Pos;
    const vec2 Away = Pos - From;
    Hit.m_Push = length(Away) > 0.001f ? normalize(Away) : vec2(0.0f, -1.0f);

    const float Radius = 48.0f;
    const float Spin = 1.0f;
    const float Seed = static_cast<float>(time_get() % 100000) * 0.001f;

    for(int i = 0; i < Hit.m_Count; ++i)
    {
        SSpark &Spark = Hit.m_aSparks[i];
        const float A = FepHash(Seed + i * 1.7f, 3.1f);
        const float B = FepHash(Seed + i * 2.3f, 7.7f);
        const float C = FepHash(Seed + i * 3.9f, 1.3f);

        Spark.m_Angle = (i * 2.0f * pi / std::max(1, Hit.m_Count)) + (A - 0.5f) * 0.9f;
        Spark.m_Spin = Spin * (0.7f + B * 0.6f) * (C > 0.5f ? 1.0f : -1.0f);
        Spark.m_Radius = Radius * (0.78f + B * 0.44f);
        Spark.m_Rise = (A - 0.35f) * Radius * 0.5f;
        Spark.m_Size = 1.0f + C * 1.4f;
        Spark.m_Delay = A * 0.12f;
    }
}

void CZZVisualEffects::ProcessHitEvents()
{
    if(!g_Config.m_ClZzHitColorEnabled || Client()->State() != IClient::STATE_ONLINE)
        return;

    const int LocalId = GameClient()->m_Snap.m_LocalClientId;
    if(GameClient()->m_NewTick && !GameClient()->m_MioRender.PracticeActive()) {

    // --- Damage indicators + hammer hits from snapshot ---
    {
        const int SnapType = IClient::SNAP_CURRENT;
        const int Num = Client()->SnapNumItems(SnapType);
        for(int Index = 0; Index < Num; ++Index)
        {
            const IClient::CSnapItem Item = Client()->SnapGetItem(SnapType, Index);

            if(Item.m_Type == NETEVENTTYPE_DAMAGEIND)
            {
                const CNetEvent_DamageInd *pEvent = (const CNetEvent_DamageInd *)Item.m_pData;
                const vec2 At(pEvent->m_X, pEvent->m_Y);
                const int Id = FindNearestTee(At, 64.0f);
                if(Id >= 0)
                {
                    // Self-hit: only trigger if m_ClZzHitColorSelfHit is enabled
                    if(Id == LocalId && !g_Config.m_ClZzHitColorSelfHit)
                        continue;
                    DoHit(Id, At - direction(pEvent->m_Angle / 256.0f) * 32.0f);
                }
            }
            else if(Item.m_Type == NETEVENTTYPE_HAMMERHIT)
            {
                const CNetEvent_HammerHit *pEvent = (const CNetEvent_HammerHit *)Item.m_pData;
                const vec2 At(pEvent->m_X, pEvent->m_Y);
                const int Id = FindNearestTee(At, 80.0f);
                if(Id >= 0)
                {
                    // Self-hit: only trigger if m_ClZzHitColorSelfHit is enabled
                    if(Id == LocalId && !g_Config.m_ClZzHitColorSelfHit)
                        continue;
                    DoHit(Id, At);
                }
            }
        }
    }

    // --- Freeze also counts as being hit ---
    for(int i = 0; i < MAX_CLIENTS; ++i)
    {
        if(!IsAlive(i))
        {
            m_aWasFrozen[i] = false;
            continue;
        }
        // Self-hit: skip local player freeze tinting if self-hit is disabled
        if(i == LocalId && !g_Config.m_ClZzHitColorSelfHit)
        {
            m_aWasFrozen[i] = IsFrozen(i);
            continue;
        }
        const bool NowFrozen = IsFrozen(i);
        if(!g_Config.m_ClMioHitOwnHits && NowFrozen && !m_aWasFrozen[i])
            DoHit(i, GameClient()->m_aClients[i].m_RenderPos + vec2(0.0f, 24.0f));
        m_aWasFrozen[i] = NowFrozen;
    }

    }
    // --- Advance timers by real time (not frames) ---
    const int64_t Now = time_get();
    const float FrameTime = m_LastHitRenderTime == 0 ? 0.0f : std::clamp(static_cast<float>(Now - m_LastHitRenderTime) / static_cast<float>(time_freq()), 0.0f, 0.25f);
    m_LastHitRenderTime = Now;
    for(auto &Burst : m_aHitBursts) Burst.m_Life = std::max(0.f, Burst.m_Life - FrameTime);

    for(int i = 0; i < MAX_CLIENTS; ++i)
    {
        if(m_aHits[i].m_Life <= 0.0f)
            continue;
        m_aHits[i].m_Life = std::max(0.0f, m_aHits[i].m_Life - FrameTime);
    }
}

ColorRGBA CZZVisualEffects::GetHitFlashColor(int ClientId) const
{
    if(!g_Config.m_ClMioHitParticleRainbow) return color_cast<ColorRGBA>(ColorHSLA(g_Config.m_ClZzHitColorColor));
    return color_cast<ColorRGBA>(ColorHSLA(std::fmod(LocalTime()*.18f+ClientId*.07f,1.f),.8f,.65f));
}

void CZZVisualEffects::ApplyHitTinting()
{
    if(!g_Config.m_ClZzHitColorEnabled)
        return;

    const float Strength = std::clamp(g_Config.m_ClZzHitColorIntensity / 100.0f, 0.0f, 1.0f);
    if(Strength <= 0.001f)
        return;

    for(int i = 0; i < MAX_CLIENTS; ++i)
    {
        m_aTinted[i] = false;
        const SHit &Hit = m_aHits[i];
        if(Hit.m_Life <= 0.0f || !IsAlive(i))
            continue;

        const float T = std::clamp(Hit.m_Life / Hit.m_Span, 0.0f, 1.0f);

        // PULSE: brightness oscillates over the whole 1-second lifetime (~5 pulses per sec)
        const float Pulse = 0.7f + 0.3f * sinf((1.0f - T) * pi * 10.0f);
        float Amount = Strength * T * T * Pulse;

        // Bright flash at the very start (first 15% of lifetime)
        if(T > 0.85f)
            Amount = std::min(1.0f, Amount + (T - 0.85f) / 0.15f * (1.0f - Amount));

        if(Amount <= 0.004f)
            continue;

        CTeeRenderInfo *pInfo = &GameClient()->m_aClients[i].m_RenderInfo;
        const ColorRGBA Color = GetHitFlashColor(i);

        m_aSavedBody[i] = pInfo->m_ColorBody;
        m_aSavedFeet[i] = pInfo->m_ColorFeet;
        m_aSavedCustom[i] = pInfo->m_CustomColoredSkin;
        m_aTinted[i] = true;

        const ColorRGBA Body = pInfo->m_CustomColoredSkin ? pInfo->m_ColorBody : ColorRGBA(1.0f, 1.0f, 1.0f, 1.0f);
        const ColorRGBA Feet = pInfo->m_CustomColoredSkin ? pInfo->m_ColorFeet : ColorRGBA(1.0f, 1.0f, 1.0f, 1.0f);

        pInfo->m_CustomColoredSkin = true;
        pInfo->m_ColorBody = FepMixColor(Body, Color, Amount).WithAlpha(m_aSavedBody[i].a);
        pInfo->m_ColorFeet = FepMixColor(Feet, Color, Amount).WithAlpha(m_aSavedFeet[i].a);
    }
}

void CZZVisualEffects::RestoreHitTinting()
{
    for(int i = 0; i < MAX_CLIENTS; ++i)
    {
        if(!m_aTinted[i])
            continue;
        CTeeRenderInfo *pInfo = &GameClient()->m_aClients[i].m_RenderInfo;
        pInfo->m_ColorBody = m_aSavedBody[i];
        pInfo->m_ColorFeet = m_aSavedFeet[i];
        pInfo->m_CustomColoredSkin = m_aSavedCustom[i];
        m_aTinted[i] = false;
    }
}

void CZZVisualEffects::RenderHitEffects(float ScreenW, float ScreenH, float Strength)
{
    if(!g_Config.m_ClZzHitColorEnabled || Client()->State() != IClient::STATE_ONLINE)
        return;

    const float Zoom = GameClient()->m_Camera.m_Zoom;
    const vec2 CamPos = GameClient()->m_Camera.m_Center;

    float aOldScreen[4];
    Graphics()->GetScreen(&aOldScreen[0], &aOldScreen[1], &aOldScreen[2], &aOldScreen[3]);
    Graphics()->MapScreenToInterface(CamPos.x, CamPos.y, Zoom);

    const float Speed=g_Config.m_ClMioHitParticleSpeed/100.f;
    const float Gravity=g_Config.m_ClMioHitParticleGravity*2.f;
    int Budget=384;
    bool Begun=false;
    for(const SHit &Hit : m_aHitBursts) {
        if(Budget <= 0) break;
        const int i = Hit.m_ClientId;
        if(Hit.m_Life<=0.f || Hit.m_Count<=0 || !GameClient()->m_MioRender.PracticeVisible(i)) continue;
        const float AgeSeconds=Hit.m_Span-Hit.m_Life;
        const float Fade=std::clamp(Hit.m_Life/Hit.m_Span*1.5f,0.f,1.f);
        const auto Color=GetHitFlashColor(i).WithAlpha(Fade*g_Config.m_ClMioHitParticleOpacity/100.f*Strength);
        if(!Begun) { Graphics()->TextureClear(); Graphics()->BlendNormal(); Graphics()->QuadsBegin(); Begun=true; }
        for(int n=0;n<Hit.m_Count && Budget>0;++n) {
            const auto &Spark=Hit.m_aSparks[n];
            const float Age=AgeSeconds-Spark.m_Delay;
            if(Age<0) continue;
            const vec2 Velocity=direction(Spark.m_Angle)*(45.f+Spark.m_Radius)*Speed+Hit.m_Push*25.f*Speed;
            const vec2 Pos=Hit.m_Pos+Velocity*Age+vec2(0,.5f*Gravity*Age*Age);
            if(std::abs(Pos.x-CamPos.x)>ScreenW*Zoom || std::abs(Pos.y-CamPos.y)>ScreenH*Zoom) continue;
            Graphics()->SetColor(Color);
            MioParticleShape(Graphics(),Pos,g_Config.m_ClMioHitParticleSize*(.65f+Spark.m_Size*.2f),g_Config.m_ClMioHitParticleShape,Age*Spark.m_Spin);
            --Budget;
        }
    }
    if(Begun)
    {
        Graphics()->QuadsEnd();
        Graphics()->BlendNormal();
        Graphics()->SetColor(1.0f, 1.0f, 1.0f, 1.0f);
    }
    Graphics()->MapScreen(aOldScreen[0], aOldScreen[1], aOldScreen[2], aOldScreen[3]);
}

int CZZVisualEffects::PickTarget() const
{
    const int Local = GameClient()->m_Snap.m_LocalClientId;
    if(Local < 0 || Local >= MAX_CLIENTS) return -1;
    if(!GameClient()->m_Snap.m_pLocalCharacter) return -1;

    const int Mode = g_Config.m_ClZzTargetHudMode;

    // 1. Проверяем hooked player
    if(Mode == 1 || Mode == 2)
    {
        const int Hooked = GameClient()->m_Snap.m_pLocalCharacter->m_HookedPlayer;
        if(Hooked >= 0 && Hooked < MAX_CLIENTS && GameClient()->m_Snap.m_aCharacters[Hooked].m_Active)
            return Hooked;
    }

    // 2. Ищем по прицелу
    if(Mode == 0 || Mode == 2)
    {
        const vec2 LocalPos = GameClient()->m_aClients[Local].m_RenderPos;
        const vec2 Mouse = GameClient()->m_Controls.m_aMousePos[g_Config.m_ClDummy];
        if(length(Mouse) < 1.0f) return -1;
        const vec2 Aim = normalize(Mouse);

        int Best = -1;
        float BestScore = 0.0f;
        for(int i = 0; i < MAX_CLIENTS; ++i)
        {
            if(i == Local || !GameClient()->m_Snap.m_aCharacters[i].m_Active) continue;
            
            const vec2 Delta = GameClient()->m_aClients[i].m_RenderPos - LocalPos;
            const float Dist = length(Delta);
            if(Dist < 1.0f || Dist > 1400.0f) continue;
            
            const float Dot = dot(normalize(Delta), Aim);
            if(Dot < 0.94f) continue; // ~20 градусов вокруг прицела
            
            const float Score = Dot - Dist / 20000.0f;
            if(Best < 0 || Score > BestScore)
            {
                Best = i;
                BestScore = Score;
            }
        }
        return Best;
    }
    return -1;
}

void CZZVisualEffects::RenderTargetHud(float ScreenW, float ScreenH, float Strength)
{
    if(!MioPremiumFeature(g_Config.m_ClZzTargetHud) || Client()->State() != IClient::STATE_ONLINE) return;

    const int Target = PickTarget();
    const float DeltaTime = std::clamp(Client()->RenderFrameTime(), 0.0f, 0.05f);
    
    if(Target != m_TargetId && Target >= 0)
        m_TargetId = Target;

        // Плавное появление/затухание
    float TargetVal = Target >= 0 ? 1.0f : 0.0f;
    m_TargetFade += (TargetVal - m_TargetFade) * SmoothFactor(DeltaTime, 6.0f * (g_Config.m_ClZzAnimationSpeed / 100.0f));

    if(m_TargetFade <= 0.01f || m_TargetId < 0 || m_TargetId >= MAX_CLIENTS) return;
    if(!GameClient()->m_Snap.m_aCharacters[m_TargetId].m_Active)
    {
        m_TargetFade = std::max(0.0f, m_TargetFade - DeltaTime * 6.0f);
        if(m_TargetFade <= 0.01f) return;
    }

    const float Scale = g_Config.m_ClZzTargetHudSize / 100.0f;
    const float Width = 118.0f * Scale;
    const float Height = (g_Config.m_ClZzTargetHudShowClan ? 40.0f : 32.0f) * Scale;
    const float x = (g_Config.m_ClZzTargetHudPosX / 100.0f) * (ScreenW - Width);
    const float y = (g_Config.m_ClZzTargetHudPosY / 100.0f) * (ScreenH - Height);
    const float Alpha = m_TargetFade * Strength;

    const SZZThemePalette &Palette = GetZZThemePalette(g_Config.m_ClZzTheme, color_cast<ColorRGBA>(ColorHSLA(g_Config.m_UiColor, true)));

    // Фон и обводка
    Graphics()->DrawRect(x - 1.0f, y - 1.0f, Width + 2.0f, Height + 2.0f, Palette.m_Accent.WithAlpha(0.6f * Alpha), IGraphics::CORNER_ALL, 6.0f);
    Graphics()->DrawRect(x, y, Width, Height, Palette.m_Background.WithAlpha((g_Config.m_ClZzTargetHudAlpha / 100.0f) * Alpha), IGraphics::CORNER_ALL, 5.0f);

    const CGameClient::CClientData &Data = GameClient()->m_aClients[m_TargetId];
    if(!Data.m_Active)
        return;
    float ContentX = x + 4.0f * Scale;
    float ContentY = y + 4.0f * Scale;
    float ContentW = Width - 8.0f * Scale;

    if(g_Config.m_ClZzTargetHudShowSkin)
    {
        float TeeSize = Height - 12.0f * Scale;
        CTeeRenderInfo Info = Data.m_RenderInfo;
        Info.m_Size = TeeSize;
        const CAnimState *pIdleState = CAnimState::GetIdle();
        vec2 OffsetToMid;
        CRenderTools::GetRenderTeeOffsetToRenderedTee(pIdleState, &Info, OffsetToMid);
        const vec2 TeeRenderPos = vec2(ContentX + TeeSize / 2.0f, y + Height / 2.0f + OffsetToMid.y);
        RenderTools()->RenderTee(pIdleState, &Info, EMOTE_NORMAL, vec2(1.0f, 0.0f), TeeRenderPos, Alpha);
        
        ContentX += TeeSize + 6.0f * Scale;
        ContentW -= TeeSize + 6.0f * Scale;
    }

    float TextY = ContentY;
    float FontSize = 9.0f * Scale;
    
    TextRender()->TextColor(Palette.m_Text.WithAlpha(Alpha));
    TextRender()->Text(ContentX, TextY, FontSize, Data.m_aName, -1.0f);
    TextY += 10.0f * Scale;

    if(g_Config.m_ClZzTargetHudShowClan)
    {
        TextRender()->TextColor(Palette.m_TextMuted.WithAlpha(Alpha));
        TextRender()->Text(ContentX, TextY, 7.0f * Scale, Data.m_aClan, -1.0f);
        TextY += 10.0f * Scale;
    }

    char aBuf[128];
    aBuf[0] = '\0';
    char aPart[64];

    if(g_Config.m_ClZzTargetHudShowPing && GameClient()->m_Snap.m_apPlayerInfos[m_TargetId])
    {
        str_format(aPart, sizeof(aPart), "%d ms", GameClient()->m_Snap.m_apPlayerInfos[m_TargetId]->m_Latency);
        str_append(aBuf, aPart, sizeof(aBuf));
    }
    if(g_Config.m_ClZzTargetHudShowDistance)
    {
        const int Local = GameClient()->m_Snap.m_LocalClientId;
        if(Local >= 0 && Local < MAX_CLIENTS)
        {
            const float Dist = distance(GameClient()->m_aClients[Local].m_RenderPos, Data.m_RenderPos) / 32.0f;
            if(aBuf[0] != '\0') str_append(aBuf, "   ", sizeof(aBuf));
            str_format(aPart, sizeof(aPart), "%.0f tiles", Dist);
            str_append(aBuf, aPart, sizeof(aBuf));
        }
    }

    if(aBuf[0] != '\0')
    {
        TextRender()->TextColor(Palette.m_AccentAlt.WithAlpha(Alpha));
        TextRender()->Text(ContentX, TextY, 7.0f * Scale, aBuf, -1.0f);
    }

    TextRender()->TextColor(1.0f, 1.0f, 1.0f, 1.0f);
}

void CZZVisualEffects::TriggerSlashCut(vec2 WorldPos, float Angle, float Facing)
{
    SSlashCut &Cut = m_aSlashCuts[m_NextSlashCut];
    Cut.m_Pos = WorldPos;
    Cut.m_Angle = Angle;
    Cut.m_Facing = Facing;
    Cut.m_Age = 0.0f;
    m_NextSlashCut = (m_NextSlashCut + 1) % SLASH_CUT_COUNT;
}

void CZZVisualEffects::RenderSlashCuts(float ScreenW, float ScreenH, float Strength)
{
    bool Any = false;
    for(const SSlashCut &Cut : m_aSlashCuts) if(Cut.m_Age >= 0.0f) { Any = true; break; }
    if(!Any) return;

    const float DeltaTime = std::clamp(Client()->RenderFrameTime(), 0.0f, 0.05f);
    constexpr float Duration = 0.46f;
    constexpr float RevealTime = 0.14f;
    constexpr int ArcSegments = 32;        // Больше сегментов для гладкости
    constexpr float Radius = 90.0f;        // Массивная коса
    constexpr float Sweep = 2.8f;          // Широкий взмах (~160°)
    constexpr float BladeWidth = 50.0f;    // Толстое лезвие

    const float Zoom = GameClient()->m_Camera.m_Zoom;
    const vec2 CamPos = GameClient()->m_Camera.m_Center;
    const float Aspect = Graphics()->ScreenAspect();
    float aWorldRect[4];
    aWorldRect[0] = CamPos.x - Aspect * 500.0f / Zoom;

    aWorldRect[1] = CamPos.y - 500.0f / Zoom;
    aWorldRect[2] = CamPos.x + Aspect * 500.0f / Zoom;
    aWorldRect[3] = CamPos.y + 500.0f / Zoom;
    auto W2S = [&](vec2 P) -> vec2 {
        const float u = (P.x - aWorldRect[0]) / (aWorldRect[2] - aWorldRect[0]);
        const float v = (P.y - aWorldRect[1]) / (aWorldRect[3] - aWorldRect[1]);
        return vec2(u * ScreenW, v * ScreenH);
    };

    // Цвета: Кровавый красный
    const ColorRGBA OuterGlow(0.90f, 0.05f, 0.05f, 1.0f);
    const ColorRGBA BladeDark(0.20f, 0.01f, 0.01f, 1.0f);
    const ColorRGBA BladeCore(0.95f, 0.10f, 0.08f, 1.0f);
    const ColorRGBA RimHot(1.00f, 0.55f, 0.20f, 1.0f);   // горячий оранжево-красный блик
    const ColorRGBA RimBright(1.00f, 0.85f, 0.55f, 1.0f); // самый яркий край

    // СБРОС ТЕКСТУРЫ — чтобы не было точек
    Graphics()->TextureClear();

    for(SSlashCut &Cut : m_aSlashCuts)
    {
        if(Cut.m_Age < 0.0f) continue;
        Cut.m_Age += DeltaTime;
        const float Progress = Cut.m_Age / Duration;
        if(Progress >= 1.0f) { Cut.m_Age = -1.0f; continue; }

        const float RevealT = std::clamp(Cut.m_Age / RevealTime, 0.0f, 1.0f);
        const float RevealEase = 1.0f - std::pow(1.0f - RevealT, 2.6f);
        const float FadeOut = std::clamp((Duration - Cut.m_Age) / (Duration - RevealTime * 0.6f), 0.0f, 1.0f);
        const float Alpha = Strength * FadeOut;
        if(Alpha <= 0.01f) continue;

        const float SweepDir = (Cut.m_Facing >= 0.0f) ? 1.0f : -1.0f;
        const float StartAngle = Cut.m_Angle - Sweep * 0.5f * SweepDir;
        const float VisibleSweep = Sweep * RevealEase * SweepDir;
        const int VisibleSegs = std::max(1, (int)std::round(ArcSegments * RevealEase));

        vec2 aOuter[ArcSegments + 1];
        vec2 aInner[ArcSegments + 1];
        for(int i = 0; i <= ArcSegments; ++i)
        {
            const float t = (float)i / ArcSegments;
            const float A = StartAngle + VisibleSweep * t;
            const float ShapeCurve = sinf(std::clamp(t * 1.15f, 0.0f, 1.0f) * pi * 0.82f);
            const float Width = BladeWidth * ShapeCurve * (0.55f + 0.45f * FadeOut);
            const vec2 Dir(cosf(A), sinf(A));
            const vec2 Base = Cut.m_Pos + Dir * (Radius + t * 14.0f);
            const vec2 Normal(-Dir.y, Dir.x);
            aOuter[i] = Base + Normal * Width * 0.62f;
            aInner[i] = Base - Normal * Width * 0.38f;
        }

        // 1) Внешнее сияние
        IGraphics::CFreeformItem aGlow[ArcSegments];
        for(int i = 0; i < VisibleSegs && i < ArcSegments; ++i)
        {
            const vec2 Mid0 = (aOuter[i] + aInner[i]) * 0.5f;
            const vec2 Mid1 = (aOuter[i + 1] + aInner[i + 1]) * 0.5f;
            const vec2 N0 = normalize(aOuter[i] - aInner[i] + vec2(0.0001f, 0.0f));
            const vec2 N1 = normalize(aOuter[i + 1] - aInner[i + 1] + vec2(0.0001f, 0.0f));
            aGlow[i] = IGraphics::CFreeformItem(
                W2S(Mid0 + N0 * BladeWidth * 1.5f), W2S(Mid1 + N1 * BladeWidth * 1.5f),
                W2S(Mid0 - N0 * BladeWidth * 1.5f), W2S(Mid1 - N1 * BladeWidth * 1.5f));
        }
        Graphics()->BlendAdditive();
        Graphics()->QuadsBegin();
        Graphics()->SetColor(OuterGlow.WithAlpha(0.25f * Alpha));
        Graphics()->QuadsDrawFreeform(aGlow, std::min(VisibleSegs, ArcSegments));
        Graphics()->QuadsEnd();
        Graphics()->BlendNormal();

        // 2) Тёмное тело клинка
        IGraphics::CFreeformItem aBody[ArcSegments];
        for(int i = 0; i < VisibleSegs && i < ArcSegments; ++i)
            aBody[i] = IGraphics::CFreeformItem(W2S(aOuter[i]), W2S(aOuter[i + 1]), W2S(aInner[i]), W2S(aInner[i + 1]));
        Graphics()->QuadsBegin();
        Graphics()->SetColor(BladeDark.WithAlpha(0.85f * Alpha));
        Graphics()->QuadsDrawFreeform(aBody, std::min(VisibleSegs, ArcSegments));
        Graphics()->QuadsEnd();

        // 3) Яркое ядро
        vec2 aCoreOuter[ArcSegments + 1];
        vec2 aCoreInner[ArcSegments + 1];
        for(int i = 0; i <= ArcSegments; ++i)
        {
            const vec2 Mid = (aOuter[i] + aInner[i]) * 0.5f;
            const vec2 Dir = normalize(aOuter[i] - aInner[i] + vec2(0.0001f, 0.0f));
            const float CoreW = length(aOuter[i] - aInner[i]) * 0.4f;
            aCoreOuter[i] = Mid + Dir * CoreW;
            aCoreInner[i] = Mid - Dir * CoreW;
        }
        IGraphics::CFreeformItem aCore[ArcSegments];
        for(int i = 0; i < VisibleSegs && i < ArcSegments; ++i)
            aCore[i] = IGraphics::CFreeformItem(W2S(aCoreOuter[i]), W2S(aCoreOuter[i + 1]), W2S(aCoreInner[i]), W2S(aCoreInner[i + 1]));
        Graphics()->BlendAdditive();
        Graphics()->QuadsBegin();
        Graphics()->SetColor(BladeCore.WithAlpha(0.8f * Alpha));
        Graphics()->QuadsDrawFreeform(aCore, std::min(VisibleSegs, ArcSegments));
        Graphics()->QuadsEnd();
        Graphics()->BlendNormal();

        // 4) Горячая кромка
        IGraphics::CLineItem aRimOuter[ArcSegments];
        int NumRim = 0;
        for(int i = 0; i < VisibleSegs && i < ArcSegments; ++i)
        {
            aRimOuter[NumRim] = IGraphics::CLineItem(W2S(aOuter[i]), W2S(aOuter[i + 1]));
            ++NumRim;
        }
        Graphics()->LinesBegin();
        Graphics()->SetColor(RimHot.WithAlpha(0.9f * Alpha));
        Graphics()->LinesDraw(aRimOuter, NumRim);
        Graphics()->LinesEnd();

        // 5) Motion trail
        IGraphics::CFreeformItem aTrail[ArcSegments];
        for(int i = 0; i < VisibleSegs && i < ArcSegments; ++i)
        {
            const float t0 = (float)i / ArcSegments;
            const float A0 = StartAngle + VisibleSweep * t0 - 0.18f * SweepDir;
            const float A1 = StartAngle + VisibleSweep * ((float)(i + 1) / ArcSegments) - 0.18f * SweepDir;
            const vec2 T0 = Cut.m_Pos + vec2(cosf(A0), sinf(A0)) * Radius;
            const vec2 T1 = Cut.m_Pos + vec2(cosf(A1), sinf(A1)) * Radius;
            aTrail[i] = IGraphics::CFreeformItem(W2S(aInner[i]), W2S(aInner[i + 1]), W2S(T0), W2S(T1));
        }
        Graphics()->BlendAdditive();
        Graphics()->QuadsBegin();
        Graphics()->SetColor(OuterGlow.WithAlpha(0.15f * Alpha));
        Graphics()->QuadsDrawFreeform(aTrail, std::min(VisibleSegs, ArcSegments));
        Graphics()->QuadsEnd();
        Graphics()->BlendNormal();

        // 6) Искры и вспышка
        if(RevealT < 1.0f)
        {
            const int Tip = std::clamp(VisibleSegs, 0, ArcSegments);
            const vec2 TipScreen = W2S(aOuter[Tip]);
            const float FlashScale = 1.0f - RevealT;

            Graphics()->BlendAdditive();
            Graphics()->QuadsBegin();
            Graphics()->SetColor(RimBright.WithAlpha(0.95f * Alpha * FlashScale));
            IGraphics::CQuadItem Flash(TipScreen.x - 15.0f, TipScreen.y - 15.0f, 30.0f, 30.0f);
            Graphics()->QuadsDraw(&Flash, 1);
            Graphics()->QuadsEnd();

            constexpr int SparkCount = 12;
            IGraphics::CQuadItem aSparks[SparkCount];
            for(int s = 0; s < SparkCount; ++s)
            {
                const float Seed = Hash01((uint32_t)s * 613U + (uint32_t)(Cut.m_Age * 7000.0f));
                const float A = Seed * 2.0f * pi;
                const vec2 SparkPos = aOuter[Tip] + vec2(cosf(A), sinf(A)) * (5.0f + Seed * 30.0f);
                const float Size = 2.0f + Seed * 5.0f;
                const vec2 S = W2S(SparkPos);
                aSparks[s] = IGraphics::CQuadItem(S.x - Size * 0.5f, S.y - Size * 0.5f, Size, Size);
            }
            Graphics()->QuadsBegin();
            Graphics()->SetColor(RimHot.WithAlpha(0.9f * Alpha));
            Graphics()->QuadsDrawTL(aSparks, SparkCount);
            Graphics()->QuadsEnd();
            Graphics()->BlendNormal();
        }
    }
}

void CZZVisualEffects::UpdateTidePopperCombo()
{
    if(!g_Config.m_ClZzVisualEffects) return;
    if(Client()->State() != IClient::STATE_ONLINE) return;

    const int LocalId = GameClient()->m_Snap.m_LocalClientId;
    if(LocalId < 0 || LocalId >= MAX_CLIENTS || !GameClient()->m_Snap.m_pLocalCharacter)
        return;

    const CNetObj_Character *pChar = GameClient()->m_Snap.m_pLocalCharacter;

    // ВАЖНО: берём угол прямо из сетевого объекта персонажа — это ТО ЖЕ САМОЕ,
    // что используется для отрисовки оружия/тела. Никаких проблем с "не видит сторону".
    const float AimAngle = pChar->m_Angle / 256.0f; // DDNet хранит угол *256 в фиксированной точке
    const vec2 AimDir(cosf(AimAngle), sinf(AimAngle));

    // Мёртвая зона по X, чтобы при почти вертикальном прицеле сторона не дёргалась
    if(std::abs(AimDir.x) > 0.06f)
        m_TideFacing = (AimDir.x < 0.0f) ? -1.0f : 1.0f;

    if(!g_Config.m_ClZzTidePopper && !g_Config.m_ClZzHammerSlash)
        return;

    if(m_LastHammerHitLocalTime >= 0.0f && LocalTime() - m_LastHammerHitLocalTime > 1.1f)
        m_HammerHitCount = 0;

    if(pChar->m_Weapon != WEAPON_HAMMER)
    {
        m_HammerHitCount = 0;
        m_LastHammerAttackTick = pChar->m_AttackTick;
        return;
    }

    if(pChar->m_AttackTick == m_LastHammerAttackTick)
        return;

    const bool FirstRead = m_LastHammerAttackTick == -1;
    m_LastHammerAttackTick = pChar->m_AttackTick;
    if(FirstRead)
        return;

    const vec2 Pos = GameClient()->m_aClients[LocalId].m_RegularPredicted.m_Pos;

    // Порез — на КАЖДЫЙ удар, угол = реальный угол прицела персонажа
    if(g_Config.m_ClZzHammerSlash)
        TriggerSlashCut(Pos, AimAngle, m_TideFacing);

    ++m_HammerHitCount;
    m_LastHammerHitLocalTime = LocalTime();

    if(g_Config.m_ClZzTidePopper && m_HammerHitCount >= 3)
    {
        m_HammerHitCount = 0;
        TriggerTideWave(Pos, vec2(m_TideFacing, 0.0f));
    }
}

void CZZVisualEffects::TriggerTideWave(vec2 WorldPos, vec2 Dir)
{
    STideWave &Wave = m_aTideWaves[m_NextTideWave];
    Wave.m_Pos = WorldPos;
    Wave.m_Dir = Dir;
    Wave.m_Age = 0.0f;
    m_NextTideWave = (m_NextTideWave + 1) % TIDE_WAVE_COUNT;
}

void CZZVisualEffects::OnReset()
{
    for(auto &Row : m_aActiveRows) Row = {};
    m_NextSpamTime = 0;
    m_PaletteInitialized = false;
    m_CursorTrailInitialized = false;
    m_NextClickBurst = 0;
    for(SClickBurst &Burst : m_aClickBursts)
        Burst.m_Age = -1.0f;
    m_FreezeAmount = 0.0f;
    m_FreezeImpact = 0.0f;
    m_FreezePulseElapsed = 0.0f;
    m_WasFrozen = false;
    m_SmoothedFps = 60.0f;
    m_SmoothedPing = 0.0f;
    m_HudAmount = 0.0f;
    m_LastVisualPreset = -1;
    m_FeatureWatchInitialized = false;
    m_NextFeatureToast = 0;
    m_HammerHitCount = 0;
    m_LastHammerAttackTick = -1;
    m_LastHammerHitLocalTime = -1.0f;
    m_TideFacing = 1.0f;
    m_NextTideWave = 0;
    for(STideWave &Wave : m_aTideWaves) Wave.m_Age = -1.0f;
    m_NextSlashCut = 0;
    for(SSlashCut &Cut : m_aSlashCuts) Cut.m_Age = -1.0f;
    m_HammerHitCount = 0;
    m_LastHammerAttackTick = -1;
    m_LastHammerHitLocalTime = -1.0f;
    m_TargetId = -1;
    m_TargetFade = 0.0f;
    for(SFeatureToast &Toast : m_aFeatureToasts)
        Toast.m_Age = -1.0f;
        
    m_LastHitRenderTime = 0;
    m_aHitBursts = {};
    for(int i = 0; i < MAX_CLIENTS; i++)
    {
        m_aHits[i] = SHit();
        m_aTinted[i] = false;
        m_aSavedCustom[i] = false;
        m_aWasFrozen[i] = false;
    }
}

bool CZZVisualEffects::OnInput(const IInput::CEvent &Event)
{
    if(Event.m_Key != KEY_MOUSE_1 || (Event.m_Flags & IInput::FLAG_PRESS) == 0 || !g_Config.m_ClZzVisualEffects || !g_Config.m_ClZzClickBursts)
        return false;
    const bool MenuActive = GameClient()->m_Menus.IsActive();
    if(!MenuActive && g_Config.m_ClZzClickGui == 0)
        return false;

    const float ScreenW = (float)Graphics()->ScreenWidth();
    const float ScreenH = (float)Graphics()->ScreenHeight();
    if(ScreenW <= 1.0f || ScreenH <= 1.0f)
        return false;
    vec2 Pos;
    if(MenuActive)
    {
        const CUIRect *pUiScreen = Ui()->Screen();
        if(pUiScreen->w <= 1.0f || pUiScreen->h <= 1.0f)
            return false;
        Pos = (Ui()->MousePos() - vec2(pUiScreen->x, pUiScreen->y)) / vec2(pUiScreen->w, pUiScreen->h) * vec2(ScreenW, ScreenH);
    }
    else
    {
        const vec2 WindowSize((float)Graphics()->WindowWidth(), (float)Graphics()->WindowHeight());
        if(WindowSize.x <= 1.0f || WindowSize.y <= 1.0f)
            return false;
        Pos = Input()->NativeMousePos() / WindowSize * vec2(ScreenW, ScreenH);
    }

    SClickBurst &Burst = m_aClickBursts[m_NextClickBurst];
    Burst.m_Pos = Pos;
    Burst.m_Age = 0.0f;
    Burst.m_Rotation = Hash01((uint32_t)m_NextClickBurst * 101U + (uint32_t)(LocalTime() * 1000.0f)) * 2.0f * pi;
    m_NextClickBurst = (m_NextClickBurst + 1) % CLICK_BURST_COUNT;
    return false;
}

void CZZVisualEffects::RenderMenuParticles(float ScreenW, float ScreenH, float Time, float Strength)
{
    if(!g_Config.m_ClZzMenuParticles || g_Config.m_ClZzMenuParticleAmount <= 0)
        return;

    IGraphics::CQuadItem aAccentParticles[40];
    IGraphics::CQuadItem aAltParticles[40];
    IGraphics::CLineItem aTrails[24];
    int NumAccent = 0;
    int NumAlt = 0;
    int NumTrails = 0;
    const int ParticleCount = 12 + g_Config.m_ClZzMenuParticleAmount * 68 / 100;
    for(int i = 0; i < ParticleCount; ++i)
    {
        const float SeedX = Hash01((uint32_t)i * 37U + 5U);
        const float SeedY = Hash01((uint32_t)i * 61U + 17U);
        const float SeedSpeed = Hash01((uint32_t)i * 89U + 23U);
        const float Speed = 8.0f + SeedSpeed * 22.0f;
        const float Direction = (i % 3) == 0 ? -1.0f : 1.0f;
        const float TravelH = ScreenH + 40.0f;
        float Y = fmodf(SeedY * TravelH + Time * Speed, TravelH);
        if(Direction < 0.0f)
            Y = TravelH - Y;
        Y -= 20.0f;
        const float Wave = sinf(Time * (0.30f + SeedSpeed * 0.55f) + SeedY * 14.0f) * (9.0f + SeedSpeed * 22.0f);
        const float X = SeedX * ScreenW + Wave;
        const float Size = 1.2f + Hash01((uint32_t)i * 113U + 31U) * 3.2f;
        const IGraphics::CQuadItem Particle(X, Y, Size, Size);
        if((i & 1) == 0 && NumAccent < (int)std::size(aAccentParticles))
            aAccentParticles[NumAccent++] = Particle;
        else if(NumAlt < (int)std::size(aAltParticles))
            aAltParticles[NumAlt++] = Particle;
        if(i % 4 == 0 && NumTrails < (int)std::size(aTrails))
            aTrails[NumTrails++] = IGraphics::CLineItem(X + Size * 0.5f, Y, X + Size * 0.5f - Wave * 0.035f, Y - Direction * (5.0f + SeedSpeed * 8.0f));
    }

    Graphics()->QuadsBegin();
    Graphics()->SetColor(m_Accent.WithAlpha(0.18f * Strength));
    Graphics()->QuadsDrawTL(aAccentParticles, NumAccent);
    Graphics()->SetColor(m_AccentAlt.WithAlpha(0.14f * Strength));
    Graphics()->QuadsDrawTL(aAltParticles, NumAlt);
    Graphics()->QuadsEnd();
    if(NumTrails > 0)
    {
        Graphics()->LinesBegin();
        Graphics()->SetColor(m_AccentAlt.WithAlpha(0.12f * Strength));
        Graphics()->LinesDraw(aTrails, NumTrails);
        Graphics()->LinesEnd();
    }
}

void CZZVisualEffects::RenderCursorTrail(float ScreenW, float ScreenH, float Time, float Strength)
{
    if(!g_Config.m_ClZzCursorTrail)
    {
        m_CursorTrailInitialized = false;
        return;
    }

    vec2 MousePos;
    if(GameClient()->m_Menus.IsActive())
    {
        const CUIRect *pUiScreen = Ui()->Screen();
        if(pUiScreen->w <= 1.0f || pUiScreen->h <= 1.0f)
            return;
        MousePos = (Ui()->MousePos() - vec2(pUiScreen->x, pUiScreen->y)) / vec2(pUiScreen->w, pUiScreen->h) * vec2(ScreenW, ScreenH);
    }
    else
    {
        const vec2 WindowSize((float)Graphics()->WindowWidth(), (float)Graphics()->WindowHeight());
        if(WindowSize.x <= 1.0f || WindowSize.y <= 1.0f)
            return;
        MousePos = Input()->NativeMousePos() / WindowSize * vec2(ScreenW, ScreenH);
    }
    const int TrailPoints = 10 + g_Config.m_ClZzCursorTrailLength * (CURSOR_TRAIL_POINTS - 10) / 100;
    if(!m_CursorTrailInitialized || distance(MousePos, m_aCursorTrail[0]) > std::max(ScreenW, ScreenH) * 0.45f)
    {
        std::fill(std::begin(m_aCursorTrail), std::end(m_aCursorTrail), MousePos);
        m_CursorTrailInitialized = true;
        return;
    }

    m_aCursorTrail[0] = MousePos;
    const float DeltaTime = std::clamp(Client()->RenderFrameTime(), 0.0f, 0.05f);
    for(int i = 1; i < CURSOR_TRAIL_POINTS; ++i)
    {
        const float Response = 46.0f - std::min(i, 40) * 0.45f;
        m_aCursorTrail[i] += (m_aCursorTrail[i - 1] - m_aCursorTrail[i]) * SmoothFactor(DeltaTime, Response);
    }

    float TotalLength = 0.0f;
    for(int i = 1; i < TrailPoints; ++i)
        TotalLength += distance(m_aCursorTrail[i - 1], m_aCursorTrail[i]);
    const float Energy = std::clamp(TotalLength / 42.0f, 0.0f, 1.0f);
    if(Energy <= 0.01f)
        return;

    vec2 aNormals[CURSOR_TRAIL_POINTS];
    float aFades[CURSOR_TRAIL_POINTS];
    for(int Index = 0; Index < TrailPoints; ++Index)
    {
        const int Prev = std::max(0, Index - 1);
        const int Next = std::min(TrailPoints - 1, Index + 1);
        const vec2 Tangent = m_aCursorTrail[Prev] - m_aCursorTrail[Next];
        const float TangentLength = length(Tangent);
        if(TangentLength <= 0.001f)
            aNormals[Index] = vec2(0.0f, 1.0f);
        else
        {
            const vec2 Direction = Tangent / TangentLength;
            aNormals[Index] = vec2(-Direction.y, Direction.x);
        }
        aFades[Index] = std::pow(1.0f - (float)Index / (TrailPoints - 1), 1.15f);
    }

    IGraphics::CFreeformItem aGlow[CURSOR_TRAIL_POINTS];
    IGraphics::CFreeformItem aCore[CURSOR_TRAIL_POINTS];
    int NumSegments = 0;
    const float BaseHalfWidth = 0.75f + g_Config.m_ClZzCursorTrailSize * 0.0525f;
    for(int i = 0; i < TrailPoints - 1; ++i)
    {
        const vec2 Point = m_aCursorTrail[i];
        const vec2 NextPoint = m_aCursorTrail[i + 1];
        if(distance(Point, NextPoint) <= 0.04f)
            continue;
        const float Fade = aFades[i];
        const float NextFade = aFades[i + 1];
        const vec2 Normal = aNormals[i];
        const vec2 NextNormal = aNormals[i + 1];
        const float Width = BaseHalfWidth * Fade;
        const float NextWidth = BaseHalfWidth * NextFade;
        aGlow[NumSegments] = IGraphics::CFreeformItem(
            NextPoint + NextNormal * NextWidth * 2.25f, NextPoint - NextNormal * NextWidth * 2.25f,
            Point + Normal * Width * 2.25f, Point - Normal * Width * 2.25f);
        aCore[NumSegments] = IGraphics::CFreeformItem(
            NextPoint + NextNormal * NextWidth, NextPoint - NextNormal * NextWidth,
            Point + Normal * Width, Point - Normal * Width);
        ++NumSegments;
    }
    if(NumSegments == 0)
        return;

    IGraphics::CQuadItem aAccentSparks[12];
    IGraphics::CQuadItem aAltSparks[12];
    int NumAccentSparks = 0;
    int NumAltSparks = 0;
    const int SparkCount = g_Config.m_ClZzCursorTrailParticles * 24 / 100;
    for(int i = 0; i < SparkCount; ++i)
    {
        const int Index = std::clamp(2 + i * (TrailPoints - 4) / std::max(1, SparkCount), 2, TrailPoints - 2);
        const float LocalMovement = distance(m_aCursorTrail[Index - 1], m_aCursorTrail[Index + 1]);
        if(LocalMovement <= 0.18f)
            continue;
        const float Fade = 1.0f - (float)Index / (TrailPoints - 1);
        const float Seed = Hash01((uint32_t)i * 71U + 19U);
        const float Jitter = sinf(Time * (4.0f + Seed * 3.0f) + Seed * 18.0f) * BaseHalfWidth * (0.35f + Seed * 0.85f);
        const vec2 SparkPos = m_aCursorTrail[Index] + aNormals[Index] * Jitter;
        const float Size = (0.75f + Seed * 1.7f) * (0.45f + Fade) * (0.75f + g_Config.m_ClZzCursorTrailSize / 180.0f);
        const IGraphics::CQuadItem Spark(SparkPos.x - Size * 0.5f, SparkPos.y - Size * 0.5f, Size, Size);
        if((i & 1) == 0 && NumAccentSparks < (int)std::size(aAccentSparks))
            aAccentSparks[NumAccentSparks++] = Spark;
        else if(NumAltSparks < (int)std::size(aAltSparks))
            aAltSparks[NumAltSparks++] = Spark;
    }

    Graphics()->QuadsBegin();
    Graphics()->SetColor(m_Accent.WithAlpha(0.10f * Strength * Energy));
    Graphics()->QuadsDrawFreeform(aGlow, NumSegments);
    Graphics()->SetColor(ZZThemeLerp(m_Accent, m_AccentAlt, 0.42f).WithAlpha(0.40f * Strength * Energy));
    Graphics()->QuadsDrawFreeform(aCore, NumSegments);
    Graphics()->SetColor(m_Accent.WithAlpha(0.52f * Strength * Energy));
    Graphics()->QuadsDrawTL(aAccentSparks, NumAccentSparks);
    Graphics()->SetColor(m_AccentAlt.WithAlpha(0.42f * Strength * Energy));
    Graphics()->QuadsDrawTL(aAltSparks, NumAltSparks);
    Graphics()->QuadsEnd();
}

void CZZVisualEffects::RenderClickBursts(float ScreenW, float ScreenH, float Strength)
{
    if(!g_Config.m_ClZzClickBursts)
    {
        for(SClickBurst &Burst : m_aClickBursts)
            Burst.m_Age = -1.0f;
        return;
    }
    const float DeltaTime = std::clamp(Client()->RenderFrameTime(), 0.0f, 0.05f);
    const float BurstStrength = Strength * std::clamp(g_Config.m_ClZzClickBurstStrength / 100.0f, 0.1f, 1.0f);
    const float SpeedScale = std::clamp(g_Config.m_ClZzAnimationSpeed / 100.0f, 0.25f, 2.0f);
    const float SizeScale = 0.90f + g_Config.m_ClZzClickBurstStrength * 0.0025f;
    constexpr float Duration = 0.68f;

    Graphics()->LinesBegin();
    for(int BurstIndex = 0; BurstIndex < CLICK_BURST_COUNT; ++BurstIndex)
    {
        SClickBurst &Burst = m_aClickBursts[BurstIndex];
        if(Burst.m_Age < 0.0f)
            continue;
        Burst.m_Age += DeltaTime * SpeedScale;
        const float Progress = Burst.m_Age / Duration;
        if(Progress >= 1.0f)
        {
            Burst.m_Age = -1.0f;
            continue;
        }
        const float Remaining = 1.0f - Progress;
        const float Ease = 1.0f - Remaining * Remaining * Remaining;
        const float Alpha = Remaining * Remaining * BurstStrength;
        const float Radius = (5.0f + Ease * 37.0f) * SizeScale;
        IGraphics::CLineItem aOuterRing[16];
        for(int i = 0; i < (int)std::size(aOuterRing); ++i)
        {
            const float Step = 2.0f * pi / std::size(aOuterRing);
            const float A0 = Burst.m_Rotation + i * Step + Progress * 0.22f;
            const float A1 = A0 + Step * (0.48f + Progress * 0.30f);
            const vec2 P0 = Burst.m_Pos + direction(A0) * Radius;
            const vec2 P1 = Burst.m_Pos + direction(A1) * Radius;
            aOuterRing[i] = IGraphics::CLineItem(P0.x, P0.y, P1.x, P1.y);
        }
        Graphics()->SetColor((BurstIndex & 1 ? m_AccentAlt : m_Accent).WithAlpha(0.82f * Alpha));
        Graphics()->LinesDraw(aOuterRing, std::size(aOuterRing));

        const float InnerProgress = std::clamp((Progress - 0.07f) / 0.93f, 0.0f, 1.0f);
        const float InnerRemaining = 1.0f - InnerProgress;
        const float InnerEase = 1.0f - InnerRemaining * InnerRemaining * InnerRemaining;
        const float InnerRadius = (3.0f + InnerEase * 26.0f) * SizeScale;
        IGraphics::CLineItem aInnerRing[12];
        for(int i = 0; i < (int)std::size(aInnerRing); ++i)
        {
            const float Step = 2.0f * pi / std::size(aInnerRing);
            const float A0 = -Burst.m_Rotation + i * Step - InnerProgress * 0.38f;
            const float A1 = A0 + Step * 0.62f;
            aInnerRing[i] = IGraphics::CLineItem(Burst.m_Pos + direction(A0) * InnerRadius, Burst.m_Pos + direction(A1) * InnerRadius);
        }
        Graphics()->SetColor((BurstIndex & 1 ? m_Accent : m_AccentAlt).WithAlpha(0.52f * Alpha * InnerProgress));
        Graphics()->LinesDraw(aInnerRing, std::size(aInnerRing));

        IGraphics::CLineItem aRays[10];
        const float RayLife = sinf(Progress * pi);
        for(int i = 0; i < (int)std::size(aRays); ++i)
        {
            const float A = Burst.m_Rotation + i * 2.0f * pi / std::size(aRays) + Progress * 0.35f;
            const vec2 Dir = direction(A);
            const vec2 P0 = Burst.m_Pos + Dir * (Radius * (0.45f + Progress * 0.18f));
            const vec2 P1 = Burst.m_Pos + Dir * (Radius + (7.0f + RayLife * 8.0f) * SizeScale);
            aRays[i] = IGraphics::CLineItem(P0.x, P0.y, P1.x, P1.y);
        }
        Graphics()->SetColor((BurstIndex & 1 ? m_Accent : m_AccentAlt).WithAlpha(0.56f * Alpha * RayLife));
        Graphics()->LinesDraw(aRays, std::size(aRays));
    }
    Graphics()->LinesEnd();

    Graphics()->QuadsBegin();
    for(int BurstIndex = 0; BurstIndex < CLICK_BURST_COUNT; ++BurstIndex)
    {
        const SClickBurst &Burst = m_aClickBursts[BurstIndex];
        if(Burst.m_Age < 0.0f)
            continue;
        const float Progress = std::clamp(Burst.m_Age / Duration, 0.0f, 1.0f);
        const float Remaining = 1.0f - Progress;
        const float Alpha = Remaining * Remaining * BurstStrength;
        const float Ease = 1.0f - Remaining * Remaining * Remaining;
        const float Flash = std::clamp(1.0f - Progress * 3.8f, 0.0f, 1.0f);
        Graphics()->SetColor(ZZThemeLerp(m_Accent, m_AccentAlt, 0.5f).WithAlpha(0.16f * Flash * BurstStrength));
        Graphics()->DrawCircle(Burst.m_Pos.x, Burst.m_Pos.y, (7.0f + Ease * 12.0f) * SizeScale, 16);
        Graphics()->SetColor((BurstIndex & 1 ? m_AccentAlt : m_Accent).WithAlpha(0.30f * Flash * BurstStrength));
        Graphics()->DrawCircle(Burst.m_Pos.x, Burst.m_Pos.y, (3.0f + Flash * 4.5f) * SizeScale, 12);

        IGraphics::CQuadItem aSparks[12];
        for(int i = 0; i < (int)std::size(aSparks); ++i)
        {
            const float Seed = Hash01((uint32_t)BurstIndex * 79U + (uint32_t)i * 31U + 7U);
            const float A = Burst.m_Rotation + i * 2.0f * pi / std::size(aSparks) + Seed * 0.34f;
            const float Dist = (8.0f + Ease * (30.0f + Seed * 20.0f)) * SizeScale;
            const vec2 Pos = Burst.m_Pos + direction(A) * Dist;
            const float Size = (1.3f + Seed * 2.5f) * (0.48f + Remaining * 0.52f) * SizeScale;
            aSparks[i] = IGraphics::CQuadItem(Pos.x - Size * 0.5f, Pos.y - Size * 0.5f, Size, Size);
        }
        Graphics()->SetColor((BurstIndex & 1 ? m_AccentAlt : m_Accent).WithAlpha(0.72f * Alpha));
        Graphics()->QuadsDrawTL(aSparks, std::size(aSparks));
    }
    Graphics()->QuadsEnd();
}

void CZZVisualEffects::ApplyVisualPreset()
{
    if(m_LastVisualPreset < 0)
    {
        m_LastVisualPreset = g_Config.m_ClZzVisualPreset;
        return;
    }
    if(m_LastVisualPreset == g_Config.m_ClZzVisualPreset)
        return;
    m_LastVisualPreset = g_Config.m_ClZzVisualPreset;
    switch(g_Config.m_ClZzVisualPreset)
    {
    case 0:
        g_Config.m_ClZzVisualEffectsIntensity = 38;
        g_Config.m_ClZzMenuParticleAmount = 18;
        g_Config.m_ClZzCursorTrailParticles = 18;
        g_Config.m_ClZzClickBurstStrength = 42;
        g_Config.m_ClZzVisualWorldAtmosphere = 0;
        g_Config.m_ClZzVisualOtherTrails = 0;
        g_Config.m_ClZzVisualDynamicLights = 0;
        g_Config.m_ClZzVisualPlayerPresence = 1;
        break;
    case 1:
        g_Config.m_ClZzVisualEffectsIntensity = 62;
        g_Config.m_ClZzMenuParticleAmount = 45;
        g_Config.m_ClZzCursorTrailParticles = 45;
        g_Config.m_ClZzClickBurstStrength = 62;
        g_Config.m_ClZzVisualWorldAtmosphere = 1;
        g_Config.m_ClZzVisualOtherTrails = 1;
        g_Config.m_ClZzVisualDynamicLights = 1;
        g_Config.m_ClZzVisualPlayerPresence = 1;
        break;
    case 2:
        g_Config.m_ClZzVisualEffectsIntensity = 88;
        g_Config.m_ClZzMenuParticleAmount = 78;
        g_Config.m_ClZzCursorTrailParticles = 82;
        g_Config.m_ClZzClickBurstStrength = 90;
        g_Config.m_ClZzVisualWorldAtmosphere = 1;
        g_Config.m_ClZzVisualOtherTrails = 1;
        g_Config.m_ClZzVisualDynamicLights = 1;
        g_Config.m_ClZzVisualPlayerPresence = 1;
        break;
    default:
        g_Config.m_ClZzVisualEffectsIntensity = 34;
        g_Config.m_ClZzMenuParticleAmount = 8;
        g_Config.m_ClZzCursorTrailParticles = 12;
        g_Config.m_ClZzClickBurstStrength = 35;
        g_Config.m_ClZzVisualWorldAtmosphere = 0;
        g_Config.m_ClZzVisualOtherTrails = 0;
        g_Config.m_ClZzVisualDynamicLights = 0;
        g_Config.m_ClZzVisualPlayerPresence = 0;
        break;
    }
}

void CZZVisualEffects::UpdateFeatureToasts(float DeltaTime)
{
    for(auto &Toast:m_aFeatureToasts) Toast.m_Age=-1.f;
}

void CZZVisualEffects::RenderWeaponGlint(IGraphics::CTextureHandle Texture, int QuadContainerIndex, int QuadOffset, vec2 Position, float Rotation, float Time, float Strength)
{
    if(!MioPremiumFeature(g_Config.m_ClZzWeaponGlow) || Strength <= 0.0f || !Texture.IsValid())
        return;

    const float Speed = g_Config.m_ClZzWeaponGlowSpeed / 100.0f;
    const float UserAlpha = std::clamp(g_Config.m_ClZzWeaponGlowAlpha / 100.0f, 0.0f, 1.0f);
    if(UserAlpha <= 0.001f)
        return;

    ColorRGBA GlowColor;
    if(g_Config.m_ClZzWeaponGlowRainbow)
        GlowColor = color_cast<ColorRGBA>(ColorHSLA(fmodf(Time * 0.12f * Speed, 1.0f), 1.0f, 0.55f));
    else
        GlowColor = color_cast<ColorRGBA>(ColorHSLA(g_Config.m_ClZzWeaponGlowColor));

    if(Graphics()->IsWorldEffectsShaderSupported())
    {
	    if(g_Config.m_ClMioWeaponEnchantment)
		    GlowColor.r = -std::max(.001f, GlowColor.r);
	    Graphics()->SetGlint(Time * Speed, GlowColor);
	    Graphics()->TextureSet(Texture);
	    Graphics()->QuadsSetRotation(Rotation);
	    Graphics()->SetColor(1, 1, 1, UserAlpha * Strength);
	    Graphics()->RenderQuadContainerAsSprite(QuadContainerIndex, QuadOffset, Position.x, Position.y);
	    Graphics()->SetGlint(-1, ColorRGBA(0, 0, 0, 0));
	    Graphics()->QuadsSetRotation(0);
	    Graphics()->SetColor(1, 1, 1, 1);
	    return;
    }
    Graphics()->TextureSet(Texture);
    Graphics()->QuadsSetRotation(Rotation);
    Graphics()->SetColor(GlowColor.WithAlpha(0.75f * UserAlpha * Strength));
    Graphics()->RenderQuadContainerAsSprite(QuadContainerIndex, QuadOffset, Position.x, Position.y);

    const float Pulse = 0.5f + 0.5f * sinf(Time * 3.4f * Speed);
    Graphics()->BlendAdditive();
    Graphics()->SetColor(GlowColor.WithAlpha((0.10f + Pulse * 0.22f) * UserAlpha * Strength));
    Graphics()->RenderQuadContainerAsSprite(QuadContainerIndex, QuadOffset, Position.x, Position.y);
    Graphics()->BlendNormal();

    if(g_Config.m_ClZzWeaponGlowSweep)
    {
        const float Period = std::max(0.5f, 1.6f / std::max(Speed, 0.1f));
        const float Phase = fmodf(Time, Period) / Period;
        const ColorRGBA SweepColor = ZZThemeLerp(GlowColor, ColorRGBA(1.0f, 1.0f, 1.0f, 1.0f), 0.6f);

        Graphics()->BlendAdditive();
        constexpr int BlurPasses = 5;
        for(int p = 0; p < BlurPasses; ++p)
        {
            const float Offset = (p - BlurPasses / 2) * 0.045f;
            const float LocalPhase = fmodf(Phase + Offset + 1.0f, 1.0f);
            const float Band = std::pow(std::max(0.0f, 1.0f - std::abs(LocalPhase - 0.5f) * 5.0f), 2.0f);
            if(Band <= 0.01f)
                continue;
            const float PassAlpha = Band * (1.0f - std::abs(p - BlurPasses / 2) / (float)(BlurPasses)) * 0.5f;
            Graphics()->SetColor(SweepColor.WithAlpha(PassAlpha * UserAlpha * Strength));
            Graphics()->RenderQuadContainerAsSprite(QuadContainerIndex, QuadOffset, Position.x, Position.y);
        }
        Graphics()->BlendNormal();

        const float SparkPhase = fmodf(Time * (1.2f + Speed), 1.0f);
        constexpr int SparkCount = 6;
        Graphics()->TextureClear();
        Graphics()->QuadsBegin();
        for(int i = 0; i < SparkCount; ++i)
        {
            const float Seed = Hash01((uint32_t)i * 71U + 13U);
            const float LocalT = fmodf(SparkPhase + Seed, 1.0f);
            const float SparkFade = std::sin(LocalT * pi);
            if(SparkFade <= 0.02f)
                continue;
            const float LocalX = (Seed - 0.5f) * 24.0f;
            const float LocalY = (LocalT - 0.5f) * 20.0f;
            const float c = cosf(Rotation);
            const float s = sinf(Rotation);
            const vec2 SparkPos = Position + vec2(LocalX * c - LocalY * s, LocalX * s + LocalY * c);
            const float Size = 1.2f + Seed * 1.6f;
            Graphics()->SetColor(SweepColor.WithAlpha(SparkFade * 0.7f * UserAlpha * Strength));
            IGraphics::CQuadItem Spark(SparkPos.x - Size * 0.5f, SparkPos.y - Size * 0.5f, Size, Size);
            Graphics()->QuadsDraw(&Spark, 1);
        }
        Graphics()->QuadsEnd();
    }

    Graphics()->QuadsSetRotation(0.0f);
    Graphics()->SetColor(1.0f, 1.0f, 1.0f, 1.0f);
    Graphics()->BlendNormal();
}

void CZZVisualEffects::RenderActiveFeaturesList(float ScreenW, float ScreenH, float Strength)
{
    if(!g_Config.m_ClZzShowActiveList) return;
    const char *apActive[64];
    const int Count = std::min(int(std::size(apActive)), CollectActiveFeatureNames(GameClient(), apActive, std::size(apActive)));
    for(auto &Row : m_aActiveRows) Row.m_Enabled = false;
    for(int i = 0; i < Count; ++i)
    {
        SActiveRow *pFound = nullptr;
        for(auto &Row : m_aActiveRows)
            if(Row.m_pName && str_comp(Row.m_pName, apActive[i]) == 0) { pFound = &Row; break; }
        if(!pFound)
            for(auto &Row : m_aActiveRows)
                if(!Row.m_pName) { pFound = &Row; Row.m_pName = apActive[i]; break; }
        if(pFound) pFound->m_Enabled = true;
    }
    float View[4]; Graphics()->GetScreen(&View[0],&View[1],&View[2],&View[3]);
    const float PixelScale=ScreenW/std::max(1.f,View[2]-View[0]);
    const float AnchorX=(ScreenW-22.f-View[0])*PixelScale;
    const float AnchorY=(ScreenH*.5f-View[1])*ScreenH/std::max(1.f,View[3]-View[1]);

    const float Dt = std::clamp(Client()->RenderFrameTime(), 0.f, .05f);
    const float Blend = g_Config.m_ClZzClickGuiAnimations ? SmoothFactor(Dt, 12.f) : 1.f;
    int VisibleRows = 0;
    for(const auto &Row : m_aActiveRows) if(Row.m_Enabled || Row.m_Alpha > .005f) ++VisibleRows;
    const float Scale = std::min(g_Config.m_ClMioActiveListScale / 100.f * PixelScale, std::max(.35f, (ScreenH - 112.f) / (17.f * std::max(1, VisibleRows))));
    const float Font = 14.f * Scale, RowH = 17.f * Scale, Gap = 0.f;
    std::vector<SActiveRow *> Rows;
    for(auto &Row : m_aActiveRows)
    {
        Row.m_Alpha += ((Row.m_Enabled ? 1.f : 0.f) - Row.m_Alpha) * Blend;
        if(Row.m_pName && Row.m_Alpha > .005f)
        {
            const float FontKey = Font + g_Config.m_ClMioFontChoice * 1024.f;
            if(Row.m_Font != FontKey)
            {
                Row.m_Font = FontKey;
                Row.m_Width = TextRender()->TextWidth(Font, Row.m_pName);
            }
            Rows.push_back(&Row);
        }
        else if(!Row.m_Enabled) Row = {};
    }
    if(Rows.empty()) return;
    std::stable_sort(Rows.begin(), Rows.end(), [&](const auto *A, const auto *B) {
        const float WA = A->m_Width, WB = B->m_Width;
        return WA != WB ? WA > WB : str_comp(A->m_pName, B->m_pName) < 0;
    });
    float Height = 0;
    for(const auto *pRow : Rows) Height += (RowH + Gap) * pRow->m_Alpha;
    Graphics()->MapScreen(0,0,ScreenW,ScreenH);
    float Y = AnchorY;
    for(size_t i = 0; i < Rows.size(); ++i)
    {
        auto &Row = *Rows[i];
        if(Row.m_Y < 0) Row.m_Y = Y;
        Row.m_Y += (Y - Row.m_Y) * Blend;
        const float Alpha = Row.m_Alpha * Strength;
        const float Width = Row.m_Width + 6.f * Scale;
        const float X = AnchorX - Width + (1 - Row.m_Alpha) * 30.f;
        const auto Color = g_Config.m_ClMioActiveListRainbow ? color_cast<ColorRGBA>(ColorHSLA(std::fmod(LocalTime() * .08f + i * .045f, 1.f), .8f, .65f)) : ColorRGBA(.70f, .65f, 1.f, 1.f);
        const float Opacity = g_Config.m_ClMioActiveListOpacity / 100.f;
        Graphics()->DrawRect(X, Row.m_Y, Width, RowH, ColorRGBA(.025f, .028f, .045f, Opacity * Alpha), IGraphics::CORNER_ALL, 3.f * Scale);
        TextRender()->TextColor(Color.WithAlpha(Alpha));
        TextRender()->Text(X + 3.f * Scale, Row.m_Y + (RowH - Font) / 2, Font, Row.m_pName);
        Y += (RowH + Gap) * Row.m_Alpha;
    }
    TextRender()->TextColor(TextRender()->DefaultTextColor());
    Graphics()->MapScreen(View[0],View[1],View[2],View[3]);
}

void CZZVisualEffects::RenderInterfaceHud(float ScreenW, float ScreenH, float Strength)
{
    const float DeltaTime = std::clamp(Client()->RenderFrameTime(), 0.0f, 0.05f);
    const float FpsTarget = 1.0f / std::max(Client()->FrameTimeAverage(), .00001f);
    const float PingTarget = GameClient()->m_Snap.m_pLocalInfo ? std::clamp(GameClient()->m_Snap.m_pLocalInfo->m_Latency, 0, 999) : 0;
    m_SmoothedFps += (FpsTarget - m_SmoothedFps) * SmoothFactor(DeltaTime, 4.2f);
    m_SmoothedPing += (PingTarget - m_SmoothedPing) * SmoothFactor(DeltaTime, 3.2f);
    if(g_Config.m_ClZzVisualHudStats)
        m_HudAmount += (1.0f - m_HudAmount) * SmoothFactor(DeltaTime, 7.0f);
    else
        m_HudAmount = 0.0f;
    UpdateFeatureToasts(DeltaTime);

    if(m_HudAmount > 0.005f)
    {
        char Stats[64];
        str_format(Stats, sizeof(Stats), "%d fps   /   %d ms", int(std::round(m_SmoothedFps)), int(std::round(m_SmoothedPing)));
        const float Font = 12.f, Width = TextRender()->TextWidth(Font, Stats) + 24.f, Height = 28.f;
        float Bottom = ScreenH * .5f;
        if(g_Config.m_ClZzShowActiveList)
            for(const auto &Row : m_aActiveRows)
                if(Row.m_pName && Row.m_Alpha > .005f)
                    Bottom = std::max(Bottom, Row.m_Y + 24.f * g_Config.m_ClMioActiveListScale / 100.f);
        const float X = ScreenW - Width - 22.f;
        const float Y = std::min(ScreenH - Height - 12.f, Bottom + 8.f);
        Graphics()->DrawRect(X, Y, Width, Height, ColorRGBA(.025f, .028f, .045f, .65f * m_HudAmount), IGraphics::CORNER_ALL, 4.f);
        TextRender()->TextColor(ColorRGBA(.78f, .81f, .87f, m_HudAmount));
        TextRender()->Text(X + 12.f, Y + 8.f, Font, Stats);
    }

    TextRender()->TextColor(TextRender()->DefaultTextColor());
}

void CZZVisualEffects::RenderCustomHud(float ScreenW, float ScreenH, float Strength)
{
	GameClient()->m_ZZClickGui.RenderCustomHud(ScreenW, ScreenH, Strength);
}

void CZZVisualEffects::RenderESP(float ScreenW, float ScreenH, float Strength)
{
    if(!g_Config.m_ClZzEspEnabled || Client()->State() != IClient::STATE_ONLINE) return;

    ColorRGBA EspColor;
    if(g_Config.m_ClZzEspRainbow)
        EspColor = color_cast<ColorRGBA>(ColorHSLA(fmodf(LocalTime() * 0.15f, 1.0f), 1.0f, 0.55f));
    else
        EspColor = color_cast<ColorRGBA>(ColorHSLA(g_Config.m_ClZzEspColor));

    const float Zoom = GameClient()->m_Camera.m_Zoom;
    const vec2 CamPos = GameClient()->m_Camera.m_Center;

    float aOldScreen[4];
    Graphics()->GetScreen(&aOldScreen[0], &aOldScreen[1], &aOldScreen[2], &aOldScreen[3]);
    Graphics()->MapScreenToInterface(CamPos.x, CamPos.y, Zoom);

    const int LocalId = GameClient()->m_Snap.m_LocalClientId;
    const vec2 LocalPos = (LocalId >= 0 && LocalId < MAX_CLIENTS && GameClient()->m_Snap.m_aCharacters[LocalId].m_Active) ?
        GameClient()->m_aClients[LocalId].m_RenderPos : CamPos;

    IGraphics::CLineItem aTracers[MAX_CLIENTS];
    int NumTracers = 0;

    for(int i = 0; i < MAX_CLIENTS; ++i)
    {
        if(i == LocalId || !GameClient()->m_Snap.m_aCharacters[i].m_Active) continue;
        
        const vec2 WorldPos = GameClient()->m_aClients[i].m_RenderPos;
        
        if(g_Config.m_ClZzEspTracers)
            aTracers[NumTracers++] = IGraphics::CLineItem(LocalPos.x, LocalPos.y, WorldPos.x, WorldPos.y);
    }

    if(NumTracers > 0)
    {
        Graphics()->TextureClear();
        Graphics()->LinesBegin();
        Graphics()->SetColor(EspColor.WithAlpha(0.4f * Strength));
        Graphics()->LinesDraw(aTracers, NumTracers);
        Graphics()->LinesEnd();
    }

    for(int i = 0; i < MAX_CLIENTS; ++i)
    {
        if(i == LocalId || !GameClient()->m_Snap.m_aCharacters[i].m_Active) continue;
        
        const vec2 WorldPos = GameClient()->m_aClients[i].m_RenderPos;

        if(g_Config.m_ClZzEspBoxes)
        {
            const float BoxSize = 64.0f;
            const float HalfBox = BoxSize / 2.0f;
            
            // Tee is centered at WorldPos
            Graphics()->DrawRect(WorldPos.x - HalfBox, WorldPos.y - HalfBox, BoxSize, BoxSize, EspColor.WithAlpha(0.15f * Strength), IGraphics::CORNER_ALL, 4.0f);
            Graphics()->DrawRect(WorldPos.x - HalfBox, WorldPos.y - HalfBox, BoxSize, 2.0f, EspColor.WithAlpha(0.9f * Strength), IGraphics::CORNER_NONE, 0.0f);
            Graphics()->DrawRect(WorldPos.x - HalfBox, WorldPos.y + HalfBox - 2.0f, BoxSize, 2.0f, EspColor.WithAlpha(0.9f * Strength), IGraphics::CORNER_NONE, 0.0f);
            Graphics()->DrawRect(WorldPos.x - HalfBox, WorldPos.y - HalfBox, 2.0f, BoxSize, EspColor.WithAlpha(0.9f * Strength), IGraphics::CORNER_NONE, 0.0f);
            Graphics()->DrawRect(WorldPos.x + HalfBox - 2.0f, WorldPos.y - HalfBox, 2.0f, BoxSize, EspColor.WithAlpha(0.9f * Strength), IGraphics::CORNER_NONE, 0.0f);
        }

        if(g_Config.m_ClZzEspNametags)
        {
            char aBuf[64];
            const char *pName = GameClient()->m_aClients[i].m_aName;
            if(GameClient()->m_aClients[i].m_FreezeEnd > Client()->GameTick(g_Config.m_ClDummy))
            {
                float SecsLeft = (float)(GameClient()->m_aClients[i].m_FreezeEnd - Client()->GameTick(g_Config.m_ClDummy)) / (float)Client()->GameTickSpeed();
                str_format(aBuf, sizeof(aBuf), "%s [%.1fs]", pName, SecsLeft);
            }
            else str_copy(aBuf, pName, sizeof(aBuf));

            float FontSize = 14.0f;
            float TextW = TextRender()->TextWidth(FontSize, aBuf);
            TextRender()->TextColor(EspColor.WithAlpha(1.0f * Strength));
            TextRender()->Text(WorldPos.x - TextW * 0.5f, WorldPos.y - 48.0f, FontSize, aBuf);
        }
    }
    TextRender()->TextColor(TextRender()->DefaultTextColor());

    Graphics()->MapScreen(aOldScreen[0], aOldScreen[1], aOldScreen[2], aOldScreen[3]);
}

void CZZVisualEffects::RenderTideWaves(float ScreenW, float ScreenH, float Strength)
{
    bool Any = false;
    for(const STideWave &Wave : m_aTideWaves) if(Wave.m_Age >= 0.0f) { Any = true; break; }
    if(!Any) return;

    const float DeltaTime = std::clamp(Client()->RenderFrameTime(), 0.0f, 0.05f);
    constexpr float Duration = 0.85f;
    constexpr float MaxDist = 420.0f;
    constexpr float HalfHeight = 260.0f; // высота волны вверх/вниз от игрока
    constexpr float Thickness = 46.0f;

    const float Zoom = GameClient()->m_Camera.m_Zoom;
    const vec2 CamPos = GameClient()->m_Camera.m_Center;
    const float Aspect = Graphics()->ScreenAspect();
    float aWorldRect[4];
    aWorldRect[0] = CamPos.x - Aspect * 500.0f / Zoom; // left
    aWorldRect[1] = CamPos.y - 500.0f / Zoom;          // top
    aWorldRect[2] = CamPos.x + Aspect * 500.0f / Zoom; // right
    aWorldRect[3] = CamPos.y + 500.0f / Zoom;          // bottom
    auto W2S = [&](vec2 P) -> vec2 {
        const float u = (P.x - aWorldRect[0]) / (aWorldRect[2] - aWorldRect[0]);
        const float v = (P.y - aWorldRect[1]) / (aWorldRect[3] - aWorldRect[1]);
        return vec2(u * ScreenW, v * ScreenH);
    };

    const int LocalId = GameClient()->m_Snap.m_LocalClientId;
    vec2 LocalScreen = vec2(ScreenW * 0.5f, ScreenH * 0.5f);
    if(LocalId >= 0 && LocalId < MAX_CLIENTS && GameClient()->m_Snap.m_aCharacters[LocalId].m_Active)
        LocalScreen = W2S(GameClient()->m_aClients[LocalId].m_RegularPredicted.m_Pos);

    const ColorRGBA Glow      = ColorRGBA(0.35f, 0.85f, 1.00f, 1.0f); // мягкое голубое сияние
    const ColorRGBA CoreCyan  = ColorRGBA(0.20f, 0.70f, 1.00f, 1.0f); // ядро волны
    const ColorRGBA RimBright = ColorRGBA(0.80f, 0.98f, 1.00f, 1.0f); // яркий блик по краю
    const ColorRGBA Mist      = ColorRGBA(0.55f, 0.90f, 1.00f, 1.0f);

    for(STideWave &Wave : m_aTideWaves)
    {
        if(Wave.m_Age < 0.0f) continue;
        Wave.m_Age += DeltaTime;
        const float Progress = Wave.m_Age / Duration;
        if(Progress >= 1.0f) { Wave.m_Age = -1.0f; continue; }

        const float Ease = 1.0f - std::pow(1.0f - Progress, 2.0f);
        const float Travel = MaxDist * Ease;
        const float FadeIn = std::clamp(Progress * 16.0f, 0.0f, 1.0f);
        const float FadeOut = std::clamp((1.0f - Progress) / 0.4f, 0.0f, 1.0f); // растворяется к концу пути
        const float Alpha = Strength * FadeIn * FadeOut;
        if(Alpha <= 0.005f) continue;

        const vec2 Dir = Wave.m_Dir;               // строго (±1, 0)
        const vec2 Across(-Dir.y, Dir.x);           // строго (0, ±1)

        // Гребень: выгнутая "луна" — выпирает вперёд в центре по высоте
        vec2 aCrest[TIDE_WAVE_SEGMENTS + 1];
        vec2 aBack[TIDE_WAVE_SEGMENTS + 1];
        for(int i = 0; i <= TIDE_WAVE_SEGMENTS; ++i)
        {
            const float t = (float)i / TIDE_WAVE_SEGMENTS * 2.0f - 1.0f; // -1..1
            const float Bulge = (1.0f - t * t) * 55.0f;           // выпуклость к центру
            const float Ripple = sinf(t * 4.0f + Wave.m_Age * 9.0f) * 2.5f;
            const float Front = Travel + Bulge + Ripple;
            aCrest[i] = Wave.m_Pos + Dir * Front + Across * (t * HalfHeight);
            aBack[i]  = Wave.m_Pos + Dir * (Front - Thickness) + Across * (t * HalfHeight);
        }

        // 1) Широкое мягкое сияние позади (halo), низкая альфа
        IGraphics::CFreeformItem aHalo[TIDE_WAVE_SEGMENTS];
        for(int i = 0; i < TIDE_WAVE_SEGMENTS; ++i)
        {
            const vec2 H0 = aCrest[i]     + Dir * 22.0f;
            const vec2 H1 = aCrest[i + 1] + Dir * 22.0f;
            const vec2 T0 = aBack[i]      - Dir * 70.0f;
            const vec2 T1 = aBack[i + 1]  - Dir * 70.0f;
            aHalo[i] = IGraphics::CFreeformItem(W2S(H0), W2S(H1), W2S(T0), W2S(T1));
        }
        Graphics()->QuadsBegin();
        Graphics()->SetColor(Glow.WithAlpha(0.22f * Alpha));
        Graphics()->QuadsDrawFreeform(aHalo, TIDE_WAVE_SEGMENTS);
        Graphics()->QuadsEnd();

        // 2) Ядро волны — плотный цианово-голубой поток
        IGraphics::CFreeformItem aBody[TIDE_WAVE_SEGMENTS];
        for(int i = 0; i < TIDE_WAVE_SEGMENTS; ++i)
            aBody[i] = IGraphics::CFreeformItem(W2S(aCrest[i]), W2S(aCrest[i + 1]), W2S(aBack[i]), W2S(aBack[i + 1]));
        Graphics()->QuadsBegin();
        Graphics()->SetColor(CoreCyan.WithAlpha(0.65f * Alpha));
        Graphics()->QuadsDrawFreeform(aBody, TIDE_WAVE_SEGMENTS);
        Graphics()->QuadsEnd();

        // 3) Яркий блик по переднему краю (rim light)
        IGraphics::CLineItem aRim[TIDE_WAVE_SEGMENTS];
        for(int i = 0; i < TIDE_WAVE_SEGMENTS; ++i)
            aRim[i] = IGraphics::CLineItem(W2S(aCrest[i]), W2S(aCrest[i + 1]));
        Graphics()->LinesBegin();
        Graphics()->SetColor(RimBright.WithAlpha(0.95f * Alpha));
        Graphics()->LinesDraw(aRim, TIDE_WAVE_SEGMENTS);
        Graphics()->LinesEnd();

        // 4) Пузырьки/искры, летящие вдоль фронта и оставляющие след
        constexpr int SparkCount = 22;
        IGraphics::CQuadItem aSparks[SparkCount];
        int NumSparks = 0;
        for(int i = 0; i < SparkCount; ++i)
        {
            const float Seed = Hash01((uint32_t)i * 811U + (uint32_t)(Wave.m_Age * 3000.0f));
            const float t = Seed * 2.0f - 1.0f;
            const int Idx = std::clamp((int)((t * 0.5f + 0.5f) * TIDE_WAVE_SEGMENTS), 0, TIDE_WAVE_SEGMENTS);
            const float TrailBack = Seed * 90.0f; // разброс за фронтом (мгла из частиц)
            const vec2 P = aCrest[Idx] - Dir * TrailBack + Across * (sinf(Seed * 30.0f + Wave.m_Age * 12.0f) * 8.0f);
            const float Size = (1.2f + Seed * 2.6f);
            const vec2 S = W2S(P);
            aSparks[NumSparks++] = IGraphics::CQuadItem(S.x - Size * 0.5f, S.y - Size * 0.5f, Size, Size);
        }
        Graphics()->QuadsBegin();
        Graphics()->SetColor(Mist.WithAlpha(0.8f * Alpha));
        Graphics()->QuadsDrawTL(aSparks, NumSparks);
        Graphics()->QuadsEnd();
    }
}

void CZZVisualEffects::OnRender()
{
    if(!g_Config.m_ClMioSpammer || Client()->State() != IClient::STATE_ONLINE || !g_Config.m_ClMioSpammerText[0])
        m_NextSpamTime = 0;
    else if(m_NextSpamTime == 0)
        m_NextSpamTime = time_get() + (int64_t)g_Config.m_ClMioSpammerInterval * time_freq();
    else if(time_get() >= m_NextSpamTime)
    {
        GameClient()->m_Chat.SendChat(0, g_Config.m_ClMioSpammerText);
        m_NextSpamTime = time_get() + (int64_t)g_Config.m_ClMioSpammerInterval * time_freq();
    }
    RenderTrajectories();
    const float ScreenWEarly = (float)Graphics()->ScreenWidth();
    const float ScreenHEarly = (float)Graphics()->ScreenHeight();

    // Mio: the ClickGUI background blur is now rendered by the ClickGUI itself (before its panels),
    // the old dark overlay used to be drawn here on top of the GUI and darkened the GUI too.

    if(ScreenWEarly > 0.0f && ScreenHEarly > 0.0f && Client()->State() == IClient::STATE_ONLINE && !GameClient()->m_Menus.IsActive())
    {
        Graphics()->MapScreen(0.0f, 0.0f, ScreenWEarly, ScreenHEarly);
        Graphics()->TextureClear();
        RenderESP(ScreenWEarly, ScreenHEarly, 1.0f); 
    }

    // Hit particles are their own module, independent of the optional effects pack.
    ProcessHitEvents();
    if(Client()->State()==IClient::STATE_ONLINE && !GameClient()->m_Menus.IsActive() && !g_Config.m_ClZzClickGui)
        RenderHitEffects(ScreenWEarly,ScreenHEarly,1.f);

    if(!g_Config.m_ClZzVisualEffects || g_Config.m_ClZzVisualEffectsIntensity <= 0)
    {
        // Active List is an interface feature of its own. It must remain usable
        // when the optional visual-effects pack (or its intensity) is disabled.
        if((g_Config.m_ClZzShowActiveList || g_Config.m_ClZzVisualHudStats) && ScreenWEarly > 0.0f && ScreenHEarly > 0.0f &&
            Client()->State() == IClient::STATE_ONLINE && !GameClient()->m_Menus.IsActive() && !g_Config.m_ClZzClickGui)
        {
            const SZZThemePalette Palette = GetZZThemePalette(g_Config.m_ClZzTheme, color_cast<ColorRGBA>(ColorHSLA(g_Config.m_UiColor, true)));
            m_Accent = Palette.m_Accent;
            m_AccentAlt = Palette.m_AccentAlt;
            m_PaletteInitialized = true;
            Graphics()->MapScreen(0.0f, 0.0f, ScreenWEarly, ScreenHEarly);
            Graphics()->TextureClear();
            GameClient()->m_ZZClickGui.WithHudWidget(25, vec2(ScreenWEarly-22,ScreenHEarly/2), [&] { RenderActiveFeaturesList(ScreenWEarly, ScreenHEarly, 1.0f); });
            GameClient()->m_ZZClickGui.WithHudWidget(26, vec2(ScreenWEarly-150,ScreenHEarly/2+60), [&] { RenderInterfaceHud(ScreenWEarly, ScreenHEarly, 1.0f); });
        }
        m_CursorTrailInitialized = false;
        for(SClickBurst &Burst : m_aClickBursts)
            Burst.m_Age = -1.0f;
        return;
    }

    const float ScreenW = ScreenWEarly;
    const float ScreenH = ScreenHEarly;
    if(ScreenW <= 0.0f || ScreenH <= 0.0f)
        return;
    ApplyVisualPreset();

    const float Strength = std::clamp(g_Config.m_ClZzVisualEffectsIntensity / 100.0f, 0.0f, 1.0f);
    const float Time = LocalTime() * (g_Config.m_ClZzAnimationSpeed / 100.0f);
    const SZZThemePalette Palette = GetZZThemePalette(g_Config.m_ClZzTheme, color_cast<ColorRGBA>(ColorHSLA(g_Config.m_UiColor, true)));
    if(!m_PaletteInitialized)
    {
        m_Accent = Palette.m_Accent;
        m_AccentAlt = Palette.m_AccentAlt;
        m_PaletteInitialized = true;
    }
    else
    {
        const float Blend = SmoothFactor(Client()->RenderFrameTime(), 7.0f * (g_Config.m_ClZzAnimationSpeed / 100.0f));
        m_Accent = ZZThemeLerp(m_Accent, Palette.m_Accent, Blend);
        m_AccentAlt = ZZThemeLerp(m_AccentAlt, Palette.m_AccentAlt, Blend);
    }
    Graphics()->MapScreen(0.0f, 0.0f, ScreenW, ScreenH);
    Graphics()->TextureClear();

    const bool MenuActive = GameClient()->m_Menus.IsActive();
    const bool ClickGuiActive = g_Config.m_ClZzClickGui != 0;
    if(MenuActive)
    {
        if(g_Config.m_ClZzVisualEffectsMenu)
        {
            RenderMenuParticles(ScreenW, ScreenH, Time, Strength);
            const float SegmentW = std::clamp(ScreenW * 0.18f, 120.0f, 360.0f);
            const float TravelW = ScreenW + SegmentW;
            const float TopX = fmodf(Time * 175.0f, TravelW) - SegmentW;
            const float BottomX = ScreenW - fmodf(Time * 135.0f, TravelW);
            const float SegmentH = std::clamp(ScreenH * 0.16f, 80.0f, 220.0f);
            const float TravelH = ScreenH + SegmentH;
            const float LeftY = fmodf(Time * 115.0f, TravelH) - SegmentH;
            const float RightY = ScreenH - fmodf(Time * 155.0f, TravelH);
            const float Pulse = 0.5f + 0.5f * sinf(Time * 3.2f);
            Graphics()->DrawRect(0.0f, 0.0f, ScreenW, 2.0f, m_Accent.WithAlpha((0.13f + Pulse * 0.08f) * Strength), IGraphics::CORNER_NONE, 0.0f);
            Graphics()->DrawRect(0.0f, ScreenH - 2.0f, ScreenW, 2.0f, m_AccentAlt.WithAlpha((0.10f + Pulse * 0.06f) * Strength), IGraphics::CORNER_NONE, 0.0f);
            Graphics()->DrawRect(TopX, 0.0f, SegmentW, 3.0f, m_Accent.WithAlpha(0.66f * Strength), IGraphics::CORNER_ALL, 1.5f);
            Graphics()->DrawRect(BottomX, ScreenH - 3.0f, SegmentW, 3.0f, m_AccentAlt.WithAlpha(0.52f * Strength), IGraphics::CORNER_ALL, 1.5f);
            Graphics()->DrawRect(0.0f, LeftY, 3.0f, SegmentH, m_AccentAlt.WithAlpha(0.42f * Strength), IGraphics::CORNER_ALL, 1.5f);
            Graphics()->DrawRect(ScreenW - 3.0f, RightY, 3.0f, SegmentH, m_Accent.WithAlpha(0.46f * Strength), IGraphics::CORNER_ALL, 1.5f);
        }
        RenderClickBursts(ScreenW, ScreenH, Strength);
        RenderCursorTrail(ScreenW, ScreenH, Time, Strength);
        return;
    }
    if(ClickGuiActive)
    {
        RenderClickBursts(ScreenW, ScreenH, Strength);
        RenderCursorTrail(ScreenW, ScreenH, Time, Strength);
        return;
    }
    m_CursorTrailInitialized = false;
    for(SClickBurst &Burst : m_aClickBursts)
        Burst.m_Age = -1.0f;

    if(Client()->State() != IClient::STATE_ONLINE)
        return;

    if(g_Config.m_ClZzVisualEffectsGameplay)
    {
        const float Pulse = 0.5f + 0.5f * sinf(Time * 3.5f);
        const float Corner = std::clamp(std::min(ScreenW, ScreenH) * (0.030f + Pulse * 0.008f), 18.0f, 48.0f);
        const float Inset = 12.0f;
        const float ThinAlpha = (0.07f + Pulse * 0.07f) * Strength;
        const ColorRGBA Accent = m_Accent.WithAlpha(ThinAlpha);
        Graphics()->DrawRect(Inset, Inset, Corner, 2.0f, Accent, IGraphics::CORNER_NONE, 0.0f);
        Graphics()->DrawRect(Inset, Inset, 2.0f, Corner, Accent, IGraphics::CORNER_NONE, 0.0f);
        Graphics()->DrawRect(ScreenW - Inset - Corner, Inset, Corner, 2.0f, Accent, IGraphics::CORNER_NONE, 0.0f);
        Graphics()->DrawRect(ScreenW - Inset - 2.0f, Inset, 2.0f, Corner, Accent, IGraphics::CORNER_NONE, 0.0f);
        Graphics()->DrawRect(Inset, ScreenH - Inset - 2.0f, Corner, 2.0f, Accent, IGraphics::CORNER_NONE, 0.0f);
        Graphics()->DrawRect(ScreenW - Inset - Corner, ScreenH - Inset - 2.0f, Corner, 2.0f, Accent, IGraphics::CORNER_NONE, 0.0f);
        const float MarkerTravel = std::max(1.0f, ScreenW - Inset * 2.0f);
        const float MarkerX = Inset + fmodf(Time * 120.0f, MarkerTravel);
        Graphics()->DrawRect(MarkerX, Inset, 18.0f, 2.0f, m_AccentAlt.WithAlpha(0.22f * Strength), IGraphics::CORNER_ALL, 1.0f);
        Graphics()->DrawRect(ScreenW - MarkerX - 18.0f, ScreenH - Inset - 2.0f, 18.0f, 2.0f, m_Accent.WithAlpha(0.20f * Strength), IGraphics::CORNER_ALL, 1.0f);

    }

    GameClient()->m_ZZClickGui.WithHudWidget(25, vec2(ScreenW-22,ScreenH/2), [&] { RenderActiveFeaturesList(ScreenW, ScreenH, 1.0f); });
    GameClient()->m_ZZClickGui.WithHudWidget(26, vec2(ScreenW-150,ScreenH/2+60), [&] { RenderInterfaceHud(ScreenW, ScreenH, Strength); });

    RenderTargetHud(ScreenWEarly, ScreenHEarly, 1.0f);

    if(!g_Config.m_ClZzVisualEffectsFreeze)
    {
        m_WasFrozen = false;
        m_FreezeAmount = m_FreezeImpact = m_FreezePulseElapsed = 0.0f;
        return;
    }
    bool Frozen = false;
    if(g_Config.m_ClZzVisualEffectsFreeze && GameClient()->m_Snap.m_pLocalCharacter)
    {
        const int LocalId = GameClient()->m_Snap.m_LocalClientId;
        if(LocalId >= 0 && LocalId < MAX_CLIENTS)
        {
            Frozen = GameClient()->m_aClients[LocalId].m_DeepFrozen || GameClient()->m_aClients[LocalId].m_LiveFrozen ||
                GameClient()->m_aClients[LocalId].m_FreezeEnd > Client()->GameTick(g_Config.m_ClDummy) ||
                GameClient()->m_aClients[LocalId].m_Predicted.m_IsInFreeze != 0;
        }
    }
    const float DeltaTime = std::clamp(Client()->RenderFrameTime(), 0.0f, 0.05f);
    if(Frozen)
    {
        if(!m_WasFrozen)
        {
            m_FreezeImpact = 1.0f;
            m_FreezePulseElapsed = 0.0f;
        }
        else
        {
            m_FreezePulseElapsed += DeltaTime;
            if(m_FreezePulseElapsed >= 2.0f)
            {
                m_FreezeImpact = 1.0f;
                m_FreezePulseElapsed = fmodf(m_FreezePulseElapsed, 2.0f);
            }
        }
    }
    else
    {
        m_FreezePulseElapsed = 0.0f;
    }
    m_WasFrozen = Frozen;
    m_FreezeAmount += ((Frozen ? 1.0f : 0.0f) - m_FreezeAmount) * SmoothFactor(DeltaTime, Frozen ? 10.0f : 5.0f);
    m_FreezeImpact += (0.0f - m_FreezeImpact) * SmoothFactor(DeltaTime, 4.5f);
    if(m_FreezeImpact < 0.001f)
    {
        m_FreezeImpact = 0.0f;
    }



    if(m_FreezeAmount <= 0.005f)
        return;

    const float FreezePulse = 0.5f + 0.5f * sinf(Time * 6.5f);
    const ColorRGBA IceColor = ZZThemeLerp(ColorRGBA(0.22f, 0.74f, 1.0f, 1.0f), m_AccentAlt, 0.16f);
    const ColorRGBA IceHighlight = ZZThemeLerp(ColorRGBA(0.82f, 0.96f, 1.0f, 1.0f), m_Accent, 0.08f);
    const float FreezeStrength = Strength * m_FreezeAmount;
    Graphics()->DrawRect(0.0f, 0.0f, ScreenW, ScreenH, IceColor.WithAlpha((0.018f + m_FreezeImpact * 0.075f) * FreezeStrength), IGraphics::CORNER_NONE, 0.0f);
    for(int Pass = 0; Pass < 3; ++Pass)
    {
        const float Edge = 3.0f + Pass * 4.0f;
        const float Alpha = (0.11f - Pass * 0.023f + FreezePulse * 0.055f + m_FreezeImpact * 0.12f) * FreezeStrength;
        const ColorRGBA EdgeColor = (Pass == 0 ? IceHighlight : IceColor).WithAlpha(Alpha);
        Graphics()->DrawRect(0.0f, Pass * 3.0f, ScreenW, Edge, EdgeColor, IGraphics::CORNER_NONE, 0.0f);
        Graphics()->DrawRect(0.0f, ScreenH - Pass * 3.0f - Edge, ScreenW, Edge, EdgeColor, IGraphics::CORNER_NONE, 0.0f);
        Graphics()->DrawRect(Pass * 3.0f, Edge, Edge, ScreenH - Edge * 2.0f, EdgeColor, IGraphics::CORNER_NONE, 0.0f);
        Graphics()->DrawRect(ScreenW - Pass * 3.0f - Edge, Edge, Edge, ScreenH - Edge * 2.0f, EdgeColor, IGraphics::CORNER_NONE, 0.0f);
    }

    IGraphics::CFreeformItem aIceShards[24];
    IGraphics::CLineItem aIceGlints[24];
    for(int i = 0; i < (int)std::size(aIceShards); ++i)
    {
        const float SeedA = Hash01((uint32_t)i * 67U + 11U);
        const float SeedB = Hash01((uint32_t)i * 103U + 37U);
        const int Side = i & 3;
        const float ShardInset = 5.0f + SeedB * 18.0f + sinf(Time * (1.6f + SeedA) + SeedB * 12.0f) * 3.5f;
        vec2 Center;
        vec2 Inward;
        if(Side == 0)
        {
            Center = vec2(SeedA * ScreenW, ShardInset);
            Inward = vec2(0.0f, 1.0f);
        }
        else if(Side == 1)
        {
            Center = vec2(ScreenW - ShardInset, SeedA * ScreenH);
            Inward = vec2(-1.0f, 0.0f);
        }
        else if(Side == 2)
        {
            Center = vec2(SeedA * ScreenW, ScreenH - ShardInset);
            Inward = vec2(0.0f, -1.0f);
        }
        else
        {
            Center = vec2(ShardInset, SeedA * ScreenH);
            Inward = vec2(1.0f, 0.0f);
        }
        const vec2 Across(-Inward.y, Inward.x);
        const float Size = 2.0f + SeedB * 4.5f + m_FreezeImpact * 3.0f;
        aIceShards[i] = IGraphics::CFreeformItem(
            Center - Inward * Size * 1.4f,
            Center + Across * Size,
            Center - Across * Size,
            Center + Inward * Size * 1.8f);
        const vec2 GlintEnd = Center + Inward * (8.0f + SeedA * 13.0f + m_FreezeImpact * 12.0f);
        aIceGlints[i] = IGraphics::CLineItem(Center, GlintEnd);
    }
    Graphics()->QuadsBegin();
    Graphics()->SetColor(IceColor.WithAlpha((0.18f + FreezePulse * 0.14f) * FreezeStrength));
    Graphics()->QuadsDrawFreeform(aIceShards, std::size(aIceShards));
    Graphics()->QuadsEnd();
    Graphics()->LinesBegin();
    Graphics()->SetColor(IceHighlight.WithAlpha((0.16f + m_FreezeImpact * 0.38f) * FreezeStrength));
    Graphics()->LinesDraw(aIceGlints, std::size(aIceGlints));
    Graphics()->LinesEnd();

    IGraphics::CLineItem aCracks[20];
    for(int i = 0; i < (int)std::size(aCracks); ++i)
    {
        const float Seed = Hash01((uint32_t)i * 149U + 53U);
        const int Side = i & 3;
        vec2 Start;
        vec2 Inward;
        if(Side == 0)
        {
            Start = vec2(Seed * ScreenW, 0.0f);
            Inward = vec2(0.0f, 1.0f);
        }
        else if(Side == 1)
        {
            Start = vec2(ScreenW, Seed * ScreenH);
            Inward = vec2(-1.0f, 0.0f);
        }
        else if(Side == 2)
        {
            Start = vec2(Seed * ScreenW, ScreenH);
            Inward = vec2(0.0f, -1.0f);
        }
        else
        {
            Start = vec2(0.0f, Seed * ScreenH);
            Inward = vec2(1.0f, 0.0f);
        }
        const vec2 Across(-Inward.y, Inward.x);
        const vec2 End = Start + Inward * (16.0f + Seed * 36.0f + m_FreezeImpact * 22.0f) + Across * sinf(Seed * 31.0f + Time) * 8.0f;
        aCracks[i] = IGraphics::CLineItem(Start, End);
    }
    Graphics()->LinesBegin();
    Graphics()->SetColor(IceHighlight.WithAlpha((0.10f + m_FreezeImpact * 0.24f) * FreezeStrength));
    Graphics()->LinesDraw(aCracks, std::size(aCracks));
    Graphics()->LinesEnd();
}

void CZZVisualEffects::RenderTrajectories()
{
    if(!g_Config.m_ClMioTrajectories || Client()->State() != IClient::STATE_ONLINE ||
        GameClient()->m_Menus.IsActive() || !GameClient()->m_Snap.m_pLocalCharacter)
        return;

    if(g_Config.m_ClMioTrajectoriesMovement)
    {
        const int Id = GameClient()->m_Snap.m_LocalClientId;
        auto &Source = GameClient()->m_PredictedWorld;
        auto Input = GameClient()->m_Controls.m_aInputData[g_Config.m_ClDummy];
        Input.m_Fire = (Input.m_Fire + (Input.m_Fire & 1)) & INPUT_STATE_MASK;
        struct SMovementPath {
            int m_Tick=-1, m_Id=-1, m_Count=0;
            CNetObj_PlayerInput m_Input{};
            std::array<vec2,51> m_Points{};
            vec2 m_Start=vec2(0,0);
        };
        static SMovementPath Cache;
        const auto *pLocal=Source.GetCharacterById(Id);
        if(pLocal && (Cache.m_Tick!=Source.GameTick() || Cache.m_Id!=Id ||
            Cache.m_Start!=pLocal->Core()->m_Pos || mem_comp(&Cache.m_Input,&Input,sizeof(Input))))
        {
            Cache.m_Tick=Source.GameTick(); Cache.m_Id=Id; Cache.m_Input=Input;
            Cache.m_Start=pLocal->Core()->m_Pos; Cache.m_Count=1; Cache.m_Points[0]=Cache.m_Start;
            CGameWorld World; World.CopyWorldClean(&GameClient()->m_PredictedWorld);
            World.m_WorldConfig.m_PredictEvents=false;
            World.m_WorldConfig.m_PredictTiles=World.m_WorldConfig.m_PredictFreeze=true;
            World.m_PredictedEvents.clear();
            for(int Tick=0;Tick<50;++Tick)
            {
                auto *pChar=World.GetCharacterById(Id); if(!pChar) break;
                const vec2 Before=pChar->Core()->m_Pos;
                pChar->OnDirectInput(&Input); ++World.m_GameTick;
                pChar->OnPredictedInput(&Input); World.Tick();
                pChar=World.GetCharacterById(Id); if(!pChar) break;
                const vec2 After=pChar->Core()->m_Pos;
                if(distance(Before,After)>256.f) break;
                Cache.m_Points[Cache.m_Count++]=After;
                if(FreezePrediction::Frozen(*pChar)) break;
            }
        }
        if(!pLocal) Cache.m_Count=0;
        float Saved[4]; Graphics()->GetScreen(&Saved[0], &Saved[1], &Saved[2], &Saved[3]);
        Graphics()->MapScreenToInterface(GameClient()->m_Camera.m_Center.x, GameClient()->m_Camera.m_Center.y, GameClient()->m_Camera.m_Zoom);
        const auto Color = color_cast<ColorRGBA>(ColorHSLA(g_Config.m_ClMioMovementPathColor));
        Graphics()->TextureClear(); Graphics()->LinesBegin();
        for(int Tick=1;Tick<Cache.m_Count;++Tick)
        {
            Graphics()->SetColor(Color.WithAlpha(.85f*(1.f-Tick/60.f)));
            IGraphics::CLineItem Segment(Cache.m_Points[Tick-1],Cache.m_Points[Tick]);
            Graphics()->LinesDraw(&Segment,1);
        }
        Graphics()->LinesEnd(); Graphics()->MapScreen(Saved[0], Saved[1], Saved[2], Saved[3]);
    }
    const int Weapon = GameClient()->m_Snap.m_pLocalCharacter->m_Weapon;
    if(Weapon != WEAPON_GRENADE && Weapon != WEAPON_SHOTGUN && Weapon != WEAPON_LASER)
        return;
    const int Local = GameClient()->m_Snap.m_LocalClientId;
    if(Local < 0)
        return;
    const auto &Input = GameClient()->m_Controls.m_aInputData[g_Config.m_ClDummy];
    vec2 Dir(Input.m_TargetX, Input.m_TargetY);
    if(length(Dir) < 0.001f)
        return;
    Dir = normalize(Dir);
    const auto &Tune = GameClient()->m_aTuning[g_Config.m_ClDummy];
    vec2 Pos = GameClient()->m_LocalCharacterPos;
    float Old[4];
    Graphics()->GetScreen(&Old[0], &Old[1], &Old[2], &Old[3]);
    Graphics()->MapScreenToInterface(GameClient()->m_Camera.m_Center.x, GameClient()->m_Camera.m_Center.y, GameClient()->m_Camera.m_Zoom);
    Graphics()->TextureClear();
    struct SSegment { vec2 m_From; vec2 m_To; float m_Distance; };
    std::vector<SSegment> Segments;
    Segments.reserve(512);
    std::vector<vec2> Impacts;
    float PathDistance = 0.f;
    vec2 GrenadeEnd(0.f, 0.f);
    const auto AddSegment = [&](vec2 From, vec2 To) {
        Segments.push_back({From, To, PathDistance});
        PathDistance += distance(From, To);
    };
    const auto DrawProjectile = [&](vec2 Start, vec2 Direction, float Curvature, float Speed, float Lifetime) {
        vec2 Previous = Start;
        const int Steps = std::clamp((int)(Lifetime * 100.0f), 1, 1000);
        for(int i = 1; i <= Steps; ++i)
        {
            const vec2 Next = CalcPos(Start, Direction, Curvature, Speed, i / 100.0f);
            vec2 Hit, Before;
            const bool Collided = Collision()->IntersectLine(Previous, Next, &Hit, &Before) != 0;
            AddSegment(Previous, Collided ? Hit : Next);
            if(Collided)
                Impacts.push_back(Hit);
            if(Collided)
                return Hit;
            Previous = Next;
        }
        return Previous;
    };
    if(Weapon == WEAPON_GRENADE)
        GrenadeEnd = DrawProjectile(Pos + Dir * 21.0f, Dir, Tune.m_GrenadeCurvature, Tune.m_GrenadeSpeed, Tune.m_GrenadeLifetime);
    else if(Weapon == WEAPON_SHOTGUN && GameClient()->m_GameInfo.m_PredictVanilla)
    {
        const float Spread[] = {-0.185f, -0.070f, 0.0f, 0.070f, 0.185f};
        for(int i = -2; i <= 2; ++i)
        {
            const float Speed = mix(float(Tune.m_ShotgunSpeeddiff), 1.0f, 1.0f - std::abs(i) / 2.0f);
            DrawProjectile(Pos + Dir * 21.0f, direction(angle(Dir) + Spread[i + 2]) * Speed,
                Tune.m_ShotgunCurvature, Tune.m_ShotgunSpeed, Tune.m_ShotgunLifetime);
        }
    }
    else
    {
        float Energy = Tune.m_LaserReach;
        const int Bounces = g_Config.m_ClMioTrajectoriesRicochet ? std::clamp((int)Tune.m_LaserBounceNum, 0, 32) : 0;
        for(int i = 0; i <= Bounces && Energy > 0.0f; ++i)
        {
            vec2 Hit, Before;
            const vec2 End = Pos + Dir * Energy;
            const int CollisionType = Collision()->IntersectLineTeleWeapon(Pos, End, &Hit, &Before);
            AddSegment(Pos, CollisionType ? Hit : End);
            if(CollisionType)
                Impacts.push_back(Hit);
            if(!CollisionType || i == Bounces)
                break;
            vec2 BouncePos = Before;
            vec2 Velocity = Dir * 4.0f;
            // Match the laser prediction's temporary treatment of special stop tiles.
            int SavedTile = 0;
            if(CollisionType == -1)
            {
                SavedTile = Collision()->GetTile(round_to_int(Hit.x), round_to_int(Hit.y));
                Collision()->SetCollisionAt(round_to_int(Hit.x), round_to_int(Hit.y), TILE_SOLID);
            }
            Collision()->MovePoint(&BouncePos, &Velocity, 1.0f, nullptr);
            if(CollisionType == -1)
                Collision()->SetCollisionAt(round_to_int(Hit.x), round_to_int(Hit.y), SavedTile);
            Energy -= distance(Pos, BouncePos) + float(Tune.m_LaserBounceCost);
            if(length(Velocity) < 0.001f || distance(Pos, BouncePos) < 0.001f)
                break;
            Dir = normalize(Velocity);
            Pos = BouncePos;
        }
    }
    // Each trajectory layer owns its color, independently of the Shader module.
    const ColorRGBA Base = color_cast<ColorRGBA>(ColorHSLA(g_Config.m_ClMioTrajectoryColor));
    const ColorRGBA Highlight = color_cast<ColorRGBA>(ColorHSLA(g_Config.m_ClMioTrajectoryHighlight));
    float X0, Y0, X1, Y1;
    Graphics()->GetScreen(&X0, &Y0, &X1, &Y1);
    const float Pixel = (X1 - X0) / std::max(1, Graphics()->ScreenWidth());
    const float Time = LocalTime();
    Graphics()->QuadsBegin();
    if(Weapon == WEAPON_GRENADE)
    {
        // Native explosion falloff: full strength within 48 units, zero at 135 units.
        constexpr int CircleSegments = 96;
        for(int i = 0; i < CircleSegments; ++i)
        {
            const vec2 A = direction(i * 2.f * pi / CircleSegments);
            const vec2 B = direction((i + 1) * 2.f * pi / CircleSegments);
            Graphics()->SetColor(Base.WithAlpha(.035f));
            IGraphics::CFreeformItem Fill(GrenadeEnd, GrenadeEnd, GrenadeEnd + A * 135.f, GrenadeEnd + B * 135.f);
            Graphics()->QuadsDrawFreeform(&Fill, 1);
            for(int Ring = 0; Ring < 2; ++Ring)
            {
                const float Radius = Ring == 0 ? 135.f : 48.f;
                const float HalfWidth = Pixel * (Ring == 0 ? .9f : .5f);
                Graphics()->SetColor((Ring == 0 ? Base : Highlight).WithAlpha(Ring == 0 ? .8f : .35f));
                IGraphics::CFreeformItem Outline(GrenadeEnd + A * (Radius - HalfWidth), GrenadeEnd + B * (Radius - HalfWidth),
                    GrenadeEnd + A * (Radius + HalfWidth), GrenadeEnd + B * (Radius + HalfWidth));
                Graphics()->QuadsDrawFreeform(&Outline, 1);
            }
        }
    }
    for(int Pass = 0; Pass < 3; ++Pass)
    {
        const float Width = (Pass == 0 ? 4.0f : Pass == 1 ? 2.2f : .85f) * Pixel;
        const float Alpha = Pass == 0 ? .07f : Pass == 1 ? .16f : .86f;
        for(const auto &Segment : Segments)
        {
            const vec2 Delta = Segment.m_To - Segment.m_From;
            const float Length = length(Delta);
            if(Length < .001f)
                continue;
            const vec2 Normal = vec2(-Delta.y, Delta.x) / Length * Width;
            const int Parts = Pass == 2 ? std::clamp((int)std::ceil(Length / 12.f), 1, 256) : 1;
            for(int i = 0; i < Parts; ++i)
            {
                const float Start = i / float(Parts);
                const float End = (i + 1) / float(Parts);
                const float Wave = .5f + .5f * std::sin((Segment.m_Distance + Length * Start) * .035f - Time * 4.f);
                const ColorRGBA Color = FepMixColor(Base, Highlight, Pass == 2 ? .65f * std::pow(Wave, 4.f) : 0.f);
                Graphics()->SetColor(Color.WithAlpha(Alpha));
                const vec2 From = Segment.m_From + Delta * Start;
                const vec2 To = Segment.m_From + Delta * End;
                IGraphics::CFreeformItem Strip(From - Normal, To - Normal, From + Normal, To + Normal);
                Graphics()->QuadsDrawFreeform(&Strip, 1);
            }
        }
    }
    // Small rings make bounce points readable without covering the map.
    Graphics()->SetColor(Highlight.WithAlpha(.72f));
    for(const vec2 &Impact : Impacts)
    {
        for(int i = 0; i < 24; ++i)
        {
            const vec2 A = direction(i * 2.f * pi / 24.f);
            const vec2 B = direction((i + 1) * 2.f * pi / 24.f);
            IGraphics::CFreeformItem Ring(Impact + A * Pixel * 3.f, Impact + B * Pixel * 3.f,
                Impact + A * Pixel * 4.f, Impact + B * Pixel * 4.f);
            Graphics()->QuadsDrawFreeform(&Ring, 1);
        }
    }
    Graphics()->QuadsEnd();
    Graphics()->MapScreen(Old[0], Old[1], Old[2], Old[3]);
}
