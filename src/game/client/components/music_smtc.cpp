/* (c) Magnus Auvinen. See licence.txt in the root of the distribution for more information. */
/* If you are missing that file, acquire a complete release at teeworlds.com.                */

#include "music_smtc.h"
#include "music_lookup.h"
#include "music_http.h"

#include <base/system.h>
#include <base/thread.h>

#include <engine/client.h>
#include <engine/console.h>
#include <engine/graphics.h>
#include <engine/input.h>
#include <engine/keys.h>
#include <game/client/ui.h>
#include <engine/textrender.h>
#include <engine/shared/config.h>
#include <engine/shared/http.h>
#include <engine/external/json-parser/json.h>
#include <game/client/gameclient.h>
#include <game/client/zz_mio.h>
#include <game/version.h>

#include <algorithm>
#include <chrono>
#include <thread>

#if defined(CONF_FAMILY_WINDOWS)

#include <base/windows.h>

#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>

#include <winrt/Windows.Foundation.h>
#include <winrt/Windows.Media.Control.h>

using namespace winrt;
using namespace winrt::Windows::Foundation;
using namespace winrt::Windows::Media::Control;

namespace
{
	enum class ECommand : int
	{
		NONE = 0,
		TOGGLE_PLAY_PAUSE,
		NEXT,
		PREV,
	};

	static void SetIfDifferent(std::string &Dst, const std::string &Src)
	{
		if(Dst != Src)
			Dst = Src;
	}

	static std::string Utf8FromHString(const winrt::hstring &Str)
	{
		auto Opt = windows_wide_to_utf8(Str.c_str());
		return Opt.value_or("");
	}
}

class CMusicSMTC::CWorker
{
public:
	CMusicSMTC *m_pSelf;
	std::atomic_int m_PendingCmd{(int)ECommand::NONE};
    MusicWidget::CSeekRequest m_Seek;

	CWorker(CMusicSMTC *pSelf) : m_pSelf(pSelf) {}

	void Run()
	{
		// thread_init initializes COM, but we also need WinRT apartment.
		try
		{
			winrt::init_apartment(winrt::apartment_type::multi_threaded);
		}
		catch(...)
		{
			UpdateUnavailable();
			dbg_msg("music", "Windows media service initialization failed; music widget disabled");
			return;
		}
		// Balance successful initialization even if a later WinRT call throws.
		struct CApartmentGuard
		{
			~CApartmentGuard() { winrt::uninit_apartment(); }
		} ApartmentGuard;

		GlobalSystemMediaTransportControlsSessionManager Manager{nullptr};
		GlobalSystemMediaTransportControlsSession Session{nullptr};

		while(!m_pSelf->m_StopRequested.load())
		{
			// Ensure manager
			if(!Manager)
			{
				try
				{
					Manager = GlobalSystemMediaTransportControlsSessionManager::RequestAsync().get();
				}
				catch(...)
				{
					UpdateUnavailable();
					std::this_thread::sleep_for(std::chrono::milliseconds(1000));
					continue;
				}
			}

			// Refresh current session (might change when user changes active player)
			try
			{
				Session = Manager.GetCurrentSession();
			}
			catch(...)
			{
				Session = nullptr;
			}

			// Execute pending command on the current session
			const ECommand Cmd = (ECommand)m_PendingCmd.exchange((int)ECommand::NONE);
			if(Cmd != ECommand::NONE)
			{
				TryExecute(Session, Cmd);
			}

			// Poll info
			Poll(Session);
            const auto Track=m_pSelf->GetTrackInfo();
            const auto Seek=m_Seek.Take(MusicWidget::TrackKey(Track));
            if(Seek && Session && Track.m_CanSeek)
            {
                try { Session.TryChangePlaybackPositionAsync(Session.GetTimelineProperties().StartTime().count()+static_cast<int64_t>(std::clamp(*Seek,0.0,Track.m_Duration)*10000000.0)).get(); }
                catch(...) {}
            }

			std::this_thread::sleep_for(std::chrono::milliseconds(300));
		}
	}

private:
	void UpdateUnavailable()
	{
		std::scoped_lock Lock(m_pSelf->m_Mutex);
		m_pSelf->m_TrackInfo = {};
		m_pSelf->m_TrackInfo.m_Available = false;
		m_pSelf->m_TrackInfo.m_Playing = false;
	}

	void TryExecute(const GlobalSystemMediaTransportControlsSession &Session, ECommand Cmd)
	{
		if(!Session)
			return;
		try
		{
			switch(Cmd)
			{
			case ECommand::TOGGLE_PLAY_PAUSE:
				Session.TryTogglePlayPauseAsync().get();
				break;
			case ECommand::NEXT:
				Session.TrySkipNextAsync().get();
				break;
			case ECommand::PREV:
				Session.TrySkipPreviousAsync().get();
				break;
			default:
				break;
			}
		}
		catch(...)
		{
			// ignore
		}
	}

