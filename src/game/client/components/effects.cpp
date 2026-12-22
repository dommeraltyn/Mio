/* (c) Magnus Auvinen. See licence.txt in the root of the distribution for more information. */
/* If you are missing that file, acquire a complete release at teeworlds.com.                */

#include "effects.h"

#include <algorithm>
#include <cmath>

#include <base/time.h>

#include <engine/demo.h>
#include <engine/shared/config.h>

#include <generated/client_data.h>

#include <game/client/components/damageind.h>
#include <game/client/components/flow.h>
#include <game/client/components/particles.h>
#include <game/client/components/sounds.h>
#include <game/client/gameclient.h>
#include <game/client/zz_mio.h>

CEffects::CEffects()
{
	m_Add5hz = false;
	m_Add50hz = false;
	m_Add100hz = false;
}

void CEffects::AirJump(vec2 Pos, float Alpha, float Volume)
{
    if(!(g_Config.m_ClMioNoRender && g_Config.m_ClMioHideJump)) {
	CParticle p;
	p.SetDefault();
	p.m_Spr = SPRITE_PART_AIRJUMP;
	p.m_Pos = Pos + vec2(-6.0f, 16.0f);
	p.m_Vel = vec2(0.0f, -200.0f);
	p.m_LifeSpan = 0.5f;
	p.m_StartSize = 48.0f;
	p.m_EndSize = 0.0f;
	p.m_Rot = random_angle();
	p.m_Rotspeed = pi * 2.0f;
	p.m_Gravity = 500.0f;
	p.m_Friction = 0.7f;
	p.m_FlowAffected = 0.0f;
	p.m_Color.a = Alpha;
	p.m_StartAlpha = Alpha;
	GameClient()->m_Particles.Add(CParticles::GROUP_GENERAL, &p);

	p.m_Pos = Pos + vec2(6.0f, 16.0f);
	GameClient()->m_Particles.Add(CParticles::GROUP_GENERAL, &p);

    }
	if(g_Config.m_SndGame)
		GameClient()->m_Sounds.PlayAt(CSounds::CHN_WORLD, SOUND_PLAYER_AIRJUMP, Volume, Pos);
}

void CEffects::DamageIndicator(vec2 Pos, vec2 Dir, float Alpha)
{
	GameClient()->m_MioRender.Hit(Pos);
    if(g_Config.m_ClMioNoRender && g_Config.m_ClMioHideHit) return;
	GameClient()->m_DamageInd.Create(Pos, Dir, Alpha);
}

void CEffects::PowerupShine(vec2 Pos, vec2 Size, float Alpha)
{
	if(!m_Add50hz)
		return;

	CParticle p;
	p.SetDefault();
	p.m_Spr = SPRITE_PART_SLICE;
	p.m_Pos = Pos + vec2(random_float(-0.5f, 0.5f), random_float(-0.5f, 0.5f)) * Size;
	p.m_Vel = vec2(0.0f, 0.0f);
	p.m_LifeSpan = 0.5f;
	p.m_StartSize = 16.0f;
	p.m_EndSize = 0.0f;
	p.m_Rot = random_angle();
	p.m_Rotspeed = pi * 2.0f;
	p.m_Gravity = 500.0f;
	p.m_Friction = 0.9f;
	p.m_FlowAffected = 0.0f;
	p.m_Color.a = Alpha;
	p.m_StartAlpha = Alpha;
	GameClient()->m_Particles.Add(CParticles::GROUP_GENERAL, &p);
}

void CEffects::FreezingFlakes(vec2 Pos, vec2 Size, float Alpha)
{
	if(!m_Add5hz)
		return;

	CParticle p;
	p.SetDefault();
	p.m_Spr = SPRITE_PART_SNOWFLAKE;
	p.m_Pos = Pos + vec2(random_float(-0.5f, 0.5f), random_float(-0.5f, 0.5f)) * Size;
	p.m_Vel = vec2(0.0f, 0.0f);
	p.m_LifeSpan = 1.5f;
	p.m_StartSize = random_float(0.5f, 1.5f) * 16.0f;
	p.m_EndSize = p.m_StartSize * 0.5f;
	p.m_UseAlphaFading = true;
	p.m_StartAlpha = 1.0f;
	p.m_EndAlpha = 0.0f;
	p.m_Rot = random_angle();
	p.m_Rotspeed = pi;
	p.m_Gravity = random_float(250.0f);
	p.m_Friction = 0.9f;
	p.m_FlowAffected = 0.0f;
	p.m_Collides = false;
	p.m_Color.a = Alpha;
	p.m_StartAlpha = Alpha;
	GameClient()->m_Particles.Add(CParticles::GROUP_EXTRA, &p);
}

