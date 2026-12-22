/* Jungle theme: procedural vines, leaves, flowers, fireflies and a full jungle scene.
 * Everything is drawn with plain untextured quads (no new assets needed). Header only. */
#ifndef GAME_CLIENT_COMPONENTS_JUNGLE_THEME_H
#define GAME_CLIENT_COMPONENTS_JUNGLE_THEME_H

#include <base/color.h>
#include <base/vmath.h>

#include <engine/graphics.h>

#include <algorithm>
#include <cmath>

namespace Jungle
{
constexpr float PI = 3.14159265358979f;

// ------------------------------------------------------------------ palette
inline const ColorRGBA BG_TOP(0.05f, 0.17f, 0.11f, 1.0f);
inline const ColorRGBA BG_BOTTOM(0.008f, 0.035f, 0.02f, 1.0f);
inline const ColorRGBA PANEL(0.03f, 0.075f, 0.045f, 1.0f);
inline const ColorRGBA PANEL_LIGHT(0.07f, 0.15f, 0.085f, 1.0f);
inline const ColorRGBA MOSS(0.20f, 0.46f, 0.18f, 1.0f);
inline const ColorRGBA LEAF_DARK(0.05f, 0.24f, 0.09f, 1.0f);
inline const ColorRGBA LEAF(0.16f, 0.55f, 0.20f, 1.0f);
inline const ColorRGBA LEAF_LIGHT(0.52f, 0.86f, 0.30f, 1.0f);
inline const ColorRGBA STEM(0.22f, 0.33f, 0.11f, 1.0f);
inline const ColorRGBA STEM_DARK(0.11f, 0.17f, 0.06f, 1.0f);
inline const ColorRGBA LIME(0.62f, 0.95f, 0.32f, 1.0f);
inline const ColorRGBA GOLD(1.0f, 0.84f, 0.32f, 1.0f);
inline const ColorRGBA FIREFLY(0.86f, 1.0f, 0.48f, 1.0f);
inline const ColorRGBA TEXT(0.92f, 0.98f, 0.88f, 1.0f);
inline const ColorRGBA TEXT_DIM(0.60f, 0.72f, 0.58f, 1.0f);

// ------------------------------------------------------------------ autumn & halloween palettes


inline ColorRGBA PetalColor(int i)
{
	static const ColorRGBA s_aPetals[] = {
		ColorRGBA(1.0f, 0.42f, 0.66f, 1.0f), // orchid pink
		ColorRGBA(1.0f, 0.36f, 0.24f, 1.0f), // hibiscus
		ColorRGBA(1.0f, 0.82f, 0.28f, 1.0f), // frangipani yellow
		ColorRGBA(0.78f, 0.52f, 1.0f, 1.0f), // violet orchid
		ColorRGBA(0.98f, 0.96f, 0.90f, 1.0f), // white lily
		ColorRGBA(1.0f, 0.58f, 0.30f, 1.0f), // mango
	};
	return s_aPetals[((i % 6) + 6) % 6];
}

// ------------------------------------------------------------------ helpers
inline float Rand(int i, int Salt = 0)
{
	const float v = std::sin(i * 12.9898f + Salt * 78.233f + 0.5f) * 43758.5453f;
	return v - std::floor(v);
}

inline ColorRGBA Mix(const ColorRGBA &A, const ColorRGBA &B, float t)
{
	return ColorRGBA(A.r + (B.r - A.r) * t, A.g + (B.g - A.g) * t, A.b + (B.b - A.b) * t, A.a + (B.a - A.a) * t);
}

inline ColorRGBA A(const ColorRGBA &C, float Alpha)
{
	return ColorRGBA(C.r, C.g, C.b, C.a * Alpha);
}

// colors for the 4 vertices of a freeform item in its own order (the quad is drawn 0-1-3-2)
inline void Colors(IGraphics *pG, const ColorRGBA &c0, const ColorRGBA &c1, const ColorRGBA &c2, const ColorRGBA &c3)
{
	pG->SetColor4(c0, c1, c3, c2);
}

inline void Begin(IGraphics *pG)
{
	pG->TextureClear();
	pG->QuadsBegin();
}

inline void End(IGraphics *pG)
{
	pG->QuadsEnd();
}

// all functions below must be called between Begin() and End()

inline void Circle(IGraphics *pG, vec2 P, float R, const ColorRGBA &C, int Segments = 24)
{
	if(R <= 0.05f || C.a <= 0.002f)
		return;
	pG->SetColor(C);
	pG->DrawCircle(P.x, P.y, R, Segments);
}

// soft glow: layered circles
inline void Glow(IGraphics *pG, vec2 P, float R, const ColorRGBA &C, int Layers = 5)
{
	for(int k = 0; k < Layers; k++)
	{
		const float t = (k + 1) / (float)Layers;
		Circle(pG, P, R * (1.0f - t * 0.8f), A(C, 0.22f * t * t), 28);
	}
}

inline void Segment(IGraphics *pG, vec2 P0, vec2 P1, float W0, float W1, const ColorRGBA &Light0, const ColorRGBA &Dark0, const ColorRGBA &Light1, const ColorRGBA &Dark1)
{
	const vec2 d = P1 - P0;
	const float l = length(d);
	if(l < 0.01f)
		return;
	const vec2 n = vec2(-d.y, d.x) / l;
	Colors(pG, Light0, Light1, Dark0, Dark1);
	const IGraphics::CFreeformItem Item(P0 + n * W0, P1 + n * W1, P0 - n * W0, P1 - n * W1);
	pG->QuadsDrawFreeform(&Item, 1);
}

// a pointed leaf from Base towards Angle, with a darker and a lighter half and a light midrib
inline void Leaf(IGraphics *pG, vec2 Base, float Angle, float Len, float Width, const ColorRGBA &Dark, const ColorRGBA &Light, float Alpha = 1.0f)
{
	if(Len < 0.5f || Alpha <= 0.01f)
		return;
	const vec2 d(std::cos(Angle), std::sin(Angle));
	const vec2 n(-d.y, d.x);
	const vec2 Tip = Base + d * Len;
	// outline of one half (smooth, widest at ~40%)
	static const float s_aT[4] = {0.16f, 0.40f, 0.66f, 0.87f};
	static const float s_aW[4] = {0.68f, 1.0f, 0.86f, 0.46f};
	vec2 aL[4], aR[4];
	for(int i = 0; i < 4; i++)
	{
		const vec2 c = Base + d * (Len * s_aT[i]);
		aL[i] = c + n * (Width * s_aW[i]);
		aR[i] = c - n * (Width * s_aW[i]);
	}
	const ColorRGBA BaseC = A(Dark, Alpha), TipC = A(Light, Alpha);
	const ColorRGBA MidC = A(Mix(Dark, Light, 0.6f), Alpha), Mid2C = A(Mix(Dark, Light, 0.85f), Alpha);
	const ColorRGBA Shade = A(Mix(Dark, ColorRGBA(0.0f, 0.0f, 0.0f, 1.0f), 0.3f), Alpha);
	const ColorRGBA ShadeMid = A(Mix(Dark, Light, 0.35f), Alpha);
	// light half: fan from the base, freeform vertex order v0, v1, v3, v2
	Colors(pG, BaseC, MidC, Mid2C, MidC);
	IGraphics::CFreeformItem Item(Base, aL[0], aL[2], aL[1]);
	pG->QuadsDrawFreeform(&Item, 1);
	Colors(pG, BaseC, Mid2C, TipC, TipC);
	Item = IGraphics::CFreeformItem(Base, aL[2], Tip, aL[3]);
	pG->QuadsDrawFreeform(&Item, 1);
	// dark half
	Colors(pG, Shade, BaseC, ShadeMid, BaseC);
	Item = IGraphics::CFreeformItem(Base, aR[0], aR[2], aR[1]);
	pG->QuadsDrawFreeform(&Item, 1);
	Colors(pG, Shade, ShadeMid, MidC, MidC);
	Item = IGraphics::CFreeformItem(Base, aR[2], Tip, aR[3]);
	pG->QuadsDrawFreeform(&Item, 1);
	// midrib
	const ColorRGBA Rib = A(Mix(Light, ColorRGBA(1.0f, 1.0f, 0.85f, 1.0f), 0.35f), Alpha * 0.55f);
	Segment(pG, Base, Base + d * (Len * 0.86f), std::max(0.35f, Width * 0.07f), 0.15f, Rib, Rib, A(Rib, 0.2f), A(Rib, 0.2f));
}

// a flower: petals, inner petals, golden center
inline void Flower(IGraphics *pG, vec2 P, float R, const ColorRGBA &Petal, float Rot, float Alpha = 1.0f, int Petals = 5)
{
	if(R < 0.5f || Alpha <= 0.01f)
		return;
	const ColorRGBA Deep = Mix(Petal, ColorRGBA(0.45f, 0.05f, 0.25f, 1.0f), 0.35f);
	const ColorRGBA Bright = Mix(Petal, ColorRGBA(1.0f, 1.0f, 1.0f, 1.0f), 0.45f);
	Glow(pG, P, R * 2.2f, A(Petal, 0.35f * Alpha), 3);
	for(int i = 0; i < Petals; i++)
	{
		const float Ang = Rot + i * 2.0f * PI / Petals;
		Leaf(pG, P, Ang, R, R * 0.52f, Deep, Bright, Alpha);
	}
	for(int i = 0; i < Petals; i++)
	{
		const float Ang = Rot + (i + 0.5f) * 2.0f * PI / Petals;
		Leaf(pG, P, Ang, R * 0.6f, R * 0.3f, Mix(Deep, Petal, 0.5f), Bright, Alpha);
	}
	Circle(pG, P, R * 0.30f, A(Mix(GOLD, ColorRGBA(0.8f, 0.4f, 0.0f, 1.0f), 0.3f), Alpha), 14);
	Circle(pG, P, R * 0.18f, A(ColorRGBA(1.0f, 0.95f, 0.6f, 1.0f), Alpha), 12);
	for(int i = 0; i < 5; i++)
	{
		const float Ang = Rot * 1.3f + i * 2.0f * PI / 5.0f;
		Circle(pG, P + vec2(std::cos(Ang), std::sin(Ang)) * R * 0.42f, std::max(0.4f, R * 0.06f), A(GOLD, Alpha), 6);
	}
}

// a small bud (closed flower)
inline void Bud(IGraphics *pG, vec2 P, float R, const ColorRGBA &Petal, float Angle, float Alpha = 1.0f)
{
	Leaf(pG, P, Angle, R * 1.6f, R * 0.7f, Mix(Petal, ColorRGBA(0.3f, 0.0f, 0.15f, 1.0f), 0.4f), Petal, Alpha);
	Leaf(pG, P, Angle - 0.5f, R * 0.9f, R * 0.35f, LEAF_DARK, LEAF, Alpha);
	Leaf(pG, P, Angle + 0.5f, R * 0.9f, R * 0.35f, LEAF_DARK, LEAF, Alpha);
}

// a filled triangle
inline void Tri(IGraphics *pG, vec2 P0, vec2 P1, vec2 P2, const ColorRGBA &C)
{
	if(C.a <= 0.002f)
		return;
	pG->SetColor(C);
	const IGraphics::CFreeformItem Item(P0, P1, P2, P2);
	pG->QuadsDrawFreeform(&Item, 1);
}

// a triangle with a color per corner
inline void Tri3(IGraphics *pG, vec2 P0, vec2 P1, vec2 P2, const ColorRGBA &C0, const ColorRGBA &C1, const ColorRGBA &C2)
{
	Colors(pG, C0, C1, C2, C2);
	const IGraphics::CFreeformItem Item(P0, P1, P2, P2);
	pG->QuadsDrawFreeform(&Item, 1);
}

// a filled (rotated) ellipse
inline void Ellipse(IGraphics *pG, vec2 P, float Rx, float Ry, const ColorRGBA &C, float Rot = 0.0f, int Segments = 22)
{
	if(Rx <= 0.05f || Ry <= 0.05f || C.a <= 0.002f)
		return;
	pG->SetColor(C);
	const float cr = std::cos(Rot), sr = std::sin(Rot);
	IGraphics::CFreeformItem aItems[48];
	Segments = std::clamp(Segments, 6, 48);
	vec2 Prev;
	for(int i = 0; i <= Segments; i++)
	{
		const float a = i * 2.0f * PI / Segments;
		const float lx = std::cos(a) * Rx, ly = std::sin(a) * Ry;
		const vec2 Cur = P + vec2(lx * cr - ly * sr, lx * sr + ly * cr);
		if(i > 0)
			aItems[i - 1] = IGraphics::CFreeformItem(P, Prev, Cur, Cur);
		Prev = Cur;
	}
	pG->QuadsDrawFreeform(aItems, Segments);
}

// a 4 pointed twinkle star
inline void Star(IGraphics *pG, vec2 P, float R, const ColorRGBA &C, float Rot = 0.0f)
{
	if(R < 0.3f || C.a <= 0.002f)
		return;
	const ColorRGBA Edge = A(C, 0.0f);
	for(int k = 0; k < 2; k++)
	{
		const float a = Rot + k * PI / 2.0f;
		const vec2 d(std::cos(a), std::sin(a)), n(-d.y, d.x);
		const float Thin = R * 0.22f;
		Tri3(pG, P, P + d * R, P + n * Thin, C, Edge, C);
		Tri3(pG, P, P + d * R, P - n * Thin, C, Edge, C);
		Tri3(pG, P, P - d * R, P + n * Thin, C, Edge, C);
		Tri3(pG, P, P - d * R, P - n * Thin, C, Edge, C);
	}
	Circle(pG, P, R * 0.18f, C, 8);
}

// a butterfly with flapping wings
inline void Butterfly(IGraphics *pG, vec2 P, float S, const ColorRGBA &Wing, float Heading, float Time, float Alpha = 1.0f)
{
	const float Flap = 0.25f + 0.75f * std::fabs(std::cos(Time * 11.0f));
	const vec2 d(std::cos(Heading), std::sin(Heading)), n(-d.y, d.x);
	const ColorRGBA W = A(Wing, Alpha), Wd = A(Mix(Wing, ColorRGBA(0.1f, 0.0f, 0.1f, 1.0f), 0.35f), Alpha);
	for(int Side = -1; Side <= 1; Side += 2)
	{
		Ellipse(pG, P + n * (Side * S * 0.55f * Flap) + d * (S * 0.15f), S * 0.55f * Flap + 0.3f, S * 0.42f, W, Heading + PI / 2.0f + Side * 0.3f, 14);
		Ellipse(pG, P + n * (Side * S * 0.4f * Flap) - d * (S * 0.3f), S * 0.38f * Flap + 0.3f, S * 0.3f, Wd, Heading + PI / 2.0f - Side * 0.4f, 12);
		Circle(pG, P + n * (Side * S * 0.6f * Flap) + d * (S * 0.2f), S * 0.12f, A(ColorRGBA(1.0f, 1.0f, 0.9f, 1.0f), Alpha * 0.8f), 6);
	}
	Segment(pG, P - d * (S * 0.5f), P + d * (S * 0.45f), S * 0.08f + 0.3f, S * 0.08f + 0.3f, A(ColorRGBA(0.1f, 0.06f, 0.05f, 1.0f), Alpha), A(ColorRGBA(0.1f, 0.06f, 0.05f, 1.0f), Alpha), A(ColorRGBA(0.1f, 0.06f, 0.05f, 1.0f), Alpha), A(ColorRGBA(0.1f, 0.06f, 0.05f, 1.0f), Alpha));
}

// wandering butterflies inside a rect
inline void Butterflies(IGraphics *pG, float x, float y, float w, float h, float Time, int Num, float Alpha, int Seed = 0)
{
	for(int i = 0; i < Num; i++)
	{
		const float r1 = Rand(i + Seed * 7, 91), r2 = Rand(i + Seed * 7, 92), r3 = Rand(i + Seed * 7, 93);
		const float t = Time * (0.12f + r3 * 0.08f) + r1 * 20.0f;
		const auto Pos = [&](float tt) { return vec2(x + w * (0.5f + 0.45f * std::sin(tt * 1.1f + r2 * 6.0f) * std::cos(tt * 0.37f)), y + h * (0.5f + 0.42f * std::sin(tt * 1.7f + r1 * 6.0f))); };
		const vec2 P = Pos(t), Q = Pos(t + 0.02f);
		const float Heading = std::atan2(Q.y - P.y, Q.x - P.x);
		const ColorRGBA aWings[] = {ColorRGBA(0.35f, 0.75f, 1.0f, 1.0f), ColorRGBA(1.0f, 0.62f, 0.2f, 1.0f), ColorRGBA(1.0f, 0.45f, 0.75f, 1.0f), ColorRGBA(1.0f, 0.95f, 0.45f, 1.0f)};
		Butterfly(pG, P, 5.0f + r3 * 3.0f, aWings[i % 4], Heading, Time + i, Alpha);
	}
}

// ------------------------------------------------------------------ halloween & autumn procedural elements








// ------------------------------------------------------------------ vines
struct SVineStyle
{
	float m_Thick = 2.6f; // stem width at the start
	float m_LeafEvery = 13.0f; // arc length between two leaves
	float m_LeafSize = 9.0f;
	float m_FlowerChance = 0.14f;
	float m_FlowerSize = 5.5f;
	float m_Sway = 3.0f; // swing at the end in px
	float m_Alpha = 1.0f;
	float m_Grow = 1.0f; // 0..1: how much of the vine has grown (progress bars)
	bool m_Curls = true;
};

inline vec2 Bezier(vec2 P0, vec2 P1, vec2 P2, vec2 P3, float t)
{
	const float u = 1.0f - t;
	return P0 * (u * u * u) + P1 * (3.0f * u * u * t) + P2 * (3.0f * u * t * t) + P3 * (t * t * t);
}

// a liana along a cubic bezier with leaves, curls and flowers. Sway grows towards the end.
inline vec2 Vine(IGraphics *pG, vec2 P0, vec2 P1, vec2 P2, vec2 P3, float Time, int Seed, const SVineStyle &S)
{
	const float Approx = distance(P0, P1) + distance(P1, P2) + distance(P2, P3);
	const int N = std::clamp((int)(Approx / 5.0f), 6, 160);
	const float Grow = std::clamp(S.m_Grow, 0.0f, 1.0f);
	if(Grow <= 0.001f || S.m_Alpha <= 0.01f)
		return P0;
	const float SwayPhase = Time * (0.7f + Rand(Seed, 3) * 0.5f) + Seed * 1.7f;
	auto Point = [&](float t) {
		const vec2 p = Bezier(P0, P1, P2, P3, t);
		const vec2 q = Bezier(P0, P1, P2, P3, std::min(1.0f, t + 0.01f)) - Bezier(P0, P1, P2, P3, std::max(0.0f, t - 0.01f));
		const float l = length(q);
		const vec2 n = l > 0.0001f ? vec2(-q.y, q.x) / l : vec2(0.0f, 0.0f);
		return p + n * (std::sin(SwayPhase + t * 3.0f) * S.m_Sway * t * t);
	};
	const ColorRGBA Light = A(STEM, S.m_Alpha), Dark = A(STEM_DARK, S.m_Alpha);
	const ColorRGBA Light2 = A(Mix(STEM, MOSS, 0.5f), S.m_Alpha);

	// stem
	vec2 Prev = Point(0.0f);
	float PrevW = S.m_Thick;
	const int Steps = std::max(1, (int)(N * Grow));
	for(int i = 1; i <= Steps; i++)
	{
		const float t = std::min(Grow, i / (float)N);
		const vec2 Cur = Point(t);
		const float W = S.m_Thick * (1.0f - 0.55f * t);
		Segment(pG, Prev, Cur, PrevW, W, Light2, Dark, Light2, Dark);
		Prev = Cur;
		PrevW = W;
	}
	const vec2 TipPos = Prev;

	// leaves, curls, flowers
	const int NumLeaves = std::max(1, (int)(Approx / S.m_LeafEvery));
	struct SFlowerSpot
	{
		vec2 m_Pos;
		int m_Seed;
	};
	SFlowerSpot aFlowers[24];
	int NumFlowers = 0;
	for(int i = 0; i < NumLeaves; i++)
	{
		const float t = (i + 0.5f) / NumLeaves;
		if(t > Grow)
			break;
		const float Fresh = std::clamp((Grow - t) * 12.0f, 0.0f, 1.0f); // new leaves grow in
		const vec2 p = Point(t);
		const vec2 q = Point(std::min(1.0f, t + 0.02f)) - Point(std::max(0.0f, t - 0.02f));
		const float Tang = std::atan2(q.y, q.x);
		const float Side = (i & 1) ? 1.0f : -1.0f;
		const float Flutter = std::sin(Time * 2.1f + i * 1.3f + Seed) * 0.12f;
		const float Size = S.m_LeafSize * (0.7f + Rand(Seed * 31 + i, 1) * 0.6f) * (1.0f - 0.3f * t) * Fresh;
		const float Ang = Tang + Side * (0.85f + Rand(Seed * 7 + i, 2) * 0.5f) + Flutter;
		const ColorRGBA Dk = A(Mix(LEAF_DARK, LEAF, Rand(i, Seed) * 0.4f), S.m_Alpha);
		const ColorRGBA Lt = A(Mix(LEAF, LEAF_LIGHT, 0.3f + Rand(i, Seed + 5) * 0.6f), S.m_Alpha);
		// little leaf stalk
		const vec2 Dir(std::cos(Ang), std::sin(Ang));
		Segment(pG, p, p + Dir * (Size * 0.18f), 0.5f, 0.4f, Light, Dark, Light, Dark);
		Leaf(pG, p + Dir * (Size * 0.15f), Ang, Size, Size * 0.42f, Dk, Lt);
		if(S.m_Curls && Rand(Seed * 13 + i, 4) < 0.18f && Fresh > 0.9f)
		{
			// tendril curl
			vec2 c = p;
			float a = Tang - Side * 1.2f;
			float r = S.m_LeafSize * 0.35f;
			float w = 0.55f;
			for(int k = 0; k < 14; k++)
			{
				const vec2 Next = c + vec2(std::cos(a), std::sin(a)) * r * 0.42f;
				Segment(pG, c, Next, w, w * 0.92f, Light2, Dark, Light2, Dark);
				c = Next;
				a += Side * 0.48f;
				r *= 0.9f;
				w *= 0.92f;
			}
		}
		if(NumFlowers < (int)std::size(aFlowers) && Rand(Seed * 17 + i, 6) < S.m_FlowerChance && Fresh > 0.5f)
			aFlowers[NumFlowers++] = {p, Seed * 5 + i};
	}
	for(int k = 0; k < NumFlowers; k++)
	{
		const int fs = aFlowers[k].m_Seed;
		const float R = S.m_FlowerSize * (0.75f + Rand(fs, 8) * 0.5f) * (0.88f + 0.12f * std::sin(Time * 0.9f + fs * 1.3f));
		if(Rand(fs, 9) < 0.3f)
			Bud(pG, aFlowers[k].m_Pos, R * 0.6f, A(PetalColor(fs), S.m_Alpha), -PI / 2.0f + std::sin(Time + fs) * 0.3f);
		else
			Flower(pG, aFlowers[k].m_Pos, R, PetalColor(fs), Time * 0.15f + fs, S.m_Alpha, Rand(fs, 10) < 0.5f ? 5 : 6);
	}
	return TipPos;
}

inline vec2 HangingVine(IGraphics *pG, vec2 Top, float Len, float Time, int Seed, const SVineStyle &S)
{
	const float Drift = (Rand(Seed, 11) - 0.5f) * Len * 0.25f;
	return Vine(pG, Top, Top + vec2(Drift * 0.2f, Len * 0.33f), Top + vec2(-Drift * 0.4f, Len * 0.66f), Top + vec2(Drift, Len), Time, Seed, S);
}

inline vec2 DrapedVine(IGraphics *pG, vec2 From, vec2 To, float Sag, float Time, int Seed, const SVineStyle &S)
{
	return Vine(pG, From, From + (To - From) * 0.3f + vec2(0.0f, Sag), From + (To - From) * 0.7f + vec2(0.0f, Sag), To, Time, Seed, S);
}

// a fern / palm frond: curved stem with leaflets on both sides
inline void Frond(IGraphics *pG, vec2 Base, float Angle, float Len, float Bend, float Time, int Seed, const ColorRGBA &Dark, const ColorRGBA &Light, float Alpha = 1.0f)
{
	const float Sway = std::sin(Time * (0.5f + Rand(Seed, 1) * 0.4f) + Seed) * 0.06f;
	const int N = 14;
	vec2 Prev = Base;
	float a = Angle + Sway;
	const float Step = Len / N;
	for(int i = 0; i < N; i++)
	{
		const float t = (i + 1) / (float)N;
		const vec2 Cur = Prev + vec2(std::cos(a), std::sin(a)) * Step;
		Segment(pG, Prev, Cur, 2.2f * (1.0f - t * 0.7f) * Len / 120.0f + 0.5f, 2.2f * (1.0f - t * 0.7f) * Len / 120.0f + 0.4f, A(Dark, Alpha), A(Dark, Alpha), A(Dark, Alpha), A(Dark, Alpha));
		const float LeafLen = Len * 0.32f * std::sin(PI * (0.15f + t * 0.85f)) + 2.0f;
		const float Flut = std::sin(Time * 1.7f + i + Seed) * 0.06f;
		Leaf(pG, Cur, a - 1.05f + Flut, LeafLen, LeafLen * 0.2f, Dark, Light, Alpha);
		Leaf(pG, Cur, a + 1.05f - Flut, LeafLen, LeafLen * 0.2f, Dark, Light, Alpha);
		Prev = Cur;
		a += Bend / N;
	}
	Leaf(pG, Prev, a, Len * 0.12f, Len * 0.03f, Dark, Light, Alpha);
}

// a huge monstera-like leaf (foreground silhouettes)
inline void BigLeaf(IGraphics *pG, vec2 Base, float Angle, float Len, const ColorRGBA &Dark, const ColorRGBA &Light, float Alpha = 1.0f)
{
	Leaf(pG, Base, Angle, Len, Len * 0.36f, Dark, Light, Alpha);
	const vec2 d(std::cos(Angle), std::sin(Angle));
	for(int i = 1; i < 6; i++)
	{
		const float t = i / 6.0f;
		const vec2 p = Base + d * (Len * t * 0.85f);
		const ColorRGBA Vein = A(Mix(Light, ColorRGBA(1.0f, 1.0f, 1.0f, 1.0f), 0.2f), Alpha * 0.28f);
		const float VeinLen = Len * 0.3f * std::sin(PI * t);
		Segment(pG, p, p + vec2(std::cos(Angle + 0.9f), std::sin(Angle + 0.9f)) * VeinLen, 0.6f, 0.1f, Vein, Vein, A(Vein, 0.0f), A(Vein, 0.0f));
		Segment(pG, p, p + vec2(std::cos(Angle - 0.9f), std::sin(Angle - 0.9f)) * VeinLen, 0.6f, 0.1f, Vein, Vein, A(Vein, 0.0f), A(Vein, 0.0f));
	}
}

// ------------------------------------------------------------------ ambience
inline void Fireflies(IGraphics *pG, float x, float y, float w, float h, float Time, int Num, float Alpha, int Seed = 0)
{
	for(int i = 0; i < Num; i++)
	{
		const float r1 = Rand(i + Seed * 101, 21), r2 = Rand(i + Seed * 101, 22), r3 = Rand(i + Seed * 101, 23);
		const float px = x + std::fmod(r1 * w + std::sin(Time * (0.21f + r2 * 0.3f) + i) * 40.0f + Time * (r3 - 0.5f) * 8.0f + w * 4.0f, w);
		const float py = y + std::fmod(r2 * h + std::cos(Time * (0.17f + r3 * 0.25f) + i * 2.0f) * 30.0f - Time * (3.0f + r3 * 6.0f) + h * 8.0f, h);
		const float Blink = std::max(0.0f, std::sin(Time * (1.2f + r3 * 1.8f) + i * 2.3f));
		const float a = Alpha * (0.25f + 0.75f * Blink * Blink);
		const float R = 1.2f + r3 * 1.6f;
		Glow(pG, vec2(px, py), R * 7.0f, A(FIREFLY, a), 4);
		Circle(pG, vec2(px, py), R, A(ColorRGBA(1.0f, 1.0f, 0.85f, 1.0f), a), 10);
	}
}

// slowly falling, tumbling leaves and petals
inline void FallingLeaves(IGraphics *pG, float x, float y, float w, float h, float Time, int Num, float Alpha, int Seed = 0, int DecorStyle = 0)
{
	for(int i = 0; i < Num; i++)
	{
		const float r1 = Rand(i + Seed * 57, 31), r2 = Rand(i + Seed * 57, 32), r3 = Rand(i + Seed * 57, 33);
		const float Speed = 9.0f + r2 * 14.0f;
		const float py = y - 20.0f + std::fmod(Time * Speed + r1 * (h + 40.0f), h + 40.0f);
		const float px = x + r3 * w + std::sin(Time * (0.6f + r1) + i) * 26.0f;
		const float Ang = Time * (0.8f + r2 * 1.2f) * (i & 1 ? 1.0f : -1.0f) + i;
		const float Size = 5.0f + r1 * 6.0f;
		  // Jungle
		{
			if(i % 4 == 0)
				Leaf(pG, vec2(px, py), Ang, Size * 0.8f, Size * 0.4f, PetalColor(i), Mix(PetalColor(i), ColorRGBA(1, 1, 1, 1), 0.4f), Alpha * 0.85f);
			else
				Leaf(pG, vec2(px, py), Ang, Size, Size * 0.38f, LEAF_DARK, Mix(LEAF, LEAF_LIGHT, r2), Alpha * 0.8f);
		}
	}
}

inline void LightRays(IGraphics *pG, float x, float y, float w, float h, float Time, float Alpha)
{
	for(int i = 0; i < 6; i++)
	{
		const float Base = x + w * (0.12f + i * 0.16f) + std::sin(Time * 0.11f + i) * 30.0f;
		const float Width = w * (0.035f + Rand(i, 41) * 0.05f);
		const float Slant = h * 0.35f;
		const float a = Alpha * (0.05f + 0.035f * std::sin(Time * 0.4f + i * 1.9f));
		const ColorRGBA Top = ColorRGBA(0.85f, 1.0f, 0.6f, a), Bottom = ColorRGBA(0.85f, 1.0f, 0.6f, 0.0f);
		Colors(pG, Top, Top, Bottom, Bottom);
		const IGraphics::CFreeformItem Item(Base, y, Base + Width, y, Base + Slant, y + h, Base + Width * 2.5f + Slant, y + h);
		pG->QuadsDrawFreeform(&Item, 1);
	}
}

// vertical gradient rect
inline void Gradient(IGraphics *pG, float x, float y, float w, float h, const ColorRGBA &Top, const ColorRGBA &Bottom)
{
	pG->SetColor4(Top, Top, Bottom, Bottom);
	const IGraphics::CQuadItem Item(x, y, w, h);
	pG->QuadsDrawTL(&Item, 1);
}

// soft drifting mist band
inline void Mist(IGraphics *pG, float x, float y, float w, float BandY, float BandH, float Time, float Alpha, const ColorRGBA &C)
{
	const ColorRGBA In = A(C, Alpha), Out = A(C, 0.0f);
	Gradient(pG, x, BandY - BandH * 0.5f, w, BandH * 0.5f, Out, In);
	Gradient(pG, x, BandY, w, BandH * 0.5f, In, Out);
	for(int i = 0; i < 9; i++)
	{
		const float px = x + std::fmod(Rand(i, 95) * w + Time * (6.0f + Rand(i, 96) * 8.0f), w + 200.0f) - 100.0f;
		for(int k = 0; k < 4; k++)
		{
			const float Sc = 1.0f - k * 0.22f;
			Ellipse(pG, vec2(px, BandY + (Rand(i, 97) - 0.5f) * BandH * 0.5f), BandH * (0.9f + Rand(i, 98)) * Sc, BandH * 0.35f * Sc, A(C, Alpha * 0.16f), 0.0f, 20);
		}
	}
}

// ------------------------------------------------------------------ compositions
// vines draped over a rectangle: swags on the top edge, strands hanging at the sides,
// leaf clusters with flowers in the corners and a liana climbing the sides.
// Strands stay near the borders so the content stays readable.
inline void VineFrame(IGraphics *pG, float x, float y, float w, float h, float Time, int Seed, float Scale, float Alpha, bool Sides = true, int DecorStyle = 0)
{
	Begin(pG);





	if(DecorStyle == 1) // Liquid Glass: sleek frosted glass bezel corners with specular lens accents, NO vines!
	{
		auto GlassCorner = [&](vec2 P, float BaseAng) {
			Glow(pG, P, 18.0f * Scale, ColorRGBA(0.7f, 0.85f, 1.0f, 0.22f * Alpha), 3);
			Circle(pG, P + vec2(std::cos(BaseAng), std::sin(BaseAng)) * 4.0f * Scale, 3.5f * Scale, ColorRGBA(1.0f, 1.0f, 1.0f, 0.70f * Alpha), 12);
			Circle(pG, P, 1.8f * Scale, ColorRGBA(1.0f, 1.0f, 1.0f, 0.90f * Alpha), 10);
		};

		GlassCorner(vec2(x + 4.0f * Scale, y + 4.0f * Scale), PI * 0.25f);
		GlassCorner(vec2(x + w - 4.0f * Scale, y + 4.0f * Scale), PI * 0.75f);
		if(Sides)
		{
			GlassCorner(vec2(x + 4.0f * Scale, y + h - 4.0f * Scale), -PI * 0.25f);
			GlassCorner(vec2(x + w - 4.0f * Scale, y + h - 4.0f * Scale), -PI * 0.75f);
		}

		for(int i = 0; i < 7; i++)
		{
			const float Tw = std::max(0.0f, std::sin(Time * (1.6f + Rand(Seed + i, 41) * 0.5f) + i * 1.8f));
			const float px = x + w * (0.1f + 0.8f * (i + 0.5f) / 7.0f);
			const float py = y + 2.0f * Scale + std::sin(Time * 2.0f + i) * 2.0f * Scale;
			Circle(pG, vec2(px, py), (2.0f + Rand(Seed + i, 42) * 1.5f) * Scale, ColorRGBA(1.0f, 1.0f, 1.0f, 0.55f * Alpha * Tw), 10);
			Circle(pG, vec2(px, py), 1.0f * Scale, ColorRGBA(1.0f, 1.0f, 1.0f, 0.95f * Alpha * Tw), 8);
		}

		End(pG);
		return;
	}

	// DecorStyle == 0: Jungle theme with full lianas, swags and hanging strands
	SVineStyle S;
	S.m_Thick = 2.4f * Scale;
	S.m_LeafSize = 9.5f * Scale;
	S.m_LeafEvery = 11.0f * Scale;
	S.m_FlowerSize = 5.5f * Scale;
	S.m_FlowerChance = 0.12f;
	S.m_Sway = 1.2f * Scale;
	S.m_Alpha = Alpha;

	// swags along the top edge
	const int Swags = std::clamp((int)(w / (170.0f * Scale)), 2, 6);
	for(int i = 0; i < Swags; i++)
	{
		const float x0 = x - 6.0f * Scale + (w + 12.0f * Scale) * i / Swags;
		const float x1 = x - 6.0f * Scale + (w + 12.0f * Scale) * (i + 1) / Swags;
		const float Sag = (6.0f + Rand(Seed + i, 51) * 7.0f) * Scale + std::sin(Time * 0.6f + i) * 1.2f * Scale;
		DrapedVine(pG, vec2(x0, y - 1.0f), vec2(x1, y - 1.0f), Sag, Time, Seed * 10 + i, S);
	}

	// hanging strands near the left and right borders
	SVineStyle H = S;
	H.m_Sway = 4.0f * Scale;
	H.m_FlowerChance = 0.16f;
	const float aRel[] = {0.006f, 0.024f, 0.976f, 0.994f};
	for(int i = 0; i < 4; i++)
	{
		const float Len = h * (0.18f + Rand(Seed * 3 + i, 52) * 0.24f);
		HangingVine(pG, vec2(x + w * aRel[i], y), Len, Time, Seed * 20 + i, H);
	}
	// a few short strands in the middle
	SVineStyle Short = H;
	Short.m_LeafSize = 7.0f * Scale;
	Short.m_Curls = false;
	const int NumShort = std::clamp((int)(w / (120.0f * Scale)), 1, 6);
	for(int i = 0; i < NumShort; i++)
	{
		const float px = x + w * (0.15f + 0.7f * (i + 0.5f) / NumShort) + (Rand(Seed + i, 53) - 0.5f) * 30.0f * Scale;
		HangingVine(pG, vec2(px, y), (5.0f + Rand(Seed * 5 + i, 54) * 8.0f) * Scale, Time, Seed * 30 + i, Short);
	}

	// liana climbing the sides from the bottom corners
	if(Sides)
	{
		SVineStyle C = S;
		C.m_Sway = 0.8f * Scale;
		const float Up = h * 0.62f;
		Vine(pG, vec2(x - 2.0f * Scale, y + h + 4.0f * Scale), vec2(x + 6.0f * Scale, y + h - Up * 0.33f), vec2(x - 8.0f * Scale, y + h - Up * 0.66f), vec2(x + 2.0f * Scale, y + h - Up), Time, Seed * 40 + 1, C);
		Vine(pG, vec2(x + w + 2.0f * Scale, y + h + 4.0f * Scale), vec2(x + w - 6.0f * Scale, y + h - Up * 0.33f), vec2(x + w + 8.0f * Scale, y + h - Up * 0.66f), vec2(x + w - 2.0f * Scale, y + h - Up * 0.8f), Time, Seed * 40 + 2, C);
	}

	// corner clusters
	auto Cluster = [&](vec2 P, float BaseAng, int CSeed) {
		for(int k = 0; k < 6; k++)
		{
			const float Ang = BaseAng + (k - 2.5f) * 0.38f + std::sin(Time * 1.3f + k + CSeed) * 0.05f;
			const float L = (13.0f + Rand(CSeed + k, 55) * 9.0f) * Scale;
			Leaf(pG, P, Ang, L, L * 0.4f, A(LEAF_DARK, Alpha), A(Mix(LEAF, LEAF_LIGHT, Rand(CSeed + k, 56)), Alpha));
		}
		Flower(pG, P + vec2(std::cos(BaseAng), std::sin(BaseAng)) * 3.0f * Scale, 7.5f * Scale, PetalColor(CSeed), Time * 0.2f + CSeed, Alpha, 5);
		Flower(pG, P + vec2(std::cos(BaseAng + 0.9f), std::sin(BaseAng + 0.9f)) * 13.0f * Scale, 4.5f * Scale, PetalColor(CSeed + 2), -Time * 0.25f + CSeed, Alpha, 6);
	};
	// twinkling stars/dew
	for(int i = 0; i < 6; i++)
	{
		const float Tw = std::max(0.0f, std::sin(Time * (1.3f + Rand(Seed + i, 57)) + i * 2.1f));
		const float gx = i < 3 ? x + (4.0f + Rand(Seed + i, 58) * 26.0f) * Scale : x + w - (4.0f + Rand(Seed + i, 58) * 26.0f) * Scale;
		Star(pG, vec2(gx, y + (2.0f + Rand(Seed + i, 59) * 16.0f) * Scale), 4.0f * Scale * Tw * Tw, A(ColorRGBA(1.0f, 1.0f, 0.9f, 1.0f), 0.85f * Alpha * Tw), Time * 0.5f);
	}
	// top edge creature / emblem
	{
		const float bt = Time * 0.21f + Seed;
		const vec2 BP(x + w * (0.5f + 0.42f * std::sin(bt)), y - 6.0f * Scale + std::sin(bt * 3.1f) * 9.0f * Scale);
		Butterfly(pG, BP, 5.5f * Scale, ColorRGBA(0.35f, 0.78f, 1.0f, 1.0f), std::cos(bt) > 0.0f ? 0.0f : PI, Time, Alpha);
	}
	Cluster(vec2(x + 2.0f * Scale, y + 2.0f * Scale), PI * 0.25f, Seed + 1);
	Cluster(vec2(x + w - 2.0f * Scale, y + 2.0f * Scale), PI * 0.62f, Seed + 2);
	if(Sides)
	{
		Cluster(vec2(x + 2.0f * Scale, y + h - 2.0f * Scale), -PI * 0.25f, Seed + 3);
		Cluster(vec2(x + w - 2.0f * Scale, y + h - 2.0f * Scale), -PI * 0.75f, Seed + 4);
	}
	End(pG);
}

// ---- scene layers (each one does its own Begin / End)
inline void SceneSky(IGraphics *pG, float x, float y, float w, float h, float Time, float Alpha = 1.0f)
{
	Begin(pG);
	Gradient(pG, x, y, w, h * 0.6f, A(BG_TOP, Alpha), A(Mix(BG_TOP, BG_BOTTOM, 0.6f), Alpha));
	Gradient(pG, x, y + h * 0.6f, w, h * 0.4f + 1.0f, A(Mix(BG_TOP, BG_BOTTOM, 0.6f), Alpha), A(BG_BOTTOM, Alpha));
	// sun through the canopy
	const vec2 Sun(x + w * 0.62f, y + h * 0.16f);
	Glow(pG, Sun, h * 0.75f, A(ColorRGBA(0.55f, 0.85f, 0.35f, 1.0f), 0.35f * Alpha), 7);
	Glow(pG, Sun, h * 0.25f, A(ColorRGBA(1.0f, 0.95f, 0.65f, 1.0f), 0.5f * (0.9f + 0.1f * std::sin(Time * 0.5f)) * Alpha), 6);
	LightRays(pG, x, y, w, h, Time, Alpha);
	// far canopy blobs (top) and bushes (bottom)
	for(int i = 0; i < 18; i++)
	{
		const float px = x + w * (i / 17.0f) + std::sin(Time * 0.2f + i) * 3.0f;
		Circle(pG, vec2(px, y - h * 0.02f), h * (0.08f + Rand(i, 61) * 0.07f), A(ColorRGBA(0.02f, 0.10f, 0.05f, 1.0f), Alpha), 28);
	}
	for(int i = 0; i < 16; i++)
	{
		const float px = x + w * (i / 15.0f);
		const float R = h * (0.10f + Rand(i, 62) * 0.08f);
		Circle(pG, vec2(px, y + h + R * 0.25f - h * 0.08f), R, A(ColorRGBA(0.035f, 0.13f, 0.06f, 1.0f), Alpha), 28);
	}
	End(pG);

	// distant tree trunks and mist between the layers (depth)
	Begin(pG);
	for(int i = 0; i < 7; i++)
	{
		const float tx = x + w * (0.04f + i * 0.155f) + (Rand(i, 71) - 0.5f) * 50.0f;
		const float Lean = (Rand(i, 72) - 0.5f) * 40.0f;
		const float Wd = 7.0f + Rand(i, 73) * 9.0f;
		const ColorRGBA Tc = A(Mix(ColorRGBA(0.03f, 0.10f, 0.06f, 1.0f), BG_TOP, 0.35f + Rand(i, 74) * 0.3f), Alpha);
		Segment(pG, vec2(tx + Lean, y), vec2(tx, y + h), Wd * 0.8f, Wd, Tc, Tc, Tc, Tc);
		// a liana wrapped around the trunk
		for(int k = 0; k < 6; k++)
		{
			const float t0 = (k + 0.2f) / 6.0f, t1 = (k + 0.7f) / 6.0f;
			const vec2 a0(tx + Lean * (1.0f - t0) - Wd, y + h * t0), a1(tx + Lean * (1.0f - t1) + Wd, y + h * t1);
			Segment(pG, a0, a1, 1.2f, 1.2f, A(ColorRGBA(0.06f, 0.18f, 0.08f, 1.0f), Alpha), A(ColorRGBA(0.06f, 0.18f, 0.08f, 1.0f), Alpha), A(ColorRGBA(0.06f, 0.18f, 0.08f, 1.0f), Alpha), A(ColorRGBA(0.06f, 0.18f, 0.08f, 1.0f), Alpha));
		}
	}
	Mist(pG, x, y, w, y + h * 0.55f, h * 0.22f, Time, 0.10f * Alpha, ColorRGBA(0.62f, 0.85f, 0.62f, 1.0f));
	Mist(pG, x, y, w, y + h * 0.82f, h * 0.16f, Time * 1.4f + 30.0f, 0.12f * Alpha, ColorRGBA(0.55f, 0.80f, 0.55f, 1.0f));
	End(pG);

	// back fronds (dark, from the bottom)
	Begin(pG);
	for(int i = 0; i < 9; i++)
	{
		const float bx = x + w * (i / 8.0f) + (Rand(i, 63) - 0.5f) * 40.0f;
		const float Ang = -PI / 2.0f + (Rand(i, 64) - 0.5f) * 1.6f;
		Frond(pG, vec2(bx, y + h + 10.0f), Ang, h * (0.28f + Rand(i, 65) * 0.18f), (Rand(i, 66) - 0.5f) * 1.6f, Time, i, ColorRGBA(0.03f, 0.14f, 0.06f, 1.0f), ColorRGBA(0.07f, 0.30f, 0.11f, 1.0f), Alpha);
	}
	End(pG);
}

// hanging lianas over the whole width. Density 1 = full scene, less = only a canopy over a map background
inline void SceneLianas(IGraphics *pG, float x, float y, float w, float h, float Time, float Alpha = 1.0f, float Density = 1.0f)
{
	Begin(pG);
	SVineStyle S;
	S.m_Thick = 3.2f;
	S.m_LeafSize = 12.0f;
	S.m_LeafEvery = 13.0f;
	S.m_FlowerSize = 7.0f;
	S.m_FlowerChance = 0.13f;
	S.m_Sway = 9.0f;
	S.m_Alpha = Alpha;
	const int NumStrands = std::clamp((int)(w / 70.0f * Density), 4, 22);
	for(int i = 0; i < NumStrands; i++)
	{
		const float px = x + w * ((i + 0.5f) / NumStrands) + (Rand(i, 67) - 0.5f) * 40.0f;
		const float Mid = std::fabs((px - x) / w - 0.5f) * 2.0f; // 0 middle .. 1 sides
		const float Len = h * (0.10f + Mid * 0.45f + Rand(i, 68) * 0.18f) * (0.45f + 0.55f * Density);
		HangingVine(pG, vec2(px, y - 4.0f), Len, Time, 100 + i, S);
	}
	for(int i = 0; i < 4; i++)
		DrapedVine(pG, vec2(x + w * i / 4.0f - 20.0f, y - 2.0f), vec2(x + w * (i + 1) / 4.0f + 20.0f, y - 2.0f), h * (0.05f + Rand(i, 69) * 0.05f) * (0.5f + 0.5f * Density), Time, 200 + i, S);
	End(pG);
}

inline void SceneAmbient(IGraphics *pG, float x, float y, float w, float h, float Time, float Alpha = 1.0f, int NumFireflies = 38, int NumLeaves = 16, int DecorStyle = 0)
{
	Begin(pG);
	if(DecorStyle == 1) // Liquid Glass: luminous floating glass bokeh particles & light prisms
	{
		for(int i = 0; i < NumFireflies; i++)
		{
			const float Seed1 = std::fmod(std::sin(i * 14.123f) * 43758.5453f, 1.0f);
			const float Seed2 = std::fmod(std::sin(i * 91.827f) * 12543.123f, 1.0f);
			const float r1 = std::fabs(Seed1), r2 = std::fabs(Seed2);
			const float px = x + r1 * w + std::sin(Time * 0.5f + i) * 14.0f;
			const float py = y + h - std::fmod(Time * (8.0f + r2 * 12.0f) + r2 * h, h + 20.0f);
			const float R = (2.0f + r2 * 3.5f);
			const float Tw = 0.5f + 0.5f * std::sin(Time * 2.2f + i * 1.4f);
			Circle(pG, vec2(px, py), R, ColorRGBA(0.7f, 0.85f, 1.0f, 0.18f * Alpha * Tw), 12);
			Circle(pG, vec2(px - R * 0.3f, py - R * 0.3f), R * 0.35f, ColorRGBA(1.0f, 1.0f, 1.0f, 0.65f * Alpha * Tw), 8);
		}
		End(pG);
		return;
	}
	FallingLeaves(pG, x, y, w, h, Time, NumLeaves, Alpha, 0, DecorStyle);
	Fireflies(pG, x, y + h * 0.15f, w, h * 0.85f, Time, NumFireflies, Alpha);

		Butterflies(pG, x, y + h * 0.1f, w, h * 0.75f, Time, std::max(1, NumFireflies / 10), Alpha);
	End(pG);
}

// big leaves and flowers in the bottom corners. Size 1 = full scene
inline void SceneForeground(IGraphics *pG, float x, float y, float w, float h, float Time, float Alpha = 1.0f, float Size = 1.0f)
{
	Begin(pG);
	const ColorRGBA Dk(0.02f, 0.09f, 0.04f, 1.0f), Lt(0.06f, 0.24f, 0.09f, 1.0f);
	for(int k = 0; k < 5; k++)
	{
		const float Sw = std::sin(Time * 0.7f + k) * 0.04f;
		BigLeaf(pG, vec2(x - 10.0f, y + h + 10.0f), -PI * 0.12f - k * 0.2f + Sw, h * (0.28f - k * 0.025f) * Size, Dk, Lt, Alpha);
		BigLeaf(pG, vec2(x + w + 10.0f, y + h + 10.0f), -PI * 0.88f + k * 0.2f - Sw, h * (0.28f - k * 0.025f) * Size, Dk, Lt, Alpha);
	}
	Flower(pG, vec2(x + w * 0.07f * Size + 8.0f, y + h - h * 0.14f * Size), h * 0.03f * Size, PetalColor(1), Time * 0.1f, Alpha, 5);
	Flower(pG, vec2(x + w - w * 0.07f * Size - 8.0f, y + h - h * 0.16f * Size), h * 0.026f * Size, PetalColor(0), -Time * 0.1f, Alpha, 6);
	Flower(pG, vec2(x + w * 0.12f * Size + 8.0f, y + h - h * 0.07f * Size), h * 0.02f * Size, PetalColor(2), Time * 0.12f, Alpha, 5);
	End(pG);
}

// the whole jungle: sky, sun, rays, foliage layers, hanging lianas, fireflies, foreground leaves
inline void Scene(IGraphics *pG, float x, float y, float w, float h, float Time, float Alpha = 1.0f, bool Ambient = true)
{
	SceneSky(pG, x, y, w, h, Time, Alpha);
	SceneLianas(pG, x, y, w, h, Time, Alpha, 1.0f);
	if(Ambient)
		SceneAmbient(pG, x, y, w, h, Time, Alpha);
	SceneForeground(pG, x, y, w, h, Time, Alpha, 1.0f);
}

// a canopy over something else (map background, game): lianas from the top, corner leaves, fireflies
inline void Canopy(IGraphics *pG, float x, float y, float w, float h, float Time, float Alpha = 1.0f)
{
	SceneLianas(pG, x, y, w, h, Time, Alpha, 0.45f);
	SceneAmbient(pG, x, y, w, h, Time, Alpha * 0.8f, 18, 8);
	SceneForeground(pG, x, y, w, h, Time, Alpha, 0.6f);
}

// a horizontal growing vine as progress bar. Returns nothing, draws the track too.
inline void ProgressVine(IGraphics *pG, float x, float y, float w, float h, float Progress, float Time)
{
	Begin(pG);
	// bark track
	const ColorRGBA TrackTop(0.06f, 0.10f, 0.05f, 0.85f), TrackBottom(0.02f, 0.05f, 0.025f, 0.85f);
	pG->SetColor4(TrackTop, TrackTop, TrackBottom, TrackBottom);
	{
		const IGraphics::CQuadItem Item(x, y + h * 0.5f - 3.0f, w, 6.0f);
		pG->QuadsDrawTL(&Item, 1);
	}
	Circle(pG, vec2(x, y + h * 0.5f), 3.0f, TrackTop, 12);
	Circle(pG, vec2(x + w, y + h * 0.5f), 3.0f, TrackTop, 12);
	// glow under the grown part
	const float P = std::clamp(Progress, 0.0f, 1.0f);
	const ColorRGBA G0 = A(LIME, 0.22f), G1 = A(LIME, 0.0f);
	pG->SetColor4(G1, G1, G0, G0);
	{
		const IGraphics::CQuadItem Item(x, y + h * 0.5f - 9.0f, w * P, 6.0f);
		pG->QuadsDrawTL(&Item, 1);
	}
	pG->SetColor4(G0, G0, G1, G1);
	{
		const IGraphics::CQuadItem Item(x, y + h * 0.5f + 3.0f, w * P, 6.0f);
		pG->QuadsDrawTL(&Item, 1);
	}
	SVineStyle S;
	S.m_Thick = 3.0f;
	S.m_LeafSize = h * 0.75f;
	S.m_LeafEvery = h * 0.65f;
	S.m_FlowerChance = 0.18f;
	S.m_FlowerSize = h * 0.32f;
	S.m_Sway = 1.0f;
	S.m_Grow = P;
	S.m_Curls = true;
	const float cy = y + h * 0.5f;
	const vec2 Tip = Vine(pG, vec2(x, cy), vec2(x + w * 0.33f, cy - h * 0.25f), vec2(x + w * 0.66f, cy + h * 0.25f), vec2(x + w, cy), Time, 7, S);
	// blooming flower at the tip
	if(P > 0.001f)
	{
		Glow(pG, Tip, h * 1.6f, A(PetalColor(0), 0.6f), 5);
		Flower(pG, Tip, h * (0.42f + 0.04f * std::sin(Time * 4.0f)), PetalColor((int)(Time * 0.5f) % 6 == 1 ? 3 : 0), Time * 1.4f, 1.0f, 6);
	}
	End(pG);
}

// spinner: a ring of flowers chasing each other (unknown progress)
inline void Spinner(IGraphics *pG, vec2 C, float R, float Time)
{
	Begin(pG);
	for(int i = 0; i < 8; i++)
	{
		const float Ang = Time * 2.2f + i * 2.0f * PI / 8.0f;
		const float Fade = 0.25f + 0.75f * std::fmod(1.0f + i / 8.0f, 1.0f);
		const vec2 P = C + vec2(std::cos(Ang), std::sin(Ang)) * R;
		Leaf(pG, C + vec2(std::cos(Ang), std::sin(Ang)) * R * 0.55f, Ang, R * 0.4f, R * 0.12f, LEAF_DARK, LEAF_LIGHT, Fade);
		Flower(pG, P, R * 0.22f * (0.6f + 0.4f * Fade), PetalColor(i), Time * 3.0f + i, Fade, 5);
	}
	End(pG);
}
} // namespace Jungle

#endif
