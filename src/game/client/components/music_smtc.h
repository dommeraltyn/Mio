/* (c) Magnus Auvinen. See licence.txt in the root of the distribution for more information. */
/* If you are missing that file, acquire a complete release at teeworlds.com.                */
#ifndef GAME_CLIENT_COMPONENTS_MUSIC_SMTC_H
#define GAME_CLIENT_COMPONENTS_MUSIC_SMTC_H

#include <game/client/component.h>

#include <atomic>
#include <mutex>
#include <string>
#include <memory>
#include "music_lyrics.h"
#include "music_widget.h"

class CHttpRequest;

class CMusicSMTC : public CComponent
{
public:
	struct STrackInfo
	{
		bool m_Available = false;
		bool m_Playing = false;
		std::string m_Title;
		std::string m_Artist;
		std::string m_Album;
		std::string m_TrackId;
		bool m_HasPosition = false;
        bool m_CanSeek = false;
        std::string m_PlayerId;
		double m_Position = 0;
		double m_Duration = 0;
		double m_Rate = 1;
		int64_t m_UpdatedAt = 0;
	};

	CMusicSMTC();
	~CMusicSMTC() override;

	int Sizeof() const override { return sizeof(*this); }
	void OnInit() override;
	void OnShutdown() override;
	void OnReset() override { m_WorldWords.Clear(); m_HudAnimation={}; m_MenuAnimation={}; }
	void OnUpdate() override;
	void OnRender() override;
    void RenderHudWidget(float X, float Y, float Scale, float Alpha, float BackgroundOpacity = 1.f, int TextColor = -1, int BackgroundColor = -1, bool Interactive = false);
	const char *LyricsStatus() const { return m_pLyricsStatus; }

	STrackInfo GetTrackInfo() const;

	void TogglePlayPause();
	void Next();
	void Previous();
    void Seek(double Seconds);

private:
	class CWorker;
    MusicWidget::SAnimation m_HudAnimation,m_MenuAnimation;
	std::shared_ptr<CHttpRequest> m_pLyricsRequest;
	std::string m_LyricsKey;
	std::vector<MusicLyrics::SWord> m_vWords;
	MusicLyrics::CWorldWords m_WorldWords;
	const char *m_pLyricsStatus = "Lyrics disabled";
	int64_t m_LyricsRetryAt = 0;
	int m_LyricsLookupStage = 0;
	int m_LyricsRetries = 0;

	static void ThreadMain(void *pUser);

	void StartWorker();
	void StopWorker();

	mutable std::mutex m_Mutex;
	STrackInfo m_TrackInfo;

	std::atomic_bool m_StopRequested{false};
	std::atomic_bool m_WorkerRunning{false};
	void *m_pThread = nullptr;
	void *m_pWorker = nullptr;
};

#endif // GAME_CLIENT_COMPONENTS_MUSIC_SMTC_H