void CEffects::SparkleTrail(vec2 Pos, float Alpha)
{
	if(!m_Add50hz)
		return;

	CParticle p;
	p.SetDefault();
	p.m_Spr = SPRITE_PART_SPARKLE;
	p.m_Pos = Pos + random_direction() * random_float(40.0f);
	p.m_Vel = vec2(0.0f, 0.0f);
	p.m_LifeSpan = 0.5f;
	p.m_StartSize = 0.0f;
	p.m_EndSize = random_float(20.0f, 30.0f);
	p.m_UseAlphaFading = true;
	p.m_StartAlpha = Alpha;
	p.m_EndAlpha = std::min(0.2f, Alpha);
	p.m_Collides = false;
	GameClient()->m_Particles.Add(CParticles::GROUP_TRAIL_EXTRA, &p);
}

void CEffects::SmokeTrail(vec2 Pos, vec2 Vel, float Alpha, float TimePassed)
{
    if(g_Config.m_ClMioNoRender && g_Config.m_ClMioHideTrails) return;
	if(!m_Add50hz && TimePassed < 0.001f)
		return;

	CParticle p;
	p.SetDefault();
	p.m_Spr = SPRITE_PART_SMOKE;
	p.m_Pos = Pos;
	p.m_Vel = Vel + random_direction() * 50.0f;
	p.m_LifeSpan = random_float(0.5f, 1.0f);
	p.m_StartSize = random_float(12.0f, 20.0f);
	p.m_EndSize = 0.0f;
	p.m_Friction = 0.7f;
	p.m_Gravity = random_float(-500.0f);
	p.m_Color.a = Alpha;
	p.m_StartAlpha = Alpha;
	GameClient()->m_Particles.Add(CParticles::GROUP_PROJECTILE_TRAIL, &p, TimePassed);
}

void CEffects::SkidTrail(vec2 Pos, vec2 Vel, int Direction, float Alpha, float Volume)
{
    if(!(g_Config.m_ClMioNoRender && g_Config.m_ClMioHideTrails)) {
	if(m_Add100hz)
	{
		CParticle p;
		p.SetDefault();
		p.m_Spr = SPRITE_PART_SMOKE;
		p.m_Pos = Pos + vec2(-Direction * 6.0f, 12.0f);
		p.m_Vel = vec2(-Direction * 100.0f * length(Vel), -50.0f) + random_direction() * 50.0f;
		p.m_LifeSpan = random_float(0.5f, 1.0f);
		p.m_StartSize = random_float(24.0f, 36.0f);
		p.m_EndSize = 0.0f;
		p.m_Friction = 0.7f;
		p.m_Gravity = random_float(-500.0f);
		p.m_Color = ColorRGBA(0.75f, 0.75f, 0.75f, Alpha);
		p.m_StartAlpha = Alpha;
		GameClient()->m_Particles.Add(CParticles::GROUP_GENERAL, &p);
	}
    }
	if(g_Config.m_SndGame)
	{
		int64_t Now = time();
		if(Now - m_SkidSoundTimer > time_freq() / 10)
		{
			m_SkidSoundTimer = Now;
			GameClient()->m_Sounds.PlayAt(CSounds::CHN_WORLD, SOUND_PLAYER_SKID, Volume, Pos);
		}
	}
}

void CEffects::BulletTrail(vec2 Pos, float Alpha, float TimePassed)
{
    if(g_Config.m_ClMioNoRender && g_Config.m_ClMioHideTrails) return;
	if(!m_Add100hz && TimePassed < 0.001f)
		return;

	CParticle p;
	p.SetDefault();
	p.m_Spr = SPRITE_PART_BALL;
	p.m_Pos = Pos;
	p.m_LifeSpan = random_float(0.25f, 0.5f);
	p.m_StartSize = 8.0f;
	p.m_EndSize = 0.0f;
	p.m_Friction = 0.7f;
	p.m_Color.a *= Alpha;
	p.m_StartAlpha = Alpha;
	GameClient()->m_Particles.Add(CParticles::GROUP_PROJECTILE_TRAIL, &p, TimePassed);
}

