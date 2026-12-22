#ifndef GAME_CLIENT_COMPONENTS_MUSIC_HTTP_H
#define GAME_CLIENT_COMPONENTS_MUSIC_HTTP_H

#include <cstdint>

namespace MusicHttp
{

struct SResponse
{
	int m_Status = 0;
	int64_t m_RetryAfter = 0;
	bool m_Temporary = false;
};

// Done() also includes transport errors and cancellation. Result accessors
// require DONE; never read them after a failed or aborted transfer.
template<typename TRequest>
SResponse Response(const TRequest &Request)
{
	using EState = decltype(Request.State());
	const auto State = Request.State();
	if(State != EState::DONE)
		return {0, 0, State == EState::ERROR};
	const int Status = Request.StatusCode();
	return {Status, Request.ResultRetryAfterSeconds().value_or(0), Status >= 500 || Status == 429};
}

}

#endif
