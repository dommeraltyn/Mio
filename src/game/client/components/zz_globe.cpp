#include "zz_globe.h"

#include <base/io.h>
#include <engine/shared/linereader.h>
#include <base/vmath.h>
#include <engine/client.h>
#include <engine/font_icons.h>
#include <engine/graphics.h>
#include <engine/input.h>
#include <engine/keys.h>
#include <engine/serverbrowser.h>
#include <engine/shared/config.h>
#include <engine/storage.h>
#include <engine/textrender.h>
#include <game/client/gameclient.h>
#include <game/client/ui.h>
#include <game/localization.h>

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstring>

static constexpr const char *CUSTOM_SERVERS_FILE = "mio_custom_servers.txt";

// Hub definitions around the world
static const struct SHubMeta
{
	const char *m_pCode;
	const char *m_pName;
	float m_Lat;
	float m_Lon;
} s_aHubDefs[] = {
	{"GER", "Germany (Frankfurt)", 50.11f, 8.68f},
	{"POL", "Poland (Warsaw)", 52.23f, 21.01f},
	{"RUS", "Russia (Moscow)", 55.75f, 37.62f},
	{"FRA", "France (Paris)", 48.85f, 2.35f},
	{"GBR", "United Kingdom (London)", 51.50f, -0.12f},
	{"FIN", "Finland (Helsinki)", 60.17f, 24.94f},
	{"SWE", "Sweden (Stockholm)", 59.33f, 18.06f},
	{"UKR", "Ukraine (Kyiv)", 50.45f, 30.52f},
	{"TUR", "Turkey (Istanbul)", 41.00f, 28.97f},
	{"NLD", "Netherlands (Amsterdam)", 52.36f, 4.90f},
	{"ESP", "Spain (Madrid)", 40.41f, -3.70f},
	{"ITA", "Italy (Rome)", 41.90f, 12.49f},
	{"CZE", "Czech Republic (Prague)", 50.07f, 14.43f},
	{"USA", "USA (Central/East)", 40.71f, -74.00f},
	{"USA_W", "USA (West)", 34.05f, -118.24f},
	{"CAN", "Canada (Montreal)", 45.50f, -73.56f},
	{"BRA", "Brazil (São Paulo)", -23.55f, -46.63f},
	{"CHL", "Chile (Santiago)", -33.44f, -70.66f},
	{"ARG", "Argentina (Buenos Aires)", -34.60f, -58.38f},
	{"CHN", "China (Shanghai)", 31.23f, 121.47f},
	{"HKG", "Hong Kong", 22.31f, 114.16f},
	{"SGP", "Singapore", 1.35f, 103.82f},
	{"JPN", "Japan (Tokyo)", 35.67f, 139.65f},
	{"KOR", "South Korea (Seoul)", 37.56f, 126.97f},
	{"IND", "India (Mumbai)", 19.07f, 72.87f},
	{"IRN", "Iran (Tehran)", 35.68f, 51.38f},
	{"AUS", "Australia (Sydney)", -33.86f, 151.20f},
	{"ZAF", "South Africa (Johannesburg)", -26.20f, 28.04f},
	{"MEX", "Mexico (Mexico City)", 19.43f, -99.13f},
	{"UAE", "UAE (Dubai)", 25.20f, 55.27f}};

static const struct SCountrySelector
{
	const char *m_pCode;
	const char *m_pLabel;
	float m_Lat;
	float m_Lon;
} s_aCountrySelectors[] = {
	{"RUS", "Russia (Moscow)", 55.75f, 37.62f},
	{"GER", "Germany (Frankfurt)", 50.11f, 8.68f},
	{"POL", "Poland (Warsaw)", 52.23f, 21.01f},
	{"FRA", "France (Paris)", 48.85f, 2.35f},
	{"GBR", "United Kingdom", 51.50f, -0.12f},
	{"USA", "USA (East/Central)", 40.71f, -74.00f},
	{"USA_W", "USA (West)", 34.05f, -118.24f},
	{"CAN", "Canada", 45.50f, -73.56f},
	{"BRA", "Brazil", -23.55f, -46.63f},
	{"CHL", "Chile", -33.44f, -70.66f},
	{"CHN", "China", 31.23f, 121.47f},
	{"SGP", "Singapore", 1.35f, 103.82f},
	{"JPN", "Japan", 35.67f, 139.65f},
	{"AUS", "Australia", -33.86f, 151.20f},
	{"TUR", "Turkey", 41.00f, 28.97f},
	{"FIN", "Finland", 60.17f, 24.94f},
	{"SWE", "Sweden", 59.33f, 18.06f},
	{"UKR", "Ukraine", 50.45f, 30.52f},
	{"ZAF", "South Africa", -26.20f, 28.04f},
	{"IND", "India", 19.07f, 72.87f}};

static const SPoint s_aEurasia[] = {
	{68.0f, 30.0f}, {70.0f, 40.0f}, {68.0f, 50.0f}, {70.0f, 70.0f}, {73.0f, 80.0f},
	{76.0f, 100.0f}, {73.0f, 120.0f}, {71.0f, 140.0f}, {66.0f, 170.0f}, {60.0f, 163.0f},
	{53.0f, 142.0f}, {43.0f, 132.0f}, {38.0f, 128.0f}, {35.0f, 129.0f}, {30.0f, 122.0f},
	{22.0f, 114.0f}, {21.0f, 107.0f}, {10.0f, 107.0f}, {1.0f, 104.0f}, {14.0f, 101.0f},
	{16.0f, 96.0f}, {22.0f, 91.0f}, {22.0f, 88.0f}, {13.0f, 80.0f}, {8.0f, 77.0f},
	{18.0f, 73.0f}, {25.0f, 68.0f}, {25.0f, 62.0f}, {25.0f, 57.0f}, {15.0f, 54.0f},
	{13.0f, 44.0f}, {28.0f, 34.0f}, {31.0f, 32.0f}, {36.0f, 36.0f}, {40.0f, 36.0f},
	{42.0f, 45.0f}, {45.0f, 50.0f}, {45.0f, 35.0f}, {42.0f, 28.0f}, {40.0f, 23.0f},
	{38.0f, 24.0f}, {36.0f, 22.0f}, {38.0f, 16.0f}, {41.0f, 14.0f}, {44.0f, 8.0f},
	{43.0f, 3.0f}, {37.0f, -2.0f}, {36.0f, -6.0f}, {43.0f, -9.0f}, {44.0f, 0.0f},
	{48.0f, -5.0f}, {50.0f, 2.0f}, {54.0f, 8.0f}, {57.0f, 10.0f}, {55.0f, 13.0f},
	{54.0f, 19.0f}, {59.0f, 23.0f}, {60.0f, 30.0f}, {66.0f, 40.0f}, {68.0f, 30.0f}};

static const SPoint s_aScandinavia[] = {
	{58.0f, 6.0f}, {62.0f, 5.0f}, {68.0f, 14.0f}, {71.0f, 26.0f}, {70.0f, 31.0f},
	{65.0f, 25.0f}, {60.0f, 19.0f}, {56.0f, 12.0f}, {58.0f, 6.0f}};

static const SPoint s_aBritain[] = {
	{50.0f, -5.0f}, {52.0f, -5.0f}, {58.0f, -5.0f}, {58.0f, -3.0f}, {53.0f, 0.0f},
	{51.0f, 1.0f}, {50.0f, -5.0f}};

static const SPoint s_aIreland[] = {
	{51.5f, -9.5f}, {54.5f, -8.5f}, {55.3f, -7.0f}, {53.5f, -6.0f}, {51.8f, -8.0f}, {51.5f, -9.5f}};

static const SPoint s_aJapan[] = {
	{45.0f, 142.0f}, {43.0f, 145.0f}, {35.0f, 140.0f}, {33.0f, 131.0f}, {35.0f, 133.0f},
	{40.0f, 140.0f}, {45.0f, 142.0f}};

static const SPoint s_aAfrica[] = {
	{37.0f, 10.0f}, {32.0f, 25.0f}, {31.0f, 32.0f}, {28.0f, 34.0f}, {12.0f, 44.0f},
	{12.0f, 51.0f}, {2.0f, 45.0f}, {-11.0f, 40.0f}, {-25.0f, 33.0f}, {-34.0f, 18.0f},
	{-34.0f, 25.0f}, {-23.0f, 14.0f}, {-5.0f, 12.0f}, {5.0f, 9.0f}, {5.0f, 1.0f},
	{4.0f, -8.0f}, {14.0f, -17.0f}, {21.0f, -17.0f}, {28.0f, -13.0f}, {35.0f, -6.0f},
	{36.0f, -1.0f}, {37.0f, 10.0f}};

static const SPoint s_aMadagascar[] = {
	{-12.0f, 49.0f}, {-16.0f, 50.0f}, {-25.0f, 47.0f}, {-25.0f, 44.0f}, {-16.0f, 44.0f}, {-12.0f, 49.0f}};

static const SPoint s_aNorthAmerica[] = {
	{71.0f, -156.0f}, {70.0f, -135.0f}, {69.0f, -115.0f}, {74.0f, -95.0f}, {63.0f, -80.0f},
	{58.0f, -63.0f}, {47.0f, -53.0f}, {44.0f, -66.0f}, {41.0f, -71.0f}, {35.0f, -75.0f},
	{25.0f, -80.0f}, {30.0f, -85.0f}, {26.0f, -97.0f}, {20.0f, -87.0f}, {15.0f, -88.0f},
	{9.0f, -79.0f}, {14.0f, -92.0f}, {18.0f, -103.0f}, {25.0f, -110.0f}, {32.0f, -117.0f},
	{38.0f, -123.0f}, {48.0f, -125.0f}, {55.0f, -133.0f}, {60.0f, -145.0f}, {60.0f, -165.0f},
	{66.0f, -168.0f}, {71.0f, -156.0f}};

static const SPoint s_aGreenland[] = {
	{76.0f, -18.0f}, {83.0f, -30.0f}, {81.0f, -60.0f}, {70.0f, -55.0f}, {60.0f, -43.0f},
	{65.0f, -35.0f}, {76.0f, -18.0f}};

static const SPoint s_aSouthAmerica[] = {
	{12.0f, -72.0f}, {10.0f, -62.0f}, {5.0f, -52.0f}, {-3.0f, -39.0f}, {-7.0f, -35.0f},
	{-13.0f, -39.0f}, {-23.0f, -42.0f}, {-32.0f, -52.0f}, {-40.0f, -62.0f}, {-54.0f, -67.0f},
	{-53.0f, -73.0f}, {-46.0f, -75.0f}, {-33.0f, -72.0f}, {-18.0f, -70.0f}, {-5.0f, -81.0f},
	{2.0f, -77.0f}, {9.0f, -79.0f}, {12.0f, -72.0f}};

static const SPoint s_aAustralia[] = {
	{-12.0f, 136.0f}, {-12.0f, 142.0f}, {-24.0f, 153.0f}, {-37.0f, 150.0f}, {-38.0f, 145.0f},
	{-35.0f, 117.0f}, {-22.0f, 114.0f}, {-17.0f, 122.0f}, {-12.0f, 136.0f}};

static const SPoint s_aNewZealand[] = {
	{-35.0f, 174.0f}, {-41.0f, 175.0f}, {-46.0f, 167.0f}, {-41.0f, 172.0f}, {-35.0f, 174.0f}};

static const SPoint s_aAntarctica[] = {
	{-72.0f, -160.0f}, {-68.0f, -120.0f}, {-64.0f, -60.0f}, {-68.0f, 0.0f}, {-66.0f, 60.0f},
	{-68.0f, 120.0f}, {-72.0f, 160.0f}, {-78.0f, 180.0f}, {-78.0f, -180.0f}, {-72.0f, -160.0f}};

struct SContourList
{
	const SPoint *m_pPoints;
	size_t m_Count;
};

static const SContourList s_aContours[] = {
	{s_aEurasia, std::size(s_aEurasia)},
	{s_aScandinavia, std::size(s_aScandinavia)},
	{s_aBritain, std::size(s_aBritain)},
	{s_aIreland, std::size(s_aIreland)},
	{s_aJapan, std::size(s_aJapan)},
	{s_aAfrica, std::size(s_aAfrica)},
	{s_aMadagascar, std::size(s_aMadagascar)},
	{s_aNorthAmerica, std::size(s_aNorthAmerica)},
	{s_aGreenland, std::size(s_aGreenland)},
	{s_aSouthAmerica, std::size(s_aSouthAmerica)},
	{s_aAustralia, std::size(s_aAustralia)},
	{s_aNewZealand, std::size(s_aNewZealand)},
	{s_aAntarctica, std::size(s_aAntarctica)}};