void CEffects::PlayerSpawn(vec2 Pos, float Alpha, float Volume)
{
    if(!(g_Config.m_ClMioNoRender && g_Config.m_ClMioHideSpawn)) {
	for(int i = 0; i < 32; i++)
	{
		CParticle p;
		p.SetDefault();
		p.m_Spr = SPRITE_PART_SHELL;
		p.m_Pos = Pos;
		p.m_Vel = random_direction() * (std::pow(random_float(), 3) * 600.0f);
		p.m_LifeSpan = random_float(0.3f, 0.6f);
		p.m_StartSize = random_float(64.0f, 96.0f);
		p.m_EndSize = 0.0f;
		p.m_Rot = random_angle();
		p.m_Rotspeed = random_float();
		p.m_Gravity = random_float(-400.0f);
		p.m_Friction = 0.7f;
		p.m_Color = ColorRGBA(0xb5 / 255.0f, 0x50 / 255.0f, 0xcb / 255.0f, Alpha);
		p.m_StartAlpha = Alpha;
		GameClient()->m_Particles.Add(CParticles::GROUP_GENERAL, &p);
	}
    }
	if(g_Config.m_SndGame)
		GameClient()->m_Sounds.PlayAt(CSounds::CHN_WORLD, SOUND_PLAYER_SPAWN, Volume, Pos);
}

void CEffects::PlayerDeath(vec2 Pos, int ClientId, float Alpha)
{
	GameClient()->m_MioRender.Death(Pos, ClientId, Alpha);
    if(g_Config.m_ClMioNoRender && g_Config.m_ClMioHideDeath) return;
    const bool Self = ClientId == GameClient()->m_Snap.m_LocalClientId;
    const vec2 Listener = GameClient()->m_Snap.m_SpecInfo.m_Active ? GameClient()->m_Camera.m_Center : GameClient()->m_LocalCharacterPos;
    const bool InRange = Self || distance(Pos, Listener) <= g_Config.m_ClMioKillRange;
    if(g_Config.m_ClMioKillEffects && ClientId >= 0 && InRange &&
        (Self ? g_Config.m_ClMioKillSelf : g_Config.m_ClMioKillPlayers))
    {
        const ColorRGBA Color = color_cast<ColorRGBA>(ColorHSLA(g_Config.m_ClMioKillEffectColor));
        for(int i = 0; i < 48 && g_Config.m_ClMioKillEffectStyle != 3; ++i)
        {
            CParticle p;
            p.SetDefault();
            p.m_Spr = SPRITE_PART_BALL;
            p.m_Pos = Pos;
            const float A = i * 2.f * pi / 48.f;
            p.m_Vel = g_Config.m_ClMioKillEffectStyle == 1 ? direction(A) * 180.f :
                g_Config.m_ClMioKillEffectStyle == 2 ? vec2(random_float(-100.f, 100.f), random_float(-350.f, -150.f)) : random_direction() * random_float(80.f, 260.f);
            p.m_LifeSpan = g_Config.m_ClMioKillEffectDuration / 1000.f;
            p.m_StartSize = 12.f;
            p.m_EndSize = 0.f;
            p.m_Gravity = g_Config.m_ClMioKillEffectStyle == 1 ? 0.f : 160.f;
            p.m_Friction = 0.9f;
            p.m_Color = Color.WithAlpha(Alpha);
            p.m_StartAlpha = Alpha;
            GameClient()->m_Particles.Add(CParticles::GROUP_GENERAL, &p);
        }
        GameClient()->m_Sounds.PlayKillEffect(Pos, Self);
    }
	ColorRGBA BloodColor(1.0f, 1.0f, 1.0f);

	if(ClientId >= 0)
	{
		// Use m_RenderInfo.m_CustomColoredSkin instead of m_UseCustomColor
		// m_UseCustomColor says if the player's skin has a custom color (value sent from the client side)

		// m_RenderInfo.m_CustomColoredSkin Defines if in the context of the game the color is being customized,
		// Using this value if the game is teams (red and blue), this value will be true even if the skin is with the normal color.
		// And will use the team body color to create player death effect instead of tee color
		if(GameClient()->Client()->IsSixup())
		{
			if(GameClient()->m_aClients[ClientId].m_RenderInfo.m_aSixup[g_Config.m_ClDummy].m_aUseCustomColors[protocol7::SKINPART_BODY])
			{
				BloodColor = GameClient()->m_aClients[ClientId].m_RenderInfo.m_aSixup[g_Config.m_ClDummy].m_aColors[protocol7::SKINPART_BODY];
			}
			else
			{
				BloodColor = GameClient()->m_aClients[ClientId].m_RenderInfo.m_aSixup[g_Config.m_ClDummy].m_BloodColor;
			}
		}
		else
		{
			if(GameClient()->m_aClients[ClientId].m_RenderInfo.m_CustomColoredSkin)
			{
				BloodColor = GameClient()->m_aClients[ClientId].m_RenderInfo.m_ColorBody;
			}
			else
			{
				BloodColor = GameClient()->m_aClients[ClientId].m_RenderInfo.m_BloodColor;
			}
		}
	}

	for(int i = 0; i < 64; i++)
	{
		CParticle p;
		p.SetDefault();
		p.m_Spr = SPRITE_PART_SPLAT01 + (rand() % 3);
		p.m_Pos = Pos;
		p.m_Vel = random_direction() * (random_float(0.1f, 1.1f) * 900.0f);
		p.m_LifeSpan = random_float(0.3f, 0.6f);
		p.m_StartSize = random_float(24.0f, 40.0f);
		p.m_EndSize = 0.0f;
		p.m_Rot = random_angle();
		p.m_Rotspeed = random_float(-0.5f, 0.5f) * pi;
		p.m_Gravity = 800.0f;
		p.m_Friction = 0.8f;
		p.m_Color = BloodColor.Multiply(random_float(0.75f, 1.0f)).WithAlpha(0.75f * Alpha);
		p.m_StartAlpha = Alpha;
		GameClient()->m_Particles.Add(CParticles::GROUP_GENERAL, &p);
	}
}

