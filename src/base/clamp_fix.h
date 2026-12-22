#ifndef BASE_CLAMP_FIX_H
#define BASE_CLAMP_FIX_H

// Mio fix: libstdc++ from GCC 14+ asserts the bounds of std::clamp are
// ordered (`!(hi < lo)`) and ABORTS the process when they are not. Several
// distributions (Ubuntu 24.04+, and others) enable _GLIBCXX_ASSERTIONS by
// default, so a single UI animation that produces hi < lo for one frame
// crashes the whole game with SIGABRT:
//   stl_algo.h:3616: ... std::clamp ... Assertion '!(__hi < __lo)' failed.
//
// Fix: every std::clamp( call in the game and engine sources was rewritten
// to SafeClamp(. The wrapper keeps the exact behavior of an unasserting
// std::clamp (min(max(v, lo), hi) == hi when hi < lo), so the game now
// behaves like it does on distributions without libstdc++ assertions, and
// the abort can never happen again regardless of what the UI code does.

#include <algorithm>

template<typename T>
inline constexpr const T &SafeClamp(const T &Value, const T &Min, const T &Max)
{
	return Min < Max ? std::clamp(Value, Min, Max) : Max;
}

#endif // BASE_CLAMP_FIX_H