// Math helper for 3D sphere projection
static inline vec3 ProjectSphere(float LatDeg, float LonDeg, float Yaw, float Pitch)
{
	const float LatRad = LatDeg * (pi / 180.0f);
	const float LonRad = LonDeg * (pi / 180.0f);

	const float CosLat = std::cos(LatRad);
	const float SinLat = std::sin(LatRad);
	const float Theta = LonRad + Yaw;

	const float X0 = CosLat * std::sin(Theta);
	const float Y0 = -SinLat;
	const float Z0 = CosLat * std::cos(Theta);

	const float CosP = std::cos(Pitch);
	const float SinP = std::sin(Pitch);

	const float X = X0;
	const float Y = Y0 * CosP - Z0 * SinP;
	const float Z = Y0 * SinP + Z0 * CosP;

	return vec3(X, Y, Z);
}

static bool PointInTriangle2D(vec2 p, vec2 a, vec2 b, vec2 c)
{
	float d1 = (p.x - b.x) * (a.y - b.y) - (a.x - b.x) * (p.y - b.y);
	float d2 = (p.x - c.x) * (b.y - c.y) - (b.x - c.x) * (p.y - c.y);
	float d3 = (p.x - a.x) * (c.y - a.y) - (c.x - a.x) * (p.y - a.y);
	bool has_neg = (d1 < 0.0f) || (d2 < 0.0f) || (d3 < 0.0f);
	bool has_pos = (d1 > 0.0f) || (d2 > 0.0f) || (d3 > 0.0f);
	return !(has_neg && has_pos);
}

static void TriangulatePolygon(const SPoint *pPoints, size_t Count, std::vector<STriangle> &vTriangles)
{
	if(Count < 3)
		return;

	std::vector<vec2> verts;
	size_t N = Count;
	if(Count > 3 && pPoints[0].m_Lat == pPoints[Count - 1].m_Lat && pPoints[0].m_Lon == pPoints[Count - 1].m_Lon)
		N--;

	for(size_t i = 0; i < N; ++i)
		verts.push_back(vec2(pPoints[i].m_Lon, pPoints[i].m_Lat));

	// Counter-clockwise check
	float signedArea = 0.0f;
	for(size_t i = 0; i < verts.size(); ++i)
	{
		vec2 p1 = verts[i];
		vec2 p2 = verts[(i + 1) % verts.size()];
		signedArea += (p1.x * p2.y - p2.x * p1.y);
	}
	if(signedArea < 0.0f)
		std::reverse(verts.begin(), verts.end());

	std::vector<int> indices(verts.size());
	for(size_t i = 0; i < verts.size(); ++i)
		indices[i] = (int)i;

	int maxIters = 1200;
	while(indices.size() > 3 && maxIters-- > 0)
	{
		bool earFound = false;
		size_t n = indices.size();
		for(size_t i = 0; i < n; ++i)
		{
			int prevIdx = indices[(i + n - 1) % n];
			int currIdx = indices[i];
			int nextIdx = indices[(i + 1) % n];

			vec2 a = verts[prevIdx];
			vec2 b = verts[currIdx];
			vec2 c = verts[nextIdx];

			float cross = (b.x - a.x) * (c.y - a.y) - (b.y - a.y) * (c.x - a.x);
			if(cross <= 0.00001f)
				continue;

			bool inside = false;
			for(size_t j = 0; j < n; ++j)
			{
				int testIdx = indices[j];
				if(testIdx == prevIdx || testIdx == currIdx || testIdx == nextIdx)
					continue;
				if(PointInTriangle2D(verts[testIdx], a, b, c))
				{
					inside = true;
					break;
				}
			}

			if(!inside)
			{
				STriangle tri;
				tri.m_A = {a.y, a.x};
				tri.m_B = {b.y, b.x};
				tri.m_C = {c.y, c.x};
				vTriangles.push_back(tri);
				indices.erase(indices.begin() + i);
				earFound = true;
				break;
			}
		}

		if(!earFound)
		{
			int prevIdx = indices[0];
			int currIdx = indices[1];
			int nextIdx = indices[2];
			STriangle tri;
			tri.m_A = {verts[prevIdx].y, verts[prevIdx].x};
			tri.m_B = {verts[currIdx].y, verts[currIdx].x};
			tri.m_C = {verts[nextIdx].y, verts[nextIdx].x};
			vTriangles.push_back(tri);
			indices.erase(indices.begin() + 1);
		}
	}

	if(indices.size() == 3)
	{
		STriangle tri;
		tri.m_A = {verts[indices[0]].y, verts[indices[0]].x};
		tri.m_B = {verts[indices[1]].y, verts[indices[1]].x};
		tri.m_C = {verts[indices[2]].y, verts[indices[2]].x};
		vTriangles.push_back(tri);
	}
}

static void SubdivideTriangle(const STriangle &Tri, std::vector<STriangle> &vOut, int Depth)
{
	float dAB = std::hypot(Tri.m_A.m_Lat - Tri.m_B.m_Lat, Tri.m_A.m_Lon - Tri.m_B.m_Lon);
	float dBC = std::hypot(Tri.m_B.m_Lat - Tri.m_C.m_Lat, Tri.m_B.m_Lon - Tri.m_C.m_Lon);
	float dCA = std::hypot(Tri.m_C.m_Lat - Tri.m_A.m_Lat, Tri.m_C.m_Lon - Tri.m_A.m_Lon);

	if((dAB > 14.0f || dBC > 14.0f || dCA > 14.0f) && Depth < 3)
	{
		SPoint M_AB = {(Tri.m_A.m_Lat + Tri.m_B.m_Lat) * 0.5f, (Tri.m_A.m_Lon + Tri.m_B.m_Lon) * 0.5f};
		SPoint M_BC = {(Tri.m_B.m_Lat + Tri.m_C.m_Lat) * 0.5f, (Tri.m_B.m_Lon + Tri.m_C.m_Lon) * 0.5f};
		SPoint M_CA = {(Tri.m_C.m_Lat + Tri.m_A.m_Lat) * 0.5f, (Tri.m_C.m_Lon + Tri.m_A.m_Lon) * 0.5f};

		STriangle T1 = {Tri.m_A, M_AB, M_CA, Tri.m_BaseColor};
		STriangle T2 = {M_AB, Tri.m_B, M_BC, Tri.m_BaseColor};
		STriangle T3 = {M_CA, M_BC, Tri.m_C, Tri.m_BaseColor};
		STriangle T4 = {M_AB, M_BC, M_CA, Tri.m_BaseColor};

		SubdivideTriangle(T1, vOut, Depth + 1);
		SubdivideTriangle(T2, vOut, Depth + 1);
		SubdivideTriangle(T3, vOut, Depth + 1);
		SubdivideTriangle(T4, vOut, Depth + 1);
	}
	else
	{
		vOut.push_back(Tri);
	}
}

// Line batcher for ultra fast rendering
class CLineBatcher
{
	IGraphics *m_pGraphics = nullptr;
	IGraphics::CLineItem m_aLines[512];
	size_t m_Count = 0;
	ColorRGBA m_CurrentColor = ColorRGBA(0, 0, 0, 0);

public:
	void Init(IGraphics *pGraphics)
	{
		m_pGraphics = pGraphics;
		m_Count = 0;
	}

	void SetColor(ColorRGBA Color)
	{
		if(m_Count > 0 && (Color.r != m_CurrentColor.r || Color.g != m_CurrentColor.g || Color.b != m_CurrentColor.b || Color.a != m_CurrentColor.a))
		{
			Flush();
		}
		m_CurrentColor = Color;
	}

	void AddLine(vec2 P1, vec2 P2)
	{
		if(m_Count >= std::size(m_aLines))
			Flush();
		m_aLines[m_Count++] = IGraphics::CLineItem(P1.x, P1.y, P2.x, P2.y);
	}

	void Flush()
	{
		if(m_Count > 0 && m_pGraphics)
		{
			m_pGraphics->SetColor(m_CurrentColor);
			m_pGraphics->LinesBegin();
			m_pGraphics->LinesDraw(m_aLines, m_Count);
			m_pGraphics->LinesEnd();
			m_Count = 0;
		}
	}
};

static void DrawSphereLineClipped(float Lat1, float Lon1, float Lat2, float Lon2, vec2 Center, float Radius, float Yaw, float Pitch, ColorRGBA Color, CLineBatcher &Batcher)
{
	vec3 V1 = ProjectSphere(Lat1, Lon1, Yaw, Pitch);
	vec3 V2 = ProjectSphere(Lat2, Lon2, Yaw, Pitch);

	if(V1.z <= 0.0f && V2.z <= 0.0f)
		return;

	Batcher.SetColor(Color);

	if(V1.z >= 0.0f && V2.z >= 0.0f)
	{
		vec2 P1(Center.x + V1.x * Radius, Center.y + V1.y * Radius);
		vec2 P2(Center.x + V2.x * Radius, Center.y + V2.y * Radius);
		Batcher.AddLine(P1, P2);
		return;
	}

	float t = V1.z / (V1.z - V2.z);
	t = std::clamp(t, 0.0f, 1.0f);
	vec3 Vmid = V1 + (V2 - V1) * t;
	float Len = length(Vmid);
	if(Len > 0.0001f)
		Vmid /= Len;
	Vmid.z = 0.0f;

	vec2 P1(Center.x + V1.x * Radius, Center.y + V1.y * Radius);
	vec2 P2(Center.x + V2.x * Radius, Center.y + V2.y * Radius);
	vec2 Pmid(Center.x + Vmid.x * Radius, Center.y + Vmid.y * Radius);

	if(V1.z > 0.0f)
		Batcher.AddLine(P1, Pmid);
	else
		Batcher.AddLine(Pmid, P2);
}

static void DrawSphereSegmentSubdivided(float Lat1, float Lon1, float Lat2, float Lon2, vec2 Center, float Radius, float Yaw, float Pitch, ColorRGBA Color, CLineBatcher &Batcher)
{
	float DLat = Lat2 - Lat1;
	float DLon = Lon2 - Lon1;
	float Dist = std::sqrt(DLat * DLat + DLon * DLon);
	int Steps = std::clamp((int)(Dist / 8.0f) + 1, 1, 6);
	float PrevLat = Lat1;
	float PrevLon = Lon1;
	for(int s = 1; s <= Steps; ++s)
	{
		float t = (float)s / (float)Steps;
		float CurLat = Lat1 + DLat * t;
		float CurLon = Lon1 + DLon * t;
		DrawSphereLineClipped(PrevLat, PrevLon, CurLat, CurLon, Center, Radius, Yaw, Pitch, Color, Batcher);
		PrevLat = CurLat;
		PrevLon = CurLon;
	}
}

static void DrawCircleOutline(IGraphics *pGraphics, float CenterX, float CenterY, float Radius, int Segments, ColorRGBA Color)
{
	if(!pGraphics || Segments <= 2)
		return;
	pGraphics->LinesBegin();
	pGraphics->SetColor(Color);
	const float Step = 2.0f * pi / Segments;
	IGraphics::CLineItem aLines[64];
	int Count = std::min(Segments, (int)std::size(aLines));
	for(int i = 0; i < Count; ++i)
	{
		float a1 = i * Step;
		float a2 = (i + 1) * Step;
		aLines[i] = IGraphics::CLineItem(
			CenterX + std::cos(a1) * Radius, CenterY + std::sin(a1) * Radius,
			CenterX + std::cos(a2) * Radius, CenterY + std::sin(a2) * Radius);
	}
	pGraphics->LinesDraw(aLines, Count);
	pGraphics->LinesEnd();
}