void CEffects::Confetti(vec2 Pos, float Alpha)
{
	ColorRGBA Red(1.0f, 0.4f, 0.4f);
	ColorRGBA Green(0.4f, 1.0f, 0.4f);
	ColorRGBA Blue(0.4f, 0.4f, 1.0f);
	ColorRGBA Yellow(1.0f, 1.0f, 0.4f);
	ColorRGBA Cyan(0.4f, 1.0f, 1.0f);
	ColorRGBA Magenta(1.0f, 0.4f, 1.0f);

	ColorRGBA aConfettiColors[] = {Red, Green, Blue, Yellow, Cyan, Magenta};

	// powerful confettis
	for(int i = 0; i < 32; i++)
	{
		CParticle p;
		p.SetDefault();
		p.m_Spr = SPRITE_PART_SPLAT01 + (rand() % 3);
		p.m_Pos = Pos;
		p.m_Vel = direction(-0.5f * pi + random_float(-0.2f, 0.2f)) * random_float(0.01f, 1.0f) * 2000.0f;
		p.m_LifeSpan = random_float(1.0f, 1.2f);
		p.m_StartSize = random_float(12.0f, 24.0f);
		p.m_EndSize = 0.0f;
		p.m_Rot = random_angle();
		p.m_Rotspeed = random_float(-0.5f, 0.5f) * pi;
		p.m_Gravity = -700.0f;
		p.m_Friction = 0.6f;
		ColorRGBA c = aConfettiColors[(rand() % std::size(aConfettiColors))];
		p.m_Color = c.WithMultipliedAlpha(0.75f * Alpha);
		p.m_StartAlpha = Alpha;
		GameClient()->m_Particles.Add(CParticles::GROUP_GENERAL, &p);
	}

	// broader confettis
	for(int i = 0; i < 32; i++)
	{
		CParticle p;
		p.SetDefault();
		p.m_Spr = SPRITE_PART_SPLAT01 + (rand() % 3);
		p.m_Pos = Pos;
		p.m_Vel = direction(-0.5f * pi + random_float(-0.8f, 0.8f)) * random_float(0.01f, 1.0f) * 1500.0f;
		p.m_LifeSpan = random_float(0.8f, 1.0f);
		p.m_StartSize = random_float(12.0f, 24.0f);
		p.m_EndSize = 0.0f;
		p.m_Rot = random_angle();
		p.m_Rotspeed = random_float(-0.5f, 0.5f) * pi;
		p.m_Gravity = -700.0f;
		p.m_Friction = 0.6f;
		ColorRGBA c = aConfettiColors[(rand() % std::size(aConfettiColors))];
		p.m_Color = c.WithMultipliedAlpha(0.75f * Alpha);
		p.m_StartAlpha = Alpha;
		GameClient()->m_Particles.Add(CParticles::GROUP_GENERAL, &p);
	}
}

