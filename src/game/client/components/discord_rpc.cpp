#include "discord_rpc.h"
// ═══════════════════════════════════════════════════════════════════
// Discord Rich Presence для Mio Client (вкладка Client → «Discord»).
//
// Показывает Mio Client как активность в Discord: карта, сервер и
// время игры. Работает напрямую через локальный IPC Discord
// (named pipe на Windows, unix-сокет на Linux/macOS) — внешние
// библиотеки и зависимости не нужны.
//
// Application ID задаётся переменной cl_mio_discord_app_id
// (создать бесплатно: https://discord.com/developers/applications).
// ═══════════════════════════════════════════════════════════════════

#include <base/system.h>

#include <engine/client.h>
#include <engine/console.h>
#include <engine/serverbrowser.h>
#include <engine/shared/config.h>
#include <engine/shared/json.h>

#include <game/client/component.h>
#include <game/version.h>

#include <algorithm>
#include <ctime>

#ifdef _WIN32
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#else
#include <fcntl.h>
#include <sys/socket.h>
#include <sys/un.h>
#include <unistd.h>

#include <cerrno>
#ifndef MSG_NOSIGNAL
#define MSG_NOSIGNAL 0
#endif
#endif

#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <ctime>

struct CDiscordRpc::SImpl : public CComponent
{
public:
	int Sizeof() const override { return sizeof(*this); }

	void OnShutdown() override
	{
		ClearActivity();
		Disconnect();
	}

	void OnRender() override
	{
		// Older configs explicitly saved an empty placeholder ID.
		if(!g_Config.m_ClMioDiscordAppId[0])
			str_copy(g_Config.m_ClMioDiscordAppId, "1561657567456006205", sizeof(g_Config.m_ClMioDiscordAppId));
		const bool Enabled = MioPremiumFeature(g_Config.m_ClMioDiscordRpc) != 0;

		if(!Enabled)
		{
			if(m_Connected)
			{
				ClearActivity();
				Disconnect();
			}
			m_NextConnectAttempt = 0;
			return;
		}

		bool ValidId = str_length(g_Config.m_ClMioDiscordAppId) >= 17;
		for(const char *p = g_Config.m_ClMioDiscordAppId; *p; ++p)
			ValidId &= *p >= '0' && *p <= '9';
		if(!ValidId || g_Config.m_ClMioDiscordAppId[0] == '\0')
		{
			if(!m_Hinted)
			{
				m_Hinted = true;
				Console()->Print(IConsole::OUTPUT_LEVEL_STANDARD, "mio/discord",
					"Discord placeholder: Application ID is not configured; activity stays disabled until a Mio application is registered");
			}
			Disconnect();
			return;
		}

		if(m_Connected && (str_comp(m_aConnectedApp, g_Config.m_ClMioDiscordAppId) || m_ConnectedSlot != g_Config.m_ClMioDiscordIpcSlot))
		{
			ClearActivity();
			Disconnect();
		}
		// Подключение к локальному Discord (повтор каждые 2 сек)
		if(!m_Connected && time_get() >= m_NextConnectAttempt)
		{
			m_NextConnectAttempt = time_get() + time_freq() * 2;
			if(Connect())
			{
				m_Connected = true;
				m_NextHeartbeat = time_get() + time_freq() * 10;
				m_aLastStateKey[0] = '\0';
				m_NextPeriodicPush = 0;
				str_copy(m_aConnectedApp, g_Config.m_ClMioDiscordAppId, sizeof(m_aConnectedApp));
				m_ConnectedSlot = g_Config.m_ClMioDiscordIpcSlot;
				m_HandshakeDeadline = time_get() + time_freq() * 8;
				if(!SendHandshake())
					Disconnect();
			}
		}

		if(!m_Connected)
			return;

		DrainReads();
		if(!m_Connected)
			return;

		if(!m_Ready)
		{
			if(time_get() > m_HandshakeDeadline)
				Disconnect();
			return;
		}
		// Heartbeat (op 3 PING)
		if(time_get() >= m_NextHeartbeat)
		{
			m_NextHeartbeat = time_get() + time_freq() * 10;
			if(!SendFrame(3, "{\"nonce\":\"mio-hb\"}"))
			{
				Disconnect();
				return;
			}
		}

		PushActivity(false);
	}

private:
	bool m_Connected = false;
	bool m_Ready = false;
	int m_ReadSize = 0;
	char m_aReadBuffer[65536]{};
	char m_aConnectedApp[32]{};
	int64_t m_HandshakeDeadline = 0;
	int64_t m_NextActivityUpdate = 0;
	int m_ConnectedSlot = -1;
	bool m_Hinted = false;
	int64_t m_NextConnectAttempt = 0;
	int64_t m_NextHeartbeat = 0;
	int64_t m_NextPeriodicPush = 0;
	int64_t m_ActivityStart = 0;
	int m_Nonce = 0;
	char m_aLastStateKey[640] = {0};

#ifdef _WIN32
	void *m_pPipe = nullptr;
#else
	int m_Sock = -1;
#endif