CZZGlobe::CZZGlobe()
{
	m_Yaw = 0.25f;
	m_Pitch = 0.20f;
	m_VelYaw = 0.0f;
	m_VelPitch = 0.0f;
	m_Radius = 175.0f;
	m_Dragging = false;
	m_LastMousePos = vec2(0.0f, 0.0f);
	m_IdleTimer = 0.0f;
	m_SelectedHubIndex = -1;
	m_HoveredHubIndex = -1;
	m_HoveredCustomIndex = -1;
	m_SelectedCustomIndex = -1;
	m_PopoverAnim = 0.0f;
	m_LastActiveHub = -1;
	m_CurrentTab = TAB_GLOBE;
	m_ShowAddModal = false;
	m_AddCountryIndex = 0;
	m_LastAggregateTime = 0;
	m_LastServerCount = -1;
	m_PopoverScroll = 0.0f;
	m_CustomListScroll = 0.0f;
	m_ClickConsumed = false;
}

void CZZGlobe::InitGlobeGeometry()
{
	m_vLandTriangles.clear();
	for(const auto &Contour : s_aContours)
	{
		std::vector<STriangle> vRaw;
		TriangulatePolygon(Contour.m_pPoints, Contour.m_Count, vRaw);
		for(auto &Tri : vRaw)
		{
			float AvgLat = (Tri.m_A.m_Lat + Tri.m_B.m_Lat + Tri.m_C.m_Lat) / 3.0f;
			float AvgLon = (Tri.m_A.m_Lon + Tri.m_B.m_Lon + Tri.m_C.m_Lon) / 3.0f;

			// DDNet Earth Theme Color assignment:
			if(AvgLat > 64.0f || AvgLat < -55.0f)
			{
				// Polar snow / ice caps
				Tri.m_BaseColor = ColorRGBA(0.92f, 0.96f, 1.0f, 1.0f);
			}
			else if((AvgLat >= 12.0f && AvgLat <= 32.0f && AvgLon >= -16.0f && AvgLon <= 56.0f) ||
				(AvgLat >= -32.0f && AvgLat <= -18.0f && AvgLon >= 115.0f && AvgLon <= 142.0f))
			{
				// Sahara / Arabia / Australian Outback (DDNet desert sand)
				Tri.m_BaseColor = ColorRGBA(0.85f, 0.72f, 0.42f, 1.0f);
			}
			else
			{
				// Iconic DDNet lush grass green
				Tri.m_BaseColor = ColorRGBA(0.34f, 0.74f, 0.28f, 1.0f);
			}

			SubdivideTriangle(Tri, m_vLandTriangles, 0);
		}
	}
}

void CZZGlobe::OnInit()
{
	InitGlobeGeometry();

	m_vHubs.clear();
	for(const auto &Def : s_aHubDefs)
	{
		SGeoHub Hub;
		str_copy(Hub.m_aCode, Def.m_pCode);
		str_copy(Hub.m_aName, Def.m_pName);
		Hub.m_Lat = Def.m_Lat;
		Hub.m_Lon = Def.m_Lon;
		Hub.m_TotalServers = 0;
		Hub.m_TotalPlayers = 0;
		Hub.m_BestPing = 999;
		m_vHubs.push_back(Hub);
	}

	LoadCustomServers();
}

void CZZGlobe::OnReset()
{
	m_SelectedHubIndex = -1;
	m_SelectedCustomIndex = -1;
	m_Dragging = false;
	m_ShowAddModal = false;
	m_PopoverAnim = 0.0f;
}

void CZZGlobe::GetHubCoords(const char *pCountry, float &Lat, float &Lon)
{
	for(const auto &Def : s_aHubDefs)
	{
		if(str_comp_nocase(Def.m_pCode, pCountry) == 0)
		{
			Lat = Def.m_Lat;
			Lon = Def.m_Lon;
			return;
		}
	}
	Lat = 50.11f;
	Lon = 8.68f;
}

void CZZGlobe::LoadCustomServers()
{
	m_vCustomServers.clear();
	IOHANDLE File = Storage()->OpenFile(CUSTOM_SERVERS_FILE, IOFLAG_READ, IStorage::TYPE_SAVE);
	if(!File)
		return;

	CLineReader LineReader;
	if(LineReader.OpenFile(File))
	{
		while(const char *pLine = LineReader.Get())
		{
			if(!pLine || !str_length(pLine) || pLine[0] == '#')
				continue;

			char aBuf[256];
			str_copy(aBuf, pLine);

			char *pAddr = aBuf;
			char *pName = strchr(pAddr, ';');
			if(!pName)
				continue;
			*pName++ = '\0';

			char *pCountry = strchr(pName, ';');
			char *pLat = nullptr;
			char *pLon = nullptr;
			if(pCountry)
			{
				*pCountry++ = '\0';
				pLat = strchr(pCountry, ';');
				if(pLat)
				{
					*pLat++ = '\0';
					pLon = strchr(pLat, ';');
					if(pLon)
						*pLon++ = '\0';
				}
			}

			SCustomServer S;
			str_copy(S.m_aAddress, pAddr);
			str_copy(S.m_aName, pName);
			if(pCountry && str_length(pCountry))
				str_copy(S.m_aCountry, pCountry);
			else
				str_copy(S.m_aCountry, "GER");

			if(pLat && pLon)
			{
				S.m_Lat = (float)atof(pLat);
				S.m_Lon = (float)atof(pLon);
			}
			else
			{
				GetHubCoords(S.m_aCountry, S.m_Lat, S.m_Lon);
			}
			m_vCustomServers.push_back(S);
		}
	}
}

void CZZGlobe::SaveCustomServers()
{
	IOHANDLE File = Storage()->OpenFile(CUSTOM_SERVERS_FILE, IOFLAG_WRITE, IStorage::TYPE_SAVE);
	if(!File)
		return;

	for(const auto &S : m_vCustomServers)
	{
		char aLine[256];
		str_format(aLine, sizeof(aLine), "%s;%s;%s;%.2f;%.2f\n", S.m_aAddress, S.m_aName, S.m_aCountry, S.m_Lat, S.m_Lon);
		io_write(File, aLine, str_length(aLine));
	}
	io_close(File);
}

void CZZGlobe::AddCustomServer(const char *pAddress, const char *pName, const char *pCountry)
{
	if(!pAddress || !str_length(pAddress))
		return;

	SCustomServer S;
	str_copy(S.m_aAddress, pAddress);
	if(pName && str_length(pName))
		str_copy(S.m_aName, pName);
	else
		str_copy(S.m_aName, pAddress);

	if(pCountry && str_length(pCountry))
		str_copy(S.m_aCountry, pCountry);
	else
		str_copy(S.m_aCountry, "GER");

	GetHubCoords(S.m_aCountry, S.m_Lat, S.m_Lon);
	m_vCustomServers.push_back(S);
	SaveCustomServers();
}

void CZZGlobe::RemoveCustomServer(size_t Index)
{
	if(Index < m_vCustomServers.size())
	{
		m_vCustomServers.erase(m_vCustomServers.begin() + Index);
		SaveCustomServers();
	}
}

void CZZGlobe::MatchServerToHub(const CServerInfo *pServer)
{
	if(!pServer)
		return;

	const char *pCountry = pServer->m_aCommunityCountry;
	const char *pName = pServer->m_aName;
	int Loc = pServer->m_Location;

	int BestHub = -1;

	// 1. Direct country match
	if(pCountry && str_length(pCountry) && str_comp_nocase(pCountry, "none") != 0)
	{
		for(size_t i = 0; i < m_vHubs.size(); ++i)
		{
			if(str_comp_nocase(m_vHubs[i].m_aCode, pCountry) == 0)
			{
				BestHub = (int)i;
				break;
			}
		}
	}

	// 2. Name search heuristic
	if(BestHub == -1 && pName && str_length(pName))
	{
		if(str_find_nocase(pName, "RUS") || str_find_nocase(pName, "Russia") || str_find_nocase(pName, "Moscow") || str_find_nocase(pName, "RU "))
			BestHub = 2; // RUS
		else if(str_find_nocase(pName, "GER") || str_find_nocase(pName, "Germany"))
			BestHub = 0; // GER
		else if(str_find_nocase(pName, "POL") || str_find_nocase(pName, "Poland"))
			BestHub = 1; // POL
		else if(str_find_nocase(pName, "FRA") || str_find_nocase(pName, "France"))
			BestHub = 3; // FRA
		else if(str_find_nocase(pName, "UK") || str_find_nocase(pName, "GBR") || str_find_nocase(pName, "London"))
			BestHub = 4; // GBR
		else if(str_find_nocase(pName, "USA") || str_find_nocase(pName, "NA ") || str_find_nocase(pName, "US-"))
			BestHub = 13; // USA
		else if(str_find_nocase(pName, "CHN") || str_find_nocase(pName, "China") || str_find_nocase(pName, "CN "))
			BestHub = 19; // CHN
		else if(str_find_nocase(pName, "CHL") || str_find_nocase(pName, "Chile"))
			BestHub = 17; // CHL
		else if(str_find_nocase(pName, "BRA") || str_find_nocase(pName, "Brazil"))
			BestHub = 16; // BRA
		else if(str_find_nocase(pName, "TUR") || str_find_nocase(pName, "Turkey"))
			BestHub = 8; // TUR
		else if(str_find_nocase(pName, "FIN") || str_find_nocase(pName, "Finland"))
			BestHub = 5; // FIN
		else if(str_find_nocase(pName, "SWE") || str_find_nocase(pName, "Sweden"))
			BestHub = 6; // SWE
	}

	// 3. Fallback location enum
	if(BestHub == -1)
	{
		switch(Loc)
		{
		case CServerInfo::LOC_EUROPE: BestHub = 0; break;
		case CServerInfo::LOC_ASIA: BestHub = 21; break;
		case CServerInfo::LOC_NORTH_AMERICA: BestHub = 13; break;
		case CServerInfo::LOC_SOUTH_AMERICA: BestHub = 16; break;
		case CServerInfo::LOC_AUSTRALIA: BestHub = 26; break;
		case CServerInfo::LOC_AFRICA: BestHub = 27; break;
		case CServerInfo::LOC_CHINA: BestHub = 19; break;
		default: BestHub = 0; break;
		}
	}

	if(BestHub >= 0 && BestHub < (int)m_vHubs.size())
	{
		SGeoHub &Hub = m_vHubs[BestHub];
		Hub.m_TotalServers++;
		Hub.m_TotalPlayers += pServer->m_NumPlayers;
		if(pServer->m_Latency > 0 && pServer->m_Latency < Hub.m_BestPing)
			Hub.m_BestPing = pServer->m_Latency;
		Hub.m_vpServers.push_back(pServer);
	}
}

void CZZGlobe::UpdateAggregation()
{
	const int64_t Now = time_get();
	const int NumServers = ServerBrowser()->NumServers();

	if(Now - m_LastAggregateTime < time_freq() * 2 && NumServers == m_LastServerCount)
		return;

	m_LastAggregateTime = Now;
	m_LastServerCount = NumServers;

	for(auto &Hub : m_vHubs)
	{
		Hub.m_TotalServers = 0;
		Hub.m_TotalPlayers = 0;
		Hub.m_BestPing = 999;
		Hub.m_vpServers.clear();
	}

	for(int i = 0; i < NumServers; ++i)
	{
		const CServerInfo *pInfo = ServerBrowser()->Get(i);
		if(pInfo)
			MatchServerToHub(pInfo);
	}

	for(auto &Hub : m_vHubs)
	{
		std::sort(Hub.m_vpServers.begin(), Hub.m_vpServers.end(), [](const CServerInfo *a, const CServerInfo *b) {
			if(a->m_NumPlayers != b->m_NumPlayers)
				return a->m_NumPlayers > b->m_NumPlayers;
			return a->m_Latency < b->m_Latency;
		});
	}
}

void CZZGlobe::DrawBlackSun(vec2 Center, float Radius)
{
    const float Pulse = g_Config.m_ClMioMenuCalm ? 1.f : 1.f + .015f * std::sin(Client()->LocalTime() * 1.8f);
    Graphics()->TextureClear();
    Graphics()->QuadsBegin();
    // Soft corona built from concentric bands, with a crisp black silhouette.
    for(int i = 28; i >= 1; --i)
    {
        const float T = i / 28.f;
        Graphics()->SetColor(ColorRGBA(1.f, .50f + .30f * (1-T), .015f, .012f + .014f * (1-T)));
        Graphics()->DrawCircle(Center.x, Center.y, Radius * (1.f + T * .16f * Pulse), 128);
    }
    Graphics()->SetColor(ColorRGBA(1.f, .72f, .045f, 1));
    Graphics()->DrawCircle(Center.x, Center.y, Radius + 1.6f, 128);
    Graphics()->SetColor(ColorRGBA(.002f, .002f, .003f, 1));
    Graphics()->DrawCircle(Center.x, Center.y, Radius, 128);
    Graphics()->QuadsEnd();
}