void CEffects::Explosion(vec2 Pos, float Alpha)
{
    if(g_Config.m_ClMioNoRender && g_Config.m_ClMioHideExplosion) return;
	// add to flow
	for(int y = -8; y <= 8; y++)
		for(int x = -8; x <= 8; x++)
		{
			if(x == 0 && y == 0)
				continue;

			float a = 1 - (length(vec2(x, y)) / length(vec2(8.0f, 8.0f)));
			GameClient()->m_Flow.Add(Pos + vec2(x, y) * 16.0f, normalize(vec2(x, y)) * 5000.0f * a, 10.0f);
		}

	// add the explosion
	CParticle p;
	p.SetDefault();
	p.m_Spr = SPRITE_PART_EXPL01;
	p.m_Pos = Pos;
	p.m_LifeSpan = 0.4f;
	p.m_StartSize = 150.0f;
	p.m_EndSize = 0.0f;
	p.m_Rot = random_angle();
	p.m_Color.a = Alpha;
	p.m_StartAlpha = Alpha;
	GameClient()->m_Particles.Add(CParticles::GROUP_EXPLOSIONS, &p);

	// Nudge position slightly to edge of closest tile so the
	// smoke doesn't get stuck inside the tile.
	if(Collision()->CheckPoint(Pos))
	{
		const vec2 DistanceToTopLeft = Pos - vec2(round_truncate(Pos.x / 32), round_truncate(Pos.y / 32)) * 32;

		vec2 CheckOffset;
		CheckOffset.x = (DistanceToTopLeft.x > 16.0f ? 32.0f : -1.0f);
		CheckOffset.y = (DistanceToTopLeft.y > 16.0f ? 32.0f : -1.0f);
		CheckOffset -= DistanceToTopLeft;

		for(vec2 Mask : {vec2(1.0f, 0.0f), vec2(0.0f, 1.0f), vec2(1.0f, 1.0f)})
		{
			const vec2 NewPos = Pos + CheckOffset * Mask;
			if(!Collision()->CheckPoint(NewPos))
			{
				Pos = NewPos;
				break;
			}
		}
	}

	// add the smoke
	for(int i = 0; i < 24; i++)
	{
		p.SetDefault();
		p.m_Spr = SPRITE_PART_SMOKE;
		p.m_Pos = Pos;
		p.m_Vel = random_direction() * (random_float(1.0f, 1.2f) * 1000.0f);
		p.m_LifeSpan = random_float(0.5f, 0.9f);
		p.m_StartSize = random_float(32.0f, 40.0f);
		p.m_EndSize = 0.0f;
		p.m_Gravity = random_float(-800.0f);
		p.m_Friction = 0.4f;
		p.m_Color = ColorRGBA(1.0f, 1.0f, 1.0f).Multiply(random_float(0.5f, 0.75f)).WithAlpha(Alpha);
		p.m_StartAlpha = p.m_Color.a;
		GameClient()->m_Particles.Add(CParticles::GROUP_GENERAL, &p);
	}
}

void CEffects::HammerHit(vec2 Pos, float Alpha, float Volume)
{
	GameClient()->m_MioRender.Hit(Pos,true);
    if(!(g_Config.m_ClMioNoRender && g_Config.m_ClMioHideHit)) {
	// add the explosion
	CParticle p;
	p.SetDefault();
	p.m_Spr = SPRITE_PART_HIT01;
	p.m_Pos = Pos;
	p.m_LifeSpan = 0.3f;
	p.m_StartSize = 120.0f;
	p.m_EndSize = 0.0f;
	p.m_Rot = random_angle();
	p.m_Color.a = Alpha;
	p.m_StartAlpha = Alpha;
	GameClient()->m_Particles.Add(CParticles::GROUP_EXPLOSIONS, &p);
    }
	if(g_Config.m_SndGame)
		GameClient()->m_Sounds.PlayAt(CSounds::CHN_WORLD, SOUND_HAMMER_HIT, Volume, Pos);
}

void CEffects::ZzLanding(vec2 Pos, float Speed, const ColorRGBA &Color, float Alpha)
{
	if(!g_Config.m_ClZzVisualEffects || !g_Config.m_ClZzVisualEffectsGameplay || !g_Config.m_ClZzVisualPlayerMotion)
		return;
	const float Strength = std::clamp(g_Config.m_ClZzVisualEffectsIntensity / 100.0f, 0.0f, 1.0f) * m_ZzQuality;
	const int Count = std::clamp((int)std::round((4.0f + Speed * 0.55f) * Strength), 2, 12);
	for(int i = 0; i < Count; ++i)
	{
		const float Side = (i & 1) ? 1.0f : -1.0f;
		const float GroundOffsetX = Side * random_float(6.0f, 17.0f);
		CParticle p;
		p.SetDefault();
		p.m_Spr = (i & 1) ? SPRITE_PART_SHELL : SPRITE_PART_SMOKE;
		p.m_Pos = Pos + vec2(GroundOffsetX, 21.0f + random_float(-1.0f, 1.0f));
		p.m_Vel = vec2(Side * random_float(55.0f, 145.0f), random_float(-92.0f, -38.0f));
		p.m_LifeSpan = random_float(0.24f, 0.52f);
		p.m_StartSize = random_float(4.0f, 9.0f);
		p.m_EndSize = 0.0f;
		p.m_UseAlphaFading = true;
		p.m_StartAlpha = Alpha * Strength * 0.65f;
		p.m_EndAlpha = 0.0f;
		p.m_Gravity = random_float(210.0f, 390.0f);
		p.m_Friction = 0.72f;
		p.m_FlowAffected = 0.0f;
		p.m_Collides = false;
		p.m_Color = Color.WithAlpha(p.m_StartAlpha);
		GameClient()->m_Particles.Add(CParticles::GROUP_GENERAL, &p);
	}
}