	static int Pid()
	{
#ifdef _WIN32
		return (int)GetCurrentProcessId();
#else
		return (int)getpid();
#endif
	}

	static void JsonEscape(const char *pIn, char *pOut, int OutSize)
	{
		int Cursor = 0;
		pOut[0] = '\0';
		for(const char *p = pIn; *p && Cursor < OutSize - 8; ++p)
		{
			const unsigned char c = (unsigned char)*p;
			if(c == '"' || c == '\\')
			{
				pOut[Cursor++] = '\\';
				pOut[Cursor++] = (char)c;
			}
			else if(c == '\n')
			{
				pOut[Cursor++] = '\\';
				pOut[Cursor++] = 'n';
			}
			else if(c == '\r')
			{
				pOut[Cursor++] = '\\';
				pOut[Cursor++] = 'r';
			}
			else if(c == '\t')
			{
				pOut[Cursor++] = '\\';
				pOut[Cursor++] = 't';
			}
			else if(c < 0x20)
			{
				pOut[Cursor++] = ' ';
			}
			else
			{
				pOut[Cursor++] = (char)c;
			}
		}
		pOut[Cursor] = '\0';
	}

	static void ClampText(char *pText, int MaxLen)
	{
		if(str_length(pText) <= MaxLen)
			return;
		int End = MaxLen;
		while(End > 0 && (static_cast<unsigned char>(pText[End]) & 0xc0) == 0x80)
			--End;
		pText[End] = '\0';
	}

	bool Connect()
	{
#ifdef _WIN32
		char aPath[64];
		for(int i = std::max(0, g_Config.m_ClMioDiscordIpcSlot); i < (g_Config.m_ClMioDiscordIpcSlot < 0 ? 10 : g_Config.m_ClMioDiscordIpcSlot + 1); i++)
		{
			str_format(aPath, sizeof(aPath), "\\\\.\\pipe\\discord-ipc-%d", i);
			void *pPipe = (void *)CreateFileA(aPath, GENERIC_READ | GENERIC_WRITE, 0, nullptr, OPEN_EXISTING, 0, nullptr);
			if(pPipe != INVALID_HANDLE_VALUE)
			{
				m_pPipe = pPipe;
				return true;
			}
		}
		return false;
#else
		const char *pRuntime = getenv("XDG_RUNTIME_DIR");
		const char *pTmp = getenv("TMPDIR");
		const char *apBases[] = {pRuntime, pTmp, getenv("TMP"), getenv("TEMP"), "/tmp"};
		for(const char *pBase : apBases)
		{
			if(!pBase || !pBase[0])
				continue;
			for(int i = std::max(0, g_Config.m_ClMioDiscordIpcSlot); i < (g_Config.m_ClMioDiscordIpcSlot < 0 ? 10 : g_Config.m_ClMioDiscordIpcSlot + 1); i++)
			{
				char aPath[160];
				str_format(aPath, sizeof(aPath), "%s/discord-ipc-%d", pBase, i);
				const int Sock = socket(AF_UNIX, SOCK_STREAM, 0);
				if(Sock < 0)
					return false;
				sockaddr_un Addr;
				mem_zero(&Addr, sizeof(Addr));
				Addr.sun_family = AF_UNIX;
				str_copy(Addr.sun_path, aPath, sizeof(Addr.sun_path));
				if(connect(Sock, (sockaddr *)&Addr, sizeof(Addr)) == 0)
				{
#ifdef SO_NOSIGPIPE
					int NoSigPipe = 1;
					(void)setsockopt(Sock, SOL_SOCKET, SO_NOSIGPIPE, &NoSigPipe, sizeof(NoSigPipe));
#endif
					(void)fcntl(Sock, F_SETFL, fcntl(Sock, F_GETFL, 0) | O_NONBLOCK);
					m_Sock = Sock;
					return true;
				}
				close(Sock);
			}
		}
		return false;
#endif
	}

	void Disconnect()
	{
		m_Connected = m_Ready = false;
		m_ReadSize = 0;
#ifdef _WIN32
		if(m_pPipe)
		{
			CloseHandle((HANDLE)m_pPipe);
			m_pPipe = nullptr;
		}
#else
		if(m_Sock >= 0)
		{
			close(m_Sock);
			m_Sock = -1;
		}
#endif
	}

