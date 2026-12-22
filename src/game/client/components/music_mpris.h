#ifndef GAME_CLIENT_COMPONENTS_MUSIC_MPRIS_H
#define GAME_CLIENT_COMPONENTS_MUSIC_MPRIS_H


#include <dbus/dbus.h>
#include <algorithm>
#include <cmath>
#include <vector>

namespace
{
enum class ECommand : int { NONE, TOGGLE_PLAY_PAUSE, NEXT, PREV };
}

class CMusicSMTC::CWorker
{
	CMusicSMTC *m_pSelf;
	DBusConnection *m_pBus = nullptr;
	std::string m_Player;

	DBusMessage *Call(const char *pName, const char *pPath, const char *pInterface, const char *pMethod, const char *pArgument = nullptr)
	{
		DBusMessage *pRequest = dbus_message_new_method_call(pName, pPath, pInterface, pMethod);
		if(!pRequest) return nullptr;
		if(pArgument)
			dbus_message_append_args(pRequest, DBUS_TYPE_STRING, &pArgument, DBUS_TYPE_INVALID);
		DBusError Error;
		dbus_error_init(&Error);
		DBusMessage *pReply = dbus_connection_send_with_reply_and_block(m_pBus, pRequest, 200, &Error);
		dbus_message_unref(pRequest);
		dbus_error_free(&Error);
		return pReply;
	}

	static void Metadata(DBusMessageIter &Value, STrackInfo &Track)
	{
		DBusMessageIter Entries;
		dbus_message_iter_recurse(&Value, &Entries);
		while(dbus_message_iter_get_arg_type(&Entries) == DBUS_TYPE_DICT_ENTRY)
		{
			DBusMessageIter Entry, Item;
			dbus_message_iter_recurse(&Entries, &Entry);
			const char *pKey = nullptr;
			dbus_message_iter_get_basic(&Entry, &pKey);
			dbus_message_iter_next(&Entry);
			dbus_message_iter_recurse(&Entry, &Item);
			const int Type = dbus_message_iter_get_arg_type(&Item);
			if(Type == DBUS_TYPE_STRING || Type == DBUS_TYPE_OBJECT_PATH)
			{
				const char *pText = nullptr;
				dbus_message_iter_get_basic(&Item, &pText);
				if(str_comp(pKey, "xesam:title") == 0) Track.m_Title = pText;
				if(str_comp(pKey, "xesam:album") == 0) Track.m_Album = pText;
				if(str_comp(pKey, "mpris:trackid") == 0) Track.m_TrackId = pText;
			}
			else if(Type == DBUS_TYPE_ARRAY && str_comp(pKey, "xesam:artist") == 0)
			{
				DBusMessageIter Artists;
				dbus_message_iter_recurse(&Item, &Artists);
				while(dbus_message_iter_get_arg_type(&Artists) == DBUS_TYPE_STRING)
				{
					const char *pArtist = nullptr;
					dbus_message_iter_get_basic(&Artists, &pArtist);
					if(!Track.m_Artist.empty()) Track.m_Artist += ", ";
					Track.m_Artist += pArtist;
					dbus_message_iter_next(&Artists);
				}
			}
			else if(Type == DBUS_TYPE_INT64 && str_comp(pKey, "mpris:length") == 0)
			{
				dbus_int64_t Length;
				dbus_message_iter_get_basic(&Item, &Length);
				Track.m_Duration = std::max(0.0, Length / 1000000.0);
			}
			dbus_message_iter_next(&Entries);
		}
	}

	bool Poll(const std::string &Player, STrackInfo &Track)
	{
		DBusMessage *pReply = Call(Player.c_str(), "/org/mpris/MediaPlayer2", "org.freedesktop.DBus.Properties", "GetAll", "org.mpris.MediaPlayer2.Player");
		if(!pReply) return false;
		DBusMessageIter Root, Entries;
		bool Valid = dbus_message_iter_init(pReply, &Root) && dbus_message_iter_get_arg_type(&Root) == DBUS_TYPE_ARRAY;
		if(Valid)
		{
			dbus_message_iter_recurse(&Root, &Entries);
			while(dbus_message_iter_get_arg_type(&Entries) == DBUS_TYPE_DICT_ENTRY)
			{
				DBusMessageIter Entry, Value;
				dbus_message_iter_recurse(&Entries, &Entry);
				const char *pKey = nullptr;
				dbus_message_iter_get_basic(&Entry, &pKey);
				dbus_message_iter_next(&Entry);
				dbus_message_iter_recurse(&Entry, &Value);
				const int Type = dbus_message_iter_get_arg_type(&Value);
				if(str_comp(pKey, "Metadata") == 0 && Type == DBUS_TYPE_ARRAY) Metadata(Value, Track);
				else if(str_comp(pKey, "PlaybackStatus") == 0 && Type == DBUS_TYPE_STRING)
				{
					const char *pStatus = nullptr;
					dbus_message_iter_get_basic(&Value, &pStatus);
					Track.m_Playing = str_comp(pStatus, "Playing") == 0;
				}
				else if(str_comp(pKey, "Position") == 0 && Type == DBUS_TYPE_INT64)
				{
					dbus_int64_t Position;
					dbus_message_iter_get_basic(&Value, &Position);
					Track.m_Position = std::max(0.0, Position / 1000000.0);
					Track.m_HasPosition = true;
				}
                else if(str_comp(pKey,"CanSeek")==0 && Type==DBUS_TYPE_BOOLEAN)
                {
                    dbus_bool_t CanSeek=false;dbus_message_iter_get_basic(&Value,&CanSeek);Track.m_CanSeek=CanSeek;
                }
				else if(str_comp(pKey, "Rate") == 0 && Type == DBUS_TYPE_DOUBLE)
					dbus_message_iter_get_basic(&Value, &Track.m_Rate);
				dbus_message_iter_next(&Entries);
			}
		}
		dbus_message_unref(pReply);
        Track.m_PlayerId=Player;
        Track.m_CanSeek=Track.m_CanSeek && Track.m_Duration>0 && dbus_validate_path(Track.m_TrackId.c_str(),nullptr) && Track.m_TrackId!="/org/mpris/MediaPlayer2/TrackList/NoTrack";
		Track.m_Available = Valid && !Track.m_Title.empty();
		Track.m_UpdatedAt = time_get();
		return Track.m_Available;
	}