void CEffects::ZzMotionTrail(vec2 Pos, vec2 Vel, const ColorRGBA &Color, float Alpha, bool OtherPlayer)
{
	if(!m_Add50hz || !g_Config.m_ClZzVisualEffects || !g_Config.m_ClZzVisualEffectsGameplay || !g_Config.m_ClZzVisualPlayerMotion ||
		(OtherPlayer && !g_Config.m_ClZzVisualOtherTrails))
		return;
	const float Speed = length(Vel);
	if(Speed < (OtherPlayer ? 7.2f : 6.0f) || random_float() > m_ZzQuality)
		return;
	const float Strength = std::clamp(g_Config.m_ClZzVisualEffectsIntensity / 100.0f, 0.0f, 1.0f);
	const vec2 Dir = Vel / Speed;
	CParticle p;
	p.SetDefault();
	p.m_Spr = SPRITE_PART_SPARKLE;
	p.m_Pos = Pos - Dir * random_float(10.0f, 22.0f) + random_direction() * random_float(1.0f, 5.0f);
	p.m_Vel = -Dir * random_float(18.0f, 55.0f);
	p.m_LifeSpan = OtherPlayer ? 0.26f : 0.34f;
	p.m_StartSize = random_float(5.0f, 9.0f);
	p.m_EndSize = 0.0f;
	p.m_UseAlphaFading = true;
	p.m_StartAlpha = Alpha * Strength * (OtherPlayer ? 0.25f : 0.46f);
	p.m_EndAlpha = 0.0f;
	p.m_Friction = 0.78f;
	p.m_FlowAffected = 0.0f;
	p.m_Collides = false;
	p.m_Color = Color.WithAlpha(p.m_StartAlpha);
	GameClient()->m_Particles.Add(CParticles::GROUP_TRAIL_EXTRA, &p);
}

void CEffects::ZzFreezeVapor(vec2 Pos, float Alpha)
{
	if(!m_Add5hz || !g_Config.m_ClZzVisualEffects || !g_Config.m_ClZzVisualEffectsFreeze || random_float() > m_ZzQuality)
		return;
	const float Strength = std::clamp(g_Config.m_ClZzVisualEffectsIntensity / 100.0f, 0.0f, 1.0f);
	CParticle p;
	p.SetDefault();
	const bool Snowflake = random_float() < 0.45f;
	p.m_Spr = Snowflake ? SPRITE_PART_SNOWFLAKE : SPRITE_PART_SMOKE;
	p.m_Pos = Pos + vec2(random_float(-18.0f, 18.0f), random_float(-12.0f, 14.0f));
	p.m_Vel = vec2(random_float(-14.0f, 14.0f), random_float(-46.0f, -20.0f));
	p.m_LifeSpan = random_float(0.75f, 1.35f);
	p.m_StartSize = random_float(5.0f, 12.0f);
	p.m_EndSize = p.m_StartSize * 0.35f;
	p.m_UseAlphaFading = true;
	p.m_StartAlpha = Alpha * Strength * 0.42f;
	p.m_EndAlpha = 0.0f;
	p.m_Friction = 0.9f;
	p.m_FlowAffected = 0.0f;
	p.m_Collides = false;
	p.m_Color = ColorRGBA(0.48f, 0.84f, 1.0f, p.m_StartAlpha);
	GameClient()->m_Particles.Add(Snowflake ? CParticles::GROUP_EXTRA : CParticles::GROUP_GENERAL, &p);
}

void CEffects::ZzFreezeBreak(vec2 Pos, float Alpha)
{
	if(!g_Config.m_ClZzVisualEffects || !g_Config.m_ClZzVisualEffectsFreeze)
		return;
	const float Strength = std::clamp(g_Config.m_ClZzVisualEffectsIntensity / 100.0f, 0.0f, 1.0f) * m_ZzQuality;
	const int Count = std::max(4, (int)std::round(13.0f * Strength));
	for(int i = 0; i < Count; ++i)
	{
		const bool Snowflake = i % 3 == 0;
		CParticle p;
		p.SetDefault();
		p.m_Spr = Snowflake ? SPRITE_PART_SNOWFLAKE : SPRITE_PART_SLICE;
		p.m_Pos = Pos + random_direction() * random_float(2.0f, 14.0f);
		p.m_Vel = random_direction() * random_float(75.0f, 185.0f) + vec2(0.0f, -35.0f);
		p.m_LifeSpan = random_float(0.38f, 0.8f);
		p.m_StartSize = random_float(5.0f, 12.0f);
		p.m_EndSize = 0.0f;
		p.m_UseAlphaFading = true;
		p.m_StartAlpha = Alpha * Strength * 0.82f;
		p.m_EndAlpha = 0.0f;
		p.m_Rot = random_angle();
		p.m_Rotspeed = random_float(-4.0f, 4.0f);
		p.m_Gravity = 280.0f;
		p.m_Friction = 0.86f;
		p.m_FlowAffected = 0.0f;
		p.m_Collides = false;
		p.m_Color = ColorRGBA(0.62f, 0.9f, 1.0f, p.m_StartAlpha);
		GameClient()->m_Particles.Add(Snowflake ? CParticles::GROUP_EXTRA : CParticles::GROUP_GENERAL, &p);
	}
}

