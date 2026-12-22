#ifndef GAME_CLIENT_COMPONENTS_MIO_RENDER_H
#define GAME_CLIENT_COMPONENTS_MIO_RENDER_H
#include <engine/console.h>
#include "mio_visual_pose.h"

#include <game/client/component.h>
#include <game/client/prediction/gameworld.h>
#include <game/client/render.h>

#include <algorithm>
#include <array>

// Local visuals, isolated from simulation, input and shared skin data.
class CMioRender : public CComponent
{
	struct SPlayer
	{
		bool m_Initialized = false;
		int m_Jumped = 0;
		bool m_DeepFrozen = false;
		bool m_StormEnabled = false;
		bool m_WasFrozen = false, m_ScanEnabled = false;
		vec2 m_StormPos = vec2(0, 0);
		int m_Strikes = 0;
		float m_Storm = 0;
		float m_Hit = 0;
	};
	struct SPortal
	{
		vec2 m_Pos = vec2(0, 0);
		float m_Age = -1;
		float m_Alpha = 1;
	};
	struct SSoul
	{
        vec2 m_FlightDirection = vec2(0, -1);
        SMioVisualPose m_Pose;
		vec2 m_Pos = vec2(0, 0);
		CTeeRenderInfo m_Info;
		std::shared_ptr<CManagedTeeRenderInfo> m_pSkin;
		float m_Age = -1;
		float m_Alpha = 1;
	};
	struct SLogout
	{
        SMioVisualPose m_Pose;
		vec2 m_Pos = vec2(0, 0);
		CTeeRenderInfo m_Info;
		std::shared_ptr<CManagedTeeRenderInfo> m_pSkin;
		char m_aName[32] = "";
		float m_Expires = -1;
	};
	std::array<SLogout, 64> m_aLogouts{};
	std::array<vec2, MAX_CLIENTS> m_aLastCharacterPos{};
	std::array<float, MAX_CLIENTS> m_aLastCharacterTime{};
	int m_NextLogout = 0;
	void RenderLogouts();
	std::array<SPlayer, MAX_CLIENTS> m_aPlayers{};
	std::array<SPortal, 64> m_aPortals{};
	std::array<SSoul, 256> m_aSouls{};
    std::array<SMioVisualPose, MAX_CLIENTS> m_aVisualPoses{};
    struct SPracticeBot {
        int m_Id = -1, m_Motion = 0, m_Attack = -1;
        bool m_Hook = false, m_Jump = false;
        CNetObj_PlayerInput m_Input{};
        CNetObj_Character m_Start{};
        CCharacterCore m_Previous;
    };
    std::array<SPracticeBot, 32> m_aPracticeBots{};
    std::array<int, 32> m_aQueuedBotMotion{};
    int m_QueuedBotSpawns = 0;
    std::array<CTuningParams, 256> m_aPracticeTuning{};
    void SpawnPracticeBot(int Motion);
    void SpawnPracticeBotNow(int Motion);
    int m_NextPortal = 0, m_NextSoul = 0;
	std::unique_ptr<CGameWorld> m_pPracticeWorld, m_pPracticeStart;
	std::array<CCharacterCore, 2> m_aPracticePrevious{};
	std::array<int, 2> m_aPracticeIds{{-1, -1}};
	std::array<CNetObj_PlayerInput, 2> m_aPracticeUser{}, m_aPracticeInputs{}, m_aPracticeNeutral{};
	float m_PracticeAccumulator = 0;
	void UpdatePractice();
	void SetPractice(bool Enable);
	void RestartPractice();
	vec2 m_ScanPos = vec2(0, 0);
	float m_ScanAge = -1, m_Shake = 0, m_Time = 0;
	int m_BackdropTest = 0;
	int m_LastTick = -1, m_LastDummy = -1;
	int m_HitEventCount = 0, m_LastHitTarget = -1;
	struct SQueuedHit { vec2 m_Pos; int m_Tick; bool m_Hammer; };
    std::array<SQueuedHit,512> m_aQueuedHits{};
    MioHeaven::CHitGate m_SoulHitGate;
	int m_NumQueuedHits = 0;
	IGraphics::CTextureHandle m_Hat, m_Glasses;
	std::array<IGraphics::CTextureHandle, 6> m_aAccessories{};
	struct SCursorSample { vec2 m_Pos; float m_Time; };
	std::array<SCursorSample, 128> m_aCursorTrail{};
	int m_CursorTrailHead = 0, m_CursorTrailCount = 0;
	vec2 m_LastCursor = vec2(0, 0);
	bool m_CursorInitialized = false;
	static void ConScan(IConsole::IResult *pResult, void *pUserData);
	static void ConStormPreview(IConsole::IResult *pResult, void *pUserData);
	void StartStorm(int ClientId, vec2 Pos);
	void RenderStorms(const float *pView);
	void Ring(vec2 Pos, float Radius, float Squash, ColorRGBA Color, float Width);
	void Crystal(vec2 Pos, float Size, float Rotation, ColorRGBA Color);
	void RenderAtmosphere(const float *pView, bool ParticlesOnly = false, bool FogOnly = false);
	void RenderPortals();
	void RenderStorm(int ClientId, const SPlayer &Player, float Alpha);
	void RenderScan(const float *pView);
	void RenderSouls(float Dt);
    void SpawnSoul(vec2 Pos, int Id, float Alpha);

public:
	int Sizeof() const override { return sizeof(*this); }
	void OnInit() override;
	void OnConsoleInit() override;
	void OnShutdown() override;
	void OnReset() override;
	void OnRender() override;
	void Update();
	void RenderBackdropTest();
    void RenderParticlesBehindTiles();
	void ObservePlayer(int ClientId, vec2 Pos, int Jumped, float Alpha);
	void Hit(vec2 Pos,bool Hammer=false);
    bool IsOwnHit(int Victim) const;
	void Death(vec2 Pos, int ClientId, float Alpha);
    void CapturePose(int Id, const CAnimState &State, const CTeeRenderInfo &Info, vec2 Pos, vec2 Dir, int Emote);
    void CaptureWeapon(int Id, vec2 Pos, float Rotation, int Weapon, int Quad);
	void Logout(int ClientId);
	bool PracticeActive() const { return m_pPracticeWorld != nullptr; }
	CNetObj_PlayerInput PracticeServerInput(int Conn) const { return m_aPracticeNeutral[std::clamp(Conn, 0, 1)]; }
	void OverridePracticeRender();
	CGameWorld *PracticeWorld() const { return m_pPracticeWorld.get(); }
	float PracticeIntraTick() const { return std::clamp(m_PracticeAccumulator, 0.f, 1.f); }
	bool PracticeVisible(int Id) const { return !PracticeActive() || Id == m_aPracticeIds[0] || Id == m_aPracticeIds[1]; }
	void Scan(vec2 Pos);
	vec2 CameraShake() const;
	void StylePlayer(int Id, CTeeRenderInfo &Info, float &Alpha) const;
	void RenderPlayerBack(int ClientId, vec2 Pos, float Alpha);
	void RenderPlayer(int ClientId, vec2 Pos, vec2 Dir, float Alpha);
	void RenderCursor(int Container, int Offset, vec2 Pos, float Scale, float Alpha);
};
#endif