	void Poll(const GlobalSystemMediaTransportControlsSession &Session)
	{
		if(!Session)
		{
			UpdateUnavailable();
			return;
		}

		bool Playing = false, CanSeek=false;
		try
		{
			auto PlaybackInfo = Session.GetPlaybackInfo();
			if(PlaybackInfo)
			{
				CanSeek=PlaybackInfo.Controls().IsPlaybackPositionEnabled();
				const auto Status = PlaybackInfo.PlaybackStatus();
				Playing = Status == GlobalSystemMediaTransportControlsSessionPlaybackStatus::Playing;
			}
		}
		catch(...)
		{
			// keep default
		}

		std::string Title;
		std::string Artist;
		std::string Album,PlayerId;
		double Position = 0, Duration = 0;
		bool HasPosition = false;
		try
		{
			auto Props = Session.TryGetMediaPropertiesAsync().get();
			Title = Utf8FromHString(Props.Title());
			Artist = Utf8FromHString(Props.Artist());
			Album = Utf8FromHString(Props.AlbumTitle());
            PlayerId=Utf8FromHString(Session.SourceAppUserModelId());
			const auto Timeline = Session.GetTimelineProperties();
			Position = std::chrono::duration<double>(Timeline.Position()-Timeline.StartTime()).count();
			Duration = std::chrono::duration<double>(Timeline.EndTime() - Timeline.StartTime()).count();
			HasPosition = true;
		}
		catch(...)
		{
			// ignore
		}

		{
			std::scoped_lock Lock(m_pSelf->m_Mutex);
			m_pSelf->m_TrackInfo.m_Available = true;
			m_pSelf->m_TrackInfo.m_Playing = Playing;
			SetIfDifferent(m_pSelf->m_TrackInfo.m_Title, Title);
			SetIfDifferent(m_pSelf->m_TrackInfo.m_Artist, Artist);
			m_pSelf->m_TrackInfo.m_Album = Album;
			m_pSelf->m_TrackInfo.m_Position = Position;
			m_pSelf->m_TrackInfo.m_Duration = Duration;
			m_pSelf->m_TrackInfo.m_HasPosition = HasPosition;
            m_pSelf->m_TrackInfo.m_CanSeek=CanSeek && HasPosition && Duration>0;
            m_pSelf->m_TrackInfo.m_PlayerId=PlayerId;
			m_pSelf->m_TrackInfo.m_UpdatedAt = time_get();
		}
	}
};

#elif defined(CONF_MIO_MPRIS)
#include "music_mpris.h"

#endif

CMusicSMTC::CMusicSMTC() = default;
CMusicSMTC::~CMusicSMTC() { StopWorker(); }

void CMusicSMTC::OnInit()
{
	StartWorker();
}

void CMusicSMTC::OnShutdown()
{
	if(m_pLyricsRequest) m_pLyricsRequest->Abort();
	m_pLyricsRequest.reset();
	StopWorker();
}