void CEffects::ZzWeaponBurst(vec2 Pos, vec2 Dir, int Weapon, float Alpha)
{
	if(!g_Config.m_ClZzVisualEffects || !g_Config.m_ClZzVisualEffectsGameplay || !g_Config.m_ClZzVisualWeaponEffects)
		return;
	const ColorRGBA Color = ZzWeaponColor(Weapon);
	int BaseCount = 5;
	switch(Weapon)
	{
	case WEAPON_HAMMER: BaseCount = 8; break;
	case WEAPON_GUN: break;
	case WEAPON_LASER: BaseCount = 7; break;
	case WEAPON_GRENADE: BaseCount = 9; break;
	default: return;
	}
	const float Strength = std::clamp(g_Config.m_ClZzVisualEffectsIntensity / 100.0f, 0.0f, 1.0f) * m_ZzQuality;
	const int Count = std::max(2, (int)std::round(BaseCount * Strength));
	for(int i = 0; i < Count; ++i)
	{
		CParticle p;
		p.SetDefault();
		p.m_Spr = (Weapon == WEAPON_GRENADE && (i & 1)) ? SPRITE_PART_SMOKE : SPRITE_PART_SLICE;
		p.m_Pos = Pos + random_direction() * random_float(1.0f, 5.0f);
		p.m_Vel = Dir * random_float(45.0f, 140.0f) + random_direction() * random_float(25.0f, 105.0f);
		p.m_LifeSpan = random_float(0.18f, 0.46f);
		p.m_StartSize = random_float(4.0f, 10.0f);
		p.m_EndSize = 0.0f;
		p.m_UseAlphaFading = true;
		p.m_StartAlpha = Alpha * Strength * 0.8f;
		p.m_EndAlpha = 0.0f;
		p.m_Friction = 0.72f;
		p.m_Gravity = Weapon == WEAPON_GRENADE ? -70.0f : 0.0f;
		p.m_FlowAffected = 0.0f;
		p.m_Collides = false;
		p.m_Color = Color.WithAlpha(p.m_StartAlpha);
		GameClient()->m_Particles.Add(CParticles::GROUP_GENERAL, &p);
	}
}

ColorRGBA CEffects::ZzWeaponColor(int Weapon) const
{
	unsigned Color = g_Config.m_ClZzWeaponGunColor;
	switch(Weapon)
	{
	case WEAPON_HAMMER: Color = g_Config.m_ClZzWeaponHammerColor; break;
	case WEAPON_LASER: Color = g_Config.m_ClZzWeaponLaserColor; break;
	case WEAPON_GRENADE: Color = g_Config.m_ClZzWeaponGrenadeColor; break;
	default: break;
	}
	return color_cast<ColorRGBA>(ColorHSLA(Color));
}

void CEffects::ZzPlayerPresence(vec2 Pos, const ColorRGBA &Color, bool Appear, float Alpha)
{
	if(!g_Config.m_ClZzVisualEffects || !g_Config.m_ClZzVisualEffectsGameplay || !g_Config.m_ClZzVisualPlayerPresence)
		return;
	const float Strength = std::clamp(g_Config.m_ClZzVisualEffectsIntensity / 100.0f, 0.0f, 1.0f) * m_ZzQuality;
	const int Count = std::max(5, (int)std::round((Appear ? 13.0f : 10.0f) * Strength));
	for(int i = 0; i < Count; ++i)
	{
		CParticle p;
		p.SetDefault();
		p.m_Spr = SPRITE_PART_SLICE;
		const vec2 Dir = random_direction();
		p.m_Pos = Pos + Dir * random_float(5.0f, 22.0f);
		p.m_Vel = Dir * random_float(Appear ? -85.0f : 55.0f, Appear ? -25.0f : 145.0f) + vec2(0.0f, Appear ? 22.0f : -28.0f);
		p.m_LifeSpan = random_float(0.35f, 0.72f);
		p.m_StartSize = Appear ? random_float(2.0f, 6.0f) : random_float(5.0f, 10.0f);
		p.m_EndSize = Appear ? random_float(7.0f, 12.0f) : 0.0f;
		p.m_UseAlphaFading = true;
		p.m_StartAlpha = Alpha * Strength * 0.72f;
		p.m_EndAlpha = 0.0f;
		p.m_Rot = random_angle();
		p.m_Rotspeed = random_float(-3.0f, 3.0f);
		p.m_Friction = 0.82f;
		p.m_FlowAffected = 0.0f;
		p.m_Collides = false;
		p.m_Color = Color.WithAlpha(p.m_StartAlpha);
		GameClient()->m_Particles.Add(CParticles::GROUP_GENERAL, &p);
	}
}

