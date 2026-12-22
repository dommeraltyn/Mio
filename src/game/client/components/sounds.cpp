/* (c) Magnus Auvinen. See licence.txt in the root of the distribution for more information. */
/* If you are missing that file, acquire a complete release at teeworlds.com.                */

#include "sounds.h"

#include <base/time.h>

#include <engine/engine.h>
#include <engine/shared/config.h>
#include <engine/sound.h>

#include <generated/client_data.h>

#include <game/client/components/camera.h>
#include <game/client/components/menus.h>
#include <game/client/gameclient.h>
#include <game/localization.h>

CSoundLoading::CSoundLoading(CGameClient *pGameClient, bool Render) :
	m_pGameClient(pGameClient),
	m_Render(Render)
{
	Abortable(true);
}

void CSoundLoading::Run()
{
	for(int s = 0; s < g_pData->m_NumSounds; s++)
	{
		const char *pLoadingCaption = "Loading Mio Client";
		const char *pLoadingContent = Localize("Loading sound files");

		for(int i = 0; i < g_pData->m_aSounds[s].m_NumSounds; i++)
		{
			if(State() == IJob::STATE_ABORTED)
				return;

			int Id = m_pGameClient->Sound()->LoadWV(g_pData->m_aSounds[s].m_aSounds[i].m_pFilename);
			g_pData->m_aSounds[s].m_aSounds[i].m_Id = Id;
			// try to render a frame
			if(m_Render)
				m_pGameClient->m_Menus.RenderLoading(pLoadingCaption, pLoadingContent, 0);
		}

		if(m_Render)
			m_pGameClient->m_Menus.RenderLoading(pLoadingCaption, pLoadingContent, 1);
	}
}

void CSounds::UpdateChannels()
{
	const float NewGuiSoundVolume = g_Config.m_SndChatVolume / 100.0f;
	if(NewGuiSoundVolume != m_GuiSoundVolume)
	{
		m_GuiSoundVolume = NewGuiSoundVolume;
		Sound()->SetChannel(CSounds::CHN_GUI, m_GuiSoundVolume, 0.0f);
	}

	const float NewGameSoundVolume = g_Config.m_SndGameVolume / 100.0f;
	if(NewGameSoundVolume != m_GameSoundVolume)
	{
		m_GameSoundVolume = NewGameSoundVolume;
		Sound()->SetChannel(CSounds::CHN_WORLD, 0.9f * m_GameSoundVolume, 1.0f);
		Sound()->SetChannel(CSounds::CHN_GLOBAL, m_GameSoundVolume, 0.0f);
	}

	const float NewMapSoundVolume = g_Config.m_SndMapVolume / 100.0f;
	if(NewMapSoundVolume != m_MapSoundVolume)
	{
		m_MapSoundVolume = NewMapSoundVolume;
		Sound()->SetChannel(CSounds::CHN_MAPSOUND, m_MapSoundVolume, 1.0f);
	}

	const float NewBackgroundMusicVolume = g_Config.m_SndBackgroundMusicVolume / 100.0f;
	if(NewBackgroundMusicVolume != m_BackgroundMusicVolume)
	{
		m_BackgroundMusicVolume = NewBackgroundMusicVolume;
		Sound()->SetChannel(CSounds::CHN_MUSIC, m_BackgroundMusicVolume, 1.0f);
	}
}

int CSounds::GetSampleId(int SetId)
{
	if(!g_Config.m_SndEnable || !Sound()->IsSoundEnabled() || m_WaitForSoundJob || SetId < 0 || SetId >= g_pData->m_NumSounds)
		return -1;

	CDataSoundset *pSet = &g_pData->m_aSounds[SetId];
	if(!pSet->m_NumSounds)
		return -1;

	if(pSet->m_NumSounds == 1)
		return pSet->m_aSounds[0].m_Id;

	// return random one
	int Id;
	do
	{
		Id = rand() % pSet->m_NumSounds;
	} while(Id == pSet->m_Last);
	pSet->m_Last = Id;
	return pSet->m_aSounds[Id].m_Id;
}

void CSounds::PlayGuiClick(bool Right, float Volume)
{
	if(!g_Config.m_SndEnable || !Sound()->IsSoundEnabled())
		return;
	PlaySample(CHN_GUI, m_aGuiClickSamples[Right ? 1 : 0], 0, Volume);
}

void CSounds::PlayMenuSound(int Event)
{
    if(Event < 0 || Event > 2 || !g_Config.m_ClMioGuiSounds || !g_Config.m_SndEnable || !Sound()->IsSoundEnabled()) return;
    const int64_t Now = time_get();
    if(Event == 2 && m_LastWarningSound && Now - m_LastWarningSound < time_freq()) return;
    if(Event == 2) m_LastWarningSound = Now;
    PlaySample(CHN_GUI, m_aMenuSamples[Event], 0, g_Config.m_ClMioGuiSoundVolume / 100.f);
}