void CZZGlobe::DrawAtmosphere(vec2 Center, float Radius)
{
	Graphics()->TextureClear();
	Graphics()->QuadsBegin();

	// Layered deep cosmic purple & electric cyan atmosphere halo
	Graphics()->SetColor(ColorRGBA(0.48f, 0.14f, 0.76f, 0.12f));
	Graphics()->DrawCircle(Center.x, Center.y, Radius * 1.12f, 64);

	Graphics()->SetColor(ColorRGBA(0.35f, 0.22f, 0.88f, 0.20f));
	Graphics()->DrawCircle(Center.x, Center.y, Radius * 1.06f, 64);

	Graphics()->SetColor(ColorRGBA(0.30f, 0.55f, 0.95f, 0.26f));
	Graphics()->DrawCircle(Center.x, Center.y, Radius * 1.025f, 64);

	Graphics()->QuadsEnd();
}

void CZZGlobe::DrawOcean(vec2 Center, float Radius)
{
	Graphics()->TextureClear();
	Graphics()->QuadsBegin();

	// Base 100% OPAQUE rich DDNet deep water blue
	Graphics()->SetColor(ColorRGBA(0.12f, 0.32f, 0.58f, 1.0f));
	Graphics()->DrawCircle(Center.x, Center.y, Radius, 64);

	// Spherical sun highlight offset to top-left (giving 3D sphere volume!)
	Graphics()->SetColor(ColorRGBA(0.20f, 0.48f, 0.78f, 0.65f));
	Graphics()->DrawCircle(Center.x - Radius * 0.22f, Center.y - Radius * 0.22f, Radius * 0.72f, 48);

	// Bright glint
	Graphics()->SetColor(ColorRGBA(0.35f, 0.65f, 0.92f, 0.38f));
	Graphics()->DrawCircle(Center.x - Radius * 0.35f, Center.y - Radius * 0.35f, Radius * 0.38f, 32);

	// Ambient depth / shadow rim at bottom-right
	Graphics()->SetColor(ColorRGBA(0.06f, 0.16f, 0.32f, 0.45f));
	Graphics()->DrawCircle(Center.x + Radius * 0.20f, Center.y + Radius * 0.20f, Radius * 0.82f, 48);

	Graphics()->QuadsEnd();

	// Crisp Teeworlds cartoon border outline
	DrawCircleOutline(Graphics(), Center.x, Center.y, Radius, 64, ColorRGBA(0.05f, 0.15f, 0.28f, 1.0f));
}

void CZZGlobe::DrawGrid(vec2 Center, float Radius, float Yaw, float Pitch)
{
	CLineBatcher Batcher;
	Batcher.Init(Graphics());

	const ColorRGBA GridColor(0.25f, 0.45f, 0.65f, 0.20f);
	const ColorRGBA EquatorColor(0.40f, 0.70f, 0.95f, 0.35f);

	// Parallels (Latitudes)
	const float aLats[] = {-60.0f, -30.0f, 0.0f, 30.0f, 60.0f};
	for(float Lat : aLats)
	{
		const ColorRGBA &Col = (Lat == 0.0f) ? EquatorColor : GridColor;
		for(int lon = -180; lon < 180; lon += 10)
		{
			DrawSphereLineClipped(Lat, (float)lon, Lat, (float)(lon + 10), Center, Radius, Yaw, Pitch, Col, Batcher);
		}
	}

	// Meridians (Longitudes every 30 degrees)
	for(int lon = -180; lon < 180; lon += 30)
	{
		for(int lat = -80; lat < 80; lat += 10)
		{
			DrawSphereLineClipped((float)lat, (float)lon, (float)(lat + 10), (float)lon, Center, Radius, Yaw, Pitch, GridColor, Batcher);
		}
	}

	Batcher.Flush();
}

void CZZGlobe::DrawContinents(vec2 Center, float Radius, float Yaw, float Pitch)
{
	// 1. Render filled solid land triangles (DDNet grass & terrain)
	Graphics()->TextureClear();
	Graphics()->QuadsBegin();

	const vec3 LightDir = normalize(vec3(-0.4f, -0.6f, 0.75f));

	for(const auto &Tri : m_vLandTriangles)
	{
		vec3 VA = ProjectSphere(Tri.m_A.m_Lat, Tri.m_A.m_Lon, Yaw, Pitch);
		vec3 VB = ProjectSphere(Tri.m_B.m_Lat, Tri.m_B.m_Lon, Yaw, Pitch);
		vec3 VC = ProjectSphere(Tri.m_C.m_Lat, Tri.m_C.m_Lon, Yaw, Pitch);

		vec3 Normal = (VA + VB + VC) / 3.0f;
		if(Normal.z < -0.05f)
			continue; // Facing away

		auto ClampHorizon = [](vec3 &V) {
			if(V.z < 0.0f)
			{
				float l = length(vec2(V.x, V.y));
				if(l > 0.001f)
				{
					V.x /= l;
					V.y /= l;
				}
				V.z = 0.0f;
			}
		};
		ClampHorizon(VA);
		ClampHorizon(VB);
		ClampHorizon(VC);

		vec2 PA(Center.x + VA.x * Radius, Center.y + VA.y * Radius);
		vec2 PB(Center.x + VB.x * Radius, Center.y + VB.y * Radius);
		vec2 PC(Center.x + VC.x * Radius, Center.y + VC.y * Radius);

		float DotL = dot(normalize(Normal), LightDir);
		float Shading = std::clamp(0.72f + 0.36f * DotL, 0.58f, 1.15f);

		ColorRGBA ShadedCol(
			std::clamp(Tri.m_BaseColor.r * Shading, 0.0f, 1.0f),
			std::clamp(Tri.m_BaseColor.g * Shading, 0.0f, 1.0f),
			std::clamp(Tri.m_BaseColor.b * Shading, 0.0f, 1.0f),
			1.0f);

		Graphics()->SetColor(ShadedCol);
		IGraphics::CFreeformItem Quad(PA.x, PA.y, PB.x, PB.y, PC.x, PC.y, PC.x, PC.y);
		Graphics()->QuadsDrawFreeform(&Quad, 1);
	}

	Graphics()->QuadsEnd();

	// 2. Render coastline outlines: DDNet dirt border & grass stroke
	CLineBatcher Batcher;
	Batcher.Init(Graphics());

	// Teeworlds dirt border (brown)
	const ColorRGBA DirtBorder(0.48f, 0.30f, 0.16f, 0.85f);
	for(const auto &Contour : s_aContours)
	{
		for(size_t i = 0; i + 1 < Contour.m_Count; ++i)
		{
			DrawSphereSegmentSubdivided(Contour.m_pPoints[i].m_Lat, Contour.m_pPoints[i].m_Lon,
				Contour.m_pPoints[i + 1].m_Lat, Contour.m_pPoints[i + 1].m_Lon,
				Center, Radius, Yaw, Pitch, DirtBorder, Batcher);
		}
	}
	Batcher.Flush();

	// Teeworlds vibrant grass edge (green)
	const ColorRGBA GrassEdge(0.42f, 0.86f, 0.34f, 0.95f);
	for(const auto &Contour : s_aContours)
	{
		for(size_t i = 0; i + 1 < Contour.m_Count; ++i)
		{
			DrawSphereSegmentSubdivided(Contour.m_pPoints[i].m_Lat, Contour.m_pPoints[i].m_Lon,
				Contour.m_pPoints[i + 1].m_Lat, Contour.m_pPoints[i + 1].m_Lon,
				Center, Radius * 1.002f, Yaw, Pitch, GrassEdge, Batcher);
		}
	}
	Batcher.Flush();
}

void CZZGlobe::DrawClouds(vec2 Center, float Radius, float Yaw, float Pitch, float Time)
{
	struct SCloudDef
	{
		float m_Lat;
		float m_BaseLon;
		float m_Speed;
		float m_Size;
	};
	static const SCloudDef s_aClouds[] = {
		{45.0f, 20.0f, 1.2f, 1.15f},
		{25.0f, 85.0f, 0.9f, 0.95f},
		{5.0f, 190.0f, 1.5f, 1.25f},
		{-20.0f, 40.0f, 1.0f, 1.05f},
		{-45.0f, 290.0f, 1.3f, 1.20f},
		{62.0f, 140.0f, 0.8f, 0.90f},
		{-10.0f, 120.0f, 1.4f, 1.10f},
		{35.0f, 260.0f, 1.1f, 1.30f}};

	Graphics()->TextureClear();
	Graphics()->QuadsBegin();

	const float CloudAlt = Radius * 1.035f;

	for(const auto &Cloud : s_aClouds)
	{
		float Lon = std::fmod(Cloud.m_BaseLon + Time * Cloud.m_Speed * 1.8f + 180.0f, 360.0f) - 180.0f;
		vec3 V = ProjectSphere(Cloud.m_Lat, Lon, Yaw, Pitch);
		if(V.z <= 0.04f)
			continue;

		const float Alpha = std::clamp(V.z * 1.6f, 0.0f, 0.92f);
		const vec2 P(Center.x + V.x * CloudAlt, Center.y + V.y * CloudAlt);
		const float S = Cloud.m_Size * (Radius / 175.0f);

		// Bottom shadow puff (cool light blue / gray DDNet style)
		Graphics()->SetColor(ColorRGBA(0.80f, 0.86f, 0.96f, Alpha * 0.85f));
		Graphics()->DrawCircle(P.x, P.y + 2.5f * S, 13.0f * S, 16);

		// Overlapping fluffy white cloud puffs
		Graphics()->SetColor(ColorRGBA(1.0f, 1.0f, 1.0f, Alpha));
		Graphics()->DrawCircle(P.x, P.y, 12.0f * S, 16);
		Graphics()->DrawCircle(P.x - 9.0f * S, P.y + 1.0f * S, 8.5f * S, 14);
		Graphics()->DrawCircle(P.x + 9.5f * S, P.y + 0.5f * S, 9.0f * S, 14);
		Graphics()->DrawCircle(P.x - 1.0f * S, P.y - 3.5f * S, 8.0f * S, 14);
	}

	Graphics()->QuadsEnd();
}

