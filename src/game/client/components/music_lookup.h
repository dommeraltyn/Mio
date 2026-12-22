#ifndef GAME_CLIENT_COMPONENTS_MUSIC_LOOKUP_H
#define GAME_CLIENT_COMPONENTS_MUSIC_LOOKUP_H
#include <algorithm>
#include <cmath>
#include <string>

namespace MusicLookup
{
	inline std::string Normalized(const std::string &Text)
	{
		std::string Result;
		bool Space = false;
		for(unsigned char C : Text)
		{
			if(C >= 'A' && C <= 'Z')
				C += 'a' - 'A';
			if(C >= 128 || (C >= 'a' && C <= 'z') || (C >= '0' && C <= '9'))
			{
				if(Space && !Result.empty())
					Result += ' ';
				Result += (char)C;
				Space = false;
			}
			else
				Space = true;
		}
		return Result;
	}
	inline std::string SearchTitle(const std::string &Title)
	{
		std::string Clean = Title;
		for(const std::string Marker : {" (", " [", " - "})
		{
			const auto Pos = Clean.find(Marker);
			if(Pos == std::string::npos)
				continue;
			const auto Suffix = Normalized(Clean.substr(Pos));
			if(Suffix.find("remaster") != std::string::npos || Suffix.find("official") != std::string::npos ||
				Suffix.find("feat ") != std::string::npos || Suffix.find("lyrics") != std::string::npos || Suffix.find("audio") != std::string::npos)
				Clean.resize(Pos);
		}
		return Clean;
	}
	inline int Match(const std::string &Title, const std::string &Artist, double Duration,
		const std::string &FoundTitle, const std::string &FoundArtist, double FoundDuration)
	{
		const auto T = Normalized(SearchTitle(Title)), FT = Normalized(SearchTitle(FoundTitle));
		const auto A = Normalized(Artist), FA = Normalized(FoundArtist);
		if(T.empty() || A.empty() || T != FT || FA.empty() || (A != FA && A.find(FA) == std::string::npos && FA.find(A) == std::string::npos))
			return -1;
		const double Difference = std::abs(Duration - FoundDuration);
		if(Duration > 0 && FoundDuration > 0 && Difference > 8)
			return -1;
		return 100 + (Normalized(Title) == Normalized(FoundTitle) ? 20 : 0) + (A == FA ? 10 : 0) +
		       (Duration > 0 && FoundDuration > 0 ? 20 - (int)std::min(20.0, Difference * 2) : 0);
	}
}
#endif