void CSounds::PlayKillEffect(vec2 Pos, bool Self)
{
    const int Choice = g_Config.m_ClMioKillEffectSound - 1;
    if(!g_Config.m_SndEnable || !g_Config.m_SndGame || !Sound()->IsSoundEnabled() ||
        GameClient()->m_SuppressEvents || Choice < 0 || Choice >= 6 || m_aKillSamples[Choice] < 0)
        return;
    const int64_t Now = time_get();
    if(!Self && m_LastOtherKillSound && Now - m_LastOtherKillSound < g_Config.m_ClMioKillCooldown * time_freq() / 1000)
        return;
    int Active = 0, Free = -1;
    for(int i = 0; i < 8; ++i)
    {
        if(m_aKillVoices[i].m_End > Now) ++Active;
        else Free = i;
    }
    // Saturation drops the new request; playing voices always finish naturally.
    if(Active >= g_Config.m_ClMioKillMaxVoices || Free < 0) return;
    const auto Voice = Self ? PlaySample(CHN_WORLD, m_aKillSamples[Choice], 0, g_Config.m_ClMioKillEffectVolume / 100.f) :
        PlaySampleAt(CHN_WORLD, m_aKillSamples[Choice], 0, g_Config.m_ClMioKillEffectVolume / 100.f, Pos);
    if(!Voice.IsValid()) return;
    m_aKillVoices[Free].m_End = Now + int64_t(Sound()->GetSampleTotalTime(m_aKillSamples[Choice]) * time_freq());
    if(!Self) m_LastOtherKillSound = Now;
}

void CSounds::OnInit()
{
	if(g_Config.m_SndEnable && Sound()->IsSoundEnabled())
	{
        const char *const apKillFiles[] = {"roblox", "re-zero", "neverlose", "gush", "gmod", "fortnite"};
        for(int i = 0; i < 6; ++i)
        {
            char aPath[128];
            str_format(aPath, sizeof(aPath), "audio/mio-kill/%s.wv", apKillFiles[i]);
            m_aKillSamples[i] = Sound()->LoadWV(aPath);
        }
		m_aMenuSamples[0] = Sound()->LoadWV("audio/mio-openmenu.wv");
		m_aMenuSamples[1] = Sound()->LoadWV("audio/mio-closemenu.wv");
		m_aMenuSamples[2] = Sound()->LoadWV("audio/mio-error.wv");
		m_aGuiClickSamples[0] = Sound()->LoadWV("audio/mio-ui-left.wv");
		m_aGuiClickSamples[1] = Sound()->LoadWV("audio/mio-ui-right.wv");
	}
	UpdateChannels();
	ClearQueue();

	// load sounds
	if(g_Config.m_ClThreadsoundloading)
	{
		m_pSoundJob = std::make_shared<CSoundLoading>(GameClient(), false);
		GameClient()->Engine()->AddJob(m_pSoundJob);
		m_WaitForSoundJob = true;
		GameClient()->m_Menus.RenderLoading("Loading Mio Client", Localize("Loading sound files"), 0);
	}
	else
	{
		CSoundLoading(GameClient(), true).Run();
		m_WaitForSoundJob = false;
	}
}

void CSounds::OnReset()
{
    m_LastOtherKillSound = 0;
    for(auto &Voice : m_aKillVoices) Voice = {};
	if(Client()->State() >= IClient::STATE_ONLINE)
	{
		Sound()->StopAll();
		ClearQueue();
	}
}

void CSounds::OnStateChange(int NewState, int OldState)
{
	if(NewState == IClient::STATE_ONLINE || NewState == IClient::STATE_DEMOPLAYBACK)
		OnReset();
}

void CSounds::OnRender()
{
	// check for sound initialisation
	if(m_WaitForSoundJob)
	{
		if(m_pSoundJob->State() == IJob::STATE_DONE)
			m_WaitForSoundJob = false;
		else
			return;
	}

	Sound()->SetListenerPosition(GameClient()->m_Camera.m_Center);
	UpdateChannels();

	// play sound from queue
	if(m_QueuePos > 0)
	{
		int64_t Now = time();
		if(m_QueueWaitTime <= Now)
		{
			Play(m_aQueue[0].m_Channel, m_aQueue[0].m_SetId, 1.0f);
			m_QueueWaitTime = Now + time_freq() * 3 / 10; // wait 300ms before playing the next one
			if(--m_QueuePos > 0)
				mem_move(m_aQueue, m_aQueue + 1, m_QueuePos * sizeof(CQueueEntry));
		}
	}
}

void CSounds::ClearQueue()
{
	mem_zero(m_aQueue, sizeof(m_aQueue));
	m_QueuePos = 0;
	m_QueueWaitTime = time();
}

void CSounds::Enqueue(int Channel, int SetId)
{
	if(GameClient()->m_SuppressEvents)
		return;
	if(m_QueuePos >= QUEUE_SIZE)
		return;
	if(Channel != CHN_MUSIC && g_Config.m_ClEditor)
		return;

	m_aQueue[m_QueuePos].m_Channel = Channel;
	m_aQueue[m_QueuePos++].m_SetId = SetId;
}

