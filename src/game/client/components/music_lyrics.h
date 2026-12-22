#ifndef GAME_CLIENT_COMPONENTS_MUSIC_LYRICS_H
#define GAME_CLIENT_COMPONENTS_MUSIC_LYRICS_H

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <cstdlib>
#include <sstream>
#include <string>
#include <vector>

namespace MusicLyrics
{
struct SWord
{
	std::string m_Text;
	double m_Start = 0;
	double m_End = 0;
};

inline bool Timestamp(const std::string &Text, double &Seconds)
{
	const auto Colon = Text.find(':');
	if(Colon == std::string::npos || Colon == 0) return false;
	for(size_t i = 0; i < Text.size(); ++i)
		if(i != Colon && Text[i] != '.' && (Text[i] < '0' || Text[i] > '9')) return false;
	char *pEnd;
	const double Minutes = std::strtod(Text.c_str(), &pEnd);
	if(pEnd != Text.c_str() + Colon) return false;
	const double Rest = std::strtod(Text.c_str() + Colon + 1, &pEnd);
	if(pEnd == Text.c_str() + Colon + 1 || *pEnd || !std::isfinite(Rest) || Rest < 0 || Rest >= 60) return false;
	Seconds = Minutes * 60 + Rest;
	return std::isfinite(Seconds) && Seconds <= 86400;
}

// Standard LRC supplies line times. Enhanced LRC supplies exact word times.
// For standard LRC, spread words across the line, never across long instrumental gaps.
inline std::vector<SWord> Parse(const std::string &Lrc, double Duration)
{
	struct SLine { double m_Time; std::string m_Text; };
	std::vector<SLine> Lines;
	std::istringstream Input(Lrc.substr(0, 256 * 1024));
	std::string Line;
	double Offset = 0;
	while(std::getline(Input, Line) && Lines.size() < 4096)
	{
		if(Line.compare(0, 8, "[offset:") == 0)
		{
			const double Value = std::strtod(Line.c_str() + 8, nullptr);
			Offset = std::isfinite(Value) ? std::clamp(Value, -60000.0, 60000.0) / 1000.0 : 0;
			continue;
		}
		std::vector<double> Times;
		size_t Pos = 0;
		while(Pos < Line.size() && Line[Pos] == '[')
		{
			const auto End = Line.find(']', Pos);
			double Time;
			if(End == std::string::npos || !Timestamp(Line.substr(Pos + 1, End - Pos - 1), Time)) break;
			Times.push_back(Time);
			Pos = End + 1;
		}
		for(double Time : Times) Lines.push_back({Time, Line.substr(Pos)});
	}
	std::stable_sort(Lines.begin(), Lines.end(), [](const auto &A, const auto &B) { return A.m_Time < B.m_Time; });
	std::vector<SWord> Words;
	for(size_t i = 0; i < Lines.size() && Words.size() < 8192; ++i)
	{
		const auto &Current = Lines[i];
		double End = i + 1 < Lines.size() ? Lines[i + 1].m_Time : Duration > Current.m_Time ? Duration : Current.m_Time + 4;
		End = std::min(End, Current.m_Time + 8);
		if(End <= Current.m_Time) continue;
		std::vector<SWord> Timed;
		double Time = Current.m_Time;
		size_t Pos = 0;
		bool Enhanced = false;
		while(Pos < Current.m_Text.size())
		{
			if(Current.m_Text[Pos] == '<')
			{
				const auto Close = Current.m_Text.find('>', Pos);
				double Tag;
				if(Close != std::string::npos && Timestamp(Current.m_Text.substr(Pos + 1, Close - Pos - 1), Tag))
				{
					if(!Timed.empty()) Timed.back().m_End = Tag;
					Time = Tag;
					Pos = Close + 1;
					Enhanced = true;
					continue;
				}
			}
			const auto Next = Current.m_Text.find('<', Pos + 1);
			std::istringstream Text(Current.m_Text.substr(Pos, Next == std::string::npos ? std::string::npos : Next - Pos));
			std::string Word;
			while(Text >> Word)
				if(Word.size() <= 256 && Timed.size() < 256) Timed.push_back({Word, Time, End});
			Pos = Next == std::string::npos ? Current.m_Text.size() : Next;
		}
		for(size_t j = 0; j < Timed.size(); ++j)
		{
			auto Word = Timed[j];
			if(!Enhanced)
			{
				Word.m_Start = Current.m_Time + (End - Current.m_Time) * j / Timed.size();
				Word.m_End = Current.m_Time + (End - Current.m_Time) * (j + 1) / Timed.size();
			}
            else {
                size_t First = j, Last = j + 1;
                while(First > 0 && Timed[First-1].m_Start == Timed[j].m_Start) --First;
                while(Last < Timed.size() && Timed[Last].m_Start == Timed[j].m_Start) ++Last;
                const double GroupEnd = std::min({End, Timed[Last-1].m_End, Last < Timed.size() ? Timed[Last].m_Start : End});
                Word.m_Start = Timed[j].m_Start + (GroupEnd-Timed[j].m_Start) * (j-First) / (Last-First);
                Word.m_End = Timed[j].m_Start + (GroupEnd-Timed[j].m_Start) * (j-First+1) / (Last-First);
            }
			Word.m_Start += Offset;
			Word.m_End += Offset;
			if(Word.m_End > Word.m_Start) Words.push_back(Word);
		}
	}
	std::stable_sort(Words.begin(), Words.end(), [](const auto &A, const auto &B) { return A.m_Start < B.m_Start; });
	return Words;
}

inline const SWord *At(const std::vector<SWord> &Words, double Position)
{
	auto It = std::upper_bound(Words.begin(), Words.end(), Position, [](double Time, const auto &Word) { return Time < Word.m_Start; });
	if(It == Words.begin()) return nullptr;
	--It;
	return Position < It->m_End ? &*It : nullptr;
}

// A bounded trail of words, anchored once in map coordinates when sung.
class CWorldWords
{
public:
	struct SStamp
	{
		std::string m_Text;
		float m_X, m_Y;
		double m_Start, m_End;
		float Alpha(double Position) const
		{
			const float Fade = std::clamp(float((Position - m_Start) / .18), 0.f, 1.f) *
				std::clamp(float((m_End - Position) / .45), 0.f, 1.f);
			return Fade * Fade * (3 - 2 * Fade);
		}
	};
	std::vector<SStamp> m_vStamps;
	void Clear() { m_vStamps.clear(); m_LastWord = -1; m_LastPosition = -1; }
	void Update(const std::vector<SWord> &Words, double Position, float X, float Y)
	{
		if(m_LastPosition >= 0 && (Position < m_LastPosition - 1.0 || Position > m_LastPosition + 1.5))
			Clear(); // seeking never sprays skipped words onto the map
		m_LastPosition = Position;
		m_vStamps.erase(std::remove_if(m_vStamps.begin(), m_vStamps.end(), [Position](const auto &Stamp) { return Position >= Stamp.m_End; }), m_vStamps.end());
		const auto *pWord = At(Words, Position);
		if(!pWord) return;
		const auto Index = pWord - Words.data();
		if(Index <= m_LastWord) return;
		m_LastWord = Index;
		// Standing still should replace the word smoothly, not stack text
		// into an unreadable blob. Moving leaves a short trail on the map.
		for(auto &Stamp : m_vStamps)
			if(std::abs(Stamp.m_X - X) < 80 && std::abs(Stamp.m_Y - Y) < 24)
				Stamp.m_End = std::min(Stamp.m_End, Position + .18);
		if(m_vStamps.size() >= 32) m_vStamps.erase(m_vStamps.begin());
		m_vStamps.push_back({pWord->m_Text, X, Y, Position, Position + 8.0});
	}
private:
	std::ptrdiff_t m_LastWord = -1;
	double m_LastPosition = -1;
};
}
#endif