void CZZGlobe::DrawNetworkArcs(vec2 Center, float Radius, float Yaw, float Pitch, float Time)
{
	static const struct SArcRoute
	{
		int m_From;
		int m_To;
		float m_Speed;
	} s_aRoutes[] = {
		{0, 2, 1.1f},   // GER <-> RUS
		{0, 4, 1.3f},   // GER <-> GBR
		{0, 3, 1.2f},   // GER <-> FRA
		{4, 13, 0.9f},  // GBR <-> USA
		{13, 14, 1.4f}, // USA <-> USA_W
		{14, 22, 0.8f}, // USA_W <-> JPN
		{22, 21, 1.2f}, // JPN <-> SGP
		{21, 26, 1.0f}, // SGP <-> AUS
		{0, 27, 0.9f},  // GER <-> ZAF
		{13, 16, 1.1f}, // USA <-> BRA
		{2, 19, 0.85f}, // RUS <-> CHN
		{19, 21, 1.2f}  // CHN <-> SGP
	};

	CLineBatcher Batcher;
	Batcher.Init(Graphics());

	struct SPulsePoint
	{
		vec2 m_Pos;
		float m_Alpha;
	};
	std::vector<SPulsePoint> vPulses;

	for(size_t r = 0; r < std::size(s_aRoutes); ++r)
	{
		const auto &Route = s_aRoutes[r];
		if(Route.m_From >= (int)m_vHubs.size() || Route.m_To >= (int)m_vHubs.size())
			continue;

		const SGeoHub &H1 = m_vHubs[Route.m_From];
		const SGeoHub &H2 = m_vHubs[Route.m_To];

		// Draw arc line segments
		const int Segments = 10;
		float PrevLat = H1.m_Lat;
		float PrevLon = H1.m_Lon;
		for(int s = 1; s <= Segments; ++s)
		{
			float t = (float)s / (float)Segments;
			float CurLat = H1.m_Lat + (H2.m_Lat - H1.m_Lat) * t;
			float CurLon = H1.m_Lon + (H2.m_Lon - H1.m_Lon) * t;

			DrawSphereSegmentSubdivided(PrevLat, PrevLon, CurLat, CurLon, Center, Radius * 1.006f, Yaw, Pitch,
				ColorRGBA(0.68f, 0.32f, 0.96f, 0.28f), Batcher);

			PrevLat = CurLat;
			PrevLon = CurLon;
		}

		// Animated traveling packet pulse
		for(int p = 0; p < 2; ++p)
		{
			float PulseT = std::fmod(Time * Route.m_Speed * 0.45f + (float)p * 0.5f + (float)r * 0.17f, 1.0f);
			float Lat = H1.m_Lat + (H2.m_Lat - H1.m_Lat) * PulseT;
			float Lon = H1.m_Lon + (H2.m_Lon - H1.m_Lon) * PulseT;

			vec3 V = ProjectSphere(Lat, Lon, Yaw, Pitch);
			if(V.z > 0.05f)
			{
				vPulses.push_back({vec2(Center.x + V.x * Radius * 1.008f, Center.y + V.y * Radius * 1.008f), V.z});
			}
		}
	}

	Batcher.Flush();

	// Render traveling pulse particles
	if(!vPulses.empty())
	{
		Graphics()->TextureClear();
		Graphics()->QuadsBegin();
		for(const auto &Pulse : vPulses)
		{
			// Neon cyan / white data packet
			Graphics()->SetColor(ColorRGBA(0.35f, 0.95f, 1.0f, Pulse.m_Alpha * 0.85f));
			Graphics()->DrawCircle(Pulse.m_Pos.x, Pulse.m_Pos.y, 3.2f, 12);
			Graphics()->SetColor(ColorRGBA(1.0f, 1.0f, 1.0f, Pulse.m_Alpha));
			Graphics()->DrawCircle(Pulse.m_Pos.x, Pulse.m_Pos.y, 1.6f, 8);
		}
		Graphics()->QuadsEnd();
	}
}

void CZZGlobe::DrawBackgroundStars(CUIRect Area, float Time)
{
	Graphics()->TextureClear();
	Graphics()->QuadsBegin();

	// 42 deterministic animated cosmic stars drifting in purple background
	for(int i = 0; i < 42; ++i)
	{
		float SeedX = (float)((i * 97 + 13) % 100) / 100.0f;
		float SeedY = (float)((i * 61 + 37) % 100) / 100.0f;
		float Speed = 0.4f + (float)(i % 5) * 0.15f;

		float DriftY = std::fmod(SeedY * Area.h - Time * Speed * 12.0f, Area.h);
		if(DriftY < 0.0f) DriftY += Area.h;
		float DriftX = Area.x + SeedX * Area.w + std::sin(Time * 0.8f + (float)i) * 6.0f;

		float Twinkle = 0.25f + 0.75f * std::pow(std::sin(Time * 2.2f + (float)i * 1.4f), 4.0f);
		float StarSize = (i % 3 == 0) ? 2.5f : 1.6f;

		ColorRGBA StarCol = (i % 2 == 0) ?
			ColorRGBA(0.85f, 0.55f, 1.0f, Twinkle * 0.65f) :
			ColorRGBA(0.40f, 0.85f, 1.0f, Twinkle * 0.65f);

		Graphics()->SetColor(StarCol);
		Graphics()->DrawCircle(DriftX, Area.y + DriftY, StarSize, 8);
	}

	Graphics()->QuadsEnd();
}

void CZZGlobe::RenderGlobe(vec2 Center, float Radius, vec2 MousePos, bool MousePressed, bool MouseClicked)
{
	const float Time = (float)(time_get() % (time_freq() * 1000)) / (float)time_freq();

	if(g_Config.m_ClMioGlobeStyle)
		DrawBlackSun(Center, Radius);
	else
	{
	DrawAtmosphere(Center, Radius);
	DrawOcean(Center, Radius);
	DrawContinents(Center, Radius, m_Yaw, m_Pitch);
	DrawGrid(Center, Radius, m_Yaw, m_Pitch);
	DrawNetworkArcs(Center, Radius, m_Yaw, m_Pitch, Time);
	DrawClouds(Center, Radius, m_Yaw, m_Pitch, Time);
	}

	if(g_Config.m_ClMioWinterMenu)
	{
		const float SnowTime = g_Config.m_ClMioMenuCalm ? 0.f : Time;
		DrawCircleOutline(Graphics(), Center.x, Center.y, Radius, 96, ColorRGBA(.74f, .94f, .94f, .75f));
		Graphics()->TextureClear();
		Graphics()->QuadsBegin();
		Graphics()->SetColor(.65f, .87f, .90f, .12f);
		Graphics()->DrawCircle(Center.x, Center.y, Radius, 96);
		for(int i = 0; i < 60; ++i)
		{
			const float X = ((i * 37) % 61 - 30) / 31.f;
			const float Span = std::sqrt(1.f - X * X);
			const float Y = std::fmod(i * .41f + SnowTime * .045f, Span * 2.f) - Span;
			Graphics()->SetColor(.88f, .97f, 1.f, .55f + .1f * (i % 4));
			Graphics()->DrawCircle(Center.x + X * Radius * .98f, Center.y + Y * Radius * .98f, .65f + .25f * (i % 4), 8);
		}
		Graphics()->QuadsEnd();
	}
	// Calculate and draw Hub pins
	m_HoveredHubIndex = -1;
	for(size_t i = 0; i < m_vHubs.size(); ++i)
	{
		SGeoHub &Hub = m_vHubs[i];
		vec3 V = ProjectSphere(Hub.m_Lat, Hub.m_Lon, m_Yaw, m_Pitch);
		Hub.m_Depth = V.z;
		Hub.m_Visible = (V.z > 0.0f);
		if(!Hub.m_Visible)
			continue;

		const float Bob = std::sin(Time * 2.8f + (float)i * 1.3f) * 3.0f;
		Hub.m_ScreenPos = vec2(Center.x + V.x * Radius, Center.y + V.y * Radius + Bob);

		const float DepthAlpha = std::clamp(V.z * 1.6f, 0.25f, 1.0f);
		const float BasePinRadius = (3.5f + std::clamp(Hub.m_TotalPlayers / 20.0f, 0.0f, 4.5f)) * (0.7f + 0.3f * V.z);

		// Ping color
		ColorRGBA PinColor;
		if(Hub.m_TotalServers == 0)
			PinColor = ColorRGBA(0.5f, 0.35f, 0.70f, DepthAlpha * 0.4f);
		else if(Hub.m_BestPing < 65)
			PinColor = ColorRGBA(0.20f, 0.95f, 0.50f, DepthAlpha);
		else if(Hub.m_BestPing < 130)
			PinColor = ColorRGBA(0.95f, 0.85f, 0.20f, DepthAlpha);
		else
			PinColor = ColorRGBA(0.95f, 0.35f, 0.35f, DepthAlpha);

		// Check hover
		const float DistToMouse = distance(MousePos, Hub.m_ScreenPos);
		const bool Hovered = (DistToMouse <= BasePinRadius + 6.0f);
		if(Hovered && m_HoveredHubIndex == -1)
			m_HoveredHubIndex = (int)i;

		// Dual pulsing neon violet/pink beacon waves
		if(Hub.m_TotalServers > 0)
		{
			for(int ring = 0; ring < 2; ++ring)
			{
				float Pulse = std::fmod(Time * 1.6f + (float)i * 0.35f + (float)ring * 0.5f, 1.0f);
				float PulseRadius = BasePinRadius + Pulse * 13.0f;
				ColorRGBA PulseColor(0.85f, 0.40f, 1.0f, (1.0f - Pulse) * DepthAlpha * 0.75f);
				DrawCircleOutline(Graphics(), Hub.m_ScreenPos.x, Hub.m_ScreenPos.y, PulseRadius, 20, PulseColor);
			}
		}

		// Core dot with hover scaling
		const float DrawRadius = Hovered ? BasePinRadius * 1.35f : BasePinRadius;
		Graphics()->TextureClear();
		Graphics()->QuadsBegin();
		Graphics()->SetColor(PinColor);
		Graphics()->DrawCircle(Hub.m_ScreenPos.x, Hub.m_ScreenPos.y, DrawRadius, 18);

		// White center point
		Graphics()->SetColor(ColorRGBA(1.0f, 1.0f, 1.0f, DepthAlpha * 0.9f));
		Graphics()->DrawCircle(Hub.m_ScreenPos.x, Hub.m_ScreenPos.y, DrawRadius * 0.4f, 12);
		Graphics()->QuadsEnd();

		// Compact label when front-facing or hovered
		if((V.z > 0.45f && Hub.m_TotalServers > 0) || Hovered)
		{
			char aLabel[32];
			if(Hub.m_TotalPlayers > 0)
				str_format(aLabel, sizeof(aLabel), "%s %d", Hub.m_aCode, Hub.m_TotalPlayers);
			else
				str_format(aLabel, sizeof(aLabel), "%s", Hub.m_aCode);

			const float FontSize = 9.0f;
			const float Tw = TextRender()->TextWidth(FontSize, aLabel, -1);
			CUIRect Tag(Hub.m_ScreenPos.x + DrawRadius + 3.0f, Hub.m_ScreenPos.y - 7.0f, Tw + 6.0f, 14.0f);
			Tag.Draw(ColorRGBA(0.08f, 0.04f, 0.16f, DepthAlpha * 0.90f), IGraphics::CORNER_ALL, 3.0f);
			TextRender()->TextColor(Hovered ? ColorRGBA(0.95f, 0.65f, 1.0f, DepthAlpha) : ColorRGBA(0.85f, 0.80f, 0.95f, DepthAlpha));
			Ui()->DoLabel(&Tag, aLabel, FontSize, TEXTALIGN_MC);
			TextRender()->TextColor(TextRender()->DefaultTextColor());
		}
	}

	// Calculate and draw Custom Server pins (Gold Star / Diamond)
	m_HoveredCustomIndex = -1;
	for(size_t i = 0; i < m_vCustomServers.size(); ++i)
	{
		SCustomServer &Custom = m_vCustomServers[i];
		vec3 V = ProjectSphere(Custom.m_Lat, Custom.m_Lon, m_Yaw, m_Pitch);
		Custom.m_Depth = V.z;
		Custom.m_Visible = (V.z > 0.0f);
		if(!Custom.m_Visible)
			continue;

		const float BobCustom = std::sin(Time * 3.0f + (float)i * 1.7f) * 3.2f;
		Custom.m_ScreenPos = vec2(Center.x + V.x * Radius, Center.y + V.y * Radius + BobCustom);
		const float DepthAlpha = std::clamp(V.z * 1.6f, 0.35f, 1.0f);

		const float DistToMouse = distance(MousePos, Custom.m_ScreenPos);
		const bool Hovered = (DistToMouse <= 10.0f);
		if(Hovered && m_HoveredCustomIndex == -1)
			m_HoveredCustomIndex = (int)i;

		// Glowing gold star pulse
		const float Pulse = std::fmod(Time * 2.2f + (float)i * 0.5f, 1.0f);
		ColorRGBA GoldPulse(1.0f, 0.82f, 0.15f, (1.0f - Pulse) * DepthAlpha * 0.8f);
		DrawCircleOutline(Graphics(), Custom.m_ScreenPos.x, Custom.m_ScreenPos.y, 6.0f + Pulse * 12.0f, 20, GoldPulse);

		// Gold core
		Graphics()->TextureClear();
		Graphics()->QuadsBegin();
		Graphics()->SetColor(ColorRGBA(1.0f, 0.84f, 0.10f, DepthAlpha));
		Graphics()->DrawCircle(Custom.m_ScreenPos.x, Custom.m_ScreenPos.y, Hovered ? 7.0f : 5.0f, 16);

		// White center
		Graphics()->SetColor(ColorRGBA(1.0f, 1.0f, 1.0f, DepthAlpha));
		Graphics()->DrawCircle(Custom.m_ScreenPos.x, Custom.m_ScreenPos.y, 2.2f, 12);
		Graphics()->QuadsEnd();

		// Badge tag
		char aTag[64];
		str_format(aTag, sizeof(aTag), "★ %s", Custom.m_aName);
		const float Tw = TextRender()->TextWidth(9.0f, aTag, -1);
		CUIRect Tag(Custom.m_ScreenPos.x + 8.0f, Custom.m_ScreenPos.y - 7.0f, Tw + 6.0f, 14.0f);
		Tag.Draw(ColorRGBA(0.14f, 0.08f, 0.02f, DepthAlpha * 0.9f), IGraphics::CORNER_ALL, 3.0f);
		TextRender()->TextColor(ColorRGBA(1.0f, 0.85f, 0.25f, DepthAlpha));
		Ui()->DoLabel(&Tag, aTag, 9.0f, TEXTALIGN_MC);
		TextRender()->TextColor(TextRender()->DefaultTextColor());
	}
}

