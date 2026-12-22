#ifndef GAME_CLIENT_COMPONENTS_ZZ_GLOBE_H
#define GAME_CLIENT_COMPONENTS_ZZ_GLOBE_H

#include <base/color.h>
#include <base/vmath.h>
#include <engine/serverbrowser.h>
#include <game/client/component.h>
#include <game/client/lineinput.h>
#include <game/client/ui_rect.h>

#include <string>
#include <vector>

struct SCustomServer
{
	char m_aAddress[128] = "";
	char m_aName[64] = "";
	char m_aCountry[16] = "GER";
	float m_Lat = 50.11f;
	float m_Lon = 8.68f;
	vec2 m_ScreenPos = vec2(0.0f, 0.0f);
	float m_Depth = -1.0f;
	bool m_Visible = false;
};

struct SGeoHub
{
	char m_aCode[16] = "";
	char m_aName[64] = "";
	float m_Lat = 0.0f;
	float m_Lon = 0.0f;
	int m_TotalServers = 0;
	int m_TotalPlayers = 0;
	int m_BestPing = 999;
	std::vector<const CServerInfo *> m_vpServers;
	vec2 m_ScreenPos = vec2(0.0f, 0.0f);
	float m_Depth = -1.0f;
	bool m_Visible = false;
};

struct SPoint
{
	float m_Lat;
	float m_Lon;
};

struct STriangle
{
	SPoint m_A;
	SPoint m_B;
	SPoint m_C;
	ColorRGBA m_BaseColor;
};

class CZZGlobe : public CComponent
{
public:
	enum ETab
	{
		TAB_GLOBE = 0,
		TAB_CUSTOM_SERVERS,
	};

	CZZGlobe();
	int Sizeof() const override { return sizeof(*this); }
	virtual void OnInit() override;
	virtual void OnReset() override;

	void Render(CUIRect Area);
	void RenderBackdrop(vec2 Center, float Radius);
	float Radius() const { return m_Radius; }

	// Persistence for custom servers
	void LoadCustomServers();
	void SaveCustomServers();
	void AddCustomServer(const char *pAddress, const char *pName, const char *pCountry);
	void RemoveCustomServer(size_t Index);

private:
	float m_Yaw;
	float m_Pitch;
	float m_VelYaw;
	float m_VelPitch;
	float m_Radius;
	bool m_Dragging;
	vec2 m_LastMousePos;
	float m_IdleTimer;

	int m_SelectedHubIndex;
	int m_HoveredHubIndex;
	int m_HoveredCustomIndex;
	int m_SelectedCustomIndex;

	float m_PopoverAnim;
	int m_LastActiveHub;

	ETab m_CurrentTab;
	bool m_ShowAddModal;

	// Line inputs
	CLineInputBuffered<128> m_AddAddressInput;
	CLineInputBuffered<64> m_AddNameInput;
	int m_AddCountryIndex;
	CLineInputBuffered<64> m_SearchInput;
	CLineInputBuffered<64> m_PopoverSearchInput;

	// Hubs & Custom Servers
	std::vector<SGeoHub> m_vHubs;
	std::vector<SCustomServer> m_vCustomServers;
	std::vector<STriangle> m_vLandTriangles;
	int64_t m_LastAggregateTime;
	int m_LastServerCount;

	// Scroll state
	float m_PopoverScroll;
	float m_CustomListScroll;
	bool m_ClickConsumed;

	void InitGlobeGeometry();
	void UpdateAggregation();
	void RenderGlobe(vec2 Center, float Radius, vec2 MousePos, bool MousePressed, bool MouseClicked);
	void RenderHubPopover(vec2 Anchor, CUIRect ClipBounds, vec2 MousePos, bool MousePressed, bool MouseClicked);
	void RenderCustomPopover(vec2 Anchor, CUIRect ClipBounds, vec2 MousePos, bool MousePressed, bool MouseClicked);
	void RenderCustomServersView(CUIRect Area, vec2 MousePos, bool MousePressed, bool MouseClicked);
	void RenderAddServerModal(CUIRect Area, vec2 MousePos, bool MousePressed, bool MouseClicked);

	void DrawBackgroundStars(CUIRect Area, float Time);
	void DrawOcean(vec2 Center, float Radius);
	void DrawContinents(vec2 Center, float Radius, float Yaw, float Pitch);
	void DrawClouds(vec2 Center, float Radius, float Yaw, float Pitch, float Time);
	void DrawNetworkArcs(vec2 Center, float Radius, float Yaw, float Pitch, float Time);
	void DrawGrid(vec2 Center, float Radius, float Yaw, float Pitch);
	void DrawBlackSun(vec2 Center, float Radius);
	void DrawAtmosphere(vec2 Center, float Radius);

	void MatchServerToHub(const CServerInfo *pServer);
	static void GetHubCoords(const char *pCountry, float &Lat, float &Lon);
};

#endif