	bool SendFrame(int Op, const char *pPayload)
	{
		const int Len = str_length(pPayload);
		if(Len > 8192)
			return false;

		unsigned char aHeader[8];
		aHeader[0] = (unsigned char)(Op & 0xFF);
		aHeader[1] = (unsigned char)((Op >> 8) & 0xFF);
		aHeader[2] = (unsigned char)((Op >> 16) & 0xFF);
		aHeader[3] = (unsigned char)((Op >> 24) & 0xFF);
		aHeader[4] = (unsigned char)(Len & 0xFF);
		aHeader[5] = (unsigned char)((Len >> 8) & 0xFF);
		aHeader[6] = (unsigned char)((Len >> 16) & 0xFF);
		aHeader[7] = (unsigned char)((Len >> 24) & 0xFF);

#ifdef _WIN32
		if(!m_pPipe)
			return false;
		// Discord requires the header and payload in one atomic pipe write.
		char aFrame[8200];
		mem_copy(aFrame, aHeader, sizeof(aHeader));
		mem_copy(aFrame + sizeof(aHeader), pPayload, Len);
		DWORD Written = 0;
		if(!WriteFile((HANDLE)m_pPipe, aFrame, DWORD(Len + sizeof(aHeader)), &Written, nullptr) || Written != Len + sizeof(aHeader))
			return false;
		return true;
#else
		if(m_Sock < 0)
			return false;
		char aFrame[8200];
		mem_copy(aFrame, aHeader, sizeof(aHeader));
		mem_copy(aFrame + sizeof(aHeader), pPayload, Len);
		const int Total = Len + (int)sizeof(aHeader);
		int Off = 0;
		while(Off < Total)
		{
			const int Sent = send(m_Sock, aFrame + Off, Total - Off, MSG_NOSIGNAL);
			if(Sent > 0)
			{
				Off += Sent;
				continue;
			}
			// Частичная отправка или EAGAIN ломают кадр — сбрасываем соединение
			Disconnect();
			return false;
		}
		return true;
#endif
	}

	void ConsumeFrames()
	{
		while(m_Connected && m_ReadSize >= 8)
		{
			const auto *p = reinterpret_cast<const unsigned char *>(m_aReadBuffer);
			const uint32_t Op = uint32_t(p[0]) | (uint32_t(p[1]) << 8) | (uint32_t(p[2]) << 16) | (uint32_t(p[3]) << 24);
			const uint32_t Size = uint32_t(p[4]) | (uint32_t(p[5]) << 8) | (uint32_t(p[6]) << 16) | (uint32_t(p[7]) << 24);
			if(Size > sizeof(m_aReadBuffer) - 9)
			{
				Disconnect();
				return;
			}
			if(uint32_t(m_ReadSize) < Size + 8)
				return;
			char Payload[65536];
			mem_copy(Payload, m_aReadBuffer + 8, Size);
			Payload[Size] = 0;
			m_ReadSize -= Size + 8;
			mem_move(m_aReadBuffer, m_aReadBuffer + Size + 8, m_ReadSize);
			if(Op == 2)
			{
				Disconnect();
				return;
			}
			if(Op == 3)
			{
				if(!SendFrame(4, Payload))
					Disconnect();
				continue;
			}
			if(Op != 1)
				continue;
			json_value *pJson = json_parse(Payload, Size);
			if(!pJson)
			{
				Disconnect();
				return;
			}
			// SET_ACTIVITY acknowledgements normally contain "evt": null.
			// json_string_get is an unchecked union accessor, not a conversion.
			const json_value *pEventValue = json_object_get(pJson, "evt");
			const char *pEvent = pEventValue->type == json_string ? json_string_get(pEventValue) : "";
			if(str_comp(pEvent, "READY") == 0)
			{
				m_Ready = true;
				m_NextActivityUpdate = 0;
				Console()->Print(IConsole::OUTPUT_LEVEL_STANDARD, "mio/discord", "Discord IPC ready; publishing Mio Client activity");
			}
			else if(str_comp(pEvent, "ERROR") == 0)
			{
				const json_value *pMessageValue = json_object_get(json_object_get(pJson, "data"), "message");
				const char *pMessage = pMessageValue->type == json_string ? json_string_get(pMessageValue) : "Discord RPC error";
				Console()->Print(IConsole::OUTPUT_LEVEL_STANDARD, "mio/discord", pMessage);
				m_NextConnectAttempt = time_get() + time_freq() * 15;
				Disconnect();
			}
			json_value_free(pJson);
		}
	}