void CZZGlobe::RenderHubPopover(vec2 Anchor, CUIRect ClipBounds, vec2 MousePos, bool MousePressed, bool MouseClicked)
{
	if(m_SelectedHubIndex < 0 || m_SelectedHubIndex >= (int)m_vHubs.size())
		return;

	const SGeoHub &Hub = m_vHubs[m_SelectedHubIndex];

	// Popover dimensions
	const float PopW = 330.0f;
	const float PopH = 265.0f;

	// Smooth spring-cubic opening animation
	m_PopoverAnim = std::min(m_PopoverAnim + std::clamp(Client()->RenderFrameTime(), 0.0f, 0.05f) * 6.5f, 1.0f);
	const float Ease = 1.0f - std::pow(1.0f - m_PopoverAnim, 3.0f);
	const float Scale = 0.86f + 0.14f * Ease;
	const float Slide = (1.0f - Ease) * 16.0f;

	const float CurW = PopW * Scale;
	const float CurH = PopH * Scale;

	// Anchor directly ABOVE the circle pin (сверху кругляшка)
	float PopX = Anchor.x - CurW * 0.5f;
	float PopY = Anchor.y - CurH - 16.0f + Slide;
	bool ArrowDown = true;

	// If too close to top edge, flip to appear directly below
	if(PopY < ClipBounds.y + 8.0f)
	{
		PopY = Anchor.y + 16.0f - Slide;
		ArrowDown = false;
	}

	PopX = std::clamp(PopX, ClipBounds.x + 8.0f, ClipBounds.x + ClipBounds.w - CurW - 8.0f);
	PopY = std::clamp(PopY, ClipBounds.y + 8.0f, ClipBounds.y + ClipBounds.h - CurH - 8.0f);

	CUIRect Popover(PopX, PopY, CurW, CurH);

	// Connecting stem / pointer from the card to the circle on the globe
	{
		Graphics()->LinesBegin();
		Graphics()->SetColor(ColorRGBA(0.85f, 0.40f, 1.0f, 0.80f * Ease));
		vec2 StemOrigin(Anchor.x, ArrowDown ? Popover.y + Popover.h : Popover.y);
		IGraphics::CLineItem Line(StemOrigin.x, StemOrigin.y, Anchor.x, Anchor.y);
		Graphics()->LinesDraw(&Line, 1);
		Graphics()->LinesEnd();
	}

	// Card background & neon violet border
	Popover.Draw(ColorRGBA(0.08f, 0.04f, 0.16f, 0.96f * Ease), IGraphics::CORNER_ALL, 8.0f);
	Popover.DrawOutline(ColorRGBA(0.75f, 0.35f, 1.0f, 0.70f * Ease));

	CUIRect Header, SearchBar, Body;
	Popover.Margin(8.0f, &Body);
	Body.HSplitTop(34.0f, &Header, &Body);
	Body.HSplitTop(4.0f, nullptr, &Body);
	Body.HSplitTop(24.0f, &SearchBar, &Body);
	Body.HSplitTop(6.0f, nullptr, &Body);

	// Header: Hub Name, subtitle, and close button '✕'
	CUIRect TitleRect, CloseBtn;
	Header.VSplitRight(24.0f, &TitleRect, &CloseBtn);

	char aTitle[64], aSub[64];
	str_format(aTitle, sizeof(aTitle), "🌍 %s", Hub.m_aName);
	str_format(aSub, sizeof(aSub), "%d SERVERS ● %d PLAYERS ● BEST PING %dms", Hub.m_TotalServers, Hub.m_TotalPlayers, Hub.m_BestPing);

	CUIRect T1, T2;
	TitleRect.HSplitMid(&T1, &T2);
	TextRender()->TextColor(ColorRGBA(0.90f, 0.60f, 1.0f, Ease));
	Ui()->DoLabel(&T1, aTitle, 12.5f, TEXTALIGN_ML);
	TextRender()->TextColor(ColorRGBA(0.70f, 0.65f, 0.85f, 0.8f * Ease));
	Ui()->DoLabel(&T2, aSub, 9.0f, TEXTALIGN_ML);
	TextRender()->TextColor(TextRender()->DefaultTextColor());

	// Close button
	const bool HoverClose = Ui()->MouseInside(&CloseBtn);
	CloseBtn.Draw(HoverClose ? ColorRGBA(0.85f, 0.2f, 0.25f, 0.95f) : ColorRGBA(0.25f, 0.15f, 0.35f, 0.7f), IGraphics::CORNER_ALL, 4.0f);
	Ui()->DoLabel(&CloseBtn, "✕", 11.0f, TEXTALIGN_MC);
	if(HoverClose && MouseClicked)
	{
		m_SelectedHubIndex = -1;
		m_ClickConsumed = true;
		return;
	}

	// Search bar inside popover
	Ui()->DoEditBox(&m_PopoverSearchInput, &SearchBar, 11.0f);

	// Filtered servers list
	const char *pFilter = m_PopoverSearchInput.GetString();
	std::vector<const CServerInfo *> vFiltered;
	for(const auto *pS : Hub.m_vpServers)
	{
		if(!pFilter || !str_length(pFilter) || str_find_nocase(pS->m_aName, pFilter) || str_find_nocase(pS->m_aMap, pFilter) || str_find_nocase(pS->m_aGameType, pFilter))
		{
			vFiltered.push_back(pS);
		}
	}

	// Scroll wheel inside popover
	if(Ui()->MouseInside(&Body))
	{
		if(Input()->KeyPress(KEY_MOUSE_WHEEL_UP))
			m_PopoverScroll = std::max(0.0f, m_PopoverScroll - 48.0f);
		if(Input()->KeyPress(KEY_MOUSE_WHEEL_DOWN))
			m_PopoverScroll = std::max(0.0f, m_PopoverScroll + 48.0f);
	}

	const float ItemH = 44.0f;
	const float ItemSpacing = 4.0f;
	const float TotalH = vFiltered.size() * (ItemH + ItemSpacing);
	m_PopoverScroll = std::clamp(m_PopoverScroll, 0.0f, std::max(0.0f, TotalH - Body.h));

	float Y = Body.y - m_PopoverScroll;
	for(size_t i = 0; i < vFiltered.size(); ++i)
	{
		const CServerInfo *pServer = vFiltered[i];
		CUIRect Card(Body.x, Y, Body.w, ItemH);
		Y += ItemH + ItemSpacing;

		// Virtualized clipping
		if(Card.y + Card.h < Body.y || Card.y > Body.y + Body.h)
			continue;

		const bool HoverCard = Ui()->MouseInside(&Card);
		Card.Draw(HoverCard ? ColorRGBA(0.18f, 0.09f, 0.32f, 0.95f) : ColorRGBA(0.11f, 0.06f, 0.20f, 0.85f), IGraphics::CORNER_ALL, 5.0f);

		CUIRect InfoCol, ConnectBtn;
		Card.Margin(5.0f, &InfoCol);
		InfoCol.VSplitRight(68.0f, &InfoCol, &ConnectBtn);
		ConnectBtn.Margin(2.0f, &ConnectBtn);

		CUIRect Line1, Line2;
		InfoCol.HSplitMid(&Line1, &Line2);

		char aName[64];
		str_copy(aName, pServer->m_aName);
		TextRender()->TextColor(HoverCard ? ColorRGBA(1.0f, 1.0f, 1.0f, Ease) : ColorRGBA(0.92f, 0.88f, 0.98f, Ease));
		Ui()->DoLabel(&Line1, aName, 11.0f, TEXTALIGN_ML);

		char aMeta[96];
		str_format(aMeta, sizeof(aMeta), "%s ● %d/%d ● %dms", pServer->m_aMap, pServer->m_NumPlayers, pServer->m_MaxPlayers, pServer->m_Latency);
		TextRender()->TextColor(ColorRGBA(0.70f, 0.65f, 0.85f, 0.8f * Ease));
		Ui()->DoLabel(&Line2, aMeta, 9.0f, TEXTALIGN_ML);
		TextRender()->TextColor(TextRender()->DefaultTextColor());

		// Connect button
		const bool HoverBtn = Ui()->MouseInside(&ConnectBtn);
		ConnectBtn.Draw(HoverBtn ? ColorRGBA(0.85f, 0.35f, 1.0f, 0.98f) : ColorRGBA(0.68f, 0.22f, 0.92f, 0.90f), IGraphics::CORNER_ALL, 4.0f);
		TextRender()->TextColor(ColorRGBA(1, 1, 1, Ease));
		Ui()->DoLabel(&ConnectBtn, "CONNECT", 9.5f, TEXTALIGN_MC);
		TextRender()->TextColor(TextRender()->DefaultTextColor());

		if((HoverBtn || HoverCard) && MouseClicked)
		{
			m_ClickConsumed = true;
			if(pServer->m_aAddress[0])
			{
				char aAddr[128];
				str_copy(aAddr, pServer->m_aAddress);
				Client()->Connect(aAddr);
			}
			return;
		}
	}
}

