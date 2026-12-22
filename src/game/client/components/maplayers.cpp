/* (c) Magnus Auvinen. See licence.txt in the root of the distribution for more information. */
/* If you are missing that file, acquire a complete release at teeworlds.com.                */
#include "maplayers.h"

#include <game/client/gameclient.h>
#include <game/localization.h>

CMapLayers::CMapLayers(ERenderType Type, bool OnlineOnly)
{
	m_Type = Type;
	m_OnlineOnly = OnlineOnly;

	// static parameters for ingame rendering
	m_Params.m_RenderType = m_Type;
	m_Params.m_RenderInvalidTiles = false;
	m_Params.m_TileAndQuadBuffering = true;
	m_Params.m_RenderTileBorder = true;
}

void CMapLayers::OnInit()
{
	m_pLayers = Layers();
	m_pImages = &GameClient()->m_MapImages;
	m_MapRenderer.Clear();
}

CCamera *CMapLayers::GetCurCamera()
{
	return &GameClient()->m_Camera;
}

void CMapLayers::OnMapLoad()
{
	FRenderUploadCallback FRenderCallback = [&](const char *pTitle, const char *pMessage, int IncreaseCounter) { GameClient()->m_Menus.RenderLoading(pTitle, pMessage, IncreaseCounter); };
	auto FRenderCallbackOptional = std::make_optional<FRenderUploadCallback>(FRenderCallback);

	const char *pLoadingTitle = Localize("Loading map");
	const char *pLoadingMessage = Localize("Uploading map data to GPU");
	GameClient()->m_Menus.RenderLoading(pLoadingTitle, pLoadingMessage, 0);

	// can't do that in CMapLayers::OnInit, because some of this interfaces are not available yet
	m_MapRenderer.OnInit(Graphics(), TextRender(), RenderMap());

	m_EnvEvaluator = CEnvelopeState(m_pLayers->Map(), m_OnlineOnly);
	m_EnvEvaluator.OnInterfacesInit(GameClient());
	m_MapRenderer.Load(m_Type, m_pLayers, m_pImages, &m_EnvEvaluator, FRenderCallbackOptional);
}

void CMapLayers::OnRender()
{
	if(m_OnlineOnly && Client()->State() != IClient::STATE_ONLINE && Client()->State() != IClient::STATE_DEMOPLAYBACK)
		return;

	if(g_Config.m_ClMioSky && m_OnlineOnly && (m_Type == RENDERTYPE_BACKGROUND || m_Type == RENDERTYPE_BACKGROUND_FORCE))
	{
		Graphics()->MapScreen(0, 0, 1, 1);
		Graphics()->TextureClear();
		const ColorRGBA Bottom = color_cast<ColorRGBA>(ColorHSLA(g_Config.m_ClMioSkyColor));
		const ColorRGBA Top = g_Config.m_ClMioSkyGradient ? color_cast<ColorRGBA>(ColorHSLA(g_Config.m_ClMioSkyTopColor)) : Bottom;
		Graphics()->QuadsBegin();
		IGraphics::CColorVertex Colors[] = {{0, Top.r, Top.g, Top.b, 1}, {1, Top.r, Top.g, Top.b, 1}, {2, Bottom.r, Bottom.g, Bottom.b, 1}, {3, Bottom.r, Bottom.g, Bottom.b, 1}};
		Graphics()->SetColorVertex(Colors, 4);
		IGraphics::CQuadItem Sky(0, 0, 1, 1);
		Graphics()->QuadsDrawTL(&Sky, 1);
		Graphics()->QuadsEnd();
		Graphics()->ClipDisable();
		// Background rendering establishes the projection inherited by players and nameplates.
		Graphics()->MapScreenToInterface(GetCurCamera()->m_Center.x, GetCurCamera()->m_Center.y, GetCurCamera()->m_Zoom);
		return;
	}
	// dynamic parameters for ingame rendering
	m_Params.m_EntityOverlayVal = m_Type == RENDERTYPE_FULL_DESIGN ? 0 : g_Config.m_ClOverlayEntities;
	m_Params.m_Center = GetCurCamera()->m_Center;
	m_Params.m_Zoom = GetCurCamera()->m_Zoom;
	m_Params.m_RenderText = g_Config.m_ClTextEntities;
	m_Params.m_DebugRenderGroupClips = g_Config.m_DbgRenderGroupClips;
	m_Params.m_DebugRenderQuadClips = g_Config.m_DbgRenderQuadClips;
	m_Params.m_DebugRenderClusterClips = g_Config.m_DbgRenderClusterClips;
	m_Params.m_DebugRenderTileClips = g_Config.m_DbgRenderTileClips;

	m_Params.m_AmbienceTint = ColorRGBA(1, 1, 1, 1);
	if(g_Config.m_ClMioSky && m_OnlineOnly)
	{
		const ColorRGBA Sky = color_cast<ColorRGBA>(ColorHSLA(g_Config.m_ClMioSkyColor));
		const ColorRGBA Zenith = g_Config.m_ClMioSkyGradient ? color_cast<ColorRGBA>(ColorHSLA(g_Config.m_ClMioSkyTopColor)) : Sky;
		const float Strength = g_Config.m_ClMioAmbienceStrength / 100.0f;
		// Multiplicative light preserves texture detail and transparent tile edges.
		m_Params.m_AmbienceTint = ColorRGBA(
			1.0f - Strength * (1.0f - (Sky.r * 0.65f + Zenith.r * 0.35f)),
			1.0f - Strength * (1.0f - (Sky.g * 0.65f + Zenith.g * 0.35f)),
			1.0f - Strength * (1.0f - (Sky.b * 0.65f + Zenith.b * 0.35f)), 1);
	}
	m_MapRenderer.Render(m_Params);
}