void CMusicSMTC::OnUpdate()
{
	if(!g_Config.m_ClMioMusicLyrics)
	{
		if(m_pLyricsRequest) m_pLyricsRequest->Abort();
		m_pLyricsRequest.reset();
		m_LyricsKey.clear();
		m_vWords.clear();
		m_WorldWords.Clear();
		m_pLyricsStatus = "Lyrics disabled";
		return;
	}
	const auto Track = GetTrackInfo();
	if(!Track.m_Available || Track.m_Title.empty() || Track.m_Artist.empty())
	{
		if(m_pLyricsRequest) m_pLyricsRequest->Abort();
		m_pLyricsRequest.reset();
		m_LyricsKey.clear();
		m_vWords.clear();
		m_WorldWords.Clear();
		m_pLyricsStatus = "Waiting for a music player";
		return;
	}
	const std::string Key = Track.m_Title + "\n" + Track.m_Artist + "\n" + Track.m_Album + "\n" + Track.m_TrackId;
	if(Key != m_LyricsKey)
	{
		if(m_pLyricsRequest) m_pLyricsRequest->Abort();
		m_pLyricsRequest.reset();
		m_vWords.clear();
		m_WorldWords.Clear();
		m_LyricsKey = Key;
		m_LyricsRetryAt = 0;
		m_LyricsLookupStage = 0;
		m_LyricsRetries = 0;
	}
	if(m_pLyricsRequest && m_pLyricsRequest->Done())
	{
		const auto Response = MusicHttp::Response(*m_pLyricsRequest);
		const int Status = Response.m_Status;
		const int64_t RetryAfter = Response.m_RetryAfter;
		const bool Temporary = Response.m_Temporary;
		if(Status == 200)
		{
			json_value *pJson = m_pLyricsRequest->ResultJson();
			if(pJson)
			{
				const json_value *pRecord = pJson;
				if(pJson->type == json_array)
				{
					pRecord = nullptr;
					int Best = -1;
					for(unsigned i = 0; i < pJson->u.array.length; ++i)
					{
						const auto &Candidate = (*pJson)[i];
						if(Candidate["syncedLyrics"].type != json_string || Candidate["trackName"].type != json_string || Candidate["artistName"].type != json_string) continue;
						const double Duration = Candidate["duration"].type == json_integer ? (double)(json_int_t)Candidate["duration"] : (double)Candidate["duration"];
						const auto Lower = [](const std::string &Text) {
							std::string Result(Text.size() * 2 + 1, '\0');
							str_utf8_tolower(Text.c_str(), Result.data(), Result.size());
							Result.resize(str_length(Result.c_str()));
							return Result;
						};
						const int Score = MusicLookup::Match(Lower(Track.m_Title), Lower(Track.m_Artist), Track.m_Duration, Lower((const char *)Candidate["trackName"]), Lower((const char *)Candidate["artistName"]), Duration);
						if(Score > Best) { Best = Score; pRecord = &Candidate; }
					}
				}
				if(pRecord && (*pRecord)["syncedLyrics"].type == json_string)
					m_vWords = MusicLyrics::Parse((const char *)(*pRecord)["syncedLyrics"], Track.m_Duration);
				json_value_free(pJson);
			}
		}
		m_pLyricsRequest.reset();
		if(!m_vWords.empty())
		{
			m_pLyricsStatus = "Lyrics ready (line timing estimated)";
			m_LyricsRetryAt = -1;
		}
		else if(m_LyricsLookupStage < 2 && Status != 429)
		{
			// Exact signature may fail on remasters, album editions, and a busy /get.
			++m_LyricsLookupStage;
			m_LyricsRetryAt = time_get() + std::max<int64_t>(time_freq() / 2, RetryAfter * time_freq());
			m_pLyricsStatus = "Searching for synced lyrics...";
		}
		else if(Temporary && m_LyricsRetries < 4)
		{
			++m_LyricsRetries;
			m_LyricsRetryAt = time_get() + std::max<int64_t>(30 << (m_LyricsRetries - 1), RetryAfter) * time_freq();
			m_pLyricsStatus = "Lyrics service unavailable; retry scheduled";
		}
		else
		{
			m_pLyricsStatus = Temporary ? "Lyrics service unavailable" : "No matching synced lyrics found";
			m_LyricsRetryAt = -1;
		}
		char aMessage[160];
		str_format(aMessage, sizeof(aMessage), "lookup=%d HTTP=%d words=%d status=%s", m_LyricsLookupStage, Status, (int)m_vWords.size(), m_pLyricsStatus);
		Console()->Print(IConsole::OUTPUT_LEVEL_DEBUG, "music/lyrics", aMessage);
	}
	if(!m_pLyricsRequest && m_vWords.empty() && m_LyricsRetryAt >= 0 && time_get() >= m_LyricsRetryAt)
	{
		char aTitle[768], aArtist[768], aAlbum[768];
		const std::string Title = m_LyricsLookupStage >= 2 ? MusicLookup::SearchTitle(Track.m_Title) : Track.m_Title;
		const std::string Artist = m_LyricsLookupStage >= 2 ? Track.m_Artist.substr(0, Track.m_Artist.find(", ")) : Track.m_Artist;
		EscapeUrl(aTitle, Title.c_str());
		EscapeUrl(aArtist, Artist.c_str());
		EscapeUrl(aAlbum, Track.m_Album.c_str());
		std::string Url = m_LyricsLookupStage == 0 ? "https://lrclib.net/api/get?track_name=" : "https://lrclib.net/api/search?track_name=";
		Url += std::string(aTitle) + "&artist_name=" + aArtist;
		if(Title.size() > 250 || Artist.size() > 250 || Url.size() >= 1900)
		{
			m_pLyricsStatus = "Track name is too long for lyrics lookup";
			m_LyricsRetryAt = -1;
			return;
		}
		if(m_LyricsLookupStage == 0)
		{
			if(Track.m_Duration >= 1 && Track.m_Duration <= 3600)
				Url += "&duration=" + std::to_string((int)std::round(Track.m_Duration));
			if(Url.size() + str_length(aAlbum) + 13 < 2048 && !Track.m_Album.empty())
				Url += std::string("&album_name=") + aAlbum;
		}
		m_pLyricsRequest = HttpGet(Url.c_str());
		// HTTP errors still carry useful status and Retry-After headers.
		// Transport failures remain ERROR and have no readable result.
		m_pLyricsRequest->FailOnErrorStatus(false);
		m_pLyricsRequest->Header("Lrclib-Client: MioClient/" UI_CLIENT_RELEASE_VERSION " (DDNet-based desktop client; https://ddnet.org)");
		m_pLyricsRequest->Timeout(CTimeout{4000, 12000, 0, 0});
		m_pLyricsRequest->MaxResponseSize(2 * 1024 * 1024);
		m_pLyricsRequest->LogProgress(HTTPLOG::NONE);
		Http()->Run(m_pLyricsRequest);
		m_pLyricsStatus = m_LyricsLookupStage ? "Searching for synced lyrics..." : "Loading synced lyrics...";
	}
}