void CZZGlobe::RenderCustomPopover(vec2 Anchor, CUIRect ClipBounds, vec2 MousePos, bool MousePressed, bool MouseClicked)
{
	if(m_SelectedCustomIndex < 0 || m_SelectedCustomIndex >= (int)m_vCustomServers.size())
		return;

	const SCustomServer &Custom = m_vCustomServers[m_SelectedCustomIndex];

	const float PopW = 280.0f;
	const float PopH = 130.0f;

	// Smooth spring-cubic opening animation
	m_PopoverAnim = std::min(m_PopoverAnim + std::clamp(Client()->RenderFrameTime(), 0.0f, 0.05f) * 6.5f, 1.0f);
	const float Ease = 1.0f - std::pow(1.0f - m_PopoverAnim, 3.0f);
	const float Scale = 0.86f + 0.14f * Ease;
	const float Slide = (1.0f - Ease) * 16.0f;

	const float CurW = PopW * Scale;
	const float CurH = PopH * Scale;

	float PopX = Anchor.x - CurW * 0.5f;
	float PopY = Anchor.y - CurH - 16.0f + Slide;
	bool ArrowDown = true;
	if(PopY < ClipBounds.y + 8.0f)
	{
		PopY = Anchor.y + 16.0f - Slide;
		ArrowDown = false;
	}

	PopX = std::clamp(PopX, ClipBounds.x + 8.0f, ClipBounds.x + ClipBounds.w - CurW - 8.0f);
	PopY = std::clamp(PopY, ClipBounds.y + 8.0f, ClipBounds.y + ClipBounds.h - CurH - 8.0f);

	CUIRect Popover(PopX, PopY, CurW, CurH);

	// Connecting pointer
	{
		Graphics()->LinesBegin();
		Graphics()->SetColor(ColorRGBA(1.0f, 0.84f, 0.20f, 0.85f * Ease));
		vec2 StemOrigin(Anchor.x, ArrowDown ? Popover.y + Popover.h : Popover.y);
		IGraphics::CLineItem Line(StemOrigin.x, StemOrigin.y, Anchor.x, Anchor.y);
		Graphics()->LinesDraw(&Line, 1);
		Graphics()->LinesEnd();
	}

	Popover.Draw(ColorRGBA(0.12f, 0.07f, 0.02f, 0.97f * Ease), IGraphics::CORNER_ALL, 8.0f);
	Popover.DrawOutline(ColorRGBA(1.0f, 0.84f, 0.20f, 0.70f * Ease));

	CUIRect Header, Sub, Actions;
	Popover.Margin(10.0f, &Header);
	Header.HSplitTop(26.0f, &Header, &Sub);
	Sub.HSplitBottom(32.0f, &Sub, &Actions);

	CUIRect Title, Close;
	Header.VSplitRight(20.0f, &Title, &Close);

	char aTitle[64], aSub[128];
	str_format(aTitle, sizeof(aTitle), "★ %s", Custom.m_aName);
	str_format(aSub, sizeof(aSub), "Address: %s\nRegion: %s (Lat: %.1f, Lon: %.1f)", Custom.m_aAddress, Custom.m_aCountry, Custom.m_Lat, Custom.m_Lon);

	TextRender()->TextColor(ColorRGBA(1.0f, 0.85f, 0.30f, Ease));
	Ui()->DoLabel(&Title, aTitle, 12.5f, TEXTALIGN_ML);

	const bool HoverClose = Ui()->MouseInside(&Close);
	Close.Draw(HoverClose ? ColorRGBA(0.85f, 0.2f, 0.2f, 0.95f) : ColorRGBA(0.35f, 0.20f, 0.10f, 0.7f), IGraphics::CORNER_ALL, 4.0f);
	Ui()->DoLabel(&Close, "✕", 10.0f, TEXTALIGN_MC);
	if(HoverClose && MouseClicked)
	{
		m_SelectedCustomIndex = -1;
		m_ClickConsumed = true;
		return;
	}

	TextRender()->TextColor(ColorRGBA(0.85f, 0.85f, 0.90f, 0.85f * Ease));
	Ui()->DoLabel(&Sub, aSub, 10.0f, TEXTALIGN_ML);
	TextRender()->TextColor(TextRender()->DefaultTextColor());

	CUIRect ConnBtn, DelBtn;
	Actions.VSplitMid(&ConnBtn, &DelBtn, 8.0f);

	const bool HoverConn = Ui()->MouseInside(&ConnBtn);
	ConnBtn.Draw(HoverConn ? ColorRGBA(0.25f, 0.85f, 0.45f, 0.95f) : ColorRGBA(0.18f, 0.65f, 0.32f, 0.90f), IGraphics::CORNER_ALL, 4.0f);
	Ui()->DoLabel(&ConnBtn, "CONNECT", 10.0f, TEXTALIGN_MC);

	const bool HoverDel = Ui()->MouseInside(&DelBtn);
	DelBtn.Draw(HoverDel ? ColorRGBA(0.85f, 0.25f, 0.25f, 0.95f) : ColorRGBA(0.60f, 0.18f, 0.18f, 0.85f), IGraphics::CORNER_ALL, 4.0f);
	Ui()->DoLabel(&DelBtn, "DELETE", 10.0f, TEXTALIGN_MC);

	if(HoverConn && MouseClicked)
	{
		m_ClickConsumed = true;
		Client()->Connect(Custom.m_aAddress);
		return;
	}
	if(HoverDel && MouseClicked)
	{
		m_ClickConsumed = true;
		RemoveCustomServer(m_SelectedCustomIndex);
		m_SelectedCustomIndex = -1;
		return;
	}
}

void CZZGlobe::RenderCustomServersView(CUIRect Area, vec2 MousePos, bool MousePressed, bool MouseClicked)
{
	Area.Draw(ColorRGBA(0.08f, 0.04f, 0.16f, 0.94f), IGraphics::CORNER_ALL, 8.0f);
	Area.DrawOutline(ColorRGBA(0.65f, 0.25f, 0.95f, 0.50f));

	CUIRect Header, Body;
	Area.Margin(12.0f, &Body);
	Body.HSplitTop(36.0f, &Header, &Body);
	Body.HSplitTop(8.0f, nullptr, &Body);

	CUIRect Title, AddBtn;
	Header.VSplitRight(140.0f, &Title, &AddBtn);

	TextRender()->TextColor(ColorRGBA(1.0f, 0.85f, 0.25f, 1.0f));
	Ui()->DoLabel(&Title, "★ CUSTOM SERVERS MANAGER", 14.0f, TEXTALIGN_ML);
	TextRender()->TextColor(TextRender()->DefaultTextColor());

	const bool HoverAdd = Ui()->MouseInside(&AddBtn);
	AddBtn.Draw(HoverAdd ? ColorRGBA(0.85f, 0.35f, 1.0f, 0.95f) : ColorRGBA(0.65f, 0.22f, 0.90f, 0.85f), IGraphics::CORNER_ALL, 5.0f);
	Ui()->DoLabel(&AddBtn, "+ ADD SERVER", 11.0f, TEXTALIGN_MC);
	if(HoverAdd && MouseClicked)
	{
		m_ShowAddModal = true;
		m_ClickConsumed = true;
		return;
	}

	if(m_vCustomServers.empty())
	{
		CUIRect EmptyBox;
		Body.HSplitMid(&EmptyBox, nullptr);
		TextRender()->TextColor(ColorRGBA(0.7f, 0.65f, 0.85f, 0.7f));
		Ui()->DoLabel(&EmptyBox, "No custom servers added yet. Click '+ ADD SERVER' to pin one to the globe!", 12.0f, TEXTALIGN_MC);
		TextRender()->TextColor(TextRender()->DefaultTextColor());
		return;
	}

	if(Ui()->MouseInside(&Body))
	{
		if(Input()->KeyPress(KEY_MOUSE_WHEEL_UP))
			m_CustomListScroll = std::max(0.0f, m_CustomListScroll - 50.0f);
		if(Input()->KeyPress(KEY_MOUSE_WHEEL_DOWN))
			m_CustomListScroll = std::max(0.0f, m_CustomListScroll + 50.0f);
	}

	const float ItemH = 50.0f;
	const float ItemSpacing = 6.0f;
	const float TotalH = m_vCustomServers.size() * (ItemH + ItemSpacing);
	m_CustomListScroll = std::clamp(m_CustomListScroll, 0.0f, std::max(0.0f, TotalH - Body.h));

	float Y = Body.y - m_CustomListScroll;
	for(size_t i = 0; i < m_vCustomServers.size(); ++i)
	{
		const SCustomServer &Custom = m_vCustomServers[i];
		CUIRect Card(Body.x, Y, Body.w, ItemH);
		Y += ItemH + ItemSpacing;

		if(Card.y + Card.h < Body.y || Card.y > Body.y + Body.h)
			continue;

		const bool HoverCard = Ui()->MouseInside(&Card);
		Card.Draw(HoverCard ? ColorRGBA(0.18f, 0.09f, 0.32f, 0.90f) : ColorRGBA(0.11f, 0.06f, 0.20f, 0.85f), IGraphics::CORNER_ALL, 6.0f);

		CUIRect InfoCol, Actions;
		Card.Margin(6.0f, &InfoCol);
		InfoCol.VSplitRight(160.0f, &InfoCol, &Actions);

		CUIRect L1, L2;
		InfoCol.HSplitMid(&L1, &L2);

		char aName[64], aAddr[128];
		str_format(aName, sizeof(aName), "★ %s", Custom.m_aName);
		str_format(aAddr, sizeof(aAddr), "IP: %s  ●  Region: %s (Lat: %.1f, Lon: %.1f)", Custom.m_aAddress, Custom.m_aCountry, Custom.m_Lat, Custom.m_Lon);

		TextRender()->TextColor(ColorRGBA(1.0f, 0.85f, 0.3f, 1.0f));
		Ui()->DoLabel(&L1, aName, 12.0f, TEXTALIGN_ML);
		TextRender()->TextColor(ColorRGBA(0.75f, 0.70f, 0.88f, 0.8f));
		Ui()->DoLabel(&L2, aAddr, 10.0f, TEXTALIGN_ML);
		TextRender()->TextColor(TextRender()->DefaultTextColor());

		CUIRect ConnBtn, DelBtn;
		Actions.VSplitMid(&ConnBtn, &DelBtn, 6.0f);

		const bool HoverConn = Ui()->MouseInside(&ConnBtn);
		ConnBtn.Draw(HoverConn ? ColorRGBA(0.85f, 0.35f, 1.0f, 0.95f) : ColorRGBA(0.68f, 0.22f, 0.92f, 0.85f), IGraphics::CORNER_ALL, 4.0f);
		TextRender()->TextColor(ColorRGBA(1, 1, 1, 1));
		Ui()->DoLabel(&ConnBtn, "CONNECT", 10.0f, TEXTALIGN_MC);

		const bool HoverDel = Ui()->MouseInside(&DelBtn);
		DelBtn.Draw(HoverDel ? ColorRGBA(0.85f, 0.25f, 0.25f, 0.95f) : ColorRGBA(0.60f, 0.18f, 0.18f, 0.85f), IGraphics::CORNER_ALL, 4.0f);
		Ui()->DoLabel(&DelBtn, "DELETE", 10.0f, TEXTALIGN_MC);
		TextRender()->TextColor(TextRender()->DefaultTextColor());

		if(HoverConn && MouseClicked)
		{
			m_ClickConsumed = true;
			Client()->Connect(Custom.m_aAddress);
			return;
		}
		if(HoverDel && MouseClicked)
		{
			m_ClickConsumed = true;
			RemoveCustomServer(i);
			return;
		}
	}
}