void CEffects::OnRender()
{
	float Speed = 1.0f;
	if(Client()->State() == IClient::STATE_DEMOPLAYBACK)
		Speed = DemoPlayer()->BaseInfo()->m_Speed;

	const int64_t Now = time();
	auto UpdateClock = [&](bool &Add, int64_t &LastUpdate, int Frequency) {
		Add = Now - LastUpdate > time_freq() / ((float)Frequency * Speed);
		if(Add)
			LastUpdate = Now;
	};
	UpdateClock(m_Add5hz, m_LastUpdate5hz, 5);
	UpdateClock(m_Add50hz, m_LastUpdate50hz, 50);
	UpdateClock(m_Add100hz, m_LastUpdate100hz, 100);

	const float DeltaTime = std::clamp(Client()->RenderFrameTime(), 0.0f, 0.05f);
	float TargetQuality = 1.0f;
	if(g_Config.m_ClZzVisualAdaptive)
	{
		const float FrameTime = std::max(Client()->RenderFrameTime(), 1.0f / 300.0f);
		TargetQuality = std::clamp((1.0f / 60.0f) / FrameTime, 0.28f, 1.0f);
	}
	m_ZzQuality += (TargetQuality - m_ZzQuality) * (1.0f - std::exp(-DeltaTime * 2.5f));

	if(m_Add50hz)
		GameClient()->m_Flow.Update();

	if(m_Add5hz && Client()->State() == IClient::STATE_ONLINE && g_Config.m_ClZzVisualEffects &&
		g_Config.m_ClZzVisualEffectsGameplay && g_Config.m_ClZzVisualWorldAtmosphere)
	{
		const float Strength = std::clamp(g_Config.m_ClZzVisualEffectsIntensity / 100.0f, 0.0f, 1.0f);
		const SZZThemePalette Palette = GetZZThemePalette(g_Config.m_ClZzTheme, ColorRGBA(0.55f, 0.35f, 0.85f, 1.0f));
		const bool SpawnFar = random_float() < m_ZzQuality * Strength;
		const bool SpawnNear = random_float() < m_ZzQuality * Strength * (g_Config.m_ClZzVisualPreset == 2 ? 0.9f : 0.52f);
		for(int Layer = 0; Layer < 2; ++Layer)
		{
			const bool Near = Layer == 1;
			if((Near && !SpawnNear) || (!Near && !SpawnFar))
				continue;
			CParticle p;
			p.SetDefault();
			p.m_Spr = SPRITE_PART_SPARKLE;
			p.m_Pos = GameClient()->m_Camera.m_Center + vec2(random_float(Near ? -720.0f : -980.0f, Near ? 720.0f : 980.0f), random_float(Near ? -410.0f : -560.0f, Near ? 410.0f : 560.0f));
			p.m_Vel = Near ? vec2(random_float(-13.0f, 13.0f), random_float(-30.0f, -12.0f)) : vec2(random_float(-3.0f, 3.0f), random_float(-8.0f, -2.0f));
			p.m_LifeSpan = Near ? random_float(2.4f, 4.8f) : random_float(6.0f, 10.0f);
			p.m_StartSize = Near ? random_float(6.0f, 12.0f) : random_float(1.5f, 4.0f);
			p.m_EndSize = Near ? random_float(1.0f, 4.0f) : random_float(0.5f, 1.5f);
			p.m_UseAlphaFading = true;
			p.m_StartAlpha = Strength * (Near ? 0.22f : 0.09f);
			p.m_EndAlpha = 0.0f;
			p.m_Friction = Near ? 0.97f : 0.99f;
			p.m_FlowAffected = 0.0f;
			p.m_Collides = false;
			p.m_Color = (Near ? Palette.m_AccentAlt : Palette.m_Accent).WithAlpha(p.m_StartAlpha);
			GameClient()->m_Particles.Add(Near ? CParticles::GROUP_EXTRA : CParticles::GROUP_TRAIL_EXTRA, &p);
		}
	}
}
