#ifndef GAME_CLIENT_COMPONENTS_MIO_PRACTICE_BOT_H
#define GAME_CLIENT_COMPONENTS_MIO_PRACTICE_BOT_H
#include <game/client/prediction/entities/character.h>
#include <game/client/prediction/gameworld.h>
#include <game/collision.h>
#include <algorithm>
#include <optional>
namespace MioPractice
{
inline void EnableInteraction(CCharacter &Character)
{
    Character.SetSolo(false);
    auto Core = Character.GetCore();
    Core.m_CollisionDisabled = false; Core.m_HookHitDisabled = false; Core.m_HammerHitDisabled = false;
    Core.m_Tuning.m_PlayerCollision = 1; Core.m_Tuning.m_PlayerHooking = 1;
    Character.SetCore(Core);
}
inline std::optional<vec2> SpawnPosition(CGameWorld &World, vec2 Origin)
{
    if(!World.Collision()) return std::nullopt;
    for(int Ring=1;Ring<=12;++Ring) for(int Side=0;Side<16;++Side) {
        const vec2 Pos = Origin + direction(Side*pi/8.f)*float(48*Ring);
        if(World.Collision()->TestBox(Pos,CCharacterCore::PhysicalSizeVec2())) continue;
        bool Clear=true;
        for(auto *c=static_cast<CCharacter *>(World.FindFirst(CGameWorld::ENTTYPE_CHARACTER));c;c=static_cast<CCharacter *>(c->TypeNext()))
            if(distance(Pos,c->Core()->m_Pos)<40.f) { Clear=false; break; }
        if(Clear) return Pos;
    }
    return std::nullopt;
}
inline void DuelInput(CGameWorld &World, CCharacter &Bot, CNetObj_PlayerInput &In, int Motion, int Weapon, bool Hook, bool Jump)
{
    CCharacter *Target=nullptr;
    float Best=640.f;
    for(auto *c=static_cast<CCharacter *>(World.FindFirst(CGameWorld::ENTTYPE_CHARACTER));c;c=static_cast<CCharacter *>(c->TypeNext())) {
        if(c==&Bot || !Bot.CanCollide(c->GetCid())) continue;
        const float D=distance(Bot.Core()->m_Pos,c->Core()->m_Pos);
        if(D<Best) { Best=D; Target=c; }
    }
    In.m_Direction=Motion; In.m_Hook=Hook; In.m_Jump=Jump;
    bool Fire=false;
    if(Target && Weapon>=0) {
        const vec2 Delta=Target->Core()->m_Pos-Bot.Core()->m_Pos;
        In.m_TargetX=int(Delta.x); In.m_TargetY=int(Delta.y);
        const bool Clear=!World.Collision()->IntersectLine(Bot.Core()->m_Pos,Target->Core()->m_Pos,nullptr,nullptr);
        const int Phase=(World.GameTick()+Bot.GetCid()*7)%35;
        if(!Motion && std::abs(Delta.x)>42.f) In.m_Direction=Delta.x>0 ? 1 : -1;
        const bool Wall=World.Collision()->CheckPoint(Bot.Core()->m_Pos+vec2(In.m_Direction*34.f,0));
        In.m_Jump=Jump || ((Wall || Delta.y < -40.f) && Phase==0);
        In.m_Hook=Hook || (Clear && Best>72.f && Best<350.f && Phase<20);
        Fire=Clear && Best<(Weapon==WEAPON_HAMMER ? 70.f : 600.f) && Bot.GetReloadTimer()<=0 && Phase%10==0;
        Bot.SetWeapon(Weapon);
    }
    if(!In.m_TargetX && !In.m_TargetY) In.m_TargetX=1;
    if(bool(In.m_Fire&1)!=Fire) In.m_Fire=(In.m_Fire+1)&INPUT_STATE_MASK;
}
inline CCharacter *Spawn(CGameWorld &World, int Id, int Owner, CNetObj_Character Net)
{
    if(Id < 0 || Id >= MAX_CLIENTS || Id == Owner || World.GetCharacterById(Id) || !World.GetCharacterById(Owner)) return nullptr;
    Net.m_HookedPlayer = -1; Net.m_HookState = HOOK_IDLE;
    auto *Character = new CCharacter(&World, Id, &Net);
    World.InsertEntity(Character);
    Character->GiveAllWeapons();
    EnableInteraction(*Character);
    World.Teams()->Team(Id, World.Teams()->Team(Owner));
    return Character;
}
}
#endif