void CZZGlobe::RenderAddServerModal(CUIRect Area, vec2 MousePos, bool MousePressed, bool MouseClicked)
{
	Area.Draw(ColorRGBA(0.0f, 0.0f, 0.0f, 0.75f), IGraphics::CORNER_NONE, 0.0f);

	const float ModalW = 420.0f;
	const float ModalH = 260.0f;
	CUIRect Modal(Area.x + (Area.w - ModalW) * 0.5f, Area.y + (Area.h - ModalH) * 0.5f, ModalW, ModalH);
	Modal.Draw(ColorRGBA(0.08f, 0.04f, 0.16f, 0.98f), IGraphics::CORNER_ALL, 8.0f);
	Modal.DrawOutline(ColorRGBA(0.75f, 0.35f, 1.0f, 0.65f));

	CUIRect Header, Form, Footer;
	Modal.Margin(16.0f, &Form);
	Form.HSplitTop(30.0f, &Header, &Form);
	Form.HSplitBottom(36.0f, &Form, &Footer);
	Form.Margin(4.0f, &Form);

	TextRender()->TextColor(ColorRGBA(0.90f, 0.60f, 1.0f, 1.0f));
	Ui()->DoLabel(&Header, "➕ ADD CUSTOM SERVER", 14.0f, TEXTALIGN_MC);
	TextRender()->TextColor(TextRender()->DefaultTextColor());

	CUIRect Row1, Row2, Row3;
	Form.HSplitTop(42.0f, &Row1, &Form);
	Form.HSplitTop(42.0f, &Row2, &Form);
	Form.HSplitTop(42.0f, &Row3, &Form);

	CUIRect Lbl1, Box1;
	Row1.HSplitTop(15.0f, &Lbl1, &Box1);
	Ui()->DoLabel(&Lbl1, "Server Address (IP:Port or Domain:Port):", 10.0f, TEXTALIGN_ML);
	Ui()->DoEditBox(&m_AddAddressInput, &Box1, 11.5f);

	CUIRect Lbl2, Box2;
	Row2.HSplitTop(15.0f, &Lbl2, &Box2);
	Ui()->DoLabel(&Lbl2, "Server Name / Description (Optional):", 10.0f, TEXTALIGN_ML);
	Ui()->DoEditBox(&m_AddNameInput, &Box2, 11.5f);

	CUIRect Lbl3, Box3;
	Row3.HSplitTop(15.0f, &Lbl3, &Box3);
	Ui()->DoLabel(&Lbl3, "Geographic Region (Plaque on Globe):", 10.0f, TEXTALIGN_ML);

	CUIRect PrevBtn, NextBtn, CountryText;
	Box3.VSplitLeft(30.0f, &PrevBtn, &Box3);
	Box3.VSplitRight(30.0f, &CountryText, &NextBtn);

	const bool HoverPrev = Ui()->MouseInside(&PrevBtn);
	PrevBtn.Draw(HoverPrev ? ColorRGBA(0.35f, 0.18f, 0.50f, 0.9f) : ColorRGBA(0.18f, 0.09f, 0.28f, 0.8f), IGraphics::CORNER_ALL, 4.0f);
	Ui()->DoLabel(&PrevBtn, "<", 12.0f, TEXTALIGN_MC);
	if(HoverPrev && MouseClicked)
	{
		m_ClickConsumed = true;
		m_AddCountryIndex = (m_AddCountryIndex + (int)std::size(s_aCountrySelectors) - 1) % (int)std::size(s_aCountrySelectors);
	}

	CountryText.Draw(ColorRGBA(0.12f, 0.06f, 0.22f, 0.9f), IGraphics::CORNER_ALL, 4.0f);
	Ui()->DoLabel(&CountryText, s_aCountrySelectors[m_AddCountryIndex].m_pLabel, 11.0f, TEXTALIGN_MC);

	const bool HoverNext = Ui()->MouseInside(&NextBtn);
	NextBtn.Draw(HoverNext ? ColorRGBA(0.35f, 0.18f, 0.50f, 0.9f) : ColorRGBA(0.18f, 0.09f, 0.28f, 0.8f), IGraphics::CORNER_ALL, 4.0f);
	Ui()->DoLabel(&NextBtn, ">", 12.0f, TEXTALIGN_MC);
	if(HoverNext && MouseClicked)
	{
		m_ClickConsumed = true;
		m_AddCountryIndex = (m_AddCountryIndex + 1) % (int)std::size(s_aCountrySelectors);
	}

	CUIRect SaveBtn, CancelBtn;
	Footer.VSplitMid(&SaveBtn, &CancelBtn, 12.0f);

	const bool HoverSave = Ui()->MouseInside(&SaveBtn);
	SaveBtn.Draw(HoverSave ? ColorRGBA(0.85f, 0.35f, 1.0f, 0.95f) : ColorRGBA(0.68f, 0.22f, 0.92f, 0.85f), IGraphics::CORNER_ALL, 5.0f);
	Ui()->DoLabel(&SaveBtn, "SAVE & PIN", 11.5f, TEXTALIGN_MC);

	const bool HoverCancel = Ui()->MouseInside(&CancelBtn);
	CancelBtn.Draw(HoverCancel ? ColorRGBA(0.35f, 0.30f, 0.45f, 0.95f) : ColorRGBA(0.22f, 0.18f, 0.28f, 0.85f), IGraphics::CORNER_ALL, 5.0f);
	Ui()->DoLabel(&CancelBtn, "CANCEL", 11.5f, TEXTALIGN_MC);

	if(HoverSave && MouseClicked)
	{
		m_ClickConsumed = true;
		const char *pAddr = m_AddAddressInput.GetString();
		const char *pName = m_AddNameInput.GetString();
		if(pAddr && str_length(pAddr))
		{
			AddCustomServer(pAddr, pName, s_aCountrySelectors[m_AddCountryIndex].m_pCode);
			m_AddAddressInput.Clear();
			m_AddNameInput.Clear();
			m_ShowAddModal = false;
		}
	}
	else if(HoverCancel && MouseClicked)
	{
		m_ClickConsumed = true;
		m_ShowAddModal = false;
	}
}

void CZZGlobe::RenderBackdrop(vec2 Center, float Radius)
{
	if(!g_Config.m_ClZzGlobe)
		return;

	// No hit testing, aggregation or refresh here: the browser owns input and networking.
	m_Dragging = false;
	const float Time = Client()->LocalTime();
	if(g_Config.m_ClMioGlobeStyle)
		DrawBlackSun(Center, Radius);
	else
	{
	DrawAtmosphere(Center, Radius);
	DrawOcean(Center, Radius);
	DrawContinents(Center, Radius, m_Yaw, m_Pitch);
	DrawGrid(Center, Radius, m_Yaw, m_Pitch);
	DrawNetworkArcs(Center, Radius, m_Yaw, m_Pitch, Time);
	DrawClouds(Center, Radius, m_Yaw, m_Pitch, Time);
	}
}

void CZZGlobe::Render(CUIRect Area)
{
	if(!g_Config.m_ClZzGlobe)
		return;

	if(ServerBrowser()->NumServers() == 0 && !ServerBrowser()->IsGettingServerlist())
	{
		ServerBrowser()->Refresh(IServerBrowser::TYPE_INTERNET);
	}

	UpdateAggregation();

	const vec2 MousePos = Ui()->MousePos();
	const bool MousePressed = (Ui()->MouseButton(0) != 0);
	const bool MouseClicked = (Ui()->MouseButtonClicked(0) != 0);

	if(!MousePressed)
	{
		m_ClickConsumed = false;
		m_Dragging = false;
	}

	CUIRect TopBar, ContentArea;
	Area.HSplitTop(32.0f, &TopBar, &ContentArea);
	ContentArea.Margin(6.0f, &ContentArea);

	// Top Bar: Title & Navigation Tabs
	CUIRect TitleRect, TabsRect;
	TopBar.VSplitLeft(280.0f, &TitleRect, &TabsRect);

	int TotalActivePlayers = 0;
	for(const auto &Hub : m_vHubs)
		TotalActivePlayers += Hub.m_TotalPlayers;

	char aStats[64];
	str_format(aStats, sizeof(aStats), "🌍 WORLD GLOBE  ●  %d Players", TotalActivePlayers);
	TextRender()->TextColor(ColorRGBA(0.85f, 0.50f, 1.0f, 1.0f));
	Ui()->DoLabel(&TitleRect, aStats, 13.0f, TEXTALIGN_ML);
	TextRender()->TextColor(TextRender()->DefaultTextColor());

	CUIRect TabGlobe, TabCustom, TabAdd, TabRefresh;
	TabsRect.VSplitLeft(110.0f, &TabGlobe, &TabsRect);
	TabsRect.VSplitLeft(6.0f, nullptr, &TabsRect);
	TabsRect.VSplitLeft(145.0f, &TabCustom, &TabsRect);
	TabsRect.VSplitLeft(6.0f, nullptr, &TabsRect);
	TabsRect.VSplitLeft(110.0f, &TabAdd, &TabsRect);
	TabsRect.VSplitLeft(6.0f, nullptr, &TabsRect);
	TabsRect.VSplitLeft(80.0f, &TabRefresh, &TabsRect);

	const auto DoTab = [&](CUIRect &R, const char *pLabel, bool Active) {
		const bool Hover = Ui()->MouseInside(&R);
		ColorRGBA Bg = Active ? ColorRGBA(0.68f, 0.22f, 0.92f, 0.85f) : (Hover ? ColorRGBA(0.28f, 0.12f, 0.42f, 0.75f) : ColorRGBA(0.12f, 0.06f, 0.22f, 0.6f));
		R.Draw(Bg, IGraphics::CORNER_ALL, 5.0f);
		TextRender()->TextColor(Active ? ColorRGBA(1, 1, 1, 1) : ColorRGBA(0.85f, 0.80f, 0.95f, 0.85f));
		Ui()->DoLabel(&R, pLabel, 11.0f, TEXTALIGN_MC);
		TextRender()->TextColor(TextRender()->DefaultTextColor());
		return Hover && MouseClicked;
	};

	if(DoTab(TabGlobe, "🌐 GLOBE", m_CurrentTab == TAB_GLOBE))
	{
		m_CurrentTab = TAB_GLOBE;
		m_ClickConsumed = true;
	}

	char aCustomLabel[64];
	str_format(aCustomLabel, sizeof(aCustomLabel), "★ CUSTOM (%d)", (int)m_vCustomServers.size());
	if(DoTab(TabCustom, aCustomLabel, m_CurrentTab == TAB_CUSTOM_SERVERS))
	{
		m_CurrentTab = TAB_CUSTOM_SERVERS;
		m_ClickConsumed = true;
	}

	if(DoTab(TabAdd, "+ ADD", false))
	{
		m_ShowAddModal = true;
		m_ClickConsumed = true;
	}

	if(DoTab(TabRefresh, "REFRESH", false))
	{
		m_ClickConsumed = true;
		ServerBrowser()->Refresh(IServerBrowser::TYPE_INTERNET, true);
	}

	// Render Content
	if(m_CurrentTab == TAB_CUSTOM_SERVERS)
	{
		RenderCustomServersView(ContentArea, MousePos, MousePressed, MouseClicked);
	}
	else
	{
		const float StarsTime = (float)(time_get() % (time_freq() * 1000)) / (float)time_freq();
		DrawBackgroundStars(ContentArea, StarsTime);

		const vec2 Center(ContentArea.x + ContentArea.w * 0.5f, ContentArea.y + ContentArea.h * 0.52f);
		const float MaxR = std::min(ContentArea.w * 0.44f, ContentArea.h * 0.44f);
		m_Radius = std::clamp(m_Radius, 130.0f, std::max(130.0f, MaxR));

		const float DistToCenter = distance(MousePos, Center);
		const bool OverGlobe = (DistToCenter <= m_Radius * 1.15f);

		// Zoom with scroll wheel
		if(OverGlobe && !m_ShowAddModal && m_SelectedHubIndex == -1 && m_SelectedCustomIndex == -1)
		{
			if(Input()->KeyPress(KEY_MOUSE_WHEEL_UP))
				m_Radius = std::min(m_Radius + 12.0f, MaxR);
			if(Input()->KeyPress(KEY_MOUSE_WHEEL_DOWN))
				m_Radius = std::max(m_Radius - 12.0f, 130.0f);
		}

		// Click detection on circles
		if(MouseClicked && !m_ClickConsumed)
		{
			if(m_HoveredHubIndex >= 0)
			{
				m_SelectedHubIndex = m_HoveredHubIndex;
				m_SelectedCustomIndex = -1;
				m_PopoverAnim = 0.0f;
				m_ClickConsumed = true;
			}
			else if(m_HoveredCustomIndex >= 0)
			{
				m_SelectedCustomIndex = m_HoveredCustomIndex;
				m_SelectedHubIndex = -1;
				m_PopoverAnim = 0.0f;
				m_ClickConsumed = true;
			}
			else if(OverGlobe)
			{
				m_Dragging = true;
				m_LastMousePos = MousePos;
			}
			else
			{
				// Clicked outside popover
				m_SelectedHubIndex = -1;
				m_SelectedCustomIndex = -1;
			}
		}

		// Dragging rotation - ONLY rotates when user drags it manually!
		if(m_Dragging && MousePressed)
		{
			const vec2 Delta = MousePos - m_LastMousePos;
			m_Yaw += Delta.x * 0.0055f;
			m_Pitch -= Delta.y * 0.0055f;
			m_Pitch = std::clamp(m_Pitch, -1.30f, 1.30f);
			m_VelYaw = Delta.x * 0.004f;
			m_VelPitch = -Delta.y * 0.004f;
			m_LastMousePos = MousePos;
		}
		else
		{
			// Natural inertia decay to complete standstill (no self movement!)
			m_Yaw += m_VelYaw;
			m_Pitch = std::clamp(m_Pitch + m_VelPitch, -1.30f, 1.30f);
			m_VelYaw *= 0.88f;
			m_VelPitch *= 0.88f;
			if(std::abs(m_VelYaw) < 0.00005f)
				m_VelYaw = 0.0f;
			if(std::abs(m_VelPitch) < 0.00005f)
				m_VelPitch = 0.0f;
		}

		RenderGlobe(Center, m_Radius, MousePos, MousePressed, MouseClicked);

		// Render popover directly above the selected circle
		if(m_SelectedHubIndex >= 0 && m_SelectedHubIndex < (int)m_vHubs.size())
		{
			const SGeoHub &Hub = m_vHubs[m_SelectedHubIndex];
			if(Hub.m_Visible)
			{
				RenderHubPopover(Hub.m_ScreenPos, ContentArea, MousePos, MousePressed, MouseClicked);
			}
		}
		else if(m_SelectedCustomIndex >= 0 && m_SelectedCustomIndex < (int)m_vCustomServers.size())
		{
			const SCustomServer &Custom = m_vCustomServers[m_SelectedCustomIndex];
			if(Custom.m_Visible)
			{
				RenderCustomPopover(Custom.m_ScreenPos, ContentArea, MousePos, MousePressed, MouseClicked);
			}
		}
	}

	if(m_ShowAddModal)
	{
		RenderAddServerModal(Area, MousePos, MousePressed, MouseClicked);
	}
}