CMusicSMTC::STrackInfo CMusicSMTC::GetTrackInfo() const
{
	std::scoped_lock Lock(m_Mutex);
	STrackInfo Track = m_TrackInfo;
	if(Track.m_Playing && Track.m_HasPosition && Track.m_UpdatedAt)
		Track.m_Position += std::clamp((time_get() - Track.m_UpdatedAt) / (double)time_freq(), 0.0, 1.0) * Track.m_Rate;
	if(Track.m_Duration > 0) Track.m_Position = std::min(Track.m_Position, Track.m_Duration);
	return Track;
}

#if defined(CONF_FAMILY_WINDOWS) || defined(CONF_MIO_MPRIS)
void CMusicSMTC::TogglePlayPause()
{
	if(!m_pWorker)
		return;
	((CWorker *)m_pWorker)->m_PendingCmd.store((int)ECommand::TOGGLE_PLAY_PAUSE);
}

void CMusicSMTC::Next()
{
	if(!m_pWorker)
		return;
	((CWorker *)m_pWorker)->m_PendingCmd.store((int)ECommand::NEXT);
}

void CMusicSMTC::Previous()
{
	if(!m_pWorker)
		return;
	((CWorker *)m_pWorker)->m_PendingCmd.store((int)ECommand::PREV);
}

void CMusicSMTC::Seek(double Seconds)
{
    if(!m_pWorker || !std::isfinite(Seconds)) return;
    const auto Track=GetTrackInfo();
    if(!Track.m_Available || !Track.m_CanSeek || Track.m_Duration<=0) return;
    static_cast<CWorker *>(m_pWorker)->m_Seek.Queue(MusicWidget::TrackKey(Track),std::clamp(Seconds,0.0,Track.m_Duration));
}

void CMusicSMTC::StartWorker()
{
	if(m_WorkerRunning.exchange(true))
		return;
	m_StopRequested.store(false);
	#if defined(CONF_MIO_MPRIS)
	dbus_threads_init_default();
#endif
	m_pWorker = new CWorker(this);
	m_pThread = thread_init(CMusicSMTC::ThreadMain, m_pWorker, "smtc");
}

void CMusicSMTC::StopWorker()
{
	m_StopRequested.store(true);
	if(m_pThread)
	{
		thread_wait(m_pThread);
		m_pThread = nullptr;
	}
	if(m_pWorker)
	{
		delete (CWorker *)m_pWorker;
		m_pWorker = nullptr;
	}
	m_WorkerRunning.store(false);
}

void CMusicSMTC::ThreadMain(void *pUser)
{
	CWorker *pWorker = (CWorker *)pUser;
	try
	{
		pWorker->Run();
	}
	catch(...)
	{
		// An optional media integration must never terminate the game.
		dbg_msg("music", "Media worker failed; music widget disabled");
#if defined(CONF_FAMILY_WINDOWS)
		std::scoped_lock Lock(pWorker->m_pSelf->m_Mutex);
		pWorker->m_pSelf->m_TrackInfo = {};
#endif
	}
}

#else
void CMusicSMTC::TogglePlayPause() {}
void CMusicSMTC::Next() {}
void CMusicSMTC::Previous() {}
void CMusicSMTC::Seek(double) {}
void CMusicSMTC::StartWorker() {}
void CMusicSMTC::StopWorker() {}
void CMusicSMTC::ThreadMain(void *) {}
#endif