	std::vector<std::string> Players()
	{
		std::vector<std::string> Result;
		DBusMessage *pReply = Call("org.freedesktop.DBus", "/org/freedesktop/DBus", "org.freedesktop.DBus", "ListNames");
		if(!pReply) return Result;
		DBusMessageIter Root, Names;
		if(dbus_message_iter_init(pReply, &Root) && dbus_message_iter_get_arg_type(&Root) == DBUS_TYPE_ARRAY)
		{
			dbus_message_iter_recurse(&Root, &Names);
			while(dbus_message_iter_get_arg_type(&Names) == DBUS_TYPE_STRING)
			{
				const char *pName = nullptr;
				dbus_message_iter_get_basic(&Names, &pName);
				if(str_startswith(pName, "org.mpris.MediaPlayer2.")) Result.emplace_back(pName);
				dbus_message_iter_next(&Names);
			}
		}
		dbus_message_unref(pReply);
		// Keep the current player on ties; an actively playing one takes priority.
		std::stable_sort(Result.begin(), Result.end(), [&](const auto &A, const auto &B) { return (A == m_Player) > (B == m_Player); });
		return Result;
	}

public:
	std::atomic_int m_PendingCmd{(int)ECommand::NONE};
    MusicWidget::CSeekRequest m_Seek;
	explicit CWorker(CMusicSMTC *pSelf) : m_pSelf(pSelf) {}
	void Run()
	{
		while(!m_pSelf->m_StopRequested.load())
		{
			if(!m_pBus)
			{
				DBusError Error;
				dbus_error_init(&Error);
				m_pBus = dbus_bus_get_private(DBUS_BUS_SESSION, &Error);
				dbus_error_free(&Error);
				if(m_pBus) dbus_connection_set_exit_on_disconnect(m_pBus, false);
			}
			STrackInfo Best;
			if(m_pBus && dbus_connection_get_is_connected(m_pBus))
			{
				std::string Selected;
				for(const auto &Player : Players())
				{
					if(m_pSelf->m_StopRequested.load()) break;
					STrackInfo Track;
					if(Poll(Player, Track) && (!Best.m_Available || (Track.m_Playing && !Best.m_Playing)))
					{
						Best = Track;
						Selected = Player;
					}
					if(Best.m_Playing) break;
				}
				m_Player = Selected;
                const auto Seek=m_Seek.Take(MusicWidget::TrackKey(Best));
                if(Seek && Best.m_CanSeek && !m_Player.empty())
                {
                    DBusMessage *pRequest=dbus_message_new_method_call(m_Player.c_str(),"/org/mpris/MediaPlayer2","org.mpris.MediaPlayer2.Player","SetPosition");
                    if(pRequest)
                    {
                        const char *pTrack=Best.m_TrackId.c_str();
                        dbus_int64_t Position=static_cast<dbus_int64_t>(std::clamp(*Seek,0.0,Best.m_Duration)*1000000.0);
                        dbus_message_append_args(pRequest,DBUS_TYPE_OBJECT_PATH,&pTrack,DBUS_TYPE_INT64,&Position,DBUS_TYPE_INVALID);
                        DBusError Error;dbus_error_init(&Error);
                        DBusMessage *pReply=dbus_connection_send_with_reply_and_block(m_pBus,pRequest,200,&Error);
                        if(pReply) dbus_message_unref(pReply);
                        dbus_error_free(&Error);dbus_message_unref(pRequest);
                    }
                }
				const auto Cmd = (ECommand)m_PendingCmd.exchange((int)ECommand::NONE);
				if(!m_Player.empty() && Cmd != ECommand::NONE)
				{
					const char *pMethod = Cmd == ECommand::NEXT ? "Next" : Cmd == ECommand::PREV ? "Previous" : "PlayPause";
					DBusMessage *pReply = Call(m_Player.c_str(), "/org/mpris/MediaPlayer2", "org.mpris.MediaPlayer2.Player", pMethod);
					if(pReply) dbus_message_unref(pReply);
				}
			}
			else if(m_pBus)
			{
				dbus_connection_close(m_pBus);
				dbus_connection_unref(m_pBus);
				m_pBus = nullptr;
			}
			{
				std::scoped_lock Lock(m_pSelf->m_Mutex);
				m_pSelf->m_TrackInfo = Best;
			}
			for(int i = 0; i < 20 && !m_pSelf->m_StopRequested.load(); ++i)
				std::this_thread::sleep_for(std::chrono::milliseconds(10));
		}
		if(m_pBus)
		{
			dbus_connection_close(m_pBus);
			dbus_connection_unref(m_pBus);
		}
	}
};

#endif