	void DrainReads()
	{
		for(int Frame = 0; m_Connected && Frame < 8; ++Frame)
		{
			char Buffer[4096];
			int Read = 0;
#ifdef _WIN32
			DWORD Available = 0, Received = 0;
			if(!m_pPipe || !PeekNamedPipe((HANDLE)m_pPipe, nullptr, 0, nullptr, &Available, nullptr))
			{
				Disconnect();
				return;
			}
			if(!Available)
				return;
			if(!ReadFile((HANDLE)m_pPipe, Buffer, std::min<DWORD>(Available, sizeof(Buffer)), &Received, nullptr) || !Received)
			{
				Disconnect();
				return;
			}
			Read = int(Received);
#else
			Read = recv(m_Sock, Buffer, sizeof(Buffer), 0);
			if(Read < 0 && (errno == EAGAIN || errno == EWOULDBLOCK || errno == EINTR))
				return;
			if(Read <= 0)
			{
				Disconnect();
				return;
			}
#endif
			if(m_ReadSize + Read > int(sizeof(m_aReadBuffer)))
			{
				Disconnect();
				return;
			}
			mem_copy(m_aReadBuffer + m_ReadSize, Buffer, Read);
			m_ReadSize += Read;
			ConsumeFrames();
		}
	}

	bool SendHandshake()
	{
		char aPayload[256];
		str_format(aPayload, sizeof(aPayload),
			"{\"v\":1,\"client_id\":\"%s\",\"nonce\":\"mio-handshake\"}",
			g_Config.m_ClMioDiscordAppId);
		return SendFrame(0, aPayload);
	}

	void ClearActivity()
	{
		if(!m_Ready)
			return;
		char aPayload[128];
		str_format(aPayload, sizeof(aPayload),
			"{\"nonce\":\"mio-clear\",\"cmd\":\"SET_ACTIVITY\",\"args\":{\"pid\":%d,\"activity\":null}}",
			Pid());
		if(!SendFrame(1, aPayload))
			Disconnect();
	}

	void PushActivity(bool Force)
	{
		if(!m_Ready || time_get() < m_NextActivityUpdate)
			return;
		const bool Online = Client()->State() == IClient::STATE_ONLINE;
		char aMap[128] = "";
		char aServer[256] = "";
		if(Online)
		{
			CServerInfo Info;
			Client()->GetServerInfo(&Info);
			str_copy(aMap, Info.m_aMap, sizeof(aMap));
			str_copy(aServer, Info.m_aName, sizeof(aServer));
		}

		char aKey[640];
		str_format(aKey, sizeof(aKey), "%d|%s|%s", (int)Online, aMap, aServer);
		const bool Changed = str_comp(aKey, m_aLastStateKey) != 0;
		if(!Force && !Changed && time_get() < m_NextPeriodicPush)
			return;

		if(Changed)
		{
			str_copy(m_aLastStateKey, aKey, sizeof(m_aLastStateKey));
			m_ActivityStart = (int64_t)::time(nullptr);
		}
		m_NextPeriodicPush = time_get() + time_freq() * 15;
		m_NextActivityUpdate = time_get() + time_freq() * 5;

		char aNonce[32];
		str_format(aNonce, sizeof(aNonce), "mio-%d", ++m_Nonce);

		char aEscState[384];
		char aEscDetails[384];
		char aLargeText[128];
		str_format(aLargeText, sizeof(aLargeText), "Mio Client %s", UI_CLIENT_VERSION_LABEL);
		if(Online)
		{
			char aDetails[160];
			str_format(aDetails, sizeof(aDetails), "Map: %s", aMap[0] ? aMap : "unknown");
			char aState[384];
			str_format(aState, sizeof(aState), "on %s", aServer[0] ? aServer : "a server");
			ClampText(aDetails, 120);
			ClampText(aState, 120);
			JsonEscape(aDetails, aEscDetails, sizeof(aEscDetails));
			JsonEscape(aState, aEscState, sizeof(aEscState));
		}
		else
		{
			str_copy(aEscDetails, "In menus", sizeof(aEscDetails));
			str_copy(aEscState, "Mio Client", sizeof(aEscState));
		}
		// Лимиты Discord: state <= 128, details <= 128

		char aPayload[2048];
		str_format(aPayload, sizeof(aPayload),
			"{\"nonce\":\"%s\",\"cmd\":\"SET_ACTIVITY\",\"args\":{\"pid\":%d,\"activity\":{\"state\":\"%s\",\"details\":\"%s\",\"timestamps\":{\"start\":%lld},\"assets\":{\"large_image\":\"mio\",\"large_text\":\"%s\"},\"instance\":false}}}",
			aNonce, Pid(), aEscState, aEscDetails, (long long)m_ActivityStart, aLargeText);
		if(!SendFrame(1, aPayload))
			Disconnect();
	}
};

CDiscordRpc::CDiscordRpc() : m_pImpl(std::make_unique<SImpl>()) {}
CDiscordRpc::~CDiscordRpc() = default;
void CDiscordRpc::OnInterfacesInit(CGameClient *pClient)
{
	CComponent::OnInterfacesInit(pClient);
	m_pImpl->OnInterfacesInit(pClient);
}
void CDiscordRpc::OnRender() { m_pImpl->OnRender(); }
void CDiscordRpc::OnShutdown() { m_pImpl->OnShutdown(); }