void CMusicSMTC::OnRender()
{
	// Mio: no music player during game (user request) — the in-world
	// lyrics overlay stays off entirely.
	const bool MioMusicLyricsDisabled = true;
	if(MioMusicLyricsDisabled || Client()->State() != IClient::STATE_ONLINE || GameClient()->m_Menus.IsActive() ||
		g_Config.m_ClZzClickGui || g_Config.m_ClZzHudEditorActive || !g_Config.m_ClShowhud)
	{
		if(Client()->State() != IClient::STATE_ONLINE) m_WorldWords.Clear();
		return;
	}
	const auto Track = GetTrackInfo();
	if(!Track.m_Available) return;
	float Old[4];
	Graphics()->GetScreen(&Old[0], &Old[1], &Old[2], &Old[3]);
	const auto Palette = GetZZThemePalette(g_Config.m_ClZzTheme, color_cast<ColorRGBA>(ColorHSLA(g_Config.m_UiColor, true)));
	if(g_Config.m_ClMioMusicLyrics && Track.m_Playing && Track.m_HasPosition && GameClient()->m_Snap.m_pLocalCharacter && !GameClient()->m_Snap.m_SpecInfo.m_Active)
	{
		const double Position = Track.m_Position + g_Config.m_ClMioLyricsOffset / 1000.0;
		const vec2 Spawn = GameClient()->m_LocalCharacterPos + vec2(0, g_Config.m_ClMioLyricsHeight / 3.f);
		m_WorldWords.Update(m_vWords, Position, Spawn.x, Spawn.y);
		float View[4];
        Graphics()->MapScreenToWorld(GameClient()->m_Camera.m_Center.x, GameClient()->m_Camera.m_Center.y, 100, 100, 100, 0, 0, Graphics()->WorldAspect(), GameClient()->m_Camera.m_Zoom, View);
        Graphics()->MapScreen(View[0], View[1], View[2], View[3]);
		const float Font = g_Config.m_ClMioLyricsSize;
		const auto Color = color_cast<ColorRGBA>(ColorHSLA(g_Config.m_ClMioLyricsColor));
		TextRender()->SetRenderFlags(ETextRenderFlags::TEXT_RENDER_FLAG_NO_PIXEL_ALIGNMENT);
		for(const auto &Word : m_WorldWords.m_vStamps)
		{
			const float Alpha = Word.Alpha(Position);
			TextRender()->TextOutlineColor(ColorRGBA(0, 0, 0, .8f * Alpha));
			TextRender()->TextColor(Color.WithAlpha(Alpha));
			TextRender()->Text(Word.m_X - TextRender()->TextWidth(Font, Word.m_Text.c_str()) / 2, Word.m_Y, Font, Word.m_Text.c_str());
		}
		TextRender()->SetRenderFlags(0);
		TextRender()->TextOutlineColor(TextRender()->DefaultTextOutlineColor());
	}
	else if(!GameClient()->m_Snap.m_pLocalCharacter || GameClient()->m_Snap.m_SpecInfo.m_Active)
		m_WorldWords.Clear();
	TextRender()->TextColor(TextRender()->DefaultTextColor());
	Graphics()->MapScreen(Old[0], Old[1], Old[2], Old[3]);
}