void CSounds::PlayAndRecord(int Channel, int SetId, float Volume, vec2 Position)
{
	// TODO: Volume and position are currently not recorded for sounds played with this function
	// TODO: This also causes desync sounds during demo playback of demos recorded on high ping servers:
	//       https://github.com/ddnet/ddnet/issues/1282
	CNetMsg_Sv_SoundGlobal Msg;
	Msg.m_SoundId = SetId;
	Client()->SendPackMsgActive(&Msg, MSGFLAG_NOSEND | MSGFLAG_RECORD);

	PlayAt(Channel, SetId, Volume, Position);
}

void CSounds::Play(int Channel, int SetId, float Volume)
{
	PlaySample(Channel, GetSampleId(SetId), 0, Volume);
}

void CSounds::PlayAt(int Channel, int SetId, float Volume, vec2 Position)
{
    const int Choice=g_Config.m_ClMioKillEffectSound-1;
    if(Channel==CHN_WORLD && SetId==SOUND_PLAYER_SPAWN && g_Config.m_ClMioKillEffects &&
        Choice>=0 && Choice<6 && m_aKillSamples[Choice]>=0)
    {
        // Spawn events carry a position, not a client ID. Read the current raw
        // snapshot: ProcessEvents runs before the parsed m_Snap is populated.
        int LocalId=GameClient()->m_aLocalIds[g_Config.m_ClDummy];
        int Nearest=-1;
        float Best=64.f;
        const CNetObj_Character *pLocal=nullptr;
        for(int Id=0;Id<MAX_CLIENTS;++Id)
        {
            const auto *pInfo=static_cast<const CNetObj_PlayerInfo *>(Client()->SnapFindItem(IClient::SNAP_CURRENT,NETOBJTYPE_PLAYERINFO,Id));
            if(pInfo && pInfo->m_Local) LocalId=Id;
            const auto *pCharacter=static_cast<const CNetObj_Character *>(Client()->SnapFindItem(IClient::SNAP_CURRENT,NETOBJTYPE_CHARACTER,Id));
            if(!pCharacter) continue;
            const float Dist=distance(Position,vec2(pCharacter->m_X,pCharacter->m_Y));
            if(Dist<Best || (Dist==Best && Id==LocalId)) { Best=Dist; Nearest=Id; }
        }
        if(LocalId>=0)
            pLocal=static_cast<const CNetObj_Character *>(Client()->SnapFindItem(IClient::SNAP_CURRENT,NETOBJTYPE_CHARACTER,LocalId));
        const bool Self=LocalId>=0 && Nearest==LocalId;
        const vec2 Listener=pLocal?vec2(pLocal->m_X,pLocal->m_Y):GameClient()->m_Camera.m_Center;
        if((Self && g_Config.m_ClMioKillSelf) ||
            (!Self && g_Config.m_ClMioKillPlayers && distance(Position,Listener)<=g_Config.m_ClMioKillRange))
        {
            if(Volume>0.f) PlayKillEffect(Position,Self);
            // Cooldown/voice limits suppress this request without falling back
            // to the original spawn sound or interrupting an existing voice.
            return;
        }
    }
	PlaySampleAt(Channel, GetSampleId(SetId), 0, Volume, Position);
}

void CSounds::Stop(int SetId)
{
	if(m_WaitForSoundJob || SetId < 0 || SetId >= g_pData->m_NumSounds)
		return;

	const CDataSoundset *pSet = &g_pData->m_aSounds[SetId];
	for(int i = 0; i < pSet->m_NumSounds; i++)
		if(pSet->m_aSounds[i].m_Id != -1)
			Sound()->Stop(pSet->m_aSounds[i].m_Id);
}

bool CSounds::IsPlaying(int SetId)
{
	if(m_WaitForSoundJob || SetId < 0 || SetId >= g_pData->m_NumSounds)
		return false;

	const CDataSoundset *pSet = &g_pData->m_aSounds[SetId];
	for(int i = 0; i < pSet->m_NumSounds; i++)
		if(pSet->m_aSounds[i].m_Id != -1 && Sound()->IsPlaying(pSet->m_aSounds[i].m_Id))
			return true;
	return false;
}

ISound::CVoiceHandle CSounds::PlaySample(int Channel, int SampleId, int Flags, float Volume)
{
	if(GameClient()->m_SuppressEvents || (Channel == CHN_MUSIC && !g_Config.m_SndMusic) || SampleId == -1)
		return ISound::CVoiceHandle();

	if(Channel == CHN_MUSIC)
		Flags |= ISound::FLAG_LOOP;

	return Sound()->Play(Channel, SampleId, Flags, Volume);
}

ISound::CVoiceHandle CSounds::PlaySampleAt(int Channel, int SampleId, int Flags, float Volume, vec2 Position)
{
	if(GameClient()->m_SuppressEvents || (Channel == CHN_MUSIC && !g_Config.m_SndMusic) || SampleId == -1)
		return ISound::CVoiceHandle();

	if(Channel == CHN_MUSIC)
		Flags |= ISound::FLAG_LOOP;

	return Sound()->PlayAt(Channel, SampleId, Flags, Volume, Position);
}
