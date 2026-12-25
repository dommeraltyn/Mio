#include <game/client/prediction/mio_companion_policy.h>
#include <game/client/prediction/mio_correction_smoothing.h>
#include <engine/shared/mio_name_protect.h>
#include <engine/shared/mio_client_identity.h>
#include <game/client/zz_glass.h>
#include <game/client/components/mio_avoid_freeze.h>
#include <game/client/components/mio_movement_guard.h>
#include <engine/shared/mio_console_surface.h>
/* (c) Magnus Auvinen. See licence.txt in the root of the distribution for more information. */
/* If you are missing that file, acquire a complete release at teeworlds.com.                */

#include "gameclient.h"
#include <game/client/components/mio_input_actions.h>
#include <game/client/prediction/mio_combat_input.h>
#include <game/client/prediction/mio_weapon_assists.h>
#include <game/client/prediction/mio_aim_fov.h>
#include <game/client/prediction/mio_hook_prediction.h>

#include "components/background.h"
#include "components/binds.h"
#include "components/bot_local_only.h"
#include "components/broadcast.h"
#include "components/camera.h"
#include "components/chat.h"
#include "components/console.h"
#include "components/controls.h"
#include "components/countryflags.h"
#include "components/damageind.h"
#include "components/debughud.h"
#include "components/effects.h"
#include "components/emoticon.h"
#include "components/freezebars.h"
#include "components/ghost.h"
#include "components/hud.h"
#include "components/infomessages.h"
#include "components/items.h"
#include "components/mapimages.h"
#include "components/maplayers.h"
#include "components/mapsounds.h"
#include "components/menu_background.h"
#include "components/menus.h"
#include "components/motd.h"
#include "components/nameplates.h"
#include "components/particles.h"
#include "components/players.h"
#include "components/race_demo.h"
#include "components/scoreboard.h"
#include "components/skins.h"
#include "components/skins7.h"
#include "components/sounds.h"
#include "components/spectator.h"
#include "components/statboard.h"
#include "components/voting.h"
#include "kog_ai_controller.h"
#include "lineinput.h"
#include "prediction/entities/character.h"
#include "prediction/entities/laser.h"
#include "prediction/entities/projectile.h"
#include "race.h"
#include "render.h"
#include "zz_mio.h"

#include <base/hash.h>
#include <base/io.h>
#include <base/log.h>
#include <base/logger.h>
#include <base/math.h>
#include <base/net.h>
#include <base/system.h>
#include <base/time.h>
#include <base/vmath.h>

#include <engine/client/checksum.h>
#include <engine/client/enums.h>
#include <engine/demo.h>
#include <engine/discord.h>
#include <engine/editor.h>
#include <engine/engine.h>
#include <engine/favorites.h>
#include <engine/friends.h>
#include <engine/graphics.h>
#include <engine/map.h>
#include <engine/serverbrowser.h>
#include <engine/shared/config.h>
#include <engine/shared/csv.h>
#include <engine/shared/jsonwriter.h>
#include <engine/sound.h>
#include <engine/storage.h>
#include <engine/textrender.h>
#include <engine/updater.h>

#include <generated/client_data.h>
#include <generated/client_data7.h>
#include <generated/protocol.h>
#include <generated/protocol7.h>
#include <generated/protocolglue.h>

#include <game/client/laser_data.h>
#include <game/client/mio_fly.h>
#include <game/client/prediction/freeze_utils.h>
#include <game/client/projectile_data.h>
#include <game/localization.h>
#include <game/mapitems.h>
#include <game/version.h>

#include <algorithm>
#include <chrono>
#include <climits>
#include <cmath>
#include <limits>
#include <queue>
#include <random>

using namespace std::chrono_literals;

const char *CGameClient::Version() const { return GAME_VERSION; }

static void FentBotMakeUniqueDatasetFilename(CGameClient *pClient, const char *pFolder, const char *pMap, const char *pTag, char *pOut, int OutSize);

namespace
{
bool DmdIsFreezeAtPoint(CCollision *pCollision, const vec2 &Point, const std::vector<SSwitchers> *pSwitchers, int Team)
{
    const int MapIndex = pCollision->GetPureMapIndex(Point);
    if(MapIndex < 0)
        return false;
    if(pCollision->GetTileIndex(MapIndex) == TILE_FREEZE || pCollision->GetFrontTileIndex(MapIndex) == TILE_FREEZE)
        return true;
    if(pCollision->GetSwitchType(MapIndex) != TILE_FREEZE)
        return false;
    const int SwitchNumber = pCollision->GetSwitchNumber(MapIndex);
    if(SwitchNumber == 0)
        return true;
    return pSwitchers && SwitchNumber >= 0 && SwitchNumber < (int)pSwitchers->size() && Team >= 0 && Team < NUM_DDRACE_TEAMS && (*pSwitchers)[SwitchNumber].m_aStatus[Team];
}

bool DmdIsFreezeNearTee(CCollision *pCollision, const vec2 &Point, const std::vector<SSwitchers> *pSwitchers, int Team)
{
    const float Radius = CCharacterCore::PhysicalSize() * 0.5f;
    const vec2 aOffsets[] = {
        vec2(0.0f, 0.0f),
        vec2(Radius, 0.0f),
        vec2(-Radius, 0.0f),
        vec2(0.0f, Radius),
        vec2(0.0f, -Radius),
    };
    for(const vec2 &Offset : aOffsets)
    {
        if(DmdIsFreezeAtPoint(pCollision, Point + Offset, pSwitchers, Team))
            return true;
    }
    return false;
}

bool DmdSegmentTouchesFreeze(CCollision *pCollision, const vec2 &From, const vec2 &To, const std::vector<SSwitchers> *pSwitchers, int Team)
{
    if(DmdIsFreezeAtPoint(pCollision, To, pSwitchers, Team))
        return true;
    if(distance(From, To) > 16.0f && DmdIsFreezeAtPoint(pCollision, (From + To) * 0.5f, pSwitchers, Team))
        return true;
    return false;
}

void DmdPredictCharacterPath(const CCharacterCore *pCore, int PredictedTicks, vec2 *pPosArray, CCollision *pCollision, bool StopInputOnFreeze, bool *pTouchesFreeze, const std::vector<SSwitchers> *pSwitchers, int Team)
{
    CCharacterCore PredictedCore = *pCore;
    PredictedCore.SetCoreWorld(nullptr, pCollision, nullptr);
    vec2 PreviousPos = PredictedCore.m_Pos;
    bool FreezeMovement = StopInputOnFreeze && PredictedCore.m_IsInFreeze;

    for(int i = 0; i < PredictedTicks; i++)
    {
        pPosArray[i] = PredictedCore.m_Pos;
        if(pTouchesFreeze)
            pTouchesFreeze[i] = DmdIsFreezeAtPoint(pCollision, PredictedCore.m_Pos, pSwitchers, Team);
        if(i + 1 >= PredictedTicks)
            break;

        if(FreezeMovement)
        {
            PredictedCore.m_Direction = 0;
            PredictedCore.m_Input.m_Direction = 0;
            PredictedCore.m_Input.m_Jump = 0;
            PredictedCore.m_Input.m_Hook = 0;
            PredictedCore.SetHookedPlayer(-1);
            PredictedCore.m_HookState = HOOK_IDLE;
            PredictedCore.m_HookPos = PredictedCore.m_Pos;
        }
        PredictedCore.Tick(false, false);
        PredictedCore.Move();
        PredictedCore.Quantize();
        const bool TouchesFreeze = (StopInputOnFreeze || pTouchesFreeze) && DmdSegmentTouchesFreeze(pCollision, PreviousPos, PredictedCore.m_Pos, pSwitchers, Team);
        if(StopInputOnFreeze && TouchesFreeze)
            FreezeMovement = true;
        PreviousPos = PredictedCore.m_Pos;
    }
}

void ZzRecolorCursorPixels(CImageInfo &Image, size_t X, size_t Y, size_t Width, size_t Height, const ColorRGBA &Accent)
{
    if(Image.m_Format != CImageInfo::FORMAT_RGBA || !Image.m_pData)
        return;

    const size_t EndX = minimum(X + Width, Image.m_Width);
    const size_t EndY = minimum(Y + Height, Image.m_Height);
    for(size_t Py = Y; Py < EndY; ++Py)
    {
        for(size_t Px = X; Px < EndX; ++Px)
        {
            uint8_t *pPixel = Image.m_pData + (Py * Image.m_Width + Px) * 4;
            const int Value = maximum((int)pPixel[0], maximum((int)pPixel[1], (int)pPixel[2]));
            if(pPixel[3] == 0 || Value <= 52)
                continue;

            const float Shade = 0.45f + 0.55f * ((float)Value / 255.0f);
            pPixel[0] = (uint8_t)round_to_int(255.0f * Accent.r * Shade);
            pPixel[1] = (uint8_t)round_to_int(255.0f * Accent.g * Shade);
            pPixel[2] = (uint8_t)round_to_int(255.0f * Accent.b * Shade);
        }
    }
}

void ZzRecolorGameSkinCursors(CImageInfo &Image, const ColorRGBA &Accent)
{
    if(Image.m_Format != CImageInfo::FORMAT_RGBA || Image.m_Width % 32 != 0 || Image.m_Height % 16 != 0)
        return;

    const size_t CellWidth = Image.m_Width / 32;
    const size_t CellHeight = Image.m_Height / 16;
    static constexpr int s_aCursorRows[] = {0, 4, 6, 8, 10, 12};
    for(const int Row : s_aCursorRows)
        ZzRecolorCursorPixels(Image, 0, Row * CellHeight, CellWidth * 2, CellHeight * 2, Accent);
}

} // namespace

void CGameClient::ApplyZZTheme()
{
    const ColorRGBA CustomAccent = color_cast<ColorRGBA>(ColorHSLA(g_Config.m_UiColor, true));
    const SZZThemePalette Palette = GetZZThemePalette(g_Config.m_ClZzTheme, CustomAccent);
    if(g_Config.m_ClZzTheme != 0)
        g_Config.m_UiColor = color_cast<ColorHSLA>(Palette.m_Accent).Pack(true);

    // Theme colors are read at draw time. Reloading game assets here stalls both
    // the render thread and UI while hundreds of textures are decoded/uploaded.

}

void CGameClient::ConZzFentBotSavePlrStart(IConsole::IResult *pResult, void *pUserData)
{
    CGameClient *pClient = static_cast<CGameClient *>(pUserData);
    const char *pTag = pResult->NumArguments() > 0 ? pResult->GetString(0) : "";
    if(pClient->m_FentBotSavePlrActive)
    {
        pClient->Console()->Print(IConsole::OUTPUT_LEVEL_STANDARD, "fentbot", "SavePlr recording already active");
        return;
    }
    if(!pClient->m_Snap.m_pLocalCharacter)
    {
        pClient->Console()->Print(IConsole::OUTPUT_LEVEL_STANDARD, "fentbot", "Not in game");
        return;
    }
    if(!pClient->Storage()->CreateFolder("fentbot", IStorage::TYPE_SAVE) || !pClient->Storage()->CreateFolder("fentbot/saveplr", IStorage::TYPE_SAVE))
    {
        pClient->Console()->Print(IConsole::OUTPUT_LEVEL_STANDARD, "fentbot", "Failed to create fentbot/saveplr folder");
        return;
    }

    char aFilename[IO_MAX_PATH_LENGTH];
    FentBotMakeUniqueDatasetFilename(pClient, "fentbot/saveplr", pClient->Map()->BaseName(), pTag, aFilename, sizeof(aFilename));
    IOHANDLE Handle = pClient->Storage()->OpenFile(aFilename, IOFLAG_WRITE, IStorage::TYPE_SAVE);
    if(!Handle)
    {
        pClient->Console()->Print(IConsole::OUTPUT_LEVEL_STANDARD, "fentbot", "Failed to open saveplr record file");
        return;
    }

    io_write(Handle, "FENTBC01", 8);
    int Version = 1;
    io_write(Handle, &Version, (int)sizeof(Version));
    int ObsDim = FENTBOT_OBS_DIM;
    io_write(Handle, &ObsDim, (int)sizeof(ObsDim));
    int Actions = FENTBOT_ACTIONS;
    io_write(Handle, &Actions, (int)sizeof(Actions));

    pClient->m_FentBotSavePlrHandle = Handle;
    pClient->m_FentBotSavePlrActive = true;
    pClient->m_FentBotSavePlrWritten = 0;
    {
        char aMsg[512];
        str_format(aMsg, sizeof(aMsg), "SavePlr recording started: %s", aFilename);
        pClient->Console()->Print(IConsole::OUTPUT_LEVEL_STANDARD, "fentbot", aMsg);
    }
}

void CGameClient::ConZzFentBotSavePlrStop(IConsole::IResult *pResult, void *pUserData)
{
    CGameClient *pClient = static_cast<CGameClient *>(pUserData);
    (void)pResult;
    if(!pClient->m_FentBotSavePlrActive)
    {
        pClient->Console()->Print(IConsole::OUTPUT_LEVEL_STANDARD, "fentbot", "SavePlr recording is not active");
        return;
    }
    if(pClient->m_FentBotSavePlrHandle)
        io_close(pClient->m_FentBotSavePlrHandle);
    pClient->m_FentBotSavePlrHandle = 0;
    pClient->m_FentBotSavePlrActive = false;
    char aMsg[256];
    str_format(aMsg, sizeof(aMsg), "SavePlr recording stopped (samples=%llu)", (unsigned long long)pClient->m_FentBotSavePlrWritten);
    pClient->Console()->Print(IConsole::OUTPUT_LEVEL_STANDARD, "fentbot", aMsg);
}

void CGameClient::ConZzFentBotSave10Sec(IConsole::IResult *pResult, void *pUserData)
{
    CGameClient *pClient = static_cast<CGameClient *>(pUserData);
    const char *pTag = pResult->NumArguments() > 0 ? pResult->GetString(0) : "";
    if(!pClient->m_Snap.m_pLocalCharacter)
    {
        pClient->Console()->Print(IConsole::OUTPUT_LEVEL_STANDARD, "fentbot", "Not in game");
        return;
    }
    if(pClient->m_vFentBotRecent.empty() || pClient->m_FentBotRecentCount <= 0)
    {
        pClient->Console()->Print(IConsole::OUTPUT_LEVEL_STANDARD, "fentbot", "No recent samples yet");
        return;
    }
    if(!pClient->Storage()->CreateFolder("fentbot", IStorage::TYPE_SAVE) || !pClient->Storage()->CreateFolder("fentbot/savedin10sec", IStorage::TYPE_SAVE))
    {
        pClient->Console()->Print(IConsole::OUTPUT_LEVEL_STANDARD, "fentbot", "Failed to create fentbot/savedin10sec folder");
        return;
    }

    char aFilename[IO_MAX_PATH_LENGTH];
    FentBotMakeUniqueDatasetFilename(pClient, "fentbot/savedin10sec", pClient->Map()->BaseName(), pTag, aFilename, sizeof(aFilename));
    IOHANDLE Handle = pClient->Storage()->OpenFile(aFilename, IOFLAG_WRITE, IStorage::TYPE_SAVE);
    if(!Handle)
    {
        pClient->Console()->Print(IConsole::OUTPUT_LEVEL_STANDARD, "fentbot", "Failed to open savedin10sec file");
        return;
    }

    io_write(Handle, "FENTBC01", 8);
    int Version = 1;
    io_write(Handle, &Version, (int)sizeof(Version));
    int ObsDim = FENTBOT_OBS_DIM;
    io_write(Handle, &ObsDim, (int)sizeof(ObsDim));
    int Actions = FENTBOT_ACTIONS;
    io_write(Handle, &Actions, (int)sizeof(Actions));

    const int Tps = std::max(1, pClient->Client()->GameTickSpeed());
    const int Want = std::clamp(Tps * 10, 1, (int)pClient->m_vFentBotRecent.size());
    const int N = std::min(pClient->m_FentBotRecentCount, Want);
    const int Cap = (int)pClient->m_vFentBotRecent.size();
    const int Start = (pClient->m_FentBotRecentHead - N + Cap) % Cap;
    for(int i = 0; i < N; i++)
    {
        const int idx = (Start + i) % Cap;
        const int A = pClient->m_vFentBotRecent[idx].m_Action;
        io_write(Handle, &A, (int)sizeof(A));
        io_write(Handle, pClient->m_vFentBotRecent[idx].m_Obs.data(), (int)(pClient->m_vFentBotRecent[idx].m_Obs.size() * sizeof(float)));
    }
    io_close(Handle);
    char aMsg[512];
    str_format(aMsg, sizeof(aMsg), "Saved last 10 sec (samples=%d): %s", N, aFilename);
    pClient->Console()->Print(IConsole::OUTPUT_LEVEL_STANDARD, "fentbot", aMsg);
}

bool CGameClient::FentBotPyInferAction(int DummyIndex, const vec2 &LocalPos, const vec2 &Vel, const vec2 &Goal, int &OutAction)
{
    OutAction = -1;
    if(g_Config.m_ClZzFentBotPyInfer == 0)
        return false;

    auto EncodeTile = [&](int T) -> float {
        if(T == TILE_FREEZE || T == TILE_DFREEZE || T == TILE_LFREEZE)
            return 2.0f / 3.0f;
        if(T == TILE_DEATH)
            return 1.0f;
        if(T == TILE_SOLID || T == TILE_NOHOOK)
            return 1.0f / 3.0f;
        return 0.0f;
    };
    auto AppendNearestPlayers = [&](std::array<float, FENTBOT_OBS_DIM> &Obs, int &o) {
        struct SCand
        {
            float m_D2;
            int m_Id;
        };
        SCand aCands[MAX_CLIENTS];
        int Num = 0;
        const float Radius = (float)(FENTBOT_PLAYER_RADIUS_TILES * 32);
        const float R2 = Radius * Radius;
        const int LocalId = m_Snap.m_LocalClientId;
        for(int i = 0; i < MAX_CLIENTS; i++)
        {
            if(i == LocalId)
                continue;
            if(!m_Snap.m_aCharacters[i].m_Active)
                continue;
            const vec2 P = m_aClients[i].m_RegularPredicted.m_Pos;
            const vec2 d = P - LocalPos;
            const float d2 = dot(d, d);
            if(d2 > R2)
                continue;
            aCands[Num++] = {d2, i};
        }
        std::sort(aCands, aCands + Num, [](const SCand &A, const SCand &B) { return A.m_D2 < B.m_D2; });
        for(int k = 0; k < FENTBOT_PLAYERS_K; k++)
        {
            if(k < Num)
            {
                const int Id = aCands[k].m_Id;
                const vec2 P = m_aClients[Id].m_RegularPredicted.m_Pos;
                const vec2 V = m_aClients[Id].m_RegularPredicted.m_Vel;
                const vec2 d = P - LocalPos;
                Obs[o++] = d.x / 1000.0f;
                Obs[o++] = d.y / 1000.0f;
                Obs[o++] = V.x / 1000.0f;
                Obs[o++] = V.y / 1000.0f;
            }
            else
            {
                Obs[o++] = 0.0f;
                Obs[o++] = 0.0f;
                Obs[o++] = 0.0f;
                Obs[o++] = 0.0f;
            }
        }
    };

    std::array<float, FENTBOT_OBS_DIM> Obs;
    const vec2 dd = Goal - LocalPos;
    Obs[0] = dd.x / 1000.0f;
    Obs[1] = dd.y / 1000.0f;
    Obs[2] = Vel.x / 1000.0f;
    Obs[3] = Vel.y / 1000.0f;
    const int W = Collision()->GetWidth();
    const int H = Collision()->GetHeight();
    const int Center = Collision()->GetPureMapIndex(LocalPos);
    int cx = 0;
    int cy = 0;
    if(Center >= 0)
    {
        cx = Center % W;
        cy = Center / W;
    }
    int o = 4;
    for(int dy = -FENTBOT_GRID_R; dy <= FENTBOT_GRID_R; dy++)
    {
        for(int dx = -FENTBOT_GRID_R; dx <= FENTBOT_GRID_R; dx++)
        {
            const int tx = std::clamp(cx + dx, 0, std::max(0, W - 1));
            const int ty = std::clamp(cy + dy, 0, std::max(0, H - 1));
            const int Idx = ty * W + tx;
            Obs[o++] = EncodeTile(Collision()->GetTileIndex(Idx));
            Obs[o++] = EncodeTile(Collision()->GetFrontTileIndex(Idx));
        }
    }
    AppendNearestPlayers(Obs, o);

    NETADDR Addr;
    if(net_addr_from_str(&Addr, g_Config.m_ClZzFentBotPyAddr) != 0)
        return false;

    const int64_t Now = time_get();
    if(!m_FentBotPySock || !m_FentBotPyConnected)
    {
        if(m_FentBotPyLastConnectAttempt != 0 && Now - m_FentBotPyLastConnectAttempt < time_freq() / 2)
            return false;
        m_FentBotPyLastConnectAttempt = Now;

        if(m_FentBotPySock)
        {
            net_tcp_close(m_FentBotPySock);
            m_FentBotPySock = nullptr;
        }

        NETADDR Bind = NETADDR_ZEROED;
        Bind.type = Addr.type;
        Bind.port = 0;
        m_FentBotPySock = net_tcp_create(Bind);
        if(!m_FentBotPySock)
            return false;

        (void)net_tcp_connect_non_blocking(m_FentBotPySock, Addr);
        m_FentBotPyConnected = true;
    }

    static const char s_aMagic[8] = {'F','E','N','T','P','Y','0','1'};
    int32_t ObsDim = (int32_t)Obs.size();
    if(net_tcp_send(m_FentBotPySock, s_aMagic, (int)sizeof(s_aMagic)) < 0 ||
        net_tcp_send(m_FentBotPySock, &ObsDim, (int)sizeof(ObsDim)) < 0 ||
        net_tcp_send(m_FentBotPySock, Obs.data(), (int)(Obs.size() * sizeof(float))) < 0)
    {
        net_tcp_close(m_FentBotPySock);
        m_FentBotPySock = nullptr;
        m_FentBotPyConnected = false;
        return false;
    }

    /*const int TimeoutMs = std::clamp(g_Config.m_ClZzFentBotPyTimeoutMs, 0, 50);
    if(TimeoutMs > 0)
        (void)net_socket_read_wait(m_FentBotPySock, std::chrono::milliseconds(TimeoutMs));*/

    int32_t Action = -1;
    const int Recv = net_tcp_recv(m_FentBotPySock, &Action, (int)sizeof(Action));
    if(Recv != (int)sizeof(Action))
    {
        if(Recv < 0)
        {
            net_tcp_close(m_FentBotPySock);
            m_FentBotPySock = nullptr;
            m_FentBotPyConnected = false;
        }
        return false;
    }

    if(Action < 0 || Action >= FENTBOT_ACTIONS)
        return false;
    OutAction = (int)Action;
    return true;
}

// ══════════════════════════════════════════════════════════════
// Встроенный companion: собирает ввод дамми так, чтобы он шёл за
// владельцем и обходил опасные тайлы (фриз/телепорт/килл) по правилам
// Avoid Tiles. Полностью автономный — python-сервер не нужен.
// ══════════════════════════════════════════════════════════════
// Bounded local A* supplies a waypoint; native prediction still validates the
// actual jump/hook/movement. Replan at 5 Hz, never once per rendered frame.
static vec2 MioCompanionWaypoint(CGameWorld &World, int Id, vec2 Start, vec2 Goal)
{
	struct SCache
	{
		int m_Id = -1, m_Tick = -1000;
		vec2 m_Start{}, m_Goal{}, m_Waypoint{};
	};
	static SCache Cache;
	if(Cache.m_Id == Id && World.m_GameTick >= Cache.m_Tick && World.m_GameTick - Cache.m_Tick < 10 &&
		distance(Cache.m_Goal, Goal) < 32.f && distance(Cache.m_Start, Start) < 64.f)
		return Cache.m_Waypoint;
	Cache = {Id, World.m_GameTick, Start, Goal, Goal};
	auto *pCollision = World.Collision();
	const auto CorridorSafe = [&](vec2 From, vec2 To) {
		if(pCollision->IntersectLine(From, To, nullptr, nullptr) || FreezePrediction::Touches(World, Id, From, To))
			return false;
		const int Steps = std::clamp(int(std::ceil(distance(From, To) / 8.f)), 1, 512);
		for(int Step = 1; Step <= Steps; ++Step)
		{
			const vec2 P = mix(From, To, float(Step) / Steps);
			if(pCollision->TestBox(P, vec2(28.f, 28.f)))
				return false;
			const int Index = pCollision->GetPureMapIndex(P);
			if(pCollision->IsTeleport(Index) || pCollision->IsEvilTeleport(Index) || pCollision->IsCheckTeleport(Index) || pCollision->IsCheckEvilTeleport(Index))
				return false;
			for(vec2 Corner : {vec2(-9, -9), vec2(9, -9), vec2(-9, 9), vec2(9, 9)})
				if(pCollision->GetCollisionAt(P.x + Corner.x, P.y + Corner.y) == TILE_DEATH || pCollision->GetFrontCollisionAt(P.x + Corner.x, P.y + Corner.y) == TILE_DEATH)
					return false;
		}
		return true;
	};
	if(CorridorSafe(Start, Goal))
		return Goal;
	constexpr int Side = 49, Middle = Side / 2, Cells = Side * Side;
	const int OriginX = int(Start.x / 32) - Middle, OriginY = int(Start.y / 32) - Middle;
	struct SNode
	{
		float m_Cost = 1e20f;
		int m_Parent = -1;
		bool m_Closed = false;
	};
	std::array<SNode, Cells> Nodes;
	const auto Position = [&](int Index) { return vec2((OriginX + Index % Side) * 32.f + 16.f, (OriginY + Index / Side) * 32.f + 16.f); };
	std::array<int8_t, Cells> Passability;
	Passability.fill(-1);
	const auto Classify = [&](int Index) {
		const vec2 P = Position(Index);
		if(P.x < 16 || P.y < 16 || P.x >= pCollision->GetWidth() * 32.f - 16 || P.y >= pCollision->GetHeight() * 32.f - 16 || FreezePrediction::At(World, Id, P))
			return false;
		for(vec2 Corner : {vec2(-12, -12), vec2(12, -12), vec2(-12, 12), vec2(12, 12)})
			if(pCollision->CheckPoint(P + Corner) || pCollision->GetCollisionAt(P.x + Corner.x, P.y + Corner.y) == TILE_DEATH || pCollision->GetFrontCollisionAt(P.x + Corner.x, P.y + Corner.y) == TILE_DEATH)
				return false;
		const int Tile = pCollision->GetPureMapIndex(P);
		return !pCollision->IsTeleport(Tile) && !pCollision->IsEvilTeleport(Tile) && !pCollision->IsCheckTeleport(Tile) && !pCollision->IsCheckEvilTeleport(Tile);
	};
	const auto Passable = [&](int Index) {
		if(Passability[Index] < 0) Passability[Index] = Classify(Index) ? 1 : 0;
		return Passability[Index] != 0;
	};
	using SOpen = std::pair<float, int>;
	std::priority_queue<SOpen, std::vector<SOpen>, std::greater<SOpen>> Open;
	const int Root = Middle * Side + Middle;
	int Best = Root;
	Nodes[Root].m_Cost = 0;
	Open.push({distance(Start, Goal), Root});
	for(int Expanded = 0; !Open.empty() && Expanded < 1500; ++Expanded)
	{
		const int Index = Open.top().second;
		Open.pop();
		if(Nodes[Index].m_Closed)
			continue;
		Nodes[Index].m_Closed = true;
		if(distance(Position(Index), Goal) < distance(Position(Best), Goal))
			Best = Index;
		if(distance(Position(Index), Goal) < 24)
		{
			Best = Index;
			break;
		}
		for(int Y = -1; Y <= 1; ++Y)
			for(int X = -1; X <= 1; ++X)
			{
				if(!X && !Y)
					continue;
				const int Nx = Index % Side + X, Ny = Index / Side + Y;
				if(Nx < 0 || Ny < 0 || Nx >= Side || Ny >= Side)
					continue;
				const int Next = Ny * Side + Nx;
				if(Nodes[Next].m_Closed || !Passable(Next))
					continue;
				if(X && Y && (!Passable((Index / Side) * Side + Nx) || !Passable(Ny * Side + Index % Side)))
					continue;
				const float Cost = Nodes[Index].m_Cost + (X && Y ? 45.25f : 32.f);
				if(Cost >= Nodes[Next].m_Cost)
					continue;
				Nodes[Next].m_Cost = Cost;
				Nodes[Next].m_Parent = Index;
				Open.push({Cost + distance(Position(Next), Goal), Next});
			}
	}
	if(Best == Root)
	{
		Cache.m_Waypoint = Start;
		return Start;
	}
	std::vector<int> Path;
	for(int Index = Best; Index != Root && Index >= 0; Index = Nodes[Index].m_Parent)
		Path.push_back(Index);
	std::reverse(Path.begin(), Path.end());
	Cache.m_Waypoint = Position(Path.front());
	// A short lookahead avoids steering back towards each individual tile centre.
	for(int Index : Path)
	{
		const vec2 P = Position(Index);
		if(distance(P, Start) > 112.f || !CorridorSafe(Start, P))
			break;
		Cache.m_Waypoint = P;
	}
	return Cache.m_Waypoint;
}

bool CGameClient::CompanionBuildInput(int DummyCid, int OwnerCid, CNetObj_PlayerInput &Out)
{
	if(DummyCid < 0 || DummyCid >= MAX_CLIENTS || OwnerCid < 0 || OwnerCid >= MAX_CLIENTS)
		return false;
	if(!m_Snap.m_aCharacters[DummyCid].m_Active || !m_Snap.m_aCharacters[OwnerCid].m_Active)
		return false;

	const CClientData &Dummy = m_aClients[DummyCid];
	auto *pNative = m_RegularPredictedWorld.GetCharacterById(DummyCid);
	const auto *pNativeOwner = m_RegularPredictedWorld.GetCharacterById(OwnerCid);
	const vec2 DummyPos = pNative ? pNative->Core()->m_Pos : Dummy.m_RegularPredicted.m_Pos;
	const vec2 DummyVel = pNative ? pNative->Core()->m_Vel : Dummy.m_RegularPredicted.m_Vel;
	const vec2 OwnerPos = pNativeOwner ? pNativeOwner->Core()->m_Pos : m_aClients[OwnerCid].m_RegularPredicted.m_Pos;

	// Замороженный дамми всё равно не может двигаться — не вмешиваемся в ввод
	if((pNative && FreezePrediction::Frozen(*pNative)) || Dummy.m_Predicted.m_IsInFreeze || Dummy.m_DeepFrozen || Dummy.m_LiveFrozen)
	{
		Out.m_Direction = Out.m_Jump = Out.m_Hook = 0;
		return true;
	}

	struct SCompanionCache
	{
		int m_Tick = -1, m_Dummy = -1, m_Owner = -1, m_Follow = -1, m_HookOwner = -1, m_Unfreeze = -1, m_TargetFreeze = 0, m_Weapon = -1, m_Reload = -1;
        vec2 m_OwnerPos{};
		CNetObj_PlayerInput m_Result{};
	};
	static SCompanionCache s_aCache[NUM_DUMMIES];
	auto &Cache = s_aCache[g_Config.m_ClDummy];
	const int InputTick = Client()->PredGameTick(g_Config.m_ClDummy);
	if(Cache.m_Tick == InputTick && Cache.m_Dummy == DummyCid && Cache.m_Owner == OwnerCid && Cache.m_Follow == g_Config.m_ClZzCompanionFollowTiles && Cache.m_HookOwner == g_Config.m_ClMioCompanionHookOwner && Cache.m_Unfreeze == g_Config.m_ClMioDummyUnfreeze &&
        Cache.m_TargetFreeze == (pNativeOwner?pNativeOwner->m_FreezeTime:0) && Cache.m_OwnerPos == OwnerPos &&
        Cache.m_Weapon == (pNative?pNative->GetActiveWeapon():-1) && Cache.m_Reload == (pNative?pNative->GetReloadTimer():-1))
	{
		const int Flags = Out.m_PlayerFlags;
		Out = Cache.m_Result;
		Out.m_PlayerFlags = Flags;
		return true;
	}
	const bool Rescuing = pNativeOwner ? FreezePrediction::Frozen(*pNativeOwner) :
		(m_aClients[OwnerCid].m_Predicted.m_IsInFreeze || m_aClients[OwnerCid].m_DeepFrozen || m_aClients[OwnerCid].m_LiveFrozen ||
		 m_aClients[OwnerCid].m_FreezeEnd == -1 || m_aClients[OwnerCid].m_FreezeEnd > Client()->GameTick(g_Config.m_ClDummy));
	const float FollowR = Rescuing ? 40.f : (float)std::clamp(g_Config.m_ClZzCompanionFollowTiles, 0, 30) * 32.0f;
	const float Dist = distance(OwnerPos, DummyPos);
	const vec2 Waypoint = MioCompanionWaypoint(m_RegularPredictedWorld, DummyCid, DummyPos, OwnerPos);
	const vec2 To = Waypoint - DummyPos;

	// ── Опасные тайлы — тот же набор, что и в Avoid Tiles ──
	auto IsTeleTile = [](int Tile) {
		return Tile == TILE_TELEIN || Tile == TILE_TELEINEVIL || Tile == TILE_TELEINHOOK || Tile == TILE_TELEINWEAPON;
	};
	auto IsFreezeTile = [](int Tile) {
		return Tile == TILE_FREEZE || Tile == TILE_DFREEZE || Tile == TILE_LFREEZE;
	};
	auto IsHazardAt = [&](const vec2 &Pos) {
		const int PureIndex = Collision()->GetPureMapIndex(Pos);
		if(PureIndex < 0)
			return false;
		const int Tile = Collision()->GetTileIndex(PureIndex);
		const int FTile = Collision()->GetFrontTileIndex(PureIndex);
		if(IsFreezeTile(Tile) || IsFreezeTile(FTile) || FreezePrediction::At(m_RegularPredictedWorld, DummyCid, Pos))
			return true;
		if(IsTeleTile(Tile) || IsTeleTile(FTile))
			return true;
		const float r = CCharacterCore::PhysicalSize() / 3.f;
		const vec2 aPts[4] = {vec2(Pos.x + r, Pos.y - r), vec2(Pos.x + r, Pos.y + r), vec2(Pos.x - r, Pos.y - r), vec2(Pos.x - r, Pos.y + r)};
		for(const vec2 &P : aPts)
		{
			if(Collision()->GetCollisionAt(P.x, P.y) == TILE_DEATH || Collision()->GetFrontCollisionAt(P.x, P.y) == TILE_DEATH)
				return true;
		}
		return false;
	};

	const float Look = (float)std::clamp(g_Config.m_ClZzAvoidLookahead, 4, 128);
	const float FreezeLook = minimum(Look, 32.0f);

	int Dir = 0;
	bool Jump = false;
	bool Hook = false;

	// ── Следование за владельцем ──
	if(Dist > maximum(FollowR, 8.0f))
	{
		if(fabsf(To.x) > 8.0f)
			Dir = To.x > 0.0f ? 1 : -1;

		// Владелец заметно выше и в пределах хука — цепляемся в него
		if((g_Config.m_ClMioCompanionHookOwner || Rescuing) && OwnerPos.y < DummyPos.y - 48.f && Dist < 380.f && !Collision()->IntersectLineTeleHook(DummyPos, OwnerPos, nullptr, nullptr))
		{
			const vec2 Aim = normalize(OwnerPos - DummyPos);
			Out.m_TargetX = (int)round_to_int(Aim.x * 1000.0f);
			Out.m_TargetY = (int)round_to_int(Aim.y * 1000.0f);
			if(!Out.m_TargetX && !Out.m_TargetY)
				Out.m_TargetY = -1;
			Hook = true;
			Dir = 0;
		}
	}

	// ── Авойд: не заходить в опасность; если несёт — тормозим/отступаем ──
	const bool HazardRight = IsHazardAt(DummyPos + vec2(FreezeLook, 0.0f));
	const bool HazardLeft = IsHazardAt(DummyPos + vec2(-FreezeLook, 0.0f));
	if(Dir != 0 && !Hook)
	{
		const vec2 Next = DummyPos + vec2((float)Dir * FreezeLook, 0.0f);
		const float AbsVelX = fabsf(DummyVel.x);
		const vec2 NextVel = DummyPos + vec2(DummyVel.x > 0.0f ? FreezeLook : -FreezeLook, 0.0f);
		const bool HazardNext = IsHazardAt(Next);
		const bool HazardVel = AbsVelX > 0.5f && IsHazardAt(NextVel);

		if(HazardNext || HazardVel)
		{
			// Попытка перепрыгнуть опасность, если над ней чисто
			const vec2 Above = Next + vec2(0.0f, -CCharacterCore::PhysicalSize() - 8.0f);
			if(!IsHazardAt(Above))
			{
				Jump = true;
			}
			else
			{
				const float StopVel = 1.00f;
				if(DummyVel.x > StopVel && HazardRight)
					Dir = -1;
				else if(DummyVel.x < -StopVel && HazardLeft)
					Dir = 1;
				else
					Dir = 0;
				Jump = false;
			}
		}
	}

	// ── Ступенька/стена по пути — прыгаем, если сверху чисто ──
	if(Dir != 0 && !Hook && !Jump)
	{
		const vec2 ProbeLow = DummyPos + vec2((float)Dir * 28.0f, 10.0f);
		const vec2 ProbeHigh = DummyPos + vec2((float)Dir * 28.0f, -22.0f);
		if(Collision()->CheckPoint(ProbeLow) && !Collision()->CheckPoint(ProbeHigh) && !IsHazardAt(ProbeHigh))
			Jump = true;
	}

	// Reach elevated waypoints using hookable terrain, not only the owner.
	const auto *pDummyCore = pNative ? pNative->Core() : &Dummy.m_RegularPredicted;
	const int HookState = pDummyCore->m_HookState;
	if(!Hook && Dist > FollowR && (To.y < -32.f || (Dir && std::abs(DummyVel.x) < .6f)))
	{
		float BestScore = -1e20f;
		vec2 BestAim(0, -1);
		const float HookLength = pNative ? float(pNative->Core()->m_Tuning.m_HookLength) : 380.f;
		for(int Ray = 0; Ray <= 16; ++Ray)
		{
			const float Angle = -pi + float(Ray) * pi / 16.f;
			const vec2 Aim(std::cos(Angle), std::sin(Angle));
			vec2 Hit;
			if(Collision()->IntersectLineTeleHook(DummyPos, DummyPos + Aim * HookLength, &Hit, nullptr) != TILE_SOLID)
				continue;
			if(distance(Hit, DummyPos) < 48.f || Hit.y > DummyPos.y - 24.f)
				continue;
			const float Score = dot(normalize(To), Aim) * 160.f - distance(Hit, Waypoint) * .3f;
			if(Score > BestScore) { BestScore = Score; BestAim = Aim; }
		}
		if(BestScore > -1e19f)
		{
			Out.m_TargetX = round_to_int(BestAim.x * 1000.f);
			Out.m_TargetY = round_to_int(BestAim.y * 1000.f);
			Hook = true;
		}
	}

	// Отпускаем хук, когда дотянулись до владельца или hook застрял
	if(HookState == HOOK_FLYING)
		Hook = true;
	if(HookState == HOOK_GRABBED)
		Hook = Dist > std::max(FollowR * .75f, 48.f) &&
			(pDummyCore->HookedPlayer() == OwnerCid || (pDummyCore->HookedPlayer() < 0 && To.y < -24.f && DummyVel.y < 1.f));
	if(HookState == HOOK_RETRACTED || (HookState >= HOOK_RETRACT_START && HookState <= HOOK_RETRACT_END))
		Hook = false;
	if(Dist <= std::max(FollowR, 24.f) && std::abs(DummyVel.x) > .75f)
		Dir = DummyVel.x > 0.f ? -1 : 1;

	Out.m_PlayerFlags = m_DummyInput.m_PlayerFlags;
	Out.m_WantedWeapon = m_DummyInput.m_WantedWeapon;
    if(Cache.m_Dummy==DummyCid && Cache.m_Owner==OwnerCid)
        Out.m_Fire=(Cache.m_Result.m_Fire+(Cache.m_Result.m_Fire&1))&INPUT_STATE_MASK;
	Out.m_Direction = Dir;
	Out.m_Hook = Hook ? 1 : 0;
	if(pNative && To.y < -24.f && std::abs(To.x) < 96.f)
		Jump = true;
	Out.m_Jump = Jump && (!pNative || !(pNative->Core()->m_Jumped & 1)) ? 1 : 0;
	FreezePrediction::SGuardOptions Safety;
	Safety.m_HookAssist = true;
	Safety.m_Kill = Safety.m_Tele = true;
	if(Rescuing)
	{
		Out.m_WantedWeapon = WEAPON_HAMMER + 1;
		const int PreviousFire = Cache.m_Dummy == DummyCid && Cache.m_Owner == OwnerCid &&
			InputTick > Cache.m_Tick && InputTick - Cache.m_Tick < SERVER_TICK_SPEED ? Cache.m_Result.m_Fire : Out.m_Fire;
		Out.m_Fire = (PreviousFire + (PreviousFire & 1)) & INPUT_STATE_MASK;
		const float HookLength = pNative ? float(pNative->Core()->m_Tuning.m_HookLength) : 380.f;
		if(Dist < HookLength && !Collision()->IntersectLineTeleHook(DummyPos, OwnerPos, nullptr, nullptr))
		{
			const vec2 Aim = OwnerPos - DummyPos;
			Out.m_TargetX = round_to_int(Aim.x);
			Out.m_TargetY = round_to_int(Aim.y);
			if(!Out.m_TargetX && !Out.m_TargetY) Out.m_TargetY = -1;
			Out.m_Hook = HookState == HOOK_IDLE || HookState == HOOK_FLYING ||
				(HookState == HOOK_GRABBED && pDummyCore->HookedPlayer() == OwnerCid);
			if(Dist < 63.f && pNative && pNative->CanCollide(OwnerCid) && !pNative->HammerHitDisabled() &&
				pNative->GetActiveWeapon() == WEAPON_HAMMER && pNative->GetReloadTimer() <= 0)
				Out.m_Fire = (Out.m_Fire + 1) & INPUT_STATE_MASK;
		}
	}
	FreezePrediction::Guard(m_RegularPredictedWorld, DummyCid, Out, Waypoint, Safety);
    MioCompanion::FilterOwnerHook(m_RegularPredictedWorld,DummyCid,OwnerCid,Out,g_Config.m_ClMioCompanionHookOwner,Rescuing);
    if(g_Config.m_ClMioDummyUnfreeze && pNative && pNativeOwner && pNative->GetWeaponGot(WEAPON_LASER) &&
        pNative->GetWeaponAmmo(WEAPON_LASER)!=0 && pNative->GetReloadTimer()==0 &&
        FreezePrediction::Frozen(*pNativeOwner) && !FreezePrediction::At(m_RegularPredictedWorld,OwnerCid,OwnerPos) &&
        !pNativeOwner->Core()->m_DeepFrozen && !pNativeOwner->Core()->m_LiveFrozen) {
        auto RescueInput=Out;
        if(pNative->Core()->m_HookState==HOOK_IDLE) RescueInput.m_Hook=0;
        if(auto Aim=MioWeaponAssists::FindRescue(m_RegularPredictedWorld,DummyCid,OwnerCid,RescueInput)) {
            Out.m_WantedWeapon=WEAPON_LASER+1;
            Out.m_Fire=(Out.m_Fire+(Out.m_Fire&1))&INPUT_STATE_MASK;
            if(pNative->GetActiveWeapon()==WEAPON_LASER) {
                const int Previous=Cache.m_Dummy==DummyCid && Cache.m_Owner==OwnerCid?Cache.m_Result.m_Fire:Out.m_Fire;
                Out.m_Fire=((Previous+(Previous&1))+1)&INPUT_STATE_MASK;
                Out.m_TargetX=round_to_int(Aim->x*1000.f); Out.m_TargetY=round_to_int(Aim->y*1000.f);
                // A fresh hook must not steal the laser's aim for this tick.
                Out.m_Hook=RescueInput.m_Hook;
            }
        }
    }

	Cache.m_Tick = InputTick;
	Cache.m_Dummy = DummyCid;
	Cache.m_Owner = OwnerCid;
	Cache.m_Follow = g_Config.m_ClZzCompanionFollowTiles;
    Cache.m_HookOwner = g_Config.m_ClMioCompanionHookOwner;
    Cache.m_Unfreeze = g_Config.m_ClMioDummyUnfreeze;
    Cache.m_TargetFreeze = pNativeOwner?pNativeOwner->m_FreezeTime:0; Cache.m_OwnerPos=OwnerPos;
    Cache.m_Weapon = pNative?pNative->GetActiveWeapon():-1; Cache.m_Reload = pNative?pNative->GetReloadTimer():-1;
	Cache.m_Result = Out;
	// Прицел не трогаем (кроме случая хука выше) — не мешаем ручному управлению
	return true;
}

// УБРАН ВЕСЬ ДЕБАГ-СПАМ
bool CGameClient::CompanionPyInferAction(int DummyIndex, const vec2 &DummyPos, const vec2 &DummyVel, const vec2 &Goal, int &OutAction)
{
    OutAction = -1;
    if(g_Config.m_ClZzCompanionPyInfer == 0)
        return false;

    // Быстрое кодирование тайлов - inline
    auto EncodeTile = [](int T) -> float {
        if(T == TILE_FREEZE || T == TILE_DFREEZE || T == TILE_LFREEZE)
            return 2.0f / 3.0f;
        if(T == TILE_DEATH)
            return 1.0f;
        if(T == TILE_SOLID || T == TILE_NOHOOK)
            return 1.0f / 3.0f;
        return 0.0f;
    };

    std::array<float, FENTBOT_OBS_DIM> Obs;
    const vec2 dd = Goal - DummyPos;
    Obs[0] = dd.x * 0.001f;
    Obs[1] = dd.y * 0.001f;
    Obs[2] = DummyVel.x * 0.001f;
    Obs[3] = DummyVel.y * 0.001f;
    
    const int W = Collision()->GetWidth();
    const int H = Collision()->GetHeight();
    const int Center = Collision()->GetPureMapIndex(DummyPos);
    int cx = Center >= 0 ? Center % W : 0;
    int cy = Center >= 0 ? Center / W : 0;
    const int MaxX = std::max(0, W - 1);
    const int MaxY = std::max(0, H - 1);
    
    int o = 4;
    for(int dy = -FENTBOT_GRID_R; dy <= FENTBOT_GRID_R; dy++)
    {
        const int ty = std::clamp(cy + dy, 0, MaxY) * W;
        for(int dx = -FENTBOT_GRID_R; dx <= FENTBOT_GRID_R; dx++)
        {
            const int Idx = ty + std::clamp(cx + dx, 0, MaxX);
            Obs[o++] = EncodeTile(Collision()->GetTileIndex(Idx));
            Obs[o++] = EncodeTile(Collision()->GetFrontTileIndex(Idx));
        }
    }

    // Игроки - упрощено, без сортировки если нет nearby
    const float Radius = (float)(FENTBOT_PLAYER_RADIUS_TILES * 32);
    const float R2 = Radius * Radius;
    const int LocalId = m_Snap.m_LocalClientId;
    
    struct SCand { float m_D2; int m_Id; };
    SCand aCands[FENTBOT_PLAYERS_K];
    int Num = 0;
    
    for(int i = 0; i < MAX_CLIENTS && Num < FENTBOT_PLAYERS_K; i++)
    {
        if(i == LocalId || !m_Snap.m_aCharacters[i].m_Active)
            continue;
        const vec2 d = m_aClients[i].m_RegularPredicted.m_Pos - DummyPos;
        const float d2 = dot(d, d);
        if(d2 < R2)
        {
            aCands[Num++] = {d2, i};
        }
    }
    // Сортируем только найденных
    for(int i = 0; i < Num - 1; i++)
        for(int j = i + 1; j < Num; j++)
            if(aCands[j].m_D2 < aCands[i].m_D2)
                std::swap(aCands[i], aCands[j]);
    
    for(int k = 0; k < FENTBOT_PLAYERS_K; k++)
    {
        if(k < Num)
        {
            const vec2 P = m_aClients[aCands[k].m_Id].m_RegularPredicted.m_Pos;
            const vec2 V = m_aClients[aCands[k].m_Id].m_RegularPredicted.m_Vel;
            const vec2 d = P - DummyPos;
            Obs[o++] = d.x * 0.001f;
            Obs[o++] = d.y * 0.001f;
            Obs[o++] = V.x * 0.001f;
            Obs[o++] = V.y * 0.001f;
        }
        else
        {
            Obs[o++] = 0.0f;
            Obs[o++] = 0.0f;
            Obs[o++] = 0.0f;
            Obs[o++] = 0.0f;
        }
    }

    NETADDR Addr;
    if(net_addr_from_str(&Addr, g_Config.m_ClZzCompanionPyAddr) != 0)
        return false;

    const int64_t Now = time_get();
    if(!m_CompanionPySock || !m_CompanionPyConnected)
    {
        if(m_CompanionPyLastConnectAttempt != 0 && Now - m_CompanionPyLastConnectAttempt < time_freq() / 2)
            return false;
        m_CompanionPyLastConnectAttempt = Now;

        if(m_CompanionPySock)
        {
            net_tcp_close(m_CompanionPySock);
            m_CompanionPySock = nullptr;
        }

        NETADDR Bind = NETADDR_ZEROED;
        Bind.type = Addr.type;
        m_CompanionPySock = net_tcp_create(Bind);
        if(!m_CompanionPySock)
            return false;

        if(net_tcp_connect_non_blocking(m_CompanionPySock, Addr) != 0)
        {
            net_tcp_close(m_CompanionPySock);
            m_CompanionPySock = nullptr;
            return false;
        }
        m_CompanionPyConnected = true;
    }

    static const char s_aMagic[8] = {'F','E','N','T','P','Y','0','1'};
    int32_t ObsDim = (int32_t)Obs.size();
    if(net_tcp_send(m_CompanionPySock, s_aMagic, 8) < 0 ||
        net_tcp_send(m_CompanionPySock, &ObsDim, 4) < 0 ||
        net_tcp_send(m_CompanionPySock, Obs.data(), (int)(Obs.size() * sizeof(float))) < 0)
    {
        net_tcp_close(m_CompanionPySock);
        m_CompanionPySock = nullptr;
        m_CompanionPyConnected = false;
        return false;
    }

    const int TimeoutMs = std::clamp(g_Config.m_ClZzCompanionPyTimeoutMs, 0, 50);
    if(TimeoutMs > 0)
        (void)net_socket_read_wait(m_CompanionPySock, std::chrono::milliseconds(TimeoutMs));

    int32_t Action = -1;
    if(net_tcp_recv(m_CompanionPySock, &Action, 4) != 4)
    {
        net_tcp_close(m_CompanionPySock);
        m_CompanionPySock = nullptr;
        m_CompanionPyConnected = false;
        return false;
    }

    if(Action < 0 || Action >= FENTBOT_ACTIONS)
        return false;
    OutAction = Action;
    return true;
}

// ОПТИМИЗИРОВАННЫЙ PATHFINDING - убран второй BFS, используется градиентный спуск
void CGameClient::FentBotUpdatePlan(int LocalId, int DummyIndex)
{
    if(!m_FentBotHasWaypoint)
        return;
    if(!m_Snap.m_pLocalCharacter)
        return;

    const int NowTick = Client()->GameTick(DummyIndex);
    if(!m_FentBotPlanDirty && m_FentBotPlanLastTick == NowTick)
        return;

    const vec2 LocalPos = m_aClients[LocalId].m_RegularPredicted.m_Pos;
    const vec2 GoalPos = m_FentBotWaypoint;
    const int W = Collision()->GetWidth();
    const int H = Collision()->GetHeight();
    if(W <= 0 || H <= 0)
        return;

    const int Total = W * H;
    const int StartIndex = Collision()->GetPureMapIndex(LocalPos);
    const int GoalIndex = Collision()->GetPureMapIndex(GoalPos);
    if(StartIndex < 0 || GoalIndex < 0)
    {
        m_FentBotGlobalPathLen = 0;
        m_FentBotHasSubgoal = false;
        m_FentBotPlanDirty = false;
        m_FentBotPlanLastTick = NowTick;
        return;
    }

    auto IsBlockedIndex = [&](int Index) -> bool {
        const int Tile = Collision()->GetTileIndex(Index);
        const int FTile = Collision()->GetFrontTileIndex(Index);
        return (Tile == TILE_SOLID || Tile == TILE_NOHOOK || Tile == TILE_DEATH || Tile == TILE_FREEZE || Tile == TILE_DFREEZE || Tile == TILE_LFREEZE ||
                FTile == TILE_SOLID || FTile == TILE_NOHOOK || FTile == TILE_DEATH || FTile == TILE_FREEZE || FTile == TILE_DFREEZE || FTile == TILE_LFREEZE);
    };
    auto IsGeomBlockedIndex = [&](int Index) -> bool {
        const int Tile = Collision()->GetTileIndex(Index);
        const int FTile = Collision()->GetFrontTileIndex(Index);
        return (Tile == TILE_SOLID || Tile == TILE_NOHOOK || FTile == TILE_SOLID || FTile == TILE_NOHOOK);
    };

    // Пересчитываем дистанции только если цель изменилась или размер карты
    if(!m_FentBotDistValid || m_FentBotDistW != W || m_FentBotDistH != H || m_FentBotDistGoalIndex != GoalIndex)
    {
        m_FentBotDistW = W;
        m_FentBotDistH = H;
        m_FentBotDistGoalIndex = GoalIndex;
        m_vFentBotDist.assign(Total, -1);
        
        // Плоский массив вместо priority_queue - в 3-5 раз быстрее
        struct SDNode { int16_t m_D; int32_t m_I; };
        static thread_local std::vector<SDNode> s_vNodes;
        s_vNodes.clear();
        s_vNodes.reserve(Total / 4);
        
        m_vFentBotDist[GoalIndex] = 0;
        s_vNodes.push_back({0, GoalIndex});
        
        const float HookLen = (float)m_aTuning[DummyIndex].m_HookLength;
        int StartFoundDist = -1;
        const int StopMargin = 1024;
        
        size_t NodeIdx = 0;
        while(NodeIdx < s_vNodes.size())
        {
            const SDNode CurN = s_vNodes[NodeIdx++];
            const int Cur = CurN.m_I;
            const int CurD = CurN.m_D;
            
            if(StartFoundDist >= 0 && CurD > StartFoundDist + StopMargin)
                break;
            if(Cur < 0 || Cur >= Total)
                continue;
            if(m_vFentBotDist[Cur] != CurD)
                continue;
            if(Cur == StartIndex)
                StartFoundDist = CurD;
            
            const int X = Cur % W;
            const int Y = Cur / W;
            const vec2 CurPos = Collision()->GetPos(Cur);
            
            // 4 направления вместо 8 для BFS (дистанция не точная, но для субгоала хватает)
            static const int aDx[4] = {1, -1, 0, 0};
            static const int aDy[4] = {0, 0, 1, -1};
            for(int k = 0; k < 4; k++)
            {
                const int Nx = X + aDx[k];
                const int Ny = Y + aDy[k];
                if(Nx < 0 || Ny < 0 || Nx >= W || Ny >= H)
                    continue;
                const int N = Ny * W + Nx;
                if(IsBlockedIndex(N))
                    continue;
                const int Nd = CurD + 1;
                if(m_vFentBotDist[N] == -1 || Nd < m_vFentBotDist[N])
                {
                    m_vFentBotDist[N] = Nd;
                    s_vNodes.push_back({(int16_t)Nd, N});
                }
            }
            
            // 8 направлений хука вместо 16
            static const int HOOK_DIRS = 8;
            for(int i = 0; i < HOOK_DIRS; i++)
            {
                const float Ang = (2.0f * pi) * ((float)i / (float)HOOK_DIRS);
                const vec2 Dir = vec2(cosf(Ang), sinf(Ang));
                vec2 HitPos;
                int TeleNr = 0;
                const int Hit = Collision()->IntersectLineTeleHook(CurPos, CurPos + Dir * HookLen, &HitPos, nullptr, &TeleNr);
                if(Hit == 0 || Hit == TILE_NOHOOK || Hit == TILE_TELEINHOOK)
                    continue;
                const vec2 DestPos = HitPos - Dir * 32.0f;
                const int DestIdx = Collision()->GetPureMapIndex(DestPos);
                if(DestIdx < 0 || DestIdx >= Total || IsBlockedIndex(DestIdx))
                    continue;
                const int Nd = CurD + 6;
                if(m_vFentBotDist[DestIdx] == -1 || Nd < m_vFentBotDist[DestIdx])
                {
                    m_vFentBotDist[DestIdx] = Nd;
                    s_vNodes.push_back({(int16_t)Nd, DestIdx});
                }
            }
        }
        m_FentBotDistValid = true;
    }

    if(IsBlockedIndex(StartIndex) || IsBlockedIndex(GoalIndex) || m_vFentBotDist[StartIndex] < 0)
    {
        m_FentBotGlobalPathLen = 0;
        m_FentBotHasSubgoal = false;
        m_FentBotPlanDirty = false;
        m_FentBotPlanLastTick = NowTick;
        return;
    }

    // ГРАДИЕНТНЫЙ СПУСК вместо второго BFS - ЭКОНОМИТ 50% ВРЕМЕНИ
    m_FentBotGlobalPathLen = 0;
    const int MaxPath = (int)m_aFentBotGlobalPath.size();
    
    int Cur = StartIndex;
    m_aFentBotGlobalPath[m_FentBotGlobalPathLen++] = Collision()->GetPos(Cur);
    
    static const int aDx[8] = {1, -1, 0, 0, 1, 1, -1, -1};
    static const int aDy[8] = {0, 0, 1, -1, 1, -1, 1, -1};
    
    for(int Step = 0; Step < MaxPath - 1 && Cur != GoalIndex; Step++)
    {
        const int X = Cur % W;
        const int Y = Cur / W;
        int BestN = -1;
        int BestD = m_vFentBotDist[Cur];
        
        for(int k = 0; k < 8; k++)
        {
            const int Nx = X + aDx[k];
            const int Ny = Y + aDy[k];
            if(Nx < 0 || Ny < 0 || Nx >= W || Ny >= H)
                continue;
            if(aDx[k] != 0 && aDy[k] != 0)
            {
                if(IsGeomBlockedIndex(Y * W + Nx) || IsGeomBlockedIndex(Ny * W + X))
                    continue;
            }
            const int N = Ny * W + Nx;
            const int Nd = m_vFentBotDist[N];
            if(Nd >= 0 && Nd < BestD)
            {
                BestD = Nd;
                BestN = N;
            }
        }
        
        if(BestN < 0)
            break;
        
        Cur = BestN;
        m_aFentBotGlobalPath[m_FentBotGlobalPathLen++] = Collision()->GetPos(Cur);
    }

    if(m_FentBotGlobalPathLen >= 2)
    {
        int Closest = 0;
        float ClosestD = 1e18f;
        for(int i = 0; i < m_FentBotGlobalPathLen; i++)
        {
            const float d = distance(LocalPos, m_aFentBotGlobalPath[i]);
            if(d < ClosestD)
            {
                ClosestD = d;
                Closest = i;
            }
        }

        constexpr float SUBGOAL_DIST = 96.0f;
        float Accum = 0.0f;
        int Ahead = std::clamp(Closest + 1, 1, m_FentBotGlobalPathLen - 1);
        for(int i = Closest + 1; i < m_FentBotGlobalPathLen; i++)
        {
            Accum += distance(m_aFentBotGlobalPath[i - 1], m_aFentBotGlobalPath[i]);
            Ahead = i;
            if(Accum >= SUBGOAL_DIST)
                break;
        }
        m_FentBotSubgoal = m_aFentBotGlobalPath[Ahead];
        m_FentBotHasSubgoal = true;
    }
    else
    {
        m_FentBotHasSubgoal = false;
    }

    m_FentBotPlanDirty = false;
    m_FentBotPlanLastTick = NowTick;
}

const char *CGameClient::NetVersion() const { return GAME_NETVERSION; }
const char *CGameClient::NetVersion7() const { return GAME_NETVERSION7; }
int CGameClient::DDNetVersion() const
{
    const auto *pProfile = MioIdentity::Profile(g_Config.m_ClZzSpoofIdentity);
    return pProfile ? pProfile->m_Version : DDNET_VERSION_NUMBER;
}
const char *CGameClient::DDNetVersionStr() const
{
    const auto *pProfile = MioIdentity::Profile(g_Config.m_ClZzSpoofIdentity);
    return pProfile ? pProfile->m_pVersion : m_aDDNetVersionStr;
}
int CGameClient::ClientVersion7() const { return CLIENT_VERSION7; }
const char *CGameClient::GetItemName(int Type) const { return m_NetObjHandler.GetObjName(Type); }

void CGameClient::OnConsoleInit()
{
        m_pEngine = Mio()->RequestInterface<IEngine>();
        m_pClient = Mio()->RequestInterface<IClient>();
        m_pTextRender = Mio()->RequestInterface<ITextRender>();
        m_pSound = Mio()->RequestInterface<ISound>();
        m_pConfigManager = Mio()->RequestInterface<IConfigManager>();
        m_pConfig = m_pConfigManager->Values();
        m_pInput = Mio()->RequestInterface<IInput>();
        m_pConsole = Mio()->RequestInterface<IConsole>();
        m_pStorage = Mio()->RequestInterface<IStorage>();
        m_pDemoPlayer = Mio()->RequestInterface<IDemoPlayer>();
        m_pServerBrowser = Mio()->RequestInterface<IServerBrowser>();
        m_pEditor = Mio()->RequestInterface<IEditor>();
        m_pFavorites = Mio()->RequestInterface<IFavorites>();
        m_pFriends = Mio()->RequestInterface<IFriends>();
        m_pFoes = Client()->Foes();
        m_pDiscord = Mio()->RequestInterface<IDiscord>();
#if defined(CONF_AUTOUPDATE)
        m_pUpdater = Mio()->RequestInterface<IUpdater>();
#endif
        m_pHttp = Mio()->RequestInterface<IHttp>();
        m_pMap = CreateMap();

        // make a list of all the systems, make sure to add them in the correct render order
        m_vpAll.insert(m_vpAll.end(), {&m_Skins,
                                              &m_Skins7,
                                              &m_CountryFlags,
                                              &m_MapImages,
                                              &m_Effects, // doesn't render anything, just updates effects
                                              &m_SkinProfiles, // TClient
                                              &m_Binds,
                                              &m_Binds.m_SpecialBinds,
                                              &m_Controls,
                                              &m_Camera,
                                              &m_Sounds,
                                              &m_Voting,
                                              &m_Particles, // doesn't render anything, just updates all the particles
                                              &m_RaceDemo,
                                              &m_Rainbow, // TClient
                                              &m_MapSounds,
                                              &m_Censor,
                                              &m_Background, // render instead of m_MapLayersBackground when g_Config.m_ClOverlayEntities == 100
                                              &m_MapLayersBackground, // first to render
                                              &m_BgDraw, // TClient
                                              &m_Particles.m_RenderTrail,
                                              &m_Particles.m_RenderTrailExtra,
                                              &m_Items,
                                              &m_Trails, // TClient
                                              &m_Translate, // TClient
                                              &m_Ghost,
                                              &m_TClient, // TClient (Must be before chat and players)
                                              &m_Players,
                                                  &m_MovingTilesBackground, // TClient
                                                  &m_MapLayersForeground,
                                                  &m_MovingTilesForeground, // TClient
                                              &m_Outlines,  // TClient
                                              &m_Mumble, // TClient
                                              &m_DiscordRpc, // Mio Discord Rich Presence
                                              &m_Pet, // TClient
                                              &m_Particles.m_RenderExplosions,
                                              &m_MioRender,
                                              &m_MioIrc,
                                              &m_NamePlates,
                                              &m_Particles.m_RenderExtra,
                                              &m_Particles.m_RenderGeneral,
                                              &m_FreezeBars,
                                              &m_DamageInd,
                                              &m_PlayerIndicator, // TClient
                                              &m_Mod, // TClient
                                              &m_CustomCommunities, // TClient
                                              &m_MusicSMTC,
                                              &m_Hud,
                                              &m_Spectator,
                                              &m_Emoticon,
                                              &m_BindChat, // TClient
                                              &m_BindWheel, // TClient
                                              &m_WarList, // TClient
                                              &m_StatusBar, // TClient
                                              &m_InfoMessages,
                                              &m_Chat,
                                              &m_Broadcast,
                                              &m_ImportantAlert,
                                              &m_DebugHud,
                                              &m_TouchControls,
                                              &m_Scoreboard,
                                              &m_Statboard,
                                              &m_Motd,
                                              &m_Menus,
                                              &m_MenuBackground,
                                              &m_ZZVisualEffects,
                                              &m_ZZGlobe,
                                              &m_ZZClickGui,
                                              &m_Tooltips,
                                              &m_Scripting, // TClient
                                              &m_KeyBinder,
                                              &m_GameConsole,
                                              });

        // build the input stack
        m_vpInput.insert(m_vpInput.end(), {&m_KeyBinder, // this will take over all input when we want to bind a key
                                                  &m_Binds.m_SpecialBinds,
                                                  &m_ZZVisualEffects,
                                                  &m_ZZClickGui,
                                                  &m_GameConsole,
                                                  &m_Chat, // chat has higher prio, due to that you can quit it by pressing esc
                                                  &m_Scoreboard,
                                                  &m_Motd, // for pressing esc to remove it
                                                  &m_Spectator,
                                                  &m_BindWheel, // TClient
                                                  &m_Emoticon,
                                                  &m_ImportantAlert,
                                                  &m_Menus,
                                                  &m_Controls,
                                                  &m_TouchControls,
                                                  &m_Binds});

        // initialize client data
        for(int ClientId = 0; ClientId < MAX_CLIENTS; ClientId++)
        {
                CClientData &Client = m_aClients[ClientId];
                Client.m_pGameClient = this;
                Client.m_ClientId = ClientId;
        }

        // add basic console commands
        Console()->Register("team", "i[team-id]", CFGFLAG_CLIENT, ConTeam, this, "Switch team");
        Console()->Register("mio_wfly_target", "ff[x y]", CFGFLAG_CLIENT, [](IConsole::IResult *pResult, void *pData) {
            auto *p = static_cast<CGameClient *>(pData);
            if(p->Client()->State() != IClient::STATE_ONLINE || !p->Client()->DummyConnected()) return;
            g_Config.m_ClZzWFlyEnabled = 1;
            p->m_WFlyViewActive = true;
            p->m_WFlyTargetPinned = true;
            p->m_WFlyCamPos = vec2(pResult->GetFloat(0), pResult->GetFloat(1));
        }, this, "Set WFly target in world coordinates (requires a connected dummy)");
        Console()->Register("help", "?s[command]", CFGFLAG_CLIENT, [](IConsole::IResult *pResult, void *pData) {
            auto *p = static_cast<CGameClient *>(pData);
            if(pResult->NumArguments())
            {
                const char *pName = pResult->GetString(0);
                const auto *pInfo = p->Console()->GetCommandInfo(pName, CFGFLAG_CLIENT, false);
                if(!pInfo || MioConsole::Legacy(pName)) { p->Console()->Print(IConsole::OUTPUT_LEVEL_STANDARD,"help","Unknown client command."); return; }
                char Line[1024];
                str_format(Line,sizeof(Line),"%s %s — %s",pInfo->Name(),pInfo->Params(),pInfo->Help());
                p->Console()->Print(IConsole::OUTPUT_LEVEL_STANDARD,"help",Line);
                return;
            }
            p->Console()->Print(IConsole::OUTPUT_LEVEL_STANDARD,"help","Mio " CLIENT_RELEASE_VERSION " — local commands use : in chat or the local console.");
            p->Console()->Print(IConsole::OUTPUT_LEVEL_STANDARD,"help",":help <command> — command usage; Tab completes client command names.");
            p->Console()->Print(IConsole::OUTPUT_LEVEL_STANDARD,"help",":cl_mio_freeze_edge 1 — FreezeEdge; :cl_mio_dodge_bot 1 — DodgeBot.");
            p->Console()->Print(IConsole::OUTPUT_LEVEL_STANDARD,"help","Open ClickGUI with your UI bind; Ctrl+F searches modules; RMB opens settings.");
        }, this, "Show client help, or help for a client command");
        Console()->Register("mio_weapon_status","",CFGFLAG_CLIENT,[](IConsole::IResult *,void *pData) {
            auto *p=static_cast<CGameClient *>(pData); const auto *pChar=p->m_Snap.m_pLocalCharacter;
            if(!pChar) return;
            char Buffer[192];
            str_format(Buffer,sizeof(Buffer),"server_tick=%d attack_tick=%d weapon=%d fire=%d x=%d y=%d menu=%d",p->Client()->GameTick(g_Config.m_ClDummy),pChar->m_AttackTick,pChar->m_Weapon,p->m_Controls.m_aInputData[g_Config.m_ClDummy].m_Fire,pChar->m_X,pChar->m_Y,p->m_Menus.IsActive());
            p->Console()->Print(IConsole::OUTPUT_LEVEL_STANDARD,"mio/weapon",Buffer);
        },this,"Inspect server-confirmed weapon attack snapshots");
        Console()->Register("mio_ping_status", "", CFGFLAG_CLIENT, [](IConsole::IResult *, void *pData) {
                auto *p = static_cast<CGameClient *>(pData);
                char Summary[256];
                int Dummies = 0;
                for(int Slot = 1; Slot <= MIO_DUMMY_LIMIT; ++Slot)
                    Dummies += p->Client()->DummyManagerState(Slot) == 2;
                str_format(Summary, sizeof(Summary), "fake_ping=%d target_ms=%d fake_lag=%d lag_ms=%d frame_ms=%.1f ai=%d api=%d dummies=%d",
                    g_Config.m_ClMioFakePing, g_Config.m_ClMioFakePingValue,
                    g_Config.m_ClMioFakeLag, g_Config.m_ClMioFakeLagMs,
                    p->Client()->FrameTimeAverage() * 1000.f, g_MioBots.m_SmartBlock, g_MioBots.m_ApiEnabled, Dummies);
                p->Console()->Print(IConsole::OUTPUT_LEVEL_STANDARD, "mio/ping", Summary);
                for(int Id = 0; Id < MAX_CLIENTS; ++Id)
                {
                        const auto *pInfo = p->m_Snap.m_apPlayerInfos[Id];
                        if(!pInfo) continue;
                        char Line[128];
                        str_format(Line, sizeof(Line), "id=%d local=%d ping=%d name=%s", Id, pInfo->m_Local, pInfo->m_Latency, p->m_aClients[Id].m_aName);
                        p->Console()->Print(IConsole::OUTPUT_LEVEL_STANDARD, "mio/ping", Line);
                } }, this, "Report server-supplied scoreboard latency for every player");
	Console()->Register("mio_wfly_reset_stats", "", CFGFLAG_CLIENT, [](IConsole::IResult *, void *pData) {
                auto *p = static_cast<CGameClient *>(pData);
                std::fill(std::begin(p->m_aFlyCorrectionSamples), std::end(p->m_aFlyCorrectionSamples), 0);
                std::fill(std::begin(p->m_aFlyCorrectionSum), std::end(p->m_aFlyCorrectionSum), 0.0);
                std::fill(std::begin(p->m_aFlyCorrectionMax), std::end(p->m_aFlyCorrectionMax), 0.f); }, this, "Reset WFly prediction correction counters");
	Console()->Register("mio_wfly_status", "", CFGFLAG_CLIENT, [](IConsole::IResult *, void *pData) {
            auto *p = static_cast<CGameClient *>(pData);
            char aBuf[256];
            str_format(aBuf, sizeof(aBuf), "enabled=%d active=%d target=%.1f,%.1f direction=%d", g_Config.m_ClZzWFlyEnabled, p->m_WFlyViewActive, p->m_WFlyCamPos.x, p->m_WFlyCamPos.y, p->m_WFlyLastFlyDir);
            p->Console()->Print(IConsole::OUTPUT_LEVEL_STANDARD, "mio/wfly", aBuf);
            const auto &Fly = p->m_WFlyController.Result();
            str_format(aBuf, sizeof(aBuf), "technique=%s candidates=%d solve-ms=%.2f unavailable=%d cost=%.1f upper=%d setup=%d aled=%d", CMioFlyController::Name(Fly.m_Technique), Fly.m_Candidates, Fly.m_Milliseconds, Fly.m_Unavailable, Fly.m_Cost, Fly.m_UpperId, Fly.m_SettingUp, Fly.m_AledStage);
            p->Console()->Print(IConsole::OUTPUT_LEVEL_STANDARD, "mio/wfly", aBuf);
            for(int Role = 0; Role < 2; ++Role)
            {
                const int Id = Role ? p->m_aLocalIds[!g_Config.m_ClDummy] : p->m_Snap.m_LocalClientId;
                CCharacter *pChar = Id >= 0 ? p->m_RegularPredictedWorld.GetCharacterById(Id) : nullptr;
                if(!pChar) continue;
                const auto *pCore = pChar->Core();
                str_format(aBuf, sizeof(aBuf), "role=%d id=%d pos=%.1f,%.1f vel=%.2f,%.2f frozen=%d hook=%d reload=%d hook-state=%d order=%d deep=%d jet=%d weapon=%d fire=%d", Role, Id, pCore->m_Pos.x, pCore->m_Pos.y, pCore->m_Vel.x, pCore->m_Vel.y, pChar->m_FreezeTime, pCore->HookedPlayer(), pChar->GetReloadTimer(), pCore->m_HookState, pChar->GetStrongWeakId(), pCore->m_DeepFrozen, pCore->m_Jetpack, pCore->m_ActiveWeapon, pCore->m_Input.m_Fire);
                p->Console()->Print(IConsole::OUTPUT_LEVEL_STANDARD, "mio/wfly", aBuf);
		str_format(aBuf, sizeof(aBuf), "role=%d render-offset=%.2f state-tick=%d input-tick=%d", Role, distance(p->m_aClients[Id].m_Predicted.m_Pos, pCore->m_Pos), p->m_RegularPredictedWorld.m_GameTick, p->Client()->PredGameTick(g_Config.m_ClDummy));
		p->Console()->Print(IConsole::OUTPUT_LEVEL_STANDARD, "mio/wfly", aBuf);
		str_format(aBuf, sizeof(aBuf), "role=%d predicted=%d weapons=%d fast-ms=%d corrections=%d mean=%.2f peak=%.2f", Role,
			p->m_aClients[Id].m_IsPredictedLocal, p->m_RegularPredictedWorld.m_WorldConfig.m_PredictWeapons, p->ManualFastInputAmount(),
			p->m_aFlyCorrectionSamples[Role], p->m_aFlyCorrectionSum[Role] / std::max(1, p->m_aFlyCorrectionSamples[Role]), p->m_aFlyCorrectionMax[Role]);
		p->Console()->Print(IConsole::OUTPUT_LEVEL_STANDARD, "mio/wfly", aBuf);
		str_format(aBuf, sizeof(aBuf), "role=%d display=%.2f,%.2f smoothing=%.2f time=%lld", Role, p->m_aClients[Id].m_RenderPos.x,
			p->m_aClients[Id].m_RenderPos.y, length(p->m_aFlyRenderOffset[g_Config.m_ClDummy ^ Role]), (long long)time_get());
		p->Console()->Print(IConsole::OUTPUT_LEVEL_STANDARD, "mio/wfly", aBuf);
	    }
	    if(g_Config.m_ClMioChainFly)
		    for(int Slot = 1; Slot <= MIO_DUMMY_LIMIT; ++Slot)
		    {
			    const int Id = p->Client()->DummyManagerClientId(Slot);
			    const auto *pC = p->m_RegularPredictedWorld.GetCharacterById(Id);
			    if(!pC)
				    continue;
			    const auto *pCore = pC->Core();
			    str_format(aBuf, sizeof(aBuf), "chain-slot=%d id=%d pos=%.1f,%.1f hooked=%d hook-state=%d frozen=%d", Slot, Id, pCore->m_Pos.x, pCore->m_Pos.y, pCore->HookedPlayer(), pCore->m_HookState, pC->m_FreezeTime);
			    p->Console()->Print(IConsole::OUTPUT_LEVEL_STANDARD, "mio/wfly", aBuf);
		    } }, this, "Report active WFly pair and owned chain for diagnostics");
	Console()->Register("kill", "", CFGFLAG_CLIENT, ConKill, this, "Kill yourself to restart");
	Console()->Register("ready_change", "", CFGFLAG_CLIENT, ConReadyChange7, this, "Change ready state (0.7 only)");
        Console()->Register("zz_fentbot_plan", "", CFGFLAG_CLIENT, ConZzFentBotPlan, this, "MioClient: recalculate FentBot global plan");
        Console()->Register("zz_fentbot_export_dataset", "?i[episodes] ?i[steps] ?r[filename]", CFGFLAG_CLIENT, ConZzFentBotExportDataset, this, "MioClient: export FentBot dataset (jsonl) using local simulation");
        Console()->Register("zz_fentbot_record_start", "?r[filename]", CFGFLAG_CLIENT, ConZzFentBotRecordStart, this, "MioClient: start recording live gameplay to FentBot BC dataset");
        Console()->Register("zz_fentbot_record_stop", "", CFGFLAG_CLIENT, ConZzFentBotRecordStop, this, "MioClient: stop recording live gameplay");
        Console()->Register("zz_fentbot_clip_start", "?r[tag]", CFGFLAG_CLIENT, ConZzFentBotClipStart, this, "MioClient: start recording a clip/trick to FentBot BC dataset");
        Console()->Register("zz_fentbot_clip_stop", "", CFGFLAG_CLIENT, ConZzFentBotClipStop, this, "MioClient: stop recording clip/trick");
        Console()->Register("zz_fentbot_saveplr_start", "?r[tag]", CFGFLAG_CLIENT, ConZzFentBotSavePlrStart, this, "MioClient: start recording save-player/rescue gameplay to FentBot BC dataset");
        Console()->Register("zz_fentbot_saveplr_stop", "", CFGFLAG_CLIENT, ConZzFentBotSavePlrStop, this, "MioClient: stop recording save-player/rescue");
        Console()->Register("zz_fentbot_save_10sec", "?r[tag]", CFGFLAG_CLIENT, ConZzFentBotSave10Sec, this, "MioClient: save last 10 seconds as a BC dataset clip");
        Console()->Register("zz_fentbot_bc_infer", "i[on]", CFGFLAG_CLIENT, ConZzFentBotBcInfer, this, "MioClient: enable/disable BC inference (embedded model)");
        Console()->Register("zz_fentbot_bc_train", "r[file] ?i[epochs]", CFGFLAG_CLIENT, ConZzFentBotBcTrain, this, "MioClient: train BC model from recorded dataset");
        Console()->Register("zz_fentbot_load_model", "r[file]", CFGFLAG_CLIENT, ConZzFentBotLoadModel, this, "MioClient: load PPO/BC model from save dir");
        Console()->Register("zz_fentbot_save_model", "r[file]", CFGFLAG_CLIENT, ConZzFentBotSaveModel, this, "MioClient: save PPO/BC model to save dir");
        Console()->Register("zz_fentbot_train_start", "", CFGFLAG_CLIENT, ConZzFentBotTrainStart, this, "MioClient: start in-client training (needs waypoint)");
        Console()->Register("zz_fentbot_train_stop", "", CFGFLAG_CLIENT, ConZzFentBotTrainStop, this, "MioClient: stop in-client training");
        Console()->Register("zz_ai_mode", "?i[mode]", CFGFLAG_CLIENT, ConZzAiMode, this, "MioClient AI quick mode: 0=off 1=fentbot 2=python 3=bc 4=companion 5=kog");
        Console()->Register("zz_ai", "?i[mode]", CFGFLAG_CLIENT, ConZzAiMode, this, "MioClient AI quick mode alias (supports mode 5=kog)");
        if(!m_pKoGAIController)
                m_pKoGAIController = std::make_unique<CKoGAIController>(this);
        m_pKoGAIController->OnConsoleInit();

        // register game commands to allow the client prediction to load settings from the map
        Console()->Register("tune", "s[tuning] ?f[value]", CFGFLAG_GAME, ConTuneParam, this, "Tune variable to value");
        Console()->Register("tune_zone", "i[zone] s[tuning] f[value]", CFGFLAG_GAME, ConTuneZone, this, "Tune in zone a variable to value");
        Console()->Register("mapbug", "s[mapbug]", CFGFLAG_GAME, ConMapbug, this, "Enable map compatibility mode using the specified bug (example: grenade-doubleexplosion@ddnet.tw)");

        for(auto &pComponent : m_vpAll)
                pComponent->OnInterfacesInit(this);

        m_LocalServer.OnInterfacesInit(this);

        // let all the other components register their console commands
        for(auto &pComponent : m_vpAll)
                pComponent->OnConsoleInit();

        Console()->Chain("cl_languagefile", ConchainLanguageUpdate, this);

        Console()->Chain("player_name", ConchainSpecialInfoupdate, this);
        Console()->Chain("player_clan", ConchainSpecialInfoupdate, this);
        Console()->Chain("player_country", ConchainSpecialInfoupdate, this);
        Console()->Chain("player_use_custom_color", ConchainSpecialInfoupdate, this);
        Console()->Chain("player_color_body", ConchainSpecialInfoupdate, this);
        Console()->Chain("player_color_feet", ConchainSpecialInfoupdate, this);
        Console()->Chain("player_skin", ConchainSpecialInfoupdate, this);

        Console()->Chain("player7_skin", ConchainSpecialInfoupdate, this);
        Console()->Chain("player7_skin_body", ConchainSpecialInfoupdate, this);
        Console()->Chain("player7_skin_marking", ConchainSpecialInfoupdate, this);
        Console()->Chain("player7_skin_decoration", ConchainSpecialInfoupdate, this);
        Console()->Chain("player7_skin_hands", ConchainSpecialInfoupdate, this);
        Console()->Chain("player7_skin_feet", ConchainSpecialInfoupdate, this);
        Console()->Chain("player7_skin_eyes", ConchainSpecialInfoupdate, this);
        Console()->Chain("player7_color_body", ConchainSpecialInfoupdate, this);
        Console()->Chain("player7_color_marking", ConchainSpecialInfoupdate, this);
        Console()->Chain("player7_color_decoration", ConchainSpecialInfoupdate, this);
        Console()->Chain("player7_color_hands", ConchainSpecialInfoupdate, this);
        Console()->Chain("player7_color_feet", ConchainSpecialInfoupdate, this);
        Console()->Chain("player7_color_eyes", ConchainSpecialInfoupdate, this);
        Console()->Chain("player7_use_custom_color_body", ConchainSpecialInfoupdate, this);
        Console()->Chain("player7_use_custom_color_marking", ConchainSpecialInfoupdate, this);
        Console()->Chain("player7_use_custom_color_decoration", ConchainSpecialInfoupdate, this);
        Console()->Chain("player7_use_custom_color_hands", ConchainSpecialInfoupdate, this);
        Console()->Chain("player7_use_custom_color_feet", ConchainSpecialInfoupdate, this);
        Console()->Chain("player7_use_custom_color_eyes", ConchainSpecialInfoupdate, this);

        Console()->Chain("dummy_name", ConchainSpecialDummyInfoupdate, this);
        Console()->Chain("dummy_clan", ConchainSpecialDummyInfoupdate, this);
        Console()->Chain("dummy_country", ConchainSpecialDummyInfoupdate, this);
        Console()->Chain("dummy_use_custom_color", ConchainSpecialDummyInfoupdate, this);
        Console()->Chain("dummy_color_body", ConchainSpecialDummyInfoupdate, this);
        Console()->Chain("dummy_color_feet", ConchainSpecialDummyInfoupdate, this);
        Console()->Chain("dummy_skin", ConchainSpecialDummyInfoupdate, this);

        Console()->Chain("dummy7_skin", ConchainSpecialDummyInfoupdate, this);
        Console()->Chain("dummy7_skin_body", ConchainSpecialDummyInfoupdate, this);
        Console()->Chain("dummy7_skin_marking", ConchainSpecialDummyInfoupdate, this);
        Console()->Chain("dummy7_skin_decoration", ConchainSpecialDummyInfoupdate, this);
        Console()->Chain("dummy7_skin_hands", ConchainSpecialDummyInfoupdate, this);
        Console()->Chain("dummy7_skin_feet", ConchainSpecialDummyInfoupdate, this);
        Console()->Chain("dummy7_skin_eyes", ConchainSpecialDummyInfoupdate, this);
        Console()->Chain("dummy7_color_body", ConchainSpecialDummyInfoupdate, this);
        Console()->Chain("dummy7_color_marking", ConchainSpecialDummyInfoupdate, this);
        Console()->Chain("dummy7_color_decoration", ConchainSpecialDummyInfoupdate, this);
        Console()->Chain("dummy7_color_hands", ConchainSpecialDummyInfoupdate, this);
        Console()->Chain("dummy7_color_feet", ConchainSpecialDummyInfoupdate, this);
        Console()->Chain("dummy7_color_eyes", ConchainSpecialDummyInfoupdate, this);
        Console()->Chain("dummy7_use_custom_color_body", ConchainSpecialDummyInfoupdate, this);
        Console()->Chain("dummy7_use_custom_color_marking", ConchainSpecialDummyInfoupdate, this);
        Console()->Chain("dummy7_use_custom_color_decoration", ConchainSpecialDummyInfoupdate, this);
        Console()->Chain("dummy7_use_custom_color_hands", ConchainSpecialDummyInfoupdate, this);
        Console()->Chain("dummy7_use_custom_color_feet", ConchainSpecialDummyInfoupdate, this);
        Console()->Chain("dummy7_use_custom_color_eyes", ConchainSpecialDummyInfoupdate, this);

        Console()->Chain("cl_skin_download_url", ConchainRefreshSkins, this);
        Console()->Chain("cl_skin_community_download_url", ConchainRefreshSkins, this);
        Console()->Chain("cl_skin_prefix", ConchainRefreshSkins, this);
        Console()->Chain("cl_download_skins", ConchainRefreshSkins, this);
        Console()->Chain("cl_download_community_skins", ConchainRefreshSkins, this);
        Console()->Chain("cl_vanilla_skins_only", ConchainRefreshSkins, this);
        Console()->Chain("events", ConchainRefreshEventSkins, this);

        Console()->Chain("cl_dummy", ConchainSpecialDummy, this);

        Console()->Chain("cl_menu_map", ConchainMenuMap, this);
}

static void GenerateTimeoutCode(char *pTimeoutCode)
{
        if(pTimeoutCode[0] == '\0' || str_comp(pTimeoutCode, "hGuEYnfxicsXGwFq") == 0)
        {
                for(unsigned int i = 0; i < 16; i++)
                {
                        if(rand() % 2)
                                pTimeoutCode[i] = (char)((rand() % ('z' - 'a' + 1)) + 'a');
                        else
                                pTimeoutCode[i] = (char)((rand() % ('Z' - 'A' + 1)) + 'A');
                }
        }
}

void CGameClient::InitializeLanguage()
{
        // set the language
        g_Localization.LoadIndexfile(Storage(), Console());
        if(g_Config.m_ClShowWelcome)
                g_Localization.SelectDefaultLanguage(Console(), g_Config.m_ClLanguagefile, sizeof(g_Config.m_ClLanguagefile));
        g_Localization.Load(g_Config.m_ClLanguagefile, Storage(), Console());

        // TClient
        char aBuf[512];
        str_format(aBuf, sizeof(aBuf), "tclient/%s", g_Config.m_ClLanguagefile);
        g_Localization.Load(aBuf, Storage(), Console(), false);
}

void CGameClient::ForceUpdateConsoleRemoteCompletionSuggestions()
{
        m_GameConsole.ForceUpdateRemoteCompletionSuggestions();
}

void CGameClient::OnInit()
{
        // The visible Bloom switch is authoritative, including saved OFF values.
        g_Config.m_ClMioRenderBloom = 0;
        // Apply the new freeze defaults once to profiles from the deep-only release.
        // Subsequent user choices are preserved.
        if(g_Config.m_ClMioRenderRevision < 1)
        {
                g_Config.m_ClMioStormTrigger = 1;
                g_Config.m_ClMioScanOnFreeze = 1;
                g_Config.m_ClMioRenderRevision = 1;
        }
        const int64_t OnInitStart = time_get();

        // AI and FentBot were removed from the public client. Clear persisted values
        // before any component can schedule training, inference or automated input.
        g_Config.m_ClZzFentBotEnabled = 0;
        g_Config.m_ClZzFentBotAiInfer = 0;
        g_Config.m_ClZzFentBotPyInfer = 0;
        g_Config.m_ClZzFentBotTrain = 0;
        g_Config.m_ClZzFentBotAutoRecord = 0;
        g_Config.m_ClZzCompanionEnabled = 0;
        g_Config.m_ClZzCompanionPyInfer = 0;
        g_Config.m_ClZzKogAiEnabled = 0;

        Client()->SetLoadingCallback([this](IClient::ELoadingCallbackDetail Detail) {
                const char *pTitle;
                if(Detail == IClient::LOADING_CALLBACK_DETAIL_DEMO || DemoPlayer()->IsPlaying())
                {
                        pTitle = Localize("Preparing demo playback");
                }
                else
                {
                        pTitle = Localize("Connected");
                }

                const char *pMessage;
                switch(Detail)
                {
                case IClient::LOADING_CALLBACK_DETAIL_MAP:
                        pMessage = Localize("Loading map file from storage");
                        break;
                case IClient::LOADING_CALLBACK_DETAIL_DEMO:
                        pMessage = Localize("Loading demo file from storage");
                        break;
                default:
                        dbg_assert_failed("Invalid callback loading detail");
                }
                m_Menus.RenderLoading(pTitle, pMessage, 0);
        });

        m_pGraphics = Mio()->RequestInterface<IGraphics>();

        // propagate pointers
        m_UI.Init(Mio());
        m_RenderTools.Init(Graphics(), TextRender(), this); // TClient
        m_RenderMap.Init(Graphics(), TextRender());

        if(GIT_SHORTREV_HASH)
        {
                str_copy(m_aDDNetVersionStr, DDNET_VERSION_STR, sizeof(m_aDDNetVersionStr));
        }
        else
        {
                str_copy(m_aDDNetVersionStr, DDNET_VERSION_STR, sizeof(m_aDDNetVersionStr));
        }

        // TODO: this should be different
        // setup item sizes
        for(int i = 0; i < NUM_NETOBJTYPES; i++)
                Client()->SnapSetStaticsize(i, m_NetObjHandler.GetObjSize(i));
        // HACK: only set static size for items, which were available in the first 0.7 release
        // so new items don't break the snapshot delta
        static const int OLD_NUM_NETOBJTYPES = 23;
        for(int i = 0; i < OLD_NUM_NETOBJTYPES; i++)
                Client()->SnapSetStaticsize7(i, m_NetObjHandler7.GetObjSize(i));

        if(!TextRender()->LoadFonts())
        {
                Client()->AddWarning(SWarning(Localize("Some fonts could not be loaded. Check the local console for details.")));
        }
        TextRender()->SetFontLanguageVariant(g_Config.m_ClLanguagefile);

        // update and swap after font loading, they are quite huge
        Client()->UpdateAndSwap();

        const char *pLoadingDDNetCaption = "Loading Mio Client";
        const char *pLoadingMessageComponents = Localize("Loading client components");
        const char *pLoadingMessageComponentsSpecial = Localize("Loading client components");
        char aLoadingMessage[256];

        // init all components
        int SkippedComps = 1;
        int CompCounter = 1;
        const int NumComponents = ComponentCount();
        for(int i = NumComponents - 1; i >= 0; --i)
        {
                m_vpAll[i]->OnInit();
                // try to render a frame after each component, also flushes GPU uploads
                if(m_Menus.IsInit())
                {
                        str_format(aLoadingMessage, std::size(aLoadingMessage), "%s [%d/%d]", CompCounter == NumComponents ? pLoadingMessageComponentsSpecial : pLoadingMessageComponents, CompCounter, NumComponents);
                        m_Menus.RenderLoading(pLoadingDDNetCaption, aLoadingMessage, SkippedComps);
                        SkippedComps = 1;
                }
                else
                {
                        ++SkippedComps;
                }
                ++CompCounter;
        }

        m_GameSkinLoaded = false;
        m_ParticlesSkinLoaded = false;
        m_EmoticonsSkinLoaded = false;
        m_HudSkinLoaded = false;

        // setup load amount, load textures
        const char *pLoadingMessageAssets = Localize("Loading client assets");
        for(int i = 0; i < g_pData->m_NumImages; i++)
        {
                if(i == IMAGE_GAME)
                        LoadGameSkin(g_Config.m_ClAssetGame);
                else if(i == IMAGE_EMOTICONS)
                        LoadEmoticonsSkin(g_Config.m_ClAssetEmoticons);
                else if(i == IMAGE_PARTICLES)
                        LoadParticlesSkin(g_Config.m_ClAssetParticles);
                else if(i == IMAGE_HUD)
                        LoadHudSkin(g_Config.m_ClAssetHud);
                else if(i == IMAGE_EXTRAS)
                        LoadExtrasSkin(g_Config.m_ClAssetExtras);
                else if(i == IMAGE_CURSOR)
                {
                        CImageInfo CursorImage;
                        if(Graphics()->LoadPng(CursorImage, g_pData->m_aImages[i].m_pFilename, IStorage::TYPE_ALL) && CursorImage.m_Format == CImageInfo::FORMAT_RGBA)
                        {
                                const SZZThemePalette Palette = GetZZThemePalette(g_Config.m_ClZzTheme, color_cast<ColorRGBA>(ColorHSLA(g_Config.m_UiColor, true)));
                                const ColorRGBA CursorAccent = ZZThemeLerp(Palette.m_Accent, ColorRGBA(1.0f, 1.0f, 1.0f, 1.0f), 0.18f);
                                ZzRecolorCursorPixels(CursorImage, 0, 0, CursorImage.m_Width, CursorImage.m_Height, CursorAccent);
                                g_pData->m_aImages[i].m_Id = Graphics()->LoadTextureRawMove(CursorImage, 0, "zz-theme-ui-cursor");
                        }
                        else
                        {
                                CursorImage.Free();
                                g_pData->m_aImages[i].m_Id = Graphics()->LoadTexture(g_pData->m_aImages[i].m_pFilename, IStorage::TYPE_ALL);
                        }
                }
                else if(g_pData->m_aImages[i].m_pFilename[0] == '\0') // handle special null image without filename
                        g_pData->m_aImages[i].m_Id = IGraphics::CTextureHandle();
                else
                        g_pData->m_aImages[i].m_Id = Graphics()->LoadTexture(g_pData->m_aImages[i].m_pFilename, IStorage::TYPE_ALL);
                m_Menus.RenderLoading(pLoadingDDNetCaption, pLoadingMessageAssets, 1);
        }

        m_GameWorld.Init(Collision(), m_aTuningList, &m_MapBugs);
        OnReset();

        // Set free binds to DDRace binds if it's active
        m_Binds.SetDDRaceBinds(true);

        GenerateTimeoutCode(g_Config.m_ClTimeoutCode);
        GenerateTimeoutCode(g_Config.m_ClDummyTimeoutCode);

        // Aggressively try to grab window again since some Windows users report
        // window not being focused after starting client.
        Graphics()->SetWindowGrab(true);

        CChecksumData *pChecksum = Client()->ChecksumData();
        pChecksum->m_SizeofGameClient = sizeof(*this);
        pChecksum->m_NumComponents = m_vpAll.size();
        for(size_t i = 0; i < m_vpAll.size(); i++)
        {
                if(i >= std::size(pChecksum->m_aComponentsChecksum))
                {
                        break;
                }
                int Size = m_vpAll[i]->Sizeof();
                pChecksum->m_aComponentsChecksum[i] = Size;
        }

    m_Menus.FinishLoading();

    // --- ДОБАВЛЕННЫЙ КОД: Окно с сообщением о версии ---
    char aVersionMsg[256];
    str_copy(aVersionMsg, UI_CLIENT_NAME " " MIO_EDITION_NAME " version v" UI_CLIENT_RELEASE_VERSION);

    // Добавляем предупреждение, оно автоматически всплывет с кнопкой OK
    Client()->AddWarning(SWarning(aVersionMsg));
    // --- КОНЕЦ ДОБАВЛЕННОГО КОДА ---

    log_trace("gameclient", "initialization finished after %.2fms", (time_get() - OnInitStart) * 1000.0f / (float)time_freq());
}


// ── Laser unfreeze — predictive laser self-unfreeze ────────────
// Laser unfreeze — predictive laser self-unfreeze.
//
// PHASE 1 (trigger): predict next `trigger_ticks` ticks without laser.
//   If character becomes frozen → activate raycast phase.
//   If character is ALREADY frozen → skip entirely (don't fire).
//
// PHASE 2 (raycast): for each angle in FOV/Angles:
//   - Create a fresh FutureWorld copy
//   - Spawn a CLaser at current pos, aimed at the test angle
//   - Predict `ticks` ticks, tracking ALL bounce positions
//   - Score: tick count when character unfreezes (lower = better)
//   - If never unfreezes → score = INT_MAX (skip)
//
// PHASE 3 (execute): if best candidate found (score < INT_MAX):
//   - Switch to laser weapon (m_WantedWeapon = 5)
//   - Set aim to FIRST BOUNCE POSITION (world coords → screen offset)
//   - Silent mode: set m_LaserUnfreezeAimActive instead of SetMousePos
//   - Show attempt: store full laser path for rendering
//   - Fire (m_Fire parity press)

void CGameClient::UpdateLaserUnfreeze()
{
    static bool s_WasFiring = false;
    static int s_ThrottleCounter = 0;

    int Dummy = g_Config.m_ClDummy;
    CNetObj_PlayerInput *pInput = &m_Controls.m_aInputData[Dummy];

    if(!g_Config.m_ClZzLaserUnfreeze)
    {
        if(s_WasFiring)
        {
            if((pInput->m_Fire & 1) != 0)
                pInput->m_Fire = (pInput->m_Fire + 1) & ~1;
            s_WasFiring = false;
        }
        s_ThrottleCounter = 0;
        return;
    }

    // УМЕНЬШЕН ТРОТТЛ С 5 ДО 2 ДЛЯ МГНОВЕННОЙ РЕАКЦИИ!
    constexpr int THROTTLE_PHASE1 = 2; 
    static bool s_HeldWillFreeze = false;

    s_ThrottleCounter++;
    if(s_ThrottleCounter < THROTTLE_PHASE1)
    {
        if(!s_HeldWillFreeze && s_WasFiring)
        {
            if((pInput->m_Fire & 1) != 0)
                pInput->m_Fire = (pInput->m_Fire + 1) & ~1;
            s_WasFiring = false;
        }
        if(!s_HeldWillFreeze)
            return;
    }
    else
    {
        s_ThrottleCounter = 0;
    }

    if(!m_Snap.m_pLocalCharacter)
        return;

    int LocalID = m_Snap.m_LocalClientId;
    if(LocalID < 0)
        return;

    CCharacter *pPredChar = m_PredictedWorld.GetCharacterById(LocalID);
    if(!pPredChar)
        return;

    // ── SKIP if already frozen ───────────────────────────────────
    if(pPredChar->m_FreezeTime > 0 || pPredChar->Core()->m_DeepFrozen)
    {
        if(s_WasFiring)
        {
            if((pInput->m_Fire & 1) != 0)
                pInput->m_Fire = (pInput->m_Fire + 1) & ~1;
            s_WasFiring = false;
        }
        s_HeldWillFreeze = false;
        return;
    }

    // ── PHASE 1: trigger prediction ──────────────────────────────
    bool willFreeze = s_HeldWillFreeze;
    if(s_ThrottleCounter == 0)
    {
        int triggerTicks = g_Config.m_ClZzLaserUnfreezeTriggerTicks;
        if(triggerTicks < 1) triggerTicks = 1;
        if(triggerTicks > 5) triggerTicks = 5;

        willFreeze = false;

        {
            CGameWorld TriggerWorld;
            TriggerWorld.CopyWorld(&m_PredictedWorld);

            for(int i = 0; i < MAX_CLIENTS; i++)
            {
                if(i == LocalID) continue;
                if(CCharacter *pChar = TriggerWorld.GetCharacterById(i))
                    delete pChar;
            }

            CCharacter *pTriggerChar = TriggerWorld.GetCharacterById(LocalID);
            if(!pTriggerChar) return;

            CNetObj_PlayerInput TriggerInput = pTriggerChar->Core()->m_Input;
            int StartTick = TriggerWorld.GameTick();

            for(int t = 0; t < triggerTicks; t++)
            {
                pTriggerChar->OnDirectInput(&TriggerInput);
                TriggerWorld.m_GameTick = StartTick + t + 1;
                pTriggerChar->OnPredictedInput(&TriggerInput);
                TriggerWorld.Tick();

                if(!TriggerWorld.GetCharacterById(LocalID)) break;

                if(pTriggerChar->m_FreezeTime > 0)
                {
                    willFreeze = true;
                    break;
                }
            }
        }
        s_HeldWillFreeze = willFreeze;
    }

    if(!willFreeze)
    {
        if(s_WasFiring)
        {
            if((pInput->m_Fire & 1) != 0)
                pInput->m_Fire = (pInput->m_Fire + 1) & ~1;
            s_WasFiring = false;
        }
        return;
    }

    // ── PHASE 2: raycast — find best angle ───────────────────────
    int fov = g_Config.m_ClZzLaserUnfreezeFov;
    int numAngles = g_Config.m_ClZzLaserUnfreezeAngles;
    int simTicks = g_Config.m_ClZzLaserUnfreezeTicks;

    if(fov < 5) fov = 5;
    if(fov > 360) fov = 360;
    if(numAngles < 1) numAngles = 1;
    if(numAngles > 144) numAngles = 144;
    if(simTicks < 1) simTicks = 1;
    if(simTicks > 50) simTicks = 50;

    vec2 curAim = m_Controls.m_aMousePos[Dummy];
    float curAngle = 0.0f;
    if(length(curAim) > 0.001f)
        curAngle = atan2f(curAim.y, curAim.x);

    float laserReach = pPredChar->Core()->m_Tuning.m_LaserReach;
    if(laserReach <= 0.0f)
        laserReach = 800.0f;

    vec2 myPos = pPredChar->m_Pos;

    float halfFovRad = (fov * 0.5f) * (pi / 180.0f);
    float angleStep = (numAngles > 1) ? (2.0f * halfFovRad) / (numAngles - 1) : 0.0f;
    float startAngle = curAngle - halfFovRad;

    int bestScore = INT_MAX;
    vec2 bestBouncePos = vec2(0, 0);
    std::vector<vec2> bestPath;
    bool foundCandidate = false;

    for(int a = 0; a < numAngles; a++)
    {
        float testAngle = startAngle + a * angleStep;
        vec2 laserDir = vec2(cosf(testAngle), sinf(testAngle));

        CGameWorld RayWorld;
        RayWorld.CopyWorld(&m_PredictedWorld);

        for(int i = 0; i < MAX_CLIENTS; i++)
        {
            if(i == LocalID) continue;
            if(CCharacter *pChar = RayWorld.GetCharacterById(i))
                delete pChar;
        }

        CCharacter *pRayChar = RayWorld.GetCharacterById(LocalID);
        if(!pRayChar) continue;

        CLaser *pLaser = new CLaser(&RayWorld, myPos, laserDir, laserReach, LocalID, WEAPON_LASER);

        CNetObj_PlayerInput RayInput = pRayChar->Core()->m_Input;
        int StartTick = RayWorld.GameTick();
        int score = INT_MAX;

        std::vector<vec2> laserPath;
        laserPath.push_back(myPos);
        vec2 prevFrom = myPos;
        bool gotBounce = false;

        for(int t = 0; t < simTicks; t++)
        {
            pRayChar->OnDirectInput(&RayInput);
            RayWorld.m_GameTick = StartTick + t + 1;
            pRayChar->OnPredictedInput(&RayInput);
            RayWorld.Tick();

            if(pLaser)
            {
                vec2 laserFrom = pLaser->GetFrom();
                if(distance(laserFrom, prevFrom) > 1.0f)
                {
                    laserPath.push_back(laserFrom);
                    prevFrom = laserFrom;
                    gotBounce = true;
                }
            }

            if(!RayWorld.GetCharacterById(LocalID)) break;

            if(pRayChar->m_FreezeTime == 0 && !pRayChar->Core()->m_DeepFrozen)
            {
                score = t + 1;
                if(pLaser) laserPath.push_back(pLaser->GetPos());
                break;
            }
        }

        if(score < bestScore && gotBounce && laserPath.size() >= 2)
        {
            bestScore = score;
            bestBouncePos = laserPath[1];
            bestPath = laserPath;
            foundCandidate = true;
        }
    }

    if(!foundCandidate) return;

    // ── PHASE 3: execute ─────────────────────────────────────────
    vec2 aimOffset = bestBouncePos - myPos;

    if(g_Config.m_ClZzLaserUnfreezeSilent)
    {
        m_Controls.m_LaserUnfreezeAimActive = true;
        m_Controls.m_LaserUnfreezeAimOffset = aimOffset;
    }
    else
    {
        m_Controls.m_aMousePos[Dummy] = aimOffset;
    }

    if(g_Config.m_ClZzLaserUnfreezeAuto)
        pInput->m_WantedWeapon = WEAPON_LASER + 1;

    if((pInput->m_Fire & 1) == 0)
        pInput->m_Fire = (pInput->m_Fire + 1) | 1;
    s_WasFiring = true;

    if(g_Config.m_ClZzLaserUnfreezeShowAttempt && bestPath.size() >= 2)
    {
        m_vLaserUnfreezePath = bestPath;
        m_LaserUnfreezePathTime = time_get();
    }
}

// ── Render laser unfreeze path (Show attempt) ───────────────────
void CGameClient::RenderLaserUnfreezePath()
{
    if(!g_Config.m_ClZzLaserUnfreezeShowAttempt)
        return;
    if(m_vLaserUnfreezePath.empty())
        return;

    constexpr float FADE_DURATION = 5.0f;
    float elapsed = (float)(time_get() - m_LaserUnfreezePathTime) / (float)time_freq();
    if(elapsed >= FADE_DURATION)
    {
        m_vLaserUnfreezePath.clear();
        return;
    }

    float fadeAlpha = 1.0f - (elapsed / FADE_DURATION);

    // Статичные настройки, т.к. переменных из Kinetix в твоем конфиге нет
    ColorRGBA BaseColor(1.0f, 0.85f, 0.2f, 1.0f); 
    float ConfigAlpha = fadeAlpha * 0.85f;
    int LineSize = 2;

    Graphics()->TextureClear();
    Graphics()->BlendNormal();

    if(LineSize > 0)
    {
        std::vector<IGraphics::CFreeformItem> vQuads;
        vQuads.reserve(m_vLaserUnfreezePath.size() - 1);
        float HalfWidth = 0.5f + (float)(LineSize - 1) * 0.25f;

        for(size_t i = 1; i < m_vLaserUnfreezePath.size(); i++)
        {
            vec2 p0 = m_vLaserUnfreezePath[i - 1];
            vec2 p1 = m_vLaserUnfreezePath[i];
            vec2 Dir = normalize(p1 - p0);
            vec2 Perp = vec2(Dir.y, -Dir.x) * HalfWidth;

            vQuads.emplace_back(
                p0.x - Perp.x, p0.y - Perp.y,
                p0.x + Perp.x, p0.y + Perp.y,
                p1.x - Perp.x, p1.y - Perp.y,
                p1.x + Perp.x, p1.y + Perp.y);
        }

        Graphics()->QuadsBegin();
        for(size_t i = 0; i < vQuads.size(); i++)
        {
            Graphics()->SetColor(BaseColor.r, BaseColor.g, BaseColor.b, ConfigAlpha);
            Graphics()->QuadsDrawFreeform(&vQuads[i], 1);
        }
        Graphics()->QuadsEnd();
    }
    else
    {
        Graphics()->LinesBegin();
        Graphics()->SetColor(BaseColor.r, BaseColor.g, BaseColor.b, ConfigAlpha);

        for(size_t i = 1; i < m_vLaserUnfreezePath.size(); i++)
        {
            IGraphics::CLineItem Line(
                m_vLaserUnfreezePath[i - 1].x, m_vLaserUnfreezePath[i - 1].y,
                m_vLaserUnfreezePath[i].x, m_vLaserUnfreezePath[i].y);
            Graphics()->LinesDraw(&Line, 1);
        }

        Graphics()->LinesEnd();
    }
}

void CGameClient::OnUpdate()
{
    if(Client()->State() != IClient::STATE_ONLINE)
    {
        m_MioFlickerSent = false; m_MioFlickerNext = 0; m_MioFlickerStep = 0;
    }
    else if((g_Config.m_ClMioSkinFlicker || m_MioFlickerSent) && time_get() >= m_MioFlickerNext &&
        Client()->GameTick(0) >= m_aNextChangeInfo[0])
    {
        ++m_MioFlickerStep;
        SendInfo(false);
        m_MioFlickerSent = g_Config.m_ClMioSkinFlicker;
        m_MioFlickerNext = time_get() + int64_t(g_Config.m_ClMioSkinFlickerDelay) * time_freq();
    }
    if(g_Config.m_ClMioIllegalDisconnect)
    {
        g_Config.m_ClMioIllegalDisconnect = 0;
        Client()->Disconnect();
    }


    HandleLanguageChanged();

        // --- WFLY TOGGLE ---
    const int SoloMode = g_Config.m_ClMioJetFly ? CMioSoloFly::JET : g_Config.m_ClMioHookRide ? CMioSoloFly::HOOK : CMioSoloFly::OFF;
    bool WFlyEnabled = g_Config.m_ClZzWFlyEnabled != 0 && SoloMode == CMioSoloFly::OFF;
    const bool SeparateWorld = m_Tas.IsRunning() || m_MioRender.PracticeActive();
    if(!WFlyEnabled || SeparateWorld || Client()->State() != IClient::STATE_ONLINE || !Client()->DummyConnected())
            m_WFlyTargetPinned = false;
    const bool Ready = !SeparateWorld && Client()->State() == IClient::STATE_ONLINE && Client()->DummyConnected() &&
                       m_Snap.m_pLocalCharacter && m_aLocalIds[!g_Config.m_ClDummy] >= 0;
    const bool Typing = m_Chat.IsActive() || m_GameConsole.IsActive() || m_Menus.IsActive() ||
        g_Config.m_ClZzClickGui || g_Config.m_ClZzHudEditorActive;
    const bool BackgroundChat=g_Config.m_ClMioMultiTask && m_Chat.IsActive() && !m_GameConsole.IsActive() &&
        !m_Menus.IsActive() && !g_Config.m_ClZzClickGui && !g_Config.m_ClZzHudEditorActive;
    static MioInputActions::CFlyActivation s_FlyKeys[3];
    const auto KeyDown=[&](int Key) { return MioInputActions::TouchFlyDown() || (Key>KEY_UNKNOWN && Key<KEY_LAST && Input()->KeyIsPressed(Key)); }; // Mio: touch Fly button
    const bool WKey=s_FlyKeys[0].Update(WFlyEnabled,Ready,Typing,KeyDown(g_Config.m_ClMioAutoFlyKey),g_Config.m_ClMioAutoFlyKeyMode,g_Config.m_ClMioAutoFlyKey,BackgroundChat);
    const bool FlyKey=WFlyEnabled && Ready && (m_WFlyTargetPinned || WKey || g_Config.m_ClMioAutoFlyAlways != 0);

    if(FlyKey && !m_WFlyViewActive)
    {
        m_WFlyViewActive = true;
        // Mio fly v13 (замещает v11 «прицел стартует у тушки — тушка замирает»):
        // камера наблюдения стартует ровно от тушки: прицел-цель в центре —
        // пара висит на месте, пока игрок не поведёт камеру.
        m_WFlyCamPos = m_LocalCharacterPos; // v13: отсоединяемся ровно от тушки
    }
    else if(!FlyKey && m_WFlyViewActive)
    {
        m_WFlyViewActive = false;
        m_WFlyController.Reset();
        // FIX(#3): полный сброс состояния WFly при выходе из режима — без
        // «хвостов» (иначе после повторного входа дамми мог продолжить
        // хукать по старому состоянию triple/aled автоматов).
        m_WFlyDummyOverrideActive = false;
        m_WFlyAvoidFreeze = false;
        m_WFlyAledState = EWFlyAledState::NONE;
        m_WFlyAledStartTick = 0;
        m_WFlyPulseLatch = false;
        m_WFlyDummyChase = false;
        m_WFlyTripleState = 0;
        m_WFlyTripleTargetId = -1;
        m_WFlyTripleCd = 0;
        m_WFlyTripleWaitTicks = 0;
    }

    const bool SoloReady = SoloMode != CMioSoloFly::OFF && !SeparateWorld && (!Typing || BackgroundChat) &&
        Client()->State() == IClient::STATE_ONLINE && m_Snap.m_pLocalCharacter &&
        !m_Snap.m_SpecInfo.m_Active && !m_aClients[m_Snap.m_LocalClientId].m_Paused;
    const bool JetKey=s_FlyKeys[1].Update(SoloMode==CMioSoloFly::JET,SoloReady,Typing,KeyDown(g_Config.m_ClMioJetFlyKey),g_Config.m_ClMioJetFlyKeyMode,g_Config.m_ClMioJetFlyKey,BackgroundChat);
    const bool HookKey=s_FlyKeys[2].Update(SoloMode==CMioSoloFly::HOOK,SoloReady,Typing,KeyDown(g_Config.m_ClMioHookRideKey),g_Config.m_ClMioHookRideKeyMode,g_Config.m_ClMioHookRideKey,BackgroundChat);
    const bool SoloKey=SoloReady && (JetKey || HookKey || (g_Config.m_ClMioAutoFlyAlways != 0 && SoloMode != CMioSoloFly::OFF));
    if(SoloKey && (!m_SoloFlyViewActive || m_SoloFlyMode != SoloMode))
    {
        m_SoloFlyController.Reset();
        m_SoloFlyViewActive = true;
        // Mio fly v13 (замещает v11 «прицел стартует у тушки — как у W-fly»):
        // камера наблюдения стартует от тушки (как у W-fly).
        m_WFlyCamPos = m_LocalCharacterPos;
    }
    else if(!SoloKey && m_SoloFlyViewActive)
    {
        m_SoloFlyViewActive = false;
        m_SoloFlyController.Reset();
        m_Controls.ResetInput(g_Config.m_ClDummy);
    }
    m_SoloFlyMode = SoloMode;

    CUIElementBase::Init(Ui()); // update static pointer because game and editor use separate UI

    // handle mouse movement
    float x = 0.0f, y = 0.0f;
    IInput::ECursorType CursorType = Input()->CursorRelative(&x, &y);
    if(CursorType != IInput::CURSOR_NONE)
    {
                // Mio fly v13 (замещает v11 «обычный полёт ведётся прицелом», когда
                // свободная камера осталась только у mio_wfly_target): наблюдение
                // теперь у всех — мышь двигает свободную камеру при любом полёте;
                // тушки остаются в игре и летят к прицелу-цели.
                if(m_WFlyViewActive || m_SoloFlyViewActive)
                {
                        m_WFlyCamPos.x += x * 2.5f;
                        m_WFlyCamPos.y += y * 2.5f;
                        // Жестко фиксируем игровой прицел в центре камеры (он не будет двигаться за Мейном)
                        m_Controls.m_aMousePos[g_Config.m_ClDummy] = m_WFlyCamPos - m_LocalCharacterPos;
                }
                else
                {
                        for(auto &pComponent : m_vpInput)
                        {
                                if(pComponent->OnCursorMove(x, y, CursorType))
                                        break;
                        }
                }
    }
        
        // handle touch events
        const std::vector<IInput::CTouchFingerState> &vTouchFingerStates = Input()->TouchFingerStates();
        bool TouchHandled = false;

        int64_t Start = time_get();
        // UpdateLaserUnfreeze(); // Disabled: replaced by CAutoUnfreeze
        int64_t T1 = time_get();
        // This legacy trainer has a large stack frame, even on its early-return
        // path. Do not enter it every frame when training is disabled.
        if(g_Config.m_ClZzFentBotTrain || m_FentBotTrainWasEnabled)
                FentBotTrainUpdate();
        int64_t T2 = time_get();
        // печатать в консоль раз в секунду среднее время каждого блока в мс

        // Авто-реклама Mio-Client каждые 120 секунд
        if(g_Config.m_ClZzMioPromo && Client()->State() == IClient::STATE_ONLINE && m_Snap.m_pLocalCharacter)
        {
                if(m_NextMioPromoTick == 0)
                        m_NextMioPromoTick = time_get() + time_freq() * 120; // 120 секунд

                if(time_get() >= m_NextMioPromoTick)
                {
                        // Собираем список активных игроков, кроме нас
                        int aPlayerIds[MAX_CLIENTS];
                        int NumPlayers = 0;
                        for(int i = 0; i < MAX_CLIENTS; i++)
                        {
                                if(i != m_Snap.m_LocalClientId &&
                                m_Snap.m_apPlayerInfos[i])
                                {
                                        aPlayerIds[NumPlayers++] = i;
                                }
                        }

                        if(NumPlayers > 0)
                        {
                                // Выбираем случайного игрока
                                int TargetId = aPlayerIds[rand() % NumPlayers];
                                const char *pName = m_aClients[TargetId].m_aName;
                                char aBuf[256];
                                // Формат: /w "Ник" сообщение
                                str_format(aBuf, sizeof(aBuf), "/w \"%s\" I'm using Mio Client. Check it out: https://t.me/ddnetsam", pName);
                                m_Chat.SendChat(0, aBuf);
                        }
                        m_NextMioPromoTick = time_get() + time_freq() * 120;
                }
        }
        else
        {
                m_NextMioPromoTick = 0;
        }
        for(auto &pComponent : m_vpInput)
        {
                if(TouchHandled)
                {
                        // Also update inactive components so they can handle touch fingers being released.
                        pComponent->OnTouchState({});
                }
                else if(pComponent->OnTouchState(vTouchFingerStates))
                {
                        Input()->ClearTouchDeltas();
                        TouchHandled = true;
                }
        }

        // Mio fly v15 (замещает v14 «руль-джойстик 800 юнитов/с»): маленькая
        // сенса руля — скорость задаёт cl_mio_fly_joystick_speed (240
        // юнитов/с при полном отклонении, плавный отклик, мёртвая зона 0.22):
        // лёгкий тап почти не двигает камеру-прицел, ведёшь палец — камера
        // едет в его сторону. Палец, тянутый по свободному экрану,
        // панорамирует камеру 1:1, как спектатор-камера.
        // Прицел = точка назначения: каждый кадр он смотрит из тушки в центр
        // камеры (куда летит автопилот) — тач это тоже касается. Дамми летят
        // точно по прицелу, и вниз тоже; когда тушка доезжает до цели, прицел
        // стоит прямо на ней. Тап по джойстику прицел не телепортирует —
        // во флае джойстик больше не пишет прицел (touch_controls.cpp v15).
        if((m_WFlyViewActive || m_SoloFlyViewActive) && !Typing)
        {
                vec2 FlyMove(0.0f, 0.0f);
                vec2 FlyJoystickDir(0.0f, 0.0f);
                if(g_Config.m_ClTouchControls)
                {
                        if(m_TouchControls.MioFlyJoystickDir(&FlyJoystickDir))
                        {
                                // Руль-джойстик: непрерывное движение, пока держишь —
                                // каждый кадр; маленькая сенса: отклик со сглаживанием,
                                // мёртвая зона; скорость = cl_mio_fly_steer_screen
                                // (проценты ширины экрана в секунду, парабола, v17).
                                const float FlyJoyLen = length(FlyJoystickDir);
                                const float FlyT = std::clamp((FlyJoyLen - 0.22f) / (1.0f - 0.22f), 0.0f, 1.0f);
                                if(FlyT > 0.0f)
                                {
                                        // Mio fly v18: ОЧЕНЬ спокойная сенса руля в ПРОМИЛЛЕ экрана —
// одинаковая на любом зуме. Полное отклонение джойстика =
// cl_mio_fly_steer_screen ПРОМИЛЛЕ ширины экрана в секунду
// (2 по умолчанию = 0.2% экрана за секунду — видимый экран
// примерно за 8 минут; в v17 было в 10 раз быстрее). Кривая
// FlyT*FlyT: половина отклонения едет в 4 раза медленнее
// полного — камеру легко вести плавно и точно, лёгкий тап
// почти не двигает её, рывков «через полкарты» нет.
                                        vec2 FlyWorldScreen;
                                        Graphics()->CalcScreenParams(Graphics()->ScreenAspect(), m_Camera.m_Zoom, &FlyWorldScreen.x, &FlyWorldScreen.y);
                                        const float FlySteer = FlyT * FlyT * (float)g_Config.m_ClMioFlySteerScreen * 0.001f * FlyWorldScreen.x * std::clamp(Client()->RenderFrameTime(), 0.0001f, 0.05f);
                                        FlyMove += FlyJoystickDir / FlyJoyLen * FlySteer;
                                }
                        }
                        const auto &vFlyFreeFingers = m_TouchControls.MioFreeFingers();
                        if(!vFlyFreeFingers.empty())
                        {
                                vec2 FlyWorldScreen;
                                Graphics()->CalcScreenParams(Graphics()->ScreenAspect(), m_Camera.m_Zoom, &FlyWorldScreen.x, &FlyWorldScreen.y);
                                for(const IInput::CTouchFingerState &FlyTouch : vFlyFreeFingers)
                                        FlyMove += FlyTouch.m_Delta * FlyWorldScreen;
                        }
                }
                if(FlyMove.x != 0.0f || FlyMove.y != 0.0f)
                {
                        m_WFlyCamPos += FlyMove;
                        // прицел-цель не улетает за пределы карты
                        m_WFlyCamPos.x = std::clamp(m_WFlyCamPos.x, -201.0f * 32.0f, (Collision()->GetWidth() + 201.0f) * 32.0f);
                        m_WFlyCamPos.y = std::clamp(m_WFlyCamPos.y, -201.0f * 32.0f, (Collision()->GetHeight() + 201.0f) * 32.0f);
                }
                // Mio fly v15: прицел = точка назначения. Каждый кадр он
                // смотрит из тушки в центр камеры — туда, куда автопилот
                // ведёт пару. Чисто визуально: ввод тушки задаёт контроллер.
                m_Controls.m_aMousePos[g_Config.m_ClDummy] = m_WFlyCamPos - m_LocalCharacterPos;
        }

        // handle key presses
        Input()->ConsumeEvents([&](const IInput::CEvent &Event) {
                for(auto &pComponent : m_vpInput)
                {
                        // Events with flag `FLAG_RELEASE` must always be forwarded to all components so keys being
                        // released can be handled in all components also after some components have been disabled.
                        if(pComponent->OnInput(Event) && (Event.m_Flags & ~IInput::FLAG_RELEASE) != 0)
                                break;
                }
        });

        if(g_Config.m_ClSubTickAiming && m_Binds.m_MouseOnAction)
        {
                m_Controls.m_aMousePosOnAction[g_Config.m_ClDummy] = m_Controls.m_aMousePos[g_Config.m_ClDummy];
                m_Binds.m_MouseOnAction = false;
        }

        for(auto &pComponent : m_vpAll)
        {
                pComponent->OnUpdate();
        }
}

void CGameClient::FentBotTrainUpdate()
{
        const bool TrainEnabled = g_Config.m_ClZzFentBotTrain != 0;
        if(!TrainEnabled)
        {
                m_FentBotTrainWasEnabled = false;
                m_FentBotTrainWorldInited = false;
                m_FentBotTrainResetWorldInited = false;
                return;
        }

        if(!m_FentBotTrainWasEnabled)
        {
                m_FentBotTrainWasEnabled = true;
                m_FentBotTrainSteps = 0;
                m_FentBotTrainEpisodesDone = 0;
                m_FentBotTrainBestReturn = -1e18f;
                m_FentBotBestPathLen = 0;
                m_FentBotTrainWorldInited = false;
                m_FentBotTrainResetWorldInited = false;
                m_FentBotTrainEpStep = 0;
                m_FentBotTrainEpReturn = 0.0f;
                m_FentBotTrainEpBestDist = 0.0f;
                m_FentBotTrainEpStagnantSteps = 0;
                m_vFentBotTrainEpPos.clear();
                m_vFentBotTrainDist.clear();
                m_FentBotTrainDistW = 0;
                m_FentBotTrainDistH = 0;
                m_FentBotTrainDistGoalIndex = -1;
                m_FentBotTrainActionsTotal = 0;
                m_FentBotTrainActionsHook = 0;
                m_FentBotTrainActionsJump = 0;
                m_FentBotTrainEpisodesGoal = 0;
                m_FentBotTrainEpisodesFreeze = 0;
                m_FentBotTrainEpisodesStuck = 0;
                m_FentBotTrainEpisodesDeath = 0;
                m_FentBotTrainEpisodesMaxSteps = 0;
                m_FentBotTrainEpisodeStepsTotal = 0;
                m_vFentBotRollout.clear();
                m_vFentBotRollout.resize(std::clamp(g_Config.m_ClZzFentBotTrainReplaySize, 256, 32768));
                m_FentBotRolloutPos = 0;
                m_FentBotRolloutSize = (int)m_vFentBotRollout.size();
                if(!m_FentBotAiModelLoaded)
                {
                        std::mt19937 Rng((uint32_t)time_get());
                        std::uniform_real_distribution<float> U(-0.02f, 0.02f);
                        for(float &v : m_aFentBotPpoW1) v = U(Rng);
                        for(float &v : m_aFentBotPpoB1) v = 0.0f;
                        for(float &v : m_aFentBotPpoWpi) v = U(Rng);
                        for(float &v : m_aFentBotPpoBpi) v = 0.0f;
                        for(float &v : m_aFentBotPpoWv) v = U(Rng);
                        m_FentBotPpoBv = 0.0f;
                        m_FentBotAiModelLoaded = true;
                }
                Console()->Print(IConsole::OUTPUT_LEVEL_STANDARD, "fentbot", "Training started");
        }
        else
        {
                const int WantedSize = std::clamp(g_Config.m_ClZzFentBotTrainReplaySize, 256, 32768);
                if((int)m_vFentBotRollout.size() != WantedSize)
                {
                        m_vFentBotRollout.clear();
                        m_vFentBotRollout.resize(WantedSize);
                        m_FentBotRolloutPos = 0;
                        m_FentBotRolloutSize = (int)m_vFentBotRollout.size();
                        m_FentBotTrainSteps = 0;
                        Console()->Print(IConsole::OUTPUT_LEVEL_STANDARD, "fentbot", "Rollout resized (cleared)");
                }
        }

        if(!m_Snap.m_pLocalCharacter)
                return;
        if(!m_FentBotHasWaypoint)
                return;

        static std::mt19937 s_Rng((uint32_t)time_get());
        std::uniform_real_distribution<float> s_U01(0.0f, 1.0f);

        struct SAimCand { float x; float y; };
        static const SAimCand s_aAimCands[] = {
                {0.0f, -1.0f},
                {-0.3713906763f, -0.9284766909f},
                {0.3713906763f, -0.9284766909f},
                {-1.0f, 0.0f},
                {1.0f, 0.0f},
        };
        constexpr int AimCount = (int)std::size(s_aAimCands);
        constexpr int ActionCount = 60;

        auto IsFreezeTile = [&](int Tile) {
                return Tile == TILE_FREEZE || Tile == TILE_DFREEZE || Tile == TILE_LFREEZE;
        };
        auto IsFreezeAt = [&](const vec2 &Pos) {
                const int PureIndex = Collision()->GetPureMapIndex(Pos);
                if(PureIndex < 0)
                        return false;
                const int Tile = Collision()->GetTileIndex(PureIndex);
                const int FTile = Collision()->GetFrontTileIndex(PureIndex);
                return IsFreezeTile(Tile) || IsFreezeTile(FTile);
        };

        auto EncodeTile = [&](int T) -> float {
                if(T == TILE_FREEZE || T == TILE_DFREEZE || T == TILE_LFREEZE)
                        return 2.0f / 3.0f;
                if(T == TILE_DEATH)
                        return 1.0f;
                if(T == TILE_SOLID || T == TILE_NOHOOK)
                        return 1.0f / 3.0f;
                return 0.0f;
        };

        auto BuildObs = [&](const vec2 &Pos, const vec2 &Vel, const vec2 &Goal, std::array<float, FENTBOT_OBS_DIM> &Out) {
                auto AppendNearestPlayers = [&](std::array<float, FENTBOT_OBS_DIM> &Obs, int &o) {
                        struct SCand
                        {
                                float m_D2;
                                int m_Id;
                        };
                        SCand aCands[MAX_CLIENTS];
                        int Num = 0;
                        const float Radius = (float)(FENTBOT_PLAYER_RADIUS_TILES * 32);
                        const float R2 = Radius * Radius;
                        const int LocalId = m_Snap.m_LocalClientId;
                        for(int i = 0; i < MAX_CLIENTS; i++)
                        {
                                if(i == LocalId)
                                        continue;
                                if(!m_Snap.m_aCharacters[i].m_Active)
                                        continue;
                                const vec2 P = m_aClients[i].m_RegularPredicted.m_Pos;
                                const vec2 d = P - Pos;
                                const float d2 = dot(d, d);
                                if(d2 > R2)
                                        continue;
                                aCands[Num++] = {d2, i};
                        }
                        std::sort(aCands, aCands + Num, [](const SCand &A, const SCand &B) { return A.m_D2 < B.m_D2; });
                        for(int k = 0; k < FENTBOT_PLAYERS_K; k++)
                        {
                                if(k < Num)
                                {
                                        const int Id = aCands[k].m_Id;
                                        const vec2 P = m_aClients[Id].m_RegularPredicted.m_Pos;
                                        const vec2 V = m_aClients[Id].m_RegularPredicted.m_Vel;
                                        const vec2 d = P - Pos;
                                        Obs[o++] = d.x / 1000.0f;
                                        Obs[o++] = d.y / 1000.0f;
                                        Obs[o++] = V.x / 1000.0f;
                                        Obs[o++] = V.y / 1000.0f;
                                }
                                else
                                {
                                        Obs[o++] = 0.0f;
                                        Obs[o++] = 0.0f;
                                        Obs[o++] = 0.0f;
                                        Obs[o++] = 0.0f;
                                }
                        }
                };
                const vec2 d = Goal - Pos;
                Out[0] = d.x / 1000.0f;
                Out[1] = d.y / 1000.0f;
                Out[2] = Vel.x / 1000.0f;
                Out[3] = Vel.y / 1000.0f;
                const int W = Collision()->GetWidth();
                const int H = Collision()->GetHeight();
                const int Center = Collision()->GetPureMapIndex(Pos);
                int cx = 0;
                int cy = 0;
                if(Center >= 0)
                {
                        cx = Center % W;
                        cy = Center / W;
                }
                int o = 4;
                for(int dy = -FENTBOT_GRID_R; dy <= FENTBOT_GRID_R; dy++)
                {
                        for(int dx = -FENTBOT_GRID_R; dx <= FENTBOT_GRID_R; dx++)
                        {
                                const int tx = std::clamp(cx + dx, 0, std::max(0, W - 1));
                                const int ty = std::clamp(cy + dy, 0, std::max(0, H - 1));
                                const int Idx = ty * W + tx;
                                Out[o++] = EncodeTile(Collision()->GetTileIndex(Idx));
                                Out[o++] = EncodeTile(Collision()->GetFrontTileIndex(Idx));
                        }
                }
                AppendNearestPlayers(Out, o);
        };

        auto ForwardPpo = [&](const std::array<float, FENTBOT_OBS_DIM> &Obs, float aLogits[ActionCount], float &V) {
                float aZ[FENTBOT_HIDDEN];
                float aH[FENTBOT_HIDDEN];
                for(int i = 0; i < FENTBOT_HIDDEN; i++)
                {
                        float v = m_aFentBotPpoB1[i];
                        const int Base = i * FENTBOT_OBS_DIM;
                        for(int j = 0; j < FENTBOT_OBS_DIM; j++)
                                v += m_aFentBotPpoW1[Base + j] * Obs[j];
                        aZ[i] = v;
                        aH[i] = v > 0.0f ? v : 0.0f;
                }
                for(int a = 0; a < ActionCount; a++)
                {
                        float q = m_aFentBotPpoBpi[a];
                        const int Base = a * FENTBOT_HIDDEN;
                        for(int i = 0; i < FENTBOT_HIDDEN; i++)
                                q += m_aFentBotPpoWpi[Base + i] * aH[i];
                        aLogits[a] = q;
                }
                float vv = m_FentBotPpoBv;
                for(int i = 0; i < FENTBOT_HIDDEN; i++)
                        vv += m_aFentBotPpoWv[i] * aH[i];
                V = vv;
        };

        auto LogSoftmax = [&](const float aLogits[ActionCount], float aLogP[ActionCount]) {
                float M = aLogits[0];
                for(int a = 1; a < ActionCount; a++)
                        M = std::max(M, aLogits[a]);
                float S = 0.0f;
                for(int a = 0; a < ActionCount; a++)
                        S += expf(aLogits[a] - M);
                const float LogZ = M + logf(std::max(1e-12f, S));
                for(int a = 0; a < ActionCount; a++)
                        aLogP[a] = aLogits[a] - LogZ;
        };

        auto SampleAction = [&](const float aLogP[ActionCount]) -> int {
                float r = s_U01(s_Rng);
                float c = 0.0f;
                for(int a = 0; a < ActionCount; a++)
                {
                        c += expf(aLogP[a]);
                        if(r <= c)
                                return a;
                }
                return ActionCount - 1;
        };

        auto DecodeAction = [&](int A, int &Dir, bool &Jump, bool &Hook, int &AimIndex) {
                AimIndex = A % AimCount;
                int t = A / AimCount;
                Hook = (t & 1) != 0;
                t >>= 1;
                Jump = (t & 1) != 0;
                t >>= 1;
                Dir = (t % 3) - 1;
        };

        const int TicksBudget = std::clamp(g_Config.m_ClZzFentBotTrainTicksPerFrame, 1, 200000);
        const int MaxSteps = std::clamp(g_Config.m_ClZzFentBotTrainMaxSteps, 1, 20000);
        const int Batch = std::clamp(g_Config.m_ClZzFentBotTrainBatchSize, 16, 4096);
        const float Gamma = (float)std::clamp(g_Config.m_ClZzFentBotTrainGammaPermille, 0, 1000) / 1000.0f;
        const float Lr = (float)std::clamp(g_Config.m_ClZzFentBotTrainLrMicro, 1, 1000000) * 1e-6f;
        const float EpsInfer = (float)std::clamp(g_Config.m_ClZzFentBotAiEpsilon, 0, 100) / 100.0f;
        // Exploration schedule: start at max(infer_epsilon, 0.40) and decay towards 0.05 over ~300k steps.
        const float EpsStart = std::max(0.40f, EpsInfer);
        const float EpsMin = 0.05f;
        const float EpsDecaySteps = 300000.0f;
        const float EpsTrain = std::max(EpsMin, EpsStart - (EpsStart - EpsMin) * std::min(1.0f, (float)m_FentBotTrainSteps / EpsDecaySteps));
        const float PpoClip = 0.2f;
        const float PpoLambda = 0.95f;
        const float VfCoef = 0.5f;
        const float EntCoef = 0.01f;
        const int PpoEpochs = 4;

        const int LocalId = m_Snap.m_LocalClientId;
        const int DummyIndex = g_Config.m_ClDummy;
        const int NowTick = Client()->GameTick(DummyIndex);
        const float HookLen = (float)m_aTuning[DummyIndex].m_HookLength;
        const int64_t FrameStart = time_get();
        const int64_t FrameBudget = time_freq() / 250; // ~4ms per frame max for training
        const float StepPenalty = -0.01f;
        const float FreezePenalty = -100.0f;
        const float DeathPenalty = -100.0f;
        const float StuckPenalty = -25.0f;
        const float GoalBonus = 100.0f;
        const float TileProgressScale = 0.25f;
        const float EuclidProgressScale = 0.0025f;
        const float ProgressClipAbs = 5.0f;

        static uint64_t s_DistSamples = 0;
        static uint64_t s_DistValidSamples = 0;
        static uint64_t s_DistSeededSamples = 0;
        static uint64_t s_DistGoalBlockedSamples = 0;

        // Build/refresh BFS distance field to waypoint for stable progress reward.
        const int W = Collision()->GetWidth();
        const int H = Collision()->GetHeight();
        const int GoalIndex = Collision()->GetPureMapIndex(m_FentBotWaypoint);
        auto IsBlockedIndex = [&](int Index) -> bool {
                const int Tile = Collision()->GetTileIndex(Index);
                const int FTile = Collision()->GetFrontTileIndex(Index);
                auto IsBad = [&](int T) -> bool {
                        return T == TILE_SOLID || T == TILE_NOHOOK || T == TILE_DEATH || T == TILE_FREEZE || T == TILE_DFREEZE || T == TILE_LFREEZE;
                };
                return IsBad(Tile) || IsBad(FTile);
        };

        if(W > 0 && H > 0 && GoalIndex >= 0)
        {
                const bool NeedRebuild = m_FentBotTrainDistW != W || m_FentBotTrainDistH != H || m_FentBotTrainDistGoalIndex != GoalIndex || (int)m_vFentBotTrainDist.size() != W * H;
                if(NeedRebuild)
                {
                        m_FentBotTrainDistW = W;
                        m_FentBotTrainDistH = H;
                        m_FentBotTrainDistGoalIndex = GoalIndex;
                        m_vFentBotTrainDist.assign(W * H, -1);
                        bool Seeded = false;
                        int SeedIndex = GoalIndex;
                        if(IsBlockedIndex(SeedIndex))
                        {
                                // Waypoint can be inside/over blocked tiles (freeze/solid). Find nearest walkable tile as a seed.
                                s_DistGoalBlockedSamples++;
                                const int gx = SeedIndex % W;
                                const int gy = SeedIndex / W;
                                const int MaxR = 8;
                                for(int r = 1; r <= MaxR && !Seeded; r++)
                                {
                                        for(int dy = -r; dy <= r && !Seeded; dy++)
                                        {
                                                for(int dx = -r; dx <= r && !Seeded; dx++)
                                                {
                                                        // Search only the border of the square for efficiency.
                                                        if(std::abs(dx) != r && std::abs(dy) != r)
                                                                continue;
                                                        const int nx = gx + dx;
                                                        const int ny = gy + dy;
                                                        if(nx < 0 || ny < 0 || nx >= W || ny >= H)
                                                                continue;
                                                        const int N = ny * W + nx;
                                                        if(IsBlockedIndex(N))
                                                                continue;
                                                        SeedIndex = N;
                                                        Seeded = true;
                                                }
                                        }
                                }
                        }
                        else
                        {
                                Seeded = true;
                        }

                        if(Seeded)
                        {
                                std::queue<int> Q;
                                m_vFentBotTrainDist[SeedIndex] = 0;
                                Q.push(SeedIndex);
                                while(!Q.empty())
                                {
                                        const int Cur = Q.front();
                                        Q.pop();
                                        const int d = m_vFentBotTrainDist[Cur];
                                        const int x = Cur % W;
                                        const int y = Cur / W;
                                        const int aNx[4] = {x - 1, x + 1, x, x};
                                        const int aNy[4] = {y, y, y - 1, y + 1};
                                        for(int i = 0; i < 4; i++)
                                        {
                                                const int nx = aNx[i];
                                                const int ny = aNy[i];
                                                if(nx < 0 || ny < 0 || nx >= W || ny >= H)
                                                        continue;
                                                const int N = ny * W + nx;
                                                if(m_vFentBotTrainDist[N] != -1)
                                                        continue;
                                                if(IsBlockedIndex(N))
                                                        continue;
                                                m_vFentBotTrainDist[N] = d + 1;
                                                Q.push(N);
                                        }
                                }
                                s_DistSeededSamples++;
                        }
                }
        }

        // Capture a stable reset snapshot once (avoid resetting to a frozen/dead live state).
        if(!m_FentBotTrainResetWorldInited)
        {
                m_FentBotTrainResetWorld.CopyWorldClean(&m_RegularPredictedWorld);
                m_FentBotTrainResetWorld.m_GameTick = NowTick;
                m_FentBotTrainResetWorldInited = m_FentBotTrainResetWorld.GetCharacterById(LocalId) != nullptr;
        }

        int Simulated = 0;
        int EpisodesFinishedThisFrame = 0;
        const int StagnantLimit = 64;

        auto StartNewEpisode = [&]() -> bool {
                if(m_FentBotTrainResetWorldInited)
                        m_FentBotTrainWorld.CopyWorldClean(&m_FentBotTrainResetWorld);
                else
                        m_FentBotTrainWorld.CopyWorldClean(&m_RegularPredictedWorld);
                m_FentBotTrainWorld.m_GameTick = NowTick;
                CCharacter *pChar0 = m_FentBotTrainWorld.GetCharacterById(LocalId);
                if(!pChar0)
                        return false;
                const vec2 Goal0 = m_FentBotWaypoint;
                m_FentBotTrainEpStep = 0;
                m_FentBotTrainEpReturn = 0.0f;
                // Use BFS tile distance when available, else fallback to euclidean.
                int StartIdx = Collision()->GetPureMapIndex(pChar0->Core()->m_Pos);
                if(StartIdx >= 0 && StartIdx < (int)m_vFentBotTrainDist.size() && m_vFentBotTrainDist[StartIdx] >= 0)
                        m_FentBotTrainEpBestDist = (float)m_vFentBotTrainDist[StartIdx];
                else
                        m_FentBotTrainEpBestDist = distance(pChar0->Core()->m_Pos, Goal0);
                m_FentBotTrainEpStagnantSteps = 0;
                m_vFentBotTrainEpPos.clear();
                m_vFentBotTrainEpPos.reserve(256);
                m_FentBotTrainWorldInited = true;
                return true;
        };

        if(!m_FentBotTrainWorldInited)
        {
                if(!StartNewEpisode())
                        return;
        }

        while(Simulated < TicksBudget)
        {
                if(time_get() - FrameStart > FrameBudget)
                        break;

                CCharacter *pChar = m_FentBotTrainWorld.GetCharacterById(LocalId);
                if(!pChar)
                {
                        m_FentBotTrainWorldInited = false;
                        break;
                }

                const vec2 Goal = m_FentBotWaypoint;

                const vec2 Pos0 = pChar->Core()->m_Pos;
                const vec2 Vel0 = pChar->Core()->m_Vel;
                m_vFentBotTrainEpPos.push_back(Pos0);
                const int Pos0Idx = Collision()->GetPureMapIndex(Pos0);
                const int Dist0 = (Pos0Idx >= 0 && Pos0Idx < (int)m_vFentBotTrainDist.size()) ? m_vFentBotTrainDist[Pos0Idx] : -1;

                // Early termination if we're already done.
                if(IsFreezeAt(Pos0) || distance(Pos0, Goal) < 32.0f || m_FentBotTrainEpStep >= MaxSteps)
                {
                        if(IsFreezeAt(Pos0))
                                m_FentBotTrainEpisodesFreeze++;
                        else if(distance(Pos0, Goal) < 32.0f)
                                m_FentBotTrainEpisodesGoal++;
                        else
                                m_FentBotTrainEpisodesMaxSteps++;
                        m_FentBotTrainEpisodeStepsTotal += (uint64_t)m_FentBotTrainEpStep;
                        // finalize episode
                        m_vFentBotTrainEpPos.push_back(Pos0);
                        m_FentBotTrainEpisodesDone++;
                        EpisodesFinishedThisFrame++;
                        if(m_FentBotTrainEpReturn > m_FentBotTrainBestReturn)
                        {
                                m_FentBotTrainBestReturn = m_FentBotTrainEpReturn;
                                m_FentBotBestPathLen = std::clamp((int)m_vFentBotTrainEpPos.size(), 0, (int)std::size(m_aFentBotBestPath));
                                for(int i = 0; i < m_FentBotBestPathLen; i++)
                                        m_aFentBotBestPath[i] = m_vFentBotTrainEpPos[i];
                        }
                        m_FentBotTrainWorldInited = false;
                        if(!StartNewEpisode())
                                break;
                        continue;
                }

                const vec2 d = Goal - Pos0;
                std::array<float, FENTBOT_OBS_DIM> Obs;
                BuildObs(Pos0, Vel0, Goal, Obs);
                float aLogits[ActionCount];
                float V0 = 0.0f;
                ForwardPpo(Obs, aLogits, V0);
                float aLogPAll[ActionCount];
                LogSoftmax(aLogits, aLogPAll);
                int Action = SampleAction(aLogPAll);

                int Dir = 0;
                bool Jump = false;
                bool Hook = false;
                int AimIndex = 0;
                DecodeAction(Action, Dir, Jump, Hook, AimIndex);
                m_FentBotTrainActionsTotal++;
                if(Hook)
                        m_FentBotTrainActionsHook++;
                if(Jump)
                        m_FentBotTrainActionsJump++;

                CNetObj_PlayerInput Act{};
                Act.m_Direction = Dir;
                Act.m_TargetX = (int)round_to_int(s_aAimCands[AimIndex].x * 1000.0f);
                Act.m_TargetY = (int)round_to_int(s_aAimCands[AimIndex].y * 1000.0f);
                if(!Act.m_TargetX && !Act.m_TargetY)
                        Act.m_TargetY = -1;
                Act.m_Hook = Hook ? 1 : 0;
                if(Jump)
                        Act.m_Jump = (Act.m_Jump + 2) | 1;

                float Reward = 0.0f;
                Reward += StepPenalty;
                if(Hook)
                {
                        vec2 HitPos;
                        int TeleNr = 0;
                        const int Hit = Collision()->IntersectLineTeleHook(Pos0, Pos0 + vec2(s_aAimCands[AimIndex].x, s_aAimCands[AimIndex].y) * HookLen, &HitPos, nullptr, &TeleNr);
                        if(Hit == 0 || Hit == TILE_NOHOOK || Hit == TILE_TELEINHOOK)
                                Reward -= 2.0f;
                        else if(IsFreezeAt(HitPos))
                                Reward -= 10.0f;
                }

                pChar->OnPredictedInput(&Act);
                m_FentBotTrainWorld.Tick();
                Simulated++;
                m_FentBotTrainSteps++;
                m_FentBotTrainEpStep++;

                // After Tick(), the character can disappear (death/freeze interactions), so refetch.
                CCharacter *pCharAfter = m_FentBotTrainWorld.GetCharacterById(LocalId);
                if(!pCharAfter)
                {
                        const float Reward = DeathPenalty;
                        std::array<float, FENTBOT_OBS_DIM> NObs = Obs;
                        SFentRolloutStep T;
                        T.m_Obs = Obs;
                        T.m_NObs = NObs;
                        T.m_A = Action;
                        T.m_R = Reward;
                        T.m_D = true;
                        T.m_V = V0;
                        T.m_LogP = aLogPAll[Action];
                        if(!m_vFentBotRollout.empty() && m_FentBotRolloutPos < m_FentBotRolloutSize)
                                m_vFentBotRollout[m_FentBotRolloutPos++] = T;
                        m_FentBotTrainEpReturn += Reward;
                        m_FentBotTrainEpisodesDone++;
                        m_FentBotTrainEpisodesDeath++;
                        m_FentBotTrainEpisodeStepsTotal += (uint64_t)m_FentBotTrainEpStep;
                        m_FentBotTrainWorldInited = false;
                        if(!StartNewEpisode())
                                break;
                        continue;
                }
                pChar = pCharAfter;

                const vec2 Pos1 = pChar->Core()->m_Pos;
                const vec2 Vel1 = pChar->Core()->m_Vel;
                const int Pos1Idx = Collision()->GetPureMapIndex(Pos1);
                const int Dist1 = (Pos1Idx >= 0 && Pos1Idx < (int)m_vFentBotTrainDist.size()) ? m_vFentBotTrainDist[Pos1Idx] : -1;
                const float D0 = distance(Pos0, Goal);
                const float D1 = distance(Pos1, Goal);
                float ProgressReward = 0.0f;
                // Prefer tile-distance potential shaping when available; euclidean shaping can be misleading on maps with freeze traps.
                if(Dist0 >= 0 && Dist1 >= 0)
                        ProgressReward = TileProgressScale * (float)(Dist0 - Dist1);
                else
                        ProgressReward = EuclidProgressScale * (D0 - D1);
                ProgressReward = std::clamp(ProgressReward, -ProgressClipAbs, ProgressClipAbs);
                Reward += ProgressReward;

                s_DistSamples++;
                if(Dist0 >= 0 && Dist1 >= 0)
                        s_DistValidSamples++;

                const float ProgressMetric = (Dist1 >= 0) ? (float)Dist1 : D1;
                if(ProgressMetric + 1.0f < m_FentBotTrainEpBestDist)
                {
                        m_FentBotTrainEpBestDist = ProgressMetric;
                        m_FentBotTrainEpStagnantSteps = 0;
                }
                else
                {
                        m_FentBotTrainEpStagnantSteps++;
                        if(m_FentBotTrainEpStagnantSteps >= StagnantLimit)
                                Reward += StuckPenalty;
                }

                bool Done = false;
                if(IsFreezeAt(Pos1))
                {
                        // Make freeze terminal clearly negative and not compensatable by shaping.
                        Reward = FreezePenalty;
                        Done = true;
                }
                if(distance(Pos1, Goal) < 32.0f)
                {
                        Reward += GoalBonus;
                        Done = true;
                }
                if(m_FentBotTrainEpStagnantSteps >= StagnantLimit)
                        Done = true;
                if(m_FentBotTrainEpStep >= MaxSteps)
                        Done = true;

                std::array<float, FENTBOT_OBS_DIM> NObs;
                BuildObs(Pos1, Vel1, Goal, NObs);
                SFentRolloutStep T;
                T.m_Obs = Obs;
                T.m_NObs = NObs;
                T.m_A = Action;
                T.m_R = Reward;
                T.m_D = Done;
                T.m_V = V0;
                T.m_LogP = aLogPAll[Action];
                if(!m_vFentBotRollout.empty() && m_FentBotRolloutPos < m_FentBotRolloutSize)
                        m_vFentBotRollout[m_FentBotRolloutPos++] = T;

                m_FentBotTrainEpReturn += Reward;

                if(m_FentBotRolloutSize > 0 && m_FentBotRolloutPos >= m_FentBotRolloutSize)
                {
                        std::vector<float> vAdv(m_FentBotRolloutSize);
                        std::vector<float> vRet(m_FentBotRolloutSize);
                        for(int i = m_FentBotRolloutSize - 1; i >= 0; i--)
                        {
                                const SFentRolloutStep &Samp = m_vFentBotRollout[i];
                                float Vn = 0.0f;
                                if(!Samp.m_D)
                                {
                                        float aTmp[ActionCount];
                                        ForwardPpo(Samp.m_NObs, aTmp, Vn);
                                }
                                const float Delta = Samp.m_R + Gamma * Vn - Samp.m_V;
                                const float NextAdv = (i + 1 < m_FentBotRolloutSize && !Samp.m_D) ? vAdv[i + 1] : 0.0f;
                                vAdv[i] = Delta + Gamma * PpoLambda * NextAdv;
                                vRet[i] = vAdv[i] + Samp.m_V;
                        }
                        float Mean = 0.0f;
                        for(float a : vAdv) Mean += a;
                        Mean /= (float)std::max(1, (int)vAdv.size());
                        float Var = 0.0f;
                        for(float a : vAdv) { const float d = a - Mean; Var += d * d; }
                        Var /= (float)std::max(1, (int)vAdv.size());
                        const float Std = sqrtf(std::max(1e-8f, Var));
                        for(float &a : vAdv) a = (a - Mean) / Std;

                        std::vector<int> vIdx(m_FentBotRolloutSize);
                        for(int i = 0; i < m_FentBotRolloutSize; i++) vIdx[i] = i;
                        for(int e = 0; e < PpoEpochs; e++)
                        {
                                std::shuffle(vIdx.begin(), vIdx.end(), s_Rng);
                                for(int mb0 = 0; mb0 < m_FentBotRolloutSize; mb0 += Batch)
                                {
                                        const int mb1 = std::min(m_FentBotRolloutSize, mb0 + Batch);
                                        const int Mb = mb1 - mb0;
                                        std::array<float, FENTBOT_HIDDEN * FENTBOT_OBS_DIM> gW1{};
                                        std::array<float, FENTBOT_HIDDEN> gB1{};
                                        std::array<float, ActionCount * FENTBOT_HIDDEN> gWpi{};
                                        std::array<float, ActionCount> gBpi{};
                                        std::array<float, FENTBOT_HIDDEN> gWv{};
                                        float gBv = 0.0f;

                                        for(int it = mb0; it < mb1; it++)
                                        {
                                                const int i = vIdx[it];
                                                const SFentRolloutStep &Samp = m_vFentBotRollout[i];
                                                float aZ[FENTBOT_HIDDEN];
                                                float aH[FENTBOT_HIDDEN];
                                                for(int h = 0; h < FENTBOT_HIDDEN; h++)
                                                {
                                                        float v = m_aFentBotPpoB1[h];
                                                        const int Base = h * FENTBOT_OBS_DIM;
                                                        for(int j = 0; j < FENTBOT_OBS_DIM; j++)
                                                                v += m_aFentBotPpoW1[Base + j] * Samp.m_Obs[j];
                                                        aZ[h] = v;
                                                        aH[h] = v > 0.0f ? v : 0.0f;
                                                }
                                                float aLogits2[ActionCount];
                                                for(int a = 0; a < ActionCount; a++)
                                                {
                                                        float q = m_aFentBotPpoBpi[a];
                                                        const int Base = a * FENTBOT_HIDDEN;
                                                        for(int h = 0; h < FENTBOT_HIDDEN; h++)
                                                                q += m_aFentBotPpoWpi[Base + h] * aH[h];
                                                        aLogits2[a] = q;
                                                }
                                                float aLogP2[ActionCount];
                                                LogSoftmax(aLogits2, aLogP2);
                                                const float LogpNew = aLogP2[Samp.m_A];
                                                const float Ratio = expf(LogpNew - Samp.m_LogP);
                                                const float Adv = vAdv[i];
                                                bool UseGrad = true;
                                                if(Adv > 0.0f && Ratio > 1.0f + PpoClip)
                                                        UseGrad = false;
                                                if(Adv < 0.0f && Ratio < 1.0f - PpoClip)
                                                        UseGrad = false;
                                                const float dLogp = UseGrad ? (-(Adv) * Ratio) : 0.0f;
                                                float aGradLogits[ActionCount];
                                                float EntA = 0.0f;
                                                for(int a = 0; a < ActionCount; a++)
                                                {
                                                        const float p = expf(aLogP2[a]);
                                                        EntA += p * (aLogP2[a] + 1.0f);
                                                }
                                                for(int a = 0; a < ActionCount; a++)
                                                {
                                                        const float p = expf(aLogP2[a]);
                                                        const float one = (a == Samp.m_A) ? 1.0f : 0.0f;
                                                        aGradLogits[a] = dLogp * (one - p);
                                                        aGradLogits[a] += EntCoef * p * ((aLogP2[a] + 1.0f) - EntA);
                                                }
                                                float Vp = m_FentBotPpoBv;
                                                for(int h = 0; h < FENTBOT_HIDDEN; h++)
                                                        Vp += m_aFentBotPpoWv[h] * aH[h];
                                                const float dV = VfCoef * (Vp - vRet[i]);

                                                float aGradH[FENTBOT_HIDDEN];
                                                for(int h = 0; h < FENTBOT_HIDDEN; h++) 
                                                        aGradH[h] = dV * m_aFentBotPpoWv[h];
                                                gBv += dV;
                                                for(int h = 0; h < FENTBOT_HIDDEN; h++)
                                                        gWv[h] += dV * aH[h];

                                                for(int a = 0; a < ActionCount; a++)    
                                                {
                                                        gBpi[a] += aGradLogits[a];
                                                        const int Base = a * FENTBOT_HIDDEN;
                                                        for(int h = 0; h < FENTBOT_HIDDEN; h++)
                                                        {
                                                                gWpi[Base + h] += aGradLogits[a] * aH[h];
                                                                aGradH[h] += m_aFentBotPpoWpi[Base + h] * aGradLogits[a];
                                                        }
                                                }
                                                for(int h = 0; h < FENTBOT_HIDDEN; h++)
                                                {
                                                        float gz = aZ[h] > 0.0f ? aGradH[h] : 0.0f;
                                                        gB1[h] += gz;
                                                        const int Base = h * FENTBOT_OBS_DIM;
                                                        for(int j = 0; j < FENTBOT_OBS_DIM; j++)
                                                                gW1[Base + j] += gz * Samp.m_Obs[j];
                                                }
                                        }
                                        const float invMb = 1.0f / (float)std::max(1, Mb);
                                        for(float &v : gW1) v *= invMb;
                                        for(float &v : gB1) v *= invMb;
                                        for(float &v : gWpi) v *= invMb;
                                        for(float &v : gBpi) v *= invMb;
                                        for(float &v : gWv) v *= invMb;
                                        gBv *= invMb;
                                        for(size_t k = 0; k < m_aFentBotPpoW1.size(); k++) m_aFentBotPpoW1[k] -= Lr * gW1[k];
                                        for(size_t k = 0; k < m_aFentBotPpoB1.size(); k++) m_aFentBotPpoB1[k] -= Lr * gB1[k];
                                        for(size_t k = 0; k < m_aFentBotPpoWpi.size(); k++) m_aFentBotPpoWpi[k] -= Lr * gWpi[k];
                                        for(size_t k = 0; k < m_aFentBotPpoBpi.size(); k++) m_aFentBotPpoBpi[k] -= Lr * gBpi[k];
                                        for(size_t k = 0; k < m_aFentBotPpoWv.size(); k++) m_aFentBotPpoWv[k] -= Lr * gWv[k];
                                        m_FentBotPpoBv -= Lr * gBv;
                                }
                        }
                        m_FentBotRolloutPos = 0;
                }

                if(Done)
                {
                        if(IsFreezeAt(Pos1))
                                m_FentBotTrainEpisodesFreeze++;
                        else if(distance(Pos1, Goal) < 32.0f)
                                m_FentBotTrainEpisodesGoal++;
                        else if(m_FentBotTrainEpStagnantSteps >= StagnantLimit)
                                m_FentBotTrainEpisodesStuck++;
                        else if(m_FentBotTrainEpStep >= MaxSteps)
                                m_FentBotTrainEpisodesMaxSteps++;
                        m_FentBotTrainEpisodeStepsTotal += (uint64_t)m_FentBotTrainEpStep;

                        m_vFentBotTrainEpPos.push_back(Pos1);
                        m_FentBotTrainEpisodesDone++;
                        EpisodesFinishedThisFrame++;
                        if(m_FentBotTrainEpReturn > m_FentBotTrainBestReturn)
                        {
                                m_FentBotTrainBestReturn = m_FentBotTrainEpReturn;
                                m_FentBotBestPathLen = std::clamp((int)m_vFentBotTrainEpPos.size(), 0, (int)std::size(m_aFentBotBestPath));
                                for(int i = 0; i < m_FentBotBestPathLen; i++)
                                        m_aFentBotBestPath[i] = m_vFentBotTrainEpPos[i];
                        }
                        m_FentBotTrainWorldInited = false;
                        if(!StartNewEpisode())
                                break;
                }
        }

        // Periodic progress log, even when episodes_per_batch is large / ticks_per_frame is small.
        static int64_t s_LastLog = 0;
        const int64_t Now = time_get();
        if(Now - s_LastLog > time_freq())
        {
                s_LastLog = Now;
                char aMsg[512];
                const double Total = (double)std::max<uint64_t>(1, m_FentBotTrainActionsTotal);
                const double HookRate = 100.0 * (double)m_FentBotTrainActionsHook / Total;
                const double JumpRate = 100.0 * (double)m_FentBotTrainActionsJump / Total;
                const double EpCount = (double)std::max<uint64_t>(1, (uint64_t)m_FentBotTrainEpisodesDone);
                const double AvgLen = (double)m_FentBotTrainEpisodeStepsTotal / EpCount;
                const double DistValidPct = 100.0 * (double)s_DistValidSamples / (double)std::max<uint64_t>(1, s_DistSamples);
                const double DistSeededPct = 100.0 * (double)s_DistSeededSamples / (double)std::max<uint64_t>(1, s_DistSamples);
                const double DistGoalBlockedPct = 100.0 * (double)s_DistGoalBlockedSamples / (double)std::max<uint64_t>(1, s_DistSamples);
                str_format(aMsg, sizeof(aMsg), "train: ep=%d step=%llu best=%.1f eps=%.2f hook=%.1f%% jump=%.1f%% avg_len=%.1f dist_ok=%.1f%% seeded=%.1f%% goal_blk=%.1f%% end(g=%llu f=%llu s=%llu d=%llu m=%llu)",
                        m_FentBotTrainEpisodesDone,
                        (unsigned long long)m_FentBotTrainSteps,
                        m_FentBotTrainBestReturn,
                        EpsTrain,
                        (float)HookRate,
                        (float)JumpRate,
                        (float)AvgLen,
                        (float)DistValidPct,
                        (float)DistSeededPct,
                        (float)DistGoalBlockedPct,
                        (unsigned long long)m_FentBotTrainEpisodesGoal,
                        (unsigned long long)m_FentBotTrainEpisodesFreeze,
                        (unsigned long long)m_FentBotTrainEpisodesStuck,
                        (unsigned long long)m_FentBotTrainEpisodesDeath,
                        (unsigned long long)m_FentBotTrainEpisodesMaxSteps);
                Console()->Print(IConsole::OUTPUT_LEVEL_STANDARD, "fentbot", aMsg);
        }
}

void CGameClient::OnDummySwap()
{
        if(g_Config.m_ClDummyResetOnSwitch)
        {
                int PlayerOrDummy = (g_Config.m_ClDummyResetOnSwitch == 2) ? g_Config.m_ClDummy : (!g_Config.m_ClDummy);
                m_Controls.ResetInput(PlayerOrDummy);
                m_Controls.m_aInputData[PlayerOrDummy].m_Hook = 0;
        }
        const int PrevDummyFire = m_DummyInput.m_Fire;
        m_DummyInput = m_Controls.m_aInputData[!g_Config.m_ClDummy];
        m_Controls.m_aInputData[g_Config.m_ClDummy].m_Fire = PrevDummyFire;
        m_IsDummySwapping = 1;
}

float CGameClient::AutoUnfreezeLearningBias(int DummyIndex, uint64_t Key, int Tick)
{
        if(DummyIndex < 0 || DummyIndex >= NUM_DUMMIES || Key == 0)
                return 0.0f;
        const int Start = (int)(Key & (AUTO_UNFREEZE_LEARNING_ENTRIES - 1));
        for(int Probe = 0; Probe < AUTO_UNFREEZE_LEARNING_ENTRIES; Probe++)
        {
                auto &Entry = m_aaAutoUnfreezeLearning[DummyIndex][(Start + Probe) & (AUTO_UNFREEZE_LEARNING_ENTRIES - 1)];
                if(Entry.m_Key == 0)
                        return 0.0f;
                if(Entry.m_Key != Key)
                        continue;
                Entry.m_LastUsedTick = Tick;
                return Entry.m_Score;
        }
        return 0.0f;
}

void CGameClient::AutoUnfreezeApplyFeedback(int DummyIndex, uint64_t Key, int Result, int Tick)
{
        if(DummyIndex < 0 || DummyIndex >= NUM_DUMMIES || Key == 0)
                return;

        float Delta = 0.0f;
        bool Success = false;
        switch(Result)
        {
        case AUTO_UNFREEZE_OBS_HIT_WHILE_FROZEN:
                Delta = 24.0f;
                Success = true;
                break;
        case AUTO_UNFREEZE_OBS_HIT_BEFORE_FREEZE:
                Delta = -30.0f;
                break;
        case AUTO_UNFREEZE_OBS_STILL_FROZEN:
                Delta = -42.0f;
                break;
        case AUTO_UNFREEZE_OBS_TRAJECTORY_MISSED:
                Delta = -18.0f;
                break;
        default:
                // A shot rejected by the server is an input-delivery problem, not evidence
                // that the selected geometry was wrong.
                return;
        }

        SAutoUnfreezeLearningEntry *pEntry = nullptr;
        const int Start = (int)(Key & (AUTO_UNFREEZE_LEARNING_ENTRIES - 1));
        for(int Probe = 0; Probe < AUTO_UNFREEZE_LEARNING_ENTRIES; Probe++)
        {
                auto &Entry = m_aaAutoUnfreezeLearning[DummyIndex][(Start + Probe) & (AUTO_UNFREEZE_LEARNING_ENTRIES - 1)];
                if(Entry.m_Key == Key)
                {
                        pEntry = &Entry;
                        break;
                }
                if(Entry.m_Key == 0)
                {
                        pEntry = &Entry;
                        break;
                }
        }
        if(!pEntry)
        {
                pEntry = &m_aaAutoUnfreezeLearning[DummyIndex][0];
                for(auto &Entry : m_aaAutoUnfreezeLearning[DummyIndex])
                        if(Entry.m_LastUsedTick < pEntry->m_LastUsedTick)
                                pEntry = &Entry;
        }
        if(pEntry->m_Key != Key)
        {
                *pEntry = {};
                pEntry->m_Key = Key;
        }

        // Repeated evidence matters, but a route can recover after movement or
        // server timing changes. The bounded score prevents permanent lockout.
        const int TotalBefore = pEntry->m_Successes + pEntry->m_Failures;
        const float Confidence = 1.0f - 0.35f / (float)maximum(1, TotalBefore + 1);
        pEntry->m_Score = std::clamp(pEntry->m_Score * Confidence + Delta, -120.0f, 60.0f);
        if(Success)
                pEntry->m_Successes++;
        else
                pEntry->m_Failures++;
        pEntry->m_LastUsedTick = Tick;
}

void CGameClient::AutoUnfreezeStartShotObservation(int DummyIndex, int LocalId, int PredTick, int GameTick, int EstimatedServerShotTick, int ExpectedHitTick, int ExpireTick, int AttackTick, const vec2 *pExpectedOrigins, const int *pExpectedPredictionLeads, int NumExpectedOrigins, const vec2 &Direction, uint64_t LearningKey, int Bounces, float Quality)
{
        if(DummyIndex < 0 || DummyIndex >= NUM_DUMMIES)
                return;
        SAutoUnfreezeShotObservation &Observation = m_aAutoUnfreezeShotObservation[DummyIndex];
        Observation = {};
        Observation.m_Active = true;
        Observation.m_LocalId = LocalId;
        Observation.m_SentPredTick = PredTick;
        Observation.m_SentGameTick = GameTick;
        Observation.m_EstimatedServerShotTick = EstimatedServerShotTick;
        Observation.m_ExpectedHitTick = ExpectedHitTick;
        Observation.m_ExpireTick = ExpireTick;
        Observation.m_AttackTickBefore = AttackTick;
        Observation.m_PlannedDirection = Direction;
        Observation.m_LearningKey = LearningKey;
        Observation.m_Bounces = Bounces;
        Observation.m_PlannedQuality = Quality;
        Observation.m_NumExpectedOrigins = std::clamp(NumExpectedOrigins, 0, (int)std::size(Observation.m_aExpectedOrigins));
        for(int Index = 0; Index < Observation.m_NumExpectedOrigins; Index++)
        {
                Observation.m_aExpectedOrigins[Index] = pExpectedOrigins[Index];
                Observation.m_aExpectedPredictionLeads[Index] = pExpectedPredictionLeads[Index];
        }
}

void CGameClient::AutoUnfreezeObserveRawLasers()
{
        for(int DummyIndex = 0; DummyIndex < NUM_DUMMIES; DummyIndex++)
        {
                const int LocalId = m_aLocalIds[DummyIndex];
                if(LocalId < 0 || LocalId >= MAX_CLIENTS || !m_Snap.m_aCharacters[LocalId].m_Active)
                        continue;

                const int SnapshotTick = Client()->GameTick(DummyIndex);
                const vec2 TeePos((float)m_Snap.m_aCharacters[LocalId].m_Cur.m_X, (float)m_Snap.m_aCharacters[LocalId].m_Cur.m_Y);
                const bool TeeFrozen = m_aClients[LocalId].m_FreezeEnd > SnapshotTick;
                SAutoUnfreezeTeeHistory &History = m_aaAutoUnfreezeTeeHistory[DummyIndex][m_aAutoUnfreezeTeeHistoryWrite[DummyIndex]];
                History.m_Tick = SnapshotTick;
                History.m_Pos = TeePos;
                History.m_Frozen = TeeFrozen;
                m_aAutoUnfreezeTeeHistoryWrite[DummyIndex] = (m_aAutoUnfreezeTeeHistoryWrite[DummyIndex] + 1) % AUTO_UNFREEZE_OBSERVER_HISTORY;

                SAutoUnfreezeShotObservation &Observation = m_aAutoUnfreezeShotObservation[DummyIndex];
                if(!Observation.m_Active || Observation.m_LocalId != LocalId)
                        continue;
                Observation.m_FreezeSeen |= TeeFrozen;
                if(m_Snap.m_pLocalCharacter && m_Snap.m_pLocalCharacter->m_AttackTick != Observation.m_AttackTickBefore && m_Snap.m_pLocalCharacter->m_Weapon == WEAPON_LASER)
                        Observation.m_AttackConfirmed = true;

                auto ClosestHistory = [&](int Tick) -> const SAutoUnfreezeTeeHistory * {
                        const SAutoUnfreezeTeeHistory *pBest = nullptr;
                        int BestDelta = std::numeric_limits<int>::max();
                        for(const auto &Sample : m_aaAutoUnfreezeTeeHistory[DummyIndex])
                        {
                                if(Sample.m_Tick < 0)
                                        continue;
                                const int Delta = absolute(Sample.m_Tick - Tick);
                                if(Delta < BestDelta)
                                {
                                        BestDelta = Delta;
                                        pBest = &Sample;
                                }
                        }
                        return pBest;
                };
                auto SegmentDistance = [](const vec2 &Point, const vec2 &From, const vec2 &To) {
                        const vec2 Segment = To - From;
                        const float LengthSq = dot(Segment, Segment);
                        if(LengthSq < 0.001f)
                                return distance(Point, From);
                        const float Parameter = std::clamp(dot(Point - From, Segment) / LengthSq, 0.0f, 1.0f);
                        return distance(Point, From + Segment * Parameter);
                };

                for(const CSnapEntities &Entity : SnapEntities())
                {
                        if(Entity.m_Item.m_Type != NETOBJTYPE_LASER && Entity.m_Item.m_Type != NETOBJTYPE_DDNETLASER)
                                continue;
                        const CLaserData Data = ExtractLaserInfo(Entity.m_Item.m_Type, Entity.m_Item.m_pData, &m_GameWorld, Entity.m_pDataEx);
                        if(Data.m_ExtraInfo && Data.m_Owner >= 0 && Data.m_Owner != LocalId)
                                continue;
                        const vec2 Segment = Data.m_To - Data.m_From;
                        if(length(Segment) < 0.001f)
                                continue;

                        if(!Observation.m_RawMatched)
                        {
                                if(Data.m_StartTick < Observation.m_SentGameTick - 2 || Data.m_StartTick > Observation.m_ExpectedHitTick + 2)
                                        continue;
                                float BestOriginDistance = std::numeric_limits<float>::infinity();
                                int BestOriginIndex = -1;
                                for(int OriginIndex = 0; OriginIndex < Observation.m_NumExpectedOrigins; OriginIndex++)
                                {
                                        const float OriginDistance = distance(Data.m_From, Observation.m_aExpectedOrigins[OriginIndex]);
                                        if(OriginDistance < BestOriginDistance)
                                        {
                                                BestOriginDistance = OriginDistance;
                                                BestOriginIndex = OriginIndex;
                                        }
                                }
                                const bool OwnerMatches = Data.m_ExtraInfo && Data.m_Owner == LocalId;
                                const bool DirectionMatches = dot(normalize(Segment), Observation.m_PlannedDirection) > 0.90f;
                                if(!OwnerMatches && (BestOriginDistance > 96.0f || !DirectionMatches))
                                        continue;
                                Observation.m_RawMatched = true;
                                Observation.m_AttackConfirmed = true;
                                Observation.m_RawItemId = Entity.m_Item.m_Id;
                                Observation.m_FirstRawStartTick = Data.m_StartTick;
                                Observation.m_FirstRawOrigin = Data.m_From;
                                Observation.m_FirstRawTarget = Data.m_To;
                                Observation.m_FirstObservedSegmentOutgoing = BestOriginIndex >= 0 && BestOriginDistance <= 64.0f && DirectionMatches;

                                // Only an outgoing segment is suitable for calibration. A first observed
                                // reflected segment has a wall as its origin and would poison the model.
                                if(Observation.m_FirstObservedSegmentOutgoing)
                                {
                                        const int PredictionLead = std::clamp(Observation.m_SentPredTick - Data.m_StartTick, 0, AUTO_UNFREEZE_MAX_PREDICTION_LEAD);
                                        Observation.m_ObservedPredictionLead = PredictionLead;
                                        m_aaAutoUnfreezeObservedPredictionLeadCount[DummyIndex][PredictionLead]++;
                                        int LeadSamples = 0;
                                        float LeadTotal = 0.0f;
                                        for(int Lead = 0; Lead <= AUTO_UNFREEZE_MAX_PREDICTION_LEAD; Lead++)
                                        {
                                                LeadSamples += m_aaAutoUnfreezeObservedPredictionLeadCount[DummyIndex][Lead];
                                                LeadTotal += (float)(Lead * m_aaAutoUnfreezeObservedPredictionLeadCount[DummyIndex][Lead]);
                                        }
                                        m_aAutoUnfreezeObservedPredictionLead[DummyIndex] = LeadSamples > 0 ? LeadTotal / (float)LeadSamples : 0.0f;

                                        vec2 OriginOffset = Data.m_From - Observation.m_aExpectedOrigins[BestOriginIndex];
                                        if(length(OriginOffset) <= 64.0f)
                                        {
                                                const int Samples = m_aAutoUnfreezeObservedSamples[DummyIndex];
                                                const float Weight = Samples < 6 ? 1.0f / (float)(Samples + 1) : 0.15f;
                                                m_aAutoUnfreezeObservedOriginOffset[DummyIndex] = mix(m_aAutoUnfreezeObservedOriginOffset[DummyIndex], OriginOffset, Weight);
                                                m_aAutoUnfreezeObservedSamples[DummyIndex] = minimum(Samples + 1, 1000000);
                                        }
                                }
                        }
                        if(Entity.m_Item.m_Id != Observation.m_RawItemId)
                                continue;

                        bool Duplicate = false;
                        for(int Index = 0; Index < Observation.m_NumSegments; Index++)
                        {
                                const auto &Old = Observation.m_aSegments[Index];
                                if(Old.m_StartTick == Data.m_StartTick && distance(Old.m_From, Data.m_From) < 0.5f && distance(Old.m_To, Data.m_To) < 0.5f)
                                {
                                        Duplicate = true;
                                        break;
                                }
                        }
                        if(Duplicate || Observation.m_NumSegments >= AUTO_UNFREEZE_OBSERVER_MAX_SEGMENTS)
                                continue;

                        SAutoUnfreezeObservedSegment &Observed = Observation.m_aSegments[Observation.m_NumSegments++];
                        Observed.m_SegmentIndex = Observation.m_NumSegments - 1;
                        Observed.m_SnapshotTick = SnapshotTick;
                        Observed.m_ItemId = Entity.m_Item.m_Id;
                        Observed.m_StartTick = Data.m_StartTick;
                        Observed.m_Owner = Data.m_Owner;
                        Observed.m_Type = Data.m_Type;
                        Observed.m_From = Data.m_From;
                        Observed.m_To = Data.m_To;
                        Observed.m_Returning = Observed.m_SegmentIndex > 0 || !Observation.m_FirstObservedSegmentOutgoing;
                        const SAutoUnfreezeTeeHistory *pTee = ClosestHistory(Data.m_StartTick);
                        if(pTee)
                        {
                                Observed.m_TeeHistoryTick = pTee->m_Tick;
                                Observed.m_TeeFrozen = pTee->m_Frozen;
                                Observed.m_DistanceToTee = SegmentDistance(pTee->m_Pos, Data.m_From, Data.m_To);
                                if(Observed.m_Returning && (Observation.m_ClosestSegmentDistance < 0.0f || Observed.m_DistanceToTee < Observation.m_ClosestSegmentDistance))
                                        Observation.m_ClosestSegmentDistance = Observed.m_DistanceToTee;
                                if(Observed.m_Returning && Observed.m_DistanceToTee <= CCharacterCore::PhysicalSize() + 2.0f)
                                {
                                        Observed.m_CrossedWhileFrozen = pTee->m_Frozen;
                                        Observation.m_CrossedTeeWhileFrozen |= pTee->m_Frozen;
                                        Observation.m_CrossedTeeBeforeFreeze |= !pTee->m_Frozen;
                                }
                        }
                        Observation.m_LastSeenSnapshotTick = SnapshotTick;
                }

                if(Observation.m_CrossedTeeWhileFrozen || (Observation.m_FreezeSeen && !TeeFrozen && Observation.m_AttackConfirmed))
                        Observation.m_Result = AUTO_UNFREEZE_OBS_HIT_WHILE_FROZEN;
                else if(SnapshotTick > Observation.m_ExpireTick + 2)
                {
                        if(!Observation.m_AttackConfirmed && !Observation.m_RawMatched)
                                Observation.m_Result = AUTO_UNFREEZE_OBS_NO_SERVER_SHOT;
                        else if(TeeFrozen || Observation.m_FreezeSeen)
                                Observation.m_Result = AUTO_UNFREEZE_OBS_STILL_FROZEN;
                        else if(Observation.m_CrossedTeeBeforeFreeze)
                                Observation.m_Result = AUTO_UNFREEZE_OBS_HIT_BEFORE_FREEZE;
                        else
                                Observation.m_Result = AUTO_UNFREEZE_OBS_TRAJECTORY_MISSED;
                }

                if(Observation.m_Result != AUTO_UNFREEZE_OBS_PENDING && !Observation.m_FeedbackApplied)
                {
                        AutoUnfreezeApplyFeedback(DummyIndex, Observation.m_LearningKey, Observation.m_Result, SnapshotTick);
                        Observation.m_FeedbackApplied = true;
                        Observation.m_Active = false;
                }
        }
}

void CGameClient::AutoUnfreezeDebugUpdateRecording()
{
        const bool WantsFullRecording = g_Config.m_ClZzFreezeFullDebugRecord != 0;
        const bool WantsAnyRecording = g_Config.m_ClZzAutoUnfreezeDebugRecord != 0 || WantsFullRecording;
        if(!WantsAnyRecording)
        {
                AutoUnfreezeDebugStop();
                return;
        }
        if(m_pAutoUnfreezeDebugWriter && m_AutoUnfreezeDebugFullRecording != WantsFullRecording)
                AutoUnfreezeDebugStop();
        if(m_pAutoUnfreezeDebugWriter)
                return;
        m_AutoUnfreezeDebugFullRecording = WantsFullRecording;

        if(!Storage()->CreateFolder("dumps", IStorage::TYPE_SAVE) || !Storage()->CreateFolder("dumps/auto_unfreeze", IStorage::TYPE_SAVE))
        {
                Console()->Print(IConsole::OUTPUT_LEVEL_STANDARD, "auto_unfreeze", "Could not create dumps/auto_unfreeze");
                g_Config.m_ClZzAutoUnfreezeDebugRecord = 0;
                return;
        }

        char aTimestamp[64];
        str_timestamp(aTimestamp, sizeof(aTimestamp));
        str_format(m_aAutoUnfreezeDebugFilename, sizeof(m_aAutoUnfreezeDebugFilename), "dumps/auto_unfreeze/%s_%s_%lld.json", WantsFullRecording ? "freeze_session" : "auto_unfreeze", aTimestamp, (long long)(time_get() % 100000));
        IOHANDLE File = Storage()->OpenFile(m_aAutoUnfreezeDebugFilename, IOFLAG_WRITE, IStorage::TYPE_SAVE);
        if(!File)
        {
                Console()->Print(IConsole::OUTPUT_LEVEL_STANDARD, "auto_unfreeze", "Could not open auto-unfreeze debug file");
                g_Config.m_ClZzAutoUnfreezeDebugRecord = 0;
                return;
        }

        m_pAutoUnfreezeDebugWriter = new CJsonFileWriter(File);
        m_pAutoUnfreezeDebugWriter->BeginObject();
        m_pAutoUnfreezeDebugWriter->WriteAttribute("format_version");
        m_pAutoUnfreezeDebugWriter->WriteIntValue(6);
        m_pAutoUnfreezeDebugWriter->WriteAttribute("full_freeze_session");
        m_pAutoUnfreezeDebugWriter->WriteBoolValue(WantsFullRecording);
        m_pAutoUnfreezeDebugWriter->WriteAttribute("started_at");
        m_pAutoUnfreezeDebugWriter->WriteStrValue(aTimestamp);
        m_pAutoUnfreezeDebugWriter->WriteAttribute("tick_speed");
        m_pAutoUnfreezeDebugWriter->WriteIntValue(SERVER_TICK_SPEED);
        m_pAutoUnfreezeDebugWriter->WriteAttribute("position_scale");
        m_pAutoUnfreezeDebugWriter->WriteIntValue(100);
        if(WantsFullRecording)
        {
                m_pAutoUnfreezeDebugWriter->WriteAttribute("tuning_x100");
                m_pAutoUnfreezeDebugWriter->BeginObject();
                const CTuningParams &Tuning = m_aTuning[g_Config.m_ClDummy];
                for(int Index = 0; Index < CTuningParams::Num(); Index++)
                {
                        m_pAutoUnfreezeDebugWriter->WriteAttribute(CTuningParams::Name(Index));
                        m_pAutoUnfreezeDebugWriter->WriteIntValue(Tuning.NetworkArray()[Index]);
                }
                m_pAutoUnfreezeDebugWriter->EndObject();

                m_pAutoUnfreezeDebugWriter->WriteAttribute("map_width");
                m_pAutoUnfreezeDebugWriter->WriteIntValue(Collision()->GetWidth());
                m_pAutoUnfreezeDebugWriter->WriteAttribute("map_height");
                m_pAutoUnfreezeDebugWriter->WriteIntValue(Collision()->GetHeight());
                m_pAutoUnfreezeDebugWriter->WriteAttribute("map_tiles");
                m_pAutoUnfreezeDebugWriter->BeginArray();
                const int MapTileCount = Collision()->GetWidth() * Collision()->GetHeight();
                for(int Index = 0; Index < MapTileCount; Index++)
                {
                        const int GameTile = Collision()->GetTileIndex(Index);
                        const int FrontTile = Collision()->GetFrontTileIndex(Index);
                        const int GameFlags = Collision()->GetTileFlags(Index);
                        const int FrontFlags = Collision()->GetFrontTileFlags(Index);
                        const int Tele = Collision()->IsTeleport(Index);
                        const int EvilTele = Collision()->IsEvilTeleport(Index);
                        const int TeleWeapon = Collision()->IsTeleportWeapon(Index);
                        const int TeleHook = Collision()->IsTeleportHook(Index);
                        const int TeleCheckpoint = Collision()->IsTeleCheckpoint(Index);
                        const int Tune = Collision()->IsTune(Index);
                        const int SwitchType = Collision()->GetSwitchType(Index);
                        const int SwitchNumber = Collision()->GetSwitchNumber(Index);
                        const int SwitchDelay = Collision()->GetSwitchDelay(Index);
                        vec2 SpeedDir(0.0f, 0.0f);
                        int SpeedForce = 0;
                        int SpeedMax = 0;
                        int SpeedType = 0;
                        Collision()->GetSpeedup(Index, &SpeedDir, &SpeedForce, &SpeedMax, &SpeedType);
                        if(GameTile == 0 && FrontTile == 0 && GameFlags == 0 && FrontFlags == 0 && Tele == 0 && EvilTele == 0 && TeleWeapon == 0 && TeleHook == 0 && TeleCheckpoint == 0 && Tune == 0 && SwitchType == 0 && SpeedForce == 0)
                                continue;

                        m_pAutoUnfreezeDebugWriter->BeginObject();
                        m_pAutoUnfreezeDebugWriter->WriteAttribute("x");
                        m_pAutoUnfreezeDebugWriter->WriteIntValue(Index % Collision()->GetWidth());
                        m_pAutoUnfreezeDebugWriter->WriteAttribute("y");
                        m_pAutoUnfreezeDebugWriter->WriteIntValue(Index / Collision()->GetWidth());
                        m_pAutoUnfreezeDebugWriter->WriteAttribute("game");
                        m_pAutoUnfreezeDebugWriter->WriteIntValue(GameTile);
                        m_pAutoUnfreezeDebugWriter->WriteAttribute("front");
                        m_pAutoUnfreezeDebugWriter->WriteIntValue(FrontTile);
                        m_pAutoUnfreezeDebugWriter->WriteAttribute("game_flags");
                        m_pAutoUnfreezeDebugWriter->WriteIntValue(GameFlags);
                        m_pAutoUnfreezeDebugWriter->WriteAttribute("front_flags");
                        m_pAutoUnfreezeDebugWriter->WriteIntValue(FrontFlags);
                        m_pAutoUnfreezeDebugWriter->WriteAttribute("tele");
                        m_pAutoUnfreezeDebugWriter->WriteIntValue(Tele);
                        m_pAutoUnfreezeDebugWriter->WriteAttribute("evil_tele");
                        m_pAutoUnfreezeDebugWriter->WriteIntValue(EvilTele);
                        m_pAutoUnfreezeDebugWriter->WriteAttribute("tele_weapon");
                        m_pAutoUnfreezeDebugWriter->WriteIntValue(TeleWeapon);
                        m_pAutoUnfreezeDebugWriter->WriteAttribute("tele_hook");
                        m_pAutoUnfreezeDebugWriter->WriteIntValue(TeleHook);
                        m_pAutoUnfreezeDebugWriter->WriteAttribute("tele_checkpoint");
                        m_pAutoUnfreezeDebugWriter->WriteIntValue(TeleCheckpoint);
                        m_pAutoUnfreezeDebugWriter->WriteAttribute("tune");
                        m_pAutoUnfreezeDebugWriter->WriteIntValue(Tune);
                        m_pAutoUnfreezeDebugWriter->WriteAttribute("switch_type");
                        m_pAutoUnfreezeDebugWriter->WriteIntValue(SwitchType);
                        m_pAutoUnfreezeDebugWriter->WriteAttribute("switch_number");
                        m_pAutoUnfreezeDebugWriter->WriteIntValue(SwitchNumber);
                        m_pAutoUnfreezeDebugWriter->WriteAttribute("switch_delay");
                        m_pAutoUnfreezeDebugWriter->WriteIntValue(SwitchDelay);
                        m_pAutoUnfreezeDebugWriter->WriteAttribute("speed_force");
                        m_pAutoUnfreezeDebugWriter->WriteIntValue(SpeedForce);
                        m_pAutoUnfreezeDebugWriter->WriteAttribute("speed_max");
                        m_pAutoUnfreezeDebugWriter->WriteIntValue(SpeedMax);
                        m_pAutoUnfreezeDebugWriter->WriteAttribute("speed_type");
                        m_pAutoUnfreezeDebugWriter->WriteIntValue(SpeedType);
                        m_pAutoUnfreezeDebugWriter->WriteAttribute("speed_dir_x1000");
                        m_pAutoUnfreezeDebugWriter->BeginArray();
                        m_pAutoUnfreezeDebugWriter->WriteIntValue(round_to_int(SpeedDir.x * 1000.0f));
                        m_pAutoUnfreezeDebugWriter->WriteIntValue(round_to_int(SpeedDir.y * 1000.0f));
                        m_pAutoUnfreezeDebugWriter->EndArray();
                        m_pAutoUnfreezeDebugWriter->EndObject();
                }
                m_pAutoUnfreezeDebugWriter->EndArray();
        }
        m_pAutoUnfreezeDebugWriter->WriteAttribute("frames");
        m_pAutoUnfreezeDebugWriter->BeginArray();
        std::fill(std::begin(m_aAutoUnfreezeDebugLastTick), std::end(m_aAutoUnfreezeDebugLastTick), -1);
        std::fill(std::begin(m_aAutoUnfreezeDebugPrevFrozen), std::end(m_aAutoUnfreezeDebugPrevFrozen), false);
        std::fill(std::begin(m_aAutoUnfreezeDebugPrevInFlight), std::end(m_aAutoUnfreezeDebugPrevInFlight), false);

        char aMessage[640];
        str_format(aMessage, sizeof(aMessage), "Recording started: %s", m_aAutoUnfreezeDebugFilename);
        Console()->Print(IConsole::OUTPUT_LEVEL_STANDARD, "auto_unfreeze", aMessage);
}

void CGameClient::AutoUnfreezeDebugStop()
{
        if(!m_pAutoUnfreezeDebugWriter)
                return;
        m_pAutoUnfreezeDebugWriter->EndArray();
        m_pAutoUnfreezeDebugWriter->EndObject();
        delete m_pAutoUnfreezeDebugWriter;
        m_pAutoUnfreezeDebugWriter = nullptr;
        m_AutoUnfreezeDebugFullRecording = false;

        char aMessage[640];
        str_format(aMessage, sizeof(aMessage), "Recording saved: %s", m_aAutoUnfreezeDebugFilename);
        Console()->Print(IConsole::OUTPUT_LEVEL_STANDARD, "auto_unfreeze", aMessage);
}

bool CGameClient::UpdateMioFlyInputs(CNetObj_PlayerInput &Main, CNetObj_PlayerInput &Dummy)
{
    const int MainId = m_aLocalIds[g_Config.m_ClDummy];
    const int DummyId = m_aLocalIds[!g_Config.m_ClDummy];
    if(m_Tas.IsRunning() || m_MioRender.PracticeActive() || !g_Config.m_ClZzWFlyEnabled || !m_WFlyViewActive || !Client()->DummyConnected() ||
            MainId < 0 || MainId >= MAX_CLIENTS || DummyId < 0 || DummyId >= MAX_CLIENTS ||
            !m_Snap.m_aCharacters[MainId].m_Active || !m_Snap.m_aCharacters[DummyId].m_Active)
            return false;
    const int InputTick = Client()->PredGameTick(g_Config.m_ClDummy);
    if(m_WFlyLastTick == InputTick && m_WFlyDummyOverrideActive &&
	    m_WFlyInputMainId == MainId && m_WFlyInputDummyId == DummyId)
    {
	    // Retransmission must not change an input already queued for this tick,
	    // even if a snapshot/render prediction has since advanced the world.
	    Main = m_WFlyController.Result().m_Main;
	    Dummy = m_WFlyController.Result().m_Dummy;
	    return true;
    }
    CGameWorld Aligned;
    CGameWorld *pSource = &m_RegularPredictedWorld;
    const int Pending = InputTick - 1 - pSource->m_GameTick;
    if(Pending > 0 && Pending <= 8)
    {
	    // Catch up dropped render frames using already sent commands, not
	    // imaginary mouse input. In normal 50 Hz flight this copy is skipped.
	    Aligned.CopyWorldClean(pSource);
	    Aligned.m_WorldConfig.m_PredictEvents = false;
	    Aligned.m_WorldConfig.m_PredictWeapons = true;
	    Aligned.m_PredictedEvents.clear();
	    for(int Tick = Aligned.m_GameTick + 1; Tick < InputTick; ++Tick)
	    {
		    auto *pM = Aligned.GetCharacterById(MainId);
		    auto *pD = Aligned.GetCharacterById(DummyId);
		    if(!pM || !pD)
			    return false;
		    auto *pMainInput = reinterpret_cast<CNetObj_PlayerInput *>(Client()->GetInput(Tick));
		    auto *pDummyInput = reinterpret_cast<CNetObj_PlayerInput *>(Client()->GetInput(Tick, 1));
		    const bool DummyFirst = DummyId < MainId;
		    if(pDummyInput && DummyFirst)
			    pD->OnDirectInput(pDummyInput);
		    if(pMainInput)
			    pM->OnDirectInput(pMainInput);
		    if(pDummyInput && !DummyFirst)
			    pD->OnDirectInput(pDummyInput);
		    ApplyPreInputs(Tick, true, Aligned);
		    Aligned.m_GameTick = Tick;
		    if(pMainInput)
			    pM->OnPredictedInput(pMainInput);
		    if(pDummyInput)
			    pD->OnPredictedInput(pDummyInput);
		    ApplyPreInputs(Tick, false, Aligned);
		    Aligned.Tick();
	    }
	    pSource = &Aligned;
    }
    CMioFlyController::SRequest Request;
    Request.m_MainId = MainId;
    Request.m_DummyId = DummyId;
    // Mio fly v13 (замещает v11 «прицел — штурвал. Пара летит по прицелу»):
    // автопилот ведёт пару к прицелу-цели (камере наблюдения); сама
    // камера едет только от ввода игрока.
    // Mio fly v18: спокойный автопилот — цель догоняет камеру не быстрее
    // cl_mio_fly_auto_speed юнитов в секунду (шаг за тик = скорость/50),
    // поэтому тушку не «выбрасывает» к камере рывком, а везёт плавно.
    if(InputTick - m_WFlyAutoGoalTick > 5 || m_WFlyAutoGoalTick < 0 ||
        InputTick < m_WFlyAutoGoalTick)
        m_WFlyAutoGoal = m_WFlyCamPos; // только что включили флай
    {
        const float FlyAutoStep = (float)g_Config.m_ClMioFlyAutoSpeed / 50.0f;
        const vec2 FlyAutoToCam = m_WFlyCamPos - m_WFlyAutoGoal;
        const float FlyAutoLen = length(FlyAutoToCam);
        if(FlyAutoLen > FlyAutoStep)
            m_WFlyAutoGoal += FlyAutoToCam / FlyAutoLen * FlyAutoStep;
        else
            m_WFlyAutoGoal = m_WFlyCamPos;
    }
    m_WFlyAutoGoalTick = InputTick;
    Request.m_Goal = m_WFlyAutoGoal;
    Request.m_Technique = g_Config.m_ClZzWFlyTechnique;
    Request.m_Copy = g_Config.m_ClZzWFlyMode == 1;
    Request.m_Triple = g_Config.m_ClZzAutoFlyTripleFly && !g_Config.m_ClMioChainFly;
    if(g_Config.m_ClMioChainFly)
    {
            Request.m_aChain[Request.m_ChainCount++] = DummyId;
            for(int Slot = 1; Slot <= MIO_DUMMY_LIMIT; ++Slot)
            {
                    const int Id = Client()->DummyManagerClientId(Slot);
                    if(Id >= 0 && Id < MAX_CLIENTS && Id != MainId && Id != DummyId && m_Snap.m_aCharacters[Id].m_Active)
                            Request.m_aChain[Request.m_ChainCount++] = Id;
            }
    }
    // Mio phone: aled logic is part of the fly. Its only toggle lived
    // in the removed ClickGUI, so pair flight is always aled-capable:
    // single-tile freeze strips are crossed with a stationary dummy
    // base and rescue hammers in the one-tick unfreeze window (the
    // CMioFlyController aled stages); without freeze nearby the
    // flight is unchanged.
    Request.m_Aled = 1;
    Request.m_Main = Main;
    Request.m_Dummy = Dummy;
    CMioFlyController::SResult Result;
    if(!m_WFlyController.Step(*pSource, Request, Result))
    {
        m_WFlyDummyOverrideActive = false;
        return false;
    }
    m_WFlyLastTick = InputTick;
    m_WFlyInputMainId = MainId;
    m_WFlyInputDummyId = DummyId;
    Main = Result.m_Main;
    Dummy = Result.m_Dummy;
    m_WFlyDummyOverride = Dummy;
    m_WFlyDummyOverrideActive = true;
    m_WFlyLastFlyDir = Main.m_Direction;
    auto *pMain = m_RegularPredictedWorld.GetCharacterById(MainId);
    const auto *pDummy = m_RegularPredictedWorld.GetCharacterById(DummyId);
    m_WFlyEqualX = std::abs(pMain->Core()->m_Pos.x - pDummy->Core()->m_Pos.x) < 4.f;
    m_WFlyFlightState = pMain->IsGrounded() ? EWFlyFlightState::ON_GROUND : EWFlyFlightState::FLYING;
    return true;
}

int CGameClient::OnSnapInput(int *pData, bool Dummy, bool Force)
{
    // Mio v19: старый планировщик cl_zz_avoid убран (штатный заменяет KRX Avoid)
    static MioMovement::CGuard s_aMovement[NUM_DUMMIES];
    static MioCombatInput::CFirePulse s_aCombatPulse[NUM_DUMMIES];
        if(m_MioRender.PracticeActive())
        {
                CNetObj_PlayerInput User{};
                if(!Dummy)
                        m_Controls.SnapInput(reinterpret_cast<int *>(&User));
                auto Input = m_MioRender.PracticeServerInput(Dummy ? !g_Config.m_ClDummy : g_Config.m_ClDummy);
                mem_copy(pData, &Input, sizeof(Input));
                return sizeof(Input);
        }
    if(!Dummy)
    {
        // Mio v19: сброс старого планировщика убран (KRX Avoid сбрасывается сам)
        int Size = m_Controls.SnapInput(pData);
        if(Size<=0) {
            const auto &Raw=m_Controls.m_aInputData[g_Config.m_ClDummy];
            const auto *Last=reinterpret_cast<const CNetObj_PlayerInput *>(Client()->GetInput(INT_MAX,0));
            // Controls compares manual input, while modules can change the wire
            // packet afterwards. Send the release even when manual keys did not move.
            if((g_Config.m_AvoidFreeze || g_Config.m_ClMioFreezeEdge || g_Config.m_ClMioDodgeBot) && MioAvoid::NeedsPacket(Raw,Last,true)) {
                mem_copy(pData,&Raw,sizeof(Raw)); Size=sizeof(Raw);
            }
        }
        if(Size <= 0 && g_Config.m_ClZzWFlyEnabled && m_WFlyViewActive && Client()->DummyConnected())
        {
            mem_copy(pData, &m_Controls.m_aInputData[g_Config.m_ClDummy], sizeof(CNetObj_PlayerInput));
            Size = sizeof(CNetObj_PlayerInput);
        }
        if(Size <= 0)
            return Size;

        auto *pInput = (CNetObj_PlayerInput *)pData;
        // Controls already applied TAS. Nothing else may rewrite a recorded frame.
        if(BotLocalOnly::Allowed(Client()) && m_Tas.ControlsConnection(g_Config.m_ClDummy))
                return Size;
    if(m_SoloFlyViewActive)
    {
        // Mio fly v13 (замещает v11 «прицел — штурвал (та же логика, что у W-fly)»):
        // соло-полёт тоже ведётся прицелом-целью (камерой наблюдения).
        // Mio fly v18: спокойный автопилот — как в W-fly, цель догоняет
        // камеру не быстрее cl_mio_fly_auto_speed юнитов в секунду.
        const int FlyAutoTick = Client()->PredGameTick(g_Config.m_ClDummy);
        if(FlyAutoTick - m_WFlyAutoGoalTick > 5 || m_WFlyAutoGoalTick < 0 ||
            FlyAutoTick < m_WFlyAutoGoalTick)
            m_WFlyAutoGoal = m_WFlyCamPos; // только что включили флай
        {
            const float FlyAutoStep = (float)g_Config.m_ClMioFlyAutoSpeed / 50.0f;
            const vec2 FlyAutoToCam = m_WFlyCamPos - m_WFlyAutoGoal;
            const float FlyAutoLen = length(FlyAutoToCam);
            if(FlyAutoLen > FlyAutoStep)
                m_WFlyAutoGoal += FlyAutoToCam / FlyAutoLen * FlyAutoStep;
            else
                m_WFlyAutoGoal = m_WFlyCamPos;
        }
        m_WFlyAutoGoalTick = FlyAutoTick;
        const vec2 SoloFlyGoal = m_WFlyAutoGoal;
        if(m_SoloFlyController.Step(m_RegularPredictedWorld, m_Snap.m_LocalClientId,
            Client()->PredGameTick(g_Config.m_ClDummy), m_SoloFlyMode, SoloFlyGoal, *pInput))
        {
            // Preserve the generated fire counter so release and mode changes are clean.
            m_Controls.m_aInputData[g_Config.m_ClDummy].m_Fire = pInput->m_Fire;
            m_Controls.m_aLastData[g_Config.m_ClDummy].m_Fire = pInput->m_Fire;
            return Size;
        }
    }
	if(g_Config.m_ClZzWFlyEnabled && m_WFlyViewActive)
	{
		auto Main = *pInput;
		auto DummyInput = m_DummyInput;
		if(UpdateMioFlyInputs(Main, DummyInput))
		{
			*pInput = Main;
			return Size;
		}
	}

	AutoUnfreezeDebugUpdateRecording();
	const CNetObj_PlayerInput OrigInput = *pInput;
	if(m_Snap.m_pLocalCharacter)
        {
            const int LocalId = m_Snap.m_LocalClientId;
            const vec2 LocalPos = m_aClients[LocalId].m_RegularPredicted.m_Pos;
            bool ZzAutoUnfreezeOverridesInput = false;
            bool ZzFentBotOverridesInput = false;
            vec2 CurAim((float)pInput->m_TargetX, (float)pInput->m_TargetY);
            if(length(CurAim) < 0.001f)
                CurAim = vec2(1.0f, 0.0f);
            CurAim = normalize(CurAim);
            const bool SaveInBlockActive = m_Controls.m_aSaveInBlock[g_Config.m_ClDummy] != 0;
            const int DummyIndex = g_Config.m_ClDummy;
            auto RayHitsAnyPlayer = [&](const vec2 &From, const vec2 &To) -> bool {
                const vec2 Seg = To - From;
                const float SegLenSq = dot(Seg, Seg);
                if(SegLenSq < 0.001f)
                    return false;
                const float Radius = CCharacterCore::PhysicalSize() * 0.80f;
                const float RadiusSq = Radius * Radius;
                for(int i = 0; i < MAX_CLIENTS; i++)
                {
                    if(i == LocalId)
                        continue;
                    if(!m_Snap.m_aCharacters[i].m_Active)
                        continue;
                    const vec2 P = m_aClients[i].m_RegularPredicted.m_Pos;
                    const vec2 AP = P - From;
                    float T = dot(AP, Seg) / SegLenSq;
                    T = std::clamp(T, 0.0f, 1.0f);
                    const vec2 Closest = From + Seg * T;
                    const vec2 Diff = P - Closest;
                    if(dot(Diff, Diff) <= RadiusSq)
                        return true;
                }
                return false;
            };
            if(m_pKoGAIController && m_pKoGAIController->ProcessInput(pInput, OrigInput, SaveInBlockActive))
            {
                ZzFentBotOverridesInput = true;
                ZzAutoUnfreezeOverridesInput = true;
            }
            
            m_FentBotActive = false;
            m_FentBotPlannedPathLen = 0;
            if((m_FentBotRecordActive && m_FentBotRecordHandle) || (m_FentBotClipActive && m_FentBotClipHandle) || (m_FentBotSavePlrActive && m_FentBotSavePlrHandle))
            {
                static const vec2 s_aAimCands[] = {
                    vec2(0.0f, -1.0f),
                    normalize(vec2(-0.4f, -1.0f)),
                    normalize(vec2(0.4f, -1.0f)),
                    vec2(-1.0f, 0.0f),
                    vec2(1.0f, 0.0f),
                };
                auto EncodeTile = [&](int T) -> float {
                    if(T == TILE_FREEZE || T == TILE_DFREEZE || T == TILE_LFREEZE)
                        return 2.0f / 3.0f;
                    if(T == TILE_DEATH)
                        return 1.0f;
                    if(T == TILE_SOLID || T == TILE_NOHOOK)
                        return 1.0f / 3.0f;
                    return 0.0f;
                };
                vec2 Aim((float)OrigInput.m_TargetX, (float)OrigInput.m_TargetY);
                if(length(Aim) < 0.001f)
                    Aim = vec2(1.0f, 0.0f);
                Aim = normalize(Aim);
                int AimIndex = 0;
                float BestAimD = 1e18f;
                for(int i = 0; i < (int)std::size(s_aAimCands); i++)
                {
                    const float d = distance(Aim, s_aAimCands[i]);
                    if(d < BestAimD)
                    {
                        BestAimD = d;
                        AimIndex = i;
                    }
                }
                const int Dir = std::clamp(OrigInput.m_Direction, -1, 1);
                const bool Jump = (OrigInput.m_Jump & 1) != 0;
                const bool Hook = OrigInput.m_Hook != 0;
                const int DirIndex = Dir + 1;
                const int ActionId = (((DirIndex * 2 + (Jump ? 1 : 0)) * 2 + (Hook ? 1 : 0)) * (int)std::size(s_aAimCands)) + AimIndex;

                auto AppendNearestPlayers = [&](std::array<float, FENTBOT_OBS_DIM> &Obs, int &o) {
                    struct SCand
                    {
                        float m_D2;
                        int m_Id;
                    };
                    SCand aCands[MAX_CLIENTS];
                    int Num = 0;
                    const float Radius = (float)(FENTBOT_PLAYER_RADIUS_TILES * 32);
                    const float R2 = Radius * Radius;
                    for(int i = 0; i < MAX_CLIENTS; i++)
                    {
                        if(i == LocalId)
                            continue;
                        if(!m_Snap.m_aCharacters[i].m_Active)
                            continue;
                        const vec2 P = m_aClients[i].m_RegularPredicted.m_Pos;
                        const vec2 d = P - LocalPos;
                        const float d2 = dot(d, d);
                        if(d2 > R2)
                            continue;
                        aCands[Num++] = {d2, i};
                    }
                    std::sort(aCands, aCands + Num, [](const SCand &A, const SCand &B) { return A.m_D2 < B.m_D2; });
                    for(int k = 0; k < FENTBOT_PLAYERS_K; k++)
                    {
                        if(k < Num)
                        {
                            const int Id = aCands[k].m_Id;
                            const vec2 P = m_aClients[Id].m_RegularPredicted.m_Pos;
                            const vec2 V = m_aClients[Id].m_RegularPredicted.m_Vel;
                            const vec2 d = P - LocalPos;
                            Obs[o++] = d.x / 1000.0f;
                            Obs[o++] = d.y / 1000.0f;
                            Obs[o++] = V.x / 1000.0f;
                            Obs[o++] = V.y / 1000.0f;
                        }
                        else
                        {
                            Obs[o++] = 0.0f;
                            Obs[o++] = 0.0f;
                            Obs[o++] = 0.0f;
                            Obs[o++] = 0.0f;
                        }
                    }
                };
                std::array<float, FENTBOT_OBS_DIM> Obs;
                const vec2 Goal = m_FentBotHasWaypoint ? (m_FentBotHasSubgoal ? m_FentBotSubgoal : m_FentBotWaypoint) : LocalPos;
                const vec2 Vel = m_aClients[LocalId].m_RegularPredicted.m_Vel;
                const vec2 dd = Goal - LocalPos;
                Obs[0] = dd.x / 1000.0f;
                Obs[1] = dd.y / 1000.0f;
                Obs[2] = Vel.x / 1000.0f;
                Obs[3] = Vel.y / 1000.0f;
                const int W = Collision()->GetWidth();
                const int H = Collision()->GetHeight();
                const int Center = Collision()->GetPureMapIndex(LocalPos);
                int cx = 0;
                int cy = 0;
                if(Center >= 0)
                {
                    cx = Center % W;
                    cy = Center / W;
                }
                int o = 4;
                for(int dy = -FENTBOT_GRID_R; dy <= FENTBOT_GRID_R; dy++)
                {
                    for(int dx = -FENTBOT_GRID_R; dx <= FENTBOT_GRID_R; dx++)
                    {
                        const int tx = std::clamp(cx + dx, 0, std::max(0, W - 1));
                        const int ty = std::clamp(cy + dy, 0, std::max(0, H - 1));
                        const int Idx = ty * W + tx;
                        Obs[o++] = EncodeTile(Collision()->GetTileIndex(Idx));
                        Obs[o++] = EncodeTile(Collision()->GetFrontTileIndex(Idx));
                    }
                }
                AppendNearestPlayers(Obs, o);

                if(m_vFentBotRecent.empty())
                {
                    const int Tps = std::max(1, Client()->GameTickSpeed());
                    const int Cap = std::clamp(Tps * 10, 100, 4000);
                    m_vFentBotRecent.resize(Cap);
                    m_FentBotRecentHead = 0;
                    m_FentBotRecentCount = 0;
                }
                m_vFentBotRecent[m_FentBotRecentHead].m_Action = ActionId;
                m_vFentBotRecent[m_FentBotRecentHead].m_Obs = Obs;
                m_FentBotRecentHead = (m_FentBotRecentHead + 1) % (int)m_vFentBotRecent.size();
                m_FentBotRecentCount = std::min((int)m_vFentBotRecent.size(), m_FentBotRecentCount + 1);

                if(m_FentBotRecordActive && m_FentBotRecordHandle)
                {
                    io_write(m_FentBotRecordHandle, &ActionId, (int)sizeof(ActionId));
                    io_write(m_FentBotRecordHandle, Obs.data(), (int)(Obs.size() * sizeof(float)));
                    m_FentBotRecordWritten++;
                }
                if(m_FentBotClipActive && m_FentBotClipHandle)
                {
                    io_write(m_FentBotClipHandle, &ActionId, (int)sizeof(ActionId));
                    io_write(m_FentBotClipHandle, Obs.data(), (int)(Obs.size() * sizeof(float)));
                    m_FentBotClipWritten++;
                }
                if(m_FentBotSavePlrActive && m_FentBotSavePlrHandle)
                {
                    io_write(m_FentBotSavePlrHandle, &ActionId, (int)sizeof(ActionId));
                    io_write(m_FentBotSavePlrHandle, Obs.data(), (int)(Obs.size() * sizeof(float)));
                    m_FentBotSavePlrWritten++;
                }
            }
            if(g_Config.m_ClZzFentBotEnabled && g_Config.m_ClZzFentBotPyInfer && !SaveInBlockActive && !Client()->DummyConnected())
            {
                bool FrozenNow = Client()->m_IsLocalFrozen;
                if(CCharacter *pRegPredChar = m_RegularPredictedWorld.GetCharacterById(LocalId))
                        FrozenNow |= FreezePrediction::Frozen(*pRegPredChar) || m_aClients[LocalId].m_DeepFrozen || m_aClients[LocalId].m_LiveFrozen || m_aClients[LocalId].m_FreezeEnd > Client()->GameTick(DummyIndex);
                if(!FrozenNow && m_FentBotHasWaypoint)
                {
                        const vec2 Goal = (m_FentBotHasSubgoal ? m_FentBotSubgoal : m_FentBotWaypoint);
                        const vec2 Vel = m_aClients[LocalId].m_RegularPredicted.m_Vel;
                        int ActionId = -1;
                        if(FentBotPyInferAction(DummyIndex, LocalPos, Vel, Goal, ActionId))
                        {
                                static const vec2 s_aAimCands5[] = {
                                        vec2(0.0f, -1.0f),
                                        normalize(vec2(-0.4f, -1.0f)),
                                        normalize(vec2(0.4f, -1.0f)),
                                        vec2(-1.0f, 0.0f),
                                        vec2(1.0f, 0.0f),
                                };
                                const int AimCount = (int)std::size(s_aAimCands5);
                                const int AimIndex = ActionId % AimCount;
                                int Tmp = ActionId / AimCount;
                                const int HookBit = Tmp & 1;
                                Tmp >>= 1;
                                const int JumpBit = Tmp & 1;
                                Tmp >>= 1;
                                const int DirIndex = Tmp;
                                const int Dir = std::clamp(DirIndex - 1, -1, 1);

                                pInput->m_Direction = Dir;
                                const vec2 OutAim = s_aAimCands5[AimIndex];
                                pInput->m_TargetX = (int)round_to_int(OutAim.x * 1000.0f);
                                pInput->m_TargetY = (int)round_to_int(OutAim.y * 1000.0f);
                                if(!pInput->m_TargetX && !pInput->m_TargetY)
                                        pInput->m_TargetY = -1;
                                pInput->m_Hook = HookBit ? 1 : 0;
                                if(JumpBit)
                                        pInput->m_Jump = (pInput->m_Jump + 2) | 1;

                                ZzFentBotOverridesInput = true;
                                m_FentBotActive = true;
                        }
                }
            }
            if(g_Config.m_ClZzFentBotEnabled && !SaveInBlockActive)
            {
                bool FrozenNow = Client()->m_IsLocalFrozen;
                if(CCharacter *pRegPredChar = m_RegularPredictedWorld.GetCharacterById(LocalId))
                        FrozenNow |= FreezePrediction::Frozen(*pRegPredChar) || m_aClients[LocalId].m_DeepFrozen || m_aClients[LocalId].m_LiveFrozen || m_aClients[LocalId].m_FreezeEnd > Client()->GameTick(DummyIndex);

                if(!FrozenNow)
                {
                        const int NowTick = Client()->GameTick(DummyIndex);
                        if(g_Config.m_ClZzFentBotAimFollow)
                        {
                                static int s_LastFollowWpTick = -1000000;
                                static vec2 s_LastFollowWp = vec2(0.0f, 0.0f);
                                const int WpDebounceTicks = 5;
                                const float WpMinMove = 24.0f;
                                const float AimDist = 2000.0f;
                                const vec2 Desired = LocalPos + CurAim * AimDist;
                                vec2 HitPos;
                                vec2 Goal = Desired;
                                if(Collision()->IntersectLine(LocalPos, Desired, &HitPos, nullptr) != 0)
                                        Goal = HitPos;

                                for(int Back = 0; Back < 16; Back++)
                                {
                                        const int PureIndex = Collision()->GetPureMapIndex(Goal);
                                        if(PureIndex < 0)
                                                break;
                                        const int Tile = Collision()->GetTileIndex(PureIndex);
                                        const int FTile = Collision()->GetFrontTileIndex(PureIndex);
                                        const bool Bad = Tile == TILE_SOLID || Tile == TILE_NOHOOK || Tile == TILE_DEATH || Tile == TILE_FREEZE || Tile == TILE_DFREEZE || Tile == TILE_LFREEZE ||
                                                         FTile == TILE_SOLID || FTile == TILE_NOHOOK || FTile == TILE_DEATH || FTile == TILE_FREEZE || FTile == TILE_DFREEZE || FTile == TILE_LFREEZE;
                                        if(!Bad)
                                                break;
                                        Goal -= CurAim * 16.0f;
                                }

                                const bool EnoughTimePassed = (NowTick - s_LastFollowWpTick) >= WpDebounceTicks;
                                const bool MovedEnough = distance(s_LastFollowWp, Goal) >= WpMinMove;
                                if(!m_FentBotHasWaypoint || (EnoughTimePassed && MovedEnough))
                                {
                                        s_LastFollowWpTick = NowTick;
                                        s_LastFollowWp = Goal;
                                        m_FentBotWaypoint = Goal;
                                        m_FentBotHasWaypoint = true;
                                        m_FentBotPlanDirty = true;
                                        m_FentBotDistValid = false;
                                }
                        }

                        if(m_FentBotBcInfer && m_FentBotAiModelLoaded && m_FentBotHasWaypoint)
                        {
                                static const vec2 s_aAimCands[] = {
                                        vec2(0.0f, -1.0f),
                                        normalize(vec2(-0.4f, -1.0f)),
                                        normalize(vec2(0.4f, -1.0f)),
                                        vec2(-1.0f, 0.0f),
                                        vec2(1.0f, 0.0f),
                                        vec2(0.0f, 1.0f),
                                        normalize(vec2(-0.35f, 1.0f)),
                                        normalize(vec2(0.35f, 1.0f)),
                                        normalize(vec2(-0.7f, 1.0f)),
                                        normalize(vec2(0.7f, 1.0f)),
                                };

                                const vec2 Goal = (m_FentBotHasSubgoal ? m_FentBotSubgoal : m_FentBotWaypoint);
                                const vec2 Vel = m_aClients[LocalId].m_RegularPredicted.m_Vel;

                                auto EncodeTile = [&](int T) -> float {
                                        if(T == TILE_FREEZE || T == TILE_DFREEZE || T == TILE_LFREEZE)
                                                return 2.0f / 3.0f;
                                        if(T == TILE_DEATH) return 1.0f;
                                        if(T == TILE_SOLID || T == TILE_NOHOOK)
                                                return 1.0f / 3.0f;
                                        return 0.0f;
                                };

                                std::array<float, FENTBOT_OBS_DIM> Obs;
                                const vec2 dd = Goal - LocalPos;
                                Obs[0] = dd.x / 1000.0f;
                                Obs[1] = dd.y / 1000.0f;
                                Obs[2] = Vel.x / 1000.0f;
                                Obs[3] = Vel.y / 1000.0f;
                                const int W = Collision()->GetWidth();
                                const int H = Collision()->GetHeight();
                                const int Center = Collision()->GetPureMapIndex(LocalPos);
                                int cx = 0, cy = 0;
                                if(Center >= 0)
                                {
                                        cx = Center % W;
                                        cy = Center / W;
                                }
                                int o = 4;
                                for(int dy = -FENTBOT_GRID_R; dy <= FENTBOT_GRID_R; dy++)
                                {
                                        for(int dx = -FENTBOT_GRID_R; dx <= FENTBOT_GRID_R; dx++)
                                        {
                                                const int Idx = (std::clamp(cy + dy, 0, std::max(0, H - 1)) * W) + std::clamp(cx + dx, 0, std::max(0, W - 1));
                                                Obs[o++] = EncodeTile(Collision()->GetTileIndex(Idx));
                                                Obs[o++] = EncodeTile(Collision()->GetFrontTileIndex(Idx));
                                        }
                                }
                                {
                                        struct SCand
                                        {
                                                float m_D2;
                                                int m_Id;
                                        };
                                        SCand aCands[MAX_CLIENTS];
                                        int Num = 0;
                                        const float Radius = (float)(FENTBOT_PLAYER_RADIUS_TILES * 32);
                                        const float R2 = Radius * Radius;
                                        for(int i = 0; i < MAX_CLIENTS; i++)
                                        {
                                                if(i == LocalId || !m_Snap.m_aCharacters[i].m_Active)
                                                        continue;
                                                const vec2 d = m_aClients[i].m_RegularPredicted.m_Pos - LocalPos;
                                                const float d2 = dot(d, d);
                                                if(d2 < R2)
                                                        aCands[Num++] = {d2, i};
                                        }
                                        std::sort(aCands, aCands + Num, [](const SCand &A, const SCand &B) { return A.m_D2 < B.m_D2; });
                                        for(int k = 0; k < FENTBOT_PLAYERS_K; k++)
                                        {
                                                if(k < Num)
                                                {
                                                        const int Id = aCands[k].m_Id;
                                                        const vec2 P = m_aClients[Id].m_RegularPredicted.m_Pos;
                                                        const vec2 V = m_aClients[Id].m_RegularPredicted.m_Vel;
                                                        const vec2 d = P - LocalPos;
                                                        Obs[o++] = d.x / 1000.0f;
                                                        Obs[o++] = d.y / 1000.0f;
                                                        Obs[o++] = V.x / 1000.0f;
                                                        Obs[o++] = V.y / 1000.0f;
                                                }
                                                else
                                                {
                                                        Obs[o++] = 0;
                                                        Obs[o++] = 0;
                                                        Obs[o++] = 0;
                                                        Obs[o++] = 0;
                                                }
                                        }
                                }

                                float aH[FENTBOT_HIDDEN];
                                for(int i = 0; i < FENTBOT_HIDDEN; i++)
                                {
                                        float v = m_aFentBotPpoB1[i];
                                        const int Base = i * FENTBOT_OBS_DIM;
                                        for(int j = 0; j < FENTBOT_OBS_DIM; j++)
                                                v += m_aFentBotPpoW1[Base + j] * Obs[j];
                                        aH[i] = v > 0.0f ? v : 0.0f;
                                }

                                int BestAction = 0;
                                float BestScore = -1e18f;
                                for(int a = 0; a < FENTBOT_ACTIONS; a++)
                                {
                                        float q = m_aFentBotPpoBpi[a];
                                        const int Base = a * FENTBOT_HIDDEN;
                                        for(int i = 0; i < FENTBOT_HIDDEN; i++)
                                                q += m_aFentBotPpoWpi[Base + i] * aH[i];
                                        if(q > BestScore)
                                        {
                                                BestScore = q;
                                                BestAction = a;
                                        }
                                }

                                const int AimCount = (int)std::size(s_aAimCands);
                                const int AimIndex = BestAction % AimCount;
                                int Tmp = BestAction / AimCount;
                                const int HookBit = Tmp & 1;
                                Tmp >>= 1;
                                const int JumpBit = Tmp & 1;
                                Tmp >>= 1;
                                const int DirIndex = Tmp;

                                pInput->m_Direction = std::clamp(DirIndex - 1, -1, 1);
                                const vec2 OutAim = s_aAimCands[AimIndex];
                                pInput->m_TargetX = (int)round_to_int(OutAim.x * 1000.0f);
                                pInput->m_TargetY = (int)round_to_int(OutAim.y * 1000.0f);
                                if(!pInput->m_TargetX && !pInput->m_TargetY)
                                        pInput->m_TargetY = -1;
                                pInput->m_Hook = HookBit ? 1 : 0;
                                if(JumpBit)
                                        pInput->m_Jump = (pInput->m_Jump + 2) | 1;

                                ZzFentBotOverridesInput = true;
                                m_FentBotActive = true;
                        }
                }
            }

            if(g_Config.m_ClZzFentBotEnabled && ZzFentBotOverridesInput)
            {
                    const vec2 Goal = m_FentBotHasWaypoint ? (m_FentBotHasSubgoal ? m_FentBotSubgoal : m_FentBotWaypoint) : LocalPos;
                    FreezePrediction::Guard(m_RegularPredictedWorld, LocalId, *pInput, Goal);
            }

            static vec2 s_aLockedTileDir[NUM_DUMMIES] = {vec2(0.0f, 1.0f), vec2(0.0f, 1.0f)};
            static bool s_aHasLockedTileDir[NUM_DUMMIES] = {false, false};
            static bool s_aTileAimWasActive[NUM_DUMMIES] = {false, false};
            static bool s_aTileAimHookStarted[NUM_DUMMIES] = {false, false};
            if(SaveInBlockActive)
            {
                const float HookLen = (float)m_aTuning[DummyIndex].m_HookLength;
                const float ScanLen = HookLen + 6.0f;
                const float TeeRadius = CCharacterCore::PhysicalSize();
                if(!s_aHasLockedTileDir[DummyIndex])
                {
                    vec2 BestHitPos;
                    float BestScore = 1e18f;
                    bool Found = false;

                    const float HalfFovRad = 180.0f * (pi / 180.0f) * 0.5f;
                    const float MinTileAimDist = 4.0f;
                    const int Samples = 41;
                    const float AimAngle = angle(CurAim);
                    const float Step = Samples > 1 ? (HalfFovRad * 2.0f) / (float)(Samples - 1) : 0.0f;
                    for(int i = 0; i < Samples; i++)
                    {
                        const float AngleOffset = -HalfFovRad + Step * (float)i;
                        const vec2 Dir = direction(AimAngle + AngleOffset);
                        vec2 HitPos;
                        int TeleNr = 0;
                        const int Hit = Collision()->IntersectLineTeleHook(LocalPos, LocalPos + Dir * ScanLen, &HitPos, nullptr, &TeleNr);
                        if(Hit == 0 || Hit == TILE_NOHOOK || Hit == TILE_TELEINHOOK)
                            continue;
                        if(RayHitsAnyPlayer(LocalPos, HitPos))
                            continue;
                        const float Dist = distance(LocalPos, HitPos);
                        if(Dist < MinTileAimDist || Dist > HookLen + 6.0f)
                            continue;
                        const float Score = fabsf(AngleOffset) * 1000.0f + Dist;
                        if(Score < BestScore)
                        {
                            BestScore = Score;
                            BestHitPos = HitPos;
                            Found = true;
                        }
                    }

                    if(Found)
                    {
                        const vec2 ToHit = normalize(BestHitPos - LocalPos);
                        vec2 BestAimDir = ToHit;
                        static const float s_aNudges[] = {0.0f, 0.05f, -0.05f, 0.10f, -0.10f};
                        for(float Nudge : s_aNudges)
                        {
                            const vec2 TryDir = direction(angle(ToHit) + Nudge);
                            vec2 TryHitPos;
                            int TeleNr = 0;
                            const int TryHit = Collision()->IntersectLineTeleHook(LocalPos, LocalPos + TryDir * ScanLen, &TryHitPos, nullptr, &TeleNr);
                            if(TryHit == 0 || TryHit == TILE_NOHOOK || TryHit == TILE_TELEINHOOK)
                                continue;
                            if(RayHitsAnyPlayer(LocalPos, TryHitPos))
                                continue;
                            const float TryDist = distance(LocalPos, TryHitPos);
                            if(TryDist <= HookLen + 6.0f && TryDist >= MinTileAimDist)
                            {
                                BestAimDir = TryDir;
                                break;
                            }
                        }
                        s_aLockedTileDir[DummyIndex] = BestAimDir;
                        s_aHasLockedTileDir[DummyIndex] = true;
                    }
                }

                if(s_aHasLockedTileDir[DummyIndex])
                {
                    const vec2 Dir = s_aLockedTileDir[DummyIndex];
                    const bool Silent = g_Config.m_ClZzSaveInBlockSilent != 0;
                    const bool HookStartTick = !s_aTileAimHookStarted[DummyIndex];
                    if(Silent || HookStartTick)
                    {
                        pInput->m_TargetX = (int)round_to_int(Dir.x * 1000.0f);
                        pInput->m_TargetY = (int)round_to_int(Dir.y * 1000.0f);
                        if(!pInput->m_TargetX && !pInput->m_TargetY)
                            pInput->m_TargetY = 1;
                        if(!Silent)
                            m_Controls.m_aMousePos[DummyIndex] = Dir * 1000.0f;
                        m_Controls.m_aInputData[DummyIndex].m_TargetX = pInput->m_TargetX;
                        m_Controls.m_aInputData[DummyIndex].m_TargetY = pInput->m_TargetY;
                        m_Controls.m_aFastInput[DummyIndex].m_TargetX = pInput->m_TargetX;
                        m_Controls.m_aFastInput[DummyIndex].m_TargetY = pInput->m_TargetY;
                    }
                    pInput->m_Hook = 1;
                    m_Controls.m_aInputData[DummyIndex].m_Hook = 1;
                    m_Controls.m_aFastInput[DummyIndex].m_Hook = 1;
                    ZzAutoUnfreezeOverridesInput = true;
                    s_aTileAimWasActive[DummyIndex] = true;
                    s_aTileAimHookStarted[DummyIndex] = true;
                }
            }
            else
            {
                s_aHasLockedTileDir[DummyIndex] = false;
                if(s_aTileAimWasActive[DummyIndex])
                {
                    pInput->m_Hook = 0;
                    m_Controls.m_aInputData[DummyIndex].m_Hook = 0;
                    m_Controls.m_aFastInput[DummyIndex].m_Hook = 0;
                }
                s_aTileAimWasActive[DummyIndex] = false;
                s_aTileAimHookStarted[DummyIndex] = false;
            }

            {
                static int s_aBalanceTarget[NUM_DUMMIES] = {-1, -1};
                static int s_aBalanceDirection[NUM_DUMMIES] = {0, 0};
                static int s_aBalanceDecisionTick[NUM_DUMMIES] = {-1, -1};
                static float s_aBalanceTargetVelX[NUM_DUMMIES] = {0.0f, 0.0f};
                static float s_aBalanceTargetAccelX[NUM_DUMMIES] = {0.0f, 0.0f};
                static int s_aBalanceFire[NUM_DUMMIES] = {0, 0};
                static int s_aBalanceFireTick[NUM_DUMMIES] = {-1, -1};
                static bool s_aBalanceFireHeld[NUM_DUMMIES] = {false, false};
                int &BalanceTarget = s_aBalanceTarget[DummyIndex];
                int &BalanceDirection = s_aBalanceDirection[DummyIndex];
                const int UnassistedDirection = pInput->m_Direction;
                if(!g_Config.m_ClZzBalanceBot || ZzFentBotOverridesInput)
                {
                    BalanceTarget = -1;
                    BalanceDirection = 0;
                    s_aBalanceDecisionTick[DummyIndex] = -1;
                    s_aBalanceTargetAccelX[DummyIndex] = 0.0f;
                    s_aBalanceFire[DummyIndex] = pInput->m_Fire;
                    s_aBalanceFireTick[DummyIndex] = -1;
                    s_aBalanceFireHeld[DummyIndex] = false;
                    m_Controls.m_aFastInput[DummyIndex].m_Direction = UnassistedDirection;
                }
                else
                {
                    CCharacter *pBalanceChar = m_RegularPredictedWorld.GetCharacterById(LocalId);
                    const float TeeSize = CCharacterCore::PhysicalSize();
                    auto IsSupportCandidate = [&](int ClientId, bool Retain) {
                        if(ClientId < 0 || ClientId >= MAX_CLIENTS || ClientId == LocalId || !m_Snap.m_aCharacters[ClientId].m_Active)
                            return false;
                        if(pBalanceChar && !pBalanceChar->CanCollide(ClientId))
                            return false;
                        const vec2 Delta = m_aClients[ClientId].m_RegularPredicted.m_Pos - LocalPos;
                        const float MaxHorizontal = TeeSize * (Retain ? 1.75f : 1.35f);
                        const float MinVertical = TeeSize * (Retain ? 0.35f : 0.50f);
                        const float MaxVertical = TeeSize * (Retain ? 1.90f : 1.65f);
                        return Delta.y >= MinVertical && Delta.y <= MaxVertical && fabsf(Delta.x) <= MaxHorizontal;
                    };

                    const int PreviousTarget = BalanceTarget;
                    if(!IsSupportCandidate(BalanceTarget, true))
                        BalanceTarget = -1;
                    if(BalanceTarget < 0 && m_aClients[LocalId].m_RegularPredicted.m_Vel.y >= -1.5f)
                    {
                        float BestScore = std::numeric_limits<float>::infinity();
                        for(int ClientId = 0; ClientId < MAX_CLIENTS; ClientId++)
                        {
                            if(!IsSupportCandidate(ClientId, false))
                                continue;
                            const vec2 Delta = m_aClients[ClientId].m_RegularPredicted.m_Pos - LocalPos;
                            const float Score = fabsf(Delta.x) + fabsf(Delta.y - TeeSize) * 0.45f;
                            if(Score < BestScore)
                            {
                                BestScore = Score;
                                BalanceTarget = ClientId;
                            }
                        }
                    }

                    if(BalanceTarget < 0)
                    {
                        BalanceDirection = 0;
                        s_aBalanceDecisionTick[DummyIndex] = -1;
                        pInput->m_Direction = UnassistedDirection;
                        m_Controls.m_aFastInput[DummyIndex].m_Direction = UnassistedDirection;
                    }
                    else
                    {
                        const vec2 TargetPos = m_aClients[BalanceTarget].m_RegularPredicted.m_Pos;
                        const vec2 TargetVel = m_aClients[BalanceTarget].m_RegularPredicted.m_Vel;
                        const vec2 LocalVel = m_aClients[LocalId].m_RegularPredicted.m_Vel;
                        const float CenterError = LocalPos.x - TargetPos.x;
                        const float RelativeVelX = LocalVel.x - TargetVel.x;
                        const int DecisionTick = Client()->PredGameTick(DummyIndex);
                        if(BalanceTarget != PreviousTarget)
                        {
                            BalanceDirection = 0;
                            s_aBalanceDecisionTick[DummyIndex] = -1;
                            s_aBalanceTargetVelX[DummyIndex] = TargetVel.x;
                            s_aBalanceTargetAccelX[DummyIndex] = 0.0f;
                        }
                        if(s_aBalanceDecisionTick[DummyIndex] != DecisionTick)
                        {
                            s_aBalanceDecisionTick[DummyIndex] = DecisionTick;
                            const float AirMaxSpeed = maximum(0.01f, (float)m_aTuning[DummyIndex].m_AirControlSpeed);
                            const float AirAccel = maximum(0.01f, (float)m_aTuning[DummyIndex].m_AirControlAccel);
                            const float AirFriction = std::clamp((float)m_aTuning[DummyIndex].m_AirFriction, 0.0f, 1.0f);
                            const float ObservedTargetAccel = std::clamp(TargetVel.x - s_aBalanceTargetVelX[DummyIndex], -AirAccel * 1.5f, AirAccel * 1.5f);
                            s_aBalanceTargetAccelX[DummyIndex] = mix(s_aBalanceTargetAccelX[DummyIndex], ObservedTargetAccel, 0.55f);
                            s_aBalanceTargetVelX[DummyIndex] = TargetVel.x;

                            const int PredictionHorizon = std::clamp(5 + round_to_int(fabsf(RelativeVelX) * 0.65f), 5, 11);
                            float BestScore = std::numeric_limits<float>::infinity();
                            int BestDirection = 0;
                            for(int CandidateDirection = -1; CandidateDirection <= 1; CandidateDirection++)
                            {
                                float SimLocalX = LocalPos.x;
                                float SimTargetX = TargetPos.x;
                                float SimLocalVelX = LocalVel.x;
                                float SimTargetVelX = TargetVel.x;
                                float SimTargetAccelX = s_aBalanceTargetAccelX[DummyIndex];
                                float Score = CandidateDirection == BalanceDirection ? 0.0f : 1.2f;
                                for(int Tick = 1; Tick <= PredictionHorizon; Tick++)
                                {
                                    if(CandidateDirection < 0)
                                        SimLocalVelX = SaturatedAdd(-AirMaxSpeed, AirMaxSpeed, SimLocalVelX, -AirAccel);
                                    else if(CandidateDirection > 0)
                                        SimLocalVelX = SaturatedAdd(-AirMaxSpeed, AirMaxSpeed, SimLocalVelX, AirAccel);
                                    else
                                        SimLocalVelX *= AirFriction;

                                    SimTargetVelX += SimTargetAccelX;
                                    SimTargetAccelX *= 0.72f;
                                    SimLocalX += SimLocalVelX;
                                    SimTargetX += SimTargetVelX;
                                    const float Error = SimLocalX - SimTargetX;
                                    const float SimRelativeVel = SimLocalVelX - SimTargetVelX;
                                    const float TickWeight = 1.0f + (float)Tick * 0.28f;
                                    Score += Error * Error * TickWeight + SimRelativeVel * SimRelativeVel * 3.5f;
                                    const float EdgeOverflow = maximum(0.0f, fabsf(Error) - TeeSize * 0.42f);
                                    Score += EdgeOverflow * EdgeOverflow * 90.0f;
                                }
                                const float TerminalError = SimLocalX - SimTargetX;
                                Score += TerminalError * TerminalError * 5.0f;
                                if(Score < BestScore)
                                {
                                    BestScore = Score;
                                    BestDirection = CandidateDirection;
                                }
                            }

                            if(fabsf(CenterError) < 0.8f && fabsf(RelativeVelX) < 0.22f)
                                BestDirection = 0;
                            BalanceDirection = BestDirection;
                        }
                        pInput->m_Direction = BalanceDirection;
                        m_Controls.m_aFastInput[DummyIndex].m_Direction = BalanceDirection;
                    }

                    const bool UserHoldingFire = (OrigInput.m_Fire & 1) != 0;
                    const int ActiveWeapon = pBalanceChar ? pBalanceChar->GetActiveWeapon() : m_Snap.m_pLocalCharacter->m_Weapon;
                    const bool GunNeedsRepeat = ActiveWeapon == WEAPON_GUN && (!pBalanceChar || !pBalanceChar->Core()->m_Jetpack);
                    const bool RepeatableWeapon = ActiveWeapon == WEAPON_HAMMER || GunNeedsRepeat;
                    const bool AmmoAvailable = ActiveWeapon == WEAPON_HAMMER || m_Snap.m_pLocalCharacter->m_AmmoCount != 0;
                    const bool WeaponReady = !pBalanceChar || pBalanceChar->GetReloadTimer() <= 0;
                    const int FireTick = Client()->PredGameTick(DummyIndex);
                    if(BalanceTarget >= 0 && UserHoldingFire && RepeatableWeapon && AmmoAvailable)
                    {
                        if(!s_aBalanceFireHeld[DummyIndex])
                        {
                            s_aBalanceFire[DummyIndex] = pInput->m_Fire;
                            s_aBalanceFireTick[DummyIndex] = FireTick;
                            s_aBalanceFireHeld[DummyIndex] = true;
                        }
                        else if(WeaponReady && s_aBalanceFireTick[DummyIndex] != FireTick)
                        {
                            s_aBalanceFire[DummyIndex] = ((s_aBalanceFire[DummyIndex] + 2) | 1) & INPUT_STATE_MASK;
                            s_aBalanceFireTick[DummyIndex] = FireTick;
                        }
                        pInput->m_Fire = s_aBalanceFire[DummyIndex];
                        m_Controls.m_aFastInput[DummyIndex].m_Fire = pInput->m_Fire;
                    }
                    else
                    {
                        s_aBalanceFire[DummyIndex] = pInput->m_Fire;
                        s_aBalanceFireTick[DummyIndex] = -1;
                        s_aBalanceFireHeld[DummyIndex] = false;
                        m_Controls.m_aFastInput[DummyIndex].m_Fire = pInput->m_Fire;
                    }
                }
            }

            // Correct manual shotgun shots without changing fire or weapon selection.
            {
                static int PreviousFire[NUM_DUMMIES]={};
                const bool ManualFire=(OrigInput.m_Fire&1) || CountInput(PreviousFire[DummyIndex],OrigInput.m_Fire).m_Presses>0;
                PreviousFire[DummyIndex]=OrigInput.m_Fire;
                struct SShotgunCache {
                    int m_Tick=-1,m_Id=-1,m_Move=0,m_Jump=0,m_Hook=0,m_X=0,m_Y=0,m_Snapshot=-1,m_Target=-1;
                    vec2 m_Pos{},m_Vel{};
                    std::optional<vec2> m_Aim;
                };
                static SShotgunCache Caches[NUM_DUMMIES];
                auto &Cache=Caches[DummyIndex];
                auto *Char=m_RegularPredictedWorld.GetCharacterById(LocalId);
                const bool Enabled=MioPremiumFeature(g_Config.m_ClZzAutoShotgun) && ManualFire && Char &&
                    Char->GetActiveWeapon()==WEAPON_SHOTGUN && (!pInput->m_WantedWeapon || pInput->m_WantedWeapon==WEAPON_SHOTGUN+1) &&
                    !ZzFentBotOverridesInput && !ZzAutoUnfreezeOverridesInput && !m_WFlyViewActive && !m_SoloFlyViewActive &&
                    !FreezePrediction::Frozen(*Char) && (!pInput->m_Hook || Char->Core()->m_HookState!=HOOK_IDLE) &&
                    Char->GetWeaponGot(WEAPON_SHOTGUN) && Char->GetWeaponAmmo(WEAPON_SHOTGUN)!=0 && Char->GetReloadTimer()==0 &&
                    !m_Menus.IsActive() && !m_GameConsole.IsActive() && (!m_Chat.IsActive() || g_Config.m_ClMioMultiTask);
                if(Enabled) {
                    const int Tick=Client()->PredGameTick(DummyIndex);
                    const vec2 Mouse=m_Controls.m_aMousePos[DummyIndex];
                    const int X=round_to_int(Mouse.x),Y=round_to_int(Mouse.y);
                    if(Cache.m_Tick!=Tick || Cache.m_Id!=LocalId || Cache.m_Move!=pInput->m_Direction || Cache.m_Jump!=pInput->m_Jump ||
                        Cache.m_Hook!=pInput->m_Hook || Cache.m_X!=X || Cache.m_Y!=Y || Cache.m_Target!=g_Config.m_ClMioShotgunTarget ||
                        Cache.m_Snapshot!=Client()->GameTick(DummyIndex) || Cache.m_Pos!=Char->Core()->m_Pos || Cache.m_Vel!=Char->Core()->m_Vel) {
                        Cache.m_Aim=g_Config.m_ClMioShotgunTarget==0 ?
                            MioWeaponAssists::ShotgunBoost(m_RegularPredictedWorld,LocalId,*pInput,MioAimFov::Direction(Mouse),true) :
                            MioWeaponAssists::FindWeaponAim(m_RegularPredictedWorld,LocalId,WEAPON_SHOTGUN,*pInput,Mouse,pi*.25f,false);
                        Cache.m_Tick=Tick; Cache.m_Id=LocalId; Cache.m_Move=pInput->m_Direction; Cache.m_Jump=pInput->m_Jump;
                        Cache.m_Hook=pInput->m_Hook; Cache.m_X=X; Cache.m_Y=Y; Cache.m_Target=g_Config.m_ClMioShotgunTarget;
                        Cache.m_Snapshot=Client()->GameTick(DummyIndex); Cache.m_Pos=Char->Core()->m_Pos; Cache.m_Vel=Char->Core()->m_Vel;
                    }
                    if(Cache.m_Aim) {
                        pInput->m_TargetX=round_to_int(Cache.m_Aim->x*1000.f); pInput->m_TargetY=round_to_int(Cache.m_Aim->y*1000.f);
                        ZzAutoUnfreezeOverridesInput=true;
                    }
                } else Cache={};
            }

            // ── AUTO-UNFREEZE / AUTO-SHOTGUN CACHED LOGIC ───────────────────────
            // This entire block is cached per AnalysisTick to prevent multiple heavy raycasts per frame.
            {
                constexpr int AutoUnfreezeMaxPredictTicks = 96;
                constexpr int AutoUnfreezeTriggerTicks = 40;
                constexpr int AutoUnfreezeDebugMaxCandidates = 1024;
                vec2 aAutoUnfreezeDebugCandidateDir[AutoUnfreezeDebugMaxCandidates];
                int aAutoUnfreezeDebugCandidateDelay[AutoUnfreezeDebugMaxCandidates] = {};
                float aAutoUnfreezeDebugCandidateQuality[AutoUnfreezeDebugMaxCandidates] = {};
                int AutoUnfreezeDebugCandidateCount = 0;
                int AutoUnfreezeDebugExactTested = 0;
                int AutoUnfreezeDebugExactAccepted = -1;
                int AutoUnfreezeDebugPhase0HitDelay = -1;
                int AutoUnfreezeDebugPhase1HitDelay = -1;
                int AutoUnfreezeDebugPhase2HitDelay = -1;
                int aAutoUnfreezeDebugPredictionLeads[3] = {-1, -1, -1};
                int AutoUnfreezeDebugPredictionLeadCount = 0;
                static int s_aPrevUserFire[NUM_DUMMIES] = {0, 0};
                static bool s_aAutoUnfreezeReleasePending[NUM_DUMMIES] = {false, false};
                static int s_aAutoUnfreezeInjectedFire[NUM_DUMMIES] = {-1, -1};
                static int s_aAutoUnfreezeInjectedTick[NUM_DUMMIES] = {-1, -1};
                static int s_aAutoUnfreezeAnalysisTick[NUM_DUMMIES] = {-1, -1};
                static int s_aAutoUnfreezePredictionTicks[NUM_DUMMIES] = {0, 0};
                static bool s_aAutoUnfreezePathValid[NUM_DUMMIES] = {false, false};
                static bool s_aAutoUnfreezeNearFreeze[NUM_DUMMIES] = {false, false};
                static bool s_aAutoUnfreezeWillFreezeSoon[NUM_DUMMIES] = {false, false};
                static int s_aAutoUnfreezeFirstFreezeDelay[NUM_DUMMIES] = {AutoUnfreezeMaxPredictTicks, AutoUnfreezeMaxPredictTicks};
                static vec2 s_aaAutoUnfreezePredPos[NUM_DUMMIES][AutoUnfreezeMaxPredictTicks];
                static bool s_aaAutoUnfreezePredCanUnfreeze[NUM_DUMMIES][AutoUnfreezeMaxPredictTicks] = {};
                static vec2 s_aaaAutoUnfreezePredPlayerPos[NUM_DUMMIES][AutoUnfreezeMaxPredictTicks][MAX_CLIENTS];
                static bool s_aaaAutoUnfreezePredPlayerActive[NUM_DUMMIES][AutoUnfreezeMaxPredictTicks][MAX_CLIENTS] = {};
                static int s_aAutoUnfreezePingSampleTick[NUM_DUMMIES] = {-1, -1};
                static float s_aAutoUnfreezeSmoothedPingTicks[NUM_DUMMIES] = {0.0f, 0.0f};
                static int s_aAutoUnfreezeSolutionValidatedTick[NUM_DUMMIES] = {-1, -1};
                static bool s_aAutoUnfreezeSolutionFound[NUM_DUMMIES] = {false, false};
                static int s_aAutoUnfreezeSolutionHitDelay[NUM_DUMMIES] = {0, 0};
                static int s_aAutoUnfreezeSolutionBounces[NUM_DUMMIES] = {0, 0};
                static vec2 s_aAutoUnfreezeSolutionDir[NUM_DUMMIES] = {vec2(0.0f, -1.0f), vec2(0.0f, -1.0f)};
                static bool s_aAutoUnfreezeLaserInFlight[NUM_DUMMIES] = {false, false};
                static int s_aAutoUnfreezeLaserShotTick[NUM_DUMMIES] = {-1, -1};
                static int s_aAutoUnfreezeLaserExpectedHitTick[NUM_DUMMIES] = {-1, -1};
                static int s_aAutoUnfreezeLaserExpireTick[NUM_DUMMIES] = {-1, -1};
                static int s_aAutoUnfreezeAttackTickAtShot[NUM_DUMMIES] = {-1, -1};
                static int s_aAutoUnfreezeConfirmDeadlineTick[NUM_DUMMIES] = {-1, -1};
                static bool s_aAutoUnfreezeLaserConfirmed[NUM_DUMMIES] = {false, false};
                static vec2 s_aAutoUnfreezeLaserDir[NUM_DUMMIES] = {vec2(0.0f, -1.0f), vec2(0.0f, -1.0f)};
                static int s_aAutoUnfreezeEstimatedServerShotTick[NUM_DUMMIES] = {-1, -1};
                static int s_aAutoUnfreezePredictionLead[NUM_DUMMIES] = {0, 0};

                s_aPrevUserFire[DummyIndex] = OrigInput.m_Fire;
                const bool ManualAutoShotgun = false; // Auto shotgun uses the native boost planner above.

                CCharacter *pLocalPredChar = m_RegularPredictedWorld.GetCharacterById(LocalId);
                const bool FrozenNow = m_aClients[LocalId].m_FreezeEnd > Client()->GameTick(DummyIndex);

                const bool HardFrozen = (pLocalPredChar && pLocalPredChar->Core()->m_DeepFrozen) || m_aClients[LocalId].m_DeepFrozen || m_aClients[LocalId].m_LiveFrozen;
                vec2 *pAutoUnfreezePredPos = s_aaAutoUnfreezePredPos[DummyIndex];
                bool *pAutoUnfreezePredCanUnfreeze = s_aaAutoUnfreezePredCanUnfreeze[DummyIndex];
                const int MaxBounces = std::clamp((int)m_aTuning[DummyIndex].m_LaserBounceNum, 0, 32);
                const double DelayMs = (double)m_aTuning[DummyIndex].m_LaserBounceDelay;
                const int DelayTicks = (int)floor((double)SERVER_TICK_SPEED * (DelayMs / 1000.0) + 1e-6) + 1;
                const int AnalysisTick = Client()->PredGameTick(DummyIndex);
                s_aAutoUnfreezePredictionLead[DummyIndex] = std::clamp(AnalysisTick - Client()->GameTick(DummyIndex), 0, AUTO_UNFREEZE_MAX_PREDICTION_LEAD);
                s_aAutoUnfreezeEstimatedServerShotTick[DummyIndex] = AnalysisTick - s_aAutoUnfreezePredictionLead[DummyIndex];
                // Delayed snapshot ACKs change the displayed ping, not input prediction.
                const int SnapshotPingMs = !MioPremiumFeature(g_Config.m_ClMioFakePing) && m_Snap.m_pLocalInfo ? std::clamp(m_Snap.m_pLocalInfo->m_Latency, 0, 400) : 0;
                const int PredictionTimeMs = std::clamp(Client()->GetPredictionTime(), 0, 400);
                const int RawPingCompTicks = std::clamp((maximum(SnapshotPingMs, PredictionTimeMs) * SERVER_TICK_SPEED + 1999) / 2000, 0, 10);
                if(s_aAutoUnfreezePingSampleTick[DummyIndex] != AnalysisTick)
                {
                    s_aAutoUnfreezePingSampleTick[DummyIndex] = AnalysisTick;
                    if((float)RawPingCompTicks > s_aAutoUnfreezeSmoothedPingTicks[DummyIndex])
                        s_aAutoUnfreezeSmoothedPingTicks[DummyIndex] = (float)RawPingCompTicks;
                    else
                        s_aAutoUnfreezeSmoothedPingTicks[DummyIndex] = mix(s_aAutoUnfreezeSmoothedPingTicks[DummyIndex], (float)RawPingCompTicks, 0.12f);
                }
                const int PingCompTicks = std::clamp(round_to_int(s_aAutoUnfreezeSmoothedPingTicks[DummyIndex]), 0, 10);
                const int PingUncertaintyTicks = maximum(SnapshotPingMs, PredictionTimeMs) >= 140 ? 2 : 1;
                const int PredictionTicks = std::clamp(maximum(AutoUnfreezeTriggerTicks + PingCompTicks, PingCompTicks + MaxBounces * DelayTicks + 2), 1, AutoUnfreezeMaxPredictTicks);
                const vec2 SnapshotPos((float)m_Snap.m_pLocalCharacter->m_X, (float)m_Snap.m_pLocalCharacter->m_Y);
                const float PredictionError = pLocalPredChar ? distance(pLocalPredChar->Core()->m_Pos, SnapshotPos) : std::numeric_limits<float>::infinity();
                const float MaxPredictionError = 96.0f + (pLocalPredChar ? length(pLocalPredChar->Core()->m_Vel) * (float)maximum(1, PingCompTicks) : 0.0f);
                const bool PredictionCoherent = pLocalPredChar && PredictionError <= MaxPredictionError;
                if(!PredictionCoherent)
                {
                    s_aAutoUnfreezePathValid[DummyIndex] = false;
                    s_aAutoUnfreezeNearFreeze[DummyIndex] = false;
                    s_aAutoUnfreezeWillFreezeSoon[DummyIndex] = false;
                    s_aAutoUnfreezeFirstFreezeDelay[DummyIndex] = AutoUnfreezeMaxPredictTicks;
                    s_aAutoUnfreezeSolutionFound[DummyIndex] = false;
                    s_aAutoUnfreezeSolutionValidatedTick[DummyIndex] = -1;
                }

                if(s_aAutoUnfreezeLaserInFlight[DummyIndex] && !s_aAutoUnfreezeLaserConfirmed[DummyIndex] && m_Snap.m_pLocalCharacter)
                {
                    if(m_Snap.m_pLocalCharacter->m_AttackTick != s_aAutoUnfreezeAttackTickAtShot[DummyIndex] && m_Snap.m_pLocalCharacter->m_Weapon == WEAPON_LASER)
                        s_aAutoUnfreezeLaserConfirmed[DummyIndex] = true;
                    else if(Client()->GameTick(DummyIndex) > s_aAutoUnfreezeConfirmDeadlineTick[DummyIndex])
                        s_aAutoUnfreezeLaserInFlight[DummyIndex] = false;
                }

                if(!g_Config.m_ClZzAutoUnfreeze || AnalysisTick < s_aAutoUnfreezeLaserShotTick[DummyIndex] || AnalysisTick > s_aAutoUnfreezeLaserExpireTick[DummyIndex])
                {
                    s_aAutoUnfreezeLaserInFlight[DummyIndex] = false;
                    s_aAutoUnfreezeLaserShotTick[DummyIndex] = -1;
                    s_aAutoUnfreezeLaserExpectedHitTick[DummyIndex] = -1;
                    s_aAutoUnfreezeLaserExpireTick[DummyIndex] = -1;
                    s_aAutoUnfreezeAttackTickAtShot[DummyIndex] = -1;
                    s_aAutoUnfreezeConfirmDeadlineTick[DummyIndex] = -1;
                    s_aAutoUnfreezeLaserConfirmed[DummyIndex] = false;
                }

                // Old cl_zz_auto_unfreeze is disabled: superseded by CAutoUnfreeze
                const bool AutoUnfreezeActive = false;
                const bool AutoUnfreezePreparing = false;
                
                bool ReleasedAutoUnfreezeThisTick = false;
                if(s_aAutoUnfreezeReleasePending[DummyIndex])
                {
                    if(AnalysisTick != s_aAutoUnfreezeInjectedTick[DummyIndex])
                    {
                        pInput->m_Fire = (s_aAutoUnfreezeInjectedFire[DummyIndex] + 1) & INPUT_STATE_MASK;
                        s_aAutoUnfreezeReleasePending[DummyIndex] = false;
                        s_aAutoUnfreezeInjectedFire[DummyIndex] = -1;
                        s_aAutoUnfreezeInjectedTick[DummyIndex] = -1;
                        ReleasedAutoUnfreezeThisTick = true;
                    }
                    else
                    {
                        pInput->m_Fire = s_aAutoUnfreezeInjectedFire[DummyIndex];
                        pInput->m_TargetX = round_to_int(s_aAutoUnfreezeLaserDir[DummyIndex].x * 1000.0f);
                        pInput->m_TargetY = round_to_int(s_aAutoUnfreezeLaserDir[DummyIndex].y * 1000.0f);
                        if(!pInput->m_TargetX && !pInput->m_TargetY)
                            pInput->m_TargetY = 1;
                    }
                    ZzAutoUnfreezeOverridesInput = true;
                }

                if((ManualAutoShotgun || AutoUnfreezeActive || AutoUnfreezePreparing) && !ReleasedAutoUnfreezeThisTick && !ZzFentBotOverridesInput && !ZzAutoUnfreezeOverridesInput && m_Snap.m_pLocalCharacter)
                {
                    const int ActiveWeapon = pLocalPredChar ? pLocalPredChar->GetActiveWeapon() : m_Snap.m_pLocalCharacter->m_Weapon;
                    const int RequiredWeapon = AutoUnfreezeActive || AutoUnfreezePreparing ? WEAPON_LASER : WEAPON_SHOTGUN;
                    const bool WeaponReady = !pLocalPredChar || pLocalPredChar->GetReloadTimer() <= 0;
                    const bool HasRequiredWeapon = !pLocalPredChar || pLocalPredChar->GetWeaponGot(RequiredWeapon);
                    const bool RequestsRequiredWeapon = ActiveWeapon != RequiredWeapon && HasRequiredWeapon;
                    const bool SwitchesRequiredWeaponNow = RequestsRequiredWeapon && WeaponReady;
                    if(RequestsRequiredWeapon)
                    {
                        pInput->m_WantedWeapon = RequiredWeapon + 1;
                        ZzAutoUnfreezeOverridesInput = true;
                    }

                    if((ManualAutoShotgun || AutoUnfreezeActive) && (ActiveWeapon == RequiredWeapon || SwitchesRequiredWeaponNow) && WeaponReady && HasRequiredWeapon)
                    {
                        // --- CACHE CHECK: Only run heavy calculation ONCE per tick ---
                        static int s_aLastHeavyCalcTick[NUM_DUMMIES] = {-1, -1};
                        const bool IsCachedTick = (s_aLastHeavyCalcTick[DummyIndex] == AnalysisTick);
                        s_aLastHeavyCalcTick[DummyIndex] = AnalysisTick;

                        if(!IsCachedTick)
                        {
                            // HEAVY CALCULATION BLOCK START
                            if(s_aAutoUnfreezeAnalysisTick[DummyIndex] != AnalysisTick)
                            {
                                const bool HadAutoUnfreezeRisk = s_aAutoUnfreezeNearFreeze[DummyIndex] || s_aAutoUnfreezeWillFreezeSoon[DummyIndex];
                                const bool RunAutoUnfreezePrediction = HadAutoUnfreezeRisk || (AnalysisTick & 1) == 0;
                                s_aAutoUnfreezeAnalysisTick[DummyIndex] = AnalysisTick;
                                s_aAutoUnfreezePredictionTicks[DummyIndex] = 0;
                                s_aAutoUnfreezePathValid[DummyIndex] = false;
                                s_aAutoUnfreezeNearFreeze[DummyIndex] = false;
                                s_aAutoUnfreezeWillFreezeSoon[DummyIndex] = false;
                                s_aAutoUnfreezeFirstFreezeDelay[DummyIndex] = AutoUnfreezeMaxPredictTicks;
                                if(false && g_Config.m_ClZzAutoUnfreeze && RunAutoUnfreezePrediction && !s_aAutoUnfreezeLaserInFlight[DummyIndex] && PredictionCoherent && !FrozenNow && !HardFrozen && MaxBounces > 0 && pLocalPredChar->GetWeaponGot(WEAPON_LASER))
                                {
                                    std::fill_n(pAutoUnfreezePredCanUnfreeze, PredictionTicks, false);
                                    for(int Tick = 0; Tick < PredictionTicks; Tick++)
                                        std::fill_n(s_aaaAutoUnfreezePredPlayerActive[DummyIndex][Tick], MAX_CLIENTS, false);

                                    CGameWorld SimWorld;
                                    SimWorld.CopyWorldClean(&m_RegularPredictedWorld);
                                    SimWorld.m_WorldConfig.m_IsDDRace = true;
                                    SimWorld.m_WorldConfig.m_IsVanilla = false;
                                    SimWorld.m_WorldConfig.m_PredictDDRace = true;
                                    SimWorld.m_WorldConfig.m_PredictTiles = true;
                                    SimWorld.m_WorldConfig.m_PredictFreeze = 1;
                                    SimWorld.m_GameTick = AnalysisTick;
                                    CCharacter *pSimChar = SimWorld.GetCharacterById(LocalId);
                                    CNetObj_PlayerInput SimInput = *pInput;
                                    if(SimInput.m_Fire & 1)
                                        SimInput.m_Fire = (SimInput.m_Fire + 1) & INPUT_STATE_MASK;
                                    SimInput.m_WantedWeapon = 0;
                                    SimInput.m_NextWeapon = 0;
                                    SimInput.m_PrevWeapon = 0;

                                    bool WasFrozen = false;
                                    bool ExactPathValid = pSimChar != nullptr;
                                    int SimulatedTicks = 0;
                                    for(int Tick = 0; Tick < PredictionTicks && ExactPathValid; Tick++)
                                    {
                                        SimulatedTicks = Tick + 1;
                                        pAutoUnfreezePredPos[Tick] = pSimChar->Core()->m_Pos;
                                        for(int ClientId = 0; ClientId < MAX_CLIENTS; ClientId++)
                                        {
                                            CCharacter *pSimPlayer = SimWorld.GetCharacterById(ClientId);
                                            if(!pSimPlayer)
                                                continue;
                                            s_aaaAutoUnfreezePredPlayerActive[DummyIndex][Tick][ClientId] = true;
                                            s_aaaAutoUnfreezePredPlayerPos[DummyIndex][Tick][ClientId] = pSimPlayer->Core()->m_Pos;
                                        }

                                        const bool TouchingFreeze = DmdIsFreezeAtPoint(Collision(), pSimChar->Core()->m_Pos, &SimWorld.Switchers(), pSimChar->Team());
                                        const bool ApproachingFreeze = length(pSimChar->Core()->m_Vel) > 0.05f &&
                                            DmdIsFreezeNearTee(Collision(), pSimChar->Core()->m_Pos, &SimWorld.Switchers(), pSimChar->Team());
                                        const bool PredFrozen = pSimChar->m_FreezeTime > 0 || pSimChar->Core()->m_IsInFreeze;
                                        const bool PredHardFrozen = pSimChar->Core()->m_DeepFrozen || pSimChar->Core()->m_LiveFrozen;
                                        WasFrozen |= PredFrozen || TouchingFreeze;
                                        pAutoUnfreezePredCanUnfreeze[Tick] = WasFrozen && pSimChar->m_FreezeTime > 0 && !TouchingFreeze && !PredHardFrozen;
                                        if(Tick < AutoUnfreezeTriggerTicks + PingCompTicks && ApproachingFreeze)
                                            s_aAutoUnfreezeNearFreeze[DummyIndex] = true;
                                        if(Tick < AutoUnfreezeTriggerTicks + PingCompTicks && (PredFrozen || TouchingFreeze))
                                        {
                                            s_aAutoUnfreezeWillFreezeSoon[DummyIndex] = true;
                                            s_aAutoUnfreezeFirstFreezeDelay[DummyIndex] = minimum(s_aAutoUnfreezeFirstFreezeDelay[DummyIndex], Tick);
                                        }
                                        if(PredHardFrozen)
                                        {
                                            ExactPathValid = false;
                                            break;
                                        }
                                        if(Tick + 1 >= minimum(PredictionTicks, AutoUnfreezeTriggerTicks + PingCompTicks) && !s_aAutoUnfreezeWillFreezeSoon[DummyIndex])
                                            break;

                                        if(Tick + 1 < PredictionTicks)
                                        {
                                            pSimChar->OnPredictedInput(&SimInput);
                                            SimWorld.m_GameTick = AnalysisTick + Tick + 1;
                                            SimWorld.Tick();
                                            pSimChar = SimWorld.GetCharacterById(LocalId);
                                            ExactPathValid = pSimChar != nullptr;
                                        }
                                    }
                                    if(ExactPathValid)
                                    {
                                        s_aAutoUnfreezePredictionTicks[DummyIndex] = SimulatedTicks;
                                        s_aAutoUnfreezePathValid[DummyIndex] = true;
                                    }
                                }
                            }

                            if(ManualAutoShotgun && !s_aAutoUnfreezePathValid[DummyIndex])
                            {
                                DmdPredictCharacterPath(&m_aClients[LocalId].m_RegularPredicted, PredictionTicks, pAutoUnfreezePredPos, Collision(), false, nullptr, nullptr, 0);
                                s_aAutoUnfreezePredictionTicks[DummyIndex] = PredictionTicks;
                            }

                            float LaserReach = (float)m_aTuning[DummyIndex].m_LaserReach;
                            if(m_RegularPredictedWorld.m_WorldConfig.m_IsFNG && LaserReach < 10.0f)
                                LaserReach = 800.0f;
                            const float BounceCost = (float)m_aTuning[DummyIndex].m_LaserBounceCost;
                            const float HitRadius = CCharacterCore::PhysicalSize();
                            const float BaseAim = angle(CurAim);
                            const int TracePredictionTicks = s_aAutoUnfreezePredictionTicks[DummyIndex];
                            
                            int LeadSampleCount = 0;
                            int DominantPredictionLead = 0;
                            for(int Lead = 0; Lead <= AUTO_UNFREEZE_MAX_PREDICTION_LEAD; Lead++)
                            {
                                LeadSampleCount += m_aaAutoUnfreezeObservedPredictionLeadCount[DummyIndex][Lead];
                                if(m_aaAutoUnfreezeObservedPredictionLeadCount[DummyIndex][Lead] > m_aaAutoUnfreezeObservedPredictionLeadCount[DummyIndex][DominantPredictionLead])
                                    DominantPredictionLead = Lead;
                            }
                            const bool UseLearnedPredictionLead = LeadSampleCount >= 4 && m_aaAutoUnfreezeObservedPredictionLeadCount[DummyIndex][DominantPredictionLead] * 10 >= LeadSampleCount * 7;
                            const int CurrentPredictionLead = std::clamp(AnalysisTick - Client()->GameTick(DummyIndex), 0, AUTO_UNFREEZE_MAX_PREDICTION_LEAD);
                            const int CentralPredictionLead = UseLearnedPredictionLead ? DominantPredictionLead : CurrentPredictionLead;
                            int aArrivalLags[3] = {CentralPredictionLead, CentralPredictionLead, CentralPredictionLead};
                            int NumArrivalLags = 1;
                            if(AutoUnfreezeActive && !UseLearnedPredictionLead)
                            {
                                const int EarlierLead = maximum(0, CentralPredictionLead - 1);
                                const int LaterLead = minimum(AUTO_UNFREEZE_MAX_PREDICTION_LEAD, CentralPredictionLead + 1);
                                if(EarlierLead != CentralPredictionLead)
                                    aArrivalLags[NumArrivalLags++] = EarlierLead;
                                if(LaterLead != CentralPredictionLead && LaterLead != EarlierLead)
                                    aArrivalLags[NumArrivalLags++] = LaterLead;
                            }
                            
                            vec2 aExpectedShotOrigins[3];
                            int NumValidArrivalLags = 0;
                            for(int Scenario = 0; Scenario < NumArrivalLags; Scenario++)
                            {
                                vec2 Origin;
                                if(!AutoUnfreezeActive || true) // Simplified to avoid extra CopyWorld in cache
                                {
                                    aArrivalLags[NumValidArrivalLags] = aArrivalLags[Scenario];
                                    aExpectedShotOrigins[NumValidArrivalLags] = LocalPos;
                                    NumValidArrivalLags++;
                                }
                            }
                            NumArrivalLags = NumValidArrivalLags;
                            if(NumArrivalLags == 0)
                            {
                                aArrivalLags[0] = CentralPredictionLead;
                                aExpectedShotOrigins[0] = LocalPos;
                                NumArrivalLags = 1;
                            }
                            
                            AutoUnfreezeDebugPredictionLeadCount = NumArrivalLags;
                            for(int Scenario = 0; Scenario < NumArrivalLags; Scenario++)
                                aAutoUnfreezeDebugPredictionLeads[Scenario] = aArrivalLags[Scenario];
                            s_aAutoUnfreezePredictionLead[DummyIndex] = aArrivalLags[0];
                            s_aAutoUnfreezeEstimatedServerShotTick[DummyIndex] = AnalysisTick - aArrivalLags[0];
                            
                            vec2 CalibratedOriginOffset(0.0f, 0.0f);
                            if(AutoUnfreezeActive && m_aAutoUnfreezeObservedSamples[DummyIndex] >= 2)
                            {
                                CalibratedOriginOffset = m_aAutoUnfreezeObservedOriginOffset[DummyIndex];
                                if(length(CalibratedOriginOffset) > 24.0f)
                                    CalibratedOriginOffset = normalize(CalibratedOriginOffset) * 24.0f;
                            }
                            vec2 aScenarioOrigins[3];
                            for(int Scenario = 0; Scenario < NumArrivalLags; Scenario++)
                                aScenarioOrigins[Scenario] = aExpectedShotOrigins[Scenario] + CalibratedOriginOffset;
                            const vec2 ShotOrigin = aScenarioOrigins[0];
                                                        auto LearningKeyFor = [&](const vec2 &Direction, int HitDelay, int Bounces) {
                            uint64_t Key = 1469598103934665603ULL;
                            auto MixKey = [&](int Value) {
                                Key ^= (uint32_t)Value;
                                Key *= 1099511628211ULL;
                            };
                            const vec2 Velocity = pLocalPredChar ? pLocalPredChar->Core()->m_Vel : vec2(0.0f, 0.0f);
                            float DirectionAngle = angle(Direction);
                            if(DirectionAngle < 0.0f)
                                DirectionAngle += 2.0f * pi;
                            MixKey(round_to_int(ShotOrigin.x / 32.0f));
                            MixKey(round_to_int(ShotOrigin.y / 32.0f));
                            MixKey(round_to_int(DirectionAngle * 72.0f / (2.0f * pi)) % 72);
                            MixKey(std::clamp(round_to_int(Velocity.x / 2.0f), -16, 16));
                            MixKey(std::clamp(round_to_int(Velocity.y / 2.0f), -16, 16));
                            MixKey(std::clamp(HitDelay / 2, 0, 63));
                            MixKey(std::clamp(Bounces, 0, 32));
                            MixKey(std::clamp(PingCompTicks, 0, 10));
                            return Key == 0 ? 1ULL : Key;
                        };
                        auto SegmentHitsBlockingPlayer = [&](const vec2 &From, const vec2 &To, float MaxParameter, int PredictionIndex) {
                            const vec2 Segment = To - From;
                            const float SegmentLengthSq = dot(Segment, Segment);
                            if(SegmentLengthSq < 0.001f)
                                return false;
                            const float RadiusSq = HitRadius * HitRadius;
                            for(int ClientId = 0; ClientId < MAX_CLIENTS; ClientId++)
                            {
                                if(ClientId == LocalId)
                                    continue;
                                if(pLocalPredChar && !pLocalPredChar->CanCollide(ClientId))
                                    continue;
                                vec2 PlayerPos;
                                if(AutoUnfreezeActive && PredictionIndex >= 0 && PredictionIndex < TracePredictionTicks)
                                {
                                    if(!s_aaaAutoUnfreezePredPlayerActive[DummyIndex][PredictionIndex][ClientId])
                                        continue;
                                    PlayerPos = s_aaaAutoUnfreezePredPlayerPos[DummyIndex][PredictionIndex][ClientId];
                                }
                                else
                                {
                                    if(!m_Snap.m_aCharacters[ClientId].m_Active)
                                        continue;
                                    PlayerPos = m_aClients[ClientId].m_RegularPredicted.m_Pos;
                                }
                                const float Parameter = dot(PlayerPos - From, Segment) / SegmentLengthSq;
                                if(Parameter < 0.0f || Parameter > MaxParameter)
                                    continue;
                                const vec2 Delta = PlayerPos - (From + Segment * Parameter);
                                if(dot(Delta, Delta) <= RadiusSq)
                                    return true;
                            }
                            return false;
                        };

                        auto TraceDirectionScenario = [&](const vec2 &InitialDir, const vec2 &ScenarioOrigin, int ScenarioLagTicks, float *pHitQuality, int *pHitBounces) {
                                if(pHitQuality)
                                    *pHitQuality = -std::numeric_limits<float>::infinity();
                                if(pHitBounces)
                                    *pHitBounces = 0;
                                vec2 Dir = InitialDir;
                                vec2 Pos = ScenarioOrigin;
                                float Energy = LaserReach;
                                int EvalTick = 0;
                                bool ZeroEnergyBounceInLastTick = false;
                                vec2 aSegmentFrom[33];
                                vec2 aSegmentTo[33];
                                int aSegmentPredictionIndex[33];
                                int SegmentCount = 0;
                                float BestNearQuality = -std::numeric_limits<float>::infinity();
                                int BestNearBounces = 0;

                                for(int Bounce = 0; Bounce <= MaxBounces && Energy > 0.0f && EvalTick < TracePredictionTicks; Bounce++)
                                {
                                    vec2 ColTile;
                                    vec2 To = Pos + Dir * Energy;
                                    const vec2 From = Pos;
                                    const int Res = Collision()->IntersectLineTeleWeapon(Pos, To, &ColTile, &To);
                                aSegmentFrom[SegmentCount] = From;
                                aSegmentTo[SegmentCount] = To;
                                aSegmentPredictionIndex[SegmentCount] = Bounce == 0 ? 0 : std::clamp(EvalTick - 1 - ScenarioLagTicks, 0, TracePredictionTicks - 1);
                                SegmentCount++;

                                const int PredIndex = EvalTick - 1 - ScenarioLagTicks;
                                    const bool CanHitFrozenSelf = Bounce > 0 && PredIndex >= 0 && PredIndex < TracePredictionTicks &&
                                        (!AutoUnfreezeActive || pAutoUnfreezePredCanUnfreeze[PredIndex]);
                                    auto HitClearance = [&](int PositionIndex) {
                                        if(PositionIndex < 0 || PositionIndex >= TracePredictionTicks || (AutoUnfreezeActive && !pAutoUnfreezePredCanUnfreeze[PositionIndex]))
                                            return -HitRadius;
                                        const vec2 Segment = To - Pos;
                                        const float SegmentLengthSq = dot(Segment, Segment);
                                        if(SegmentLengthSq < 0.001f)
                                            return -HitRadius;
                                        const float Parameter = std::clamp(dot(pAutoUnfreezePredPos[PositionIndex] - Pos, Segment) / SegmentLengthSq, 0.0f, 1.0f);
                                        return HitRadius - distance(pAutoUnfreezePredPos[PositionIndex], Pos + Segment * Parameter);
                                    };
                                    const float NominalClearance = CanHitFrozenSelf ? HitClearance(PredIndex) : -HitRadius;
                                    if(CanHitFrozenSelf)
                                    {
                                        const float NearQuality = NominalClearance * 2.0f - 80.0f * (float)maximum(0, Bounce - 1) - 0.04f * (float)EvalTick;
                                        if(NearQuality > BestNearQuality)
                                        {
                                            BestNearQuality = NearQuality;
                                            BestNearBounces = Bounce;
                                        }
                                    }
                                if(CanHitFrozenSelf && NominalClearance >= 2.0f)
                                    {
                                        bool BlockedByPlayer = false;
                                        for(int SegmentIndex = 0; SegmentIndex < SegmentCount && !BlockedByPlayer; SegmentIndex++)
                                        {
                                            float MaxParameter = 1.0f;
                                            if(SegmentIndex == SegmentCount - 1)
                                            {
                                                const vec2 Segment = aSegmentTo[SegmentIndex] - aSegmentFrom[SegmentIndex];
                                                const float SegmentLengthSq = dot(Segment, Segment);
                                                if(SegmentLengthSq > 0.001f)
                                                    MaxParameter = std::clamp(dot(pAutoUnfreezePredPos[PredIndex] - aSegmentFrom[SegmentIndex], Segment) / SegmentLengthSq, 0.0f, 1.0f);
                                            }
                                            BlockedByPlayer = SegmentHitsBlockingPlayer(aSegmentFrom[SegmentIndex], aSegmentTo[SegmentIndex], MaxParameter, aSegmentPredictionIndex[SegmentIndex]);
                                        }
                                        if(!BlockedByPlayer)
                                        {
                                            float Quality = NominalClearance * 2.0f;
                                            for(int Offset = 1; Offset <= PingUncertaintyTicks; Offset++)
                                                Quality += 0.35f * (HitClearance(PredIndex - Offset) + HitClearance(PredIndex + Offset));
                                        if(pHitQuality)
                                            *pHitQuality = Quality;
                                        if(pHitBounces)
                                            *pHitBounces = Bounce;
                                        return EvalTick;
                                        }
                                    }

                                    if(!Res)
                                        break;
                                    if(Bounce >= MaxBounces)
                                        break;

                                    vec2 TempPos = To;
                                    vec2 TempDir = Dir * 4.0f;
                                    int OldTile = 0;
                                    if(Res == -1)
                                    {
                                        OldTile = Collision()->GetTile(round_to_int(ColTile.x), round_to_int(ColTile.y));
                                        Collision()->SetCollisionAt(round_to_int(ColTile.x), round_to_int(ColTile.y), TILE_SOLID);
                                    }
                                    Collision()->MovePoint(&TempPos, &TempDir, 1.0f, nullptr);
                                    if(Res == -1)
                                        Collision()->SetCollisionAt(round_to_int(ColTile.x), round_to_int(ColTile.y), OldTile);
                                    Pos = TempPos;
                                    if(length(TempDir) <= 0.001f)
                                        break;
                                    Dir = normalize(TempDir);
                                    const float Dist = distance(From, Pos);
                                    if(Dist == 0.0f && ZeroEnergyBounceInLastTick)
                                        break;
                                    Energy -= Dist + BounceCost;
                                    ZeroEnergyBounceInLastTick = Dist == 0.0f;
                                    EvalTick += DelayTicks;
                                }
                                if(pHitQuality)
                                    *pHitQuality = BestNearQuality;
                                if(pHitBounces)
                                    *pHitBounces = BestNearBounces;
                                return -1;
                        };

                        auto TraceDirection = [&](const vec2 &InitialDir, float *pHitQuality, int *pHitBounces) {
                            if(pHitBounces)
                                *pHitBounces = 0;
                            float WorstQuality = std::numeric_limits<float>::infinity();
                            int ExpectedHitDelay = -1;
                            int MaxHitDelay = 0;
                            int MaxHitBounces = 0;
                            int SuccessfulScenarios = 0;
                            for(int Scenario = 0; Scenario < NumArrivalLags; Scenario++)
                            {
                                const int ArrivalLag = aArrivalLags[0];
                                const vec2 ScenarioOrigin = aScenarioOrigins[0];
                                float ScenarioQuality;
                                int ScenarioBounces;
                                const int ScenarioHitDelay = TraceDirectionScenario(InitialDir, ScenarioOrigin, ArrivalLag, &ScenarioQuality, &ScenarioBounces);
                                
                                if(ScenarioHitDelay < 0)
                                {
                                    if(pHitQuality)
                                        *pHitQuality = ScenarioQuality;
                                    if(pHitBounces)
                                        *pHitBounces = ScenarioBounces;
                                    return -1;
                                }
                                
                                ExpectedHitDelay = ScenarioHitDelay;
                                WorstQuality = ScenarioQuality;
                                MaxHitDelay = ScenarioHitDelay;
                                MaxHitBounces = ScenarioBounces;
                                SuccessfulScenarios = 1;
                            }
                            if(SuccessfulScenarios < 1)
                            {
                                if(pHitQuality)
                                    *pHitQuality = -std::numeric_limits<float>::infinity();
                                return -1;
                            }
                            if(pHitQuality)
                            {
                                const float BaseQuality = WorstQuality - 80.0f * (float)maximum(0, MaxHitBounces - 1) - 8.0f * (float)(NumArrivalLags - SuccessfulScenarios) - 0.04f * (float)MaxHitDelay;
                                const uint64_t LearningKey = LearningKeyFor(InitialDir, ExpectedHitDelay, MaxHitBounces);
                                *pHitQuality = BaseQuality + (AutoUnfreezeActive ? AutoUnfreezeLearningBias(DummyIndex, LearningKey, AnalysisTick) : 0.0f);
                            }
                            if(pHitBounces)
                                *pHitBounces = MaxHitBounces;
                            return ExpectedHitDelay;
                        };
                            
                            const bool UseTickCache = AutoUnfreezeActive && s_aAutoUnfreezeSolutionValidatedTick[DummyIndex] == AnalysisTick;
                            bool Found = UseTickCache && s_aAutoUnfreezeSolutionFound[DummyIndex];
                            vec2 BestDir = s_aAutoUnfreezeSolutionFound[DummyIndex] ? s_aAutoUnfreezeSolutionDir[DummyIndex] : CurAim;
                            int BestHitDelay = UseTickCache && Found ? s_aAutoUnfreezeSolutionHitDelay[DummyIndex] : -1;
                            int BestHitBounces = UseTickCache && Found ? s_aAutoUnfreezeSolutionBounces[DummyIndex] : 0;
                            float BestHitQuality = -std::numeric_limits<float>::infinity();

                            if(!UseTickCache || ManualAutoShotgun)
                            {
                                const bool RunFullSearch = (ManualAutoShotgun && (AnalysisTick % 2) == 0) || ((AnalysisTick % 3) == 0);
                                const bool HadSolution = AutoUnfreezeActive && s_aAutoUnfreezeSolutionFound[DummyIndex];
                                BestHitDelay = HadSolution ? TraceDirection(BestDir, &BestHitQuality, &BestHitBounces) : -1;
                                Found = BestHitDelay >= 0;
                                
                                if(RunFullSearch && !Found)
                                {
                                    constexpr int SearchSamples = 72;   
                                    const float SearchBaseAngle = ManualAutoShotgun ? BaseAim : 0.0f;
                                    for(int Sample = 0; Sample < SearchSamples; Sample++)
                                    {
                                        const vec2 Candidate = direction(SearchBaseAngle + (2.0f * pi / (float)SearchSamples) * (float)Sample);
                                        float CandidateQuality;
                                        int CandidateBounces = 0;
                                        const int CandidateHitDelay = TraceDirection(Candidate, &CandidateQuality, &CandidateBounces);
                                        if(CandidateHitDelay >= 0 && (!Found || CandidateQuality > BestHitQuality))
                                        {
                                            BestDir = Candidate;
                                            BestHitDelay = CandidateHitDelay;
                                            BestHitBounces = CandidateBounces;
                                            BestHitQuality = CandidateQuality;
                                            Found = true;
                                        }
                                    }
                                }

                                if(AutoUnfreezeActive && Found)
                                {
                                    vec2 QuantizedDir(
                                        (float)round_to_int(BestDir.x * 1000.0f),
                                        (float)round_to_int(BestDir.y * 1000.0f));
                                    if(length(QuantizedDir) > 0.001f)
                                        BestDir = normalize(QuantizedDir);
                                }

                                if(AutoUnfreezeActive)
                                {
                                    s_aAutoUnfreezeSolutionValidatedTick[DummyIndex] = AnalysisTick;
                                    s_aAutoUnfreezeSolutionFound[DummyIndex] = Found;
                                    if(Found)
                                    {
                                        s_aAutoUnfreezeSolutionDir[DummyIndex] = BestDir;
                                        s_aAutoUnfreezeSolutionHitDelay[DummyIndex] = BestHitDelay;
                                        s_aAutoUnfreezeSolutionBounces[DummyIndex] = BestHitBounces;
                                    }
                                }
                            }

                            // One-time shot setup (only when freshly found)
                            if(Found && AutoUnfreezeActive)
                            {
                                if((pInput->m_Fire & 1) == 0)
                                {
                                    pInput->m_Fire = (pInput->m_Fire + 1) & INPUT_STATE_MASK;
                                    s_aAutoUnfreezeReleasePending[DummyIndex] = true;
                                    s_aAutoUnfreezeInjectedFire[DummyIndex] = pInput->m_Fire;
                                    s_aAutoUnfreezeInjectedTick[DummyIndex] = AnalysisTick;
                                }
                                s_aAutoUnfreezeLaserInFlight[DummyIndex] = true;
                                s_aAutoUnfreezeLaserShotTick[DummyIndex] = AnalysisTick;
                                s_aAutoUnfreezeLaserExpectedHitTick[DummyIndex] = AnalysisTick + BestHitDelay;
                                s_aAutoUnfreezeLaserExpireTick[DummyIndex] = s_aAutoUnfreezeLaserExpectedHitTick[DummyIndex] + PingUncertaintyTicks + 2;
                                s_aAutoUnfreezeAttackTickAtShot[DummyIndex] = m_Snap.m_pLocalCharacter->m_AttackTick;
                                s_aAutoUnfreezeConfirmDeadlineTick[DummyIndex] = Client()->GameTick(DummyIndex) + maximum(6, PingCompTicks * 2 + 4);
                                s_aAutoUnfreezeLaserConfirmed[DummyIndex] = false;
                                s_aAutoUnfreezeLaserDir[DummyIndex] = BestDir;
                                
                                const int SentGameTick = Client()->GameTick(DummyIndex);
                                const int EstimatedServerShotTick = AnalysisTick - aArrivalLags[0];
                                AutoUnfreezeStartShotObservation(
                                    DummyIndex,
                                    LocalId,
                                    AnalysisTick,
                                    SentGameTick,
                                    EstimatedServerShotTick,
                                    EstimatedServerShotTick + BestHitDelay,
                                    EstimatedServerShotTick + BestHitDelay + PingUncertaintyTicks + 2,
                                    m_Snap.m_pLocalCharacter->m_AttackTick,
                                    aExpectedShotOrigins,
                                    aArrivalLags,
                                    NumArrivalLags,
                                    BestDir,
                                    0, // LearningKeyFor simplified
                                    BestHitBounces,
                                    BestHitQuality);
                            }
                        } // End of !IsCachedTick

                        // APPLY CACHED RESULT EVERY TIME ONSNAPINPUT IS CALLED
                        if(AutoUnfreezeActive && s_aAutoUnfreezeSolutionFound[DummyIndex])
                        {
                            vec2 BestDir = s_aAutoUnfreezeSolutionDir[DummyIndex];
                            pInput->m_TargetX = (int)round_to_int(BestDir.x * 1000.0f);
                            pInput->m_TargetY = (int)round_to_int(BestDir.y * 1000.0f);
                            if(!pInput->m_TargetX && !pInput->m_TargetY)
                                pInput->m_TargetY = 1;

                            if(AutoUnfreezeActive)
                            {
                                if((pInput->m_Fire & 1) == 0 && s_aAutoUnfreezeReleasePending[DummyIndex])
                                {
                                    // Keep fire pressed if release is pending
                                    pInput->m_Fire = s_aAutoUnfreezeInjectedFire[DummyIndex];
                                }
                            }
                            ZzAutoUnfreezeOverridesInput = true;
                        }
                    }
                }
            }

            if(g_Config.m_ClZzHammerGun && !ZzFentBotOverridesInput && !ZzAutoUnfreezeOverridesInput)
            {
                const int LocalId = m_Snap.m_LocalClientId;
                CCharacter *pRegPredChar = m_RegularPredictedWorld.GetCharacterById(LocalId);
                bool HasExtraWeapons = false;
                if(pRegPredChar)
                {
                    for(int w = 0; w < NUM_WEAPONS; w++)
                    {
                        if(w == WEAPON_HAMMER || w == WEAPON_GUN)
                            continue;
                        if(pRegPredChar->GetWeaponGot(w))
                        {
                            HasExtraWeapons = true;
                            break;
                        }
                    }
                }
                if(!(g_Config.m_ClZzHammerGunAutoDisableExtraWeapons && HasExtraWeapons))
                {
                    static int s_aPrevUserFire[NUM_DUMMIES] = {0};
                    static int s_aHammerGunFire[NUM_DUMMIES] = {0};
                    static int s_aHammerGunStartTick[NUM_DUMMIES] = {-1, -1};
                    static int s_aHammerGunCooldownUntil[NUM_DUMMIES] = {-1, -1};
                    const int DummyIndex = g_Config.m_ClDummy;
                    const int NowTick = Client()->GameTick(DummyIndex);
                    const int PrevFire = s_aPrevUserFire[DummyIndex];
                    const int CurFire = pInput->m_Fire;
                    const int Presses = CountInput(PrevFire, CurFire).m_Presses;
                    const bool Pressed = Presses > 0;
                    const bool Cooldown = s_aHammerGunCooldownUntil[DummyIndex] >= NowTick;

                    const bool HoldingGun = m_Snap.m_pLocalCharacter && m_Snap.m_pLocalCharacter->m_Weapon == WEAPON_GUN;

                    if(Pressed && !Cooldown && HoldingGun)
                    {
                        s_aHammerGunStartTick[DummyIndex] = NowTick;
                        s_aHammerGunCooldownUntil[DummyIndex] = NowTick + 12;
                    }

                    if(s_aHammerGunStartTick[DummyIndex] >= 0)
                    {
                        const int PhaseTick = NowTick - s_aHammerGunStartTick[DummyIndex];
                        if(PhaseTick <= 1)
                        {
                            pInput->m_WantedWeapon = WEAPON_HAMMER + 1;
                            pInput->m_Fire = PrevFire & INPUT_STATE_MASK;
                            ZzAutoUnfreezeOverridesInput = true;
                        }
                        else if(PhaseTick == 2)
                        {
                            pInput->m_WantedWeapon = WEAPON_HAMMER + 1;
                            int Fire = s_aHammerGunFire[DummyIndex];
                            Fire = (Fire + 2) | 1;
                            Fire &= INPUT_STATE_MASK;
                            s_aHammerGunFire[DummyIndex] = Fire;
                            pInput->m_Fire = Fire;
                            ZzAutoUnfreezeOverridesInput = true;
                        }
                        else
                        {
                            pInput->m_WantedWeapon = WEAPON_GUN + 1;
                            s_aHammerGunStartTick[DummyIndex] = -1;
                        }
                    }
                    s_aPrevUserFire[DummyIndex] = pInput->m_Fire;
                }
            }

            auto IsFrozenClient = [&](int ClientId) {
                if(ClientId < 0 || ClientId >= MAX_CLIENTS)
                    return false;
                CCharacter *pRegPredChar = m_RegularPredictedWorld.GetCharacterById(ClientId);
                if(pRegPredChar)
                    return pRegPredChar->Core()->m_IsInFreeze || pRegPredChar->m_FreezeTime > 0;
                if(m_aClients[ClientId].m_DeepFrozen || m_aClients[ClientId].m_LiveFrozen)
                    return true;
                if(m_aClients[ClientId].m_FreezeEnd > Client()->GameTick(g_Config.m_ClDummy))
                    return true;
                return m_aClients[ClientId].m_Predicted.m_IsInFreeze != 0;
            };

	    auto FindBestTargetDir = [&](float HalfFovRad, float MaxDist, bool IgnoreFriends, bool PreferFrozen) -> std::optional<vec2> {
		    auto *pAimChar = m_RegularPredictedWorld.GetCharacterById(LocalId);
            const vec2 AimbotMouse = MioAimFov::Direction(m_Controls.m_aMousePos[g_Config.m_ClDummy]);
		    const vec2 AimOrigin = pAimChar ? pAimChar->Core()->m_Pos : LocalPos;
		    float BestScore = 1e18f;
		    vec2 BestDir = AimbotMouse;
		    bool Found = false;
		    const float TeeRadius = CCharacterCore::PhysicalSize() - 2.f;
		    int NativeChecks = 0;
            auto NativeHooks = [&](vec2 Dir, int Target) {
                if(NativeChecks >= 32) return false;
                const vec2 Quantized(round_to_int(Dir.x*1000.f),round_to_int(Dir.y*1000.f));
                if(!MioAimFov::Contains(vec2(0,0),Quantized,AimbotMouse,HalfFovRad)) return false;
                ++NativeChecks;
                return MioHookPrediction::Hits(m_RegularPredictedWorld,LocalId,Target,*pInput,Dir,MaxDist);
            };

		    // TryAimPos: probe one candidate target position for a clear hook ray.
		    //
		    // OutAimDir receives the *actual* direction the hook should be fired
		    // in. When the direct line LocalPos → AimPos is clear, OutAimDir is
		    // just (AimPos - AimOrigin) normalised. When that line is blocked by a
		    // corner / wall edge, the hook can still reach the target by going at
		    // a slight angle that passes through the target's circular hitbox but
		    // misses the wall. OutAimDir then holds that angled ray — this is the
		    // "hook through corners" behaviour.
		    //
		    // The collision test uses IntersectLineTeleHook (the same routine the
		    // server uses for the real hook), so tele-hook tiles, through-tiles
		    // and hook-blockers are all handled identically to live gameplay.
		    auto TryAimPos = [&](int Target, const vec2 &AimPos, vec2 &OutAimPos, vec2 &OutAimDir, float &OutBestDist, float &OutBestAngle, bool &OutVisible) {
			    const float D = distance(AimOrigin, AimPos);
			    if(D < 0.001f)
				    return;
			    if(MaxDist > 0.0f && D > MaxDist + TeeRadius * 0.2f)
				    return;
			    vec2 To = (AimPos - AimOrigin) * (1.0f / D);
			    const float Angle = acosf(std::clamp(dot(AimbotMouse, To), -1.0f, 1.0f));
			    if(HalfFovRad > 0.0f && Angle > HalfFovRad + asinf(std::clamp(TeeRadius / D, 0.0f, 1.0f)))
				    return;

			    // Fast path: the direct line to the target is unobstructed — use
			    // the centre direction immediately.
			    vec2 HitPos;
			    if(Angle <= HalfFovRad && Collision()->IntersectLineTeleHook(AimOrigin, AimPos, &HitPos, nullptr, nullptr) == 0 && NativeHooks(To, Target))
			    {
				    if(Angle < OutBestAngle || (fabsf(Angle - OutBestAngle) < 0.0005f && D < OutBestDist))
				    {
					    OutBestDist = D;
					    OutBestAngle = Angle;
					    OutAimPos = AimPos;
					    OutAimDir = To;
					    OutVisible = true;
				    }
				    return;
			    }

			    // Direct aim is blocked or misses in flight. The hitbox (radius TeeRadius)
			    // subtends a cone of half-angle asin(TeeRadius / D) around the
			    // centre direction. Sweep that cone and pick the ray that:
			    //   * passes through the hitbox (closest point on ray ≤ TeeRadius
			    //     from the target centre), AND
			    //   * does NOT hit a wall before reaching the hitbox.
			    // Among the surviving rays we keep the one closest to the current
			    // aim so the hook fires through the smallest possible gap.
			    const float HalfHitAngle = asinf(std::clamp(TeeRadius / std::max(D, 1.0f), 0.0f, 1.0f));
			    if(!g_Config.m_ClZzAimbotEdgeScanner)
				    return;
			    const int NumRays = 13;
			    for(int i = 0; i < NumRays && NativeChecks < 32; i++)
			    {
				    const float t = (float)i / (float)(NumRays - 1); // 0..1
				    const float Offset = (t * 2.0f - 1.0f) * HalfHitAngle; // -HalfHitAngle..+HalfHitAngle
				    // Rotate To by Offset (counter-clockwise in screen space).
				    const float ca = cosf(Offset);
				    const float sa = sinf(Offset);
				    const vec2 RayDir = vec2(To.x * ca - To.y * sa, To.x * sa + To.y * ca);

				    // Cast the ray well past the target so a wall behind it is
				    // still detected (otherwise the closest-point check would
				    // accept rays that graze the target but then immediately hit
				    // a wall — that's fine for hooking, but only because the hook
				    // grabs the player first).
				    const vec2 RayEnd = AimOrigin + RayDir * (D + TeeRadius * 2.0f);
				    vec2 RHitPos, RBeforeHitPos;
				    const int HitTile = Collision()->IntersectLineTeleHook(AimOrigin, RayEnd, &RHitPos, &RBeforeHitPos, nullptr);

				    // Project the target centre onto the ray.
				    const float TClose = dot(AimPos - AimOrigin, RayDir);
				    if(TClose <= 0.0f)
					    continue; // Target is behind the shooter along this ray.
				    const vec2 Closest = AimOrigin + RayDir * TClose;
				    if(distance(Closest, AimPos) > TeeRadius)
					    continue; // Ray misses the hitbox entirely.

				    // If a wall is hit before the ray reaches the hitbox, skip.
				    if(HitTile != 0)
				    {
					    const float HitDist = distance(AimOrigin, RHitPos);
					    const float PerpendicularSq = dot(Closest - AimPos, Closest - AimPos);
					    const float Entry = TClose - sqrtf(std::max(0.0f, TeeRadius * TeeRadius - PerpendicularSq));
					    if(HitDist < Entry)
						    continue;
				    }

				    const float RAngle = acosf(std::clamp(dot(AimbotMouse, RayDir), -1.0f, 1.0f));
				    if(HalfFovRad > 0.0f && RAngle > HalfFovRad)
					    continue;
				    if(RAngle < OutBestAngle || (fabsf(RAngle - OutBestAngle) < 0.0005f && D < OutBestDist))
				    {
                        // A clear static ray can still miss a moving tee. Keep
                        // searching the edge cone when native flight rejects it.
                        if(!NativeHooks(RayDir, Target))
                            continue;
					    OutBestDist = D;
					    OutBestAngle = RAngle;
					    OutAimPos = AimPos;
					    OutAimDir = RayDir;
					    OutVisible = true;
				    }
			    }
		    };

            struct SCandidate
            {
                int m_Id;
                float m_Rank;
                bool m_Frozen;
            };
            // Calculate ranks once; sorting must not query physics/friends or
            // allocate a vector and a stable-sort scratch buffer on each input.
            std::array<SCandidate, MAX_CLIENTS> aCandidates;
            int NumCandidates = 0;
            for(int Id = 0; Id < MAX_CLIENTS; ++Id)
            {
                auto *pTarget = m_RegularPredictedWorld.GetCharacterById(Id);
                if(Id == LocalId || !m_Snap.m_aCharacters[Id].m_Active || !pAimChar || !pTarget || !pAimChar->CanCollide(Id))
                    continue;
                if(IgnoreFriends && (m_aClients[Id].m_Friend ||
                    (Friends() && Friends()->IsFriend(m_aClients[Id].m_aName, m_aClients[Id].m_aClan, false))))
                    continue;
                const vec2 Delta = pTarget->Core()->m_Pos - AimOrigin;
                const float D = length(Delta);
                if(D < .001f || (MaxDist > 0.f && D > MaxDist))
                    continue;
                const float A = std::acos(std::clamp(dot(AimbotMouse, Delta / D), -1.f, 1.f));
                if(A > HalfFovRad)
                    continue;
                const bool Frozen = PreferFrozen && IsFrozenClient(Id);
                aCandidates[NumCandidates++] = {Id, A * 3200.f + D * .01f - (Frozen ? 20000.f : 0.f), Frozen};
            }
            std::sort(aCandidates.begin(), aCandidates.begin() + NumCandidates, [](const SCandidate &A, const SCandidate &B) {
                return A.m_Rank < B.m_Rank || (A.m_Rank == B.m_Rank && A.m_Id < B.m_Id);
            });
            for(int Candidate = 0; Candidate < NumCandidates && NativeChecks < 32; ++Candidate)
            {
                const int i = aCandidates[Candidate].m_Id;
                const vec2 TargetPos = m_RegularPredictedWorld.GetCharacterById(i)->Core()->m_Pos;
			    const vec2 ToCenter = TargetPos - AimOrigin;
			    const float DistCenter = length(ToCenter);
			    if(DistCenter < 0.001f || (MaxDist > 0.0f && DistCenter > MaxDist))
				    continue;

			    const vec2 ToCenterDir = ToCenter * (1.0f / DistCenter);
			    const float CenterAngle = acosf(std::clamp(dot(AimbotMouse, ToCenterDir), -1.0f, 1.0f));
			    if(distance(m_aClients[LocalId].m_RenderPos,m_aClients[i].m_RenderPos)>MaxDist ||
                    !MioAimFov::Contains(m_aClients[LocalId].m_RenderPos, m_aClients[i].m_RenderPos, AimbotMouse, HalfFovRad) || CenterAngle > HalfFovRad)
				    continue;

			    const bool TargetFrozen = aCandidates[Candidate].m_Frozen;
			    // Reject targets that cannot improve the score before tracing
			    // their centre and up to thirteen rays around wall edges.
			    const float LowerBound = CenterAngle * 3200.f + DistCenter * .01f - (PreferFrozen && TargetFrozen ? 20000.f : 0.f);
			    if(LowerBound >= BestScore)
				    continue;

			    vec2 BestAimPos;
			    vec2 BestAimDir = ToCenterDir; // default: centre direction
			    float BestAimDist = 1e18f;
			    float BestAimAngle = 1e18f;
			    bool AimVisible = false;

			    // 1. Check center pos (with raycast through corners if blocked).
			    TryAimPos(i, TargetPos, BestAimPos, BestAimDir, BestAimDist, BestAimAngle, AimVisible);

			    // Aim where the tee will be when the hook arrives. Validate the
			    // quantized input in the same native world used for prediction.
			    if(!AimVisible)
			    {
				    const float Flight = DistCenter / std::max(1.f, float(pAimChar->Core()->m_Tuning.m_HookFireSpeed));
				    const vec2 Velocity = m_RegularPredictedWorld.GetCharacterById(i)->Core()->m_Vel;
				    for(float Lead : {1.f, .5f, 1.5f})
				    {
					    vec2 Aim = TargetPos + Velocity * Flight * Lead;
                    if(length(Aim-AimOrigin)<.001f) continue;
					    const vec2 Dir = normalize(Aim - AimOrigin);
					    const float A = std::acos(std::clamp(dot(AimbotMouse, Dir), -1.f, 1.f));
					    if(A > HalfFovRad || !NativeHooks(Dir, i))
						    continue;
					    BestAimDir = Dir;
					    BestAimAngle = A;
					    BestAimDist = distance(AimOrigin, Aim);
					    AimVisible = true;
					    break;
				    }
			    }

			    if(!AimVisible)
				    continue;

			    // BestAimDir is already a unit vector (it is the ray direction
			    // returned by TryAimPos). BestAimDist is the distance to the
			    // target centre, regardless of which ray was chosen.
			    const vec2 To = BestAimDir;
			    const float Dist = BestAimDist;
			    const float Angle = BestAimAngle;
			    if(HalfFovRad > 0.0f && Angle > HalfFovRad)
				    continue;

			    float Score = CenterAngle * 3200.0f + Angle * 400.0f + Dist * 0.01f;
			    if(PreferFrozen && TargetFrozen)
				    Score -= 20000.0f;

			    if(Score < BestScore)
			    {
				    BestScore = Score;
				    BestDir = To;
				    Found = true;
			    }
		    }
		    if(!Found)
			    return std::nullopt;
		    return BestDir;
	    };

	    static int s_aWeaponAimFire[NUM_DUMMIES]={};
    const bool WeaponAimFiring=(pInput->m_Fire&1) || CountInput(s_aWeaponAimFire[DummyIndex],pInput->m_Fire).m_Presses>0;
    s_aWeaponAimFire[DummyIndex]=pInput->m_Fire;
    if(g_Config.m_ClZzAimbotEnabled && !pInput->m_Hook && WeaponAimFiring && !ZzAutoUnfreezeOverridesInput && !ZzFentBotOverridesInput) {
        auto *Char=m_RegularPredictedWorld.GetCharacterById(LocalId);
        if(Char && Char->GetReloadTimer()==0) {
            int Weapon=Char->GetActiveWeapon();
            if(Weapon!=WEAPON_NINJA && pInput->m_WantedWeapon>0 && pInput->m_WantedWeapon<=NUM_WEAPONS &&
                Char->GetWeaponGot(pInput->m_WantedWeapon-1)) Weapon=pInput->m_WantedWeapon-1;
            const bool Targets[]={bool(g_Config.m_ClMioAimHammer),bool(g_Config.m_ClMioAimGun),bool(g_Config.m_ClMioAimShotgun),
                bool(g_Config.m_ClMioAimGrenade),bool(g_Config.m_ClMioAimLaser),bool(g_Config.m_ClMioAimNinja)};
            if(Weapon>=0 && Weapon<NUM_WEAPONS && Targets[Weapon]) {
                const auto Aim=MioWeaponAssists::FindWeaponAim(m_RegularPredictedWorld,LocalId,Weapon,*pInput,
                    m_Controls.m_aMousePos[DummyIndex],g_Config.m_ClZzAimbotFov*pi/360.f,g_Config.m_ClZzAimbotPreferFrozen);
                if(Aim) {
                    pInput->m_TargetX=round_to_int(Aim->x*1000.f); pInput->m_TargetY=round_to_int(Aim->y*1000.f);
                    if(!g_Config.m_ClZzAimbotSilent) m_Controls.m_aMousePos[DummyIndex]=*Aim*200.f;
                    ZzAutoUnfreezeOverridesInput=true;
                }
            }
        }
    }

    const auto *pAimLocal = m_RegularPredictedWorld.GetCharacterById(LocalId);
	    const int PredHookState = pAimLocal ? pAimLocal->Core()->m_HookState : m_Snap.m_pLocalCharacter->m_HookState;
	    // An in-flight or retracting hook cannot be steered by changing the current aim.
	    const bool LocalAlreadyHooked = PredHookState != HOOK_IDLE;
	    if(g_Config.m_ClZzAimbotEnabled && g_Config.m_ClMioAimHook && !SaveInBlockActive && pInput->m_Hook && !LocalAlreadyHooked && !ZzAutoUnfreezeOverridesInput)
	    {
            const float HalfFov = (float)g_Config.m_ClZzAimbotFov * (pi / 180.0f) * .5f;
            const float HookLen = pAimLocal ? float(pAimLocal->Core()->m_Tuning.m_HookLength) : float(m_aTuning[g_Config.m_ClDummy].m_HookLength);
            const auto BestDir = FindBestTargetDir(HalfFov, HookLen, false, g_Config.m_ClZzAimbotPreferFrozen != 0);

		    if(BestDir)
		    {
			    pInput->m_TargetX = (int)round_to_int((*BestDir).x * 1000.0f);
			    pInput->m_TargetY = (int)round_to_int((*BestDir).y * 1000.0f);
			    if(!pInput->m_TargetX && !pInput->m_TargetY)
				    pInput->m_TargetX = 1;
			    if(!g_Config.m_ClZzAimbotSilent)
			    {
				    m_Controls.m_aMousePos[g_Config.m_ClDummy] = (*BestDir) * 200.0f;
			    }
			    ZzAutoUnfreezeOverridesInput = true;
		    }
	    }

	    if((g_Config.m_ClZzHammerAssistEnabled || g_Config.m_ClZzAutoAled) && m_Snap.m_pLocalCharacter->m_Weapon == WEAPON_HAMMER && !ZzAutoUnfreezeOverridesInput)
            {
                auto IsFreezeTile = [&](int Tile) {
                    return Tile == TILE_FREEZE || Tile == TILE_DFREEZE || Tile == TILE_LFREEZE;
                };
                auto IsFreezeAt = [&](const vec2 &Pos) {
                    const int PureIndex = Collision()->GetPureMapIndex(Pos);
                    if(PureIndex < 0)
                        return false;
                    const int Tile = Collision()->GetTileIndex(PureIndex);
                    const int FTile = Collision()->GetFrontTileIndex(PureIndex);
                    return IsFreezeTile(Tile) || IsFreezeTile(FTile);
                };
                auto HasFreezeBetween = [&](const vec2 &From, const vec2 &To) {
                    const float Dist = distance(From, To);
                    if(Dist < 1.0f)
                        return false;
                    const int Steps = std::clamp((int)round_to_int(Dist / 8.0f), 2, 256);
                    for(int s = 1; s < Steps; s++)
                    {
                        const float a = (float)s / (float)Steps;
                        const vec2 P = mix(From, To, a);
                        if(IsFreezeAt(P))
                            return true;
                    }
                    return false;
                };
                auto GetFreezeWallBetween = [&](const vec2 &From, const vec2 &To, float &WallLength, int &WallSegments) {
                    WallLength = 0.0f;
                    WallSegments = 0;
                    const float Dist = distance(From, To);
                    if(Dist < 1.0f)
                        return false;

                    const int Steps = std::clamp((int)round_to_int(Dist / 4.0f), 4, 512);
                    bool InFreeze = false;
                    float SegmentStart = 0.0f;
                    float LongestSegment = 0.0f;

                    for(int s = 0; s <= Steps; s++)
                    {
                        const float a = (float)s / (float)Steps;
                        const vec2 P = mix(From, To, a);
                        const bool Freeze = IsFreezeAt(P);
                        if(Freeze && !InFreeze)
                        {
                            InFreeze = true;
                            SegmentStart = a;
                            WallSegments++;
                        }
                        else if(!Freeze && InFreeze)
                        {
                            InFreeze = false;
                            LongestSegment = maximum(LongestSegment, (a - SegmentStart) * Dist);
                        }
                    }

                    if(InFreeze)
                        LongestSegment = maximum(LongestSegment, (1.0f - SegmentStart) * Dist);

                    WallLength = LongestSegment;
                    return WallSegments > 0;
                };
                auto TargetStillBehindFreeze = [&](const vec2 &From, const vec2 &TargetPos) {
                    const float Prox = CCharacterCore::PhysicalSize();
                    vec2 ToShooter = From - TargetPos;
                    const float Dist = length(ToShooter);
                    if(Dist < 0.001f)
                        return IsFreezeAt(TargetPos);
                    ToShooter *= 1.0f / Dist;
                    const vec2 Side = vec2(-ToShooter.y, ToShooter.x);
                    const float SupportRadius = Prox * 0.48f;
                    const vec2 aSupportPoints[] = {
                        TargetPos,
                        TargetPos + ToShooter * SupportRadius,
                        TargetPos + ToShooter * (SupportRadius * 0.7f) + Side * (SupportRadius * 0.45f),
                        TargetPos + ToShooter * (SupportRadius * 0.7f) - Side * (SupportRadius * 0.45f),
                        TargetPos + Side * (SupportRadius * 0.55f),
                        TargetPos - Side * (SupportRadius * 0.55f),
                    };
                    for(const vec2 &Probe : aSupportPoints)
                    {
                        if(IsFreezeAt(Probe))
                            return true;
                    }
                    return false;
                };
                auto HammerCanHit = [&](CCharacter *pPredChar, const vec2 &FromPos, int TargetId, const vec2 &TargetPos, vec2 *pOutDir = nullptr) {
                    if(!pPredChar || TargetId < 0 || TargetId >= MAX_CLIENTS)
                        return false;
                    const float Prox = CCharacterCore::PhysicalSize();
                    vec2 Dir = TargetPos - FromPos;
                    const float Dist = length(Dir);
                    if(Dist < 0.001f)
                        return false;
                    Dir *= 1.0f / Dist;
                    const vec2 ProjStartPos = FromPos + Dir * Prox * 0.75f;
                    CEntity *apEnts[MAX_CLIENTS];
                    const int Num = m_RegularPredictedWorld.FindEntities(ProjStartPos, Prox * 0.5f, apEnts, MAX_CLIENTS, CGameWorld::ENTTYPE_CHARACTER);
                    bool FoundTarget = false;
                    for(int n = 0; n < Num; n++)
                    {
                        auto *pTarget = static_cast<CCharacter *>(apEnts[n]);
                        if(!pTarget)
                            continue;
                        if(pTarget->GetCid() != TargetId)
                            continue;
                        if(pTarget == pPredChar || !pPredChar->CanCollide(TargetId))
                            continue;
                        FoundTarget = true;
                        break;
                    }
                    if(!FoundTarget)
                        return false;
                    if(pOutDir)
                        *pOutDir = Dir;
                    return true;
                };
                auto HammerCanHitAny = [&](CCharacter *pPredChar, const vec2 &FromPos, int TargetId, const vec2 &TargetPos, vec2 *pOutDir = nullptr) {
                    const float Prox = CCharacterCore::PhysicalSize();
                    const vec2 aAimPoints[] = {
                        TargetPos,
                        TargetPos + vec2(0.0f, Prox * 0.5f),
                        TargetPos - vec2(0.0f, Prox * 0.5f),
                        TargetPos + vec2(Prox * 0.35f, 0.0f),
                        TargetPos - vec2(Prox * 0.35f, 0.0f),
                        TargetPos + vec2(Prox * 0.22f, Prox * 0.35f),
                        TargetPos + vec2(-Prox * 0.22f, Prox * 0.35f),
                        TargetPos + vec2(Prox * 0.22f, -Prox * 0.35f),
                        TargetPos + vec2(-Prox * 0.22f, -Prox * 0.35f),
                    };
                    for(const vec2 &AimPoint : aAimPoints)
                    {
                        vec2 Dir;
                        if(HammerCanHit(pPredChar, FromPos, TargetId, AimPoint, &Dir))
                        {
                            if(pOutDir)
                                *pOutDir = Dir;
                            return true;
                        }
                    }
                    return false;
                };
                auto *pLocalPredChar = m_RegularPredictedWorld.GetCharacterById(LocalId);
                const int HammerReloadTicks = pLocalPredChar ? pLocalPredChar->GetReloadTimer() : 0;
                const bool HammerReady = !pLocalPredChar || HammerReloadTicks <= 0;
                const bool LocalSoloPart = LocalId >= 0 && m_aClients[LocalId].m_Solo;

                static int s_aAutoHitFire[NUM_DUMMIES] = {0};
                const int DummyIndex = g_Config.m_ClDummy;
                const bool WantsAutoHit = g_Config.m_ClZzHammerAssistEnabled != 0;
                const bool WantsAutoAled = g_Config.m_ClZzAutoAled != 0;
                const bool UserHoldingFire = (pInput->m_Fire & 1) != 0;
                const int HookedCid = m_Snap.m_pLocalCharacter ? m_Snap.m_pLocalCharacter->m_HookedPlayer : -1;
                const int PairLocalCid = Client()->DummyConnected() ? m_aLocalIds[!g_Config.m_ClDummy] : -1;

                auto TryFindAutoAledTarget = [&](vec2 &OutDir) -> bool {
                    float BestScore = 1e18f;
                    vec2 BestDir = CurAim;
                    bool Found = false;
                    for(int i = 0; i < MAX_CLIENTS; i++)
                    {
                        if(i == LocalId)
                            continue;
                        if(PairLocalCid >= 0 && i != PairLocalCid)
                            continue;
                        if(!m_Snap.m_aCharacters[i].m_Active)
                            continue;
                        if(IsTeamPlay() && IsOtherTeam(i))
                            continue;

                        bool Frozen = false;
                        if(m_Snap.m_aCharacters[i].m_HasExtendedData)
                            Frozen = m_aClients[i].m_FreezeEnd > Client()->GameTick(g_Config.m_ClDummy);
                        else
                            Frozen = m_aClients[i].m_Predicted.m_IsInFreeze != 0;
                        if(!Frozen)
                            continue;

                        const vec2 TargetPos = m_aClients[i].m_RegularPredicted.m_Pos;
                        const vec2 TargetVel = m_aClients[i].m_RegularPredicted.m_Vel;
                        const vec2 SnapTargetPos = vec2((float)m_Snap.m_aCharacters[i].m_Cur.m_X, (float)m_Snap.m_aCharacters[i].m_Cur.m_Y);
                        const float Prox = CCharacterCore::PhysicalSize();
                        const float AimOffset = Prox * 0.45f;
                        const vec2 aAimPoints[] = {
                            TargetPos,
                            TargetPos + vec2(0.0f, AimOffset),
                            TargetPos - vec2(0.0f, AimOffset),
                            TargetPos + TargetVel * 1.0f,
                            TargetPos + TargetVel * 1.0f + vec2(0.0f, AimOffset * 0.8f),
                            TargetPos + TargetVel * 1.0f - vec2(0.0f, AimOffset * 0.8f),
                            SnapTargetPos,
                            SnapTargetPos + vec2(0.0f, AimOffset),
                            SnapTargetPos - vec2(0.0f, AimOffset),
                        };

                        for(const vec2 &AimPoint : aAimPoints)
                        {
                            vec2 To;
                            if(!HammerCanHit(pLocalPredChar, LocalPos, i, AimPoint, &To))
                                continue;
                            float FreezeWallLength = 0.0f;
                            int FreezeWallSegments = 0;
                            if(!GetFreezeWallBetween(LocalPos, AimPoint, FreezeWallLength, FreezeWallSegments))
                                continue;
                            if(FreezeWallSegments != 1)
                                continue;
                            if(FreezeWallLength > 40.0f)
                                continue;
                            if(TargetStillBehindFreeze(LocalPos, AimPoint))
                                continue;

                            const float Angle = acosf(std::clamp(dot(CurAim, To), -1.0f, 1.0f));
                            const float ExitPenalty = distance(TargetPos, AimPoint) * 4.0f;
                            float Score = Angle * 800.0f + distance(LocalPos, AimPoint) + ExitPenalty + FreezeWallLength * 8.0f;
                            if(i == PairLocalCid)
                                Score -= 1000.0f;
                            if(Score < BestScore)
                            {
                                BestScore = Score;
                                BestDir = To;
                                Found = true;
                            }
                        }
                    }
                    if(Found)
                        OutDir = BestDir;
                    return Found;
                };

                auto TryFindAutoHitTarget = [&](vec2 &OutDir) -> bool {
                    float BestScore = 1e18f;
                    vec2 BestDir = CurAim;
                    bool Found = false;
                    const float Prox = CCharacterCore::PhysicalSize();
                    const float AimOffset = Prox * 0.5f;
                    const float HitRange = Prox * 1.5f - 2.0f;
                    if(LocalSoloPart)
                        return false;
                    for(int i = 0; i < MAX_CLIENTS; i++)
                    {
                        if(i == LocalId)
                            continue;
                        if(!m_Snap.m_aCharacters[i].m_Active)
                            continue;
                        if(!m_Teams.SameTeam(LocalId, i))
                            continue;
                        if(m_aClients[i].m_Solo)
                            continue;
                        if(g_Config.m_ClZzHammerAssistIgnoreFriends && m_aClients[i].m_Friend)
                            continue;

                        const vec2 SnapTargetPos = vec2((float)m_Snap.m_aCharacters[i].m_Cur.m_X, (float)m_Snap.m_aCharacters[i].m_Cur.m_Y);
                        const vec2 PredTargetPos = m_aClients[i].m_RegularPredicted.m_Pos;
                        const vec2 PredTargetVel = m_aClients[i].m_RegularPredicted.m_Vel;
                        const vec2 aAimPoints[] = {
                            SnapTargetPos,
                            SnapTargetPos + vec2(0.0f, AimOffset),
                            SnapTargetPos - vec2(0.0f, AimOffset),
                            SnapTargetPos + vec2(AimOffset * 0.35f, 0.0f),
                            SnapTargetPos - vec2(AimOffset * 0.35f, 0.0f),
                            SnapTargetPos + vec2(0.0f, AimOffset * 0.8f) + vec2(AimOffset * 0.25f, 0.0f),
                            SnapTargetPos + vec2(0.0f, AimOffset * 0.8f) - vec2(AimOffset * 0.25f, 0.0f),
                            SnapTargetPos - vec2(0.0f, AimOffset * 0.8f) + vec2(AimOffset * 0.25f, 0.0f),
                            SnapTargetPos - vec2(0.0f, AimOffset * 0.8f) - vec2(AimOffset * 0.25f, 0.0f),
                            PredTargetPos,
                            PredTargetPos + vec2(0.0f, AimOffset),
                            PredTargetPos - vec2(0.0f, AimOffset),
                            PredTargetPos + PredTargetVel * 1.0f,
                            PredTargetPos + PredTargetVel * 1.0f + vec2(0.0f, AimOffset * 0.75f),
                            PredTargetPos + PredTargetVel * 1.0f - vec2(0.0f, AimOffset * 0.75f),
                            PredTargetPos + PredTargetVel * 2.0f,
                            PredTargetPos + PredTargetVel * 2.0f + vec2(0.0f, AimOffset * 0.65f),
                            PredTargetPos + PredTargetVel * 2.0f - vec2(0.0f, AimOffset * 0.65f),
                            PredTargetPos + PredTargetVel * 3.0f,
                        };

                        for(const vec2 &AimPoint : aAimPoints)
                        {
                            vec2 To = AimPoint - LocalPos;
                            const float Dist = length(To);
                            if(Dist < 0.001f)
                                continue;
                            To *= 1.0f / Dist;
                            const vec2 ProjStartPos = LocalPos + To * Prox * 0.75f;
                            if(distance(AimPoint, ProjStartPos) > HitRange)
                                continue;
                            vec2 HitPos;
                            if(Collision()->IntersectLine(ProjStartPos, AimPoint, &HitPos, nullptr) != 0)
                                continue;
                            if(HasFreezeBetween(LocalPos, AimPoint))
                                continue;
                            if(pLocalPredChar && !pLocalPredChar->CanCollide(i))
                                continue;
                            vec2 ExactTo;
                            if(!HammerCanHitAny(pLocalPredChar, LocalPos, i, AimPoint, &ExactTo))
                                continue;

                            const float Angle = acosf(std::clamp(dot(CurAim, ExactTo), -1.0f, 1.0f));
                            const float AimPenalty = distance(PredTargetPos, AimPoint) * 2.0f;
                            float Score = Angle * 1000.0f + Dist + AimPenalty;
                            if(distance(AimPoint, SnapTargetPos) < 0.001f)
                                Score -= 24.0f;
                            if(i == HookedCid)
                                Score -= 1500.0f;
                            if(Score < BestScore)
                            {
                                BestScore = Score;
                                BestDir = ExactTo;
                                Found = true;
                            }
                        }
                    }
                    if(Found)
                        OutDir = BestDir;
                    return Found;
                };

                bool Found = false;
                bool FoundByAutoAled = false;
                vec2 BestDir = CurAim;
                if(WantsAutoAled)
                {
                    Found = TryFindAutoAledTarget(BestDir);
                    FoundByAutoAled = Found;
                }
                if(!Found && WantsAutoHit && UserHoldingFire)
                    Found = TryFindAutoHitTarget(BestDir);

                if(Found)
                {
                    pInput->m_TargetX = (int)round_to_int(BestDir.x * 1000.0f);
                    pInput->m_TargetY = (int)round_to_int(BestDir.y * 1000.0f);
                    if(!pInput->m_TargetX && !pInput->m_TargetY)
                        pInput->m_TargetX = 1;
                    // Hammer assist is always silent from the local player's point of view.
                    // The corrected aim belongs only to the input packet above; changing
                    // m_aMousePos also moves the rendered cursor and, with dynamic camera,
                    // visibly turns the camera towards the target.

                    if(FoundByAutoAled || HammerReady)
                    {
                        int Fire = s_aAutoHitFire[DummyIndex];
                        Fire = (Fire + 2) | 1;
                        Fire &= INPUT_STATE_MASK;
                        s_aAutoHitFire[DummyIndex] = Fire;
                        pInput->m_Fire = Fire;
                    }
                    else
                    {
                        int Fire = s_aAutoHitFire[DummyIndex];
                        if((Fire & 1) != 0)
                            Fire++;
                        Fire &= INPUT_STATE_MASK;
                        s_aAutoHitFire[DummyIndex] = Fire;
                        pInput->m_Fire = Fire;
                    }
                }
                else
                {
                    s_aAutoHitFire[DummyIndex] = pInput->m_Fire;
                }
            }
            const bool CombatReady = Client()->State()==IClient::STATE_ONLINE && !m_Snap.m_SpecInfo.m_Active &&
                !m_Menus.IsActive() && (!m_Chat.IsActive() || g_Config.m_ClMioMultiTask) && !m_GameConsole.IsActive() &&
                !g_Config.m_ClZzClickGui && !g_Config.m_ClZzHudEditorActive &&
                !ZzAutoUnfreezeOverridesInput && !ZzFentBotOverridesInput &&
                m_Controls.m_aMiddleCombo[DummyIndex].m_Stage<0;
            auto *pCombatChar=m_RegularPredictedWorld.GetCharacterById(LocalId);
            if(CombatReady && pCombatChar && !FreezePrediction::Frozen(*pCombatChar))
            {
                bool Aura=false;
                if(g_Config.m_ClMioAura && !pInput->m_Hook && pCombatChar->GetActiveWeapon()==WEAPON_HAMMER)
                {
                    std::array<bool,MAX_CLIENTS> Ignored{};
                    for(int Id : m_aLocalIds) if(Id>=0 && Id<MAX_CLIENTS) Ignored[Id]=true;
                    for(int Slot=1;Slot<=MIO_DUMMY_LIMIT;++Slot) {
                        const int Id=Client()->DummyManagerClientId(Slot);
                        if(Id>=0 && Id<MAX_CLIENTS) Ignored[Id]=true;
                    }
                    if(g_Config.m_ClMioAuraFriends)
                        for(int Id=0;Id<MAX_CLIENTS;++Id) Ignored[Id]=Ignored[Id] || m_aClients[Id].m_Friend;
                    const int Target=MioCombatInput::AuraTarget(m_RegularPredictedWorld,LocalId,g_Config.m_ClMioAuraFrozen,Ignored);
                    if(Target>=0) {
                        vec2 Delta=m_RegularPredictedWorld.GetCharacterById(Target)->Core()->m_Pos-pCombatChar->Core()->m_Pos;
                        if(length(Delta)<.001f) Delta=vec2(0,-1);
                        Delta=normalize(Delta)*1000.f;
                        pInput->m_TargetX=round_to_int(Delta.x);pInput->m_TargetY=round_to_int(Delta.y);
                        Aura=true;
                    }
                }
                const bool Clicking=g_Config.m_ClMioAutoClicker && (g_Config.m_ClMioAutoClickerMode || Input()->KeyIsPressed(KEY_MOUSE_1));
                const bool CanFire=pCombatChar->GetReloadTimer()==0 && pCombatChar->Core()->m_aWeapons[pCombatChar->GetActiveWeapon()].m_Ammo!=0;
                if(s_aCombatPulse[DummyIndex].Apply(LocalId,Client()->PredGameTick(DummyIndex),Client()->GameTickSpeed(),
                    Aura?Client()->GameTickSpeed():g_Config.m_ClMioAutoClickerCps,Aura || Clicking,CanFire,pInput->m_Fire))
                {
                    m_Controls.m_aInputData[DummyIndex].m_Fire=pInput->m_Fire;
                    m_Controls.m_aLastData[DummyIndex].m_Fire=pInput->m_Fire;
                }
            }
            else if(!ZzAutoUnfreezeOverridesInput && !ZzFentBotOverridesInput &&
                s_aCombatPulse[DummyIndex].Stop(pInput->m_Fire))
            {
                m_Controls.m_aInputData[DummyIndex].m_Fire=pInput->m_Fire;
                m_Controls.m_aLastData[DummyIndex].m_Fire=pInput->m_Fire;
            }
            else s_aCombatPulse[DummyIndex].Reset();
        }
        else s_aCombatPulse[g_Config.m_ClDummy].Reset();
	m_Controls.ApplyMioAssists(pInput);
        // Avoid is the final input stage: subsequent bots cannot undo its result.
        const int Conn=g_Config.m_ClDummy;
\
        // Mio v19: the old cl_zz_avoid planner is replaced by the ported KRX
        // Avoid (altynekst/Nullcki). See the AdjustInput call below.
        MioMovement::SOptions Movement;
        const bool CanGuard = m_Snap.m_pLocalCharacter && !m_Snap.m_SpecInfo.m_Active && !m_Menus.IsActive() && (!m_Chat.IsActive() || g_Config.m_ClMioMultiTask) && !m_GameConsole.IsActive() && !g_Config.m_ClZzClickGui && !g_Config.m_ClZzHudEditorActive;
        Movement.m_FreezeEdge = CanGuard && MioPremiumFeature(g_Config.m_ClMioFreezeEdge);
        Movement.m_Dodge = CanGuard && MioPremiumFeature(g_Config.m_ClMioDodgeBot);
        Movement.m_EdgeHorizon = g_Config.m_ClMioFreezeEdgeHorizon;
        Movement.m_Margin = g_Config.m_ClMioFreezeEdgeMargin;
        Movement.m_DodgeHorizon = g_Config.m_ClMioDodgeHorizon;
        Movement.m_Jump = g_Config.m_ClMioDodgeJump;
        Movement.m_DodgeOwn = g_Config.m_ClMioDodgeOwn;
        Movement.m_DodgeHooks = g_Config.m_ClMioDodgeHooks;
        Movement.m_DodgeFreeze = g_Config.m_ClMioDodgeFreeze;
        // The ordinary prediction world omits weapons when AntiPing is off.
        // Observe server projectiles on a private world without changing visual prediction settings.
        static CGameWorld s_aObserved[NUM_DUMMIES];
        static int s_aObservedTick[NUM_DUMMIES] = {-1,-1};
        static int s_aObservedSnapshot[NUM_DUMMIES] = {-1,-1};
        CGameWorld *pGuardWorld = &m_RegularPredictedWorld;
        if(Movement.m_Dodge)
        {
            const int Snapshot = Client()->GameTick(Conn);
            auto &Observed = s_aObserved[Conn];
            if(s_aObservedTick[Conn] != Client()->PredGameTick(Conn) || s_aObservedSnapshot[Conn] != Snapshot)
            {
                Observed.CopyWorldClean(&m_RegularPredictedWorld);
                Observed.m_LocalClientId = m_Snap.m_LocalClientId;
                Observed.m_WorldConfig.m_PredictWeapons = true;
                Observed.m_WorldConfig.m_PredictEvents = false;
                Observed.m_PredictedEvents.clear();
                for(const auto &Entity : m_vSnapEntities)
                    if(Entity.m_Item.m_Type == NETOBJTYPE_PROJECTILE || Entity.m_Item.m_Type == NETOBJTYPE_DDRACEPROJECTILE || Entity.m_Item.m_Type == NETOBJTYPE_DDNETPROJECTILE)
                        Observed.NetObjAdd(Entity.m_Item.m_Id,Entity.m_Item.m_Type,Entity.m_Item.m_pData,Entity.m_pDataEx);
                s_aObservedTick[Conn] = Client()->PredGameTick(Conn);
                s_aObservedSnapshot[Conn] = Snapshot;
                s_aMovement[Conn].Invalidate();
            }
            pGuardWorld = &Observed;
        }
        else s_aObservedTick[Conn] = s_aObservedSnapshot[Conn] = -1;
        s_aMovement[Conn].Apply(*pGuardWorld,m_Snap.m_LocalClientId,Client()->PredGameTick(Conn),*pInput,Movement);
\
        // Mio v19: KRX Avoid (altynekst/Nullcki) replaces the old cl_zz_avoid
        // planner as the final input stage, matching KRX's SnapInput ordering.
        if(g_Config.m_AvoidFreeze && m_Snap.m_pLocalCharacter && !m_Menus.IsActive() &&
                (!m_Chat.IsActive() || g_Config.m_ClMioMultiTask) && !m_GameConsole.IsActive() &&
                !g_Config.m_ClZzClickGui && !g_Config.m_ClZzHudEditorActive)
        {
                const int LocalId = m_aLocalIds[Conn];
                if(g_Config.m_AvoidAgentType == 1)
                        *pInput = m_Avoid.AdjustInput(this, *pInput, LocalId,
                                m_Controls.m_aMousePos[Conn], m_Controls.m_aInputData[Conn].m_Hook != 0);
                else
                        *pInput = m_ClassicAvoid.AdjustInput(this, *pInput, LocalId);
        }
	return Size;
    }
    if(m_aLocalIds[!g_Config.m_ClDummy] < 0)
    {
        return 0;
    }

    // TAS with the dummy: the dummy stands still while the TAS runs and plays its track on the server
    if(BotLocalOnly::Allowed(Client()))
    {
        CNetObj_PlayerInput TasInput;
        mem_zero(&TasInput, sizeof(TasInput));
        if(m_Tas.OverrideDummyInput(&TasInput))
        {
            mem_copy(pData, &TasInput, sizeof(TasInput));
            return sizeof(TasInput);
        }
    }

    // ══════════════════════════════════════════════════════════════
    // SPAWN BLOCK (Combat): the dummy tee blocks too. Runs after the TAS and
    // before the Companion so the block bot keeps priority while enabled.
    // ══════════════════════════════════════════════════════════════
    if(m_Controls.SpawnBlockBothEnabled())
    {
        CNetObj_PlayerInput BlockInput;
        mem_zero(&BlockInput, sizeof(BlockInput));
        if(m_Controls.SpawnBlockInput(!g_Config.m_ClDummy, &BlockInput, nullptr))
        {
            if(!g_MioBots.m_SmartBlock && !g_MioBots.m_ApiEnabled)
                BlockInput.m_PlayerFlags = m_DummyInput.m_PlayerFlags;
            mem_copy(pData, &BlockInput, sizeof(BlockInput));
            return sizeof(BlockInput);
        }
    }

    // Both connections use the same simulation result, independent of packet order.
    if(g_Config.m_ClZzWFlyEnabled && m_WFlyViewActive)
    {
	    auto Main = m_Controls.m_aInputData[g_Config.m_ClDummy];
	    auto Out = m_DummyInput;
	    if(UpdateMioFlyInputs(Main, Out))
	    {
		    mem_copy(pData, &Out, sizeof(Out));
		    return sizeof(Out);
	    }
    }

    // ══════════════════════════════════════════════════════════════
    // COMPANION — дамми идёт за тобой и обходит фриз/телепорт/килл тайлы
    // через встроенный авойд. Работает сразу, без внешнего python-сервера.
    // cl_zz_companion_py_infer=1 включает старый режим нейро-инференса,
    // при неудаче сеть автоматически откатывается на встроенный контроллер.
    // ══════════════════════════════════════════════════════════════
    if(MioPremiumFeature(g_Config.m_ClZzCompanionEnabled) && Client()->DummyConnected())
    {
        const int DummyTee = !g_Config.m_ClDummy;
        const int LocalTee = g_Config.m_ClDummy;
        if(m_aLocalIds[DummyTee] >= 0 && m_aLocalIds[LocalTee] >= 0)
        {
            const int DummyCid = m_aLocalIds[DummyTee];
            const int OwnerCid = m_aLocalIds[LocalTee];

            // Rescue uses the deterministic controller even in legacy inference mode.
            const auto *pOwner = m_RegularPredictedWorld.GetCharacterById(OwnerCid);
            const bool OwnerFrozen = pOwner ? FreezePrediction::Frozen(*pOwner) :
                (m_aClients[OwnerCid].m_Predicted.m_IsInFreeze || m_aClients[OwnerCid].m_DeepFrozen || m_aClients[OwnerCid].m_LiveFrozen ||
                 m_aClients[OwnerCid].m_FreezeEnd == -1 || m_aClients[OwnerCid].m_FreezeEnd > Client()->GameTick(LocalTee));
            // ── Опциональный python-инференс (legacy режим) ──
            if(g_Config.m_ClZzCompanionPyInfer && !OwnerFrozen)
            {
                static int64_t s_CompanionSnapDbg = 0;
                auto SnapDbg = [&](const char *pMsg) {
                    const int64_t Now = time_get();
                    if(s_CompanionSnapDbg != 0 && Now - s_CompanionSnapDbg < time_freq())
                        return;
                    s_CompanionSnapDbg = Now;
                    Console()->Print(IConsole::OUTPUT_LEVEL_STANDARD, "zz/companion", pMsg);
                };

                const vec2 DummyPos = m_aClients[DummyCid].m_RegularPredicted.m_Pos;
                const vec2 DummyVel = m_aClients[DummyCid].m_RegularPredicted.m_Vel;
                const vec2 OwnerPos = m_aClients[OwnerCid].m_RegularPredicted.m_Pos;
                const float FollowR = (float)std::clamp(g_Config.m_ClZzCompanionFollowTiles, 0, 30) * 32.0f;
                vec2 Goal = DummyPos;
                const float Dist = distance(DummyPos, OwnerPos);
                if(Dist > FollowR)
                    Goal = OwnerPos;

                int ActionId = -1;
                if(CompanionPyInferAction(g_Config.m_ClDummy, DummyPos, DummyVel, Goal, ActionId))
                {
                    static const vec2 s_aAimCands5[] = {
                        vec2(0.0f, -1.0f),
                        normalize(vec2(-0.4f, -1.0f)),
                        normalize(vec2(0.4f, -1.0f)),
                        vec2(-1.0f, 0.0f),
                        vec2(1.0f, 0.0f),
                    };
                    const int AimCount = (int)std::size(s_aAimCands5);
                    const int AimIndex = ActionId % AimCount;
                    int Tmp = ActionId / AimCount;
                    const int HookBit = Tmp & 1;
                    Tmp >>= 1;
                    const int JumpBit = Tmp & 1;
                    Tmp >>= 1;
                    const int DirIndex = Tmp;
                    const int Dir = std::clamp(DirIndex - 1, -1, 1);

                    CNetObj_PlayerInput Out = m_DummyInput;
                    Out.m_PlayerFlags = m_DummyInput.m_PlayerFlags;
                    Out.m_Direction = Dir;
                    const vec2 OutAim = s_aAimCands5[AimIndex];
                    Out.m_TargetX = (int)round_to_int(OutAim.x * 1000.0f);
                    Out.m_TargetY = (int)round_to_int(OutAim.y * 1000.0f);
                    if(!Out.m_TargetX && !Out.m_TargetY)
                        Out.m_TargetY = -1;
                    Out.m_Hook = HookBit ? 1 : 0;
		    Out.m_Jump = JumpBit ? 1 : 0;
		    FreezePrediction::SGuardOptions Safety;
		    Safety.m_Kill = Safety.m_Tele = true;
		    FreezePrediction::Guard(m_RegularPredictedWorld, DummyCid, Out, Goal, Safety);
                    MioCompanion::FilterOwnerHook(m_RegularPredictedWorld,DummyCid,OwnerCid,Out,g_Config.m_ClMioCompanionHookOwner,OwnerFrozen);
                    mem_copy(pData, &Out, sizeof(Out));
                    return sizeof(Out);
                }
                else
                {
                    SnapDbg("inference failed, fallback to built-in companion");
                }
            }

            // ── Встроенный companion: следование + обход опасных тайлов ──
            CNetObj_PlayerInput Out = m_DummyInput;
            if(CompanionBuildInput(DummyCid, OwnerCid, Out))
            {
                mem_copy(pData, &Out, sizeof(Out));
                return sizeof(Out);
            }
        }
    }

        static int s_aFlyStrikeTicksLeft[NUM_DUMMIES] = {0, 0};
    static int s_aTripleTargetId[NUM_DUMMIES] = {-1, -1};
    static vec2 s_aFlyStrikeDir[NUM_DUMMIES] = {vec2(0.0f, -1.0f), vec2(0.0f, -1.0f)};
    static bool s_aFlyWasDummyHammer[NUM_DUMMIES] = {false, false};
    static int s_aFlyCooldownCalls[NUM_DUMMIES] = {0, 0};
    static int s_aFlyFire[NUM_DUMMIES] = {0, 0};
    const int ActiveDummy = g_Config.m_ClDummy;


    // ══════════════════════════════════════════════════════════════
    // Независимые тумблеры
    // FIX: Проверяем ОБЕ переменные Triple Fly (из главного меню и из подменю Autofly)
    // ══════════════════════════════════════════════════════════════
    const bool DummyHammerMode = g_Config.m_ClDummyHammer != 0 && !m_IsDummySwapping;
    const bool PseudoFlyOn = g_Config.m_ClZzPseudoFlyEnabled != 0 && DummyHammerMode;
    // FIX: «Triple Fly» (клик гуи, Movement) и «Auto Triple Fly» (Water Fly) —
    // независимые фичи: классический трипл дамми-хаммера включает ТОЛЬКО
    // cl_zz_triple_fly, авто-трипле WFLY — только cl_zz_auto_fly_triple_fly.
    const bool TripleFlyOn = g_Config.m_ClZzTripleFly != 0 && DummyHammerMode;
    const bool HookFlyOn = g_Config.m_ClZzHookFly != 0 && !m_IsDummySwapping; // <--- НОВОЕ

    // ══════════════════════════════════════════════════════════════
    // 1.5. HOOK FLY (Новый режим)
    // Мейн подкидывает дамми хуком. Дамми хукает мейна, если он выше, и отпускает, если ниже.
    // ══════════════════════════════════════════════════════════════
    if(HookFlyOn)
    {
        int MainId = m_aLocalIds[g_Config.m_ClDummy];
        int DummyId = m_aLocalIds[!g_Config.m_ClDummy];
        if(MainId >= 0 && MainId < MAX_CLIENTS && DummyId >= 0 && DummyId < MAX_CLIENTS && m_Snap.m_aCharacters[MainId].m_Active)
        {
            vec2 MainPos = m_aClients[MainId].m_RegularPredicted.m_Pos;
            vec2 DummyPos = m_aClients[DummyId].m_RegularPredicted.m_Pos;

            CNetObj_PlayerInput Out = m_DummyInput;
            Out.m_Fire = 0; // Без удара хаммером
            Out.m_WantedWeapon = m_DummyInput.m_WantedWeapon;
            Out.m_Direction = m_DummyInput.m_Direction;
            Out.m_Jump = m_DummyInput.m_Jump;

            // Дамми ВЫШЕ мейна (координата Y меньше, так как ось Y направлена вниз)
            // Добавлена погрешность в 4 пикселя, чтобы хук не дрожал
            if(DummyPos.y < MainPos.y - 4.0f)
            {
                vec2 ToMain = MainPos - DummyPos;
                Out.m_TargetX = (int)ToMain.x;
                Out.m_TargetY = (int)ToMain.y;
                Out.m_Hook = 1; // Хукаем именно Мейна
            }
            else if(DummyPos.y > MainPos.y + 4.0f) // Дамми строго ниже
            {
                // Дамми НИЖЕ мейна - отпускаем хук
                Out.m_Hook = 0;
            }
            // Если разница меньше 4 пикселей, хук сохраняет свое предыдущее состояние (избегаем спама)

            if(!Force && (!Out.m_Direction && !Out.m_Jump && !Out.m_Hook && !Out.m_Fire))
                return 0;

            mem_copy(pData, &Out, sizeof(Out));
            return sizeof(Out);
        }
    }

    // ══════════════════════════════════════════════════════════════
    // 2. ВАНИЛЬНЫЙ ПРОХОД (без читов)
    // ══════════════════════════════════════════════════════════════
    if(!DummyHammerMode)
    {
        s_aFlyWasDummyHammer[ActiveDummy] = false;
        s_aTripleTargetId[ActiveDummy] = -1;
        s_aFlyCooldownCalls[ActiveDummy] = 0;
        s_aFlyFire[ActiveDummy] = m_DummyInput.m_Fire & INPUT_STATE_MASK;

        if(m_DummyFire != 0)
        {
            m_DummyInput.m_Fire = (m_HammerInput.m_Fire + 1) & ~1;
            m_DummyFire = 0;
        }

        if(!Force && !g_Config.m_ClMioNoDummyDelay && (!m_DummyInput.m_Direction && !m_DummyInput.m_Jump && !m_DummyInput.m_Hook))
            return 0;

        mem_copy(pData, &m_DummyInput, sizeof(m_DummyInput));
        return sizeof(m_DummyInput);
    }

    // ══════════════════════════════════════════════════════════════
    // 3. РЕЖИМ ХАММЕРА (Pseudo Fly + Стандартный + Triple Fly)
    // ══════════════════════════════════════════════════════════════
    const int DummyTee = !g_Config.m_ClDummy;
    const int LocalTee = g_Config.m_ClDummy;

    if(m_aLocalIds[DummyTee] < 0 || m_aLocalIds[LocalTee] < 0)
    {
        mem_copy(pData, &m_DummyInput, sizeof(m_DummyInput));
        return sizeof(m_DummyInput);
    }

    CCharacter *pDummyPredChar = m_RegularPredictedWorld.GetCharacterById(m_aLocalIds[DummyTee]);
    const bool DummyHammerReady = !pDummyPredChar || pDummyPredChar->GetReloadTimer() <= 0;
    const bool DummyHammerAllowed = !pDummyPredChar || !pDummyPredChar->HammerHitDisabled();

    auto HammerCanHit = [&](CCharacter *pPredChar, const vec2 &FromPos, int TargetId, const vec2 &TargetPos, vec2 *pOutDir = nullptr) {
        if(TargetId < 0 || TargetId >= MAX_CLIENTS)
            return false;
        if(pPredChar && (pPredChar->HammerHitDisabled() || !pPredChar->CanCollide(TargetId)))
            return false;
        const float Prox = CCharacterCore::PhysicalSize();
        vec2 Dir = TargetPos - FromPos;
        const float Dist = length(Dir);
        if(Dist < 0.001f)
            return false;
        Dir *= 1.0f / Dist;
        if(pPredChar)
        {
            const vec2 ProjStartPos = FromPos + Dir * Prox * 0.75f;
            CEntity *apEnts[MAX_CLIENTS];
            const int Num = m_RegularPredictedWorld.FindEntities(ProjStartPos, Prox * 0.5f, apEnts, MAX_CLIENTS, CGameWorld::ENTTYPE_CHARACTER);
            for(int n = 0; n < Num; n++)
            {
                auto *pTarget = static_cast<CCharacter *>(apEnts[n]);
                if(!pTarget || pTarget->GetCid() != TargetId)
                    continue;
                if(pTarget == pPredChar || !pPredChar->CanCollide(TargetId))
                    continue;
                if(pOutDir)
                    *pOutDir = Dir;
                return true;
            }
        }
        if(g_Config.m_ClZzPseudoFlyRelaxed)
        {
            vec2 HitPos;
            const bool LineClear = Collision()->IntersectLine(FromPos, TargetPos, &HitPos, nullptr) == 0;
            if(LineClear && Dist <= Prox * 1.85f)
            {
                if(pOutDir)
                    *pOutDir = Dir;
                return true;
            }
        }
        return false;
    };

    if(!s_aFlyWasDummyHammer[ActiveDummy])
    {
        s_aFlyStrikeTicksLeft[ActiveDummy] = 0;
        s_aFlyCooldownCalls[ActiveDummy] = 0;
        s_aFlyFire[ActiveDummy] = m_DummyInput.m_Fire & INPUT_STATE_MASK;
    }
    s_aFlyWasDummyHammer[ActiveDummy] = true;

    if(s_aFlyCooldownCalls[ActiveDummy] > 0)
        s_aFlyCooldownCalls[ActiveDummy]--;

    vec2 DummyPos = m_aClients[m_aLocalIds[DummyTee]].m_RegularPredicted.m_Pos;
    vec2 LocalPos = m_aClients[m_aLocalIds[LocalTee]].m_RegularPredicted.m_Pos;

    CNetObj_PlayerInput Out = m_DummyInput;
    Out.m_PlayerFlags = m_DummyInput.m_PlayerFlags;
    Out.m_WantedWeapon = WEAPON_HAMMER + 1;
    
    // FIX: По умолчанию хук сброшен. Дамми не хукает Мейна при копи муве.
    Out.m_Hook = 0;

    bool DoStrikeNow = false;

    // ── 4. PSEUDO FLY ──
    if(PseudoFlyOn)
    {
        bool InRange = false;
        if(m_Snap.m_pLocalCharacter && (DummyHammerAllowed || g_Config.m_ClZzPseudoFlyRelaxed))
        {
            const vec2 LocalVel = m_aClients[m_aLocalIds[LocalTee]].m_RegularPredicted.m_Vel;
            const vec2 DummyVel = pDummyPredChar ? pDummyPredChar->Core()->m_Vel : vec2(0.0f, 0.0f);
            // Aim where the pair will be when the input lands (~2 ticks): leads
            // are built from the RELATIVE velocity. The old absolute-velocity
            // leads overshot by the dummy's own motion, so a fast-flying pair
            // whiffed the hammer (6-tick reload burned) instead of lifting it.
            const vec2 RelVel = LocalVel - DummyVel;
            const vec2 IdealImpact = LocalPos + RelVel * 2.0f;
            float BestScore = 1e18f;
            vec2 BestDir = s_aFlyStrikeDir[ActiveDummy];
            const vec2 aAimPoints[4] = {
                LocalPos,
                LocalPos + RelVel * 1.0f,
                LocalPos + RelVel * 2.0f,
                LocalPos + RelVel * 3.0f
            };
            for(const vec2 &AimPoint : aAimPoints)
            {
                vec2 HitDir;
                if(!HammerCanHit(pDummyPredChar, DummyPos, m_aLocalIds[LocalTee], AimPoint, &HitDir))
                    continue;
                const float Score = distance(AimPoint, IdealImpact) + distance(DummyPos, AimPoint) * 0.25f;
                if(Score < BestScore)
                {
                    BestScore = Score;
                    BestDir = HitDir;
                    InRange = true;
                }
            }
            if(InRange)
                s_aFlyStrikeDir[ActiveDummy] = BestDir;
            // Calm cadence: a hammer hit SETS the pilot's vertical speed to
            // ~-11 px/tick. Re-hitting a tee that already rises at full pseudo
            // speed gains nothing yet burns the 16-tick hit reload — wait until
            // it decelerates below -8.5 first.
            const bool MainRocketing = LocalVel.y < -8.5f;
            if(InRange && !MainRocketing && DummyHammerReady && s_aFlyStrikeTicksLeft[ActiveDummy] <= 0)
                s_aFlyStrikeTicksLeft[ActiveDummy] = 1;
        }
        DoStrikeNow = s_aFlyStrikeTicksLeft[ActiveDummy] > 0;
        if(DoStrikeNow)
            s_aFlyStrikeTicksLeft[ActiveDummy]--;
    }
    // ── 5. СТАНДАРТНЫЙ ХАММЕРФЛЯ ──
    else
    {
        vec2 Dir = LocalPos - DummyPos;
        if(length(Dir) > 0.001f)
            s_aFlyStrikeDir[ActiveDummy] = normalize(Dir);
        else
            s_aFlyStrikeDir[ActiveDummy] = vec2(0.0f, -1.0f);

        DoStrikeNow = DummyHammerReady && DummyHammerAllowed && s_aFlyCooldownCalls[ActiveDummy] <= 0;
        if(DoStrikeNow)
            s_aFlyCooldownCalls[ActiveDummy] = g_Config.m_ClMioNoDummyDelay ? 0 : 25;
    }

    // Формирование удара (Fire)
    int FlyFire = s_aFlyFire[ActiveDummy];
    if(!DoStrikeNow)
    {
        if((FlyFire & 1) != 0) FlyFire++;
    }
    else
    {
        if((FlyFire & 1) != 0) FlyFire++;
        FlyFire++;
    }
    FlyFire &= INPUT_STATE_MASK;
    s_aFlyFire[ActiveDummy] = FlyFire;
    Out.m_Fire = FlyFire;

    // Прицел для удара по Мейну (по умолчанию)
    vec2 AimDir = s_aFlyStrikeDir[ActiveDummy] * 1000.0f;
    Out.m_TargetX = (int)AimDir.x;
    Out.m_TargetY = (int)AimDir.y;
    if(!Out.m_TargetX && !Out.m_TargetY)
        Out.m_TargetY = -1;

    // ── 6. TRIPLE FLY ──
    // Дамми УДЕРЖИВАЕТ ХУК на нижнем игроке, и каждый удар перехукивает его.
    // Строго запрещено хукать Мейна.
    if(TripleFlyOn)
    {
        if(DoStrikeNow)
        {
            // В момент удара: отпускаем хук (чтобы перехукать), прицел на Мейне (уже выставлен выше)
            Out.m_Hook = 0;
        }
        else
        {
            const float radius1 = 400.0f;
            const float radius2 = 250.0f;
            const int MainId = m_aLocalIds[LocalTee];

            int TargetCid = -1;
            float ClosestDist = radius1;

            // Анти-дрожь цели: пока прошлый нижний игрок остаётся валиден,
            // держим его. Раньше ближайшая цель перерешивалась КАЖДЫЙ тик —
            // прицел хука трясся между двумя одинаково близкими дамми
            // цепочки, и вся связка дёргалась, теряя баланс.
            const int PrevTargetId = s_aTripleTargetId[ActiveDummy];
            if(PrevTargetId >= 0 && PrevTargetId < MAX_CLIENTS && PrevTargetId != m_aLocalIds[DummyTee] && PrevTargetId != MainId &&
                m_Snap.m_aCharacters[PrevTargetId].m_Active)
            {
                const vec2 HoldDir = m_aClients[PrevTargetId].m_RegularPredicted.m_Pos - DummyPos;
                const float HoldDist = length(HoldDir);
                if(HoldDir.y > 0.0f && HoldDist <= radius2 + 60.0f)
                {
                    const float HoldSegLenSq = dot(HoldDir, HoldDir);
                    bool HoldRayHitsMain = false;
                    if(HoldSegLenSq > 1.0f)
                    {
                        const vec2 HoldAP = LocalPos - DummyPos;
                        float HoldRayT = dot(HoldAP, HoldDir) / HoldSegLenSq;
                        HoldRayT = std::clamp(HoldRayT, 0.0f, 1.0f);
                        HoldRayHitsMain = distance(LocalPos, DummyPos + HoldDir * HoldRayT) < 44.0f;
                    }
                    else
                        HoldRayHitsMain = true;
                    if(!HoldRayHitsMain)
                    {
                        TargetCid = PrevTargetId;
                        ClosestDist = HoldDist;
                    }
                }
            }

            if(TargetCid == -1)
            {
                for(int i = 0; i < MAX_CLIENTS; i++)
                {
                    if(i == m_aLocalIds[DummyTee] || i == MainId) continue; // Запрещено хукать себя и Мейна
                    if(!m_Snap.m_aCharacters[i].m_Active) continue;

                    vec2 TargetPos = m_aClients[i].m_RegularPredicted.m_Pos;
                    vec2 ToTarget = TargetPos - DummyPos;

                    // ФОВ вниз 180 градусов: цель должна быть строго ниже дамми
                    if(ToTarget.y <= 0.0f) continue;

                    float Dist = length(ToTarget);

                    // МЕГА-ЗАПРЕТ: хук цепляет первое тело на пути — если луч
                    // дамми→тишка проходит по мейну (пара перевёрнута), не хукаем.
                    {
                        const float ClsSegLenSq = dot(ToTarget, ToTarget);
                        bool ClsRayHitsMain = false;
                        if(ClsSegLenSq > 1.0f)
                        {
                            const vec2 ClsAP = LocalPos - DummyPos;
                            float ClsRayT = dot(ClsAP, ToTarget) / ClsSegLenSq;
                            ClsRayT = std::clamp(ClsRayT, 0.0f, 1.0f);
                            ClsRayHitsMain = distance(LocalPos, DummyPos + ToTarget * ClsRayT) < 44.0f;
                        }
                        else
                            ClsRayHitsMain = true;
                        if(ClsRayHitsMain)
                            continue;
                    }

                    if(Dist <= ClosestDist)
                    {
                        ClosestDist = Dist;
                        TargetCid = i;
                    }
                }
            }
            s_aTripleTargetId[ActiveDummy] = TargetCid;

            if(TargetCid != -1)
            {
                // Между ударами: прицел на ближайшего нижнего игрока
                vec2 TargetPos = m_aClients[TargetCid].m_RegularPredicted.m_Pos;
                vec2 TDir = TargetPos - DummyPos;
                if(length(TDir) > 0.001f)
                    TDir = normalize(TDir) * 1000.0f;
                else
                    TDir = vec2(0, 1000.0f);

                Out.m_TargetX = (int)TDir.x;
                Out.m_TargetY = (int)TDir.y;
                
                // Удерживаем хук на нижнем игроке, пока не придет время следующего удара
                Out.m_Hook = (ClosestDist <= radius2) ? 1 : 0;
            }
            else
            {
                // Нет цели — нет хука
                Out.m_Hook = 0;
            }
        }
    }

    // ── Отправка инпута ──
    bool NeedSend = Force || g_Config.m_ClMioNoDummyDelay || PseudoFlyOn || DummyHammerMode || Out.m_Hook != 0 || DoStrikeNow || TripleFlyOn;
    if(NeedSend)
    {
        m_DummyFire++;
    }
    else
    {
        if(m_DummyFire % 25 != 0)
        {
            m_DummyFire++;
            return 0;
        }
        m_DummyFire++;
    }

    mem_copy(pData, &Out, sizeof(Out));
    return sizeof(Out);
}

void CGameClient::OnConnected()
{
        const char *pConnectCaption = DemoPlayer()->IsPlaying() ? Localize("Preparing demo playback") : Localize("Connected");
        const char *pLoadMapContent = Localize("Initializing map logic");
        // render loading before skip is calculated
        m_Menus.RenderLoading(pConnectCaption, pLoadMapContent, 0);
        m_Layers.Init(Map(), false);
        m_Collision.Init(Layers());
        m_GameWorld.m_Core.InitSwitchers(m_Collision.m_HighestSwitchNumber);
        m_GameWorld.m_PredictedEvents.clear();
        m_RaceHelper.Init(this);

        // render loading before going through all components
        m_Menus.RenderLoading(pConnectCaption, pLoadMapContent, 0);
        for(auto &pComponent : m_vpAll)
        {
                pComponent->OnMapLoad();
                pComponent->OnReset();
        }

        ConfigManager()->ResetGameSettings();
        LoadMapSettings();

        if(Client()->State() != IClient::STATE_DEMOPLAYBACK)
        {
                Client()->SetLoadingStateDetail(IClient::LOADING_STATE_DETAIL_GETTING_READY);
                m_Menus.RenderLoading(pConnectCaption, Localize("Sending initial client info"), 0);

                // send the initial info
                SendInfo(true);
                // we should keep this in for now, because otherwise you can't spectate
                // people at start as the other info 64 packet is only sent after the first
                // snap
                Client()->Rcon("crashmeplx");

                m_LocalServer.RconAuthIfPossible();
        }
}

\
void CGameClient::OnReset()
{
        m_Avoid.OnReset();
        m_ClassicAvoid.OnReset();
        m_SoloFlyController.Reset();
        m_SoloFlyViewActive = false;
        m_SoloFlyMode = CMioSoloFly::OFF;
        m_WFlyController.Reset();
        m_WFlyViewActive = false;
        m_WFlyTargetPinned = false;
        m_WFlyDummyOverrideActive = false;
        InvalidateSnapshot();
        for(auto &Observation : m_aAutoUnfreezeShotObservation)
                Observation = {};
        for(auto &DummyHistory : m_aaAutoUnfreezeTeeHistory)
                for(auto &History : DummyHistory)
                        History = {};
        std::fill(std::begin(m_aAutoUnfreezeTeeHistoryWrite), std::end(m_aAutoUnfreezeTeeHistoryWrite), 0);
        std::fill(std::begin(m_aAutoUnfreezeObservedPredictionLead), std::end(m_aAutoUnfreezeObservedPredictionLead), 0.0f);
        std::fill(std::begin(m_aAutoUnfreezeObservedOriginOffset), std::end(m_aAutoUnfreezeObservedOriginOffset), vec2(0.0f, 0.0f));
        mem_zero(m_aaAutoUnfreezeObservedPredictionLeadCount, sizeof(m_aaAutoUnfreezeObservedPredictionLeadCount));
        std::fill(std::begin(m_aAutoUnfreezeObservedSamples), std::end(m_aAutoUnfreezeObservedSamples), 0);
        for(auto &DummyLearning : m_aaAutoUnfreezeLearning)
                for(auto &Entry : DummyLearning)
                        Entry = {};

        m_EditorMovementDelay = 5;

        m_PredictedTick = -1;
        std::fill(std::begin(m_aLastNewPredictedTick), std::end(m_aLastNewPredictedTick), -1);

        m_LastRoundStartTick = -1;
        m_LastRaceTick = -1;
        m_LastFlagCarrierRed = -4;
        m_LastFlagCarrierBlue = -4;

        std::fill(std::begin(m_aCheckInfo), std::end(m_aCheckInfo), -1);

        // Laser unfreeze reset
    m_vLaserUnfreezePath.clear();
    m_LaserUnfreezePathTime = 0;
    g_Config.m_ClZzAutoUnfreeze = 0;
    g_Config.m_ClZzLaserUnfreeze = 0;

        // m_aDDNetVersionStr is initialized once in OnInit

        std::fill(std::begin(m_aLastPos), std::end(m_aLastPos), vec2(0.0f, 0.0f));
        std::fill(std::begin(m_aLastActive), std::end(m_aLastActive), false);

        m_GameOver = false;
        m_GamePaused = false;

        m_SuppressEvents = false;
        m_NewTick = false;
        m_NewPredictedTick = false;

        m_aFlagDropTick[TEAM_RED] = 0;
        m_aFlagDropTick[TEAM_BLUE] = 0;

        m_ServerMode = SERVERMODE_PURE;
        mem_zero(&m_GameInfo, sizeof(m_GameInfo));

        m_DemoSpecId = SPEC_FOLLOW;
        m_LocalCharacterPos = vec2(0.0f, 0.0f);

        m_PredictedPrevChar.Reset();
        m_PredictedChar.Reset();

        // m_Snap was cleared in InvalidateSnapshot

        std::fill(std::begin(m_aLocalTuneZone), std::end(m_aLocalTuneZone), -1);
        std::fill(std::begin(m_aReceivedTuning), std::end(m_aReceivedTuning), false);
        std::fill(std::begin(m_aExpectingTuningForZone), std::end(m_aExpectingTuningForZone), -1);
        std::fill(std::begin(m_aExpectingTuningSince), std::end(m_aExpectingTuningSince), 0);
        std::fill(std::begin(m_aTuning), std::end(m_aTuning), CTuningParams());

        m_ActiveRecordings.reset();

        for(auto &Client : m_aClients)
                Client.Reset();

        for(auto &Stats : m_aStats)
                Stats.Reset();

        std::fill(std::begin(m_aNextChangeInfo), std::end(m_aNextChangeInfo), -1);
        std::fill(std::begin(m_aLocalIds), std::end(m_aLocalIds), -1);
        m_DummyInput = {};
        m_HammerInput = {};
        m_DummyFire = 0;
        m_ReceivedDDNetPlayer = false;
        m_ReceivedDDNetPlayerFinishTimes = false;
        m_ReceivedDDNetPlayerFinishTimesMillis = false;

        m_Teams.Reset();
        m_GameWorld.Clear();
        m_GameWorld.m_WorldConfig.m_InfiniteAmmo = true;
        m_PredictedWorld.CopyWorld(&m_GameWorld);
        m_PrevPredictedWorld.CopyWorld(&m_PredictedWorld);
        m_RegularPredictedWorld.CopyWorldClean(&m_PredictedWorld);
        m_PrevRegularPredictedWorld.CopyWorldClean(&m_PredictedWorld);

        m_vSnapEntities.clear();

        std::fill(std::begin(m_aDDRaceMsgSent), std::end(m_aDDRaceMsgSent), false);
        std::fill(std::begin(m_aShowOthers), std::end(m_aShowOthers), SHOW_OTHERS_NOT_SET);
        std::fill(std::begin(m_aEnableSpectatorCount), std::end(m_aEnableSpectatorCount), -1);
        std::fill(std::begin(m_aLastUpdateTick), std::end(m_aLastUpdateTick), 0);

        m_IsDummySwapping = false;
        m_CharOrder.Reset();
        std::fill(std::begin(m_aSwitchStateTeam), std::end(m_aSwitchStateTeam), -1);

        m_MapBestTimeSeconds = FinishTime::UNSET;
        m_MapBestTimeMillis = 0;
        m_aMapDescription[0] = '\0';

        // m_MapBugs and m_aTuningList are reset in LoadMapSettings

        m_LastShowDistanceZoom = 0.0f;
        m_LastZoom = 0.0f;
        m_LastScreenAspect = 0.0f;
        m_LastDeadzone = 0.0f;
        m_LastFollowFactor = 0.0f;
        m_LastDummyConnected = false;

        m_MultiViewPersonalZoom = 0.0f;
        m_MultiViewActivated = false;
        m_MultiView.m_IsInit = false;

        m_CursorInfo.m_CursorOwnerId = -1;
        m_CursorInfo.m_NumSamples = 0;

        for(auto &pComponent : m_vpAll)
                pComponent->OnReset();
        if(m_pKoGAIController)
                m_pKoGAIController->OnReset();

        Editor()->ResetMentions();
        Editor()->ResetIngameMoved();

        Collision()->Unload();
        Layers()->Unload();
}

void CGameClient::UpdatePositions()
{
        // local character position
        if(g_Config.m_ClPredict && Client()->State() != IClient::STATE_DEMOPLAYBACK)
        {
                if(!AntiPingPlayers())
                {
                        if(!m_Snap.m_pLocalCharacter || (m_Snap.m_pGameInfoObj && m_Snap.m_pGameInfoObj->m_GameStateFlags & GAMESTATEFLAG_GAMEOVER))
                        {
                                // don't use predicted
                        }
                        else
                                m_LocalCharacterPos = mix(m_PredictedPrevChar.m_Pos, m_PredictedChar.m_Pos, Client()->PredIntraGameTick(g_Config.m_ClDummy));
                }
                else
                {
                        if(!(m_Snap.m_pGameInfoObj && m_Snap.m_pGameInfoObj->m_GameStateFlags & GAMESTATEFLAG_GAMEOVER))
                        {
                                if(m_Snap.m_pLocalCharacter)
                                        m_LocalCharacterPos = mix(m_PredictedPrevChar.m_Pos, m_PredictedChar.m_Pos, Client()->PredIntraGameTick(g_Config.m_ClDummy));
                        }
                        //              else
                        //                      m_LocalCharacterPos = mix(m_PredictedPrevChar.m_Pos, m_PredictedChar.m_Pos, Client()->PredIntraGameTick(g_Config.m_ClDummy));
                }
        }
        else if(m_Snap.m_pLocalCharacter && m_Snap.m_pLocalPrevCharacter)
        {
                m_LocalCharacterPos = mix(
                        vec2(m_Snap.m_pLocalPrevCharacter->m_X, m_Snap.m_pLocalPrevCharacter->m_Y),
                        vec2(m_Snap.m_pLocalCharacter->m_X, m_Snap.m_pLocalCharacter->m_Y), Client()->IntraGameTick(g_Config.m_ClDummy));
        }

        // spectator position
        if(m_Snap.m_SpecInfo.m_Active)
        {
                if(m_MultiViewActivated)
                {
                        HandleMultiView();
                }
                else if(Client()->State() == IClient::STATE_DEMOPLAYBACK && m_DemoSpecId != SPEC_FOLLOW && m_Snap.m_SpecInfo.m_SpectatorId != SPEC_FREEVIEW)
                {
                        m_Snap.m_SpecInfo.m_Position = mix(
                                vec2(m_Snap.m_aCharacters[m_Snap.m_SpecInfo.m_SpectatorId].m_Prev.m_X, m_Snap.m_aCharacters[m_Snap.m_SpecInfo.m_SpectatorId].m_Prev.m_Y),
                                vec2(m_Snap.m_aCharacters[m_Snap.m_SpecInfo.m_SpectatorId].m_Cur.m_X, m_Snap.m_aCharacters[m_Snap.m_SpecInfo.m_SpectatorId].m_Cur.m_Y),
                                Client()->IntraGameTick(g_Config.m_ClDummy));
                        m_Snap.m_SpecInfo.m_UsePosition = true;
                }
                else if(m_Snap.m_pSpectatorInfo && ((Client()->State() == IClient::STATE_DEMOPLAYBACK && m_DemoSpecId == SPEC_FOLLOW) || (Client()->State() != IClient::STATE_DEMOPLAYBACK && m_Snap.m_SpecInfo.m_SpectatorId != SPEC_FREEVIEW)))
                {
                        if(m_Snap.m_pPrevSpectatorInfo && m_Snap.m_pPrevSpectatorInfo->m_SpectatorId == m_Snap.m_pSpectatorInfo->m_SpectatorId)
                                m_Snap.m_SpecInfo.m_Position = mix(vec2(m_Snap.m_pPrevSpectatorInfo->m_X, m_Snap.m_pPrevSpectatorInfo->m_Y),
                                        vec2(m_Snap.m_pSpectatorInfo->m_X, m_Snap.m_pSpectatorInfo->m_Y), Client()->IntraGameTick(g_Config.m_ClDummy));
                        else
                                m_Snap.m_SpecInfo.m_Position = vec2(m_Snap.m_pSpectatorInfo->m_X, m_Snap.m_pSpectatorInfo->m_Y);
                        m_Snap.m_SpecInfo.m_UsePosition = true;
                }
        }

        if(!m_MultiViewActivated && m_MultiView.m_IsInit)
                ResetMultiView();

        UpdateRenderedCharacters();
}

void CGameClient::RenderDummyPreview()
{
    if(!g_Config.m_ClMioDummyPreview || Client()->State() != IClient::STATE_ONLINE || m_Menus.IsActive())
        return;
    const int Slot = g_Config.m_ClMioDummyPreviewSlot ? g_Config.m_ClMioDummyPreviewSlot : Client()->DummyManagerActiveSlot();
    const int Id = Client()->DummyManagerClientId(Slot);
    CNetObj_Character Current{}, Previous{};
    const bool Available = Client()->DummyManagerPreviewCharacter(Slot, Id, Current, Previous);
    const int SW = Graphics()->ScreenWidth(), SH = Graphics()->ScreenHeight();
    if(SW < 64 || SH < 64) return;
    const int W = SW * g_Config.m_ClMioDummyPreviewSize / 100;
    const int H = std::max(40, int(W / Graphics()->WorldAspect()));
    const int Margin = std::max(8, SW / 100), Header = std::max(18, SH / 40);
    const int Corner = g_Config.m_ClMioDummyPreviewCorner;
    const int X = Corner % 2 ? Margin : SW - W - Margin;
    const int Y = Corner < 2 ? Margin : SH - H - Header - Margin;
    float x0, y0, x1, y1;
    Graphics()->GetScreen(&x0, &y0, &x1, &y1);
    Graphics()->MapScreen(0, 0, SW, SH);
    Graphics()->TextureClear();
    Graphics()->DrawRect(X - 1, Y - 1, W + 2, H + Header + 2, ColorRGBA(.45f,.34f,.64f,.95f), 0, 0);
    Graphics()->DrawRect(X, Y, W, H + Header, ColorRGBA(.055f,.045f,.08f,1), 0, 0);
    char aLabel[96];
    str_format(aLabel, sizeof(aLabel), "Dummy Preview #%d%s", Slot, Available ? "" : " — waiting for dummy");
    TextRender()->TextColor(1, 1, 1, 1);
    TextRender()->Text(X + 5, Y + 2, Header * .65f, aLabel);
    if(Available)
    {
        const vec2 Center(Current.m_X, Current.m_Y);
        const vec2 SavedCenter = m_Camera.m_Center;
        const float SavedZoom = m_Camera.m_Zoom;
        m_Camera.m_Center = Center;
        m_Camera.m_Zoom = 1.f;
        // Viewport changes keep camera and input state untouched. Only pure map/tee draws run twice.
        Graphics()->ClipDisable();
        Graphics()->UpdateViewport(X, SH - Y - Header - H, W, H, false);
        Graphics()->MapScreen(0, 0, SW, SH);
        Graphics()->TextureClear();
        Graphics()->DrawRect(0, 0, SW, SH, color_cast<ColorRGBA>(ColorHSLA(g_Config.m_ClBackgroundColor)).WithAlpha(1), 0, 0);
        m_MapLayersBackground.OnRender();
        Graphics()->MapScreenToInterface(Center.x, Center.y, 1.f);
        for(int Player = 0; Player < MAX_CLIENTS; ++Player)
        {
            CNetObj_Character Cur{}, Prev{};
            if(!Client()->DummyManagerPreviewCharacter(Slot, Player, Cur, Prev)) continue;
            CTeeRenderInfo Info = m_aClients[Player].m_RenderInfo;
            if(Player == Id && !m_aClients[Player].m_Active)
            {
                const auto &Profile = Client()->DummyManagerProfile(Slot);
                Info.Apply(m_Skins.Find(Profile.m_aSkin));
                Info.ApplyColors(Profile.m_CustomColor, Profile.m_ColorBody, Profile.m_ColorFeet);
            }
            m_Players.RenderPracticeTee(Prev, Cur, Info, 1.f, 1.f);
        }
        m_MapLayersForeground.OnRender();
        Graphics()->ClipDisable();
        Graphics()->UpdateViewport(0, 0, SW, SH, false);
        m_Camera.m_Center = SavedCenter;
        m_Camera.m_Zoom = SavedZoom;
    }
    Graphics()->MapScreen(x0, y0, x1, y1);
    Graphics()->TextureClear();
    TextRender()->TextColor(TextRender()->DefaultTextColor());
}

void CGameClient::OnRender()
{
        std::vector<std::string> PrivacyNames={Client()->PlayerName(),Client()->DummyName(),g_Config.m_PlayerName,g_Config.m_ClDummyName};
        for(int Id:m_aLocalIds) if(Id>=0 && Id<MAX_CLIENTS && m_aClients[Id].m_Active) PrivacyNames.emplace_back(m_aClients[Id].m_aName);
        const bool PrivacyChanged=MioNameProtect::Configure(g_Config.m_ClMioNameProtect,g_Config.m_ClMioNameProtectName,PrivacyNames);
        static std::string PreviousPrivacySkin;
        const std::string PrivacySkin=g_Config.m_ClMioNameProtectSkin;
        if(PrivacyChanged || PrivacySkin!=PreviousPrivacySkin)
        {
            PreviousPrivacySkin=PrivacySkin;
            // Invalidate existing glyph containers, including old chat/HUD text.
            Client()->OnWindowResize();
            for(auto &pInfo:m_vpManagedTeeRenderInfos) if(pInfo->m_MioLocalIdentity) RefreshSkin(pInfo);
            for(int Id:m_aLocalIds) if(Id>=0 && Id<MAX_CLIENTS && m_aClients[Id].m_pSkinInfo) m_aClients[Id].UpdateSkinInfo();
        }

        // Mio fly v13 (замещает v11 «прицел не привязываем к камере — им ведёт игрок»):
        // прицел тушки смотрит на прицел-цель (центр камеры); автопилот
        // всё равно ведёт пару сам, это только визуал.
        if(m_WFlyViewActive || m_SoloFlyViewActive)
        {
                m_Controls.m_aMousePos[g_Config.m_ClDummy] = m_WFlyCamPos - m_LocalCharacterPos;
        }

        const ColorRGBA ClearColor = color_cast<ColorRGBA>(ColorHSLA(g_Config.m_ClOverlayEntities ? g_Config.m_ClBackgroundEntitiesColor : g_Config.m_ClBackgroundColor));
        Graphics()->Clear(ClearColor.r, ClearColor.g, ClearColor.b);

        // check if multi view got activated
        if(!m_MultiView.m_IsInit && m_MultiViewActivated)
        {
                int TeamId = 0;
                if(m_Snap.m_SpecInfo.m_SpectatorId >= 0)
                        TeamId = m_Teams.Team(m_Snap.m_SpecInfo.m_SpectatorId);

                if(TeamId > MAX_CLIENTS || TeamId < 0)
                        TeamId = 0;

                if(!InitMultiView(TeamId))
                {
                        dbg_msg("MultiView", "No players found to spectate");
                        ResetMultiView();
                }
        }

        // update the local character and spectate position
        UpdatePositions();

        // ══════════════════════════════════════════════════════════
        // AUTO RESPAWN (Misc): если тишка стоит во фризе дольше
        // заданных секунд — сам делает reset (kill), чтобы разморозиться.
        // ══════════════════════════════════════════════════════════
        static int64_t s_AutoRespawnFreezeStart = 0;
        static int s_AutoRespawnLastKillTick = 0;
        const bool AutoRespawnActive = g_Config.m_ClZzAutoRespawn &&
            Client()->State() == IClient::STATE_ONLINE &&
            m_Snap.m_pLocalCharacter && !m_Snap.m_SpecInfo.m_Active;
        if(AutoRespawnActive)
        {
            const int LocalIdAR = m_Snap.m_LocalClientId;
            const bool FrozenAR = LocalIdAR >= 0 && LocalIdAR < MAX_CLIENTS &&
                (m_aClients[LocalIdAR].m_Predicted.m_IsInFreeze != 0 ||
                 m_aClients[LocalIdAR].m_DeepFrozen || m_aClients[LocalIdAR].m_LiveFrozen ||
                 m_aClients[LocalIdAR].m_FreezeEnd > Client()->GameTick(g_Config.m_ClDummy));
            const int64_t NowAR = time_get();
            if(FrozenAR)
            {
                if(s_AutoRespawnFreezeStart == 0)
                    s_AutoRespawnFreezeStart = NowAR;
                const int64_t DelayAR = (int64_t)time_freq() *
                    std::clamp(g_Config.m_ClZzAutoRespawnSeconds, 1, 120);
                const int TickAR = Client()->GameTick(g_Config.m_ClDummy);
                if(NowAR - s_AutoRespawnFreezeStart >= DelayAR && TickAR - s_AutoRespawnLastKillTick > Client()->GameTickSpeed())
                {
                    SendKill();
                    s_AutoRespawnLastKillTick = TickAR;
                    s_AutoRespawnFreezeStart = 0;
                }
            }
            else
            {
                s_AutoRespawnFreezeStart = 0;
            }
        }
        else
        {
            s_AutoRespawnFreezeStart = 0;
        }

        // display warnings
        if(m_Menus.CanDisplayWarning())
        {
                std::optional<SWarning> Warning = Graphics()->CurrentWarning();
                if(!Warning.has_value())
                {
                        Warning = Client()->CurrentWarning();
                }
                if(Warning.has_value())
                {
                        const SWarning &TheWarning = Warning.value();
                        m_Menus.PopupWarning(TheWarning.m_aWarningTitle[0] == '\0' ? Localize("Warning") : TheWarning.m_aWarningTitle, TheWarning.m_aWarningMsg, Localize("Ok"), TheWarning.m_AutoHide ? 10s : 0s);
                }
        }

        // update camera data prior to CControls::OnRender to allow CControls::m_aTargetPos to compensate using camera data
    m_MioRender.Update();
    m_Camera.UpdateCamera();

    // --- FLIGHT CAMERA OVERRIDE ---
        // Mio fly v13 (замещает v11 «камера остаётся на тушке, прицел ведёт игрок»):
        // наблюдение — жёсткий центр камеры = прицел-цель при любом полёте;
        // тушки остаются в игре, автопилот ведёт пару к ней.
        if((g_Config.m_ClZzWFlyEnabled && m_WFlyViewActive) || m_SoloFlyViewActive)
        {
                m_Camera.m_Center = m_WFlyCamPos;
                // Обновляем курсор ПОСЛЕ UpdatePositions — без задержки кадра
                m_Controls.m_aMousePos[g_Config.m_ClDummy] = m_WFlyCamPos - m_LocalCharacterPos;
        }
        UpdateSpectatorCursor();

	// Camera::OnRender establishes the stable camera; all world components
	// receive the same transient offset, without polluting smoothing history.
	const vec2 Shake = m_MioRender.CameraShake();
	for(auto &pComponent : m_vpAll)
	{
        if(pComponent == &m_Hud && m_Chat.IsActive() && !g_Config.m_ClZzClickGui &&
            g_Config.m_ClZzVisualBlur && g_Config.m_ClMioBlurArea == 0)
        {
            Graphics()->MapScreen(0, 0, Graphics()->ScreenWidth(), Graphics()->ScreenHeight());
            if(ZZGlass::Capture(Graphics(), g_Config.m_ClZzVisualBlurStrength))
                ZZGlass::DrawFullscreenBlur(Graphics(), Graphics()->ScreenWidth(), Graphics()->ScreenHeight(), 1.f);
        }
        if(pComponent == &m_Hud) RenderDummyPreview();
		if(pComponent == &m_Camera)
			pComponent->OnRender();
		else
		{
			const vec2 Center = m_Camera.m_Center;
			m_Camera.m_Center = Center + Shake;
            if(pComponent == &m_MapLayersForeground) m_MioRender.RenderParticlesBehindTiles();
			pComponent->OnRender();
			m_Camera.m_Center = Center;
		}
	}

	// clear all events/input for this frame
	Input()->Clear();

	CLineInput::RenderCandidates();

        const bool WasNewTick = m_NewTick;

        // clear new tick flags
        m_NewTick = false;
        m_NewPredictedTick = false;

        if(g_Config.m_ClDummy && !Client()->DummyConnected())
                g_Config.m_ClDummy = 0;

        // Mio phone: make sure a connected dummy really joins and spawns.
        MioDummyWatchdog();

        // resend player and dummy info if it was filtered by server
        if(m_aLocalIds[0] >= 0 && Client()->State() == IClient::STATE_ONLINE && !m_Menus.IsActive() && WasNewTick)
        {
                if(m_aCheckInfo[0] == 0 && !g_Config.m_ClMioSkinFlicker && !m_MioFlickerSent)
                {
                        if(m_pClient->IsSixup())
                        {
                                if(!GotWantedSkin7(false))
                                        SendSkinChange7(false);
                                else
                                        m_aCheckInfo[0] = -1;
                        }
                        else
                        {
                                if(
                                        str_comp(m_aClients[m_aLocalIds[0]].m_aName, Client()->PlayerName()) ||
                                        str_comp(m_aClients[m_aLocalIds[0]].m_aClan, g_Config.m_PlayerClan) ||
                                        m_aClients[m_aLocalIds[0]].m_Country != g_Config.m_PlayerCountry ||
                                        str_comp(m_aClients[m_aLocalIds[0]].m_aSkinName, g_Config.m_ClPlayerSkin) ||
                                        m_aClients[m_aLocalIds[0]].m_UseCustomColor != g_Config.m_ClPlayerUseCustomColor ||
                                        m_aClients[m_aLocalIds[0]].m_ColorBody != MioClientMarkedColor(g_Config.m_ClPlayerColorBody, true) ||
                                        m_aClients[m_aLocalIds[0]].m_ColorFeet != MioClientMarkedColor(g_Config.m_ClPlayerColorFeet, false))
                                        SendInfo(false);
                                else
                                        m_aCheckInfo[0] = -1;
                        }
                }

                if(m_aCheckInfo[0] > 0)
                {
                        m_aCheckInfo[0] -= minimum(Client()->GameTick(0) - Client()->PrevGameTick(0), m_aCheckInfo[0]);
                }

                if(m_aLocalIds[1] >= 0)
                {
                        if(m_aCheckInfo[1] == 0)
                        {
                                if(m_pClient->IsSixup())
                                {
                                        if(!GotWantedSkin7(true))
                                                SendSkinChange7(true);
                                        else
                                                m_aCheckInfo[1] = -1;
                                }
                                else
                                {
                                        if(
                                                str_comp(m_aClients[m_aLocalIds[1]].m_aName, Client()->DummyName()) ||
                                                str_comp(m_aClients[m_aLocalIds[1]].m_aClan, g_Config.m_ClDummyClan) ||
                                                m_aClients[m_aLocalIds[1]].m_Country != g_Config.m_ClDummyCountry ||
                                                str_comp(m_aClients[m_aLocalIds[1]].m_aSkinName, g_Config.m_ClDummySkin) ||
                                                m_aClients[m_aLocalIds[1]].m_UseCustomColor != g_Config.m_ClDummyUseCustomColor ||
                                                m_aClients[m_aLocalIds[1]].m_ColorBody != MioClientMarkedColor(g_Config.m_ClDummyColorBody, true) ||
                                                m_aClients[m_aLocalIds[1]].m_ColorFeet != MioClientMarkedColor(g_Config.m_ClDummyColorFeet, false))
                                                SendDummyInfo(false);
                                        else
                                                m_aCheckInfo[1] = -1;
                                }
                        }

                        if(m_aCheckInfo[1] > 0)
                        {
                                m_aCheckInfo[1] -= minimum(Client()->GameTick(1) - Client()->PrevGameTick(1), m_aCheckInfo[1]);
                        }
                }
        }
        
        // --- WFLY ROPE RENDER ---
        if(((g_Config.m_ClZzWFlyEnabled && m_WFlyViewActive) || m_SoloFlyViewActive) && m_Snap.m_pLocalCharacter)
        {
        float SavedFlyView[4], FlyView[4];
        Graphics()->GetScreen(&SavedFlyView[0], &SavedFlyView[1], &SavedFlyView[2], &SavedFlyView[3]);
        const float ScreenW = Graphics()->ScreenWidth(), ScreenH = Graphics()->ScreenHeight();
        Graphics()->MapScreenToWorld(m_Camera.m_Center.x, m_Camera.m_Center.y, 100, 100, 100, 0, 0, Graphics()->WorldAspect(), m_Camera.m_Zoom, FlyView);
        Graphics()->MapScreen(FlyView[0], FlyView[1], FlyView[2], FlyView[3]);

        const auto FlyPalette = GetZZThemePalette(g_Config.m_ClZzTheme, color_cast<ColorRGBA>(ColorHSLA(g_Config.m_UiColor, true)));
        const ColorRGBA FlyColor = g_Config.m_ClMioTeeGlint ? color_cast<ColorRGBA>(ColorHSLA(g_Config.m_ClMioShaderOutlineColor, true)) : FlyPalette.m_Accent;
        const ColorRGBA FlyHighlight = g_Config.m_ClMioTeeGlint ? color_cast<ColorRGBA>(ColorHSLA(g_Config.m_ClMioGlintColor, true)) : FlyPalette.m_AccentAlt;
        // Attach the indicator to the displayed tee, using the same world projection.
        vec2 Start = m_aClients[m_Snap.m_LocalClientId].m_RenderPos;
        // Mio fly v13 (замещает v11 «верёвка указывает на точку под прицелом»):
        // верёвка — от тушки к прицелу-цели (куда летит автопилот).
        vec2 End   = m_WFlyCamPos; // Mio fly v13: конец верёвки = прицел-цель

        const float Dist = distance(Start, End);
        if(Dist > 4.0f)
        {
                Graphics()->TextureClear();
                Graphics()->LinesBegin();

                // Провисание: чем длиннее верёвка, тем сильнее провисает
                // (прямо вниз по Y, в мировых координатах — для DDNet норм)
                const float Sag = std::clamp(Dist * 0.18f, 8.0f, 140.0f);

                // Лёгкая «живая» дрожь верёвки, как на физике
                const float Time = Client()->LocalTime() * 4.0f;
                const float Wobble = sinf(Time) * 4.0f + sinf(Time * 2.7f + 1.3f) * 2.0f;

                const vec2 Mid = (Start + End) * 0.5f + vec2(Wobble, Sag);

                const int Segments = 24;
                IGraphics::CLineItem aLine[Segments];

                auto CalcPoint = [&](float t) -> vec2
                {
                // Квадратичная Безье: P = (1-t)^2*Start + 2*(1-t)t*Mid + t^2*End
                const float u = 1.0f - t;
                return Start * (u * u) + Mid * (2.0f * u * t) + End * (t * t);
                };

                // Проход 1: тёмный контур толще — верёвка читается на любом фоне
                for(int i = 0; i < Segments; i++)
                {
                vec2 P0 = CalcPoint(i / (float)Segments);
                vec2 P1 = CalcPoint((i + 1) / (float)Segments);
                aLine[i] = IGraphics::CLineItem(P0.x, P0.y, P1.x, P1.y);
                }
                Graphics()->SetColor(0.05f, 0.05f, 0.05f, 0.85f);
                Graphics()->LinesDraw(aLine, Segments);

                // Проход 2: ядро верёвки, оранжевое с градиентом к концу
                for(int i = 0; i < Segments; i++)
                {
                vec2 P0 = CalcPoint(i / (float)Segments);
                vec2 P1 = CalcPoint((i + 1) / (float)Segments);
                aLine[i] = IGraphics::CLineItem(P0.x, P0.y, P1.x, P1.y);
                }
                Graphics()->SetColor(FlyColor.WithAlpha(.95f));
                Graphics()->LinesDraw(aLine, Segments);

                Graphics()->LinesEnd();

                // Маленькие «узелки» на концах верёвки — маркер хитбокса тишки
                Graphics()->QuadsBegin();
                Graphics()->SetColor(FlyHighlight);
                Graphics()->DrawCircle(Start.x, Start.y, 6.0f, 16);
                Graphics()->DrawCircle(End.x, End.y, 4.0f, 16);
                Graphics()->QuadsEnd();
        }

                // Mio fly v13: прицел-цель — крест и пульсирующая точка там,
                // куда автопилот ведёт пару. Виден всегда, даже когда тушки
                // за краем экрана, — наблюдение всегда знает, куда летит.
                {
                        Graphics()->TextureClear();
                        Graphics()->LinesBegin();
                        const vec2 aFlyCross[8] = {
                                End + vec2(-26.0f, 0.0f), End + vec2(-10.0f, 0.0f),
                                End + vec2(10.0f, 0.0f), End + vec2(26.0f, 0.0f),
                                End + vec2(0.0f, -26.0f), End + vec2(0.0f, -10.0f),
                                End + vec2(0.0f, 10.0f), End + vec2(0.0f, 26.0f)};
                        const IGraphics::CLineItem aFlyCrossLines[4] = {
                                IGraphics::CLineItem(aFlyCross[0].x, aFlyCross[0].y, aFlyCross[1].x, aFlyCross[1].y),
                                IGraphics::CLineItem(aFlyCross[2].x, aFlyCross[2].y, aFlyCross[3].x, aFlyCross[3].y),
                                IGraphics::CLineItem(aFlyCross[4].x, aFlyCross[4].y, aFlyCross[5].x, aFlyCross[5].y),
                                IGraphics::CLineItem(aFlyCross[6].x, aFlyCross[6].y, aFlyCross[7].x, aFlyCross[7].y)};
                        Graphics()->SetColor(FlyHighlight.WithAlpha(0.95f));
                        Graphics()->LinesDraw(aFlyCrossLines, 4);
                        Graphics()->LinesEnd();
                        Graphics()->QuadsBegin();
                        const float FlyPulse = 10.0f + sinf(Client()->LocalTime() * 3.2f) * 2.5f;
                        Graphics()->SetColor(FlyHighlight.WithAlpha(0.30f));
                        Graphics()->DrawCircle(End.x, End.y, FlyPulse, 24);
                        Graphics()->SetColor(FlyHighlight.WithAlpha(0.90f));
                        Graphics()->DrawCircle(End.x, End.y, 5.0f, 16);
                        Graphics()->QuadsEnd();
                }

                // ── WFLY HUD: плашка "Одинаково по x" + индикатор состояния ──
                // Рисуем в экранных координатах над прицелом (центр WFly-камеры).
                const int MainId = m_aLocalIds[g_Config.m_ClDummy];
                const int DummyId = m_aLocalIds[!g_Config.m_ClDummy];
                if(m_SoloFlyViewActive || (MainId >= 0 && MainId < MAX_CLIENTS && DummyId >= 0 && DummyId < MAX_CLIENTS &&
                        m_Snap.m_aCharacters[MainId].m_Active && m_Snap.m_aCharacters[DummyId].m_Active))
                {
                        Graphics()->MapScreen(0.0f, 0.0f, ScreenW, ScreenH);
                        const float CrossX = ScreenW / 2.0f;
                        const float CrossY = ScreenH / 2.0f;
                        const float FontSize = std::max(14.0f, ScreenH / 42.0f);

                        // Красная плашка "Одинаково по x" — появляется, когда X совпадают.
                        if(!m_SoloFlyViewActive && m_WFlyEqualX)
                        {
                                static const char *const pEqualXText = "Одинаково по оси x";
                                const float TW = TextRender()->TextWidth(FontSize, pEqualXText);
                                TextRender()->TextColor(1.0f, 0.15f, 0.15f, 1.0f);
                                TextRender()->Text(CrossX - TW / 2.0f, CrossY - FontSize * 2.4f, FontSize, pEqualXText);
                                TextRender()->TextColor(TextRender()->DefaultTextColor());
                        }

                        // Мелкий индикатор состояния пары (в полёте / на земле).
                        // "3X" — Auto Triple Fly держит стороннюю тишку на крючке.
                        {
                                char aState[64];
                                const bool OnGround = (m_WFlyFlightState == EWFlyFlightState::ON_GROUND);
                                const bool TripleHudOn = !m_SoloFlyViewActive && g_Config.m_ClZzAutoFlyTripleFly != 0;
                                const auto &FlyState = m_WFlyController.Result();
                                str_format(aState, sizeof(aState), "%s | %s%s%s", m_SoloFlyViewActive ? "SOLO" : OnGround ? "ON GROUND" : "FLYING",
                                    m_SoloFlyViewActive ? (m_SoloFlyMode == CMioSoloFly::JET ? "JET FLY" : "HOOK RIDE") : CMioFlyController::Name(FlyState.m_Technique),
                                    (m_SoloFlyViewActive ? !m_SoloFlyController.Available() : FlyState.m_Unavailable) ? " (unavailable)" : "",
                                    TripleHudOn && m_WFlyTripleState != 0 ? " | 3X" : "");
                                const float StateSize = FontSize * 0.62f;
                                const float TW = TextRender()->TextWidth(StateSize, aState);
                                TextRender()->TextColor(1.0f, 1.0f, 1.0f, 0.65f);
                                TextRender()->Text(CrossX - TW / 2.0f, CrossY - FontSize * 3.6f, StateSize, aState);
                                TextRender()->TextColor(TextRender()->DefaultTextColor());
                        }
                }
                Graphics()->MapScreen(SavedFlyView[0], SavedFlyView[1], SavedFlyView[2], SavedFlyView[3]);
        }

        m_MioRender.RenderBackdropTest();
        if(g_Config.m_ClZzBloom && g_Config.m_ClZzBloomIntensity > 0 && Graphics()->IsBackdropSupported())
                Graphics()->ApplyBloom(g_Config.m_ClZzBloomThreshold / 100.f, g_Config.m_ClZzBloomIntensity / 100.f * 0.25f, std::min(3, g_Config.m_ClZzBloomPasses));
        m_Avoid.Render(this); // Mio v19: KRX Avoid ESP (track point / aimbot)
        UpdateManagedTeeRenderInfos();
}

void CGameClient::OnDummySlotChange(int Fire, int NextWeapon, int PrevWeapon)
{
    m_SoloFlyController.Reset();
    m_SoloFlyViewActive = false;
    m_WFlyController.Reset();
    m_Controls.ResetInput(1);
    auto &Input = m_Controls.m_aInputData[1];
    Input.m_Fire = (Fire + (Fire & 1)) & INPUT_STATE_MASK;
    Input.m_NextWeapon = NextWeapon;
    Input.m_PrevWeapon = PrevWeapon;
    Input.m_Hook = Input.m_Jump = Input.m_Direction = 0;
    m_Controls.m_aLastData[1] = Input;
    m_DummyInput = Input;
    m_WFlyTargetPinned = false;
    m_WFlyDummyOverrideActive = false;
    m_WFlyPulseLatch = false;
    m_WFlyDummyChase = false;
    m_WFlyLastTick = -1;
}

void CGameClient::OnDummyDisconnect()
{
        m_WFlyController.Reset();
        m_aLocalIds[1] = -1;
        m_aDDRaceMsgSent[1] = false;
        m_aShowOthers[1] = SHOW_OTHERS_NOT_SET;
        m_aEnableSpectatorCount[1] = -1;
        m_aLastNewPredictedTick[1] = -1;
        m_IsDummySwapping = 0;
}

void CGameClient::MioDummyWatchdog()
{
        if(Client()->State() != IClient::STATE_ONLINE || !Client()->DummyConnected())
        {
                m_MioDummyWatch = -1.0f;
                m_MioDummyWatchStage = 0;
                return;
        }
        const float Now = Client()->LocalTime();
        if(m_MioDummyWatch < 0.0f)
        {
                m_MioDummyWatch = Now;
                m_MioDummyWatchStage = 0;
                return;
        }
        if(m_MioDummyWatchStage >= 4)
                return;
        const float Alive = Now - m_MioDummyWatch;
        const int DummyId = m_aLocalIds[1];
        if(DummyId < 0)
        {
                // The server never processed the dummy join (start info
                // was lost) - redo the connection handshake once.
                if(Alive > 8.0f && m_MioDummyWatchStage < 1)
                {
                        m_MioDummyWatchStage = 1;
                        Client()->MioRetryDummyHandshake();
                        Console()->Print(IConsole::OUTPUT_LEVEL_STANDARD, "mio/dummy",
                                "dummy did not join - retrying the connection handshake");
                }
                return;
        }
        if(!m_Snap.m_apPlayerInfos[DummyId])
                return;
        if(m_Snap.m_apPlayerInfos[DummyId]->m_Team == TEAM_SPECTATORS)
        {
                // A fresh dummy parked in spectators joins the game once,
                // exactly like the desktop dummy does on connect.
                if(Alive > 4.0f && m_MioDummyWatchStage < 2)
                {
                        m_MioDummyWatchStage = 2;
                        CNetMsg_Cl_SetTeam Msg;
                        Msg.m_Team = TEAM_GAME;
                        CMsgPacker Packer(&Msg);
                        Msg.Pack(&Packer);
                        Client()->SendMsg(IClient::CONN_DUMMY, &Packer, MSGFLAG_VITAL | MSGFLAG_FLUSH);
                        Console()->Print(IConsole::OUTPUT_LEVEL_STANDARD, "mio/dummy",
                                "dummy is spectating - sending join game");
                }
                return;
        }
        if(!m_Snap.m_aCharacters[DummyId].m_Active)
        {
                // The dummy is in the game team but no tee appeared -
                // nudge the respawn cycle once (same as mio_dummy_respawn).
                if(Alive > 6.0f && m_MioDummyWatchStage < 3)
                {
                        m_MioDummyWatchStage = 3;
                        CMsgPacker Kill(NETMSGTYPE_CL_KILL, false);
                        Client()->SendMsg(IClient::CONN_DUMMY, &Kill, MSGFLAG_VITAL);
                        Console()->Print(IConsole::OUTPUT_LEVEL_STANDARD, "mio/dummy",
                                "dummy did not spawn - nudging the respawn");
                }
                return;
        }
        m_MioDummyWatchStage = 4; // the dummy tee is alive in the world
}

int CGameClient::LastRaceTick() const
{
        return m_LastRaceTick;
}

int CGameClient::CurrentRaceTime() const
{
        if(m_LastRaceTick < 0)
        {
                return 0;
        }
        return (Client()->GameTick(g_Config.m_ClDummy) - m_LastRaceTick) / Client()->GameTickSpeed();
}

bool CGameClient::Predict() const
{
        if(!g_Config.m_ClPredict)
                return false;

        if(m_Snap.m_pGameInfoObj)
        {
                if(m_Snap.m_pGameInfoObj->m_GameStateFlags & (GAMESTATEFLAG_GAMEOVER | GAMESTATEFLAG_PAUSED))
                {
                        return false;
                }
        }

        if(Client()->State() == IClient::STATE_DEMOPLAYBACK)
                return false;

        return !m_Snap.m_SpecInfo.m_Active && m_Snap.m_pLocalCharacter;
}

ColorRGBA CGameClient::GetDDTeamColor(int DDTeam, float Lightness) const
{
        // TClient
        if(g_Config.m_TcOldTeamColors)
                return color_cast<ColorRGBA>(ColorHSLA(DDTeam / 64.0f, 1.0f, Lightness));

        // Use golden angle to generate unique colors with distinct adjacent colors.
        // The first DDTeam (team 1) gets angle 0°, i.e. red hue.
        const float Hue = std::fmod((DDTeam - 1) * (137.50776f / 360.0f), 1.0f);
        return color_cast<ColorRGBA>(ColorHSLA(Hue, 1.0f, Lightness));
}

void CGameClient::FormatClientId(int ClientId, char (&aClientId)[16], EClientIdFormat Format) const
{
        if(Format == EClientIdFormat::NO_INDENT)
        {
                str_format(aClientId, sizeof(aClientId), "%d", ClientId);
        }
        else
        {
                const int HighestClientId = Format == EClientIdFormat::INDENT_AUTO ? m_Snap.m_HighestClientId : 64;
                const char *pFigureSpace = " ";
                char aNumber[8];
                str_format(aNumber, sizeof(aNumber), "%d", ClientId);
                aClientId[0] = '\0';
                if(ClientId < 100 && HighestClientId >= 100)
                {
                        str_append(aClientId, pFigureSpace);
                }
                if(ClientId < 10 && HighestClientId >= 10)
                {
                        str_append(aClientId, pFigureSpace);
                }
                str_append(aClientId, aNumber);
        }
        str_append(aClientId, ": ");
}

void CGameClient::OnRelease()
{
        // release all systems
        for(auto &pComponent : m_vpAll)
                pComponent->OnRelease();
}

void CGameClient::OnMessage(int MsgId, CUnpacker *pUnpacker, int Conn, bool Dummy)
{
        // special messages
        static_assert((int)NETMSGTYPE_SV_TUNEPARAMS == (int)protocol7::NETMSGTYPE_SV_TUNEPARAMS, "0.6 and 0.7 tune message id do not match");
        if(MsgId == NETMSGTYPE_SV_TUNEPARAMS)
        {
                // unpack the new tuning
                CTuningParams NewTuning;

                // No jetpack on DDNet incompatible servers,
                // jetpack strength will be received by tune params
                NewTuning.m_JetpackStrength = 0;

                int *pParams = NewTuning.NetworkArray();
                for(int i = 0; i < CTuningParams::Num(); i++)
                {
                        static_assert(offsetof(CTuningParams, m_LaserDamage) / sizeof(CTuneParam) == 30);
                        if(i == 30 && Client()->IsSixup()) // laser_damage was removed in 0.7
                        {
                                continue;
                        }

                        const int Value = pUnpacker->GetInt();

                        // check for unpacking errors
                        if(pUnpacker->Error())
                                break;

                        pParams[i] = Value;
                }

                m_ServerMode = SERVERMODE_PURE;

                m_aReceivedTuning[Conn] = true;
                // apply new tuning
                m_aTuning[Conn] = NewTuning;
                return;
        }

        void *pRawMsg = TranslateGameMsg(&MsgId, pUnpacker, Conn);

        if(!pRawMsg)
        {
                // the 0.7 version of this error message is printed on translation
                // in sixup/translate_game.cpp
                if(!Client()->IsSixup())
                {
                        char aBuf[256];
                        str_format(aBuf, sizeof(aBuf), "dropped weird message '%s' (%d), failed on '%s'", m_NetObjHandler.GetMsgName(MsgId), MsgId, m_NetObjHandler.FailedMsgOn());
                        Console()->Print(IConsole::OUTPUT_LEVEL_ADDINFO, "client", aBuf);
                }
                return;
        }

        if(MsgId == NETMSGTYPE_SV_CHANGEINFOCOOLDOWN)
        {
                CNetMsg_Sv_ChangeInfoCooldown *pMsg = (CNetMsg_Sv_ChangeInfoCooldown *)pRawMsg;
                m_aNextChangeInfo[Conn] = pMsg->m_WaitUntil;
                return;
        }

        if(Dummy)
        {
                if(MsgId == NETMSGTYPE_SV_CHAT && m_aLocalIds[0] >= 0 && m_aLocalIds[1] >= 0)
                {
                        CNetMsg_Sv_Chat *pMsg = (CNetMsg_Sv_Chat *)pRawMsg;

                        if((pMsg->m_Team == 1 && (m_aClients[m_aLocalIds[0]].m_Team != m_aClients[m_aLocalIds[1]].m_Team || m_Teams.Team(m_aLocalIds[0]) != m_Teams.Team(m_aLocalIds[1]))) || pMsg->m_Team > 1)
                        {
                                m_Chat.OnMessage(MsgId, pRawMsg);
                        }
                }
                return; // no need of all that stuff for the dummy
        }

        // TODO: this should be done smarter
        for(auto &pComponent : m_vpAll)
                pComponent->OnMessage(MsgId, pRawMsg);

        if(MsgId == NETMSGTYPE_SV_READYTOENTER)
        {
                Client()->EnterGame(Conn);
        }
        else if(MsgId == NETMSGTYPE_SV_EMOTICON)
        {
                CNetMsg_Sv_Emoticon *pMsg = (CNetMsg_Sv_Emoticon *)pRawMsg;

                // apply
                m_aClients[pMsg->m_ClientId].m_Emoticon = pMsg->m_Emoticon;
                m_aClients[pMsg->m_ClientId].m_EmoticonStartTick = Client()->GameTick(Conn);
                m_aClients[pMsg->m_ClientId].m_EmoticonStartFraction = Client()->IntraGameTickSincePrev(Conn);
        }
        else if(MsgId == NETMSGTYPE_SV_SOUNDGLOBAL)
        {
                if(m_MioRender.PracticeActive()) return;
                if(m_SuppressEvents)
                        return;

                // don't enqueue pseudo-global sounds from demos (created by PlayAndRecord)
                CNetMsg_Sv_SoundGlobal *pMsg = (CNetMsg_Sv_SoundGlobal *)pRawMsg;
                if(pMsg->m_SoundId == SOUND_CTF_DROP || pMsg->m_SoundId == SOUND_CTF_RETURN ||
                        pMsg->m_SoundId == SOUND_CTF_CAPTURE || pMsg->m_SoundId == SOUND_CTF_GRAB_EN ||
                        pMsg->m_SoundId == SOUND_CTF_GRAB_PL)
                {
                        if(g_Config.m_SndGame)
                                m_Sounds.Enqueue(CSounds::CHN_GLOBAL, pMsg->m_SoundId);
                }
                else
                {
                        if(g_Config.m_SndGame)
                                m_Sounds.Play(CSounds::CHN_GLOBAL, pMsg->m_SoundId, 1.0f);
                }
        }
        else if(MsgId == NETMSGTYPE_SV_TEAMSSTATE || MsgId == NETMSGTYPE_SV_TEAMSSTATELEGACY)
        {
                unsigned int i;

                for(i = 0; i < MAX_CLIENTS; i++)
                {
                        const int Team = pUnpacker->GetInt();
                        if(!pUnpacker->Error() && Team >= TEAM_FLOCK && Team <= TEAM_SUPER)
                                m_Teams.Team(i, Team);
                        else
                        {
                                m_Teams.Team(i, 0);
                                break;
                        }
                }

                if(i <= 16)
                        m_Teams.m_IsDDRace16 = true;

                m_Ghost.m_AllowRestart = true;
                m_RaceDemo.m_AllowRestart = true;
        }
        else if(MsgId == NETMSGTYPE_SV_KILLMSG)
        {
                CNetMsg_Sv_KillMsg *pMsg = (CNetMsg_Sv_KillMsg *)pRawMsg;
                // Use the confirmed death message: a fast reset may respawn within
                // one snapshot and never produce a rendered frame without a tee.
                if(Client()->State() == IClient::STATE_ONLINE && !m_MioRender.PracticeActive() &&
                        pMsg->m_Victim == m_aLocalIds[g_Config.m_ClDummy] &&
                        g_Config.m_ClMioDeathText && g_Config.m_ClMioDeathMessage[0])
                        m_Chat.SendChatQueued(g_Config.m_ClMioDeathMessage, 0);
                // reset character prediction
                if(!(m_GameWorld.m_WorldConfig.m_IsFNG && pMsg->m_Weapon == WEAPON_LASER))
                {
                        m_CharOrder.GiveWeak(pMsg->m_Victim);
                        if(CCharacter *pChar = m_GameWorld.GetCharacterById(pMsg->m_Victim))
                                pChar->ResetPrediction();
                        m_GameWorld.ReleaseHooked(pMsg->m_Victim);
                }

                // if we are spectating a static id set (team 0) and somebody killed, and its not a guy in solo, we remove them from the list
                // never remove players from the list if it is a pvp server
                if(IsMultiViewIdSet() && m_MultiViewTeam == 0 && m_aMultiViewId[pMsg->m_Victim] && !m_aClients[pMsg->m_Victim].m_Spec && !m_MultiView.m_Solo && !m_GameInfo.m_Pvp)
                {
                        m_aMultiViewId[pMsg->m_Victim] = false;

                        // if everyone of a team killed, we have no ids to spectate anymore, so we disable multi view
                        if(!IsMultiViewIdSet())
                                ResetMultiView();
                        else
                        {
                                // the "main" tee killed, search a new one
                                if(m_Snap.m_SpecInfo.m_SpectatorId == pMsg->m_Victim)
                                {
                                        int NewClientId = FindFirstMultiViewId();
                                        if(NewClientId < MAX_CLIENTS && NewClientId >= 0)
                                        {
                                                CleanMultiViewId(NewClientId);
                                                m_aMultiViewId[NewClientId] = true;
                                                m_Spectator.Spectate(NewClientId);
                                        }
                                }
                        }
                }
        }
        else if(MsgId == NETMSGTYPE_SV_KILLMSGTEAM)
        {
                CNetMsg_Sv_KillMsgTeam *pMsg = (CNetMsg_Sv_KillMsgTeam *)pRawMsg;

                // reset prediction
                std::vector<std::pair<int, int>> vStrongWeakSorted;
                for(int i = 0; i < MAX_CLIENTS; i++)
                {
                        if(m_Teams.Team(i) == pMsg->m_Team)
                        {
                                if(CCharacter *pChar = m_GameWorld.GetCharacterById(i))
                                {
                                        pChar->ResetPrediction();
                                        vStrongWeakSorted.emplace_back(i, pMsg->m_First == i ? MAX_CLIENTS : (pChar ? pChar->GetStrongWeakId() : 0));
                                }
                                m_GameWorld.ReleaseHooked(i);
                        }
                }
                std::stable_sort(vStrongWeakSorted.begin(), vStrongWeakSorted.end(), [](auto &Left, auto &Right) { return Left.second > Right.second; });
                for(auto Id : vStrongWeakSorted)
                {
                        m_CharOrder.GiveWeak(Id.first);
                }
        }
        else if(MsgId == NETMSGTYPE_SV_MAPSOUNDGLOBAL)
        {
                if(m_MioRender.PracticeActive()) return;
                if(m_SuppressEvents)
                        return;

                if(!g_Config.m_SndGame)
                        return;

                CNetMsg_Sv_MapSoundGlobal *pMsg = (CNetMsg_Sv_MapSoundGlobal *)pRawMsg;
                m_MapSounds.Play(CSounds::CHN_GLOBAL, pMsg->m_SoundId);
        }
        else if(MsgId == NETMSGTYPE_SV_PREINPUT)
        {
                CNetMsg_Sv_PreInput *pMsg = (CNetMsg_Sv_PreInput *)pRawMsg;
                m_aClients[pMsg->m_Owner].m_aPreInputs[pMsg->m_IntendedTick % 200] = *pMsg;
        }
        else if(MsgId == NETMSGTYPE_SV_SAVECODE)
        {
                const CNetMsg_Sv_SaveCode *pMsg = (CNetMsg_Sv_SaveCode *)pRawMsg;
                OnSaveCodeNetMessage(pMsg);
        }
        else if(MsgId == NETMSGTYPE_SV_RECORD || MsgId == NETMSGTYPE_SV_RECORDLEGACY)
        {
                CNetMsg_Sv_Record *pMsg = static_cast<CNetMsg_Sv_Record *>(pRawMsg);
                if(pMsg->m_ServerTimeBest > 0)
                {
                        m_MapBestTimeSeconds = pMsg->m_ServerTimeBest / 100;
                        m_MapBestTimeMillis = (pMsg->m_ServerTimeBest % 100) * 10;
                }
                else if(m_MapBestTimeSeconds == FinishTime::UNSET)
                {
                        // some PvP mods based on DDNet accidentally send a best time of 0, despite having no finished races
                }
        }
        else if(MsgId == NETMSGTYPE_SV_MAPINFO)
        {
                CNetMsg_Sv_MapInfo *pMsg = static_cast<CNetMsg_Sv_MapInfo *>(pRawMsg);
                str_copy(m_aMapDescription, pMsg->m_pDescription);
        }
}

void CGameClient::OnStateChange(int NewState, int OldState)
{
        // reset everything when not already connected (to keep gathered stuff)
        if(NewState < IClient::STATE_ONLINE)
                OnReset();

        if(OldState >= IClient::STATE_ONLINE && NewState < IClient::STATE_ONLINE)
        {
                AutoUnfreezeDebugStop();
                if(m_FentBotRecordActive)
                        ConZzFentBotRecordStop(nullptr, this);
                if(m_FentBotClipActive)
                        ConZzFentBotClipStop(nullptr, this);
                if(m_FentBotSavePlrActive)
                        ConZzFentBotSavePlrStop(nullptr, this);
        }

        // then change the state
        for(auto &pComponent : m_vpAll)
                pComponent->OnStateChange(NewState, OldState);
}

void CGameClient::OnShutdown()
{
        AutoUnfreezeDebugStop();
        for(auto &pComponent : m_vpAll)
                pComponent->OnShutdown();
        if(m_FentBotPySock)
        {
                net_tcp_close(m_FentBotPySock);
                m_FentBotPySock = nullptr;
        }
        if(m_CompanionPySock)
        {
                net_tcp_close(m_CompanionPySock);
                m_CompanionPySock = nullptr;
        }
        m_FentBotPyConnected = false;
        m_CompanionPyConnected = false;
        if(m_FentBotClipActive && m_FentBotClipHandle)
        {
                io_close(m_FentBotClipHandle);
                m_FentBotClipHandle = 0;
                m_FentBotClipActive = false;
        }
        if(m_FentBotSavePlrActive && m_FentBotSavePlrHandle)
        {
                io_close(m_FentBotSavePlrHandle);
                m_FentBotSavePlrHandle = 0;
                m_FentBotSavePlrActive = false;
        }
        if(m_FentBotRecordActive && m_FentBotRecordHandle)
        {
                io_close(m_FentBotRecordHandle);
                m_FentBotRecordHandle = 0;
                m_FentBotRecordActive = false;
        }
        m_LocalServer.KillServer();
}

void CGameClient::OnEnterGame()
{
        if(g_Config.m_ClZzFentBotAutoRecord && !m_FentBotRecordActive)
                ConZzFentBotRecordStart(nullptr, this);
}

void CGameClient::OnGameOver()
{
        if(Client()->State() != IClient::STATE_DEMOPLAYBACK && g_Config.m_ClEditor == 0)
                Client()->AutoScreenshot_Start();
}

void CGameClient::OnStartGame()
{
        if(Client()->State() != IClient::STATE_DEMOPLAYBACK && !g_Config.m_ClAutoDemoOnConnect)
                Client()->DemoRecorder_HandleAutoStart();
        m_Statboard.OnReset();
}

void CGameClient::OnStartRound()
{
        // In GamePaused or GameOver state RoundStartTick is updated on each tick
        // hence no need to reset stats until player leaves GameOver
        // and it would be a mistake to reset stats after or during the pause
        m_Statboard.OnReset();

        // Restart automatic race demo recording
        m_RaceDemo.OnReset();
}

void CGameClient::OnFlagGrab(int TeamId)
{
        if(TeamId == TEAM_RED)
                m_aStats[m_Snap.m_pGameDataObj->m_FlagCarrierRed].m_FlagGrabs++;
        else
                m_aStats[m_Snap.m_pGameDataObj->m_FlagCarrierBlue].m_FlagGrabs++;
}

void CGameClient::OnWindowResize()
{
        for(auto &pComponent : m_vpAll)
                pComponent->OnWindowResize();

        Ui()->OnWindowResize();
}

void CGameClient::OnLanguageChange()
{
        // The actual language change is delayed because it
        // might require clearing the text render font atlas,
        // which would invalidate text that is currently drawn.
        m_LanguageChanged = true;
}

void CGameClient::HandleLanguageChanged()
{
        if(!m_LanguageChanged)
                return;
        m_LanguageChanged = false;

        g_Localization.Load(g_Config.m_ClLanguagefile, Storage(), Console());

        // TClient
        char aBuf[512];
        str_format(aBuf, sizeof(aBuf), "tclient/%s", g_Config.m_ClLanguagefile);
        g_Localization.Load(aBuf, Storage(), Console(), false);

        TextRender()->SetFontLanguageVariant(g_Config.m_ClLanguagefile);

        // Clear all text containers
        Client()->OnWindowResize();
}

void CGameClient::RenderShutdownMessage()
{
        const char *pMessage = nullptr;
        if(Client()->State() == IClient::STATE_QUITTING)
                pMessage = Localize("Quitting. Please wait…");
        else if(Client()->State() == IClient::STATE_RESTARTING)
                pMessage = Localize("Restarting. Please wait…");
        else
                dbg_assert_failed("Invalid client state for quitting message");

        // This function only gets called after the render loop has already terminated, so we have to call Swap manually.
        Graphics()->Clear(0.0f, 0.0f, 0.0f);
        Ui()->MapScreen();
        TextRender()->TextColor(TextRender()->DefaultTextColor());
        Ui()->DoLabel(Ui()->Screen(), pMessage, 16.0f, TEXTALIGN_MC);
        Graphics()->Swap();
        Graphics()->Clear(0.0f, 0.0f, 0.0f);
}

void CGameClient::ProcessDemoSnapshot(CSnapshot *pSnap)
{
        for(int Index = 0; Index < pSnap->NumItems(); Index++)
        {
                const CSnapshotItem *pItem = pSnap->GetItem(Index);
                int ItemType = pSnap->GetItemType(Index);

                if(ItemType == NETOBJTYPE_PROJECTILE)
                {
                        // for antiping: if the projectile netobjects from the server contains extra data, this is removed and the original content restored before recording demo
                        CNetObj_Projectile *pProj = (CNetObj_Projectile *)((void *)pItem->Data());
                        DemoObjectRemoveExtraProjectileInfo(pProj);
                }
                else if(ItemType == NETOBJTYPE_DDNETSPECTATORINFO)
                {
                        // always record local camera info as follow mode
                        CNetObj_DDNetSpectatorInfo *pDDNetSpectatorInfo = (CNetObj_DDNetSpectatorInfo *)((void *)pItem->Data());
                        pDDNetSpectatorInfo->m_HasCameraInfo = true;
                        pDDNetSpectatorInfo->m_Zoom = (m_Camera.m_Zooming ? m_Camera.m_ZoomSmoothingTarget : m_Camera.m_Zoom) * 1000.0f;
                        pDDNetSpectatorInfo->m_Deadzone = m_Camera.Deadzone();
                        pDDNetSpectatorInfo->m_FollowFactor = m_Camera.FollowFactor();
                }
        }
}

void CGameClient::OnRconType(bool UsernameReq)
{
        m_GameConsole.RequireUsername(UsernameReq);
}

void CGameClient::OnRconLine(const char *pLine)
{
        m_GameConsole.PrintLine(CGameConsole::CONSOLETYPE_REMOTE, pLine);
}

void CGameClient::ProcessEvents()
{
        if(m_MioRender.PracticeActive()) return;
        if(m_SuppressEvents)
                return;

        int SnapType = IClient::SNAP_CURRENT;
        int Num = Client()->SnapNumItems(SnapType);
        for(int Index = 0; Index < Num; Index++)
        {
                const IClient::CSnapItem Item = Client()->SnapGetItem(SnapType, Index);

                // TODO: We don't have enough info about us, others, to know a correct alpha or volume value.
                const float Alpha = 1.0f;
                const float Volume = 1.0f;

                if(Item.m_Type == NETEVENTTYPE_DAMAGEIND)
                {
                        const CNetEvent_DamageInd *pEvent = (const CNetEvent_DamageInd *)Item.m_pData;

                        vec2 DamageIndPos = vec2(pEvent->m_X, pEvent->m_Y);
                        if(!m_PredictedWorld.CheckPredictedEventHandled(CGameWorld::CPredictedEvent(Item.m_Type, DamageIndPos, -1, Client()->GameTick(g_Config.m_ClDummy), pEvent->m_Angle)))
                        {
                                m_Effects.DamageIndicator(vec2(pEvent->m_X, pEvent->m_Y), direction(pEvent->m_Angle / 256.0f), Alpha);
                        }
                }
                else if(Item.m_Type == NETEVENTTYPE_EXPLOSION)
                {
                        const CNetEvent_Explosion *pEvent = (const CNetEvent_Explosion *)Item.m_pData;

                        vec2 ExplosionPos = vec2(pEvent->m_X, pEvent->m_Y);
                        if(!m_PredictedWorld.CheckPredictedEventHandled(CGameWorld::CPredictedEvent(Item.m_Type, ExplosionPos, -1, Client()->GameTick(g_Config.m_ClDummy))))
                        {
                                m_Effects.Explosion(ExplosionPos, Alpha);
                        }
                }
                else if(Item.m_Type == NETEVENTTYPE_HAMMERHIT)
                {
                        const CNetEvent_HammerHit *pEvent = (const CNetEvent_HammerHit *)Item.m_pData;

                        vec2 HammerHitPos = vec2(pEvent->m_X, pEvent->m_Y);
                        if(!m_PredictedWorld.CheckPredictedEventHandled(CGameWorld::CPredictedEvent(Item.m_Type, HammerHitPos, -1, Client()->GameTick(g_Config.m_ClDummy))))
                        {
                                m_Effects.HammerHit(HammerHitPos, Alpha, Volume);
                        }
                }
                else if(Item.m_Type == NETEVENTTYPE_BIRTHDAY)
                {
                        const CNetEvent_Birthday *pEvent = (const CNetEvent_Birthday *)Item.m_pData;
                        m_Effects.Confetti(vec2(pEvent->m_X, pEvent->m_Y), Alpha);
                }
                else if(Item.m_Type == NETEVENTTYPE_FINISH)
                {
                        const CNetEvent_Finish *pEvent = (const CNetEvent_Finish *)Item.m_pData;
                        m_Effects.Confetti(vec2(pEvent->m_X, pEvent->m_Y), Alpha);
                }
                else if(Item.m_Type == NETEVENTTYPE_SPAWN)
                {
                        const CNetEvent_Spawn *pEvent = (const CNetEvent_Spawn *)Item.m_pData;
                        m_Effects.PlayerSpawn(vec2(pEvent->m_X, pEvent->m_Y), Alpha, Volume);
                }
                else if(Item.m_Type == NETEVENTTYPE_DEATH)
                {
                        const CNetEvent_Death *pEvent = (const CNetEvent_Death *)Item.m_pData;
                        m_Effects.PlayerDeath(vec2(pEvent->m_X, pEvent->m_Y), pEvent->m_ClientId, Alpha);
                }
                else if(Item.m_Type == NETEVENTTYPE_SOUNDWORLD)
                {
                        const CNetEvent_SoundWorld *pEvent = (const CNetEvent_SoundWorld *)Item.m_pData;
                        if(!Config()->m_SndGame)
                                continue;

                        if(m_GameInfo.m_RaceSounds && ((pEvent->m_SoundId == SOUND_GUN_FIRE && !g_Config.m_SndGun) || (pEvent->m_SoundId == SOUND_PLAYER_PAIN_LONG && !g_Config.m_SndLongPain)))
                                continue;

                        vec2 SoundPos = vec2(pEvent->m_X, pEvent->m_Y);
                        if(!m_PredictedWorld.CheckPredictedEventHandled(CGameWorld::CPredictedEvent(Item.m_Type, SoundPos, -1, Client()->GameTick(g_Config.m_ClDummy), pEvent->m_SoundId)))
                        {
                                m_Sounds.PlayAt(CSounds::CHN_WORLD, pEvent->m_SoundId, 1.0f, SoundPos);
                        }
                }
                else if(Item.m_Type == NETEVENTTYPE_MAPSOUNDWORLD)
                {
                        CNetEvent_MapSoundWorld *pEvent = (CNetEvent_MapSoundWorld *)Item.m_pData;
                        if(!Config()->m_SndGame)
                                continue;

                        m_MapSounds.PlayAt(CSounds::CHN_WORLD, pEvent->m_SoundId, vec2(pEvent->m_X, pEvent->m_Y));
                }
        }
}

static CGameInfo GetGameInfo(const CNetObj_GameInfoEx *pInfoEx, int InfoExSize, const CServerInfo *pFallbackServerInfo)
{
        int Version = -1;
        if(InfoExSize >= 12)
        {
                Version = pInfoEx->m_Version;
        }
        else if(InfoExSize >= 8)
        {
                Version = minimum(pInfoEx->m_Version, 4);
        }
        else if(InfoExSize >= 4)
        {
                Version = 0;
        }
        int Flags = 0;
        if(Version >= 0)
        {
                Flags = pInfoEx->m_Flags;
        }
        int Flags2 = 0;
        if(Version >= 5)
        {
                Flags2 = pInfoEx->m_Flags2;
        }
        bool Race;
        bool FastCap;
        bool FNG;
        bool DDRace;
        bool DDNet;
        bool BlockWorlds;
        bool City;
        bool Vanilla;
        bool Plus;
        bool FDDrace;
        if(Version < 1)
        {
                // The game type is intentionally only available inside this
                // `if`. Game type sniffing should be avoided and ideally not
                // extended. Mods should set the relevant game flags instead.
                const char *pGameType = pFallbackServerInfo->m_aGameType;
                Race = str_find_nocase(pGameType, "race") || str_find_nocase(pGameType, "fastcap");
                FastCap = str_find_nocase(pGameType, "fastcap");
                FNG = str_find_nocase(pGameType, "fng");
                DDRace = str_find_nocase(pGameType, "ddrace") || str_find_nocase(pGameType, "mkrace");
                DDNet = str_find_nocase(pGameType, "ddracenet") || str_find_nocase(pGameType, "ddnet");
                BlockWorlds = str_startswith(pGameType, "bw  ") || str_comp_nocase(pGameType, "bw") == 0;
                City = str_find_nocase(pGameType, "city");
                Vanilla = str_comp(pGameType, "DM") == 0 || str_comp(pGameType, "TDM") == 0 || str_comp(pGameType, "CTF") == 0;
                Plus = str_find(pGameType, "+");
                FDDrace = false;
        }
        else
        {
                Race = Flags & GAMEINFOFLAG_GAMETYPE_RACE;
                FastCap = Flags & GAMEINFOFLAG_GAMETYPE_FASTCAP;
                FNG = Flags & GAMEINFOFLAG_GAMETYPE_FNG;
                DDRace = Flags & GAMEINFOFLAG_GAMETYPE_DDRACE;
                DDNet = Flags & GAMEINFOFLAG_GAMETYPE_DDNET;
                BlockWorlds = Flags & GAMEINFOFLAG_GAMETYPE_BLOCK_WORLDS;
                Vanilla = Flags & GAMEINFOFLAG_GAMETYPE_VANILLA;
                Plus = Flags & GAMEINFOFLAG_GAMETYPE_PLUS;
                City = Version >= 5 && Flags2 & GAMEINFOFLAG2_GAMETYPE_CITY;
                FDDrace = Version >= 6 && Flags2 & GAMEINFOFLAG2_GAMETYPE_FDDRACE;

                // Ensure invariants upheld by the server info parsing business.
                DDRace = DDRace || DDNet || FDDrace;
                Race = Race || FastCap || DDRace;
        }

        CGameInfo Info;
        Info.m_FlagStartsRace = FastCap;
        Info.m_TimeScore = Race;
        Info.m_UnlimitedAmmo = Race;
        Info.m_DDRaceRecordMessage = DDRace && !DDNet;
        Info.m_RaceRecordMessage = DDNet || (Race && !DDRace);
        Info.m_RaceSounds = DDRace || FNG || BlockWorlds;
        Info.m_AllowEyeWheel = DDRace || BlockWorlds || City || Plus;
        Info.m_AllowHookColl = DDRace;
        Info.m_AllowZoom = Race || BlockWorlds || City;
        Info.m_BugDDRaceGhost = DDRace;
        Info.m_BugDDRaceInput = DDRace;
        Info.m_BugFNGLaserRange = FNG;
        Info.m_BugVanillaBounce = Vanilla;
        Info.m_PredictFNG = FNG;
        Info.m_PredictDDRace = DDRace;
        Info.m_PredictDDRaceTiles = DDRace && !BlockWorlds;
        Info.m_PredictVanilla = Vanilla || FastCap;
        Info.m_EntitiesDDNet = DDNet;
        Info.m_EntitiesDDRace = DDRace;
        Info.m_EntitiesRace = Race;
        Info.m_EntitiesFNG = FNG;
        Info.m_EntitiesVanilla = Vanilla;
        Info.m_EntitiesBW = BlockWorlds;
        Info.m_Race = Race;
        Info.m_Pvp = !Race;
        Info.m_DontMaskEntities = !DDNet;
        Info.m_AllowXSkins = false;
        Info.m_EntitiesFDDrace = FDDrace;
        Info.m_HudHealthArmor = true;
        Info.m_HudAmmo = true;
        Info.m_HudDDRace = false;
        Info.m_NoWeakHookAndBounce = false;
        Info.m_NoSkinChangeForFrozen = false;
        Info.m_DDRaceTeam = false;
        Info.m_PredictEvents = Vanilla;

        if(Version >= 0)
        {
                Info.m_TimeScore = Flags & GAMEINFOFLAG_TIMESCORE;
        }
        if(Version >= 2)
        {
                Info.m_FlagStartsRace = Flags & GAMEINFOFLAG_FLAG_STARTS_RACE;
                Info.m_UnlimitedAmmo = Flags & GAMEINFOFLAG_UNLIMITED_AMMO;
                Info.m_DDRaceRecordMessage = Flags & GAMEINFOFLAG_DDRACE_RECORD_MESSAGE;
                Info.m_RaceRecordMessage = Flags & GAMEINFOFLAG_RACE_RECORD_MESSAGE;
                Info.m_AllowEyeWheel = Flags & GAMEINFOFLAG_ALLOW_EYE_WHEEL;
                Info.m_AllowHookColl = Flags & GAMEINFOFLAG_ALLOW_HOOK_COLL;
                Info.m_AllowZoom = Flags & GAMEINFOFLAG_ALLOW_ZOOM;
                Info.m_BugDDRaceGhost = Flags & GAMEINFOFLAG_BUG_DDRACE_GHOST;
                Info.m_BugDDRaceInput = Flags & GAMEINFOFLAG_BUG_DDRACE_INPUT;
                Info.m_BugFNGLaserRange = Flags & GAMEINFOFLAG_BUG_FNG_LASER_RANGE;
                Info.m_BugVanillaBounce = Flags & GAMEINFOFLAG_BUG_VANILLA_BOUNCE;
                Info.m_PredictFNG = Flags & GAMEINFOFLAG_PREDICT_FNG;
                Info.m_PredictDDRace = Flags & GAMEINFOFLAG_PREDICT_DDRACE;
                Info.m_PredictDDRaceTiles = Flags & GAMEINFOFLAG_PREDICT_DDRACE_TILES;
                Info.m_PredictVanilla = Flags & GAMEINFOFLAG_PREDICT_VANILLA;
                Info.m_EntitiesDDNet = Flags & GAMEINFOFLAG_ENTITIES_DDNET;
                Info.m_EntitiesDDRace = Flags & GAMEINFOFLAG_ENTITIES_DDRACE;
                Info.m_EntitiesRace = Flags & GAMEINFOFLAG_ENTITIES_RACE;
                Info.m_EntitiesFNG = Flags & GAMEINFOFLAG_ENTITIES_FNG;
                Info.m_EntitiesVanilla = Flags & GAMEINFOFLAG_ENTITIES_VANILLA;
        }
        if(Version >= 3)
        {
                Info.m_Race = Flags & GAMEINFOFLAG_RACE;
                Info.m_DontMaskEntities = Flags & GAMEINFOFLAG_DONT_MASK_ENTITIES;
        }
        if(Version >= 4)
        {
                Info.m_EntitiesBW = Flags & GAMEINFOFLAG_ENTITIES_BW;
        }
        if(Version >= 5)
        {
                Info.m_AllowXSkins = Flags2 & GAMEINFOFLAG2_ALLOW_X_SKINS;
        }
        if(Version >= 6)
        {
                Info.m_EntitiesFDDrace = Flags2 & GAMEINFOFLAG2_ENTITIES_FDDRACE;
        }
        if(Version >= 7)
        {
                Info.m_HudHealthArmor = Flags2 & GAMEINFOFLAG2_HUD_HEALTH_ARMOR;
                Info.m_HudAmmo = Flags2 & GAMEINFOFLAG2_HUD_AMMO;
                Info.m_HudDDRace = Flags2 & GAMEINFOFLAG2_HUD_DDRACE;
        }
        if(Version >= 8)
        {
                Info.m_NoWeakHookAndBounce = Flags2 & GAMEINFOFLAG2_NO_WEAK_HOOK;
        }
        if(Version >= 9)
        {
                Info.m_NoSkinChangeForFrozen = Flags2 & GAMEINFOFLAG2_NO_SKIN_CHANGE_FOR_FROZEN;
        }
        if(Version >= 10)
        {
                Info.m_DDRaceTeam = Flags2 & GAMEINFOFLAG2_DDRACE_TEAM;
        }
        if(Version >= 11)
        {
                Info.m_PredictEvents = Flags2 & GAMEINFOFLAG2_PREDICT_EVENTS;
        }

        // TClient
        str_copy(Info.m_aGameType, pFallbackServerInfo->m_aGameType);

        return Info;
}

void CGameClient::InvalidateSnapshot()
{
        // clear all pointers
        mem_zero(&m_Snap, sizeof(m_Snap));
        m_Snap.m_SpecInfo.m_Zoom = 1.0f;
        m_Snap.m_LocalClientId = -1;
        SnapCollectEntities();
}

void CGameClient::OnNewSnapshot()
{
        auto &&Evolve = [this](CNetObj_Character *pCharacter, int Tick) {
                CWorldCore TempWorld;
                CCharacterCore TempCore = CCharacterCore();
                CTeamsCore TempTeams = CTeamsCore();
                TempCore.Init(&TempWorld, Collision(), &TempTeams);
                TempCore.Read(pCharacter);
                TempCore.m_ActiveWeapon = pCharacter->m_Weapon;

                while(pCharacter->m_Tick < Tick)
                {
                        pCharacter->m_Tick++;
                        TempCore.Tick(false);
                        TempCore.Move();
                        TempCore.Quantize();
                }

                TempCore.Write(pCharacter);
        };

        InvalidateSnapshot();

        m_NewTick = true;

        ProcessEvents();

        if(g_Config.m_DbgStress)
        {
                if((Client()->GameTick(g_Config.m_ClDummy) % 100) == 0)
                {
                        char aMessage[64];
                        int MsgLen = rand() % (sizeof(aMessage) - 1);
                        for(int i = 0; i < MsgLen; i++)
                                aMessage[i] = (char)('a' + (rand() % ('z' - 'a')));
                        aMessage[MsgLen] = 0;

                        m_Chat.SendChat(rand() & 1, aMessage);
                }
        }

        CServerInfo ServerInfo;
        Client()->GetServerInfo(&ServerInfo);

        bool FoundGameInfoEx = false;
        bool GotSwitchStateTeam = false;
        bool HasUnsetDDNetFinishTimes = false;
        bool HasTrueMillisecondFinishTimes = false;
        m_aSwitchStateTeam[g_Config.m_ClDummy] = -1;

        for(auto &Client : m_aClients)
        {
                Client.m_SpecCharPresent = false;
        }

        // go through all the items in the snapshot and gather the info we want
        {
                m_Snap.m_aTeamSize[TEAM_RED] = m_Snap.m_aTeamSize[TEAM_BLUE] = 0;

                int Num = Client()->SnapNumItems(IClient::SNAP_CURRENT);
                for(int i = 0; i < Num; i++)
                {
                        const IClient::CSnapItem Item = Client()->SnapGetItem(IClient::SNAP_CURRENT, i);

                        if(Item.m_Type == NETOBJTYPE_CLIENTINFO)
                        {
                                const CNetObj_ClientInfo *pInfo = (const CNetObj_ClientInfo *)Item.m_pData;
                                int ClientId = Item.m_Id;
                                if(ClientId < MAX_CLIENTS)
                                {
                                        CClientData *pClient = &m_aClients[ClientId];

                                        if(!IntsToStr(pInfo->m_aName, std::size(pInfo->m_aName), pClient->m_aName, std::size(pClient->m_aName)))
                                        {
                                                str_copy(pClient->m_aName, "nameless tee");
                                        }
                                        IntsToStr(pInfo->m_aClan, std::size(pInfo->m_aClan), pClient->m_aClan, std::size(pClient->m_aClan));
                                        pClient->m_Country = pInfo->m_Country;

                                        IntsToStr(pInfo->m_aSkin, std::size(pInfo->m_aSkin), pClient->m_aSkinName, std::size(pClient->m_aSkinName));
                                        if(!CSkin::IsValidName(pClient->m_aSkinName) ||
                                                (!m_GameInfo.m_AllowXSkins && CSkins::IsSpecialSkin(pClient->m_aSkinName)))
                                        {
                                                str_copy(pClient->m_aSkinName, "default");
                                        }

                                        pClient->m_UseCustomColor = pInfo->m_UseCustomColor;
                                        pClient->m_ColorBody = pInfo->m_ColorBody;
                                        pClient->m_ColorFeet = pInfo->m_ColorFeet;
                                }
                        }
                        else if(Item.m_Type == NETOBJTYPE_PLAYERINFO)
                        {
                                const CNetObj_PlayerInfo *pInfo = (const CNetObj_PlayerInfo *)Item.m_pData;

                                if(pInfo->m_ClientId < MAX_CLIENTS && pInfo->m_ClientId == Item.m_Id)
                                {
                                        m_aClients[pInfo->m_ClientId].m_Team = pInfo->m_Team;
                                        m_aClients[pInfo->m_ClientId].m_Active = true;
                                        m_Snap.m_apPlayerInfos[pInfo->m_ClientId] = pInfo;
                                        m_Snap.m_apPrevPlayerInfos[pInfo->m_ClientId] = static_cast<const CNetObj_PlayerInfo *>(Client()->SnapFindItem(IClient::SNAP_PREV, Item.m_Type, pInfo->m_ClientId));
                                        m_Snap.m_NumPlayers++;

                                        if(pInfo->m_Local)
                                        {
                                                m_Snap.m_LocalClientId = pInfo->m_ClientId;
                                                m_Snap.m_pLocalInfo = pInfo;

                                                if(pInfo->m_Team == TEAM_SPECTATORS)
                                                {
                                                        m_Snap.m_SpecInfo.m_Active = true;
                                                }
                                        }

                                        m_Snap.m_HighestClientId = maximum(m_Snap.m_HighestClientId, pInfo->m_ClientId);

                                        // calculate team-balance
                                        if(pInfo->m_Team != TEAM_SPECTATORS)
                                        {
                                                m_Snap.m_aTeamSize[pInfo->m_Team]++;
                                                if(!m_aStats[pInfo->m_ClientId].IsActive())
                                                        m_aStats[pInfo->m_ClientId].JoinGame(Client()->GameTick(g_Config.m_ClDummy));
                                        }
                                        else if(m_aStats[pInfo->m_ClientId].IsActive())
                                                m_aStats[pInfo->m_ClientId].JoinSpec(Client()->GameTick(g_Config.m_ClDummy));
                                }
                        }
                        else if(Item.m_Type == NETOBJTYPE_DDNETPLAYER)
                        {
                                m_ReceivedDDNetPlayer = true;
                                const CNetObj_DDNetPlayer *pInfo = (const CNetObj_DDNetPlayer *)Item.m_pData;
                                if(Item.m_Id < MAX_CLIENTS)
                                {
                                        m_aClients[Item.m_Id].m_AuthLevel = pInfo->m_AuthLevel;
                                        m_aClients[Item.m_Id].m_Afk = pInfo->m_Flags & EXPLAYERFLAG_AFK;
                                        m_aClients[Item.m_Id].m_Paused = pInfo->m_Flags & EXPLAYERFLAG_PAUSED;
                                        m_aClients[Item.m_Id].m_Spec = pInfo->m_Flags & EXPLAYERFLAG_SPEC;
                                        m_aClients[Item.m_Id].m_FinishTimeSeconds = pInfo->m_FinishTimeSeconds;
                                        m_aClients[Item.m_Id].m_FinishTimeMillis = pInfo->m_FinishTimeMillis;

                                        if(m_aClients[Item.m_Id].m_FinishTimeSeconds == FinishTime::UNSET)
                                                HasUnsetDDNetFinishTimes = true;
                                        else if(m_aClients[Item.m_Id].m_FinishTimeMillis % 10 != 0)
                                                HasTrueMillisecondFinishTimes = true;

                                        if(Item.m_Id == m_Snap.m_LocalClientId && (m_aClients[Item.m_Id].m_Paused || m_aClients[Item.m_Id].m_Spec))
                                        {
                                                m_Snap.m_SpecInfo.m_Active = true;
                                        }
                                }
                        }
                        else if(Item.m_Type == NETOBJTYPE_CHARACTER)
                        {
                                if(Item.m_Id < MAX_CLIENTS)
                                {
                                        const void *pOld = Client()->SnapFindItem(IClient::SNAP_PREV, NETOBJTYPE_CHARACTER, Item.m_Id);
                                        m_Snap.m_aCharacters[Item.m_Id].m_Cur = *((const CNetObj_Character *)Item.m_pData);
                                        if(pOld)
                                        {
                                                m_Snap.m_aCharacters[Item.m_Id].m_Active = true;
                                                m_Snap.m_aCharacters[Item.m_Id].m_Prev = *((const CNetObj_Character *)pOld);

                                                // limit evolving to 3 seconds
                                                bool EvolvePrev = Client()->PrevGameTick(g_Config.m_ClDummy) - m_Snap.m_aCharacters[Item.m_Id].m_Prev.m_Tick <= 3 * Client()->GameTickSpeed();
                                                bool EvolveCur = Client()->GameTick(g_Config.m_ClDummy) - m_Snap.m_aCharacters[Item.m_Id].m_Cur.m_Tick <= 3 * Client()->GameTickSpeed();

                                                // reuse the result from the previous evolve if the snapped character didn't change since the previous snapshot
                                                if(EvolveCur && m_aClients[Item.m_Id].m_Evolved.m_Tick == Client()->PrevGameTick(g_Config.m_ClDummy))
                                                {
                                                        if(mem_comp(&m_Snap.m_aCharacters[Item.m_Id].m_Prev, &m_aClients[Item.m_Id].m_Snapped, sizeof(CNetObj_Character)) == 0)
                                                                m_Snap.m_aCharacters[Item.m_Id].m_Prev = m_aClients[Item.m_Id].m_Evolved;
                                                        if(mem_comp(&m_Snap.m_aCharacters[Item.m_Id].m_Cur, &m_aClients[Item.m_Id].m_Snapped, sizeof(CNetObj_Character)) == 0)
                                                                m_Snap.m_aCharacters[Item.m_Id].m_Cur = m_aClients[Item.m_Id].m_Evolved;
                                                }

                                                if(EvolvePrev && m_Snap.m_aCharacters[Item.m_Id].m_Prev.m_Tick)
                                                        Evolve(&m_Snap.m_aCharacters[Item.m_Id].m_Prev, Client()->PrevGameTick(g_Config.m_ClDummy));
                                                if(EvolveCur && m_Snap.m_aCharacters[Item.m_Id].m_Cur.m_Tick)
                                                        Evolve(&m_Snap.m_aCharacters[Item.m_Id].m_Cur, Client()->GameTick(g_Config.m_ClDummy));

                                                m_aClients[Item.m_Id].m_Snapped = *((const CNetObj_Character *)Item.m_pData);
                                                m_aClients[Item.m_Id].m_Evolved = m_Snap.m_aCharacters[Item.m_Id].m_Cur;
                                        }
                                        else
                                        {
                                                m_aClients[Item.m_Id].m_Evolved.m_Tick = -1;
                                        }
                                }
                        }
                        else if(Item.m_Type == NETOBJTYPE_DDNETCHARACTER)
                        {
                                const CNetObj_DDNetCharacter *pCharacterData = (const CNetObj_DDNetCharacter *)Item.m_pData;

                                if(Item.m_Id < MAX_CLIENTS)
                                {
                                        m_Snap.m_aCharacters[Item.m_Id].m_ExtendedData = *pCharacterData;
                                        m_Snap.m_aCharacters[Item.m_Id].m_pPrevExtendedData = (const CNetObj_DDNetCharacter *)Client()->SnapFindItem(IClient::SNAP_PREV, NETOBJTYPE_DDNETCHARACTER, Item.m_Id);
                                        m_Snap.m_aCharacters[Item.m_Id].m_HasExtendedData = true;
                                        m_Snap.m_aCharacters[Item.m_Id].m_HasExtendedDisplayInfo = false;
                                        if(pCharacterData->m_JumpedTotal != -1)
                                        {
                                                m_Snap.m_aCharacters[Item.m_Id].m_HasExtendedDisplayInfo = true;
                                        }
                                        CClientData *pClient = &m_aClients[Item.m_Id];
                                        // Collision
                                        pClient->m_Solo = pCharacterData->m_Flags & CHARACTERFLAG_SOLO;
                                        pClient->m_Jetpack = pCharacterData->m_Flags & CHARACTERFLAG_JETPACK;
                                        pClient->m_CollisionDisabled = pCharacterData->m_Flags & CHARACTERFLAG_COLLISION_DISABLED;
                                        pClient->m_HammerHitDisabled = pCharacterData->m_Flags & CHARACTERFLAG_HAMMER_HIT_DISABLED;
                                        pClient->m_GrenadeHitDisabled = pCharacterData->m_Flags & CHARACTERFLAG_GRENADE_HIT_DISABLED;
                                        pClient->m_LaserHitDisabled = pCharacterData->m_Flags & CHARACTERFLAG_LASER_HIT_DISABLED;
                                        pClient->m_ShotgunHitDisabled = pCharacterData->m_Flags & CHARACTERFLAG_SHOTGUN_HIT_DISABLED;
                                        pClient->m_HookHitDisabled = pCharacterData->m_Flags & CHARACTERFLAG_HOOK_HIT_DISABLED;
                                        pClient->m_Super = pCharacterData->m_Flags & CHARACTERFLAG_SUPER;
                                        pClient->m_Invincible = pCharacterData->m_Flags & CHARACTERFLAG_INVINCIBLE;

                                        // Endless
                                        pClient->m_EndlessHook = pCharacterData->m_Flags & CHARACTERFLAG_ENDLESS_HOOK;
                                        pClient->m_EndlessJump = pCharacterData->m_Flags & CHARACTERFLAG_ENDLESS_JUMP;

                                        // Freeze
                                        pClient->m_FreezeEnd = pCharacterData->m_FreezeEnd;
                                        pClient->m_DeepFrozen = pCharacterData->m_FreezeEnd == -1;
                                        pClient->m_LiveFrozen = (pCharacterData->m_Flags & CHARACTERFLAG_MOVEMENTS_DISABLED) != 0;

                                        // Telegun
                                        pClient->m_HasTelegunGrenade = pCharacterData->m_Flags & CHARACTERFLAG_TELEGUN_GRENADE;
                                        pClient->m_HasTelegunGun = pCharacterData->m_Flags & CHARACTERFLAG_TELEGUN_GUN;
                                        pClient->m_HasTelegunLaser = pCharacterData->m_Flags & CHARACTERFLAG_TELEGUN_LASER;

                                        pClient->m_Predicted.ReadDDNet(pCharacterData);

                                        // TClient
                                        pClient->m_RegularPredicted.ReadDDNet(pCharacterData);

                                        m_Teams.SetSolo(Item.m_Id, pClient->m_Solo);
                                }
                        }
                        else if(Item.m_Type == NETOBJTYPE_SPECCHAR)
                        {
                                const CNetObj_SpecChar *pSpecCharData = (const CNetObj_SpecChar *)Item.m_pData;

                                if(Item.m_Id < MAX_CLIENTS)
                                {
                                        CClientData *pClient = &m_aClients[Item.m_Id];
                                        pClient->m_SpecCharPresent = true;
                                        pClient->m_SpecChar.x = pSpecCharData->m_X;
                                        pClient->m_SpecChar.y = pSpecCharData->m_Y;
                                }
                        }
                        else if(Item.m_Type == NETOBJTYPE_SPECTATORINFO)
                        {
                                m_Snap.m_pSpectatorInfo = (const CNetObj_SpectatorInfo *)Item.m_pData;
                                m_Snap.m_pPrevSpectatorInfo = (const CNetObj_SpectatorInfo *)Client()->SnapFindItem(IClient::SNAP_PREV, NETOBJTYPE_SPECTATORINFO, Item.m_Id);

                                // needed for 0.7 survival
                                // to auto spec players when dead
                                if(Client()->IsSixup())
                                        m_Snap.m_SpecInfo.m_Active = true;
                                m_Snap.m_SpecInfo.m_SpectatorId = m_Snap.m_pSpectatorInfo->m_SpectatorId;
                        }
                        else if(Item.m_Type == NETOBJTYPE_DDNETSPECTATORINFO)
                        {
                                const CNetObj_DDNetSpectatorInfo *pDDNetSpecInfo = (const CNetObj_DDNetSpectatorInfo *)Item.m_pData;
                                m_Snap.m_SpecInfo.m_HasCameraInfo = pDDNetSpecInfo->m_HasCameraInfo;
                                m_Snap.m_SpecInfo.m_Zoom = pDDNetSpecInfo->m_Zoom / 1000.0f;
                                m_Snap.m_SpecInfo.m_Deadzone = pDDNetSpecInfo->m_Deadzone;
                                m_Snap.m_SpecInfo.m_FollowFactor = pDDNetSpecInfo->m_FollowFactor;
                        }
                        else if(Item.m_Type == NETOBJTYPE_SPECTATORCOUNT)
                        {
                                m_Snap.m_pSpectatorCount = (const CNetObj_SpectatorCount *)Item.m_pData;
                        }
                        else if(Item.m_Type == NETOBJTYPE_GAMEINFO)
                        {
                                m_Snap.m_pGameInfoObj = (const CNetObj_GameInfo *)Item.m_pData;
                                bool CurrentTickGameOver = (bool)(m_Snap.m_pGameInfoObj->m_GameStateFlags & GAMESTATEFLAG_GAMEOVER);
                                if(!m_GameOver && CurrentTickGameOver)
                                        OnGameOver();
                                else if(m_GameOver && !CurrentTickGameOver)
                                        OnStartGame();
                                // Handle case that a new round is started (RoundStartTick changed)
                                // New round is usually started after `restart` on server
                                if(m_Snap.m_pGameInfoObj->m_RoundStartTick != m_LastRoundStartTick && !(CurrentTickGameOver || m_Snap.m_pGameInfoObj->m_GameStateFlags & GAMESTATEFLAG_PAUSED || m_GamePaused))
                                        OnStartRound();
                                m_LastRoundStartTick = m_Snap.m_pGameInfoObj->m_RoundStartTick;
                                m_GameOver = CurrentTickGameOver;
                                m_GamePaused = (bool)(m_Snap.m_pGameInfoObj->m_GameStateFlags & GAMESTATEFLAG_PAUSED);
                        }
                        else if(Item.m_Type == NETOBJTYPE_GAMEINFOEX)
                        {
                                if(FoundGameInfoEx)
                                {
                                        continue;
                                }
                                FoundGameInfoEx = true;
                                m_GameInfo = GetGameInfo((const CNetObj_GameInfoEx *)Item.m_pData, Item.m_DataSize, &ServerInfo);
                        }
                        else if(Item.m_Type == NETOBJTYPE_GAMEDATA)
                        {
                                m_Snap.m_pGameDataObj = static_cast<const CNetObj_GameData *>(Item.m_pData);
                                m_Snap.m_pPrevGameDataObj = static_cast<const CNetObj_GameData *>(Client()->SnapFindItem(IClient::SNAP_PREV, Item.m_Type, Item.m_Id));
                                if(m_Snap.m_pGameDataObj->m_FlagCarrierRed == FLAG_TAKEN)
                                {
                                        if(m_aFlagDropTick[TEAM_RED] == 0)
                                                m_aFlagDropTick[TEAM_RED] = Client()->GameTick(g_Config.m_ClDummy);
                                }
                                else
                                        m_aFlagDropTick[TEAM_RED] = 0;
                                if(m_Snap.m_pGameDataObj->m_FlagCarrierBlue == FLAG_TAKEN)
                                {
                                        if(m_aFlagDropTick[TEAM_BLUE] == 0)
                                                m_aFlagDropTick[TEAM_BLUE] = Client()->GameTick(g_Config.m_ClDummy);
                                }
                                else
                                        m_aFlagDropTick[TEAM_BLUE] = 0;
                                if(m_LastFlagCarrierRed == FLAG_ATSTAND && m_Snap.m_pGameDataObj->m_FlagCarrierRed >= 0)
                                        OnFlagGrab(TEAM_RED);
                                else if(m_LastFlagCarrierBlue == FLAG_ATSTAND && m_Snap.m_pGameDataObj->m_FlagCarrierBlue >= 0)
                                        OnFlagGrab(TEAM_BLUE);

                                m_LastFlagCarrierRed = m_Snap.m_pGameDataObj->m_FlagCarrierRed;
                                m_LastFlagCarrierBlue = m_Snap.m_pGameDataObj->m_FlagCarrierBlue;
                        }
                        else if(Item.m_Type == NETOBJTYPE_FLAG)
                        {
                                const CNetObj_Flag *pPrevFlag = static_cast<const CNetObj_Flag *>(Client()->SnapFindItem(IClient::SNAP_PREV, Item.m_Type, Item.m_Id));
                                if(pPrevFlag == nullptr)
                                {
                                        continue;
                                }
                                m_Snap.m_apFlags[m_Snap.m_NumFlags] = static_cast<const CNetObj_Flag *>(Item.m_pData);
                                m_Snap.m_apPrevFlags[m_Snap.m_NumFlags] = pPrevFlag;
                                ++m_Snap.m_NumFlags;
                        }
                        else if(Item.m_Type == NETOBJTYPE_SWITCHSTATE)
                        {
                                if(Item.m_DataSize < 36)
                                {
                                        continue;
                                }
                                const CNetObj_SwitchState *pSwitchStateData = (const CNetObj_SwitchState *)Item.m_pData;
                                int Team = std::clamp(Item.m_Id, (int)TEAM_FLOCK, (int)TEAM_SUPER - 1);

                                int HighestSwitchNumber = std::clamp(pSwitchStateData->m_HighestSwitchNumber, 0, 255);
                                if(HighestSwitchNumber != maximum(0, (int)Switchers().size() - 1))
                                {
                                        m_GameWorld.m_Core.InitSwitchers(HighestSwitchNumber);
                                        Collision()->m_HighestSwitchNumber = HighestSwitchNumber;
                                }

                                for(int j = 0; j < (int)Switchers().size(); j++)
                                {
                                        Switchers()[j].m_aStatus[Team] = (pSwitchStateData->m_aStatus[j / 32] >> (j % 32)) & 1;
                                }

                                if(Item.m_DataSize >= 68)
                                {
                                        // update the endtick of up to four timed switchers
                                        for(int j = 0; j < (int)std::size(pSwitchStateData->m_aEndTicks); j++)
                                        {
                                                int SwitchNumber = pSwitchStateData->m_aSwitchNumbers[j];
                                                int EndTick = pSwitchStateData->m_aEndTicks[j];
                                                if(EndTick > 0 && in_range(SwitchNumber, 0, (int)Switchers().size()))
                                                {
                                                        Switchers()[SwitchNumber].m_aEndTick[Team] = EndTick;
                                                }
                                        }
                                }

                                // update switch types
                                for(auto &Switcher : Switchers())
                                {
                                        if(Switcher.m_aStatus[Team])
                                                Switcher.m_aType[Team] = Switcher.m_aEndTick[Team] ? TILE_SWITCHTIMEDOPEN : TILE_SWITCHOPEN;
                                        else
                                                Switcher.m_aType[Team] = Switcher.m_aEndTick[Team] ? TILE_SWITCHTIMEDCLOSE : TILE_SWITCHCLOSE;
                                }

                                if(!GotSwitchStateTeam)
                                        m_aSwitchStateTeam[g_Config.m_ClDummy] = Team;
                                else
                                        m_aSwitchStateTeam[g_Config.m_ClDummy] = -1;
                                GotSwitchStateTeam = true;
                        }
                        else if(Item.m_Type == NETOBJTYPE_MAPBESTTIME)
                        {
                                const CNetObj_MapBestTime *pMapBestTimeData = static_cast<const CNetObj_MapBestTime *>(Item.m_pData);
                                m_MapBestTimeSeconds = pMapBestTimeData->m_MapBestTimeSeconds;
                                m_MapBestTimeMillis = pMapBestTimeData->m_MapBestTimeMillis;
                        }
                }
        }

        if(!FoundGameInfoEx)
        {
                m_GameInfo = GetGameInfo(nullptr, 0, &ServerInfo);
        }

        for(CClientData &Client : m_aClients)
        {
                Client.UpdateSkinInfo();
        }

        // setup local pointers
        if(m_Snap.m_LocalClientId >= 0)
        {
                m_aLocalIds[g_Config.m_ClDummy] = m_Snap.m_LocalClientId;

                if(Client()->DummyConnected() && m_aLocalIds[!g_Config.m_ClDummy] < 0)
                {
                        const char *pOtherName = g_Config.m_ClDummy ? Client()->PlayerName() : Client()->DummyName();
                        for(int i = 0; i < MAX_CLIENTS; i++)
                        {
                                if(i != m_Snap.m_LocalClientId && m_aClients[i].m_Active && str_comp(m_aClients[i].m_aName, pOtherName) == 0)
                                {
                                        m_aLocalIds[!g_Config.m_ClDummy] = i;
                                        break;
                                }
                        }
                }

                CSnapState::CCharacterInfo *pChr = &m_Snap.m_aCharacters[m_Snap.m_LocalClientId];
                if(pChr->m_Active)
                {
                        if(!m_Snap.m_SpecInfo.m_Active)
                        {
                                m_Snap.m_pLocalCharacter = &pChr->m_Cur;
                                m_Snap.m_pLocalPrevCharacter = &pChr->m_Prev;
                                m_LocalCharacterPos = vec2(m_Snap.m_pLocalCharacter->m_X, m_Snap.m_pLocalCharacter->m_Y);
                        }
                }
                else if(Client()->SnapFindItem(IClient::SNAP_PREV, NETOBJTYPE_CHARACTER, m_Snap.m_LocalClientId))
                {
                        // player died
                        m_Controls.OnPlayerDeath();
                }
        }
        if(Client()->State() == IClient::STATE_DEMOPLAYBACK)
        {
                if(m_Snap.m_LocalClientId == -1 && m_DemoSpecId == SPEC_FOLLOW)
                {
                        // TODO: can this be done in the translation layer?
                        if(!Client()->IsSixup())
                                m_DemoSpecId = SPEC_FREEVIEW;
                }
                if(m_DemoSpecId != SPEC_FOLLOW)
                {
                        m_Snap.m_SpecInfo.m_Active = true;
                        if(m_DemoSpecId > SPEC_FREEVIEW && m_Snap.m_aCharacters[m_DemoSpecId].m_Active)
                                m_Snap.m_SpecInfo.m_SpectatorId = m_DemoSpecId;
                        else
                                m_Snap.m_SpecInfo.m_SpectatorId = SPEC_FREEVIEW;
                }
        }

        // clear out unneeded client data
        for(int i = 0; i < MAX_CLIENTS; ++i)
        {
                if(!m_Snap.m_apPlayerInfos[i] && m_aClients[i].m_Active)
                {
                        m_MioRender.Logout(i);
                        m_aClients[i].Reset();
                        m_aStats[i].Reset();
                }
        }

        if(Client()->State() == IClient::STATE_ONLINE)
        {
                m_pDiscord->UpdatePlayerCount(m_Snap.m_NumPlayers);
        }

        for(int i = 0; i < MAX_CLIENTS; ++i)
        {
                // update friend state
                m_aClients[i].m_Friend = !(i == m_Snap.m_LocalClientId || !m_Snap.m_apPlayerInfos[i] || !Friends()->IsFriend(m_aClients[i].m_aName, m_aClients[i].m_aClan, true));

                // update foe state
                m_aClients[i].m_Foe = !(i == m_Snap.m_LocalClientId || !m_Snap.m_apPlayerInfos[i] || !Foes()->IsFriend(m_aClients[i].m_aName, m_aClients[i].m_aClan, true));
        }

        // check if we received all finish times
        m_ReceivedDDNetPlayerFinishTimes = m_ReceivedDDNetPlayer && !HasUnsetDDNetFinishTimes;
        m_ReceivedDDNetPlayerFinishTimesMillis = m_ReceivedDDNetPlayer && HasTrueMillisecondFinishTimes;

        // sort player infos by name
        mem_copy(m_Snap.m_apInfoByName, m_Snap.m_apPlayerInfos, sizeof(m_Snap.m_apInfoByName));
        std::stable_sort(m_Snap.m_apInfoByName, m_Snap.m_apInfoByName + MAX_CLIENTS,
                [this](const CNetObj_PlayerInfo *pPlayer1, const CNetObj_PlayerInfo *pPlayer2) -> bool {
                        if(!pPlayer2)
                                return static_cast<bool>(pPlayer1);
                        if(!pPlayer1)
                                return false;
                        return str_comp_nocase(m_aClients[pPlayer1->m_ClientId].m_aName, m_aClients[pPlayer2->m_ClientId].m_aName) < 0;
                });

        bool TimeScore = m_GameInfo.m_TimeScore;
        bool Race7 = Client()->IsSixup() && m_Snap.m_pGameInfoObj && m_Snap.m_pGameInfoObj->m_GameFlags & protocol7::GAMEFLAG_RACE;

        // sort player infos by score
        mem_copy(m_Snap.m_apInfoByScore, m_Snap.m_apInfoByName, sizeof(m_Snap.m_apInfoByScore));
        auto TimeComparator = CGameClient::GetScoreComparator(TimeScore, m_ReceivedDDNetPlayerFinishTimes, Race7);
        auto SortByTimeScore = [TimeComparator, this](const CNetObj_PlayerInfo *pPlayer1, const CNetObj_PlayerInfo *pPlayer2) -> bool {
                if(!pPlayer2)
                        return static_cast<bool>(pPlayer1);
                if(!pPlayer1)
                        return false;
                if(m_ReceivedDDNetPlayerFinishTimes)
                        return TimeComparator(m_aClients[pPlayer1->m_ClientId].m_FinishTimeSeconds, m_aClients[pPlayer2->m_ClientId].m_FinishTimeSeconds, m_aClients[pPlayer1->m_ClientId].m_FinishTimeMillis, m_aClients[pPlayer2->m_ClientId].m_FinishTimeMillis);
                return TimeComparator(pPlayer1->m_Score, pPlayer2->m_Score, 0, 0);
        };
        std::stable_sort(m_Snap.m_apInfoByScore, m_Snap.m_apInfoByScore + MAX_CLIENTS, SortByTimeScore);

        // sort player infos by DDRace Team (and score between)
        int Index = 0;
        for(int Team = TEAM_FLOCK; Team <= TEAM_SUPER; ++Team)
        {
                for(int i = 0; i < MAX_CLIENTS && Index < MAX_CLIENTS; ++i)
                {
                        if(m_Snap.m_apInfoByScore[i] && m_Teams.Team(m_Snap.m_apInfoByScore[i]->m_ClientId) == Team)
                                m_Snap.m_apInfoByDDTeamScore[Index++] = m_Snap.m_apInfoByScore[i];
                }
        }

        // sort player infos by DDRace Team (and name between)
        Index = 0;
        for(int Team = TEAM_FLOCK; Team <= TEAM_SUPER; ++Team)
        {
                for(int i = 0; i < MAX_CLIENTS && Index < MAX_CLIENTS; ++i)
                {
                        if(m_Snap.m_apInfoByName[i] && m_Teams.Team(m_Snap.m_apInfoByName[i]->m_ClientId) == Team)
                                m_Snap.m_apInfoByDDTeamName[Index++] = m_Snap.m_apInfoByName[i];
                }
        }

        if(ServerInfo.m_aGameType[0] != '0')
        {
                if(str_comp(ServerInfo.m_aGameType, "DM") != 0 && str_comp(ServerInfo.m_aGameType, "TDM") != 0 && str_comp(ServerInfo.m_aGameType, "CTF") != 0)
                        m_ServerMode = SERVERMODE_MOD;
                else if(mem_comp(&CTuningParams::DEFAULT, &m_aTuning[g_Config.m_ClDummy], 33) == 0)
                        m_ServerMode = SERVERMODE_PURE;
                else
                        m_ServerMode = SERVERMODE_PUREMOD;
        }

        // add tuning to demo when new recording was started, because server tune message was already received before
        std::bitset<RECORDER_MAX> CurrentRecordings;
        for(int i = 0; i < RECORDER_MAX; i++)
        {
                if(DemoRecorder(i)->IsRecording())
                {
                        CurrentRecordings.set(i);
                }
        }
        const bool HasNewRecordings = (CurrentRecordings & ~m_ActiveRecordings).any();
        m_ActiveRecordings = CurrentRecordings;
        if(HasNewRecordings)
        {
                CMsgPacker Msg(NETMSGTYPE_SV_TUNEPARAMS);
                int *pParams = (int *)&m_aTuning[g_Config.m_ClDummy];
                for(unsigned i = 0; i < sizeof(m_aTuning[0]) / sizeof(int); i++)
                        Msg.AddInt(pParams[i]);
                Client()->SendMsgActive(&Msg, MSGFLAG_RECORD | MSGFLAG_NOSEND);
        }

        for(int i = 0; i < 2; i++)
        {
                if(m_aDDRaceMsgSent[i] || !m_Snap.m_pLocalInfo)
                {
                        continue;
                }
                if(i == IClient::CONN_DUMMY && !Client()->DummyConnected())
                {
                        continue;
                }
                CMsgPacker Msg(NETMSGTYPE_CL_ISDDNETLEGACY, false);
                Msg.AddInt(DDNetVersion());
                Client()->SendMsg(i, &Msg, MSGFLAG_VITAL);
                m_aDDRaceMsgSent[i] = true;
        }

        if(m_Snap.m_SpecInfo.m_Active && m_MultiViewActivated)
        {
                // dont show other teams while spectating in multi view
                CNetMsg_Cl_ShowOthers Msg;
                Msg.m_Show = SHOW_OTHERS_ONLY_TEAM;
                Client()->SendPackMsgActive(&Msg, MSGFLAG_VITAL);

                // update state
                m_aShowOthers[g_Config.m_ClDummy] = SHOW_OTHERS_ONLY_TEAM;
        }
        else if(m_aShowOthers[g_Config.m_ClDummy] == SHOW_OTHERS_NOT_SET || m_aShowOthers[g_Config.m_ClDummy] != g_Config.m_ClShowOthers)
        {
                {
                        CNetMsg_Cl_ShowOthers Msg;
                        Msg.m_Show = g_Config.m_ClShowOthers;
                        Client()->SendPackMsgActive(&Msg, MSGFLAG_VITAL);
                }

                // update state
                m_aShowOthers[g_Config.m_ClDummy] = g_Config.m_ClShowOthers;
        }

        if(m_aEnableSpectatorCount[0] == -1 || m_aEnableSpectatorCount[0] != g_Config.m_ClShowhudSpectatorCount)
        {
                CNetMsg_Cl_EnableSpectatorCount Msg;
                Msg.m_Enable = g_Config.m_ClShowhudSpectatorCount;
                Client()->SendPackMsg(0, &Msg, MSGFLAG_VITAL);
                m_aEnableSpectatorCount[0] = g_Config.m_ClShowhudSpectatorCount;
        }
        if(Client()->DummyConnected() && (m_aEnableSpectatorCount[1] == -1 || m_aEnableSpectatorCount[1] != g_Config.m_ClShowhudSpectatorCount))
        {
                CNetMsg_Cl_EnableSpectatorCount Msg;
                Msg.m_Enable = g_Config.m_ClShowhudSpectatorCount;
                Client()->SendPackMsg(1, &Msg, MSGFLAG_VITAL);
                m_aEnableSpectatorCount[1] = g_Config.m_ClShowhudSpectatorCount;
        }

        float ShowDistanceZoom = m_Camera.m_Zoom;
        float Zoom = m_Camera.m_Zoom;
        if(m_Camera.m_Zooming)
        {
                if(m_Camera.m_ZoomSmoothingTarget > m_Camera.m_Zoom) // Zooming out
                        ShowDistanceZoom = m_Camera.m_ZoomSmoothingTarget;
                else if(m_Camera.m_ZoomSmoothingTarget < m_Camera.m_Zoom && m_LastShowDistanceZoom > 0) // Zooming in
                        ShowDistanceZoom = m_LastShowDistanceZoom;

                Zoom = m_Camera.m_ZoomSmoothingTarget;
        }

        float Deadzone = m_Camera.Deadzone();
        float FollowFactor = m_Camera.FollowFactor();

        if(m_Snap.m_SpecInfo.m_Active)
        {
                // don't send camera information when spectating
                Zoom = m_LastZoom;
                Deadzone = m_LastDeadzone;
                FollowFactor = m_LastFollowFactor;
        }

        // initialize dummy vital when first connected
        if(Client()->DummyConnected() && !m_LastDummyConnected)
        {
                {
                        CNetMsg_Cl_ShowDistance Msg;
                        float x, y;
                        Graphics()->CalcScreenParams(Graphics()->ScreenAspect(), ShowDistanceZoom, &x, &y);
                        Msg.m_X = x;
                        Msg.m_Y = y;
                        CMsgPacker Packer(&Msg);
                        Msg.Pack(&Packer);
                        Client()->SendMsg(IClient::CONN_DUMMY, &Packer, MSGFLAG_VITAL);
                }
                {
                        CNetMsg_Cl_CameraInfo Msg;
                        Msg.m_Zoom = round_truncate(Zoom * 1000.f);
                        Msg.m_Deadzone = Deadzone;
                        Msg.m_FollowFactor = FollowFactor;
                        CMsgPacker Packer(&Msg);
                        Msg.Pack(&Packer);
                        Client()->SendMsg(IClient::CONN_DUMMY, &Packer, MSGFLAG_VITAL);
                }
        }

        // send show distance
        if(ShowDistanceZoom != m_LastShowDistanceZoom || Graphics()->ScreenAspect() != m_LastScreenAspect)
        {
                CNetMsg_Cl_ShowDistance Msg;
                float x, y;
                Graphics()->CalcScreenParams(Graphics()->ScreenAspect(), ShowDistanceZoom, &x, &y);
                Msg.m_X = x;
                Msg.m_Y = y;
                Client()->ChecksumData()->m_Zoom = ShowDistanceZoom;
                CMsgPacker Packer(&Msg);
                Msg.Pack(&Packer);

                Client()->SendMsg(IClient::CONN_MAIN, &Packer, MSGFLAG_VITAL);
                if(Client()->DummyConnected() && m_LastDummyConnected)
                        Client()->SendMsg(IClient::CONN_DUMMY, &Packer, MSGFLAG_VITAL);
        }

        // send camera info
        if(Zoom != m_LastZoom || Deadzone != m_LastDeadzone || FollowFactor != m_LastFollowFactor)
        {
                CNetMsg_Cl_CameraInfo Msg;
                Msg.m_Zoom = round_truncate(Zoom * 1000.f);
                Msg.m_Deadzone = Deadzone;
                Msg.m_FollowFactor = FollowFactor;
                CMsgPacker Packer(&Msg);
                Msg.Pack(&Packer);

                Client()->SendMsg(IClient::CONN_MAIN, &Packer, MSGFLAG_VITAL);
                if(Client()->DummyConnected() && m_LastDummyConnected)
                        Client()->SendMsg(IClient::CONN_DUMMY, &Packer, MSGFLAG_VITAL);
        }

        m_LastShowDistanceZoom = ShowDistanceZoom;
        m_LastZoom = Zoom;
        m_LastScreenAspect = Graphics()->ScreenAspect();
        m_LastDeadzone = Deadzone;
        m_LastFollowFactor = FollowFactor;
        m_LastDummyConnected = Client()->DummyConnected();

        for(auto &pComponent : m_vpAll)
                pComponent->OnNewSnapshot();

        // notify editor when local character moved
        UpdateEditorIngameMoved();

        // detect air jump for other players
        for(int i = 0; i < MAX_CLIENTS; i++)
        {
                if(m_Snap.m_aCharacters[i].m_Active && (m_Snap.m_aCharacters[i].m_Cur.m_Jumped & 2) && !(m_Snap.m_aCharacters[i].m_Prev.m_Jumped & 2))
                {
                        bool IsDummy = Client()->DummyConnected() && i == m_aLocalIds[!g_Config.m_ClDummy];
                        bool IsLocalPlayer = i == m_Snap.m_LocalClientId;

                        if(!Predict() || (!IsLocalPlayer && !AntiPingPlayers()) || (!IsLocalPlayer && !IsDummy))
                        {
                                vec2 Pos = mix(vec2(m_Snap.m_aCharacters[i].m_Prev.m_X, m_Snap.m_aCharacters[i].m_Prev.m_Y),
                                        vec2(m_Snap.m_aCharacters[i].m_Cur.m_X, m_Snap.m_aCharacters[i].m_Cur.m_Y),
                                        Client()->IntraGameTick(g_Config.m_ClDummy));
                                float Alpha = 1.0f;
                                if(IsOtherTeam(i))
                                        Alpha = g_Config.m_ClShowOthersAlpha / 100.0f;
                                const float Volume = 1.0f; // TODO snd_game_volume_others
                                m_Effects.AirJump(Pos, Alpha, Volume);
                        }
                }
        }

        if(g_Config.m_ClFreezeStars && !m_SuppressEvents)
        {
                for(auto &Character : m_Snap.m_aCharacters)
                {
                        if(Character.m_Active && Character.m_HasExtendedData && Character.m_pPrevExtendedData)
                        {
                                int FreezeTimeNow = Character.m_ExtendedData.m_FreezeEnd - Client()->GameTick(g_Config.m_ClDummy);
                                int FreezeTimePrev = Character.m_pPrevExtendedData->m_FreezeEnd - Client()->PrevGameTick(g_Config.m_ClDummy);
                                vec2 Pos = vec2(Character.m_Cur.m_X, Character.m_Cur.m_Y);
                                int StarsNow = (FreezeTimeNow + 1) / Client()->GameTickSpeed();
                                int StarsPrev = (FreezeTimePrev + 1) / Client()->GameTickSpeed();
                                if(StarsNow < StarsPrev || (StarsPrev == 0 && StarsNow > 0))
                                {
                                        int Amount = StarsNow + 1;
                                        float Mid = 3 * pi / 2;
                                        float Min = Mid - pi / 3;
                                        float Max = Mid + pi / 3;
                                        for(int j = 0; j < Amount; j++)
                                        {
                                                float Angle = mix(Min, Max, (j + 1) / (float)(Amount + 2));
                                                m_Effects.DamageIndicator(Pos, direction(Angle), 1.0f);
                                        }
                                }
                        }
                }
        }

        // Record m_LastRaceTick for g_Config.m_ClConfirmDisconnect/QuitTime
        if(m_GameInfo.m_Race &&
                Client()->State() == IClient::STATE_ONLINE &&
                m_Snap.m_pGameInfoObj &&
                !m_Snap.m_SpecInfo.m_Active &&
                m_Snap.m_pLocalCharacter &&
                m_Snap.m_pLocalPrevCharacter)
        {
                const bool RaceFlag = m_Snap.m_pGameInfoObj->m_GameStateFlags & GAMESTATEFLAG_RACETIME;
                m_LastRaceTick = RaceFlag ? -m_Snap.m_pGameInfoObj->m_WarmupTimer : -1;
        }

        SnapCollectEntities(); // creates a collection that associates EntityEx snap items with the entities they belong to
        AutoUnfreezeObserveRawLasers();

        UpdateLocalTuning();
        m_IsDummySwapping = 0;
        if(Client()->State() != IClient::STATE_DEMOPLAYBACK)
                UpdatePrediction();
}

std::function<bool(int, int, int, int)> CGameClient::GetScoreComparator(bool TimeScore, bool ReceivedMillisecondFinishTimes, bool Race7)
{
        // 0.7 race score
        if(Race7)
        {
                auto CompareTimeMillis07 = [](int TimeMillis1, int TimeMillis2, int, int) {
                        TimeMillis1 = TimeMillis1 == protocol7::FinishTime::NOT_FINISHED ? std::numeric_limits<int>::max() : TimeMillis1;
                        TimeMillis2 = TimeMillis2 == protocol7::FinishTime::NOT_FINISHED ? std::numeric_limits<int>::max() : TimeMillis2;
                        return TimeMillis1 < TimeMillis2;
                };
                return CompareTimeMillis07;
        }

        // normal scores (like points), biggest score is highest in scoreboard
        if(!TimeScore)
        {
                auto CompareScore = [](int Score1, int Score2, int, int) {
                        return Score1 > Score2;
                };
                return CompareScore;
        }

        // 'classical' times, times are send negative, so biggest value has shortest time
        if(!ReceivedMillisecondFinishTimes)
        {
                auto CompareTimeScore = [](int TimeScore1, int TimeScore2, int, int) {
                        TimeScore1 = TimeScore1 == FinishTime::NOT_FINISHED_TIMESCORE ? std::numeric_limits<int>::min() : TimeScore1;
                        TimeScore2 = TimeScore2 == FinishTime::NOT_FINISHED_TIMESCORE ? std::numeric_limits<int>::min() : TimeScore2;
                        return TimeScore1 > TimeScore2;
                };
                return CompareTimeScore;
        }

        // long precise times, smallest value first, subsorting by milliseconds
        auto CompareTimeMillis = [](int TimeSeconds1, int TimeSeconds2, int TimeMillis1, int TimeMillis2) {
                TimeSeconds1 = TimeSeconds1 == FinishTime::NOT_FINISHED_MILLIS ? std::numeric_limits<int>::max() : TimeSeconds1;
                TimeSeconds2 = TimeSeconds2 == FinishTime::NOT_FINISHED_MILLIS ? std::numeric_limits<int>::max() : TimeSeconds2;
                if(TimeSeconds1 == TimeSeconds2)
                        return TimeMillis1 < TimeMillis2;
                return TimeSeconds1 < TimeSeconds2;
        };
        return CompareTimeMillis;
}

void CGameClient::UpdateEditorIngameMoved()
{
        const bool LocalCharacterMoved = m_Snap.m_pLocalCharacter && m_Snap.m_pLocalPrevCharacter && (m_Snap.m_pLocalCharacter->m_X != m_Snap.m_pLocalPrevCharacter->m_X || m_Snap.m_pLocalCharacter->m_Y != m_Snap.m_pLocalPrevCharacter->m_Y);
        if(!g_Config.m_ClEditor)
        {
                m_EditorMovementDelay = 5;
        }
        else if(m_EditorMovementDelay > 0 && !LocalCharacterMoved)
        {
                --m_EditorMovementDelay;
        }
        if(m_EditorMovementDelay == 0 && LocalCharacterMoved)
        {
                Editor()->OnIngameMoved();
        }
}

// TClient
bool CGameClient::GetDummyFastInput(CNetObj_PlayerInput &DummyFastInput, const CNetObj_PlayerInput *pDummyInputData, const CCharacter *pDummyChar, int LocalTee, int DummyTee) const
{
        if(!PredictDummy() || !pDummyChar)
                return false;

        if(g_Config.m_ClDummyHammer)
        {
                DummyFastInput = m_HammerInput;
                return true;
        }

        if(g_Config.m_ClDummyCopyMoves)
        {
                DummyFastInput = m_Controls.m_aFastInput[LocalTee];
                DummyFastInput.m_Fire = m_Controls.m_aFastInput[DummyTee].m_Fire;
                DummyFastInput.m_WantedWeapon = m_Controls.m_aFastInput[DummyTee].m_WantedWeapon;
                DummyFastInput.m_NextWeapon = m_Controls.m_aFastInput[DummyTee].m_NextWeapon;
                DummyFastInput.m_PrevWeapon = m_Controls.m_aFastInput[DummyTee].m_PrevWeapon;
                if(g_Config.m_ClDummyControl)
                {
                        const CNetObj_PlayerInput BaseDummyInput = pDummyInputData ? *pDummyInputData : CNetObj_PlayerInput{};
                        DummyFastInput.m_Jump = BaseDummyInput.m_Jump;
                        DummyFastInput.m_Fire = BaseDummyInput.m_Fire;
                        DummyFastInput.m_Hook = BaseDummyInput.m_Hook;
                }
                return true;
        }

        if(g_Config.m_ClDummyControl)
        {
                const CNetObj_PlayerInput BaseDummyInput = pDummyInputData ? *pDummyInputData : CNetObj_PlayerInput{};
                DummyFastInput = BaseDummyInput;
                DummyFastInput.m_Direction = m_Controls.m_aFastInput[DummyTee].m_Direction;
                DummyFastInput.m_PlayerFlags = m_Controls.m_aFastInput[DummyTee].m_PlayerFlags;
                DummyFastInput.m_TargetX = m_Controls.m_aFastInput[DummyTee].m_TargetX;
                DummyFastInput.m_TargetY = m_Controls.m_aFastInput[DummyTee].m_TargetY;
                DummyFastInput.m_WantedWeapon = m_Controls.m_aFastInput[DummyTee].m_WantedWeapon;
                DummyFastInput.m_NextWeapon = m_Controls.m_aFastInput[DummyTee].m_NextWeapon;
                DummyFastInput.m_PrevWeapon = m_Controls.m_aFastInput[DummyTee].m_PrevWeapon;
                return true;
        }

        return false;
}

void CGameClient::ApplyPreInputs(int Tick, bool Direct, CGameWorld &GameWorld)
{
        if(!g_Config.m_ClAntiPingPreInput)
                return;

        for(int ClientId = 0; ClientId < MAX_CLIENTS; ClientId++)
        {
                if(CCharacter *pChar = GameWorld.GetCharacterById(ClientId))
                {
                        if(ClientId == m_aLocalIds[0] || (Client()->DummyConnected() && ClientId == m_aLocalIds[1]))
                                continue;

                        const CNetMsg_Sv_PreInput PreInput = m_aClients[ClientId].m_aPreInputs[Tick % 200];
                        if(PreInput.m_IntendedTick != Tick)
                                continue;

                        //convert preinput to input
                        CNetObj_PlayerInput Input = {0};
                        Input.m_Direction = PreInput.m_Direction;
                        Input.m_TargetX = PreInput.m_TargetX;
                        Input.m_TargetY = PreInput.m_TargetY;
                        Input.m_Jump = PreInput.m_Jump;
                        Input.m_Fire = PreInput.m_Fire;
                        Input.m_Hook = PreInput.m_Hook;
                        Input.m_WantedWeapon = PreInput.m_WantedWeapon;
                        Input.m_NextWeapon = PreInput.m_NextWeapon;
                        Input.m_PrevWeapon = PreInput.m_PrevWeapon;

                        if(Direct)
                        {
                                pChar->OnDirectInput(&Input);
                        }
                        else
                        {
                                pChar->OnPredictedInput(&Input);
                        }
                }
        }
}

void CGameClient::OnPredict()
{
        // store the previous values so we can detect prediction errors
        CCharacterCore BeforePrevChar = m_PredictedPrevChar;
        CCharacterCore BeforeChar = m_PredictedChar;

        // we can't predict without our own id or own character
        if(m_Snap.m_LocalClientId == -1 || !m_Snap.m_aCharacters[m_Snap.m_LocalClientId].m_Active)
                return;

        // don't predict anything if we are paused
        if(m_Snap.m_pGameInfoObj && m_Snap.m_pGameInfoObj->m_GameStateFlags & GAMESTATEFLAG_PAUSED)
        {
                if(m_Snap.m_pLocalCharacter)
                {
                        m_PredictedChar.Read(m_Snap.m_pLocalCharacter);
                        m_PredictedChar.m_ActiveWeapon = m_Snap.m_pLocalCharacter->m_Weapon;
                }
                if(m_Snap.m_pLocalPrevCharacter)
                {
                        m_PredictedPrevChar.Read(m_Snap.m_pLocalPrevCharacter);
                        m_PredictedPrevChar.m_ActiveWeapon = m_Snap.m_pLocalPrevCharacter->m_Weapon;
                }
                return;
        }

	const int FlyCompareTick = m_RegularPredictedWorld.m_GameTick;
	vec2 aFlyBefore[2]{};
	bool aFlyCompare[2]{};
	if(MioFlyActive() && FlyCompareTick > 0)
		for(int Role = 0; Role < 2; ++Role)
		{
			const int Id = m_aLocalIds[g_Config.m_ClDummy ^ Role];
			if(Id >= 0 && m_aClients[Id].m_aPredTick[FlyCompareTick % 200] == FlyCompareTick)
			{
				aFlyBefore[Role] = m_aClients[Id].m_aPredPos[FlyCompareTick % 200];
				aFlyCompare[Role] = true;
			}
		}

	vec2 aBeforeRender[MAX_CLIENTS];
	for(int i = 0; i < MAX_CLIENTS; i++)
		aBeforeRender[i] = GetSmoothPos(i);

	// init
        bool Dummy = g_Config.m_ClDummy ^ m_IsDummySwapping;

        // PredictedEvents are only handled in predicted world, so update them here
        m_GameWorld.m_PredictedEvents = m_PredictedWorld.m_PredictedEvents;
        m_PredictedWorld.CopyWorld(&m_GameWorld);
        m_PredictedWorld.m_WorldConfig.m_MioClientPhysics=!MioFlyActive() && !m_Tas.IsRunning() && !m_MioRender.PracticeActive();
	if(MioFlyActive())
		m_PredictedWorld.m_WorldConfig.m_PredictWeapons = true;

	// don't predict inactive players, or entities from other teams
	for(int i = 0; i < MAX_CLIENTS; i++)
		if(CCharacter *pChar = m_PredictedWorld.GetCharacterById(i))
			if((!m_Snap.m_aCharacters[i].m_Active && pChar->m_SnapTicks > 10) || IsOtherTeam(i))
                                pChar->Destroy();

        CProjectile *pProjNext = nullptr;
        for(CProjectile *pProj = (CProjectile *)m_PredictedWorld.FindFirst(CGameWorld::ENTTYPE_PROJECTILE); pProj; pProj = pProjNext)
        {
                pProjNext = (CProjectile *)pProj->TypeNext();
                if(IsOtherTeam(pProj->GetOwner()))
                {
                        pProj->Destroy();
                }
        }

        CCharacter *pLocalChar = m_PredictedWorld.GetCharacterById(m_Snap.m_LocalClientId);
        if(!pLocalChar)
                return;
        CCharacter *pDummyChar = nullptr;
        if(PredictDummy())
                pDummyChar = m_PredictedWorld.GetCharacterById(m_aLocalIds[!g_Config.m_ClDummy]);

        bool RealPredTick = false;
        // predict

        int FastInputTicks = 0;
	// Manual future input does not describe WFly's paired hook/hammer commands.
	// Do not render speculative manual movement ahead of the actual bot inputs.
	FastInputTicks = (ManualFastInputAmount() + 19) / 20;

	int FinalTickRegular = Client()->PredGameTick(g_Config.m_ClDummy); // The vanilla final tick disregarding fast input

	int FinalTickSelf = FinalTickRegular + FastInputTicks; // the final tick for just our local tee
	int FinalTickOthers = FinalTickSelf; // the final tick for all other tees
	if(g_Config.m_TcFastInput && !g_Config.m_TcFastInputOthers)
		FinalTickOthers = FinalTickSelf - FastInputTicks;

	int LocalTee = g_Config.m_ClDummy ^ m_IsDummySwapping;
        int DummyTee = LocalTee ^ 1;

        for(int Tick = Client()->GameTick(g_Config.m_ClDummy) + 1; Tick <= FinalTickSelf; Tick++)
        {
                // fetch the previous characters
                if(Tick == FinalTickSelf)
                {
                        m_PrevPredictedWorld.CopyWorld(&m_PredictedWorld);
                        m_PredictedPrevChar = pLocalChar->GetCore();
                        m_aClients[m_Snap.m_LocalClientId].m_PrevPredicted = pLocalChar->GetCore();
                }
                if(Tick == FinalTickOthers)
                {
                        for(int i = 0; i < MAX_CLIENTS; i++)
                                if(CCharacter *pChar = m_PredictedWorld.GetCharacterById(i))
                                        m_aClients[i].m_PrevPredicted = pChar->GetCore();
                }

                if(Tick == Client()->PredGameTick(g_Config.m_ClDummy))
                {
                        m_PredictedPrevChar = pLocalChar->GetCore();
                        m_aClients[m_Snap.m_LocalClientId].m_PrevPredicted = pLocalChar->GetCore();

                        if(pDummyChar)
                                m_aClients[m_aLocalIds[!g_Config.m_ClDummy]].m_PrevPredicted = pDummyChar->GetCore();
                }

                if(Tick == FinalTickRegular)
                        m_PrevRegularPredictedWorld.CopyWorldClean(&m_PredictedWorld);

                // optionally allow some movement in freeze by not predicting freeze the last one to two ticks
                if(g_Config.m_ClPredictFreeze == 2 && Client()->PredGameTick(g_Config.m_ClDummy) - 1 - Client()->PredGameTick(g_Config.m_ClDummy) % 2 <= Tick)
                        pLocalChar->m_CanMoveInFreeze = true;

                // apply inputs and tick
                CNetObj_PlayerInput *pInputData = (CNetObj_PlayerInput *)Client()->GetInput(Tick, m_IsDummySwapping);
                CNetObj_PlayerInput *pDummyInputData = !pDummyChar ? nullptr : (CNetObj_PlayerInput *)Client()->GetInput(Tick, m_IsDummySwapping ^ 1);
                CNetObj_PlayerInput DummyFastInput{};
                bool DummyFirst = pInputData && pDummyInputData && pDummyChar->GetCid() < pLocalChar->GetCid();

                if((g_Config.m_TcFastInput || g_Config.m_ClMioNoDummyDelay) && Tick > FinalTickRegular)
                {
                        pInputData = &m_Controls.m_aFastInput[LocalTee];
                        if(GetDummyFastInput(DummyFastInput, pDummyInputData, pDummyChar, LocalTee, DummyTee))
                                pDummyInputData = &DummyFastInput;
                }

                if(g_Config.m_ClMioNoDummyDelay && pDummyChar && Tick >= FinalTickRegular &&
                   GetDummyFastInput(DummyFastInput, pDummyInputData, pDummyChar, LocalTee, DummyTee)) pDummyInputData = &DummyFastInput;

                // TClient
                // Disable predicted events during fastinput over-run prediction ticks because they are not real
                // This has to be before direct input because physics happens in there
                bool TempPredEventState = m_PredictedWorld.m_WorldConfig.m_PredictEvents;
                if(Tick > FinalTickRegular)
                        m_PredictedWorld.m_WorldConfig.m_PredictEvents = false;

                if(DummyFirst)
                        pDummyChar->OnDirectInput(pDummyInputData);
                if(pInputData)
                        pLocalChar->OnDirectInput(pInputData);
                if(pDummyInputData && !DummyFirst)
                        pDummyChar->OnDirectInput(pDummyInputData);

                ApplyPreInputs(Tick, true, m_PredictedWorld);

                m_PredictedWorld.m_GameTick = Tick;
                if(pInputData)
                        pLocalChar->OnPredictedInput(pInputData);
                if(pDummyInputData)
                        pDummyChar->OnPredictedInput(pDummyInputData);

                ApplyPreInputs(Tick, false, m_PredictedWorld);

                m_PredictedWorld.Tick();

                // TClient
                m_PredictedWorld.m_WorldConfig.m_PredictEvents = TempPredEventState;

                // fetch the current characters
                if(Tick == FinalTickSelf)
                {
                        m_PredictedChar = pLocalChar->GetCore();
                        m_aClients[m_Snap.m_LocalClientId].m_Predicted = pLocalChar->GetCore();
                }
                if(Tick == FinalTickOthers)
                {
                        for(int i = 0; i < MAX_CLIENTS; i++)
                                if(CCharacter *pChar = m_PredictedWorld.GetCharacterById(i))
                                        m_aClients[i].m_Predicted = pChar->GetCore();
                }
                if(Tick == FinalTickRegular)
                {
                        for(int i = 0; i < MAX_CLIENTS; i++)
                                if(CCharacter *pChar = m_PredictedWorld.GetCharacterById(i))
                                        m_aClients[i].m_RegularPredicted = pChar->GetCore();
                }

                if(Tick == Client()->PredGameTick(g_Config.m_ClDummy))
                {
                        m_PredictedChar = pLocalChar->GetCore();
                        m_aClients[m_Snap.m_LocalClientId].m_Predicted = pLocalChar->GetCore();

                        if(pDummyChar)
                                m_aClients[m_aLocalIds[!g_Config.m_ClDummy]].m_Predicted = pDummyChar->GetCore();
                }

                for(int i = 0; i < MAX_CLIENTS; i++)
                        if(CCharacter *pChar = m_PredictedWorld.GetCharacterById(i))
                        {
                                m_aClients[i].m_aPredPos[Tick % 200] = pChar->Core()->m_Pos;
                                m_aClients[i].m_aPredTick[Tick % 200] = Tick;
                        }

                // check if we want to trigger effects
                if(Tick > m_aLastNewPredictedTick[Dummy] && (Tick <= FinalTickRegular))
                {
                        m_aLastNewPredictedTick[Dummy] = Tick;
                        m_NewPredictedTick = true;
                        RealPredTick = true;
                        vec2 Pos = pLocalChar->Core()->m_Pos;
                        int Events = pLocalChar->Core()->m_TriggeredEvents;

                        if(g_Config.m_ClPredict && !m_SuppressEvents && !m_MioRender.PracticeActive())
                                if(Events & COREEVENT_AIR_JUMP)
                                        m_Effects.AirJump(Pos, 1.0f, 1.0f);
                        if(g_Config.m_SndGame && !m_SuppressEvents && !m_MioRender.PracticeActive())
                        {
                                if(Events & COREEVENT_GROUND_JUMP)
                                        m_Sounds.PlayAndRecord(CSounds::CHN_WORLD, SOUND_PLAYER_JUMP, 1.0f, Pos);
                                if(Events & COREEVENT_HOOK_ATTACH_GROUND)
                                        m_Sounds.PlayAndRecord(CSounds::CHN_WORLD, SOUND_HOOK_ATTACH_GROUND, 1.0f, Pos);
                                if(Events & COREEVENT_HOOK_HIT_NOHOOK)
                                        m_Sounds.PlayAndRecord(CSounds::CHN_WORLD, SOUND_HOOK_NOATTACH, 1.0f, Pos);
                                if(Events & COREEVENT_HOOK_ATTACH_PLAYER)
                                {
                                        m_PredictedWorld.CreatePredictedSound(Pos, SOUND_HOOK_ATTACH_PLAYER, pLocalChar->GetCid());
                                }
                        }
                }

                // check if we want to trigger predicted airjump for dummy
                if(AntiPingPlayers() && pDummyChar && Tick > m_aLastNewPredictedTick[!Dummy])
                {
                        m_aLastNewPredictedTick[!Dummy] = Tick;
                        vec2 Pos = pDummyChar->Core()->m_Pos;
                        int Events = pDummyChar->Core()->m_TriggeredEvents;
                        if(g_Config.m_ClPredict && !m_SuppressEvents && !m_MioRender.PracticeActive())
                                if(Events & COREEVENT_AIR_JUMP)
                                        m_Effects.AirJump(Pos, 1.0f, 1.0f);
                }

                if(Tick <= FinalTickRegular)
                        HandlePredictedEvents(Tick);

                if(Tick == FinalTickRegular)
                        m_RegularPredictedWorld.CopyWorldClean(&m_PredictedWorld);
        }

        if(FastInputTicks > 0)
        {
                m_PredictedWorld.CopyWorld(&m_RegularPredictedWorld);
                // m_PrevPredictedWorld.CopyWorld(&m_PrevRegularPredictedWorld); // not sure if this is worth performance cost, it seems to not matter
        }

        if(g_Config.m_TcRemoveAnti)
        {
                m_ExtraPredictedWorld.CopyWorldClean(&m_PredictedWorld);

                // Remove other tees to reduce lag and because they aren't really important in this case
                for(int i = 0; i < MAX_CLIENTS; i++)
                        if(i != m_Snap.m_LocalClientId)
                                if(CCharacter *pDelChar = m_ExtraPredictedWorld.GetCharacterById(i))
                                        pDelChar->Destroy();

                CCharacter *pExtraChar = m_ExtraPredictedWorld.GetCharacterById(m_Snap.m_LocalClientId);
                if(pExtraChar)
                {
                        bool Unfrozen = false;
                        bool Frozen = false;
                        for(int i = 0; i < g_Config.m_TcUnfreezeLagDelayTicks; i++)
                        {
                                if(!pExtraChar)
                                        continue;

                                if(Frozen && pExtraChar->m_AliveAccumulation > 0)
                                        Unfrozen = true;

                                if(pExtraChar->m_AliveAccumulation < 0)
                                        Frozen = true;

                                if(!Unfrozen)
                                {
                                        m_ExtraPredictedWorld.m_GameTick++;
                                        m_ExtraPredictedWorld.Tick();
                                }
                                else
                                {
                                        pExtraChar->m_AliveAccumulation = std::max(pExtraChar->m_AliveAccumulation, 1);
                                        pExtraChar->m_AliveAccumulation = std::min(pExtraChar->m_AliveAccumulation + 1, g_Config.m_TcUnfreezeLagDelayTicks);
                                }
                        }
                }
        }

        // detect mispredictions of other players and make corrections smoother when possible
        if(g_Config.m_ClAntiPingSmooth &&
                Predict() && AntiPingPlayers() &&
                m_NewTick && m_PredictedTick >= MIN_TICK &&
                absolute(m_PredictedTick - Client()->PredGameTick(g_Config.m_ClDummy)) <= 1 &&
                absolute(Client()->GameTick(g_Config.m_ClDummy) - Client()->PrevGameTick(g_Config.m_ClDummy)) <= 2)
        {
                int PredTime = std::clamp(Client()->GetPredictionTime(), 0, 800);
                float SmoothPace = 4 - 1.5f * PredTime / 800.f; // smoothing pace (a lower value will make the smoothing quicker)
                int64_t Len = 1000 * PredTime * SmoothPace;

                for(int i = 0; i < MAX_CLIENTS; i++)
                {
                        if(!m_Snap.m_aCharacters[i].m_Active || i == m_Snap.m_LocalClientId || !m_aLastActive[i])
                                continue;
                        vec2 NewPos = m_aClients[i].m_Predicted.m_Pos;
                        vec2 PredErr = (m_aLastPos[i] - NewPos) / (float)minimum(Client()->GetPredictionTime(), 200);
                        if(in_range(length(PredErr), 0.05f, 5.f))
                        {
                                vec2 PredPos = mix(m_aClients[i].m_PrevPredicted.m_Pos, m_aClients[i].m_Predicted.m_Pos, Client()->PredIntraGameTick(g_Config.m_ClDummy));
                                vec2 CurPos = mix(
                                        vec2(m_Snap.m_aCharacters[i].m_Prev.m_X, m_Snap.m_aCharacters[i].m_Prev.m_Y),
                                        vec2(m_Snap.m_aCharacters[i].m_Cur.m_X, m_Snap.m_aCharacters[i].m_Cur.m_Y),
                                        Client()->IntraGameTick(g_Config.m_ClDummy));
                                vec2 RenderDiff = PredPos - aBeforeRender[i];
                                vec2 PredDiff = PredPos - CurPos;

                                float aMixAmount[2];
                                for(int j = 0; j < 2; j++)
                                {
                                        aMixAmount[j] = 1.0f;
                                        if(absolute(PredErr[j]) > 0.05f)
                                        {
                                                aMixAmount[j] = 0.0f;
                                                if(absolute(RenderDiff[j]) > 0.01f)
                                                {
                                                        aMixAmount[j] = 1.f - std::clamp(RenderDiff[j] / PredDiff[j], 0.f, 1.f);
                                                        aMixAmount[j] = 1.f - std::pow(1.f - aMixAmount[j], 1 / 1.2f);
                                                }
                                        }
                                        int64_t TimePassed = time_get() - m_aClients[i].m_aSmoothStart[j];
                                        if(in_range(TimePassed, (int64_t)0, Len - 1))
                                                aMixAmount[j] = minimum(aMixAmount[j], (float)(TimePassed / (double)Len));
                                }
                                for(int j = 0; j < 2; j++)
                                        if(absolute(RenderDiff[j]) < 0.01f && absolute(PredDiff[j]) < 0.01f && absolute(m_aClients[i].m_PrevPredicted.m_Pos[j] - m_aClients[i].m_Predicted.m_Pos[j]) < 0.01f && aMixAmount[j] > aMixAmount[j ^ 1])
                                                aMixAmount[j] = aMixAmount[j ^ 1];
                                for(int j = 0; j < 2; j++)
                                {
                                        int64_t Remaining = minimum((1.f - aMixAmount[j]) * Len, minimum(time_freq() * 0.700f, (1.f - aMixAmount[j ^ 1]) * Len + time_freq() * 0.300f)); // don't smooth for longer than 700ms, or more than 300ms longer along one axis than the other axis
                                        int64_t Start = time_get() - (Len - Remaining);
                                        if(!in_range(Start + Len, m_aClients[i].m_aSmoothStart[j], m_aClients[i].m_aSmoothStart[j] + Len))
                                        {
                                                m_aClients[i].m_aSmoothStart[j] = Start;
                                                m_aClients[i].m_aSmoothLen[j] = Len;
                                        }
                                }
                        }
                }
        }

        // TClient
        // New antiping smoothing
        CCharacter *pSmoothLocalChar = m_PredSmoothingWorld.GetCharacterById(m_Snap.m_LocalClientId);
        if(g_Config.m_TcAntiPingImproved &&
                Predict() && AntiPingPlayers() &&
                pSmoothLocalChar &&
                RealPredTick && m_PredictedTick >= MIN_TICK)
        {
                int PredTime = std::clamp(Client()->GetPredictionTime(), 0, 8000); // Milliseconds for some reason?? TODO: Use more precision
                const int PredEndTick = FinalTickRegular;
                const int SmoothTick = PredEndTick;

                // Nightmare: in order to get 100% accurate comparison to detect mispredictions we must
                // tick the PREVIOUS predicted world with our CURRENT predicted inputs
                CCharacter *pSmoothDummyChar = 0;
                CCharacter *pPredDummyChar = 0;
                if(PredictDummy())
                {
                        pSmoothDummyChar = m_PredSmoothingWorld.GetCharacterById(m_aLocalIds[!g_Config.m_ClDummy]);
                        pPredDummyChar = m_PredictedWorld.GetCharacterById(m_aLocalIds[!g_Config.m_ClDummy]);
                }
                CNetObj_PlayerInput *pInputData = m_PredictedWorld.GetCharacterById(m_Snap.m_LocalClientId)->LatestInput();
                CNetObj_PlayerInput *pDummyInputData = !pPredDummyChar ? 0 : m_PredictedWorld.GetCharacterById(m_aLocalIds[!g_Config.m_ClDummy])->LatestInput();
                bool DummyFirst = pSmoothLocalChar && pSmoothDummyChar && pSmoothDummyChar->GetCid() < pSmoothLocalChar->GetCid();

                if(DummyFirst && pSmoothDummyChar && pDummyInputData)
                        pSmoothDummyChar->OnDirectInput(pDummyInputData);

                if(pInputData && pSmoothLocalChar)
                        pSmoothLocalChar->OnDirectInput(pInputData);

                if(!DummyFirst && pSmoothDummyChar && pDummyInputData)
                        pSmoothDummyChar->OnDirectInput(pDummyInputData);

                ApplyPreInputs(SmoothTick, true, m_PredSmoothingWorld);
                m_PredSmoothingWorld.m_GameTick = SmoothTick;

                if(pInputData && pSmoothLocalChar)
                        pSmoothLocalChar->OnPredictedInput(pInputData);

                if(pDummyInputData && pSmoothDummyChar)
                        pSmoothDummyChar->OnPredictedInput(pDummyInputData);
                ApplyPreInputs(SmoothTick, false, m_PredSmoothingWorld);
                m_PredSmoothingWorld.Tick();

                for(int i = 0; i < MAX_CLIENTS; i++)
                {
                        if(!m_Snap.m_aCharacters[i].m_Active || !m_aLastActive[i])
                        {
                                m_aClients[i].m_ValidAntipingSmooth = false;
                                continue;
                        }

                        if(i == m_aLocalIds[!g_Config.m_ClDummy] || i == m_Snap.m_LocalClientId)
                        {
                                m_aClients[i].m_PrevImprovedPredPos = m_aClients[i].m_PrevPredicted.m_Pos;
                                m_aClients[i].m_ImprovedPredPos = m_aClients[i].m_Predicted.m_Pos;
                                continue;
                        }

                        CCharacter *pChar = m_PredSmoothingWorld.GetCharacterById(i);
                        if(!pChar)
                                continue;

                        vec2 PredPos = m_aClients[i].m_RegularPredicted.m_Pos;

                        vec2 PrevPredPos = pChar->GetCore().m_Pos;

                        // Cursed hack to get the game tick consistently
                        int GameTick = Client()->GameTick(g_Config.m_ClDummy) + (int)Client()->IntraGameTick(g_Config.m_ClDummy);
                        static int s_PrevGameTick = 0;
                        if(s_PrevGameTick == GameTick)
                                GameTick++;
                        s_PrevGameTick = Client()->GameTick(g_Config.m_ClDummy) + (int)Client()->IntraGameTick(g_Config.m_ClDummy);

                        vec2 ServerPos = m_aClients[i].m_aPredPos[GameTick % 200];
                        vec2 PrevServerPos = m_aClients[i].m_aPredPos[(GameTick - 1) % 200];

                        vec2 PredDir = normalize(PredPos - ServerPos);
                        vec2 LastDir = normalize(PrevPredPos - ServerPos);

                        vec2 MaxPos = vec2(0, 0);
                        vec2 MinPos = vec2(0, 0);
                        bool FoundBoundingBox = false;
                        // Get a bounding box for our final prediction position to minimize going through walls
                        for(int Tick = GameTick - 1; Tick <= PredEndTick; Tick++)
                        {
                                if(m_aClients[i].m_aPredTick[Tick % 200] != Tick)
                                        continue;
                                vec2 Pos = m_aClients[i].m_aPredPos[Tick % 200];
                                if(!FoundBoundingBox)
                                {
                                        MaxPos = Pos;
                                        MinPos = Pos;
                                        FoundBoundingBox = true;
                                }
                                else
                                {
                                        MaxPos.x = std::max(Pos.x, MaxPos.x);
                                        MaxPos.y = std::max(Pos.y, MaxPos.y);
                                        MinPos.x = std::min(Pos.x, MinPos.x);
                                        MinPos.y = std::min(Pos.y, MinPos.y);
                                }
                        }
                        int PredStartTick = GameTick;
                        int HistoryStartTick = PredStartTick - (PredEndTick - PredStartTick);
                        HistoryStartTick = std::max(1, HistoryStartTick);
                        vec2 HistoryVector = vec2(0, 0);
                        float HistoryDistance = 0.0f;
                        int HistoryCount = 0;
                        // Find the average history vector
                        for(int Tick = HistoryStartTick; Tick <= PredStartTick; Tick++)
                        {
                                if(m_aClients[i].m_aPredTick[Tick % 200] != Tick || m_aClients[i].m_aPredTick[(Tick - 1) % 200] != Tick - 1)
                                        continue;
                                vec2 DirVector = m_aClients[i].m_aPredPos[Tick % 200] - m_aClients[i].m_aPredPos[(Tick - 1) % 200];
                                HistoryVector += DirVector;
                                HistoryDistance += length(DirVector);
                                HistoryCount++;
                        }

                        bool ValidRecentPositions = m_aClients[i].m_aPredTick[GameTick % 200] == GameTick && m_aClients[i].m_aPredTick[(GameTick - 1) % 200] == GameTick - 1;
                        // Not enough history data
                        if(!ValidRecentPositions || !FoundBoundingBox || HistoryCount == 0 || /*HistoryDistance <= 0.0f ||*/ GameTick <= 0)
                        {
                                m_aClients[i].m_PrevImprovedPredPos = PrevPredPos;
                                m_aClients[i].m_ImprovedPredPos = PredPos;
                                continue;
                        }

                        HistoryVector = HistoryVector / HistoryCount;
                        HistoryVector = normalize(HistoryVector);
                        float Variance = 0.0f;
                        // Find the variance over the history window
                        if(length(HistoryVector) > 0.0f)
                        {
                                for(int Tick = HistoryStartTick; Tick <= PredStartTick; Tick++)
                                {
                                        if(m_aClients[i].m_aPredTick[Tick % 200] != Tick || m_aClients[i].m_aPredTick[(Tick - 1) % 200] != Tick - 1)
                                                continue;
                                        vec2 DirVector = m_aClients[i].m_aPredPos[Tick % 200] - m_aClients[i].m_aPredPos[(Tick - 1) % 200];
                                        vec2 Diff = normalize(DirVector) - HistoryVector;
                                        Variance += dot(Diff, Diff);
                                }
                                Variance /= HistoryCount;
                        }
                        else
                        {
                                Variance = 0.0f;
                        }
                        float Sigma = 1.5f; // Can be adjusted
                        float SigmaScale = length(PredPos - ServerPos) / HistoryDistance;
                        if(SigmaScale > 0)
                                Sigma /= SigmaScale;
                        float TrustFactor = std::max(0.0f, 1.0f - (std::sqrt(Variance) / Sigma));
                        vec2 TrustedVector = HistoryVector;

                        // Detect mispredictions
                        float Confidence = 1.0f;
                        if(PredDir == vec2(0, 0))
                                Confidence = 1.0f;
                        else
                        {
                                Confidence = std::max(0.0f, dot(LastDir, PredDir));
                                Confidence = std::pow(Confidence, 4.0f); // Can be adjusted
                        }
                        float Uncertainty = 1.0f - Confidence;
                        float TickDuration = (float)1000 / (float)Client()->GameTickSpeed();

                        // Manage uncertainty value
                        float PredTimeScale = (float)g_Config.m_TcAntiPingUncertaintyScale / 100.0f;
                        float TickSize = TickDuration / ((float)PredTime * PredTimeScale); // 20ms / PredTime
                        float PrevConfidence = 1.0f - m_aClients[i].m_Uncertainty;
                        float NewConfidence = PrevConfidence - Uncertainty + TickSize;
                        float MinConfidence = g_Config.m_TcAntiPingNegativeBuffer ? -1.0f : 0.0f;
                        NewConfidence = std::clamp(NewConfidence, MinConfidence, 1.0f); // A certain about of "negative buffer" is allowed
                        m_aClients[i].m_Uncertainty = 1.0f - NewConfidence;
                        NewConfidence = std::max(0.0f, NewConfidence);

                        // Decompose prediction vector into 2 components based on the trusted vector
                        vec2 PredVector = PredPos - ServerPos;
                        vec2 Forward = normalize(TrustedVector);
                        float DotPf = std::max(0.0f, dot(normalize(PredVector), Forward));
                        vec2 ConfidenceParallel = Forward * DotPf * length(PredVector);
                        if(DotPf == 0.0f)
                                ConfidenceParallel = vec2(0, 0);
                        vec2 ConfidencePerp = PredVector - ConfidenceParallel;

                        if(!g_Config.m_TcAntiPingStableDirection)
                                TrustFactor = 0.0f;

                        vec2 ConfidenceVector = ConfidenceParallel * std::max(TrustFactor, NewConfidence) + ConfidencePerp * NewConfidence;

                        // Minor safe guard against insane predictions
                        if(length(ConfidenceVector) > HistoryDistance)
                                ConfidenceVector = mix(normalize(ConfidenceVector) * HistoryDistance, ConfidenceVector, NewConfidence);

                        vec2 ConfidencePos = ServerPos + ConfidenceVector;

                        // Clamp final position to bounding box
                        ConfidencePos.x = std::clamp(ConfidencePos.x, MinPos.x, MaxPos.x);
                        ConfidencePos.y = std::clamp(ConfidencePos.y, MinPos.y, MaxPos.y);

                        m_aClients[i].m_PrevImprovedPredPos = m_aClients[i].m_ImprovedPredPos;
                        m_aClients[i].m_ImprovedPredPos = ConfidencePos;
                        if(distance(ServerPos, PrevServerPos) > 600.0f || distance(m_aClients[i].m_PrevImprovedPredPos, m_aClients[i].m_ImprovedPredPos) > 600.0f)
                        {
                                m_aClients[i].m_PrevImprovedPredPos = m_aClients[i].m_ImprovedPredPos;
                        }
                        m_aClients[i].m_ValidAntipingSmooth = true;
                }
        }
        // Copy the current pred world so on the next tick we have the "previous" pred world to advance and test against
        if(m_NewPredictedTick && g_Config.m_TcAntiPingImproved)
                m_PredSmoothingWorld.CopyWorldClean(&m_RegularPredictedWorld);

        for(int i = 0; i < MAX_CLIENTS; i++)
        {
                if(m_Snap.m_aCharacters[i].m_Active)
                {
                        if(m_NewPredictedTick)
                        {
                                m_aLastPos[i] = m_aClients[i].m_Predicted.m_Pos;
                                m_aLastActive[i] = true;
                        }
                }
                else
                        m_aLastActive[i] = false;
        }

        if(g_Config.m_Debug && g_Config.m_ClPredict && FastInputTicks == 0 && m_PredictedTick == Client()->PredGameTick(g_Config.m_ClDummy))
        {
                CNetObj_CharacterCore Before = {0}, Now = {0}, BeforePrev = {0}, NowPrev = {0};
                BeforeChar.Write(&Before);
                BeforePrevChar.Write(&BeforePrev);
                m_PredictedChar.Write(&Now);
                m_PredictedPrevChar.Write(&NowPrev);

                if(mem_comp(&Before, &Now, sizeof(CNetObj_CharacterCore)) != 0)
                {
                        Console()->Print(IConsole::OUTPUT_LEVEL_DEBUG, "client", "prediction error");
                        for(unsigned i = 0; i < sizeof(CNetObj_CharacterCore) / sizeof(int); i++)
                                if(((int *)&Before)[i] != ((int *)&Now)[i])
                                {
                                        char aBuf[256];
                                        str_format(aBuf, sizeof(aBuf), "        %d %d %d (%d %d)", i, ((int *)&Before)[i], ((int *)&Now)[i], ((int *)&BeforePrev)[i], ((int *)&NowPrev)[i]);
                                        Console()->Print(IConsole::OUTPUT_LEVEL_DEBUG, "client", aBuf);
                                }
                }
        }

	for(int Role = 0; Role < 2; ++Role)
		if(aFlyCompare[Role])
		{
			const int Id = m_aLocalIds[g_Config.m_ClDummy ^ Role];
			if(Id < 0 || m_aClients[Id].m_aPredTick[FlyCompareTick % 200] != FlyCompareTick)
				continue;
			const vec2 Correction = aFlyBefore[Role] - m_aClients[Id].m_aPredPos[FlyCompareTick % 200];
			const float Error = length(Correction);
			const int Conn = g_Config.m_ClDummy ^ Role;
			// Ease reconciliation errors, never normal movement. The
			// controller continues using the exact physical world.
			if(m_aFlyRenderId[Conn] == Id && Error < 256.f)
			{
				m_aFlyRenderOffset[Conn] += Correction;
				const float Offset = length(m_aFlyRenderOffset[Conn]);
				if(Offset > 128.f)
					m_aFlyRenderOffset[Conn] *= 128.f / Offset;
			}
			else
				m_aFlyRenderOffset[Conn] = vec2(0, 0);
			m_aFlyRenderId[Conn] = Id;
			if(g_Config.m_Debug && Error > 8.f)
			{
				char aBuf[160];
				str_format(aBuf, sizeof(aBuf), "correction role=%d tick=%d delta=%.1f,%.1f", Role, FlyCompareTick, Correction.x, Correction.y);
				Console()->Print(IConsole::OUTPUT_LEVEL_STANDARD, "mio/wfly", aBuf);
			}
			++m_aFlyCorrectionSamples[Role];
			m_aFlyCorrectionSum[Role] += Error;
			m_aFlyCorrectionMax[Role] = std::max(m_aFlyCorrectionMax[Role], Error);
		}
	m_PredictedTick = FinalTickRegular;

	if(m_NewPredictedTick)
		m_Ghost.OnNewPredictedSnapshot();
}

void CGameClient::OnActivateEditor()
{
        OnRelease();
}

CGameClient::CClientStats::CClientStats()
{
        Reset();
}

void CGameClient::CClientStats::Reset()
{
        m_JoinTick = 0;
        m_IngameTicks = 0;
        m_Active = false;

        std::fill(std::begin(m_aFragsWith), std::end(m_aFragsWith), 0);
        std::fill(std::begin(m_aDeathsFrom), std::end(m_aDeathsFrom), 0);
        m_Frags = 0;
        m_Deaths = 0;
        m_Suicides = 0;
        m_BestSpree = 0;
        m_CurrentSpree = 0;

        m_FlagGrabs = 0;
        m_FlagCaptures = 0;
}

void CGameClient::CClientData::UpdateSkinInfo()
{
        const CSkinDescriptor SkinDescriptor = ToSkinDescriptor();
        if(SkinDescriptor.m_Flags == 0)
        {
                return;
        }

        if(m_pSkinInfo) m_pSkinInfo->RestoreMioIdentity();
        const auto &&ApplySkinProperties = [&]() {
                m_pSkinInfo->m_MioLocalIdentity = ClientId()>=0 &&
                    (ClientId()==m_pGameClient->m_aLocalIds[0] || ClientId()==m_pGameClient->m_aLocalIds[1]);
                if(SkinDescriptor.m_Flags & CSkinDescriptor::FLAG_SIX)
                {
                        m_pSkinInfo->TeeRenderInfo().ApplyColors(m_UseCustomColor, m_ColorBody, m_ColorFeet);
                }
                if(SkinDescriptor.m_Flags & CSkinDescriptor::FLAG_SEVEN)
                {
                        for(int Dummy = 0; Dummy < NUM_DUMMIES; Dummy++)
                        {
                                const CClientData::CSixup &SixupData = m_aSixup[Dummy];
                                CTeeRenderInfo::CSixup &SixupSkinInfo = m_pSkinInfo->TeeRenderInfo().m_aSixup[Dummy];
                                for(int Part = 0; Part < protocol7::NUM_SKINPARTS; Part++)
                                {
                                        m_pGameClient->m_Skins7.ApplyColorTo(SixupSkinInfo, SixupData.m_aUseCustomColors[Part], SixupData.m_aSkinPartColors[Part], Part);
                                }
                                UpdateSkin7HatSprite(Dummy);
                                UpdateSkin7BotDecoration(Dummy);
                        }
                }
                m_pSkinInfo->TeeRenderInfo().m_Size = 64.0f;
                m_pGameClient->ApplyMioNameProtectSkin(m_pSkinInfo);
        };

        if(m_pSkinInfo == nullptr)
        {
                CTeeRenderInfo TeeRenderInfo;
                m_pSkinInfo = m_pGameClient->CreateManagedTeeRenderInfo(TeeRenderInfo, SkinDescriptor);
                m_pSkinInfo->SetRefreshCallback([&]() { UpdateRenderInfo(); });
                ApplySkinProperties();
                m_pSkinInfo->m_RefreshCallback();
        }
        else if(m_pSkinInfo->SkinDescriptor() != SkinDescriptor)
        {
                m_pSkinInfo->m_SkinDescriptor = SkinDescriptor;
                m_pGameClient->RefreshSkin(m_pSkinInfo);
                m_pSkinInfo->RestoreMioIdentity();
                ApplySkinProperties();
                m_pSkinInfo->m_RefreshCallback();
        }
        else
        {
                ApplySkinProperties();
                m_pSkinInfo->m_RefreshCallback();
        }
}

void CGameClient::CClientData::UpdateRenderInfo()
{
        m_RenderInfo = m_pSkinInfo->TeeRenderInfo();

        // force team colors
        if(m_pGameClient->IsTeamPlay())
        {
                m_RenderInfo.m_CustomColoredSkin = true;
                for(auto &Sixup : m_RenderInfo.m_aSixup)
                {
                        std::fill(std::begin(Sixup.m_aUseCustomColors), std::end(Sixup.m_aUseCustomColors), true);
                }

                if(m_Team >= TEAM_RED && m_Team <= TEAM_BLUE)
                {
                        const int aTeamColors[2] = {65461, 10223541};
                        m_RenderInfo.m_ColorBody = color_cast<ColorRGBA>(ColorHSLA(aTeamColors[m_Team]));
                        m_RenderInfo.m_ColorFeet = color_cast<ColorRGBA>(ColorHSLA(aTeamColors[m_Team]));

                        // 0.7
                        for(auto &Sixup : m_RenderInfo.m_aSixup)
                        {
                                const ColorRGBA aTeamColorsSixup[2] = {
                                        ColorRGBA(0.753f, 0.318f, 0.318f, 1.0f),
                                        ColorRGBA(0.318f, 0.471f, 0.753f, 1.0f)};
                                const ColorRGBA aMarkingColorsSixup[2] = {
                                        ColorRGBA(0.824f, 0.345f, 0.345f, 1.0f),
                                        ColorRGBA(0.345f, 0.514f, 0.824f, 1.0f)};
                                float MarkingAlpha = Sixup.m_aColors[protocol7::SKINPART_MARKING].a;
                                for(auto &Color : Sixup.m_aColors)
                                {
                                        Color = aTeamColorsSixup[m_Team];
                                }
                                if(MarkingAlpha > 0.1f)
                                {
                                        Sixup.m_aColors[protocol7::SKINPART_MARKING] = aMarkingColorsSixup[m_Team];
                                }
                        }
                }
                else
                {
                        m_RenderInfo.m_ColorBody = color_cast<ColorRGBA>(ColorHSLA(12829350));
                        m_RenderInfo.m_ColorFeet = color_cast<ColorRGBA>(ColorHSLA(12829350));
                        for(auto &Sixup : m_RenderInfo.m_aSixup)
                        {
                                for(auto &Color : Sixup.m_aColors)
                                {
                                        Color = color_cast<ColorRGBA>(ColorHSLA(12829350));
                                }
                        }
                }
        }
}

void CGameClient::CClientData::Reset()
{
        m_UseCustomColor = 0;
        m_ColorBody = 0;
        m_ColorFeet = 0;

        m_aName[0] = '\0';
        m_aClan[0] = '\0';
        m_Country = -1;
        str_copy(m_aSkinName, "default");

        m_Team = 0;
        m_Emoticon = 0;
        m_EmoticonStartFraction = 0;
        m_EmoticonStartTick = -1;

        m_Solo = false;
        m_Jetpack = false;
        m_CollisionDisabled = false;
        m_EndlessHook = false;
        m_EndlessJump = false;
        m_HammerHitDisabled = false;
        m_GrenadeHitDisabled = false;
        m_LaserHitDisabled = false;
        m_ShotgunHitDisabled = false;
        m_HookHitDisabled = false;
        m_Super = false;
        m_Invincible = false;
        m_HasTelegunGun = false;
        m_HasTelegunGrenade = false;
        m_HasTelegunLaser = false;
        m_FreezeEnd = 0;
        m_DeepFrozen = false;
        m_LiveFrozen = false;

        m_Predicted.Reset();
        m_PrevPredicted.Reset();

        // TClient
        m_RegularPredicted.Reset();

        if(m_pSkinInfo != nullptr)
        {
                // Make sure other `shared_ptr`s to this skin info will not use the refresh callback that refers to this reset client data
                m_pSkinInfo->SetRefreshCallback(nullptr);
                m_pSkinInfo = nullptr;
        }
        m_RenderInfo.Reset();

        m_Angle = 0.0f;
        m_Active = false;
        m_ChatIgnore = false;
        m_EmoticonIgnore = false;
        m_Friend = false;
        m_Foe = false;

        m_AuthLevel = AUTHED_NO;
        m_Afk = false;
        m_Paused = false;
        m_Spec = false;

        std::fill(std::begin(m_aSwitchStates), std::end(m_aSwitchStates), 0);

        m_Snapped.m_Tick = -1;
        m_Evolved.m_Tick = -1;

        for(auto &PreInput : m_aPreInputs)
        {
                PreInput.m_IntendedTick = -1;
        }

        m_RenderCur.m_Tick = -1;
        m_RenderPrev.m_Tick = -1;
        m_RenderPos = vec2(0.0f, 0.0f);
        m_IsPredicted = false;
        m_IsPredictedLocal = false;
        std::fill(std::begin(m_aSmoothStart), std::end(m_aSmoothStart), 0);
        std::fill(std::begin(m_aSmoothLen), std::end(m_aSmoothLen), 0);
        std::fill(std::begin(m_aPredPos), std::end(m_aPredPos), vec2(0.0f, 0.0f));
        std::fill(std::begin(m_aPredTick), std::end(m_aPredTick), 0);
        m_SpecCharPresent = false;
        m_SpecChar = vec2(0.0f, 0.0f);

        for(auto &Info : m_aSixup)
                Info.Reset();
}

CSkinDescriptor CGameClient::CClientData::ToSkinDescriptor() const
{
        CSkinDescriptor SkinDescriptor;

        CTranslationContext::CClientData &TranslatedClient = m_pGameClient->m_pClient->m_TranslationContext.m_aClients[ClientId()];
        if(m_Active && !TranslatedClient.m_Active)
        {
                SkinDescriptor.m_Flags |= CSkinDescriptor::FLAG_SIX;
                str_copy(SkinDescriptor.m_aSkinName, m_aSkinName);
        }
        else if(TranslatedClient.m_Active)
        {
                SkinDescriptor.m_Flags |= CSkinDescriptor::FLAG_SEVEN;
                for(int Dummy = 0; Dummy < NUM_DUMMIES; Dummy++)
                {
                        for(int Part = 0; Part < protocol7::NUM_SKINPARTS; Part++)
                        {
                                str_copy(SkinDescriptor.m_aSixup[Dummy].m_aaSkinPartNames[Part], m_aSixup[Dummy].m_aaSkinPartNames[Part]);
                        }
                        SkinDescriptor.m_aSixup[Dummy].m_XmasHat = time_season() == ETimeSeason::XMAS;
                        SkinDescriptor.m_aSixup[Dummy].m_BotDecoration = (TranslatedClient.m_PlayerFlags7 & protocol7::PLAYERFLAG_BOT) != 0;
                }
        }

        return SkinDescriptor;
}

void CGameClient::CClientData::CSixup::Reset()
{
        for(int i = 0; i < protocol7::NUM_SKINPARTS; ++i)
        {
                m_aaSkinPartNames[i][0] = '\0';
                m_aUseCustomColors[i] = 0;
                m_aSkinPartColors[i] = 0;
        }
}

void CGameClient::SendSwitchTeam(int Team) const
{
        CNetMsg_Cl_SetTeam Msg;
        Msg.m_Team = Team;
        Client()->SendPackMsgActive(&Msg, MSGFLAG_VITAL);
}

void CGameClient::SendStartInfo7(bool Dummy)
{
        protocol7::CNetMsg_Cl_StartInfo Msg;
        Msg.m_pName = Dummy ? Client()->DummyName() : Client()->PlayerName();
        Msg.m_pClan = Dummy ? Config()->m_ClDummyClan : Config()->m_PlayerClan;
        Msg.m_Country = Dummy ? Config()->m_ClDummyCountry : Config()->m_PlayerCountry;
        for(int p = 0; p < protocol7::NUM_SKINPARTS; p++)
        {
                Msg.m_apSkinPartNames[p] = CSkins7::ms_apSkinVariables[(int)Dummy][p];
                Msg.m_aUseCustomColors[p] = *CSkins7::ms_apUCCVariables[(int)Dummy][p];
                Msg.m_aSkinPartColors[p] = *CSkins7::ms_apColorVariables[(int)Dummy][p];
        }
        Msg.m_aSkinPartColors[protocol7::SKINPART_BODY] = MioClientMarkedColor(Msg.m_aSkinPartColors[protocol7::SKINPART_BODY], true);
        Msg.m_aSkinPartColors[protocol7::SKINPART_FEET] = MioClientMarkedColor(Msg.m_aSkinPartColors[protocol7::SKINPART_FEET], false);
        CMsgPacker Packer(&Msg, false, true);
        if(Msg.Pack(&Packer))
                return;
        Client()->SendMsg((int)Dummy, &Packer, MSGFLAG_VITAL | MSGFLAG_FLUSH);
        m_aCheckInfo[(int)Dummy] = -1;
}

void CGameClient::SendSkinChange7(bool Dummy)
{
        protocol7::CNetMsg_Cl_SkinChange Msg;
        for(int p = 0; p < protocol7::NUM_SKINPARTS; p++)
        {
                Msg.m_apSkinPartNames[p] = CSkins7::ms_apSkinVariables[(int)Dummy][p];
                Msg.m_aUseCustomColors[p] = *CSkins7::ms_apUCCVariables[(int)Dummy][p];
                Msg.m_aSkinPartColors[p] = *CSkins7::ms_apColorVariables[(int)Dummy][p];
        }
        if(!Dummy && g_Config.m_ClMioSkinFlicker)
        {
            const auto &Skins = m_Skins7.GetSkins();
            if(g_Config.m_ClMioSkinFlickerMode != 1 && !Skins.empty())
            {
                const auto &Skin = Skins[m_MioFlickerStep % Skins.size()];
                for(int p = 0; p < protocol7::NUM_SKINPARTS; ++p)
                {
                    Msg.m_apSkinPartNames[p] = Skin.m_apParts[p]->m_aName;
                    Msg.m_aUseCustomColors[p] = Skin.m_aUseCustomColors[p];
                    Msg.m_aSkinPartColors[p] = Skin.m_aPartColors[p];
                }
            }
            if(g_Config.m_ClMioSkinFlickerMode != 0)
                for(int p = 0; p < protocol7::NUM_SKINPARTS; ++p)
                {
                    Msg.m_aUseCustomColors[p] = 1;
                    Msg.m_aSkinPartColors[p] = (((m_MioFlickerStep * 37 + p * 19) % 256) << 16) | 0xff80;
                }
        }
        Msg.m_aSkinPartColors[protocol7::SKINPART_BODY] = MioClientMarkedColor(Msg.m_aSkinPartColors[protocol7::SKINPART_BODY], true);
        Msg.m_aSkinPartColors[protocol7::SKINPART_FEET] = MioClientMarkedColor(Msg.m_aSkinPartColors[protocol7::SKINPART_FEET], false);
        CMsgPacker Packer(&Msg, false, true);
        if(Msg.Pack(&Packer))
                return;
        Client()->SendMsg((int)Dummy, &Packer, MSGFLAG_VITAL | MSGFLAG_FLUSH);
        m_aCheckInfo[(int)Dummy] = Client()->GameTickSpeed();
}

bool CGameClient::GotWantedSkin7(bool Dummy)
{
        // validate the wanted skinparts before comparison
        // because the skin parts we compare against are also validated
        // otherwise it tries to resend the skin info when the eyes are set to "negative"
        // in team based modes
        char aSkinParts[protocol7::NUM_SKINPARTS][protocol7::MAX_SKIN_ARRAY_SIZE];
        char *apSkinPartsPtr[protocol7::NUM_SKINPARTS];
        int aUCCVars[protocol7::NUM_SKINPARTS];
        int aColorVars[protocol7::NUM_SKINPARTS];
        for(int SkinPart = 0; SkinPart < protocol7::NUM_SKINPARTS; SkinPart++)
        {
                str_copy(aSkinParts[SkinPart], CSkins7::ms_apSkinVariables[(int)Dummy][SkinPart], protocol7::MAX_SKIN_ARRAY_SIZE);
                apSkinPartsPtr[SkinPart] = aSkinParts[SkinPart];
                aUCCVars[SkinPart] = *CSkins7::ms_apUCCVariables[(int)Dummy][SkinPart];
                aColorVars[SkinPart] = *CSkins7::ms_apColorVariables[(int)Dummy][SkinPart];
        }
        aColorVars[protocol7::SKINPART_BODY] = MioClientMarkedColor(aColorVars[protocol7::SKINPART_BODY], true);
        aColorVars[protocol7::SKINPART_FEET] = MioClientMarkedColor(aColorVars[protocol7::SKINPART_FEET], false);
        m_Skins7.ValidateSkinParts(apSkinPartsPtr, aUCCVars, aColorVars, m_pClient->m_TranslationContext.m_GameFlags);

        for(int SkinPart = 0; SkinPart < protocol7::NUM_SKINPARTS; SkinPart++)
        {
                if(str_comp(m_aClients[m_aLocalIds[(int)Dummy]].m_aSixup[g_Config.m_ClDummy].m_aaSkinPartNames[SkinPart], apSkinPartsPtr[SkinPart]))
                        return false;
                if(m_aClients[m_aLocalIds[(int)Dummy]].m_aSixup[g_Config.m_ClDummy].m_aUseCustomColors[SkinPart] != aUCCVars[SkinPart])
                        return false;
                if(m_aClients[m_aLocalIds[(int)Dummy]].m_aSixup[g_Config.m_ClDummy].m_aSkinPartColors[SkinPart] != aColorVars[SkinPart])
                        return false;
        }

        // TODO: add name change ddnet extension to 0.7 protocol
        // if(str_comp(m_aClients[m_aLocalIds[(int)Dummy]].m_aName, Dummy ? Client()->DummyName() : Client()->PlayerName()))
        //      return false;
        // if(str_comp(m_aClients[m_aLocalIds[(int)Dummy]].m_aClan, Dummy ? g_Config.m_ClDummyClan : g_Config.m_PlayerClan))
        //      return false;
        // if(m_aClients[m_aLocalIds[(int)Dummy]].m_Country != (Dummy ? g_Config.m_ClDummyCountry : g_Config.m_PlayerCountry))
        //      return false;

        return true;
}

int CGameClient::MioClientMarkedColor(int Color, bool BodyColor)
{
	// Always advertise the client through public appearance bits, without external telemetry.

	// Encode the marker only in low HSL bits, keeping the visible color effectively unchanged.
	constexpr int MarkerMask = 0x030703;
	constexpr int BodyMarker = 0x020501;
        constexpr int FeetMarker = 0x010302;
        return (Color & ~MarkerMask) | (BodyColor ? BodyMarker : FeetMarker);
}

void CGameClient::SendInfo(bool Start)
{
        if(m_pClient->IsSixup())
        {
                if(Start)
                        SendStartInfo7(false);
                else
                        SendSkinChange7(false);
                return;
        }
        if(Start)
        {
                CNetMsg_Cl_StartInfo Msg;
                Msg.m_pName = Client()->PlayerName();
                Msg.m_pClan = g_Config.m_PlayerClan;
                Msg.m_Country = g_Config.m_PlayerCountry;
                Msg.m_pSkin = g_Config.m_ClPlayerSkin;
                Msg.m_UseCustomColor = g_Config.m_ClPlayerUseCustomColor;
                Msg.m_ColorBody = MioClientMarkedColor(g_Config.m_ClPlayerColorBody, true);
                Msg.m_ColorFeet = MioClientMarkedColor(g_Config.m_ClPlayerColorFeet, false);
                if(g_Config.m_ClMioSkinFlicker)
                {
                    static const char *const Skins[]={"default","bluekitty","cammo","coala","redstripe","twinbop"};
                    if(g_Config.m_ClMioSkinFlickerMode != 1) Msg.m_pSkin = Skins[m_MioFlickerStep % std::size(Skins)];
                    if(g_Config.m_ClMioSkinFlickerMode != 0)
                    {
                        Msg.m_UseCustomColor = 1;
                        Msg.m_ColorBody = MioClientMarkedColor(((m_MioFlickerStep * 37 % 256) << 16) | 0xff80, true);
                        Msg.m_ColorFeet = MioClientMarkedColor((((m_MioFlickerStep * 37 + 96) % 256) << 16) | 0xff80, false);
                    }
                }
                CMsgPacker Packer(&Msg);
                Msg.Pack(&Packer);
                Client()->SendMsg(IClient::CONN_MAIN, &Packer, MSGFLAG_VITAL | MSGFLAG_FLUSH);
                m_aCheckInfo[0] = -1;
        }
        else
        {
                CNetMsg_Cl_ChangeInfo Msg;
                Msg.m_pName = Client()->PlayerName();
                Msg.m_pClan = g_Config.m_PlayerClan;
                Msg.m_Country = g_Config.m_PlayerCountry;
                Msg.m_pSkin = g_Config.m_ClPlayerSkin;
                Msg.m_UseCustomColor = g_Config.m_ClPlayerUseCustomColor;
                Msg.m_ColorBody = MioClientMarkedColor(g_Config.m_ClPlayerColorBody, true);
                Msg.m_ColorFeet = MioClientMarkedColor(g_Config.m_ClPlayerColorFeet, false);
                if(g_Config.m_ClMioSkinFlicker)
                {
                    static const char *const Skins[]={"default","bluekitty","cammo","coala","redstripe","twinbop"};
                    if(g_Config.m_ClMioSkinFlickerMode != 1) Msg.m_pSkin = Skins[m_MioFlickerStep % std::size(Skins)];
                    if(g_Config.m_ClMioSkinFlickerMode != 0)
                    {
                        Msg.m_UseCustomColor = 1;
                        Msg.m_ColorBody = MioClientMarkedColor(((m_MioFlickerStep * 37 % 256) << 16) | 0xff80, true);
                        Msg.m_ColorFeet = MioClientMarkedColor((((m_MioFlickerStep * 37 + 96) % 256) << 16) | 0xff80, false);
                    }
                }
                CMsgPacker Packer(&Msg);
                Msg.Pack(&Packer);
                Client()->SendMsg(IClient::CONN_MAIN, &Packer, MSGFLAG_VITAL);
                m_aCheckInfo[0] = Client()->GameTickSpeed();
        }
}

void CGameClient::SendDummyInfo(bool Start)
{
        if(m_pClient->IsSixup())
        {
                if(Start)
                        SendStartInfo7(true);
                else
                        SendSkinChange7(true);
                return;
        }
        if(Start)
        {
                CNetMsg_Cl_StartInfo Msg;
                Msg.m_pName = Client()->DummyName();
                Msg.m_pClan = g_Config.m_ClDummyClan;
                Msg.m_Country = g_Config.m_ClDummyCountry;
                Msg.m_pSkin = g_Config.m_ClDummySkin;
                Msg.m_UseCustomColor = g_Config.m_ClDummyUseCustomColor;
                Msg.m_ColorBody = MioClientMarkedColor(g_Config.m_ClDummyColorBody, true);
                Msg.m_ColorFeet = MioClientMarkedColor(g_Config.m_ClDummyColorFeet, false);
                CMsgPacker Packer(&Msg);
                Msg.Pack(&Packer);
                Client()->SendMsg(IClient::CONN_DUMMY, &Packer, MSGFLAG_VITAL);
                m_aCheckInfo[1] = -1;
        }
        else
        {
                CNetMsg_Cl_ChangeInfo Msg;
                Msg.m_pName = Client()->DummyName();
                Msg.m_pClan = g_Config.m_ClDummyClan;
                Msg.m_Country = g_Config.m_ClDummyCountry;
                Msg.m_pSkin = g_Config.m_ClDummySkin;
                Msg.m_UseCustomColor = g_Config.m_ClDummyUseCustomColor;
                Msg.m_ColorBody = MioClientMarkedColor(g_Config.m_ClDummyColorBody, true);
                Msg.m_ColorFeet = MioClientMarkedColor(g_Config.m_ClDummyColorFeet, false);
                CMsgPacker Packer(&Msg);
                Msg.Pack(&Packer);
                Client()->SendMsg(IClient::CONN_DUMMY, &Packer, MSGFLAG_VITAL);
                m_aCheckInfo[1] = Client()->GameTickSpeed();
        }
}

void CGameClient::SendKill() const
{
        CNetMsg_Cl_Kill Msg;
        Client()->SendPackMsgActive(&Msg, MSGFLAG_VITAL);

        if(g_Config.m_ClDummyCopyMoves)
        {
                CMsgPacker MsgP(NETMSGTYPE_CL_KILL, false);
                Client()->SendMsg(!g_Config.m_ClDummy, &MsgP, MSGFLAG_VITAL);
        }
}

void CGameClient::SendReadyChange7()
{
        if(!Client()->IsSixup())
        {
                Console()->Print(IConsole::OUTPUT_LEVEL_STANDARD, "client", "Error you have to be connected to a 0.7 server to use ready_change");
                return;
        }
        protocol7::CNetMsg_Cl_ReadyChange Msg;
        Client()->SendPackMsgActive(&Msg, MSGFLAG_VITAL, true);
}

void CGameClient::ConTeam(IConsole::IResult *pResult, void *pUserData)
{
        ((CGameClient *)pUserData)->SendSwitchTeam(pResult->GetInteger(0));
}

void CGameClient::ConKill(IConsole::IResult *pResult, void *pUserData)
{
        ((CGameClient *)pUserData)->SendKill();
}

void CGameClient::ConReadyChange7(IConsole::IResult *pResult, void *pUserData)
{
        CGameClient *pClient = static_cast<CGameClient *>(pUserData);
        if(pClient->Client()->State() == IClient::STATE_ONLINE)
                pClient->SendReadyChange7();
}

void CGameClient::ConZzFentBotPlan(IConsole::IResult *pResult, void *pUserData)
{
        CGameClient *pClient = static_cast<CGameClient *>(pUserData);
        if(!pClient->m_Snap.m_pLocalCharacter)
                return;
        if(!pClient->m_FentBotHasWaypoint)
                return;
        const int LocalId = pClient->m_Snap.m_LocalClientId;
        pClient->FentBotInvalidatePlan();
        pClient->FentBotUpdatePlan(LocalId, g_Config.m_ClDummy);
}

void CGameClient::ConZzFentBotExportDataset(IConsole::IResult *pResult, void *pUserData)
{
        CGameClient *pClient = static_cast<CGameClient *>(pUserData);
        if(!pClient->m_Snap.m_pLocalCharacter)
                return;
        if(!pClient->m_FentBotHasWaypoint)
                return;

        const int Episodes = pResult->NumArguments() > 0 ? std::clamp(pResult->GetInteger(0), 1, 10000) : 64;
        const int Steps = pResult->NumArguments() > 1 ? std::clamp(pResult->GetInteger(1), 1, 20000) : 800;
        const char *pFilenameArg = pResult->NumArguments() > 2 ? pResult->GetString(2) : "";

        if(!pClient->Storage()->CreateFolder("fentbot", IStorage::TYPE_SAVE) ||
                !pClient->Storage()->CreateFolder("fentbot/general", IStorage::TYPE_SAVE) ||
                !pClient->Storage()->CreateFolder("fentbot/saveplr", IStorage::TYPE_SAVE) ||
                !pClient->Storage()->CreateFolder("fentbot/waypoints", IStorage::TYPE_SAVE) ||
                !pClient->Storage()->CreateFolder("fentbot/blocktricks", IStorage::TYPE_SAVE) ||
                !pClient->Storage()->CreateFolder("fentbot/savedin10sec", IStorage::TYPE_SAVE))
        {
                pClient->Console()->Print(IConsole::OUTPUT_LEVEL_STANDARD, "fentbot", "Failed to create fentbot folder");
                return;
        }

        char aFilename[IO_MAX_PATH_LENGTH];
        if(pFilenameArg && pFilenameArg[0] != '\0')
        {
                if(str_endswith_nocase(pFilenameArg, ".jsonl"))
                        str_format(aFilename, sizeof(aFilename), "fentbot/%s", pFilenameArg);
                else
                        str_format(aFilename, sizeof(aFilename), "fentbot/%s.jsonl", pFilenameArg);
        }
        else
        {
                SHA256_DIGEST Sha256 = pClient->Map()->Sha256();
                char aSha256[SHA256_MAXSTRSIZE];
                sha256_str(Sha256, aSha256, sizeof(aSha256));
                char aTimestamp[32];
                str_timestamp_format(aTimestamp, sizeof(aTimestamp), TimestampFormat::NOSPACE);
                str_format(aFilename, sizeof(aFilename), "fentbot/%s_%s_%s.jsonl", pClient->Map()->BaseName(), aTimestamp, aSha256);
        }

        IOHANDLE Handle = pClient->Storage()->OpenFile(aFilename, IOFLAG_WRITE, IStorage::TYPE_SAVE);
        if(!Handle)
        {
                pClient->Console()->Print(IConsole::OUTPUT_LEVEL_STANDARD, "fentbot", "Failed to open dataset file");
                return;
        }

        const int LocalId = pClient->m_Snap.m_LocalClientId;
        const int DummyIndex = g_Config.m_ClDummy;
        const int NowTick = pClient->Client()->GameTick(DummyIndex);
        const int Horizon = std::clamp(g_Config.m_ClZzFentBotHorizonTicks, 8, 80);
        const float HookLen = (float)pClient->m_aTuning[DummyIndex].m_HookLength;

        auto IsFreezeTile = [&](int Tile) {
                return Tile == TILE_FREEZE || Tile == TILE_DFREEZE || Tile == TILE_LFREEZE;
        };
        auto IsFreezeAt = [&](const vec2 &Pos) {
                const int PureIndex = pClient->Collision()->GetPureMapIndex(Pos);
                if(PureIndex < 0)
                        return false;
                const int Tile = pClient->Collision()->GetTileIndex(PureIndex);
                const int FTile = pClient->Collision()->GetFrontTileIndex(PureIndex);
                return IsFreezeTile(Tile) || IsFreezeTile(FTile);
        };

        struct SCandidate
        {
                int m_Direction;
                bool m_Jump;
                bool m_Hook;
                vec2 m_Aim;
        };
        static const vec2 s_aAimCands[] = {
                vec2(0.0f, -1.0f),
                normalize(vec2(-0.4f, -1.0f)),
                normalize(vec2(0.4f, -1.0f)),
                vec2(-1.0f, 0.0f),
                vec2(1.0f, 0.0f),
        };
        auto EncodeAction = [&](const SCandidate &Cand) -> int {
                int AimIndex = 0;
                for(int i = 0; i < (int)std::size(s_aAimCands); i++)
                {
                        if(distance(Cand.m_Aim, s_aAimCands[i]) < 0.0001f)
                        {
                                AimIndex = i;
                                break;
                        }
                }
                const int DirIndex = Cand.m_Direction + 1;
                return (((DirIndex * 2 + (Cand.m_Jump ? 1 : 0)) * 2 + (Cand.m_Hook ? 1 : 0)) * (int)std::size(s_aAimCands)) + AimIndex;
        };

        int Written = 0;
        for(int Ep = 0; Ep < Episodes; Ep++)
        {
                CGameWorld SimWorld;
                SimWorld.CopyWorldClean(&pClient->m_RegularPredictedWorld);
                SimWorld.m_GameTick = NowTick;
                CCharacter *pChar = SimWorld.GetCharacterById(LocalId);
                if(!pChar)
                        continue;

                pClient->FentBotInvalidatePlan();
                pClient->FentBotUpdatePlan(LocalId, DummyIndex);
                const vec2 Goal = pClient->m_FentBotHasSubgoal ? pClient->m_FentBotSubgoal : pClient->m_FentBotWaypoint;

                for(int Step = 0; Step < Steps; Step++)
                {
                        const vec2 Pos0 = pChar->Core()->m_Pos;
                        const vec2 Vel0 = pChar->Core()->m_Vel;
                        if(IsFreezeAt(Pos0))
                                break;
                        if(distance(Pos0, Goal) < 32.0f)
                                break;

                        SCandidate Best{};
                        float BestScore = -1e18f;
                        bool Found = false;

                        for(int DirCand = -1; DirCand <= 1; DirCand++)
                        {
                                for(int JumpCand = 0; JumpCand <= 1; JumpCand++)
                                {
                                        for(int HookCand = 0; HookCand <= 1; HookCand++)
                                        {
                                                for(const vec2 &AimCand : s_aAimCands)
                                                {
                                                        SCandidate Cand;
                                                        Cand.m_Direction = DirCand;
                                                        Cand.m_Jump = JumpCand != 0;
                                                        Cand.m_Hook = HookCand != 0;
                                                        Cand.m_Aim = AimCand;

                                                        CGameWorld Roll;
                                                        Roll.CopyWorldClean(&SimWorld);
                                                        Roll.m_GameTick = SimWorld.m_GameTick;
                                                        CCharacter *pRollChar = Roll.GetCharacterById(LocalId);
                                                        if(!pRollChar)
                                                                continue;

                                                        CNetObj_PlayerInput In{};
                                                        In.m_Direction = Cand.m_Direction;
                                                        In.m_TargetX = (int)round_to_int(Cand.m_Aim.x * 1000.0f);
                                                        In.m_TargetY = (int)round_to_int(Cand.m_Aim.y * 1000.0f);
                                                        if(!In.m_TargetX && !In.m_TargetY)
                                                                In.m_TargetY = -1;
                                                        In.m_Hook = Cand.m_Hook ? 1 : 0;
                                                        if(Cand.m_Jump)
                                                                In.m_Jump = (In.m_Jump + 2) | 1;

                                                        float Score = 0.0f;
                                                        if(Cand.m_Hook)
                                                        {
                                                                vec2 HitPos;
                                                                int TeleNr = 0;
                                                                const int Hit = pClient->Collision()->IntersectLineTeleHook(Pos0, Pos0 + Cand.m_Aim * HookLen, &HitPos, nullptr, &TeleNr);
                                                                if(Hit == 0 || Hit == TILE_NOHOOK || Hit == TILE_TELEINHOOK)
                                                                        Score -= 1000.0f;
                                                                else
                                                                        Score += 0.25f;
                                                        }
                                                        if(Cand.m_Direction == 0)
                                                                Score -= 0.01f;
                                                        if(Cand.m_Jump)
                                                                Score -= 0.02f;

                                                        vec2 PrevPos = pRollChar->Core()->m_Pos;
                                                        for(int t = 1; t <= Horizon; t++)
                                                        {
                                                                pRollChar->OnPredictedInput(&In);
                                                                Roll.Tick();
                                                                const vec2 P = pRollChar->Core()->m_Pos;
                                                                if(IsFreezeAt(P))
                                                                {
                                                                        Score -= 10000.0f;
                                                                        break;
                                                                }
                                                                const float D0 = distance(PrevPos, Goal);
                                                                const float D1 = distance(P, Goal);
                                                                Score += (D0 - D1);
                                                                PrevPos = P;
                                                        }

                                                        if(!Found || Score > BestScore)
                                                        {
                                                                Found = true;
                                                                BestScore = Score;
                                                                Best = Cand;
                                                        }
                                                }
                                        }
                                }
                        }

                        if(!Found)
                                break;

                        CNetObj_PlayerInput Act{};
                        Act.m_Direction = Best.m_Direction;
                        Act.m_TargetX = (int)round_to_int(Best.m_Aim.x * 1000.0f);
                        Act.m_TargetY = (int)round_to_int(Best.m_Aim.y * 1000.0f);
                        if(!Act.m_TargetX && !Act.m_TargetY)
                                Act.m_TargetY = -1;
                        Act.m_Hook = Best.m_Hook ? 1 : 0;
                        if(Best.m_Jump)
                                Act.m_Jump = (Act.m_Jump + 2) | 1;

                        pChar->OnPredictedInput(&Act);
                        SimWorld.Tick();
                        const vec2 Pos1 = pChar->Core()->m_Pos;
                        const vec2 Vel1 = pChar->Core()->m_Vel;
                        const float D0 = distance(Pos0, Goal);
                        const float D1 = distance(Pos1, Goal);
                        float Reward = (D0 - D1);
                        bool Done = false;
                        if(IsFreezeAt(Pos1))
                        {
                                Reward -= 100.0f;
                                Done = true;
                        }
                        if(distance(Pos1, Goal) < 32.0f)
                        {
                                Reward += 25.0f;
                                Done = true;
                        }

                        char aLine[1024];
                        const int ActionId = EncodeAction(Best);
                        str_format(aLine, sizeof(aLine),
                                "{\"x\":%.3f,\"y\":%.3f,\"vx\":%.3f,\"vy\":%.3f,\"gx\":%.3f,\"gy\":%.3f,\"a\":%d,\"r\":%.6f,\"nx\":%.3f,\"ny\":%.3f,\"nvx\":%.3f,\"nvy\":%.3f,\"d\":%d}\n",
                                Pos0.x, Pos0.y, Vel0.x, Vel0.y, Goal.x, Goal.y, ActionId, Reward, Pos1.x, Pos1.y, Vel1.x, Vel1.y, Done ? 1 : 0);
                        io_write(Handle, aLine, str_length(aLine));
                        Written++;
                        if(Done)
                                break;
                }
        }

        io_close(Handle);
        char aMsg[256];
        str_format(aMsg, sizeof(aMsg), "Written %d transitions to %s", Written, aFilename);
        pClient->Console()->Print(IConsole::OUTPUT_LEVEL_STANDARD, "fentbot", aMsg);
}

static void FentBotMakeUniqueDatasetFilename(CGameClient *pClient, const char *pFolder, const char *pMap, const char *pTag, char *pOut, int OutSize)
{
        char aTimestamp[32];
        str_timestamp_format(aTimestamp, sizeof(aTimestamp), TimestampFormat::NOSPACE);
        char aTag[64];
        aTag[0] = 0;
        if(pTag && pTag[0])
        {
                int k = 0;
                for(int i = 0; pTag[i] && k + 1 < (int)sizeof(aTag); i++)
                {
                        char c = pTag[i];
                        if(c == '/' || c == '\\' || c == ':' || c == '*')
                                c = '_';
                        aTag[k++] = c;
                }
                aTag[k] = 0;
        }

        char aBase[IO_MAX_PATH_LENGTH];
        if(aTag[0])
                str_format(aBase, sizeof(aBase), "%s/%s_%s_%s.bin", pFolder, pMap, aTag, aTimestamp);
        else
                str_format(aBase, sizeof(aBase), "%s/%s_%s.bin", pFolder, pMap, aTimestamp);

        str_copy(pOut, aBase, OutSize);
        if(!pClient->Storage()->FileExists(pOut, IStorage::TYPE_SAVE))
                return;

        for(int n = 1; n < 10000; n++)
        {
                if(aTag[0])
                        str_format(pOut, OutSize, "%s/%s_%s_%s_%d.bin", pFolder, pMap, aTag, aTimestamp, n);
                else
                        str_format(pOut, OutSize, "%s/%s_%s_%d.bin", pFolder, pMap, aTimestamp, n);
                if(!pClient->Storage()->FileExists(pOut, IStorage::TYPE_SAVE))
                        return;
        }
}

void CGameClient::ConZzFentBotRecordStart(IConsole::IResult *pResult, void *pUserData)
{
        CGameClient *pClient = static_cast<CGameClient *>(pUserData);
        const char *pFilenameArg = pResult->NumArguments() > 0 ? pResult->GetString(0) : "";
        if(pClient->m_FentBotRecordActive)
        {
                pClient->Console()->Print(IConsole::OUTPUT_LEVEL_STANDARD, "fentbot", "Recording already active");
                return;
        }
        if(!pClient->m_Snap.m_pLocalCharacter)
        {
                pClient->Console()->Print(IConsole::OUTPUT_LEVEL_STANDARD, "fentbot", "Not in game");
                return;
        }
        if(!pClient->Storage()->CreateFolder("fentbot", IStorage::TYPE_SAVE) || !pClient->Storage()->CreateFolder("fentbot/general", IStorage::TYPE_SAVE) || !pClient->Storage()->CreateFolder("fentbot/waypoints", IStorage::TYPE_SAVE))
        {
                pClient->Console()->Print(IConsole::OUTPUT_LEVEL_STANDARD, "fentbot", "Failed to create fentbot dataset folders");
                return;
        }

        char aFilename[IO_MAX_PATH_LENGTH];
        if(pFilenameArg && pFilenameArg[0])
        {
                if(str_endswith_nocase(pFilenameArg, ".bin"))
                        str_format(aFilename, sizeof(aFilename), "fentbot/general/%s", pFilenameArg);
                else
                        str_format(aFilename, sizeof(aFilename), "fentbot/general/%s.bin", pFilenameArg);
                if(pClient->Storage()->FileExists(aFilename, IStorage::TYPE_SAVE))
                {
                        char aMsg[512];
                        str_format(aMsg, sizeof(aMsg), "Record file already exists: %s", aFilename);
                        pClient->Console()->Print(IConsole::OUTPUT_LEVEL_STANDARD, "fentbot", aMsg);
                        return;
                }
        }
        else
        {
                const char *pFolder = pClient->m_FentBotHasWaypoint ? "fentbot/waypoints" : "fentbot/general";
                FentBotMakeUniqueDatasetFilename(pClient, pFolder, pClient->Map()->BaseName(), nullptr, aFilename, sizeof(aFilename));
        }

        IOHANDLE Handle = pClient->Storage()->OpenFile(aFilename, IOFLAG_WRITE, IStorage::TYPE_SAVE);
        if(!Handle)
        {
                char aMsg[512];
                str_format(aMsg, sizeof(aMsg), "Failed to open record file: %s", aFilename);
                pClient->Console()->Print(IConsole::OUTPUT_LEVEL_STANDARD, "fentbot", aMsg);
                return;
        }

        // Binary BC dataset:
        // char magic[8] = "FENTBC01"
        // int32 version = 1
        // int32 obs_dim
        // int32 actions
        io_write(Handle, "FENTBC01", 8);
        int Version = 1;
        io_write(Handle, &Version, (int)sizeof(Version));
        int ObsDim = FENTBOT_OBS_DIM;
        io_write(Handle, &ObsDim, (int)sizeof(ObsDim));
        int Actions = FENTBOT_ACTIONS;
        io_write(Handle, &Actions, (int)sizeof(Actions));

        pClient->m_FentBotRecordHandle = Handle;
        pClient->m_FentBotRecordActive = true;
        pClient->m_FentBotRecordWritten = 0;
        {
                char aMsg[512];
                str_format(aMsg, sizeof(aMsg), "Recording started: %s", aFilename);
                pClient->Console()->Print(IConsole::OUTPUT_LEVEL_STANDARD, "fentbot", aMsg);
        }
}

void CGameClient::ConZzFentBotRecordStop(IConsole::IResult *pResult, void *pUserData)
{
        CGameClient *pClient = static_cast<CGameClient *>(pUserData);
        (void)pResult;
        if(!pClient->m_FentBotRecordActive)
        {
                pClient->Console()->Print(IConsole::OUTPUT_LEVEL_STANDARD, "fentbot", "Recording is not active");
                return;
        }
        if(pClient->m_FentBotRecordHandle)
                io_close(pClient->m_FentBotRecordHandle);
        pClient->m_FentBotRecordHandle = 0;
        pClient->m_FentBotRecordActive = false;
        char aMsg[256];
        str_format(aMsg, sizeof(aMsg), "Recording stopped (samples=%llu)", (unsigned long long)pClient->m_FentBotRecordWritten);
        pClient->Console()->Print(IConsole::OUTPUT_LEVEL_STANDARD, "fentbot", aMsg);
}

void CGameClient::ConZzFentBotClipStart(IConsole::IResult *pResult, void *pUserData)
{
        CGameClient *pClient = static_cast<CGameClient *>(pUserData);
        const char *pTag = pResult->NumArguments() > 0 ? pResult->GetString(0) : "";
        if(pClient->m_FentBotClipActive)
        {
                pClient->Console()->Print(IConsole::OUTPUT_LEVEL_STANDARD, "fentbot", "Clip recording already active");
                return;
        }
        if(!pClient->m_Snap.m_pLocalCharacter)
        {
                pClient->Console()->Print(IConsole::OUTPUT_LEVEL_STANDARD, "fentbot", "Not in game");
                return;
        }
        if(!pClient->Storage()->CreateFolder("fentbot", IStorage::TYPE_SAVE) || !pClient->Storage()->CreateFolder("fentbot/blocktricks", IStorage::TYPE_SAVE))
        {
                pClient->Console()->Print(IConsole::OUTPUT_LEVEL_STANDARD, "fentbot", "Failed to create fentbot/blocktricks folder");
                return;
        }

        char aFilename[IO_MAX_PATH_LENGTH];
        FentBotMakeUniqueDatasetFilename(pClient, "fentbot/blocktricks", pClient->Map()->BaseName(), pTag, aFilename, sizeof(aFilename));

        IOHANDLE Handle = pClient->Storage()->OpenFile(aFilename, IOFLAG_WRITE, IStorage::TYPE_SAVE);
        if(!Handle)
        {
                pClient->Console()->Print(IConsole::OUTPUT_LEVEL_STANDARD, "fentbot", "Failed to open clip record file");
                return;
        }

        io_write(Handle, "FENTBC01", 8);
        int Version = 1;
        io_write(Handle, &Version, (int)sizeof(Version));
        int ObsDim = FENTBOT_OBS_DIM;
        io_write(Handle, &ObsDim, (int)sizeof(ObsDim));
        int Actions = FENTBOT_ACTIONS;
        io_write(Handle, &Actions, (int)sizeof(Actions));

        pClient->m_FentBotClipHandle = Handle;
        pClient->m_FentBotClipActive = true;
        pClient->m_FentBotClipWritten = 0;
        {
                char aMsg[512];
                str_format(aMsg, sizeof(aMsg), "Clip recording started: %s", aFilename);
                pClient->Console()->Print(IConsole::OUTPUT_LEVEL_STANDARD, "fentbot", aMsg);
        }
}

void CGameClient::ConZzFentBotClipStop(IConsole::IResult *pResult, void *pUserData)
{
        CGameClient *pClient = static_cast<CGameClient *>(pUserData);
        (void)pResult;
        if(!pClient->m_FentBotClipActive)
        {
                pClient->Console()->Print(IConsole::OUTPUT_LEVEL_STANDARD, "fentbot", "Clip recording is not active");
                return;
        }
        if(pClient->m_FentBotClipHandle)
                io_close(pClient->m_FentBotClipHandle);
        pClient->m_FentBotClipHandle = 0;
        pClient->m_FentBotClipActive = false;
        char aMsg[256];
        str_format(aMsg, sizeof(aMsg), "Clip recording stopped (samples=%llu)", (unsigned long long)pClient->m_FentBotClipWritten);
        pClient->Console()->Print(IConsole::OUTPUT_LEVEL_STANDARD, "fentbot", aMsg);
}

void CGameClient::ConZzFentBotBcInfer(IConsole::IResult *pResult, void *pUserData)
{
        CGameClient *pClient = static_cast<CGameClient *>(pUserData);
        const int Enable = pResult->GetInteger(0);
        pClient->m_FentBotBcInfer = Enable != 0;
        pClient->Console()->Print(IConsole::OUTPUT_LEVEL_STANDARD, "fentbot", pClient->m_FentBotBcInfer ? "BC infer enabled" : "BC infer disabled");
}

void CGameClient::ConZzFentBotBcTrain(IConsole::IResult *pResult, void *pUserData)
{
        CGameClient *pClient = static_cast<CGameClient *>(pUserData);
        const char *pFile = pResult->GetString(0);
        if(!pFile || pFile[0] == '\0')
                return;
        const int Epochs = pResult->NumArguments() > 1 ? std::clamp(pResult->GetInteger(1), 1, 200) : 10;

        auto TryOpen = [&](const char *pPath, int Type) -> IOHANDLE {
                return pClient->Storage()->OpenFile(pPath, IOFLAG_READ, Type);
        };

        char aTry1[IO_MAX_PATH_LENGTH];
        str_copy(aTry1, pFile);
        char aTry2[IO_MAX_PATH_LENGTH];
        char aTry3[IO_MAX_PATH_LENGTH];
        aTry2[0] = 0;
        aTry3[0] = 0;
        if(str_find(aTry1, "/") == nullptr && str_find(aTry1, "\\") == nullptr)
                str_format(aTry2, sizeof(aTry2), "fentbot/%s", aTry1);
        if(!str_endswith_nocase(aTry1, ".bin"))
                str_format(aTry3, sizeof(aTry3), "%s.bin", aTry1);

        const char *apPaths[4] = {aTry1, aTry2[0] ? aTry2 : nullptr, aTry3[0] ? aTry3 : nullptr, nullptr};
        IOHANDLE Handle = nullptr;
        for(const char *pPath : apPaths)
        {
                if(!pPath)
                        continue;
                Handle = TryOpen(pPath, IStorage::TYPE_SAVE);
                if(!Handle)
                        Handle = TryOpen(pPath, IStorage::TYPE_ALL);
                if(Handle)
                        break;
        }
        if(!Handle)
        {
                char aBase[IO_MAX_PATH_LENGTH];
                pClient->Storage()->GetCompletePath(IStorage::TYPE_SAVE, "", aBase, sizeof(aBase));
                char aMsg[512];
                str_format(aMsg, sizeof(aMsg), "Failed to open BC dataset (save base: %s)", aBase);
                pClient->Console()->Print(IConsole::OUTPUT_LEVEL_STANDARD, "fentbot", aMsg);
                pClient->Console()->Print(IConsole::OUTPUT_LEVEL_STANDARD, "fentbot", "Tried paths:");
                for(const char *pPath : apPaths)
                        if(pPath)
                                pClient->Console()->Print(IConsole::OUTPUT_LEVEL_STANDARD, "fentbot", pPath);
                return;
        }
        char aMagic[8];
        if(io_read(Handle, aMagic, (int)sizeof(aMagic)) != (int)sizeof(aMagic) || mem_comp(aMagic, "FENTBC01", 8) != 0)
        {
                io_close(Handle);
                pClient->Console()->Print(IConsole::OUTPUT_LEVEL_STANDARD, "fentbot", "Invalid BC dataset magic");
                return;
        }
        int Version = 0;
        int ObsDim = 0;
        int Actions = 0;
        if(io_read(Handle, &Version, (int)sizeof(Version)) != (int)sizeof(Version) || Version != 1 ||
                io_read(Handle, &ObsDim, (int)sizeof(ObsDim)) != (int)sizeof(ObsDim) ||
                io_read(Handle, &Actions, (int)sizeof(Actions)) != (int)sizeof(Actions))
        {
                io_close(Handle);
                pClient->Console()->Print(IConsole::OUTPUT_LEVEL_STANDARD, "fentbot", "Invalid BC dataset header");
                return;
        }
        if(ObsDim != FENTBOT_OBS_DIM || Actions != FENTBOT_ACTIONS)
        {
                io_close(Handle);
                pClient->Console()->Print(IConsole::OUTPUT_LEVEL_STANDARD, "fentbot", "BC dataset incompatible with current model");
                return;
        }

        struct SSample
        {
                int m_A;
                std::array<float, FENTBOT_OBS_DIM> m_Obs;
        };
        std::vector<SSample> vSamples;
        vSamples.reserve(200000);
        while(true)
        {
                SSample S;
                if(io_read(Handle, &S.m_A, (int)sizeof(S.m_A)) != (int)sizeof(S.m_A))
                        break;
                if(io_read(Handle, S.m_Obs.data(), (int)(S.m_Obs.size() * sizeof(float))) != (int)(S.m_Obs.size() * sizeof(float)))
                        break;
                if(S.m_A < 0 || S.m_A >= FENTBOT_ACTIONS)
                        continue;
                vSamples.push_back(S);
                if(vSamples.size() >= 200000)
                        break;
        }
        io_close(Handle);
        if(vSamples.empty())
        {
                pClient->Console()->Print(IConsole::OUTPUT_LEVEL_STANDARD, "fentbot", "BC dataset has no samples");
                return;
        }

        // Init model if needed
        if(!pClient->m_FentBotAiModelLoaded)
        {
                std::mt19937 Rng((uint32_t)time_get());
                std::uniform_real_distribution<float> U(-0.02f, 0.02f);
                for(float &v : pClient->m_aFentBotPpoW1) v = U(Rng);
                for(float &v : pClient->m_aFentBotPpoB1) v = 0.0f;
                for(float &v : pClient->m_aFentBotPpoWpi) v = U(Rng);
                for(float &v : pClient->m_aFentBotPpoBpi) v = 0.0f;
                for(float &v : pClient->m_aFentBotPpoWv) v = U(Rng);
                pClient->m_FentBotPpoBv = 0.0f;
                pClient->m_FentBotAiModelLoaded = true;
        }

        std::mt19937 Rng((uint32_t)time_get());
        std::vector<int> vIdx((int)vSamples.size());
        for(int i = 0; i < (int)vIdx.size(); i++)
                vIdx[i] = i;
        const int Batch = 256;
        const float Lr = 1e-3f;

        for(int Ep = 0; Ep < Epochs; Ep++)
        {
                std::shuffle(vIdx.begin(), vIdx.end(), Rng);
                for(int mb0 = 0; mb0 < (int)vIdx.size(); mb0 += Batch)
                {
                        const int mb1 = std::min((int)vIdx.size(), mb0 + Batch);
                        const int Mb = mb1 - mb0;
                        std::array<float, FENTBOT_HIDDEN * FENTBOT_OBS_DIM> gW1{};
                        std::array<float, FENTBOT_HIDDEN> gB1{};
                        std::array<float, FENTBOT_ACTIONS * FENTBOT_HIDDEN> gWpi{};
                        std::array<float, FENTBOT_ACTIONS> gBpi{};

                        for(int it = mb0; it < mb1; it++)
                        {
                                const SSample &S = vSamples[vIdx[it]];
                                float aZ[FENTBOT_HIDDEN];
                                float aH[FENTBOT_HIDDEN];
                                for(int h = 0; h < FENTBOT_HIDDEN; h++)
                                {
                                        float v = pClient->m_aFentBotPpoB1[h];
                                        const int Base = h * FENTBOT_OBS_DIM;
                                        for(int j = 0; j < FENTBOT_OBS_DIM; j++)
                                                v += pClient->m_aFentBotPpoW1[Base + j] * S.m_Obs[j];
                                        aZ[h] = v;
                                        aH[h] = v > 0.0f ? v : 0.0f;
                                }
                                float aLogits[FENTBOT_ACTIONS];
                                for(int a = 0; a < FENTBOT_ACTIONS; a++)
                                {
                                        float q = pClient->m_aFentBotPpoBpi[a];
                                        const int Base = a * FENTBOT_HIDDEN;
                                        for(int h = 0; h < FENTBOT_HIDDEN; h++)
                                                q += pClient->m_aFentBotPpoWpi[Base + h] * aH[h];
                                        aLogits[a] = q;
                                }
                                float M = aLogits[0];
                                for(int a = 1; a < FENTBOT_ACTIONS; a++)
                                        M = std::max(M, aLogits[a]);
                                float Sum = 0.0f;
                                for(int a = 0; a < FENTBOT_ACTIONS; a++)
                                        Sum += expf(aLogits[a] - M);
                                const float LogZ = M + logf(std::max(1e-12f, Sum));
                                float aP[FENTBOT_ACTIONS];
                                for(int a = 0; a < FENTBOT_ACTIONS; a++)
                                        aP[a] = expf(aLogits[a] - LogZ);

                                float aGradLogits[FENTBOT_ACTIONS];
                                for(int a = 0; a < FENTBOT_ACTIONS; a++)
                                {
                                        const float one = (a == S.m_A) ? 1.0f : 0.0f;
                                        aGradLogits[a] = (aP[a] - one);
                                }

                                float aGradH[FENTBOT_HIDDEN] = {0};
                                for(int a = 0; a < FENTBOT_ACTIONS; a++)
                                {
                                        gBpi[a] += aGradLogits[a];
                                        const int Base = a * FENTBOT_HIDDEN;
                                        for(int h = 0; h < FENTBOT_HIDDEN; h++)
                                        {
                                                gWpi[Base + h] += aGradLogits[a] * aH[h];
                                                aGradH[h] += pClient->m_aFentBotPpoWpi[Base + h] * aGradLogits[a];
                                        }
                                }
                                for(int h = 0; h < FENTBOT_HIDDEN; h++)
                                {
                                        const float gz = aZ[h] > 0.0f ? aGradH[h] : 0.0f;
                                        gB1[h] += gz;
                                        const int Base = h * FENTBOT_OBS_DIM;
                                        for(int j = 0; j < FENTBOT_OBS_DIM; j++)
                                                gW1[Base + j] += gz * S.m_Obs[j];
                                }
                        }

                        const float invMb = 1.0f / (float)std::max(1, Mb);
                        for(float &v : gW1) v *= invMb;
                        for(float &v : gB1) v *= invMb;
                        for(float &v : gWpi) v *= invMb;
                        for(float &v : gBpi) v *= invMb;
                        for(size_t k = 0; k < pClient->m_aFentBotPpoW1.size(); k++) pClient->m_aFentBotPpoW1[k] -= Lr * gW1[k];
                        for(size_t k = 0; k < pClient->m_aFentBotPpoB1.size(); k++) pClient->m_aFentBotPpoB1[k] -= Lr * gB1[k];
                        for(size_t k = 0; k < pClient->m_aFentBotPpoWpi.size(); k++) pClient->m_aFentBotPpoWpi[k] -= Lr * gWpi[k];
                        for(size_t k = 0; k < pClient->m_aFentBotPpoBpi.size(); k++) pClient->m_aFentBotPpoBpi[k] -= Lr * gBpi[k];
                }
        }

        char aMsg[256];
        str_format(aMsg, sizeof(aMsg), "BC train done (samples=%d epochs=%d)", (int)vSamples.size(), Epochs);
        pClient->Console()->Print(IConsole::OUTPUT_LEVEL_STANDARD, "fentbot", aMsg);
}

void CGameClient::ConZzFentBotLoadModel(IConsole::IResult *pResult, void *pUserData)
{
        CGameClient *pClient = static_cast<CGameClient *>(pUserData);
        const char *pFile = pResult->GetString(0);
        if(!pFile || pFile[0] == '\0')
                return;

        IOHANDLE Handle = pClient->Storage()->OpenFile(pFile, IOFLAG_READ, IStorage::TYPE_SAVE);
        if(!Handle)
        {
                pClient->Console()->Print(IConsole::OUTPUT_LEVEL_STANDARD, "fentbot", "Failed to open model file");
                pClient->m_FentBotAiModelLoaded = false;
                return;
        }

        // Binary format:
        // char magic[8] = "FENTPPO1" (no null)
        // int32 version = 1
        char aMagic[8];
        if(io_read(Handle, aMagic, sizeof(aMagic)) != (int)sizeof(aMagic) || mem_comp(aMagic, "FENTPPO1", 8) != 0)
        {
                io_close(Handle);
                pClient->Console()->Print(IConsole::OUTPUT_LEVEL_STANDARD, "fentbot", "Invalid model magic");
                pClient->m_FentBotAiModelLoaded = false;
                return;
        }
        int Version = 0;
        if(io_read(Handle, &Version, sizeof(Version)) != (int)sizeof(Version) || Version != 1)
        {
                io_close(Handle);
                pClient->Console()->Print(IConsole::OUTPUT_LEVEL_STANDARD, "fentbot", "Unsupported model version");
                pClient->m_FentBotAiModelLoaded = false;
                return;
        }

        auto ReadExact = [&](void *pDst, int Size) -> bool {
                return io_read(Handle, pDst, Size) == Size;
        };

        if(!ReadExact(pClient->m_aFentBotPpoW1.data(), (int)(pClient->m_aFentBotPpoW1.size() * sizeof(float))) ||
                !ReadExact(pClient->m_aFentBotPpoB1.data(), (int)(pClient->m_aFentBotPpoB1.size() * sizeof(float))) ||
                !ReadExact(pClient->m_aFentBotPpoWpi.data(), (int)(pClient->m_aFentBotPpoWpi.size() * sizeof(float))) ||
                !ReadExact(pClient->m_aFentBotPpoBpi.data(), (int)(pClient->m_aFentBotPpoBpi.size() * sizeof(float))) ||
                !ReadExact(pClient->m_aFentBotPpoWv.data(), (int)(pClient->m_aFentBotPpoWv.size() * sizeof(float))) ||
                !ReadExact(&pClient->m_FentBotPpoBv, (int)sizeof(float)))
        {
                io_close(Handle);
                pClient->Console()->Print(IConsole::OUTPUT_LEVEL_STANDARD, "fentbot", "Failed to read model weights");
                pClient->m_FentBotAiModelLoaded = false;
                return;
        }

        io_close(Handle);
        pClient->m_FentBotAiModelLoaded = true;
        pClient->Console()->Print(IConsole::OUTPUT_LEVEL_STANDARD, "fentbot", "Model loaded");
}

void CGameClient::ConZzFentBotSaveModel(IConsole::IResult *pResult, void *pUserData)
{
        CGameClient *pClient = static_cast<CGameClient *>(pUserData);
        const char *pFile = pResult->GetString(0);
        if(!pFile || pFile[0] == '\0')
                return;
        if(!pClient->m_FentBotAiModelLoaded)
        {
                pClient->Console()->Print(IConsole::OUTPUT_LEVEL_STANDARD, "fentbot", "No model loaded to save");
                return;
        }

        IOHANDLE Handle = pClient->Storage()->OpenFile(pFile, IOFLAG_WRITE, IStorage::TYPE_SAVE);
        if(!Handle)
        {
                pClient->Console()->Print(IConsole::OUTPUT_LEVEL_STANDARD, "fentbot", "Failed to open model file for writing");
                return;
        }

        io_write(Handle, "FENTPPO1", 8);
        int Version = 1;
        io_write(Handle, &Version, sizeof(Version));
        io_write(Handle, pClient->m_aFentBotPpoW1.data(), (int)(pClient->m_aFentBotPpoW1.size() * sizeof(float)));
        io_write(Handle, pClient->m_aFentBotPpoB1.data(), (int)(pClient->m_aFentBotPpoB1.size() * sizeof(float)));
        io_write(Handle, pClient->m_aFentBotPpoWpi.data(), (int)(pClient->m_aFentBotPpoWpi.size() * sizeof(float)));
        io_write(Handle, pClient->m_aFentBotPpoBpi.data(), (int)(pClient->m_aFentBotPpoBpi.size() * sizeof(float)));
        io_write(Handle, pClient->m_aFentBotPpoWv.data(), (int)(pClient->m_aFentBotPpoWv.size() * sizeof(float)));
        io_write(Handle, &pClient->m_FentBotPpoBv, (int)sizeof(float));
        io_close(Handle);
        pClient->Console()->Print(IConsole::OUTPUT_LEVEL_STANDARD, "fentbot", "Model saved");
}

void CGameClient::ConZzFentBotTrainStart(IConsole::IResult *pResult, void *pUserData)
{
        CGameClient *pClient = static_cast<CGameClient *>(pUserData);
        if(!pClient->m_Snap.m_pLocalCharacter)
                return;
        if(!pClient->m_FentBotHasWaypoint)
        {
                pClient->Console()->Print(IConsole::OUTPUT_LEVEL_STANDARD, "fentbot", "Set waypoint first");
                return;
        }
        g_Config.m_ClZzFentBotTrain = 1;
        // force re-init on next update
        pClient->m_FentBotTrainWasEnabled = false;
}

void CGameClient::ConZzFentBotTrainStop(IConsole::IResult *pResult, void *pUserData)
{
        CGameClient *pClient = static_cast<CGameClient *>(pUserData);
        g_Config.m_ClZzFentBotTrain = 0;
        pClient->m_FentBotTrainWasEnabled = false;
        pClient->Console()->Print(IConsole::OUTPUT_LEVEL_STANDARD, "fentbot", "Training stopped");
}

void CGameClient::ConZzAiMode(IConsole::IResult *pResult, void *pUserData)
{
        CGameClient *pClient = static_cast<CGameClient *>(pUserData);
        auto PrintStatus = [&](const char *pPrefix) {
                char aMsg[256];
                str_format(aMsg, sizeof(aMsg), "%s: fentbot=%d ai_cfg=%d py=%d bc=%d companion=%d companion_py=%d kog=%d train=%d",
                        pPrefix,
                        g_Config.m_ClZzFentBotEnabled,
                        g_Config.m_ClZzFentBotAiInfer,
                        g_Config.m_ClZzFentBotPyInfer,
                        (int)pClient->m_FentBotBcInfer,
                        MioPremiumFeature(g_Config.m_ClZzCompanionEnabled),
                        g_Config.m_ClZzCompanionPyInfer,
                        g_Config.m_ClZzKogAiEnabled,
                        g_Config.m_ClZzFentBotTrain);
                pClient->Console()->Print(IConsole::OUTPUT_LEVEL_STANDARD, "zz/ai", aMsg);
        };

        if(pResult->NumArguments() <= 0)
        {
                PrintStatus("status");
                pClient->Console()->Print(IConsole::OUTPUT_LEVEL_STANDARD, "zz/ai", "modes: 0=off 1=fentbot 2=python 3=bc 4=companion 5=kog");
                return;
        }

        const int Mode = std::clamp(pResult->GetInteger(0), 0, 5);

        // Reset AI modes first so we always end in a deterministic state.
        g_Config.m_ClZzFentBotEnabled = 0;
        g_Config.m_ClZzFentBotAiInfer = 0;
        g_Config.m_ClZzFentBotPyInfer = 0;
        pClient->m_FentBotBcInfer = false;
        g_Config.m_ClZzCompanionEnabled = 0;
        g_Config.m_ClZzCompanionPyInfer = 0;
        g_Config.m_ClZzKogAiEnabled = 0;
        g_Config.m_ClZzFentBotTrain = 0;
        pClient->m_FentBotTrainWasEnabled = false;

        const char *pModeName = "off";
        switch(Mode)
        {
        case 0:
                pModeName = "off";
                break;
        case 1:
                pModeName = "fentbot";
                g_Config.m_ClZzFentBotEnabled = 1;
                break;
        case 2:
                pModeName = "python";
                g_Config.m_ClZzFentBotEnabled = 1;
                g_Config.m_ClZzFentBotPyInfer = 1;
                break;
        case 3:
                pModeName = "bc";
                g_Config.m_ClZzFentBotEnabled = 1;
                pClient->m_FentBotBcInfer = true;
                break;
        case 4:
#ifndef CONF_MIO_FREE
                pModeName = "companion";
                g_Config.m_ClZzCompanionEnabled = 1;
                g_Config.m_ClZzCompanionPyInfer = 1;
#endif
                break;
        case 5:
                pModeName = "kog";
                g_Config.m_ClZzKogAiEnabled = 1;
                break;
        default:
                break;
        }

        if((Mode == 1 || Mode == 2 || Mode == 3) && !pClient->m_FentBotHasWaypoint)
        {
                pClient->Console()->Print(IConsole::OUTPUT_LEVEL_STANDARD, "zz/ai", "hint: set waypoint first (+zz_fentbot_waypoint), then bot has a clear goal");
        }
        if(Mode == 4 && !pClient->Client()->DummyConnected())
        {
                pClient->Console()->Print(IConsole::OUTPUT_LEVEL_STANDARD, "zz/ai", "hint: companion mode needs connected dummy");
        }
        if(Mode == 5)
        {
                pClient->Console()->Print(IConsole::OUTPUT_LEVEL_STANDARD, "zz/ai", "hint: KoG AI uses normal client input path with reaction-time and cooldown limits");
        }

        PrintStatus(pModeName);
}

void CGameClient::ConchainLanguageUpdate(IConsole::IResult *pResult, void *pUserData, IConsole::FCommandCallback pfnCallback, void *pCallbackUserData)
{
        CGameClient *pThis = static_cast<CGameClient *>(pUserData);
        const bool Changed = pThis->Client()->GlobalTime() && pResult->NumArguments() && str_comp(pResult->GetString(0), g_Config.m_ClLanguagefile) != 0;
        pfnCallback(pResult, pCallbackUserData);
        if(Changed)
        {
                pThis->OnLanguageChange();
        }
}

void CGameClient::ConchainSpecialInfoupdate(IConsole::IResult *pResult, void *pUserData, IConsole::FCommandCallback pfnCallback, void *pCallbackUserData)
{
        pfnCallback(pResult, pCallbackUserData);
        if(pResult->NumArguments())
                ((CGameClient *)pUserData)->SendInfo(false);
}

void CGameClient::ConchainSpecialDummyInfoupdate(IConsole::IResult *pResult, void *pUserData, IConsole::FCommandCallback pfnCallback, void *pCallbackUserData)
{
        pfnCallback(pResult, pCallbackUserData);
        if(pResult->NumArguments())
                ((CGameClient *)pUserData)->SendDummyInfo(false);
}

void CGameClient::ConchainSpecialDummy(IConsole::IResult *pResult, void *pUserData, IConsole::FCommandCallback pfnCallback, void *pCallbackUserData)
{
        pfnCallback(pResult, pCallbackUserData);
        if(pResult->NumArguments())
        {
                if(g_Config.m_ClDummy && !((CGameClient *)pUserData)->Client()->DummyConnected())
                        g_Config.m_ClDummy = 0;
        }
}

IGameClient *CreateGameClient()
{
        return new CGameClient();
}

int CGameClient::IntersectCharacter(vec2 HookPos, vec2 NewPos, vec2 &NewPos2, int OwnId, vec2 *pPlayerPosition)
{
        float Distance = 0.0f;
        int ClosestId = -1;

        const CClientData &OwnClientData = m_aClients[OwnId];

        for(int i = 0; i < MAX_CLIENTS; i++)
        {
                if(i == OwnId)
                        continue;

                const CClientData &Data = m_aClients[i];

                if(!Data.m_Active || !m_Snap.m_aCharacters[i].m_Active)
                        continue;

                CNetObj_Character Prev = m_Snap.m_aCharacters[i].m_Prev;
                CNetObj_Character Player = m_Snap.m_aCharacters[i].m_Cur;

                vec2 Position = mix(vec2(Prev.m_X, Prev.m_Y), vec2(Player.m_X, Player.m_Y), Client()->IntraGameTick(g_Config.m_ClDummy));

                bool IsOneSuper = Data.m_Super || OwnClientData.m_Super;
                bool IsOneSolo = Data.m_Solo || OwnClientData.m_Solo;

                if(!IsOneSuper && (!m_Teams.SameTeam(i, OwnId) || IsOneSolo || OwnClientData.m_HookHitDisabled))
                        continue;

                vec2 ClosestPoint;
                if(closest_point_on_line(HookPos, NewPos, Position, ClosestPoint))
                {
                        if(distance(Position, ClosestPoint) < CCharacterCore::PhysicalSize() + 2.0f)
                        {
                                if(ClosestId == -1 || distance(HookPos, Position) < Distance)
                                {
                                        NewPos2 = ClosestPoint;
                                        ClosestId = i;
                                        Distance = distance(HookPos, Position);
                                        if(pPlayerPosition)
                                                *pPlayerPosition = Position;
                                }
                        }
                }
        }

        return ClosestId;
}

ColorRGBA CalculateNameColor(ColorHSLA TextColorHSL)
{
        return color_cast<ColorRGBA>(ColorHSLA(TextColorHSL.h, TextColorHSL.s * 0.68f, TextColorHSL.l * 0.81f));
}

void CGameClient::UpdateLocalTuning()
{
        m_GameWorld.m_WorldConfig.m_UseTuneZones = m_GameInfo.m_PredictDDRaceTiles;

        // always update default tune zone, even without character
        if(!m_GameWorld.m_WorldConfig.m_UseTuneZones)
                m_GameWorld.TuningList()[0] = m_aTuning[g_Config.m_ClDummy];

        if(!m_Snap.m_pLocalCharacter && !m_Snap.m_pSpectatorInfo)
                return;

        vec2 LocalPos = m_Snap.m_pLocalCharacter ? vec2(m_Snap.m_pLocalCharacter->m_X, m_Snap.m_pLocalCharacter->m_Y) : vec2(m_Snap.m_pSpectatorInfo->m_X, m_Snap.m_pSpectatorInfo->m_Y);

        // update the tuning at the local position with the latest tunings received before the new snapshot
        if(m_GameWorld.m_WorldConfig.m_UseTuneZones)
        {
                int TuneZone =
                        m_Snap.m_aCharacters[m_Snap.m_LocalClientId].m_HasExtendedData &&
                                        m_Snap.m_aCharacters[m_Snap.m_LocalClientId].m_ExtendedData.m_TuneZoneOverride != TuneZone::OVERRIDE_NONE ?
                                m_Snap.m_aCharacters[m_Snap.m_LocalClientId].m_ExtendedData.m_TuneZoneOverride :
                                Collision()->IsTune(Collision()->GetMapIndex(LocalPos));

                if(TuneZone != m_aLocalTuneZone[g_Config.m_ClDummy])
                {
                        // our tunezone changed, expecting tuning message
                        m_aLocalTuneZone[g_Config.m_ClDummy] = m_aExpectingTuningForZone[g_Config.m_ClDummy] = TuneZone;
                        m_aExpectingTuningSince[g_Config.m_ClDummy] = 0;
                }

                // tunezone could have changed, send dummy tuning to demo
                if(m_ActiveRecordings.any() && m_IsDummySwapping && m_aLocalTuneZone[0] != m_aLocalTuneZone[1])
                {
                        CMsgPacker Msg(NETMSGTYPE_SV_TUNEPARAMS);
                        int *pParams = (int *)&m_aTuning[g_Config.m_ClDummy];
                        for(unsigned i = 0; i < sizeof(m_aTuning[0]) / sizeof(int); i++)
                                Msg.AddInt(pParams[i]);
                        Client()->SendMsgActive(&Msg, MSGFLAG_RECORD | MSGFLAG_NOSEND);
                }

                if(m_aExpectingTuningForZone[g_Config.m_ClDummy] >= 0)
                {
                        if(m_aReceivedTuning[g_Config.m_ClDummy])
                        {
                                TuningList()[m_aExpectingTuningForZone[g_Config.m_ClDummy]] = m_aTuning[g_Config.m_ClDummy];
                                m_GameWorld.TuningList()[m_aExpectingTuningForZone[g_Config.m_ClDummy]] = m_aTuning[g_Config.m_ClDummy];
                                m_aReceivedTuning[g_Config.m_ClDummy] = false;
                                m_aExpectingTuningForZone[g_Config.m_ClDummy] = -1;
                        }
                        else if(m_aExpectingTuningSince[g_Config.m_ClDummy] >= 5)
                        {
                                // if we are expecting tuning for more than 10 snaps (less than a quarter of a second)
                                // it is probably dropped or it was received out of order
                                // or applied to another tunezone.
                                // we need to fallback to current tuning to fix ourselves.
                                m_aExpectingTuningForZone[g_Config.m_ClDummy] = -1;
                                m_aExpectingTuningSince[g_Config.m_ClDummy] = 0;
                                m_aReceivedTuning[g_Config.m_ClDummy] = false;
                                dbg_msg("tunezone", "the tuning was missed");
                        }
                        else
                        {
                                // if we are expecting tuning and have not received one yet.
                                // do not update any tuning, so we don't apply it to the wrong tunezone.
                                dbg_msg("tunezone", "waiting for tuning for zone %d", m_aExpectingTuningForZone[g_Config.m_ClDummy]);
                                m_aExpectingTuningSince[g_Config.m_ClDummy]++;
                        }
                }
                else
                {
                        // if we have processed what we need, and the tuning is still wrong due to out of order message
                        // fix our tuning by using the current one
                        m_GameWorld.TuningList()[TuneZone] = m_aTuning[g_Config.m_ClDummy];
                        m_aExpectingTuningSince[g_Config.m_ClDummy] = 0;
                        m_aReceivedTuning[g_Config.m_ClDummy] = false;
                }
        }
}

void CGameClient::UpdatePrediction()
{
        m_GameWorld.m_WorldConfig.m_IsVanilla = m_GameInfo.m_PredictVanilla;
        m_GameWorld.m_WorldConfig.m_IsDDRace = m_GameInfo.m_PredictDDRace;
        m_GameWorld.m_WorldConfig.m_IsFNG = m_GameInfo.m_PredictFNG;
        m_GameWorld.m_WorldConfig.m_PredictDDRace = m_GameInfo.m_PredictDDRace;
        m_GameWorld.m_WorldConfig.m_PredictTiles = m_GameInfo.m_PredictDDRace && m_GameInfo.m_PredictDDRaceTiles;
        m_GameWorld.m_WorldConfig.m_PredictFreeze = g_Config.m_ClPredictFreeze;
	m_GameWorld.m_WorldConfig.m_PredictWeapons = AntiPingWeapons() || MioFlyActive() || m_SoloFlyViewActive;
	m_GameWorld.m_WorldConfig.m_BugDDRaceInput = m_GameInfo.m_BugDDRaceInput;
	m_GameWorld.m_WorldConfig.m_NoWeakHookAndBounce = m_GameInfo.m_NoWeakHookAndBounce;
	m_GameWorld.m_WorldConfig.m_PredictEvents = m_GameInfo.m_PredictEvents;

	if(!m_Snap.m_pLocalCharacter)
        {
                if(CCharacter *pLocalChar = m_GameWorld.GetCharacterById(m_Snap.m_LocalClientId))
                        pLocalChar->Destroy();
                return;
        }

        if(m_Snap.m_pLocalCharacter->m_AmmoCount > 0 && m_Snap.m_pLocalCharacter->m_Weapon != WEAPON_NINJA)
                m_GameWorld.m_WorldConfig.m_InfiniteAmmo = false;
        m_GameWorld.m_WorldConfig.m_IsSolo = !m_Snap.m_aCharacters[m_Snap.m_LocalClientId].m_HasExtendedData && !m_aTuning[g_Config.m_ClDummy].m_PlayerCollision && !m_aTuning[g_Config.m_ClDummy].m_PlayerHooking;

        CCharacter *pLocalChar = m_GameWorld.GetCharacterById(m_Snap.m_LocalClientId);
        CCharacter *pDummyChar = nullptr;
        if(PredictDummy())
                pDummyChar = m_GameWorld.GetCharacterById(m_aLocalIds[!g_Config.m_ClDummy]);

        // update strong and weak hook
        if(pLocalChar && !m_Snap.m_SpecInfo.m_Active && Client()->State() != IClient::STATE_DEMOPLAYBACK && (m_aTuning[g_Config.m_ClDummy].m_PlayerCollision || m_aTuning[g_Config.m_ClDummy].m_PlayerHooking))
        {
                if(m_Snap.m_aCharacters[m_Snap.m_LocalClientId].m_HasExtendedData)
                {
                        int aIds[MAX_CLIENTS];
                        for(int &Id : aIds)
                                Id = -1;
                        for(int i = 0; i < MAX_CLIENTS; i++)
                                if(CCharacter *pChar = m_GameWorld.GetCharacterById(i))
                                        aIds[pChar->GetStrongWeakId()] = i;
                        for(int Id : aIds)
                                if(Id >= 0)
                                        m_CharOrder.GiveStrong(Id);
                }
                else
                {
                        // manual detection
                        DetectStrongHook();
                }
                for(int i : m_CharOrder.m_Ids)
                {
                        if(CCharacter *pChar = m_GameWorld.GetCharacterById(i))
                        {
                                m_GameWorld.RemoveEntity(pChar);
                                m_GameWorld.InsertEntity(pChar);
                        }
                }
        }

        // advance the gameworld to the current gametick
        if(pLocalChar && absolute(m_GameWorld.GameTick() - Client()->GameTick(g_Config.m_ClDummy)) < Client()->GameTickSpeed())
        {
                for(int Tick = m_GameWorld.GameTick() + 1; Tick <= Client()->GameTick(g_Config.m_ClDummy); Tick++)
                {
                        CNetObj_PlayerInput *pInput = (CNetObj_PlayerInput *)Client()->GetInput(Tick);
                        CNetObj_PlayerInput *pDummyInput = nullptr;
                        if(pDummyChar)
                                pDummyInput = (CNetObj_PlayerInput *)Client()->GetInput(Tick, 1);
                        if(pInput)
                                pLocalChar->OnDirectInput(pInput);
                        if(pDummyInput)
                                pDummyChar->OnDirectInput(pDummyInput);

                        ApplyPreInputs(Tick, true, m_GameWorld);

                        m_GameWorld.m_GameTick = Tick;
                        if(pInput)
                                pLocalChar->OnPredictedInput(pInput);
                        if(pDummyInput)
                                pDummyChar->OnPredictedInput(pDummyInput);

                        ApplyPreInputs(Tick, false, m_GameWorld);

                        m_GameWorld.Tick();

                        for(int i = 0; i < MAX_CLIENTS; i++)
                                if(CCharacter *pChar = m_GameWorld.GetCharacterById(i))
                                {
                                        m_aClients[i].m_aPredPos[Tick % 200] = pChar->Core()->m_Pos;
                                        m_aClients[i].m_aPredTick[Tick % 200] = Tick;
                                }
                }
        }
        else
        {
                // skip to current gametick
                m_GameWorld.m_GameTick = Client()->GameTick(g_Config.m_ClDummy);
                if(pLocalChar)
                        if(CNetObj_PlayerInput *pInput = (CNetObj_PlayerInput *)Client()->GetInput(Client()->GameTick(g_Config.m_ClDummy)))
                                pLocalChar->SetInput(pInput);
                if(pDummyChar)
                        if(CNetObj_PlayerInput *pInput = (CNetObj_PlayerInput *)Client()->GetInput(Client()->GameTick(g_Config.m_ClDummy), 1))
                                pDummyChar->SetInput(pInput);
        }

        for(int i = 0; i < MAX_CLIENTS; i++)
                if(CCharacter *pChar = m_GameWorld.GetCharacterById(i))
                {
                        m_aClients[i].m_aPredPos[Client()->GameTick(g_Config.m_ClDummy) % 200] = pChar->Core()->m_Pos;
                        m_aClients[i].m_aPredTick[Client()->GameTick(g_Config.m_ClDummy) % 200] = Client()->GameTick(g_Config.m_ClDummy);
                }

        // update the local gameworld with the new snapshot
        m_GameWorld.NetObjBegin(m_Teams, m_Snap.m_LocalClientId);

        for(int i = 0; i < MAX_CLIENTS; i++)
                if(m_Snap.m_aCharacters[i].m_Active)
                {
                        bool IsLocal = (i == m_Snap.m_LocalClientId || (PredictDummy() && i == m_aLocalIds[!g_Config.m_ClDummy]));
                        int GameTeam = IsTeamPlay() ? m_aClients[i].m_Team : i;
                        m_GameWorld.NetCharAdd(i, &m_Snap.m_aCharacters[i].m_Cur,
                                m_Snap.m_aCharacters[i].m_HasExtendedData ? &m_Snap.m_aCharacters[i].m_ExtendedData : nullptr,
                                GameTeam, IsLocal);
                }

        for(const CSnapEntities &EntData : SnapEntities())
                m_GameWorld.NetObjAdd(EntData.m_Item.m_Id, EntData.m_Item.m_Type, EntData.m_Item.m_pData, EntData.m_pDataEx);

        m_GameWorld.NetObjEnd();
}

void CGameClient::UpdateSpectatorCursor()
{
        int CursorOwnerId = m_Snap.m_LocalClientId;
        if(m_Snap.m_SpecInfo.m_Active)
        {
                CursorOwnerId = m_Snap.m_SpecInfo.m_SpectatorId;
        }

        if(CursorOwnerId != m_CursorInfo.m_CursorOwnerId)
        {
                // reset cursor sample count upon changing spectating character
                m_CursorInfo.m_NumSamples = 0;
                m_CursorInfo.m_CursorOwnerId = CursorOwnerId;
        }

        if(m_MultiViewActivated || CursorOwnerId < 0 || CursorOwnerId >= MAX_CLIENTS)
        {
                // do not show spec cursor in multi-view
                m_CursorInfo.m_Available = false;
                m_CursorInfo.m_NumSamples = 0;
                return;
        }

        const CSnapState::CCharacterInfo &CharInfo = m_Snap.m_aCharacters[CursorOwnerId];
        const CClientData &CursorOwnerClient = m_aClients[CursorOwnerId];
        if(!CharInfo.m_HasExtendedDisplayInfo || !CursorOwnerClient.m_Active || (!g_Config.m_Debug && CursorOwnerClient.m_Paused))
        {
                // hide cursor when the spectating player is paused
                m_CursorInfo.m_Available = false;
                m_CursorInfo.m_NumSamples = 0;
                return;
        }

        m_CursorInfo.m_Available = true;
        m_CursorInfo.m_Position = CursorOwnerClient.m_RenderPos;
        m_CursorInfo.m_Weapon = CharInfo.m_Cur.m_Weapon;

        const vec2 Target = vec2(CharInfo.m_ExtendedData.m_TargetX, CharInfo.m_ExtendedData.m_TargetY);

        if(Client()->State() == IClient::STATE_DEMOPLAYBACK && DemoPlayer()->BaseInfo()->m_Paused)
        {
                m_CursorInfo.m_CursorOwnerId = -1;
                m_CursorInfo.m_NumSamples = 0;
                const vec2 TargetNew = vec2(CharInfo.m_ExtendedData.m_TargetX, CharInfo.m_ExtendedData.m_TargetY);
                if(CharInfo.m_pPrevExtendedData)
                {
                        const vec2 TargetOld = vec2(CharInfo.m_pPrevExtendedData->m_TargetX, CharInfo.m_pPrevExtendedData->m_TargetY);
                        m_CursorInfo.m_Target = mix(TargetOld, TargetNew, Client()->IntraGameTick(g_Config.m_ClDummy));
                }
                else
                {
                        m_CursorInfo.m_Target = TargetNew;
                }
        }
        else
        {
                // interpolate cursor positions
                const double Tick = Client()->GameTick(g_Config.m_ClDummy);

                const bool HasSample = m_CursorInfo.m_NumSamples > 0;
                const vec2 LastInput = HasSample ? m_CursorInfo.m_aTargetSamplesData[m_CursorInfo.m_NumSamples - 1] : vec2(0.0f, 0.0f);
                const double LastTime = HasSample ? m_CursorInfo.m_aTargetSamplesTime[m_CursorInfo.m_NumSamples - 1] : 0.0;
                bool NewSample = LastInput != Target || LastTime + CCursorInfo::REST_THRESHOLD < Tick;

                if(LastTime > Tick)
                {
                        // clear samples when time flows backwards
                        m_CursorInfo.m_NumSamples = 0;
                        NewSample = true;
                }

                if(m_CursorInfo.m_NumSamples == 0)
                {
                        m_CursorInfo.m_aTargetSamplesTime[0] = Tick - CCursorInfo::INTERP_DELAY;
                        m_CursorInfo.m_aTargetSamplesData[0] = Target;
                }

                if(NewSample)
                {
                        if(m_CursorInfo.m_NumSamples == CCursorInfo::CURSOR_SAMPLES)
                        {
                                m_CursorInfo.m_NumSamples--;
                                mem_move(m_CursorInfo.m_aTargetSamplesTime, m_CursorInfo.m_aTargetSamplesTime + 1, m_CursorInfo.m_NumSamples * sizeof(double));
                                mem_move(m_CursorInfo.m_aTargetSamplesData, m_CursorInfo.m_aTargetSamplesData + 1, m_CursorInfo.m_NumSamples * sizeof(vec2));
                        }
                        m_CursorInfo.m_aTargetSamplesTime[m_CursorInfo.m_NumSamples] = Tick;
                        m_CursorInfo.m_aTargetSamplesData[m_CursorInfo.m_NumSamples] = Target;
                        m_CursorInfo.m_NumSamples++;
                }

                // using double to avoid precision loss when converting int tick to decimal type
                const double DisplayTime = Tick - CCursorInfo::INTERP_DELAY + double(Client()->IntraGameTickSincePrev(g_Config.m_ClDummy));
                double aTime[CCursorInfo::SAMPLE_FRAME_WINDOW];
                vec2 aData[CCursorInfo::SAMPLE_FRAME_WINDOW];

                // find the available sample timing
                int Index = m_CursorInfo.m_NumSamples;
                for(int i = 0; i < m_CursorInfo.m_NumSamples; i++)
                {
                        if(m_CursorInfo.m_aTargetSamplesTime[i] > DisplayTime)
                        {
                                Index = i;
                                break;
                        }
                }

                for(int i = 0; i < CCursorInfo::SAMPLE_FRAME_WINDOW; i++)
                {
                        const int Offset = i - CCursorInfo::SAMPLE_FRAME_OFFSET;
                        const int SampleIndex = Index + Offset;
                        if(SampleIndex < 0)
                        {
                                aTime[i] = m_CursorInfo.m_aTargetSamplesTime[0] + CCursorInfo::REST_THRESHOLD * Offset;
                                aData[i] = m_CursorInfo.m_aTargetSamplesData[0];
                        }
                        else if(SampleIndex >= m_CursorInfo.m_NumSamples)
                        {
                                aTime[i] = m_CursorInfo.m_aTargetSamplesTime[m_CursorInfo.m_NumSamples - 1] + CCursorInfo::REST_THRESHOLD * (Offset + 1);
                                aData[i] = m_CursorInfo.m_aTargetSamplesData[m_CursorInfo.m_NumSamples - 1];
                        }
                        else
                        {
                                aTime[i] = m_CursorInfo.m_aTargetSamplesTime[SampleIndex];
                                aData[i] = m_CursorInfo.m_aTargetSamplesData[SampleIndex];
                        }
                }

                m_CursorInfo.m_Target = mix_polynomial(aTime, aData, CCursorInfo::SAMPLE_FRAME_WINDOW, DisplayTime, vec2(0.0f, 0.0f));
        }

        vec2 TargetCameraOffset(0, 0);
        float l = length(m_CursorInfo.m_Target);

        if(l > 0.0001f) // make sure that this isn't 0
        {
                float OffsetAmount = maximum(l - m_Snap.m_SpecInfo.m_Deadzone, 0.0f) * (m_Snap.m_SpecInfo.m_FollowFactor / 100.0f);
                TargetCameraOffset = normalize(m_CursorInfo.m_Target) * OffsetAmount;
        }

        // if we are in auto spec mode, use camera zoom to smooth out cursor transitions
        const float Zoom = (m_Camera.m_Zooming && m_Camera.m_AutoSpecCameraZooming) ? m_Camera.m_Zoom : m_Snap.m_SpecInfo.m_Zoom;
        m_CursorInfo.m_WorldTarget = m_CursorInfo.m_Position + (m_CursorInfo.m_Target - TargetCameraOffset) * Zoom + TargetCameraOffset;
}

void CGameClient::UpdateRenderedCharacters()
{
	const bool FlyActive = MioFlyActive();
	for(int Conn = 0; Conn < NUM_DUMMIES; ++Conn)
	{
		if(!FlyActive || m_aFlyRenderId[Conn] != m_aLocalIds[Conn])
		{
			m_aFlyRenderOffset[Conn] = vec2(0, 0);
			m_aFlyRenderId[Conn] = -1;
		}
		else
			m_aFlyRenderOffset[Conn] *= std::exp(-std::clamp(Client()->RenderFrameTime(), 0.f, .1f) / .06f);
	}
	for(int i = 0; i < MAX_CLIENTS; i++)
	{
		if(!m_Snap.m_aCharacters[i].m_Active)
			continue;
                m_aClients[i].m_RenderCur = m_Snap.m_aCharacters[i].m_Cur;
                m_aClients[i].m_RenderPrev = m_Snap.m_aCharacters[i].m_Prev;
                m_aClients[i].m_IsPredicted = false;
                m_aClients[i].m_IsPredictedLocal = false;
                vec2 UnpredPos = mix(
                        vec2(m_Snap.m_aCharacters[i].m_Prev.m_X, m_Snap.m_aCharacters[i].m_Prev.m_Y),
                        vec2(m_Snap.m_aCharacters[i].m_Cur.m_X, m_Snap.m_aCharacters[i].m_Cur.m_Y),
                        Client()->IntraGameTick(g_Config.m_ClDummy));
                vec2 Pos = UnpredPos;
                CCharacter *pChar = m_PredictedWorld.GetCharacterById(i);

                // TClient
                if(i == m_Snap.m_LocalClientId)
                        Client()->m_IsLocalFrozen = pChar && pChar->m_FreezeTime > 0;

		// The owned flight pair/chain shares one predicted timeline even
		// when the user's general anti-ping display is disabled.
		const bool OwnedFly = MioFlyActive() && (i == m_Snap.m_LocalClientId ||
								i == m_aLocalIds[!g_Config.m_ClDummy] || m_WFlyController.Result().m_aChainControlled[i]);
		if(Predict() && (OwnedFly || i == m_Snap.m_LocalClientId || (AntiPingPlayers() && !IsOtherTeam(i))) && pChar)
		{
			m_aClients[i].m_Predicted.Write(&m_aClients[i].m_RenderCur);
			m_aClients[i].m_PrevPredicted.Write(&m_aClients[i].m_RenderPrev);

			m_aClients[i].m_IsPredicted = true;

                        Pos = mix(
                                vec2(m_aClients[i].m_RenderPrev.m_X, m_aClients[i].m_RenderPrev.m_Y),
                                vec2(m_aClients[i].m_RenderCur.m_X, m_aClients[i].m_RenderCur.m_Y),
                                m_aClients[i].m_IsPredicted ? Client()->PredIntraGameTick(g_Config.m_ClDummy) : Client()->IntraGameTick(g_Config.m_ClDummy));

			if(g_Config.m_TcRemoveAnti && !OwnedFly)
				Pos = GetFreezePos(i);
			else if(g_Config.m_TcFastInput && (i == m_Snap.m_LocalClientId || (PredictDummy() && i == m_aLocalIds[!g_Config.m_ClDummy])))
				Pos = GetFastInputPos(i);

			if(OwnedFly || i == m_Snap.m_LocalClientId || (PredictDummy() && i == m_aLocalIds[!g_Config.m_ClDummy]))
			{
				m_aClients[i].m_IsPredictedLocal = true;
				if(AntiPingGunfire() && ((pChar->m_NinjaJetpack && pChar->m_FreezeTime == 0) || m_Snap.m_aCharacters[i].m_Cur.m_Weapon != WEAPON_NINJA || m_Snap.m_aCharacters[i].m_Cur.m_Weapon == m_aClients[i].m_Predicted.m_ActiveWeapon))
				{
                                        m_aClients[i].m_RenderCur.m_AttackTick = pChar->GetAttackTick();
                                        if(m_Snap.m_aCharacters[i].m_Cur.m_Weapon != WEAPON_NINJA && !(pChar->m_NinjaJetpack && pChar->Core()->m_ActiveWeapon == WEAPON_GUN))
                                                m_aClients[i].m_RenderCur.m_Weapon = m_aClients[i].m_Predicted.m_ActiveWeapon;
                                }
			}
			else
			{
				// use unpredicted values for other players
                                m_aClients[i].m_RenderPrev.m_Angle = m_Snap.m_aCharacters[i].m_Prev.m_Angle;
                                m_aClients[i].m_RenderCur.m_Angle = m_Snap.m_aCharacters[i].m_Cur.m_Angle;

                                if(g_Config.m_ClAntiPingSmooth)
                                        Pos = GetSmoothPos(i);

                                if(g_Config.m_TcAntiPingImproved && m_aClients[i].m_ValidAntipingSmooth)
                                        Pos = mix(m_aClients[i].m_PrevImprovedPredPos, m_aClients[i].m_ImprovedPredPos, Client()->PredIntraGameTick(g_Config.m_ClDummy));

                                if(g_Config.m_TcRemoveAnti && m_pClient->m_IsLocalFrozen)
                                        Pos = GetFreezePos(i);
                                else if(g_Config.m_TcFastInput && g_Config.m_TcFastInputOthers && !g_Config.m_TcAntiPingImproved)
                                        Pos = GetFastInputPos(i);

                                if(g_Config.m_TcShowOthersGhosts && g_Config.m_TcSwapGhosts && !(m_aClients[i].m_FreezeEnd > 0 && g_Config.m_TcHideFrozenGhosts))
                                        Pos = UnpredPos;

                                if(g_Config.m_TcUnpredOthersInFreeze && Client()->m_IsLocalFrozen)
                                        Pos = UnpredPos;
			}
		}
		if(FlyActive)
			for(int Conn = 0; Conn < NUM_DUMMIES; ++Conn)
				if(i == m_aFlyRenderId[Conn])
					Pos += m_aFlyRenderOffset[Conn];
        static std::array<MioCorrection::CSmoother,NUM_DUMMIES> s_aCorrection;
        if(i==m_Snap.m_LocalClientId)
        {
            auto &Smooth=s_aCorrection[g_Config.m_ClDummy];
            if(g_Config.m_ClMioNoRotate && Predict() && pChar && !FlyActive && !m_MioRender.PracticeActive() && !m_Tas.IsRunning())
            {
                const float Dt=Client()->RenderFrameTime();
                const float Rate=g_Config.m_ClMioTimer && g_Config.m_ClMioTimerMode==1?g_Config.m_ClMioTimerSpeed/100.f:1.f;
                Pos=Smooth.Update(Pos,pChar->Core()->m_Vel*float(Client()->GameTickSpeed())*Dt*Rate,Dt,i,Client()->GameTick(g_Config.m_ClDummy));
            }
            else Smooth.Reset();
        }
		m_aClients[i].m_RenderPos = Pos;
		if(Predict() && i == m_Snap.m_LocalClientId)
			m_LocalCharacterPos = Pos;
	}

	// TAS: show the TAS tee instead of the real one
	m_Tas.OverrideRender();
        m_MioRender.OverridePracticeRender();
}

void CGameClient::HandlePredictedEvents(const int Tick)
{
        if(m_MioRender.PracticeActive()) return;
        const float Alpha = 1.0f;
        const float Volume = 1.0f;

        auto EventsIterator = m_PredictedWorld.m_PredictedEvents.begin();
        while(EventsIterator != m_PredictedWorld.m_PredictedEvents.end())
        {
                if(!EventsIterator->m_Handled && EventsIterator->m_Tick <= Tick)
                {
                        if(EventsIterator->m_EventId == NETEVENTTYPE_SOUNDWORLD)
                        {
                                if(m_GameInfo.m_RaceSounds && ((EventsIterator->m_ExtraInfo == SOUND_GUN_FIRE && !g_Config.m_SndGun) || (EventsIterator->m_ExtraInfo == SOUND_PLAYER_PAIN_LONG && !g_Config.m_SndLongPain)))
                                {
                                        EventsIterator = m_PredictedWorld.m_PredictedEvents.erase(EventsIterator);
                                        continue;
                                }
                                m_Sounds.PlayAt(CSounds::CHN_WORLD, EventsIterator->m_ExtraInfo, 1.0f, EventsIterator->m_Pos);
                        }
                        else if(EventsIterator->m_EventId == NETEVENTTYPE_EXPLOSION)
                        {
                                m_Effects.Explosion(EventsIterator->m_Pos, Alpha);
                        }
                        else if(EventsIterator->m_EventId == NETEVENTTYPE_HAMMERHIT)
                        {
                                m_Effects.HammerHit(EventsIterator->m_Pos, Alpha, Volume);
                        }
                        else if(EventsIterator->m_EventId == NETEVENTTYPE_DAMAGEIND)
                        {
                                m_Effects.DamageIndicator(EventsIterator->m_Pos, direction(EventsIterator->m_ExtraInfo / 256.0f), Alpha);
                        }

                        EventsIterator->m_Handled = true;
                        ++EventsIterator;
                        continue;
                }
                else if(Tick - EventsIterator->m_Tick > 3 * Client()->GameTickSpeed()) // 3 seconds
                {
                        // remove too old events
                        EventsIterator = m_PredictedWorld.m_PredictedEvents.erase(EventsIterator);
                }
                else
                {
                        ++EventsIterator;
                }
        }
}

void CGameClient::DetectStrongHook()
{
        // attempt to detect strong/weak between players
        for(int FromPlayer = 0; FromPlayer < MAX_CLIENTS; FromPlayer++)
        {
                if(!m_Snap.m_aCharacters[FromPlayer].m_Active)
                        continue;
                int ToPlayer = m_Snap.m_aCharacters[FromPlayer].m_Prev.m_HookedPlayer;
                if(ToPlayer < 0 || ToPlayer >= MAX_CLIENTS || !m_Snap.m_aCharacters[ToPlayer].m_Active || ToPlayer != m_Snap.m_aCharacters[FromPlayer].m_Cur.m_HookedPlayer)
                        continue;
                if(absolute(minimum(m_aLastUpdateTick[ToPlayer], m_aLastUpdateTick[FromPlayer]) - Client()->GameTick(g_Config.m_ClDummy)) < Client()->GameTickSpeed() / 4)
                        continue;
                if(m_Snap.m_aCharacters[FromPlayer].m_Prev.m_Direction != m_Snap.m_aCharacters[FromPlayer].m_Cur.m_Direction || m_Snap.m_aCharacters[ToPlayer].m_Prev.m_Direction != m_Snap.m_aCharacters[ToPlayer].m_Cur.m_Direction)
                        continue;

                CCharacter *pFromCharWorld = m_GameWorld.GetCharacterById(FromPlayer);
                CCharacter *pToCharWorld = m_GameWorld.GetCharacterById(ToPlayer);
                if(!pFromCharWorld || !pToCharWorld)
                        continue;

                m_aLastUpdateTick[ToPlayer] = m_aLastUpdateTick[FromPlayer] = Client()->GameTick(g_Config.m_ClDummy);

                float aPredictErr[2];
                CCharacterCore ToCharCur;
                ToCharCur.Read(&m_Snap.m_aCharacters[ToPlayer].m_Cur);

                CWorldCore World;

                for(int Direction = 0; Direction < 2; Direction++)
                {
                        CCharacterCore ToChar = pFromCharWorld->GetCore();
                        ToChar.Init(&World, Collision(), &m_Teams);
                        World.m_apCharacters[ToPlayer] = &ToChar;
                        ToChar.Read(&m_Snap.m_aCharacters[ToPlayer].m_Prev);

                        CCharacterCore FromChar = pFromCharWorld->GetCore();
                        FromChar.Init(&World, Collision(), &m_Teams);
                        World.m_apCharacters[FromPlayer] = &FromChar;
                        FromChar.Read(&m_Snap.m_aCharacters[FromPlayer].m_Prev);

                        for(int Tick = Client()->PrevGameTick(g_Config.m_ClDummy); Tick < Client()->GameTick(g_Config.m_ClDummy); Tick++)
                        {
                                if(Direction == 0)
                                {
                                        FromChar.Tick(false);
                                        ToChar.Tick(false);
                                }
                                else
                                {
                                        ToChar.Tick(false);
                                        FromChar.Tick(false);
                                }
                                FromChar.Move();
                                FromChar.Quantize();
                                ToChar.Move();
                                ToChar.Quantize();
                        }
                        aPredictErr[Direction] = distance(ToChar.m_Vel, ToCharCur.m_Vel);
                }
                const float LOW = 0.0001f;
                const float HIGH = 0.07f;
                if(aPredictErr[1] < LOW && aPredictErr[0] > HIGH)
                {
                        if(m_CharOrder.HasStrongAgainst(ToPlayer, FromPlayer))
                        {
                                if(ToPlayer != m_Snap.m_LocalClientId)
                                        m_CharOrder.GiveWeak(ToPlayer);
                                else
                                        m_CharOrder.GiveStrong(FromPlayer);
                        }
                }
                else if(aPredictErr[0] < LOW && aPredictErr[1] > HIGH)
                {
                        if(m_CharOrder.HasStrongAgainst(FromPlayer, ToPlayer))
                        {
                                if(ToPlayer != m_Snap.m_LocalClientId)
                                        m_CharOrder.GiveStrong(ToPlayer);
                                else
                                        m_CharOrder.GiveWeak(FromPlayer);
                        }
                }
        }
}

int CGameClient::ManualFastInputAmount() const
{
	// Every reader of prediction history must use the same horizon as OnPredict.
	// Automated inputs are generated on game ticks, not from the raw mouse/keys.
	if(!g_Config.m_TcFastInput ||
		(g_Config.m_ClZzWFlyEnabled && m_WFlyViewActive && Client()->DummyConnected()) ||
		m_Tas.ControlsConnection(g_Config.m_ClDummy) ||
		MioPremiumFeature(g_Config.m_ClMioAutoDrag) || m_Controls.m_aAutoDragHeld[g_Config.m_ClDummy] ||
		MioPremiumFeature(g_Config.m_ClMioAutoHoldJump))
		return 0;
	return g_Config.m_TcFastInputAmount;
}

vec2 CGameClient::GetSmoothPos(int ClientId)
{
	const int FastInputTicks = (ManualFastInputAmount() + 19) / 20;
	vec2 Pos = mix(m_aClients[ClientId].m_PrevPredicted.m_Pos, m_aClients[ClientId].m_Predicted.m_Pos, Client()->PredIntraGameTick(g_Config.m_ClDummy));
	int64_t Now = time_get();
	for(int i = 0; i < 2; i++)
	{
                int64_t Len = std::clamp(m_aClients[ClientId].m_aSmoothLen[i], (int64_t)1, time_freq());
                int64_t TimePassed = Now - m_aClients[ClientId].m_aSmoothStart[i];
                if(in_range(TimePassed, (int64_t)0, Len - 1))
                {
                        float MixAmount = 1.f - std::pow(1.f - TimePassed / (float)Len, 1.2f);
                        int SmoothTick;
                        float SmoothIntra;
                        Client()->GetSmoothTick(&SmoothTick, &SmoothIntra, MixAmount);

                        if(ClientId != m_Snap.m_LocalClientId && g_Config.m_TcFastInputOthers && FastInputTicks > 0)
                                SmoothTick += FastInputTicks;

			if(SmoothTick > 0 &&
				m_aClients[ClientId].m_aPredTick[(SmoothTick - 1) % 200] == SmoothTick - 1 &&
				m_aClients[ClientId].m_aPredTick[SmoothTick % 200] == SmoothTick)
				Pos[i] = mix(m_aClients[ClientId].m_aPredPos[(SmoothTick - 1) % 200][i], m_aClients[ClientId].m_aPredPos[SmoothTick % 200][i], SmoothIntra);
		}
	}
	return Pos;
}
vec2 CGameClient::GetFastInputPos(int ClientId)
{
        float PredIntraTick = Client()->PredIntraGameTick(g_Config.m_ClDummy);
        int PredTick = Client()->PredGameTick(g_Config.m_ClDummy);

        vec2 Pos = mix(m_aClients[ClientId].m_PrevPredicted.m_Pos, m_aClients[ClientId].m_Predicted.m_Pos, PredIntraTick);
	if(ManualFastInputAmount() == 0)
		return Pos;

	const int Amount = ManualFastInputAmount();
	float FastInputIntra = (Amount % 20) / 20.0f;
	int FastInputTicks = Amount / 20;

	float CombinedIntra = PredIntraTick + FastInputIntra;

	float IntraRemainder = 0.0f;
	float FinalIntra = std::modf(CombinedIntra, &IntraRemainder);
	int CarryOverTicks = static_cast<int>(IntraRemainder);

        FastInputTicks += CarryOverTicks;

        int FinalTick = PredTick + FastInputTicks;

	if(FinalTick > 0 &&
		m_aClients[ClientId].m_aPredTick[(FinalTick - 1) % 200] == FinalTick - 1 &&
		m_aClients[ClientId].m_aPredTick[FinalTick % 200] == FinalTick)
	{
		Pos = mix(m_aClients[ClientId].m_aPredPos[(FinalTick - 1) % 200], m_aClients[ClientId].m_aPredPos[FinalTick % 200], FinalIntra);
	}

	return Pos;
}
vec2 CGameClient::GetFreezePos(int ClientId)
{
        vec2 Pos = mix(m_aClients[ClientId].m_PrevPredicted.m_Pos, m_aClients[ClientId].m_Predicted.m_Pos, Client()->PredIntraGameTick(g_Config.m_ClDummy));
        // int64_t Now = time_get();
        CCharacter *pChar = m_PredictedWorld.GetCharacterById(m_Snap.m_LocalClientId);
        CCharacter *pExtraChar = m_ExtraPredictedWorld.GetCharacterById(m_Snap.m_LocalClientId);

        // int64_t Len = clamp(m_aClients[ClientId].m_aSmoothLen[i], (int64_t)1, time_freq());
        // int64_t TimePassed = Now - m_aClients[ClientId].m_aSmoothStart[i];
        float MixAmount = 0.0f;
        int SmoothTick;
        float SmoothIntra;

        int AdjustTicks = 0;
        int DelayTicks = g_Config.m_TcUnfreezeLagDelayTicks;
        int FreezeTime = 0;
        if(pExtraChar && pChar)
        {
                AdjustTicks = pChar->m_FreezeAccumulation;
                if(pExtraChar->m_AliveAccumulation > 0)
                        AdjustTicks -= pExtraChar->m_AliveAccumulation;

                AdjustTicks = std::max(AdjustTicks, 0);
                FreezeTime = pChar->m_FreezeTime;

                AdjustTicks = std::min(FreezeTime, AdjustTicks);
        }
        if(g_Config.m_TcRemoveAnti && pChar && AdjustTicks > 0 && FreezeTime > 0)
                MixAmount = mix(0.0f, 1.0f, 1.0f - AdjustTicks / (float)DelayTicks);
        // else if(AdjustTicks == 0 && ClientId != m_Snap.m_LocalClientId)
        //      MixAmount = 1.f - std::pow(1.f - TimePassed / (float)Len, 1.2f);
        else // our tee when not frozen
                MixAmount = 1.f;

        Client()->GetSmoothFreezeTick(&SmoothTick, &SmoothIntra, MixAmount);

        m_SmoothTick = SmoothTick;
        m_SmoothIntraTick = SmoothIntra;

	const int Amount = ManualFastInputAmount();
	float FastInputIntra = (Amount % 20) / 20.0f;
	int FastInputTicks = Amount / 20;

	float CombinedIntra = SmoothIntra + FastInputIntra;

	float IntraRemainder = 0.0f;
	float FinalIntra = std::modf(CombinedIntra, &IntraRemainder);
	int CarryOverTicks = static_cast<int>(IntraRemainder);

        FastInputTicks += CarryOverTicks;

        const bool IsLocal = ClientId == m_Snap.m_LocalClientId || (PredictDummy() && ClientId == m_aLocalIds[!g_Config.m_ClDummy]);
	if(IsLocal && Amount > 0)
	{
		SmoothTick += FastInputTicks;
		SmoothIntra = FinalIntra;
	}
	else if(!IsLocal && g_Config.m_TcFastInputOthers && Amount > 0)
	{
		SmoothTick += FastInputTicks;
		SmoothIntra = FinalIntra;
	}

	if(SmoothTick > 0 &&
		m_aClients[ClientId].m_aPredTick[(SmoothTick - 1) % 200] == SmoothTick - 1 &&
		m_aClients[ClientId].m_aPredTick[SmoothTick % 200] == SmoothTick)
	{
		Pos = mix(m_aClients[ClientId].m_aPredPos[(SmoothTick - 1) % 200], m_aClients[ClientId].m_aPredPos[SmoothTick % 200], SmoothIntra);
	}

	return Pos;
}

void CGameClient::Echo(const char *pString)
{
        m_Chat.Echo(pString);
}

bool CGameClient::IsOtherTeam(int ClientId) const
{
        bool Local = m_Snap.m_LocalClientId == ClientId;

        if(m_Snap.m_LocalClientId < 0)
                return false;
        else if((m_Snap.m_SpecInfo.m_Active && m_Snap.m_SpecInfo.m_SpectatorId == SPEC_FREEVIEW) || ClientId < 0)
                return false;
        else if(m_Snap.m_SpecInfo.m_Active && m_Snap.m_SpecInfo.m_SpectatorId != SPEC_FREEVIEW)
        {
                if(m_Teams.Team(ClientId) == TEAM_SUPER || m_Teams.Team(m_Snap.m_SpecInfo.m_SpectatorId) == TEAM_SUPER)
                        return false;
                return m_Teams.Team(ClientId) != m_Teams.Team(m_Snap.m_SpecInfo.m_SpectatorId);
        }
        else if((m_aClients[m_Snap.m_LocalClientId].m_Solo || m_aClients[ClientId].m_Solo) && !Local)
                return true;

        if(m_Teams.Team(ClientId) == TEAM_SUPER || m_Teams.Team(m_Snap.m_LocalClientId) == TEAM_SUPER)
                return false;

        return m_Teams.Team(ClientId) != m_Teams.Team(m_Snap.m_LocalClientId);
}

int CGameClient::SwitchStateTeam() const
{
        if(m_aSwitchStateTeam[g_Config.m_ClDummy] >= 0)
                return m_aSwitchStateTeam[g_Config.m_ClDummy];
        else if(m_Snap.m_LocalClientId < 0)
                return 0;
        else if(m_Snap.m_SpecInfo.m_Active && m_Snap.m_SpecInfo.m_SpectatorId != SPEC_FREEVIEW)
                return m_Teams.Team(m_Snap.m_SpecInfo.m_SpectatorId);
        return m_Teams.Team(m_Snap.m_LocalClientId);
}

bool CGameClient::IsLocalCharSuper() const
{
        if(m_Snap.m_LocalClientId < 0)
                return false;
        return m_aClients[m_Snap.m_LocalClientId].m_Super;
}

void CGameClient::LoadGameSkin(const char *pPath, bool AsDir)
{
        if(m_GameSkinLoaded)
        {
                Graphics()->UnloadTexture(&m_GameSkin.m_SpriteHealthFull);
                Graphics()->UnloadTexture(&m_GameSkin.m_SpriteHealthEmpty);
                Graphics()->UnloadTexture(&m_GameSkin.m_SpriteArmorFull);
                Graphics()->UnloadTexture(&m_GameSkin.m_SpriteArmorEmpty);

                Graphics()->UnloadTexture(&m_GameSkin.m_SpriteWeaponHammerCursor);
                Graphics()->UnloadTexture(&m_GameSkin.m_SpriteWeaponGunCursor);
                Graphics()->UnloadTexture(&m_GameSkin.m_SpriteWeaponShotgunCursor);
                Graphics()->UnloadTexture(&m_GameSkin.m_SpriteWeaponGrenadeCursor);
                Graphics()->UnloadTexture(&m_GameSkin.m_SpriteWeaponNinjaCursor);
                Graphics()->UnloadTexture(&m_GameSkin.m_SpriteWeaponLaserCursor);

                for(auto &SpriteWeaponCursor : m_GameSkin.m_aSpriteWeaponCursors)
                {
                        SpriteWeaponCursor = IGraphics::CTextureHandle();
                }

                Graphics()->UnloadTexture(&m_GameSkin.m_SpriteHookChain);
                Graphics()->UnloadTexture(&m_GameSkin.m_SpriteHookHead);
                Graphics()->UnloadTexture(&m_GameSkin.m_SpriteWeaponHammer);
                Graphics()->UnloadTexture(&m_GameSkin.m_SpriteWeaponGun);
                Graphics()->UnloadTexture(&m_GameSkin.m_SpriteWeaponShotgun);
                Graphics()->UnloadTexture(&m_GameSkin.m_SpriteWeaponGrenade);
                Graphics()->UnloadTexture(&m_GameSkin.m_SpriteWeaponNinja);
                Graphics()->UnloadTexture(&m_GameSkin.m_SpriteWeaponLaser);

                for(auto &SpriteWeapon : m_GameSkin.m_aSpriteWeapons)
                {
                        SpriteWeapon = IGraphics::CTextureHandle();
                }

                for(auto &SpriteParticle : m_GameSkin.m_aSpriteParticles)
                {
                        Graphics()->UnloadTexture(&SpriteParticle);
                }

                for(auto &SpriteStar : m_GameSkin.m_aSpriteStars)
                {
                        Graphics()->UnloadTexture(&SpriteStar);
                }

                Graphics()->UnloadTexture(&m_GameSkin.m_SpriteWeaponGunProjectile);
                Graphics()->UnloadTexture(&m_GameSkin.m_SpriteWeaponShotgunProjectile);
                Graphics()->UnloadTexture(&m_GameSkin.m_SpriteWeaponGrenadeProjectile);
                Graphics()->UnloadTexture(&m_GameSkin.m_SpriteWeaponHammerProjectile);
                Graphics()->UnloadTexture(&m_GameSkin.m_SpriteWeaponNinjaProjectile);
                Graphics()->UnloadTexture(&m_GameSkin.m_SpriteWeaponLaserProjectile);

                for(auto &SpriteWeaponProjectile : m_GameSkin.m_aSpriteWeaponProjectiles)
                {
                        SpriteWeaponProjectile = IGraphics::CTextureHandle();
                }

                for(int i = 0; i < 3; ++i)
                {
                        Graphics()->UnloadTexture(&m_GameSkin.m_aSpriteWeaponGunMuzzles[i]);
                        Graphics()->UnloadTexture(&m_GameSkin.m_aSpriteWeaponShotgunMuzzles[i]);
                        Graphics()->UnloadTexture(&m_GameSkin.m_aaSpriteWeaponNinjaMuzzles[i]);

                        for(auto &SpriteWeaponsMuzzle : m_GameSkin.m_aaSpriteWeaponsMuzzles)
                        {
                                SpriteWeaponsMuzzle[i] = IGraphics::CTextureHandle();
                        }
                }

                Graphics()->UnloadTexture(&m_GameSkin.m_SpritePickupHealth);
                Graphics()->UnloadTexture(&m_GameSkin.m_SpritePickupArmor);
                Graphics()->UnloadTexture(&m_GameSkin.m_SpritePickupArmorShotgun);
                Graphics()->UnloadTexture(&m_GameSkin.m_SpritePickupArmorGrenade);
                Graphics()->UnloadTexture(&m_GameSkin.m_SpritePickupArmorLaser);
                Graphics()->UnloadTexture(&m_GameSkin.m_SpritePickupArmorNinja);
                Graphics()->UnloadTexture(&m_GameSkin.m_SpritePickupGrenade);
                Graphics()->UnloadTexture(&m_GameSkin.m_SpritePickupShotgun);
                Graphics()->UnloadTexture(&m_GameSkin.m_SpritePickupLaser);
                Graphics()->UnloadTexture(&m_GameSkin.m_SpritePickupNinja);
                Graphics()->UnloadTexture(&m_GameSkin.m_SpritePickupGun);
                Graphics()->UnloadTexture(&m_GameSkin.m_SpritePickupHammer);

                for(auto &SpritePickupWeapon : m_GameSkin.m_aSpritePickupWeapons)
                {
                        SpritePickupWeapon = IGraphics::CTextureHandle();
                }

                for(auto &SpritePickupWeaponArmor : m_GameSkin.m_aSpritePickupWeaponArmor)
                {
                        SpritePickupWeaponArmor = IGraphics::CTextureHandle();
                }

                Graphics()->UnloadTexture(&m_GameSkin.m_SpriteFlagBlue);
                Graphics()->UnloadTexture(&m_GameSkin.m_SpriteFlagRed);

                if(m_GameSkin.IsSixup())
                {
                        Graphics()->UnloadTexture(&m_GameSkin.m_SpriteNinjaBarFullLeft);
                        Graphics()->UnloadTexture(&m_GameSkin.m_SpriteNinjaBarFull);
                        Graphics()->UnloadTexture(&m_GameSkin.m_SpriteNinjaBarEmpty);
                        Graphics()->UnloadTexture(&m_GameSkin.m_SpriteNinjaBarEmptyRight);
                }

                m_GameSkinLoaded = false;
        }

        char aPath[IO_MAX_PATH_LENGTH];
        bool IsDefault = false;
        if(str_comp(pPath, "default") == 0)
        {
                str_copy(aPath, g_pData->m_aImages[IMAGE_GAME].m_pFilename);
                IsDefault = true;
        }
        else
        {
                if(AsDir)
                        str_format(aPath, sizeof(aPath), "assets/game/%s/%s", pPath, g_pData->m_aImages[IMAGE_GAME].m_pFilename);
                else
                        str_format(aPath, sizeof(aPath), "assets/game/%s.png", pPath);
        }

        CImageInfo ImgInfo;
        bool PngLoaded = Graphics()->LoadPng(ImgInfo, aPath, IStorage::TYPE_ALL);
        if(!PngLoaded && !IsDefault)
        {
                if(AsDir)
                        LoadGameSkin("default");
                else
                        LoadGameSkin(pPath, true);
        }
        else if(PngLoaded && Graphics()->CheckImageDivisibility(aPath, ImgInfo, g_pData->m_aSprites[SPRITE_HEALTH_FULL].m_pSet->m_Gridx, g_pData->m_aSprites[SPRITE_HEALTH_FULL].m_pSet->m_Gridy, true) && Graphics()->IsImageFormatRgba(aPath, ImgInfo))
        {
                const SZZThemePalette Palette = GetZZThemePalette(g_Config.m_ClZzTheme, color_cast<ColorRGBA>(ColorHSLA(g_Config.m_UiColor, true)));
                const ColorRGBA CursorAccent = ZZThemeLerp(Palette.m_Accent, ColorRGBA(1.0f, 1.0f, 1.0f, 1.0f), 0.18f);
                ZzRecolorGameSkinCursors(ImgInfo, CursorAccent);

                m_GameSkin.m_SpriteHealthFull = Graphics()->LoadSpriteTexture(ImgInfo, &g_pData->m_aSprites[SPRITE_HEALTH_FULL]);
                m_GameSkin.m_SpriteHealthEmpty = Graphics()->LoadSpriteTexture(ImgInfo, &g_pData->m_aSprites[SPRITE_HEALTH_EMPTY]);
                m_GameSkin.m_SpriteArmorFull = Graphics()->LoadSpriteTexture(ImgInfo, &g_pData->m_aSprites[SPRITE_ARMOR_FULL]);
                m_GameSkin.m_SpriteArmorEmpty = Graphics()->LoadSpriteTexture(ImgInfo, &g_pData->m_aSprites[SPRITE_ARMOR_EMPTY]);

                m_GameSkin.m_SpriteWeaponHammerCursor = Graphics()->LoadSpriteTexture(ImgInfo, &g_pData->m_aSprites[SPRITE_WEAPON_HAMMER_CURSOR]);
                m_GameSkin.m_SpriteWeaponGunCursor = Graphics()->LoadSpriteTexture(ImgInfo, &g_pData->m_aSprites[SPRITE_WEAPON_GUN_CURSOR]);
                m_GameSkin.m_SpriteWeaponShotgunCursor = Graphics()->LoadSpriteTexture(ImgInfo, &g_pData->m_aSprites[SPRITE_WEAPON_SHOTGUN_CURSOR]);
                m_GameSkin.m_SpriteWeaponGrenadeCursor = Graphics()->LoadSpriteTexture(ImgInfo, &g_pData->m_aSprites[SPRITE_WEAPON_GRENADE_CURSOR]);
                m_GameSkin.m_SpriteWeaponNinjaCursor = Graphics()->LoadSpriteTexture(ImgInfo, &g_pData->m_aSprites[SPRITE_WEAPON_NINJA_CURSOR]);
                m_GameSkin.m_SpriteWeaponLaserCursor = Graphics()->LoadSpriteTexture(ImgInfo, &g_pData->m_aSprites[SPRITE_WEAPON_LASER_CURSOR]);

                m_GameSkin.m_aSpriteWeaponCursors[0] = m_GameSkin.m_SpriteWeaponHammerCursor;
                m_GameSkin.m_aSpriteWeaponCursors[1] = m_GameSkin.m_SpriteWeaponGunCursor;
                m_GameSkin.m_aSpriteWeaponCursors[2] = m_GameSkin.m_SpriteWeaponShotgunCursor;
                m_GameSkin.m_aSpriteWeaponCursors[3] = m_GameSkin.m_SpriteWeaponGrenadeCursor;
                m_GameSkin.m_aSpriteWeaponCursors[4] = m_GameSkin.m_SpriteWeaponLaserCursor;
                m_GameSkin.m_aSpriteWeaponCursors[5] = m_GameSkin.m_SpriteWeaponNinjaCursor;

                // weapons and hook
                m_GameSkin.m_SpriteHookChain = Graphics()->LoadSpriteTexture(ImgInfo, &g_pData->m_aSprites[SPRITE_HOOK_CHAIN]);
                m_GameSkin.m_SpriteHookHead = Graphics()->LoadSpriteTexture(ImgInfo, &g_pData->m_aSprites[SPRITE_HOOK_HEAD]);
                m_GameSkin.m_SpriteWeaponHammer = Graphics()->LoadSpriteTexture(ImgInfo, &g_pData->m_aSprites[SPRITE_WEAPON_HAMMER_BODY]);
                m_GameSkin.m_SpriteWeaponGun = Graphics()->LoadSpriteTexture(ImgInfo, &g_pData->m_aSprites[SPRITE_WEAPON_GUN_BODY]);
                m_GameSkin.m_SpriteWeaponShotgun = Graphics()->LoadSpriteTexture(ImgInfo, &g_pData->m_aSprites[SPRITE_WEAPON_SHOTGUN_BODY]);
                m_GameSkin.m_SpriteWeaponGrenade = Graphics()->LoadSpriteTexture(ImgInfo, &g_pData->m_aSprites[SPRITE_WEAPON_GRENADE_BODY]);
                m_GameSkin.m_SpriteWeaponNinja = Graphics()->LoadSpriteTexture(ImgInfo, &g_pData->m_aSprites[SPRITE_WEAPON_NINJA_BODY]);
                m_GameSkin.m_SpriteWeaponLaser = Graphics()->LoadSpriteTexture(ImgInfo, &g_pData->m_aSprites[SPRITE_WEAPON_LASER_BODY]);

                m_GameSkin.m_aSpriteWeapons[0] = m_GameSkin.m_SpriteWeaponHammer;
                m_GameSkin.m_aSpriteWeapons[1] = m_GameSkin.m_SpriteWeaponGun;
                m_GameSkin.m_aSpriteWeapons[2] = m_GameSkin.m_SpriteWeaponShotgun;
                m_GameSkin.m_aSpriteWeapons[3] = m_GameSkin.m_SpriteWeaponGrenade;
                m_GameSkin.m_aSpriteWeapons[4] = m_GameSkin.m_SpriteWeaponLaser;
                m_GameSkin.m_aSpriteWeapons[5] = m_GameSkin.m_SpriteWeaponNinja;

                // particles
                for(int i = 0; i < 9; ++i)
                {
                        m_GameSkin.m_aSpriteParticles[i] = Graphics()->LoadSpriteTexture(ImgInfo, &g_pData->m_aSprites[SPRITE_PART1 + i]);
                }

                // stars
                for(int i = 0; i < 3; ++i)
                {
                        m_GameSkin.m_aSpriteStars[i] = Graphics()->LoadSpriteTexture(ImgInfo, &g_pData->m_aSprites[SPRITE_STAR1 + i]);
                }

                // projectiles
                m_GameSkin.m_SpriteWeaponGunProjectile = Graphics()->LoadSpriteTexture(ImgInfo, &g_pData->m_aSprites[SPRITE_WEAPON_GUN_PROJ]);
                m_GameSkin.m_SpriteWeaponShotgunProjectile = Graphics()->LoadSpriteTexture(ImgInfo, &g_pData->m_aSprites[SPRITE_WEAPON_SHOTGUN_PROJ]);
                m_GameSkin.m_SpriteWeaponGrenadeProjectile = Graphics()->LoadSpriteTexture(ImgInfo, &g_pData->m_aSprites[SPRITE_WEAPON_GRENADE_PROJ]);

                // these weapons have no projectiles
                m_GameSkin.m_SpriteWeaponHammerProjectile = IGraphics::CTextureHandle();
                m_GameSkin.m_SpriteWeaponNinjaProjectile = IGraphics::CTextureHandle();

                m_GameSkin.m_SpriteWeaponLaserProjectile = Graphics()->LoadSpriteTexture(ImgInfo, &g_pData->m_aSprites[SPRITE_WEAPON_LASER_PROJ]);

                m_GameSkin.m_aSpriteWeaponProjectiles[0] = m_GameSkin.m_SpriteWeaponHammerProjectile;
                m_GameSkin.m_aSpriteWeaponProjectiles[1] = m_GameSkin.m_SpriteWeaponGunProjectile;
                m_GameSkin.m_aSpriteWeaponProjectiles[2] = m_GameSkin.m_SpriteWeaponShotgunProjectile;
                m_GameSkin.m_aSpriteWeaponProjectiles[3] = m_GameSkin.m_SpriteWeaponGrenadeProjectile;
                m_GameSkin.m_aSpriteWeaponProjectiles[4] = m_GameSkin.m_SpriteWeaponLaserProjectile;
                m_GameSkin.m_aSpriteWeaponProjectiles[5] = m_GameSkin.m_SpriteWeaponNinjaProjectile;

                // muzzles
                for(int i = 0; i < 3; ++i)
                {
                        m_GameSkin.m_aSpriteWeaponGunMuzzles[i] = Graphics()->LoadSpriteTexture(ImgInfo, &g_pData->m_aSprites[SPRITE_WEAPON_GUN_MUZZLE1 + i]);
                        m_GameSkin.m_aSpriteWeaponShotgunMuzzles[i] = Graphics()->LoadSpriteTexture(ImgInfo, &g_pData->m_aSprites[SPRITE_WEAPON_SHOTGUN_MUZZLE1 + i]);
                        m_GameSkin.m_aaSpriteWeaponNinjaMuzzles[i] = Graphics()->LoadSpriteTexture(ImgInfo, &g_pData->m_aSprites[SPRITE_WEAPON_NINJA_MUZZLE1 + i]);

                        m_GameSkin.m_aaSpriteWeaponsMuzzles[1][i] = m_GameSkin.m_aSpriteWeaponGunMuzzles[i];
                        m_GameSkin.m_aaSpriteWeaponsMuzzles[2][i] = m_GameSkin.m_aSpriteWeaponShotgunMuzzles[i];
                        m_GameSkin.m_aaSpriteWeaponsMuzzles[5][i] = m_GameSkin.m_aaSpriteWeaponNinjaMuzzles[i];
                }

                // pickups
                m_GameSkin.m_SpritePickupHealth = Graphics()->LoadSpriteTexture(ImgInfo, &g_pData->m_aSprites[SPRITE_PICKUP_HEALTH]);
                m_GameSkin.m_SpritePickupArmor = Graphics()->LoadSpriteTexture(ImgInfo, &g_pData->m_aSprites[SPRITE_PICKUP_ARMOR]);
                m_GameSkin.m_SpritePickupHammer = Graphics()->LoadSpriteTexture(ImgInfo, &g_pData->m_aSprites[SPRITE_PICKUP_HAMMER]);
                m_GameSkin.m_SpritePickupGun = Graphics()->LoadSpriteTexture(ImgInfo, &g_pData->m_aSprites[SPRITE_PICKUP_GUN]);
                m_GameSkin.m_SpritePickupShotgun = Graphics()->LoadSpriteTexture(ImgInfo, &g_pData->m_aSprites[SPRITE_PICKUP_SHOTGUN]);
                m_GameSkin.m_SpritePickupGrenade = Graphics()->LoadSpriteTexture(ImgInfo, &g_pData->m_aSprites[SPRITE_PICKUP_GRENADE]);
                m_GameSkin.m_SpritePickupLaser = Graphics()->LoadSpriteTexture(ImgInfo, &g_pData->m_aSprites[SPRITE_PICKUP_LASER]);
                m_GameSkin.m_SpritePickupNinja = Graphics()->LoadSpriteTexture(ImgInfo, &g_pData->m_aSprites[SPRITE_PICKUP_NINJA]);
                m_GameSkin.m_SpritePickupArmorShotgun = Graphics()->LoadSpriteTexture(ImgInfo, &g_pData->m_aSprites[SPRITE_PICKUP_ARMOR_SHOTGUN]);
                m_GameSkin.m_SpritePickupArmorGrenade = Graphics()->LoadSpriteTexture(ImgInfo, &g_pData->m_aSprites[SPRITE_PICKUP_ARMOR_GRENADE]);
                m_GameSkin.m_SpritePickupArmorNinja = Graphics()->LoadSpriteTexture(ImgInfo, &g_pData->m_aSprites[SPRITE_PICKUP_ARMOR_NINJA]);
                m_GameSkin.m_SpritePickupArmorLaser = Graphics()->LoadSpriteTexture(ImgInfo, &g_pData->m_aSprites[SPRITE_PICKUP_ARMOR_LASER]);

                m_GameSkin.m_aSpritePickupWeapons[0] = m_GameSkin.m_SpritePickupHammer;
                m_GameSkin.m_aSpritePickupWeapons[1] = m_GameSkin.m_SpritePickupGun;
                m_GameSkin.m_aSpritePickupWeapons[2] = m_GameSkin.m_SpritePickupShotgun;
                m_GameSkin.m_aSpritePickupWeapons[3] = m_GameSkin.m_SpritePickupGrenade;
                m_GameSkin.m_aSpritePickupWeapons[4] = m_GameSkin.m_SpritePickupLaser;
                m_GameSkin.m_aSpritePickupWeapons[5] = m_GameSkin.m_SpritePickupNinja;

                m_GameSkin.m_aSpritePickupWeaponArmor[0] = m_GameSkin.m_SpritePickupArmorShotgun;
                m_GameSkin.m_aSpritePickupWeaponArmor[1] = m_GameSkin.m_SpritePickupArmorGrenade;
                m_GameSkin.m_aSpritePickupWeaponArmor[2] = m_GameSkin.m_SpritePickupArmorNinja;
                m_GameSkin.m_aSpritePickupWeaponArmor[3] = m_GameSkin.m_SpritePickupArmorLaser;

                // flags
                m_GameSkin.m_SpriteFlagBlue = Graphics()->LoadSpriteTexture(ImgInfo, &g_pData->m_aSprites[SPRITE_FLAG_BLUE]);
                m_GameSkin.m_SpriteFlagRed = Graphics()->LoadSpriteTexture(ImgInfo, &g_pData->m_aSprites[SPRITE_FLAG_RED]);

                // ninja bar (0.7)
                if(!Graphics()->IsSpriteTextureFullyTransparent(ImgInfo, &client_data7::g_pData->m_aSprites[client_data7::SPRITE_NINJA_BAR_FULL_LEFT]) ||
                        !Graphics()->IsSpriteTextureFullyTransparent(ImgInfo, &client_data7::g_pData->m_aSprites[client_data7::SPRITE_NINJA_BAR_FULL]) ||
                        !Graphics()->IsSpriteTextureFullyTransparent(ImgInfo, &client_data7::g_pData->m_aSprites[client_data7::SPRITE_NINJA_BAR_EMPTY]) ||
                        !Graphics()->IsSpriteTextureFullyTransparent(ImgInfo, &client_data7::g_pData->m_aSprites[client_data7::SPRITE_NINJA_BAR_EMPTY_RIGHT]))
                {
                        m_GameSkin.m_SpriteNinjaBarFullLeft = Graphics()->LoadSpriteTexture(ImgInfo, &client_data7::g_pData->m_aSprites[client_data7::SPRITE_NINJA_BAR_FULL_LEFT]);
                        m_GameSkin.m_SpriteNinjaBarFull = Graphics()->LoadSpriteTexture(ImgInfo, &client_data7::g_pData->m_aSprites[client_data7::SPRITE_NINJA_BAR_FULL]);
                        m_GameSkin.m_SpriteNinjaBarEmpty = Graphics()->LoadSpriteTexture(ImgInfo, &client_data7::g_pData->m_aSprites[client_data7::SPRITE_NINJA_BAR_EMPTY]);
                        m_GameSkin.m_SpriteNinjaBarEmptyRight = Graphics()->LoadSpriteTexture(ImgInfo, &client_data7::g_pData->m_aSprites[client_data7::SPRITE_NINJA_BAR_EMPTY_RIGHT]);
                }

                m_GameSkinLoaded = true;
        }
        ImgInfo.Free();
}

void CGameClient::LoadEmoticonsSkin(const char *pPath, bool AsDir)
{
        if(m_EmoticonsSkinLoaded)
        {
                for(auto &SpriteEmoticon : m_EmoticonsSkin.m_aSpriteEmoticons)
                        Graphics()->UnloadTexture(&SpriteEmoticon);

                m_EmoticonsSkinLoaded = false;
        }

        char aPath[IO_MAX_PATH_LENGTH];
        bool IsDefault = false;
        if(str_comp(pPath, "default") == 0)
        {
                str_copy(aPath, g_pData->m_aImages[IMAGE_EMOTICONS].m_pFilename);
                IsDefault = true;
        }
        else
        {
                if(AsDir)
                        str_format(aPath, sizeof(aPath), "assets/emoticons/%s/%s", pPath, g_pData->m_aImages[IMAGE_EMOTICONS].m_pFilename);
                else
                        str_format(aPath, sizeof(aPath), "assets/emoticons/%s.png", pPath);
        }

        CImageInfo ImgInfo;
        bool PngLoaded = Graphics()->LoadPng(ImgInfo, aPath, IStorage::TYPE_ALL);
        if(!PngLoaded && !IsDefault)
        {
                if(AsDir)
                        LoadEmoticonsSkin("default");
                else
                        LoadEmoticonsSkin(pPath, true);
        }
        else if(PngLoaded && Graphics()->CheckImageDivisibility(aPath, ImgInfo, g_pData->m_aSprites[SPRITE_OOP].m_pSet->m_Gridx, g_pData->m_aSprites[SPRITE_OOP].m_pSet->m_Gridy, true) && Graphics()->IsImageFormatRgba(aPath, ImgInfo))
        {
                for(int i = 0; i < 16; ++i)
                        m_EmoticonsSkin.m_aSpriteEmoticons[i] = Graphics()->LoadSpriteTexture(ImgInfo, &g_pData->m_aSprites[SPRITE_OOP + i]);

                m_EmoticonsSkinLoaded = true;
        }
        ImgInfo.Free();
}

void CGameClient::LoadParticlesSkin(const char *pPath, bool AsDir)
{
        if(m_ParticlesSkinLoaded)
        {
                Graphics()->UnloadTexture(&m_ParticlesSkin.m_SpriteParticleSlice);
                Graphics()->UnloadTexture(&m_ParticlesSkin.m_SpriteParticleBall);
                for(auto &SpriteParticleSplat : m_ParticlesSkin.m_aSpriteParticleSplat)
                        Graphics()->UnloadTexture(&SpriteParticleSplat);
                Graphics()->UnloadTexture(&m_ParticlesSkin.m_SpriteParticleSmoke);
                Graphics()->UnloadTexture(&m_ParticlesSkin.m_SpriteParticleShell);
                Graphics()->UnloadTexture(&m_ParticlesSkin.m_SpriteParticleExpl);
                Graphics()->UnloadTexture(&m_ParticlesSkin.m_SpriteParticleAirJump);
                Graphics()->UnloadTexture(&m_ParticlesSkin.m_SpriteParticleHit);

                for(auto &SpriteParticle : m_ParticlesSkin.m_aSpriteParticles)
                        SpriteParticle = IGraphics::CTextureHandle();

                m_ParticlesSkinLoaded = false;
        }

        char aPath[IO_MAX_PATH_LENGTH];
        bool IsDefault = false;
        if(str_comp(pPath, "default") == 0)
        {
                str_copy(aPath, g_pData->m_aImages[IMAGE_PARTICLES].m_pFilename);
                IsDefault = true;
        }
        else
        {
                if(AsDir)
                        str_format(aPath, sizeof(aPath), "assets/particles/%s/%s", pPath, g_pData->m_aImages[IMAGE_PARTICLES].m_pFilename);
                else
                        str_format(aPath, sizeof(aPath), "assets/particles/%s.png", pPath);
        }

        CImageInfo ImgInfo;
        bool PngLoaded = Graphics()->LoadPng(ImgInfo, aPath, IStorage::TYPE_ALL);
        if(!PngLoaded && !IsDefault)
        {
                if(AsDir)
                        LoadParticlesSkin("default");
                else
                        LoadParticlesSkin(pPath, true);
        }
        else if(PngLoaded && Graphics()->CheckImageDivisibility(aPath, ImgInfo, g_pData->m_aSprites[SPRITE_PART_SLICE].m_pSet->m_Gridx, g_pData->m_aSprites[SPRITE_PART_SLICE].m_pSet->m_Gridy, true) && Graphics()->IsImageFormatRgba(aPath, ImgInfo))
        {
                m_ParticlesSkin.m_SpriteParticleSlice = Graphics()->LoadSpriteTexture(ImgInfo, &g_pData->m_aSprites[SPRITE_PART_SLICE]);
                m_ParticlesSkin.m_SpriteParticleBall = Graphics()->LoadSpriteTexture(ImgInfo, &g_pData->m_aSprites[SPRITE_PART_BALL]);
                for(int i = 0; i < 3; ++i)
                        m_ParticlesSkin.m_aSpriteParticleSplat[i] = Graphics()->LoadSpriteTexture(ImgInfo, &g_pData->m_aSprites[SPRITE_PART_SPLAT01 + i]);
                m_ParticlesSkin.m_SpriteParticleSmoke = Graphics()->LoadSpriteTexture(ImgInfo, &g_pData->m_aSprites[SPRITE_PART_SMOKE]);
                m_ParticlesSkin.m_SpriteParticleShell = Graphics()->LoadSpriteTexture(ImgInfo, &g_pData->m_aSprites[SPRITE_PART_SHELL]);
                m_ParticlesSkin.m_SpriteParticleExpl = Graphics()->LoadSpriteTexture(ImgInfo, &g_pData->m_aSprites[SPRITE_PART_EXPL01]);
                m_ParticlesSkin.m_SpriteParticleAirJump = Graphics()->LoadSpriteTexture(ImgInfo, &g_pData->m_aSprites[SPRITE_PART_AIRJUMP]);
                m_ParticlesSkin.m_SpriteParticleHit = Graphics()->LoadSpriteTexture(ImgInfo, &g_pData->m_aSprites[SPRITE_PART_HIT01]);

                m_ParticlesSkin.m_aSpriteParticles[0] = m_ParticlesSkin.m_SpriteParticleSlice;
                m_ParticlesSkin.m_aSpriteParticles[1] = m_ParticlesSkin.m_SpriteParticleBall;
                for(int i = 0; i < 3; ++i)
                        m_ParticlesSkin.m_aSpriteParticles[2 + i] = m_ParticlesSkin.m_aSpriteParticleSplat[i];
                m_ParticlesSkin.m_aSpriteParticles[5] = m_ParticlesSkin.m_SpriteParticleSmoke;
                m_ParticlesSkin.m_aSpriteParticles[6] = m_ParticlesSkin.m_SpriteParticleShell;
                m_ParticlesSkin.m_aSpriteParticles[7] = m_ParticlesSkin.m_SpriteParticleExpl;
                m_ParticlesSkin.m_aSpriteParticles[8] = m_ParticlesSkin.m_SpriteParticleAirJump;
                m_ParticlesSkin.m_aSpriteParticles[9] = m_ParticlesSkin.m_SpriteParticleHit;

                m_ParticlesSkinLoaded = true;
        }
        ImgInfo.Free();
}

void CGameClient::LoadHudSkin(const char *pPath, bool AsDir)
{
        if(m_HudSkinLoaded)
        {
                Graphics()->UnloadTexture(&m_HudSkin.m_SpriteHudAirjump);
                Graphics()->UnloadTexture(&m_HudSkin.m_SpriteHudAirjumpEmpty);
                Graphics()->UnloadTexture(&m_HudSkin.m_SpriteHudSolo);
                Graphics()->UnloadTexture(&m_HudSkin.m_SpriteHudCollisionDisabled);
                Graphics()->UnloadTexture(&m_HudSkin.m_SpriteHudEndlessJump);
                Graphics()->UnloadTexture(&m_HudSkin.m_SpriteHudEndlessHook);
                Graphics()->UnloadTexture(&m_HudSkin.m_SpriteHudJetpack);
                Graphics()->UnloadTexture(&m_HudSkin.m_SpriteHudFreezeBarFullLeft);
                Graphics()->UnloadTexture(&m_HudSkin.m_SpriteHudFreezeBarFull);
                Graphics()->UnloadTexture(&m_HudSkin.m_SpriteHudFreezeBarEmpty);
                Graphics()->UnloadTexture(&m_HudSkin.m_SpriteHudFreezeBarEmptyRight);
                Graphics()->UnloadTexture(&m_HudSkin.m_SpriteHudNinjaBarFullLeft);
                Graphics()->UnloadTexture(&m_HudSkin.m_SpriteHudNinjaBarFull);
                Graphics()->UnloadTexture(&m_HudSkin.m_SpriteHudNinjaBarEmpty);
                Graphics()->UnloadTexture(&m_HudSkin.m_SpriteHudNinjaBarEmptyRight);
                Graphics()->UnloadTexture(&m_HudSkin.m_SpriteHudHookHitDisabled);
                Graphics()->UnloadTexture(&m_HudSkin.m_SpriteHudHammerHitDisabled);
                Graphics()->UnloadTexture(&m_HudSkin.m_SpriteHudShotgunHitDisabled);
                Graphics()->UnloadTexture(&m_HudSkin.m_SpriteHudGrenadeHitDisabled);
                Graphics()->UnloadTexture(&m_HudSkin.m_SpriteHudLaserHitDisabled);
                Graphics()->UnloadTexture(&m_HudSkin.m_SpriteHudGunHitDisabled);
                Graphics()->UnloadTexture(&m_HudSkin.m_SpriteHudDeepFrozen);
                Graphics()->UnloadTexture(&m_HudSkin.m_SpriteHudLiveFrozen);
                Graphics()->UnloadTexture(&m_HudSkin.m_SpriteHudTeleportGrenade);
                Graphics()->UnloadTexture(&m_HudSkin.m_SpriteHudTeleportGun);
                Graphics()->UnloadTexture(&m_HudSkin.m_SpriteHudTeleportLaser);
                Graphics()->UnloadTexture(&m_HudSkin.m_SpriteHudPracticeMode);
                Graphics()->UnloadTexture(&m_HudSkin.m_SpriteHudLockMode);
                Graphics()->UnloadTexture(&m_HudSkin.m_SpriteHudTeam0Mode);
                Graphics()->UnloadTexture(&m_HudSkin.m_SpriteHudDummyHammer);
                Graphics()->UnloadTexture(&m_HudSkin.m_SpriteHudDummyCopy);
                m_HudSkinLoaded = false;
        }

        char aPath[IO_MAX_PATH_LENGTH];
        bool IsDefault = false;
        if(str_comp(pPath, "default") == 0)
        {
                str_copy(aPath, g_pData->m_aImages[IMAGE_HUD].m_pFilename);
                IsDefault = true;
        }
        else
        {
                if(AsDir)
                        str_format(aPath, sizeof(aPath), "assets/hud/%s/%s", pPath, g_pData->m_aImages[IMAGE_HUD].m_pFilename);
                else
                        str_format(aPath, sizeof(aPath), "assets/hud/%s.png", pPath);
        }

        CImageInfo ImgInfo;
        bool PngLoaded = Graphics()->LoadPng(ImgInfo, aPath, IStorage::TYPE_ALL);
        if(!PngLoaded && !IsDefault)
        {
                if(AsDir)
                        LoadHudSkin("default");
                else
                        LoadHudSkin(pPath, true);
        }
        else if(PngLoaded && Graphics()->CheckImageDivisibility(aPath, ImgInfo, g_pData->m_aSprites[SPRITE_HUD_AIRJUMP].m_pSet->m_Gridx, g_pData->m_aSprites[SPRITE_HUD_AIRJUMP].m_pSet->m_Gridy, true) && Graphics()->IsImageFormatRgba(aPath, ImgInfo))
        {
                m_HudSkin.m_SpriteHudAirjump = Graphics()->LoadSpriteTexture(ImgInfo, &g_pData->m_aSprites[SPRITE_HUD_AIRJUMP]);
                m_HudSkin.m_SpriteHudAirjumpEmpty = Graphics()->LoadSpriteTexture(ImgInfo, &g_pData->m_aSprites[SPRITE_HUD_AIRJUMP_EMPTY]);
                m_HudSkin.m_SpriteHudSolo = Graphics()->LoadSpriteTexture(ImgInfo, &g_pData->m_aSprites[SPRITE_HUD_SOLO]);
                m_HudSkin.m_SpriteHudCollisionDisabled = Graphics()->LoadSpriteTexture(ImgInfo, &g_pData->m_aSprites[SPRITE_HUD_COLLISION_DISABLED]);
                m_HudSkin.m_SpriteHudEndlessJump = Graphics()->LoadSpriteTexture(ImgInfo, &g_pData->m_aSprites[SPRITE_HUD_ENDLESS_JUMP]);
                m_HudSkin.m_SpriteHudEndlessHook = Graphics()->LoadSpriteTexture(ImgInfo, &g_pData->m_aSprites[SPRITE_HUD_ENDLESS_HOOK]);
                m_HudSkin.m_SpriteHudJetpack = Graphics()->LoadSpriteTexture(ImgInfo, &g_pData->m_aSprites[SPRITE_HUD_JETPACK]);
                m_HudSkin.m_SpriteHudFreezeBarFullLeft = Graphics()->LoadSpriteTexture(ImgInfo, &g_pData->m_aSprites[SPRITE_HUD_FREEZE_BAR_FULL_LEFT]);
                m_HudSkin.m_SpriteHudFreezeBarFull = Graphics()->LoadSpriteTexture(ImgInfo, &g_pData->m_aSprites[SPRITE_HUD_FREEZE_BAR_FULL]);
                m_HudSkin.m_SpriteHudFreezeBarEmpty = Graphics()->LoadSpriteTexture(ImgInfo, &g_pData->m_aSprites[SPRITE_HUD_FREEZE_BAR_EMPTY]);
                m_HudSkin.m_SpriteHudFreezeBarEmptyRight = Graphics()->LoadSpriteTexture(ImgInfo, &g_pData->m_aSprites[SPRITE_HUD_FREEZE_BAR_EMPTY_RIGHT]);
                m_HudSkin.m_SpriteHudNinjaBarFullLeft = Graphics()->LoadSpriteTexture(ImgInfo, &g_pData->m_aSprites[SPRITE_HUD_NINJA_BAR_FULL_LEFT]);
                m_HudSkin.m_SpriteHudNinjaBarFull = Graphics()->LoadSpriteTexture(ImgInfo, &g_pData->m_aSprites[SPRITE_HUD_NINJA_BAR_FULL]);
                m_HudSkin.m_SpriteHudNinjaBarEmpty = Graphics()->LoadSpriteTexture(ImgInfo, &g_pData->m_aSprites[SPRITE_HUD_NINJA_BAR_EMPTY]);
                m_HudSkin.m_SpriteHudNinjaBarEmptyRight = Graphics()->LoadSpriteTexture(ImgInfo, &g_pData->m_aSprites[SPRITE_HUD_NINJA_BAR_EMPTY_RIGHT]);
                m_HudSkin.m_SpriteHudHookHitDisabled = Graphics()->LoadSpriteTexture(ImgInfo, &g_pData->m_aSprites[SPRITE_HUD_HOOK_HIT_DISABLED]);
                m_HudSkin.m_SpriteHudHammerHitDisabled = Graphics()->LoadSpriteTexture(ImgInfo, &g_pData->m_aSprites[SPRITE_HUD_HAMMER_HIT_DISABLED]);
                m_HudSkin.m_SpriteHudShotgunHitDisabled = Graphics()->LoadSpriteTexture(ImgInfo, &g_pData->m_aSprites[SPRITE_HUD_SHOTGUN_HIT_DISABLED]);
                m_HudSkin.m_SpriteHudGrenadeHitDisabled = Graphics()->LoadSpriteTexture(ImgInfo, &g_pData->m_aSprites[SPRITE_HUD_GRENADE_HIT_DISABLED]);
                m_HudSkin.m_SpriteHudLaserHitDisabled = Graphics()->LoadSpriteTexture(ImgInfo, &g_pData->m_aSprites[SPRITE_HUD_LASER_HIT_DISABLED]);
                m_HudSkin.m_SpriteHudGunHitDisabled = Graphics()->LoadSpriteTexture(ImgInfo, &g_pData->m_aSprites[SPRITE_HUD_GUN_HIT_DISABLED]);
                m_HudSkin.m_SpriteHudDeepFrozen = Graphics()->LoadSpriteTexture(ImgInfo, &g_pData->m_aSprites[SPRITE_HUD_DEEP_FROZEN]);
                m_HudSkin.m_SpriteHudLiveFrozen = Graphics()->LoadSpriteTexture(ImgInfo, &g_pData->m_aSprites[SPRITE_HUD_LIVE_FROZEN]);
                m_HudSkin.m_SpriteHudTeleportGrenade = Graphics()->LoadSpriteTexture(ImgInfo, &g_pData->m_aSprites[SPRITE_HUD_TELEPORT_GRENADE]);
                m_HudSkin.m_SpriteHudTeleportGun = Graphics()->LoadSpriteTexture(ImgInfo, &g_pData->m_aSprites[SPRITE_HUD_TELEPORT_GUN]);
                m_HudSkin.m_SpriteHudTeleportLaser = Graphics()->LoadSpriteTexture(ImgInfo, &g_pData->m_aSprites[SPRITE_HUD_TELEPORT_LASER]);
                m_HudSkin.m_SpriteHudPracticeMode = Graphics()->LoadSpriteTexture(ImgInfo, &g_pData->m_aSprites[SPRITE_HUD_PRACTICE_MODE]);
                m_HudSkin.m_SpriteHudLockMode = Graphics()->LoadSpriteTexture(ImgInfo, &g_pData->m_aSprites[SPRITE_HUD_LOCK_MODE]);
                m_HudSkin.m_SpriteHudTeam0Mode = Graphics()->LoadSpriteTexture(ImgInfo, &g_pData->m_aSprites[SPRITE_HUD_TEAM0_MODE]);
                m_HudSkin.m_SpriteHudDummyHammer = Graphics()->LoadSpriteTexture(ImgInfo, &g_pData->m_aSprites[SPRITE_HUD_DUMMY_HAMMER]);
                m_HudSkin.m_SpriteHudDummyCopy = Graphics()->LoadSpriteTexture(ImgInfo, &g_pData->m_aSprites[SPRITE_HUD_DUMMY_COPY]);

                m_HudSkinLoaded = true;
        }
        ImgInfo.Free();
}

void CGameClient::LoadExtrasSkin(const char *pPath, bool AsDir)
{
        if(m_ExtrasSkinLoaded)
        {
                Graphics()->UnloadTexture(&m_ExtrasSkin.m_SpriteParticleSnowflake);
                Graphics()->UnloadTexture(&m_ExtrasSkin.m_SpriteParticleSparkle);
                Graphics()->UnloadTexture(&m_ExtrasSkin.m_SpritePulley);
                Graphics()->UnloadTexture(&m_ExtrasSkin.m_SpriteHectagon);

                for(auto &SpriteParticle : m_ExtrasSkin.m_aSpriteParticles)
                        SpriteParticle = IGraphics::CTextureHandle();

                m_ExtrasSkinLoaded = false;
        }

        char aPath[IO_MAX_PATH_LENGTH];
        bool IsDefault = false;
        if(str_comp(pPath, "default") == 0)
        {
                str_copy(aPath, g_pData->m_aImages[IMAGE_EXTRAS].m_pFilename);
                IsDefault = true;
        }
        else
        {
                if(AsDir)
                        str_format(aPath, sizeof(aPath), "assets/extras/%s/%s", pPath, g_pData->m_aImages[IMAGE_EXTRAS].m_pFilename);
                else
                        str_format(aPath, sizeof(aPath), "assets/extras/%s.png", pPath);
        }

        CImageInfo ImgInfo;
        bool PngLoaded = Graphics()->LoadPng(ImgInfo, aPath, IStorage::TYPE_ALL);
        if(!PngLoaded && !IsDefault)
        {
                if(AsDir)
                        LoadExtrasSkin("default");
                else
                        LoadExtrasSkin(pPath, true);
        }
        else if(PngLoaded && Graphics()->CheckImageDivisibility(aPath, ImgInfo, g_pData->m_aSprites[SPRITE_PART_SNOWFLAKE].m_pSet->m_Gridx, g_pData->m_aSprites[SPRITE_PART_SNOWFLAKE].m_pSet->m_Gridy, true) && Graphics()->IsImageFormatRgba(aPath, ImgInfo))
        {
                m_ExtrasSkin.m_SpriteParticleSnowflake = Graphics()->LoadSpriteTexture(ImgInfo, &g_pData->m_aSprites[SPRITE_PART_SNOWFLAKE]);
                m_ExtrasSkin.m_SpriteParticleSparkle = Graphics()->LoadSpriteTexture(ImgInfo, &g_pData->m_aSprites[SPRITE_PART_SPARKLE]);
                m_ExtrasSkin.m_SpritePulley = Graphics()->LoadSpriteTexture(ImgInfo, &g_pData->m_aSprites[SPRITE_PART_PULLEY]);
                m_ExtrasSkin.m_SpriteHectagon = Graphics()->LoadSpriteTexture(ImgInfo, &g_pData->m_aSprites[SPRITE_PART_HECTAGON]);

                m_ExtrasSkin.m_aSpriteParticles[0] = m_ExtrasSkin.m_SpriteParticleSnowflake;
                m_ExtrasSkin.m_aSpriteParticles[1] = m_ExtrasSkin.m_SpriteParticleSparkle;
                m_ExtrasSkin.m_aSpriteParticles[2] = m_ExtrasSkin.m_SpritePulley;
                m_ExtrasSkin.m_aSpriteParticles[3] = m_ExtrasSkin.m_SpriteHectagon;

                m_ExtrasSkinLoaded = true;
        }
        ImgInfo.Free();
}

void CGameClient::ApplyMioNameProtectSkin(const std::shared_ptr<CManagedTeeRenderInfo> &pInfo)
{
    if(!g_Config.m_ClMioNameProtect || !pInfo->m_MioLocalIdentity) return;
    CTeeRenderInfo &Info=pInfo->TeeRenderInfo();
    if(!pInfo->m_pMioUnprotected) pInfo->m_pMioUnprotected=std::make_unique<CTeeRenderInfo>(Info);
    ApplyMioNameProtectSkin(Info);
}

void CGameClient::ApplyMioNameProtectSkin(CTeeRenderInfo &Info)
{
    if(!g_Config.m_ClMioNameProtect) return;
    const char *pName=CSkin::IsValidName(g_Config.m_ClMioNameProtectSkin)?g_Config.m_ClMioNameProtectSkin:"default";
    Info.Apply(m_Skins.Find(pName));
    Info.ApplyColors(false,0,0);
    const CSkins7::CSkin *pSeven=nullptr;
    for(const auto &Skin:m_Skins7.GetSkins()) if(str_comp(Skin.m_aName,pName)==0) { pSeven=&Skin; break; }
    if(!pSeven) for(const auto &Skin:m_Skins7.GetSkins()) if(str_comp(Skin.m_aName,"default")==0) { pSeven=&Skin; break; }
    for(auto &Sixup:Info.m_aSixup)
    {
        Sixup.Reset();
        for(int Part=0;Part<protocol7::NUM_SKINPARTS;++Part)
        {
            const auto *pPart=pSeven?pSeven->m_apParts[Part]:m_Skins7.FindDefaultSkinPart(Part);
            pPart->ApplyTo(Sixup);
            m_Skins7.ApplyColorTo(Sixup,pSeven && pSeven->m_aUseCustomColors[Part],pSeven?pSeven->m_aPartColors[Part]:0,Part);
        }
    }
}

void CGameClient::RefreshSkin(const std::shared_ptr<CManagedTeeRenderInfo> &pManagedTeeRenderInfo)
{
        pManagedTeeRenderInfo->RestoreMioIdentity();
        CTeeRenderInfo &TeeInfo = pManagedTeeRenderInfo->TeeRenderInfo();
        const CSkinDescriptor &SkinDescriptor = pManagedTeeRenderInfo->SkinDescriptor();

        if(SkinDescriptor.m_Flags & CSkinDescriptor::FLAG_SIX)
        {
                TeeInfo.Apply(m_Skins.Find(SkinDescriptor.m_aSkinName));
        }

        if(SkinDescriptor.m_Flags & CSkinDescriptor::FLAG_SEVEN)
        {
                for(int Dummy = 0; Dummy < NUM_DUMMIES; Dummy++)
                {
                        for(int Part = 0; Part < protocol7::NUM_SKINPARTS; Part++)
                        {
                                m_Skins7.FindSkinPart(Part, SkinDescriptor.m_aSixup[Dummy].m_aaSkinPartNames[Part], true)->ApplyTo(TeeInfo.m_aSixup[Dummy]);

                                if(SkinDescriptor.m_aSixup[Dummy].m_XmasHat)
                                {
                                        TeeInfo.m_aSixup[Dummy].m_HatTexture = m_Skins7.XmasHatTexture();
                                }
                                else
                                {
                                        TeeInfo.m_aSixup[Dummy].m_HatTexture.Invalidate();
                                }

                                if(SkinDescriptor.m_aSixup[Dummy].m_BotDecoration)
                                {
                                        TeeInfo.m_aSixup[Dummy].m_BotTexture = m_Skins7.BotDecorationTexture();
                                }
                                else
                                {
                                        TeeInfo.m_aSixup[Dummy].m_BotTexture.Invalidate();
                                }
                        }
                }
        }

        ApplyMioNameProtectSkin(pManagedTeeRenderInfo);
        if(SkinDescriptor.m_Flags != 0 && pManagedTeeRenderInfo->m_RefreshCallback)
        {
                pManagedTeeRenderInfo->m_RefreshCallback();
        }
}

void CGameClient::RefreshSkins(int SkinDescriptorFlags)
{
        dbg_assert(SkinDescriptorFlags != 0, "SkinDescriptorFlags invalid");

        const auto SkinStartLoadTime = time_get_nanoseconds();
        const auto &&ProgressCallback = [&]() {
                // if skin refreshing takes to long, swap to a loading screen
                if(time_get_nanoseconds() - SkinStartLoadTime > 500ms)
                {
                        m_Menus.RenderLoading(Localize("Loading skin files"), "", 0);
                }
        };
        if(SkinDescriptorFlags & CSkinDescriptor::FLAG_SIX)
        {
                m_Skins.Refresh(ProgressCallback);
        }
        if(SkinDescriptorFlags & CSkinDescriptor::FLAG_SEVEN)
        {
                m_Skins7.Refresh(ProgressCallback);
        }

        for(std::shared_ptr<CManagedTeeRenderInfo> &pManagedTeeRenderInfo : m_vpManagedTeeRenderInfos)
        {
                if(!(pManagedTeeRenderInfo->SkinDescriptor().m_Flags & SkinDescriptorFlags))
                {
                        continue;
                }
                RefreshSkin(pManagedTeeRenderInfo);
        }
}

void CGameClient::OnSkinUpdate(const char *pSkinName)
{
        // If the refreshed skin's name starts with the current skin prefix, we also have to
        // refresh skins matching the unprefixed skin name, e.g. if "santa_cammo" is refreshed
        // with prefix "santa" we need to refresh both "santa_cammo" and "cammo".
        const char *pSkinPrefix = m_Skins.SkinPrefix();
        const int SkinPrefixLength = str_length(pSkinPrefix);
        char aSkinNameWithoutPrefix[MAX_SKIN_LENGTH];
        if(SkinPrefixLength > 0 &&
                str_comp_num(pSkinName, pSkinPrefix, SkinPrefixLength) == 0 &&
                pSkinName[SkinPrefixLength] == '_' &&
                pSkinName[SkinPrefixLength + 1] != '\0')
        {
                str_copy(aSkinNameWithoutPrefix, &pSkinName[SkinPrefixLength + 1]);
        }
        else
        {
                aSkinNameWithoutPrefix[0] = '\0';
        }
        const auto &&NameMatches = [&](const char *pCheckName) {
                if(str_comp(pCheckName, pSkinName) == 0)
                {
                        return true;
                }
                if(aSkinNameWithoutPrefix[0] != '\0' &&
                        str_comp(pCheckName, aSkinNameWithoutPrefix) == 0)
                {
                        return true;
                }
                return false;
        };

        for(std::shared_ptr<CManagedTeeRenderInfo> &pManagedTeeRenderInfo : m_vpManagedTeeRenderInfos)
        {
                if(!(pManagedTeeRenderInfo->SkinDescriptor().m_Flags & CSkinDescriptor::FLAG_SIX) ||
                        !NameMatches(pManagedTeeRenderInfo->SkinDescriptor().m_aSkinName))
                {
                        continue;
                }
                RefreshSkin(pManagedTeeRenderInfo);
        }
}

std::shared_ptr<CManagedTeeRenderInfo> CGameClient::CreateManagedTeeRenderInfo(const CTeeRenderInfo &TeeRenderInfo, const CSkinDescriptor &SkinDescriptor)
{
        std::shared_ptr<CManagedTeeRenderInfo> pManagedTeeRenderInfo = std::make_shared<CManagedTeeRenderInfo>(TeeRenderInfo, SkinDescriptor);
        RefreshSkin(pManagedTeeRenderInfo);
        m_vpManagedTeeRenderInfos.emplace_back(pManagedTeeRenderInfo);
        return pManagedTeeRenderInfo;
}

std::shared_ptr<CManagedTeeRenderInfo> CGameClient::CreateManagedTeeRenderInfo(const CClientData &Client)
{
        const CTeeRenderInfo &Original=Client.m_pSkinInfo && Client.m_pSkinInfo->m_pMioUnprotected ? *Client.m_pSkinInfo->m_pMioUnprotected : Client.m_RenderInfo;
        auto pInfo=CreateManagedTeeRenderInfo(Original,Client.ToSkinDescriptor());
        pInfo->m_MioLocalIdentity=Client.ClientId()>=0 && (Client.ClientId()==m_aLocalIds[0] || Client.ClientId()==m_aLocalIds[1]);
        RefreshSkin(pInfo);
        return pInfo;
}

void CGameClient::UpdateManagedTeeRenderInfos()
{
        while(!m_vpManagedTeeRenderInfos.empty())
        {
                auto UnusedInfo = std::find_if(m_vpManagedTeeRenderInfos.begin(), m_vpManagedTeeRenderInfos.end(), [&](const auto &pItem) {
                        return pItem.use_count() <= 1;
                });
                if(UnusedInfo == m_vpManagedTeeRenderInfos.end())
                {
                        break;
                }
                m_vpManagedTeeRenderInfos.erase(UnusedInfo);
        }
}

void CGameClient::CollectManagedTeeRenderInfos(const std::function<void(const char *pSkinName)> &ActiveSkinAcceptor)
{
        for(const std::shared_ptr<CManagedTeeRenderInfo> &pManagedTeeRenderInfo : m_vpManagedTeeRenderInfos)
        {
                if(pManagedTeeRenderInfo->m_SkinDescriptor.m_Flags & CSkinDescriptor::FLAG_SIX)
                {
                        ActiveSkinAcceptor(pManagedTeeRenderInfo->m_SkinDescriptor.m_aSkinName);
                }
        }
}

void CGameClient::ConchainRefreshSkins(IConsole::IResult *pResult, void *pUserData, IConsole::FCommandCallback pfnCallback, void *pCallbackUserData)
{
        CGameClient *pThis = static_cast<CGameClient *>(pUserData);
        pfnCallback(pResult, pCallbackUserData);
        if(pResult->NumArguments() && pThis->m_Menus.IsInit())
        {
                pThis->RefreshSkins(CSkinDescriptor::FLAG_SIX);
        }
}

void CGameClient::ConchainRefreshEventSkins(IConsole::IResult *pResult, void *pUserData, IConsole::FCommandCallback pfnCallback, void *pCallbackUserData)
{
        CGameClient *pThis = static_cast<CGameClient *>(pUserData);
        pfnCallback(pResult, pCallbackUserData);
        if(pResult->NumArguments() && pThis->m_Menus.IsInit())
        {
                pThis->m_Skins.RefreshEventSkins();
                pThis->RefreshSkins(CSkinDescriptor::FLAG_SIX);
        }
}

static bool UnknownMapSettingCallback(const char *pCommand, void *pUser)
{
        return true;
}

void CGameClient::LoadMapSettings()
{
        m_MapBugs = CMapBugs::Create(Map()->BaseName(), Map()->Size(), Map()->Sha256());

        // Reset Tunezones
        for(int TuneZone = 0; TuneZone < TuneZone::NUM; TuneZone++)
        {
                TuningList()[TuneZone] = CTuningParams::DEFAULT;
                TuningList()[TuneZone].Set("gun_curvature", 0);
                TuningList()[TuneZone].Set("gun_speed", 1400);
                TuningList()[TuneZone].Set("shotgun_curvature", 0);
                TuningList()[TuneZone].Set("shotgun_speed", 500);
                TuningList()[TuneZone].Set("shotgun_speeddiff", 0);
        }
        TuningList()[250] = TuningList()[0];
        TuningList()[250].Set("gun_curvature", 6);

        // Load map tunings
        int Start, Num;
        Map()->GetType(MAPITEMTYPE_INFO, &Start, &Num);
        for(int i = Start; i < Start + Num; i++)
        {
                int ItemId;
                CMapItemInfoSettings *pItem = (CMapItemInfoSettings *)Map()->GetItem(i, nullptr, &ItemId);
                int ItemSize = Map()->GetItemSize(i);
                if(!pItem || ItemId != 0)
                        continue;

                if(ItemSize < (int)sizeof(CMapItemInfoSettings))
                        break;
                if(!(pItem->m_Settings > -1))
                        break;

                int Size = Map()->GetDataSize(pItem->m_Settings);
                char *pSettings = (char *)Map()->GetData(pItem->m_Settings);
                char *pNext = pSettings;
                Console()->SetUnknownCommandCallback(UnknownMapSettingCallback, nullptr);
                while(pNext < pSettings + Size)
                {
                        int StrSize = str_length(pNext) + 1;
                        Console()->ExecuteLine(pNext, IConsole::CLIENT_ID_GAME);
                        pNext += StrSize;
                }
                Console()->SetUnknownCommandCallback(IConsole::EmptyUnknownCommandCallback, nullptr);
                Map()->UnloadData(pItem->m_Settings);
                break;
        }
}

void CGameClient::ConTuneParam(IConsole::IResult *pResult, void *pUserData)
{
        CGameClient *pSelf = (CGameClient *)pUserData;
        const char *pParamName = pResult->GetString(0);
        if(pResult->NumArguments() == 2)
        {
                float NewValue = pResult->GetFloat(1);
                pSelf->TuningList()[0].Set(pParamName, NewValue);
        }
}

void CGameClient::ConTuneZone(IConsole::IResult *pResult, void *pUserData)
{
        CGameClient *pSelf = (CGameClient *)pUserData;
        int List = pResult->GetInteger(0);
        const char *pParamName = pResult->GetString(1);
        float NewValue = pResult->GetFloat(2);

        if(List >= 0 && List < TuneZone::NUM)
                pSelf->TuningList()[List].Set(pParamName, NewValue);
}

void CGameClient::ConMapbug(IConsole::IResult *pResult, void *pUserData)
{
        CGameClient *pSelf = (CGameClient *)pUserData;
        const char *pMapBugName = pResult->GetString(0);

        switch(pSelf->m_MapBugs.Update(pMapBugName))
        {
        case EMapBugUpdate::OK:
                break;
        case EMapBugUpdate::OVERRIDDEN:
                log_debug("mapbugs", "map-internal setting overridden by database");
                break;
        case EMapBugUpdate::NOTFOUND:
                log_debug("mapbugs", "unknown map bug '%s', ignoring", pMapBugName);
                break;
        default:
                dbg_assert_failed("unreachable");
        }
}

void CGameClient::ConchainMenuMap(IConsole::IResult *pResult, void *pUserData, IConsole::FCommandCallback pfnCallback, void *pCallbackUserData)
{
        CGameClient *pSelf = (CGameClient *)pUserData;
        if(pResult->NumArguments())
        {
                if(str_comp(g_Config.m_ClMenuMap, pResult->GetString(0)) != 0)
                {
                        str_copy(g_Config.m_ClMenuMap, pResult->GetString(0));
                        pSelf->m_MenuBackground.LoadMenuBackground();
                }
        }
        else
                pfnCallback(pResult, pCallbackUserData);
}

void CGameClient::DummyResetInput()
{
        if(!Client()->DummyConnected())
                return;

        if((m_DummyInput.m_Fire & 1) != 0)
                m_DummyInput.m_Fire++;

        m_Controls.ResetInput(!g_Config.m_ClDummy);
        m_Controls.m_aInputData[!g_Config.m_ClDummy].m_Hook = 0;
        m_Controls.m_aInputData[!g_Config.m_ClDummy].m_Fire = m_DummyInput.m_Fire;

        m_DummyInput = m_Controls.m_aInputData[!g_Config.m_ClDummy];
}

bool CGameClient::CanDisplayWarning() const
{
        return m_Menus.CanDisplayWarning();
}

CNetObjHandler *CGameClient::GetNetObjHandler()
{
        return &m_NetObjHandler;
}

protocol7::CNetObjHandler *CGameClient::GetNetObjHandler7()
{
        return &m_NetObjHandler7;
}

void CGameClient::SnapCollectEntities()
{
        int NumSnapItems = Client()->SnapNumItems(IClient::SNAP_CURRENT);

        std::vector<CSnapEntities> vItemData;
        std::vector<CSnapEntities> vItemEx;

        for(int Index = 0; Index < NumSnapItems; Index++)
        {
                const IClient::CSnapItem Item = Client()->SnapGetItem(IClient::SNAP_CURRENT, Index);
                if(Item.m_Type == NETOBJTYPE_ENTITYEX)
                        vItemEx.push_back({Item, nullptr});
                else if(Item.m_Type == NETOBJTYPE_PICKUP || Item.m_Type == NETOBJTYPE_DDNETPICKUP || Item.m_Type == NETOBJTYPE_LASER || Item.m_Type == NETOBJTYPE_DDNETLASER || Item.m_Type == NETOBJTYPE_PROJECTILE || Item.m_Type == NETOBJTYPE_DDRACEPROJECTILE || Item.m_Type == NETOBJTYPE_DDNETPROJECTILE)
                        vItemData.push_back({Item, nullptr});
        }

        // sort by id
        class CEntComparer
        {
        public:
                bool operator()(const CSnapEntities &Lhs, const CSnapEntities &Rhs) const
                {
                        return Lhs.m_Item.m_Id < Rhs.m_Item.m_Id;
                }
        };

        std::sort(vItemData.begin(), vItemData.end(), CEntComparer());
        std::sort(vItemEx.begin(), vItemEx.end(), CEntComparer());

        // merge extended items with items they belong to
        m_vSnapEntities.clear();

        size_t IndexEx = 0;
        for(const CSnapEntities &Ent : vItemData)
        {
                while(IndexEx < vItemEx.size() && vItemEx[IndexEx].m_Item.m_Id < Ent.m_Item.m_Id)
                        IndexEx++;

                const CNetObj_EntityEx *pDataEx = nullptr;
                if(IndexEx < vItemEx.size() && vItemEx[IndexEx].m_Item.m_Id == Ent.m_Item.m_Id)
                        pDataEx = (const CNetObj_EntityEx *)vItemEx[IndexEx].m_Item.m_pData;

                m_vSnapEntities.push_back({Ent.m_Item, pDataEx});
        }
}

void CGameClient::HandleMultiView()
{
        bool IsTeamZero = IsMultiViewIdSet();
        bool Init = false;
        vec2 MinPos, MaxPos;
        float SumVel = 0.0f;
        int AmountPlayers = 0;

        for(int ClientId = 0; ClientId < MAX_CLIENTS; ClientId++)
        {
                // look at players who are vanished
                if(m_MultiView.m_aVanish[ClientId])
                {
                        // not in freeze anymore and the delay is over
                        if(m_MultiView.m_aLastFreeze[ClientId] + 6.0f <= Client()->LocalTime() && m_aClients[ClientId].m_FreezeEnd == 0)
                        {
                                m_MultiView.m_aVanish[ClientId] = false;
                                m_MultiView.m_aLastFreeze[ClientId] = 0.0f;
                        }
                }

                // we look at team 0 and the player is not in the spec list
                if(IsTeamZero && !m_aMultiViewId[ClientId])
                        continue;

                // player is vanished
                if(m_MultiView.m_aVanish[ClientId])
                        continue;

                // the player is not in the team we are spectating
                if(m_Teams.Team(ClientId) != m_MultiViewTeam)
                        continue;

                vec2 PlayerPos;
                if(m_Snap.m_aCharacters[ClientId].m_Active)
                        PlayerPos = m_aClients[ClientId].m_RenderPos;
                else if(m_aClients[ClientId].m_Spec) // tee is in spec
                        PlayerPos = m_aClients[ClientId].m_SpecChar;
                else
                        continue;

                // player is far away and frozen
                if(distance(m_MultiView.m_OldPos, PlayerPos) > 1100 && m_aClients[ClientId].m_FreezeEnd != 0)
                {
                        // check if the player is frozen for more than 3 seconds, if so vanish them
                        if(m_MultiView.m_aLastFreeze[ClientId] == 0.0f)
                        {
                                m_MultiView.m_aLastFreeze[ClientId] = Client()->LocalTime();
                        }
                        else if(m_MultiView.m_aLastFreeze[ClientId] + 3.0f <= Client()->LocalTime())
                        {
                                m_MultiView.m_aVanish[ClientId] = true;
                                // player we want to be vanished is our "main" tee, so lets switch the tee
                                if(ClientId == m_Snap.m_SpecInfo.m_SpectatorId)
                                        m_Spectator.Spectate(FindFirstMultiViewId());
                        }
                }
                else if(m_MultiView.m_aLastFreeze[ClientId] != 0)
                {
                        m_MultiView.m_aLastFreeze[ClientId] = 0;
                }

                // set the minimum and maximum position
                if(!Init)
                {
                        MinPos = PlayerPos;
                        MaxPos = PlayerPos;
                        Init = true;
                }
                else
                {
                        MinPos.x = std::min(MinPos.x, PlayerPos.x);
                        MaxPos.x = std::max(MaxPos.x, PlayerPos.x);
                        MinPos.y = std::min(MinPos.y, PlayerPos.y);
                        MaxPos.y = std::max(MaxPos.y, PlayerPos.y);
                }

                // sum up the velocity of all players we are spectating
                const CNetObj_Character &CurrentCharacter = m_Snap.m_aCharacters[ClientId].m_Cur;
                SumVel += length(vec2(CurrentCharacter.m_VelX / 256.0f, CurrentCharacter.m_VelY / 256.0f)) * 50.0f / 32.0f;
                AmountPlayers++;
        }

        // if we have found no players, we disable multi view
        if(AmountPlayers == 0)
        {
                if(m_MultiView.m_SecondChance == 0.0f)
                {
                        m_MultiView.m_SecondChance = Client()->LocalTime() + 0.3f;
                }
                else if(m_MultiView.m_SecondChance < Client()->LocalTime())
                {
                        ResetMultiView();
                        return;
                }
                return;
        }
        else if(m_MultiView.m_SecondChance != 0.0f)
        {
                m_MultiView.m_SecondChance = 0.0f;
        }

        // if we only have one tee that's in the list, we activate solo-mode
        m_MultiView.m_Solo = std::count(std::begin(m_aMultiViewId), std::end(m_aMultiViewId), true) == 1;

        vec2 TargetPos = vec2((MinPos.x + MaxPos.x) / 2.0f, (MinPos.y + MaxPos.y) / 2.0f);
        // dont hide the position hud if its only one player
        m_MultiViewShowHud = AmountPlayers == 1;
        // get the average velocity
        float AvgVel = std::clamp(SumVel / AmountPlayers ? SumVel / (float)AmountPlayers : 0.0f, 0.0f, 1000.0f);

        if(m_MultiView.m_OldPersonalZoom == m_MultiViewPersonalZoom)
                m_Camera.SetZoom(CalculateMultiViewZoom(MinPos, MaxPos, AvgVel), g_Config.m_ClMultiViewZoomSmoothness, false);
        else
                m_Camera.SetZoom(CalculateMultiViewZoom(MinPos, MaxPos, AvgVel), 50, false);

        m_Snap.m_SpecInfo.m_Position = m_MultiView.m_OldPos + ((TargetPos - m_MultiView.m_OldPos) * CalculateMultiViewMultiplier(TargetPos));
        m_MultiView.m_OldPos = m_Snap.m_SpecInfo.m_Position;
        m_Snap.m_SpecInfo.m_UsePosition = true;
}

bool CGameClient::InitMultiView(int Team)
{
        float Width, Height;
        CleanMultiViewIds();
        m_MultiView.m_IsInit = true;

        // get the current view coordinates
        Graphics()->CalcScreenParams(Graphics()->ScreenAspect(), m_Camera.m_Zoom, &Width, &Height);
        vec2 AxisX = vec2(m_Camera.m_Center.x - (Width / 2.0f), m_Camera.m_Center.x + (Width / 2.0f));
        vec2 AxisY = vec2(m_Camera.m_Center.y - (Height / 2.0f), m_Camera.m_Center.y + (Height / 2.0f));

        if(Team > 0)
        {
                m_MultiViewTeam = Team;
                for(int ClientId = 0; ClientId < MAX_CLIENTS; ClientId++)
                        m_aMultiViewId[ClientId] = m_Teams.Team(ClientId) == Team;
        }
        else
        {
                // we want to allow spectating players in teams directly if there is no other team on screen
                // to do that, -1 is used temporarily for "we don't know which team to spectate yet"
                m_MultiViewTeam = -1;

                int Count = 0;
                for(int ClientId = 0; ClientId < MAX_CLIENTS; ClientId++)
                {
                        vec2 PlayerPos;

                        // get the position of the player
                        if(m_Snap.m_aCharacters[ClientId].m_Active)
                                PlayerPos = vec2(m_Snap.m_aCharacters[ClientId].m_Cur.m_X, m_Snap.m_aCharacters[ClientId].m_Cur.m_Y);
                        else if(m_aClients[ClientId].m_Spec)
                                PlayerPos = m_aClients[ClientId].m_SpecChar;
                        else
                                continue;

                        if(PlayerPos.x == 0 || PlayerPos.y == 0)
                                continue;

                        // skip players that aren't in view
                        if(PlayerPos.x <= AxisX.x || PlayerPos.x >= AxisX.y || PlayerPos.y <= AxisY.x || PlayerPos.y >= AxisY.y)
                                continue;

                        if(m_MultiViewTeam == -1)
                        {
                                // use the current player's team for now, but it might switch to team 0 if any other team is found
                                m_MultiViewTeam = m_Teams.Team(ClientId);
                        }
                        else if(m_MultiViewTeam != 0 && m_Teams.Team(ClientId) != m_MultiViewTeam)
                        {
                                // mismatched teams; remove all previously added players again and switch to team 0 instead
                                std::fill_n(m_aMultiViewId, ClientId, false);
                                m_MultiViewTeam = 0;
                        }

                        m_aMultiViewId[ClientId] = true;
                        Count++;
                }

                // might still be -1 if not a single player was in view; fallback to team 0 in that case
                if(m_MultiViewTeam == -1)
                        m_MultiViewTeam = 0;

                // we are spectating only one player
                m_MultiView.m_Solo = Count == 1;
        }

        if(IsMultiViewIdSet())
        {
                int SpectatorId = m_Snap.m_SpecInfo.m_SpectatorId;
                int NewSpectatorId = -1;

                vec2 CurPosition(m_Camera.m_Center);
                if(SpectatorId != SPEC_FREEVIEW)
                {
                        const CNetObj_Character &CurCharacter = m_Snap.m_aCharacters[SpectatorId].m_Cur;
                        CurPosition.x = CurCharacter.m_X;
                        CurPosition.y = CurCharacter.m_Y;
                }

                int ClosestDistance = std::numeric_limits<int>::max();
                for(int ClientId = 0; ClientId < MAX_CLIENTS; ClientId++)
                {
                        if(!m_Snap.m_apPlayerInfos[ClientId] || m_Snap.m_apPlayerInfos[ClientId]->m_Team == TEAM_SPECTATORS || m_Teams.Team(ClientId) != m_MultiViewTeam)
                                continue;

                        vec2 PlayerPos;
                        if(m_Snap.m_aCharacters[ClientId].m_Active)
                                PlayerPos = vec2(m_aClients[ClientId].m_RenderPos.x, m_aClients[ClientId].m_RenderPos.y);
                        else if(m_aClients[ClientId].m_Spec) // tee is in spec
                                PlayerPos = m_aClients[ClientId].m_SpecChar;
                        else
                                continue;

                        int Distance = distance(CurPosition, PlayerPos);
                        if(NewSpectatorId == -1 || Distance < ClosestDistance)
                        {
                                NewSpectatorId = ClientId;
                                ClosestDistance = Distance;
                        }
                }

                if(NewSpectatorId > -1)
                        m_Spectator.Spectate(NewSpectatorId);
        }

        return IsMultiViewIdSet();
}

float CGameClient::CalculateMultiViewMultiplier(vec2 TargetPos)
{
        float MaxCameraDist = 200.0f;
        float MinCameraDist = 20.0f;
        float MaxVel = g_Config.m_ClMultiViewSensitivity / 150.0f;
        float MinVel = 0.007f;
        float CurrentCameraDistance = distance(m_MultiView.m_OldPos, TargetPos);
        float UpperLimit = 1.0f;

        if(m_MultiView.m_Teleported && CurrentCameraDistance <= 100.0f)
                m_MultiView.m_Teleported = false;

        // somebody got teleported very likely
        if((m_MultiView.m_Teleported || CurrentCameraDistance - m_MultiView.m_OldCameraDistance > 100.0f) && m_MultiView.m_OldCameraDistance != 0.0f)
        {
                UpperLimit = 0.1f; // dont try to compensate it by flickering
                m_MultiView.m_Teleported = true;
        }
        m_MultiView.m_OldCameraDistance = CurrentCameraDistance;

        return std::clamp(MapValue(MaxCameraDist, MinCameraDist, MaxVel, MinVel, CurrentCameraDistance), MinVel, UpperLimit);
}

float CGameClient::CalculateMultiViewZoom(vec2 MinPos, vec2 MaxPos, float Vel)
{
        float Ratio = Graphics()->ScreenAspect();
        float ZoomX = 0.0f, ZoomY;

        // only calc two axis if the aspect ratio is not 1:1
        if(Ratio != 1.0f)
                ZoomX = (0.001309f - 0.000328f * Ratio) * (MaxPos.x - MinPos.x) + (0.741413f - 0.032959f * Ratio);

        // calculate the according zoom with linear function
        ZoomY = 0.001309f * (MaxPos.y - MinPos.y) + 0.741413f;
        // choose the highest zoom
        float Zoom = std::max(ZoomX, ZoomY);
        // zoom out to maximum 10 percent of the current zoom for 70 velocity
        float Diff = std::clamp(MapValue(70.0f, 15.0f, Zoom * 0.10f, 0.0f, Vel), 0.0f, Zoom * 0.10f);
        // zoom should stay between 1.1 and 20.0
        Zoom = std::clamp(Zoom + Diff, 1.1f, 20.0f);
        // dont go below default zoom
        Zoom = std::max(CCamera::ZoomStepsToValue(g_Config.m_ClDefaultZoom - 10), Zoom);
        // add the user preference
        Zoom -= Zoom * 0.1f * m_MultiViewPersonalZoom;
        m_MultiView.m_OldPersonalZoom = m_MultiViewPersonalZoom;

        return Zoom;
}

float CGameClient::MapValue(float MaxValue, float MinValue, float MaxRange, float MinRange, float Value)
{
        return (MaxRange - MinRange) / (MaxValue - MinValue) * (Value - MinValue) + MinRange;
}

void CGameClient::ResetMultiView()
{
        m_Camera.SetZoom(CCamera::ZoomStepsToValue(g_Config.m_ClDefaultZoom - 10), g_Config.m_ClSmoothZoomTime, true);
        m_MultiViewPersonalZoom = 0.0f;
        m_MultiViewActivated = false;
        m_MultiView.m_Solo = false;
        m_MultiView.m_IsInit = false;
        m_MultiView.m_Teleported = false;
        m_MultiView.m_OldCameraDistance = 0.0f;
}

void CGameClient::CleanMultiViewIds()
{
        std::fill(std::begin(m_aMultiViewId), std::end(m_aMultiViewId), false);
        std::fill(std::begin(m_MultiView.m_aLastFreeze), std::end(m_MultiView.m_aLastFreeze), 0.0f);
        std::fill(std::begin(m_MultiView.m_aVanish), std::end(m_MultiView.m_aVanish), false);
}

void CGameClient::CleanMultiViewId(int ClientId)
{
        if(ClientId >= MAX_CLIENTS || ClientId < 0)
                return;

        m_aMultiViewId[ClientId] = false;
        m_MultiView.m_aLastFreeze[ClientId] = 0.0f;
        m_MultiView.m_aVanish[ClientId] = false;
}

bool CGameClient::IsMultiViewIdSet()
{
        return std::any_of(std::begin(m_aMultiViewId), std::end(m_aMultiViewId), [](bool IsSet) { return IsSet; });
}

int CGameClient::FindFirstMultiViewId()
{
        int ClientId = -1;
        for(int i = 0; i < MAX_CLIENTS; i++)
        {
                if(m_aMultiViewId[i] && !m_MultiView.m_aVanish[i])
                        return i;
        }
        return ClientId;
}

void CGameClient::OnSaveCodeNetMessage(const CNetMsg_Sv_SaveCode *pMsg)
{
        char aBuf[512];
        if(pMsg->m_pError[0] != '\0')
                m_Chat.AddLine(-1, TEAM_ALL, pMsg->m_pError);

        int State = pMsg->m_State;
        if(State == SAVESTATE_PENDING)
        {
                if(pMsg->m_pCode[0] == '\0')
                {
                        str_format(aBuf, sizeof(aBuf),
                                Localize("Team save in progress. You'll be able to load with '/load %s'"),
                                pMsg->m_pGeneratedCode);
                }
                else
                {
                        str_format(aBuf, sizeof(aBuf),
                                Localize("Team save in progress. You'll be able to load with '/load %s' if save is successful or with '/load %s' if it fails"),
                                pMsg->m_pCode,
                                pMsg->m_pGeneratedCode);
                }
                m_Chat.AddLine(-1, TEAM_ALL, aBuf);
        }
        else if(State == SAVESTATE_DONE)
        {
                if(pMsg->m_pServerName[0] == '\0')
                {
                        str_format(aBuf, sizeof(aBuf),
                                "Team successfully saved by %s. Use '/load %s' to continue",
                                pMsg->m_pSaveRequester,
                                pMsg->m_pCode[0] ? pMsg->m_pCode : pMsg->m_pGeneratedCode);
                }
                else
                {
                        str_format(aBuf, sizeof(aBuf),
                                "Team successfully saved by %s. Use '/load %s' on %s to continue",
                                pMsg->m_pSaveRequester,
                                pMsg->m_pCode[0] ? pMsg->m_pCode : pMsg->m_pGeneratedCode,
                                pMsg->m_pServerName);
                }
                m_Chat.AddLine(-1, TEAM_ALL, aBuf);
        }
        else if(State == SAVESTATE_FALLBACKFILE)
        {
                if(pMsg->m_pServerName[0] == '\0')
                {
                        str_format(aBuf, sizeof(aBuf),
                                Localize("Team successfully saved by %s. The database connection failed, using generated save code instead to avoid collisions. Use '/load %s' to continue"),
                                pMsg->m_pSaveRequester,
                                pMsg->m_pGeneratedCode);
                }
                else
                {
                        str_format(aBuf, sizeof(aBuf),
                                Localize("Team successfully saved by %s. The database connection failed, using generated save code instead to avoid collisions. Use '/load %s' on %s to continue"),
                                pMsg->m_pSaveRequester,
                                pMsg->m_pGeneratedCode,
                                pMsg->m_pServerName);
                }
                m_Chat.AddLine(-1, TEAM_ALL, aBuf);
        }
        else if(State == SAVESTATE_ERROR)
        {
                m_Chat.AddLine(-1, TEAM_ALL, Localize("Save failed!"));
        }

        if(State != SAVESTATE_PENDING && State != SAVESTATE_ERROR && Client()->State() != IClient::STATE_DEMOPLAYBACK)
        {
                StoreSave(pMsg->m_pTeamMembers, pMsg->m_pCode[0] ? pMsg->m_pCode : pMsg->m_pGeneratedCode);
        }
}

void CGameClient::StoreSave(const char *pTeamMembers, const char *pGeneratedCode) const
{
        static constexpr const char *SAVES_HEADER[] = {
                "Time",
                "Players",
                "Map",
                "Code",
        };

        char aTimestamp[20];
        str_timestamp_format(aTimestamp, sizeof(aTimestamp), TimestampFormat::SPACE);

        const bool SavesFileExists = Storage()->FileExists(SAVES_FILE, IStorage::TYPE_SAVE);
        IOHANDLE File = Storage()->OpenFile(SAVES_FILE, IOFLAG_APPEND, IStorage::TYPE_SAVE);
        if(!File)
        {
                log_error("saves", "Failed to open the saves file '%s'", SAVES_FILE);
                return;
        }

        const char *apColumns[std::size(SAVES_HEADER)] = {
                aTimestamp,
                pTeamMembers,
                Map()->BaseName(),
                pGeneratedCode,
        };

        if(!SavesFileExists)
        {
                CsvWrite(File, std::size(SAVES_HEADER), SAVES_HEADER);
        }
        CsvWrite(File, std::size(SAVES_HEADER), apColumns);
        io_close(File);
}

// TClient

bool CGameClient::CheckNewInput()
{
	// Ignored manual aim must not force full-world reprediction every frame.
	if(MioFlyActive() || m_SoloFlyViewActive || m_Tas.ControlsConnection(g_Config.m_ClDummy) ||
		MioPremiumFeature(g_Config.m_ClMioAutoDrag) || m_Controls.m_aAutoDragHeld[g_Config.m_ClDummy] || MioPremiumFeature(g_Config.m_ClMioAutoHoldJump))
		return false;
	return m_Controls.CheckNewInput();
}

void CGameClient::SetConnectInfo(const NETADDR *pAddress)
{
        m_ConnectServerInfo = std::nullopt;
        if(!pAddress)
                return;
        const auto *pEntry = ServerBrowser()->Find(*pAddress);
        if(!pEntry)
                return;
        m_ConnectServerInfo = pEntry->m_Info;
        const CNetObj_GameInfoEx GameInfoEx = {.m_Version = 0};
        m_GameInfo = GetGameInfo(&GameInfoEx, 0, &*m_ConnectServerInfo);
}

bool CGameClient::ManagedDummyNeedsFullRate() const
{
    return m_Controls.SpawnBlockBothEnabled();
}

void CGameClient::OnManagedDummyInput(int Slot, int Id, CNetObj_PlayerInput &Input)
{
        const bool DummyAi = g_MioBots.m_SmartBlock || g_MioBots.m_ApiEnabled;
        if(m_MioRender.PracticeActive() || m_Tas.IsRunning() ||
            (!DummyAi && (m_Menus.IsActive() || (m_Chat.IsActive() && !g_Config.m_ClMioMultiTask) || m_GameConsole.IsActive())))
        {
                Input.m_Direction = Input.m_Jump = Input.m_Hook = 0;
                Input.m_Fire = (Input.m_Fire + (Input.m_Fire & 1)) & INPUT_STATE_MASK;
                return;
        }
	if(Slot >= 1 && Slot <= MIO_DUMMY_LIMIT && m_Controls.SpawnBlockBothEnabled() &&
		m_Controls.SpawnBlockInput(g_Config.m_ClDummy, &Input, nullptr, Slot, Id))
		return;
        if(!g_Config.m_ClMioChainFly || Id < 0 || Id >= MAX_CLIENTS)
                return;
        if(g_Config.m_ClZzWFlyEnabled && m_WFlyViewActive)
        {
                // Autofly active: chain inputs come from the WFly search.
                const auto &Result = m_WFlyController.Result();
                if(m_RegularPredictedWorld.m_GameTick - m_WFlyController.ResultTick() > 3 || !Result.m_aChainControlled[Id])
                        return;
                const int Fire = Input.m_Fire, Next = Input.m_NextWeapon, Prev = Input.m_PrevWeapon;
                Input = Result.m_aChainInputs[Id];
                Input.m_Fire = (Fire + (Fire & 1)) & INPUT_STATE_MASK;
                Input.m_NextWeapon = Next;
                Input.m_PrevWeapon = Prev;
                return;
        }
        // Standalone 4+ dummy chain fly: works WITHOUT autofly, so it can be
        // combined with the classic dummy-hammer Triple Fly. Each managed dummy
        // hangs below the previous tee (the primary dummy is the chain head),
        // hooks the next one down the chain and mirrors the pair's horizontal
        // movement. The primary dummy itself stays under the user's classic
        // Triple Fly control (OnSnapInput) and keeps hooking/hammering as usual.
        const int MainId = m_aLocalIds[g_Config.m_ClDummy];
        const int DummyId = m_aLocalIds[!g_Config.m_ClDummy];
        if(MainId < 0 || MainId >= MAX_CLIENTS || DummyId < 0 || DummyId >= MAX_CLIENTS || Id == MainId || Id == DummyId)
                return;
        int ChainSlot = -1;
        for(int CheckSlot = 1; CheckSlot <= MIO_DUMMY_LIMIT; ++CheckSlot)
        {
                if(Client()->DummyManagerClientId(CheckSlot) == Id)
                {
                        ChainSlot = CheckSlot;
                        break;
                }
        }
        if(ChainSlot < 0)
                return;
        // Chain tees never hammer or jump: they only hang and align.
        Input.m_Fire = (Input.m_Fire + (Input.m_Fire & 1)) & INPUT_STATE_MASK;
        Input.m_Jump = 0;
        Input.m_Direction = 0; // ChainInput overwrites it; stale copy input must not leak
        const int PreviousId = ChainSlot == 1 ? DummyId : Client()->DummyManagerClientId(ChainSlot - 1);
        const int NextId = Client()->DummyManagerClientId(ChainSlot + 1);
        CMioFlyController::ChainInput(m_RegularPredictedWorld, Id, NextId, PreviousId, Input);
        (void)Slot;
}