void CMusicSMTC::RenderHudWidget(float TargetX, float TargetY, float Scale, float Alpha, float BackgroundOpacity, int TextColor, int BackgroundColor, bool Interactive)
{
    const auto Track=GetTrackInfo();
    auto &Anim=Interactive?m_MenuAnimation:m_HudAnimation;
    const float Dt=std::clamp(Client()->RenderFrameTime(),0.f,.1f);
    const bool Animate=g_Config.m_ClZzClickGuiAnimations!=0;
    const float RawProgress=Track.m_Duration>0?std::clamp(float(Track.m_Position/Track.m_Duration),0.f,1.f):0.f;
    Anim.Update(MusicWidget::TrackKey(Track),Track.m_Available?(Track.m_Title.empty()?"Untitled track":Track.m_Title):"Nothing playing",
        Track.m_Available?Track.m_Artist:"Open your music app to start",RawProgress,Track.m_Playing,Dt,Animate);
    Scale=std::clamp(Scale,.5f,3.f);Alpha=std::clamp(Alpha,0.f,1.f);
    constexpr float W=MusicWidget::Width;
    const float H=MusicWidget::Height(g_Config.m_ClMioMusicLyrics);
    float Old[4];Graphics()->GetScreen(&Old[0],&Old[1],&Old[2],&Old[3]);
    const auto OldText=TextRender()->GetTextColor(),OldOutline=TextRender()->GetTextOutlineColor();
    const unsigned OldFlags=TextRender()->GetRenderFlags();
    Graphics()->MapScreen((Old[0]-TargetX)/Scale,(Old[1]-TargetY)/Scale,(Old[2]-TargetX)/Scale,(Old[3]-TargetY)/Scale);
    const auto Rect=[&](float X,float Y,float Width,float Height) { return CUIRect{TargetX+X*Scale,TargetY+Y*Scale,Width*Scale,Height*Scale}; };
    const CUIRect Card=Rect(0,0,W,H);
    const bool Hover=Interactive && Ui()->MouseHovered(&Card);
    const auto Follow=[&](float Current,float Target,float Speed=14.f) { return Animate?MusicWidget::Approach(Current,Target,Dt,Speed):Target; };
    Anim.m_CardHover=Follow(Anim.m_CardHover,Hover?1.f:0.f);
    auto Palette=GetZZThemePalette(g_Config.m_ClZzTheme,color_cast<ColorRGBA>(ColorHSLA(g_Config.m_UiColor,true)));
    if(g_Config.m_ClMioGuiCustom)
    {
        Palette.m_Accent=color_cast<ColorRGBA>(ColorHSLA(g_Config.m_ClMioGuiAccent));
        Palette.m_AccentAlt=ZZThemeLerp(Palette.m_Accent,ColorRGBA(1,1,1,1),.3f);
        Palette.m_Panel=color_cast<ColorRGBA>(ColorHSLA(g_Config.m_ClMioGuiPanel));
        Palette.m_Text=color_cast<ColorRGBA>(ColorHSLA(g_Config.m_ClMioGuiText));
    }
    const auto Custom=[&](int Packed,ColorRGBA Theme) {
        if(Packed==-2) return color_cast<ColorRGBA>(ColorHSLA(fmodf(LocalTime()*.15f,1.f),.85f,.65f));
        return Packed==-1?Theme:color_cast<ColorRGBA>(ColorHSLA(Packed));
    };
    const auto Ink=Custom(TextColor,Palette.m_Text);
    const auto Muted=ZZThemeLerp(Ink,Palette.m_Panel,.40f);
    const auto Accent=Palette.m_Accent;
    const auto Light=Palette.m_AccentAlt;
    const auto Surface=Custom(BackgroundColor,ZZThemeLerp(Palette.m_Panel,ColorRGBA(.018f,.020f,.035f,1),.55f));
    const float Bg=std::clamp(BackgroundOpacity,0.f,1.f)*Alpha;
    Graphics()->TextureClear();
    Graphics()->DrawRect(-2,3,W+4,H+3,ColorRGBA(0,0,0,.20f*Bg),IGraphics::CORNER_ALL,15);
    Graphics()->DrawRect(-1,-1,W+2,H+2,Accent.WithAlpha((.20f+.17f*Anim.m_CardHover)*Bg),IGraphics::CORNER_ALL,14);
    Graphics()->DrawRect(0,0,W,H,Surface.WithAlpha(.96f*Bg),IGraphics::CORNER_ALL,13);
    Graphics()->DrawRect4(1,1,W-2,46,Accent.WithAlpha(.09f*Bg),Light.WithAlpha(.04f*Bg),ColorRGBA(0,0,0,0),ColorRGBA(0,0,0,0),IGraphics::CORNER_T,12);
    const auto Circle=[&](vec2 Pos,float Radius,ColorRGBA Color) {
        Graphics()->QuadsBegin();Graphics()->SetColor(Color);Graphics()->DrawCircle(Pos.x,Pos.y,Radius,48);Graphics()->QuadsEnd();
    };
    const auto Triangle=[&](vec2 A,vec2 B,vec2 C,ColorRGBA Color) {
        Graphics()->QuadsBegin();Graphics()->SetColor(Color);IGraphics::CFreeformItem Q(A,B,C,C);Graphics()->QuadsDrawFreeform(&Q,1);Graphics()->QuadsEnd();
    };
    const auto Ring=[&](vec2 Pos,float Radius,float Width,ColorRGBA Color) {
        Graphics()->QuadsBegin();Graphics()->SetColor(Color);
        for(int i=0;i<64;++i) {
            const vec2 A=direction(i*2.f*pi/64.f),B=direction((i+1)*2.f*pi/64.f);
            IGraphics::CFreeformItem Q(Pos+A*(Radius-Width),Pos+B*(Radius-Width),Pos+A*Radius,Pos+B*Radius);Graphics()->QuadsDrawFreeform(&Q,1);
        }
        Graphics()->QuadsEnd();
    };
    // Procedural record artwork rotates with playback and eases to rest on pause.
    const CUIRect Artwork=Rect(12,10,60,60);
    const bool ArtHover=Interactive && Ui()->MouseHovered(&Artwork);
    if(Interactive && Track.m_Available && Ui()->DoButtonLogic(&Anim.m_Time,0,&Artwork,BUTTONFLAG_LEFT)) TogglePlayPause();
    Graphics()->DrawRect(12,10,60,60,Accent.WithAlpha((.13f+(ArtHover?.08f:0.f))*Alpha),IGraphics::CORNER_ALL,12);
    const vec2 Disc(42,40);
    Circle(Disc,24,ColorRGBA(.025f,.026f,.040f,.96f*Alpha));
    for(int i=0;i<4;++i) Ring(Disc,23.f-i*3.4f,.65f,Light.WithAlpha((.12f+i*.015f)*Alpha));
    const vec2 Shine=direction(Anim.m_Rotation-.7f)*22.f;
    Triangle(Disc,Disc+Shine,Disc+direction(Anim.m_Rotation-.2f)*22.f,Accent.WithAlpha(.16f*Alpha));
    Circle(Disc,9,Accent.WithAlpha(.94f*Alpha));
    Circle(Disc,2.2f,Ink.WithAlpha(.9f*Alpha));
    Circle(Disc+direction(Anim.m_Rotation)*5.f,1.2f,Ink.WithAlpha(.6f*Alpha));
    const auto Label=[&](float X,float Y,float Size,float Width,const char *Text,ColorRGBA Color) {
        CTextCursor Cursor;Cursor.SetPosition(vec2(X,Y));Cursor.m_FontSize=Size;Cursor.m_LineWidth=std::max(1.f,Width);
        Cursor.m_Flags=TEXTFLAG_RENDER|TEXTFLAG_DISALLOW_NEWLINE|TEXTFLAG_ELLIPSIS_AT_END;
        TextRender()->TextColor(Color);TextRender()->TextOutlineColor(0,0,0,0);TextRender()->TextEx(&Cursor,Text,-1);
    };
    const float Fade=Anim.m_Age*Anim.m_Age*(3.f-2.f*Anim.m_Age);
    if(Fade<.999f && !Anim.m_OldTitle.empty()) {
        Label(84,14-5*Fade,14,W-100,Anim.m_OldTitle.c_str(),Ink.WithAlpha((1-Fade)*Alpha));
        Label(84,36-5*Fade,10,W-100,Anim.m_OldArtist.c_str(),Muted.WithAlpha((1-Fade)*Alpha));
    }
    Label(84,14+6*(1-Fade),14,W-100,Anim.m_Title.c_str(),Ink.WithAlpha(Fade*Alpha));
    Label(84,36+6*(1-Fade),10,W-100,Anim.m_Artist.empty()?"Unknown artist":Anim.m_Artist.c_str(),Muted.WithAlpha(Fade*Alpha));
    Circle(vec2(87,60),2,Accent.WithAlpha((.45f+.45f*Anim.m_Play)*Alpha));
    Label(94,55,8,145,!Track.m_Available?"WAITING FOR MUSIC":Track.m_Playing?"NOW PLAYING":"PAUSED",Muted.WithAlpha(Alpha));
    for(int i=0;i<7;++i) {
        const float Wave=.5f+.5f*std::sin(Anim.m_Time*(4.4f+i*.33f)+i*.9f);
        const float Bar=3.f+Anim.m_Play*(3.f+Wave*9.f);
        Graphics()->DrawRect(276+i*4,65-Bar,2,Bar,Accent.WithAlpha((.42f+.3f*Anim.m_Play)*Alpha),IGraphics::CORNER_ALL,1);
    }
    const CUIRect SeekArea=Rect(12,73,296,15);
    const bool CanSeek=Interactive && Track.m_Available && Track.m_CanSeek && Track.m_Duration>0;
    const bool SeekHover=CanSeek && Ui()->MouseHovered(&SeekArea);
    Anim.m_SeekHover=Follow(Anim.m_SeekHover,SeekHover || Anim.m_Seeking?1.f:0.f);
    const void *SeekId=&Anim.m_SeekRatio;
    const auto MouseSeekRatio=[&] { return std::clamp((Ui()->MouseX()-TargetX-14.f*Scale)/(292.f*Scale),0.f,1.f); };
    if(Anim.m_Seeking && (!Interactive || Ui()->ActiveItem()!=SeekId)) Anim.m_Seeking=false;
    if(!CanSeek) {
        if(Interactive && Ui()->ActiveItem()==SeekId) Ui()->SetActiveItem(nullptr);
        Anim.m_Seeking=false;
    }
    else
    {
        if(SeekHover) Ui()->SetHotItem(SeekId);
        if(SeekHover && Ui()->MouseButtonClicked(0) && !Ui()->ActiveItem()) { Ui()->SetActiveItem(SeekId);Anim.m_Seeking=true; }
        if(Ui()->ActiveItem()==SeekId && Anim.m_Seeking)
        {
            Anim.m_SeekRatio=MouseSeekRatio();
            if(!Ui()->MouseButton(0)) {
                Seek(Anim.m_SeekRatio*Track.m_Duration);Anim.m_Progress=Anim.m_SeekRatio;
                Anim.m_SeekFeedback=.5f;Anim.m_Seeking=false;Ui()->SetActiveItem(nullptr);
            }
        }
        else if(Ui()->ActiveItem()==SeekId) Ui()->SetActiveItem(nullptr);
    }
    const float Progress=Anim.m_Seeking || Anim.m_SeekFeedback>0?Anim.m_SeekRatio:Anim.m_Progress;
    const float BarHeight=3.f+Anim.m_SeekHover*1.5f;
    Graphics()->DrawRect(14,80-BarHeight*.5f,292,BarHeight,Ink.WithAlpha(.09f*Alpha),IGraphics::CORNER_ALL,BarHeight*.5f);
    if(Progress>0) Graphics()->DrawRect(14,80-BarHeight*.5f,292*Progress,BarHeight,Accent.WithAlpha(.92f*Alpha),IGraphics::CORNER_ALL,BarHeight*.5f);
    Circle(vec2(14+292*Progress,80),2.f+Anim.m_SeekHover*1.5f,Light.WithAlpha((.6f+.4f*Anim.m_SeekHover)*Alpha));
    if(SeekHover || Anim.m_Seeking) {
        char Hint[32];const int Seconds=int(MouseSeekRatio()*Track.m_Duration);
        str_format(Hint,sizeof(Hint),"%d:%02d",Seconds/60,Seconds%60);
        Label(std::clamp((Ui()->MouseX()-TargetX)/Scale-15.f,14.f,270.f),66,8,36,Hint,Ink.WithAlpha(Alpha));
    }
    char Position[32],Duration[32];
    const int Seconds=std::max(0,int((Anim.m_Seeking || Anim.m_SeekFeedback>0)?Progress*Track.m_Duration:Track.m_Position));
    const int Total=std::max(0,int(Track.m_Duration));
    str_format(Position,sizeof(Position),"%d:%02d",Seconds/60,Seconds%60);
    str_format(Duration,sizeof(Duration),"%d:%02d",Total/60,Total%60);
    Label(14,96,9,70,Position,Muted.WithAlpha(Alpha));
    Label(W-14-TextRender()->TextWidth(9,Duration),96,9,70,Duration,Muted.WithAlpha(Alpha));
    for(int i=0;i<3;++i)
    {
        const float Center=126.f+i*34.f,Radius=i==1?12.f:10.f;
        const CUIRect Button=Rect(Center-14,86,28,28);
        const void *Id=&Anim.m_Hover[i];
        const bool Enabled=Interactive && Track.m_Available;
        const bool Over=Enabled && Ui()->MouseHovered(&Button);
        if(!Enabled && Interactive && Ui()->ActiveItem()==Id) Ui()->SetActiveItem(nullptr);
        if(Enabled && Ui()->DoButtonLogic(Id,0,&Button,BUTTONFLAG_LEFT)) {
            if(i==0) Previous();else if(i==1) TogglePlayPause();else Next();
        }
        Anim.m_Hover[i]=Follow(Anim.m_Hover[i],Over?1.f:0.f);
        Anim.m_Press[i]=Follow(Anim.m_Press[i],Enabled && Ui()->ActiveItem()==Id && Ui()->MouseButton(0)?1.f:0.f,24.f);
        const float Factor=1.f+.10f*Anim.m_Hover[i]-.12f*Anim.m_Press[i];
        const float EnabledAlpha=(Track.m_Available?1.f:.35f)*Alpha;
        if(i==1 || Anim.m_Hover[i]>.001f)
            Circle(vec2(Center,100),Radius*Factor,Accent.WithAlpha((i==1?.20f:.10f)*EnabledAlpha+.07f*Anim.m_Hover[i]*EnabledAlpha));
        const auto Color=ZZThemeLerp(Ink,Light,Anim.m_Hover[i]*.55f).WithAlpha(EnabledAlpha);
        if(i==1) {
            Triangle(vec2(Center-3*Factor,100-4.5f*Factor),vec2(Center-3*Factor,100+4.5f*Factor),vec2(Center+4.5f*Factor,100),Color.WithAlpha(EnabledAlpha*(1-Anim.m_Play)));
            Graphics()->DrawRect(Center-4*Factor,100-4.5f*Factor,2.5f*Factor,9*Factor,Color.WithAlpha(EnabledAlpha*Anim.m_Play),IGraphics::CORNER_ALL,.6f);
            Graphics()->DrawRect(Center+1.5f*Factor,100-4.5f*Factor,2.5f*Factor,9*Factor,Color.WithAlpha(EnabledAlpha*Anim.m_Play),IGraphics::CORNER_ALL,.6f);
        }
        else {
            const float Sign=i==0?-1.f:1.f;
            Triangle(vec2(Center+Sign*3*Factor,100),vec2(Center-Sign*3*Factor,100-4*Factor),vec2(Center-Sign*3*Factor,100+4*Factor),Color);
            Graphics()->DrawRect(Center+Sign*5*Factor-1,100-4*Factor,1.6f,8*Factor,Color,IGraphics::CORNER_ALL,.5f);
        }
    }
    if(g_Config.m_ClMioMusicLyrics)
        Label(14,120,8,292,Track.m_Available?m_pLyricsStatus:"Lyrics appear when music starts",Muted.WithAlpha(.8f*Alpha));
    TextRender()->SetRenderFlags(OldFlags);TextRender()->TextColor(OldText);TextRender()->TextOutlineColor(OldOutline);
    Graphics()->SetColor(1,1,1,1);Graphics()->QuadsSetRotation(0);
    Graphics()->MapScreen(Old[0],Old[1],Old[2],Old[3]);
}
