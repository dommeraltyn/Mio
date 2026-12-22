#ifndef GAME_CLIENT_COMPONENTS_ZZ_VISUAL_EFFECTS_H
#define GAME_CLIENT_COMPONENTS_ZZ_VISUAL_EFFECTS_H

#include <array>
#include <base/color.h>
#include <base/vmath.h>
#include <engine/graphics.h>

#include <engine/shared/protocol.h>
#include <game/client/component.h>

class CZZVisualEffects : public CComponent
{
public:
    int Sizeof() const override { return sizeof(*this); }
    void OnReset() override;
    void OnRender() override;
    bool OnInput(const IInput::CEvent &Event) override;
    void RenderWeaponGlint(IGraphics::CTextureHandle Texture, int QuadContainerIndex, int QuadOffset, vec2 Position, float Rotation, float Time, float Strength);
    void HandleRightClick();
    void RenderSlashCuts(float ScreenW, float ScreenH, float Strength);

    int PickTarget() const;
    void RenderTargetHud(float ScreenW, float ScreenH, float Strength);

    void RenderHudPropWindow(float Alpha);

    struct SHudPropWindow {
        bool Open = false;
        int Index = -1;
        vec2 Pos;
    } m_HudPropWindow;

    // ===== HOOKS for gameclient.cpp (call around m_pPlayers->OnRender()) =====
    void ApplyHitTinting();
    void RestoreHitTinting();

private:
    int64_t m_NextSpamTime = 0;
    void RenderTrajectories();
    static constexpr int CURSOR_TRAIL_POINTS = 48;
    static constexpr int CLICK_BURST_COUNT = 6;
    static constexpr int FEATURE_TOAST_COUNT = 5;
    
    struct SClickBurst
    {
        vec2 m_Pos = vec2(0.0f, 0.0f);
        float m_Age = -1.0f;
        float m_Rotation = 0.0f;
    };
    struct SFeatureToast
    {
        char m_aText[48] = {};
        float m_Age = -1.0f;
        bool m_Enabled = false;
    };
    float m_TideFacing = 1.0f;

    static constexpr int TIDE_WAVE_COUNT = 3;
    static constexpr int TIDE_WAVE_SEGMENTS = 20;
    struct STideWave { vec2 m_Pos; vec2 m_Dir; float m_Age; };
    STideWave m_aTideWaves[TIDE_WAVE_COUNT];
    int m_NextTideWave = 0;

    static constexpr int SLASH_CUT_COUNT = 6;
    struct SSlashCut { vec2 m_Pos; float m_Angle; float m_Facing; float m_Age; };
    SSlashCut m_aSlashCuts[SLASH_CUT_COUNT];
    int m_NextSlashCut = 0;

    int m_HammerHitCount = 0;
    int m_LastHammerAttackTick = -1;
    float m_LastHammerHitLocalTime = -1.0f;
    
    int m_TargetId = -1;
    float m_TargetFade = 0.0f;

    void TriggerTideWave(vec2 WorldPos, vec2 Dir);
    void RenderTideWaves(float ScreenW, float ScreenH, float Strength);
    void TriggerSlashCut(vec2 WorldPos, float Angle, float Facing);
    void UpdateTidePopperCombo();

    // --- Color Hit System (Fep-style) ---
    static constexpr int MAX_HIT_SPARKS = 24;
    struct SSpark
    {
        float m_Angle = 0.0f;
        float m_Spin = 0.0f;
        float m_Radius = 0.0f;
        float m_Rise = 0.0f;
        float m_Size = 0.0f;
        float m_Delay = 0.0f;
    };
    struct SHit
    {
        int m_ClientId = -1;
        vec2 m_Pos=vec2(0,0);
        float m_Life = 0.0f;
        float m_Span = 0.0f;
        int m_Count = 0;
        vec2 m_Push = vec2(0.0f, -1.0f);
        SSpark m_aSparks[MAX_HIT_SPARKS];
    };
    SHit m_aHits[MAX_CLIENTS];
    std::array<SHit, 256> m_aHitBursts{};
    bool m_aTinted[MAX_CLIENTS] = {};
    bool m_aSavedCustom[MAX_CLIENTS] = {};
    ColorRGBA m_aSavedBody[MAX_CLIENTS] = {};
    ColorRGBA m_aSavedFeet[MAX_CLIENTS] = {};
    int64_t m_LastHitRenderTime = 0;
    bool m_aWasFrozen[MAX_CLIENTS] = {};

    bool IsAlive(int ClientId) const;
    bool IsFrozen(int ClientId) const;
    int FindNearestTee(vec2 Pos, float MaxDistance) const;
    vec2 GetSnapPos(int ClientId) const;
    void DoHit(int ClientId, vec2 From);
    ColorRGBA GetHitFlashColor(int ClientId) const;
    void ProcessHitEvents();
    void RenderHitEffects(float ScreenW, float ScreenH, float Strength);

    bool m_PaletteInitialized = false;
    bool m_CursorTrailInitialized = false;
    vec2 m_aCursorTrail[CURSOR_TRAIL_POINTS] = {};
    vec2 m_SmoothedAimbotFovPos = vec2(0, 0);
    SClickBurst m_aClickBursts[CLICK_BURST_COUNT] = {};
    int m_NextClickBurst = 0;
    float m_FreezeAmount = 0.0f;
    float m_FreezeImpact = 0.0f;
    float m_FreezePulseElapsed = 0.0f;
    bool m_WasFrozen = false;
    float m_SmoothedFps = 60.0f;
    float m_SmoothedPing = 0.0f;
    float m_HudAmount = 0.0f;
    struct SActiveRow
    {
        const char *m_pName = nullptr;
        float m_Alpha = 0;
        float m_Width = 0, m_Font = -1;
        float m_Y = -1;
        bool m_Enabled = false;
    };
    SActiveRow m_aActiveRows[64]{};
    int m_LastVisualPreset = -1;
    bool m_FeatureWatchInitialized = false;
    int m_aFeatureWatch[9] = {};
    SFeatureToast m_aFeatureToasts[FEATURE_TOAST_COUNT] = {};
    int m_NextFeatureToast = 0;
    ColorRGBA m_Accent = ColorRGBA(0.66f, 0.36f, 0.94f, 1.0f);
    ColorRGBA m_AccentAlt = ColorRGBA(0.94f, 0.36f, 0.82f, 1.0f);
    void RenderMenuParticles(float ScreenW, float ScreenH, float Time, float Strength);
    void RenderCursorTrail(float ScreenW, float ScreenH, float Time, float Strength);
    void RenderClickBursts(float ScreenW, float ScreenH, float Strength);
    void ApplyVisualPreset();
    void UpdateFeatureToasts(float DeltaTime);
    void RenderInterfaceHud(float ScreenW, float ScreenH, float Strength);
    void RenderActiveFeaturesList(float ScreenW, float ScreenH, float Strength);
    void RenderCustomHud(float ScreenW, float ScreenH, float Strength);
    void RenderESP(float ScreenW, float ScreenH, float Strength);
};

#endif