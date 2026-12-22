#ifndef GAME_CLIENT_COMPONENTS_MIO_BLOCK_API_STATUS_H
#define GAME_CLIENT_COMPONENTS_MIO_BLOCK_API_STATUS_H
#include <base/system.h>
#include <string>
namespace MioBlock
{
enum class EApiStatus
{
	IDLE, MISSING_KEY, MISSING_MODEL, MISSING_URL, INVALID_URL, WAITING, HTTP_ERROR, EXPIRED, INVALID_ACTION, UNSAFE_ACTION, ACCEPTED
};
struct SApiDiagnostics
{
	EApiStatus m_Status = EApiStatus::IDLE;
	int m_HttpStatus = 0;
	unsigned m_Requests = 0;
	unsigned m_Accepted = 0;
	char m_aError[256]{};
};
// Updated and rendered on the client thread; never contains credentials.
inline SApiDiagnostics g_ApiDiagnostics;
// Provider messages can echo credentials. Never retain raw metadata or curl URLs.
inline void SetApiError(const char *pMessage, const char *pToken = "")
{
	std::string Message = pMessage ? pMessage : "";
	if(pToken && pToken[0])
		for(size_t At = 0; (At = Message.find(pToken, At)) != std::string::npos; At += 10) Message.replace(At, str_length(pToken), "[redacted]");
	for(size_t At = 0; (At = Message.find("sk-", At)) != std::string::npos;)
	{
		size_t End = At;
		while(End < Message.size() && ((Message[End] >= 'a' && Message[End] <= 'z') || (Message[End] >= 'A' && Message[End] <= 'Z') ||
			(Message[End] >= '0' && Message[End] <= '9') || Message[End] == '-' || Message[End] == '_')) ++End;
		Message.replace(At, End - At, "[redacted]"); At += 10;
	}
	for(char &C : Message) if(static_cast<unsigned char>(C) < 32) C = ' ';
	str_copy(g_ApiDiagnostics.m_aError, Message.c_str());
}
inline int g_UseChatApi = 1;
inline char g_aChatModel[128] = "gpt-4.1-mini";
inline constexpr const char *DEFAULT_CHAT_URL = "https://api.openai.com/v1/chat/completions";
}
#endif
