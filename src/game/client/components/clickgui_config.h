#ifndef GAME_CLIENT_COMPONENTS_CLICKGUI_CONFIG_H
#define GAME_CLIENT_COMPONENTS_CLICKGUI_CONFIG_H
#include <base/str.h>
#include <zlib.h>
#include <map>
#include <string>
#include <charconv>
#include <cstdint>

namespace ClickGuiConfig
{
using TValues = std::map<std::string, std::string>;
constexpr size_t MAX_SIZE = 128 * 1024;
inline bool Number(const std::string &Text, int64_t Min, int64_t Max, int64_t &Out)
{
	const auto Result = std::from_chars(Text.data(), Text.data() + Text.size(), Out);
	return Result.ec == std::errc() && Result.ptr == Text.data() + Text.size() && Out >= Min && Out <= Max;
}
inline std::string Base64(const std::string &Text)
{
	std::string Result(((Text.size() + 2) / 3) * 4 + 1, '\0');
	str_base64(Result.data(), Result.size(), Text.data(), Text.size());
	Result.resize(Result.size() - 1);
	return Result;
}
inline bool Unbase64(const std::string &Text, std::string &Out)
{
	if(Text.size() > MAX_SIZE * 2) return false;
	Out.resize(Text.size() / 4 * 3 + 3);
	const int Size = str_base64_decode(Out.data(), Out.size(), Text.c_str());
	if(Size < 0) return false;
	Out.resize(Size);
	return true;
}
inline std::string Encode(const TValues &Values)
{
	std::string Plain;
	for(const auto &[Key, Value] : Values) Plain += Key + "=" + Base64(Value) + "\n";
	if(Plain.size() > MAX_SIZE) return {};
	uLongf Size = compressBound(Plain.size());
	std::string Compressed(Size, '\0');
	if(compress2(reinterpret_cast<Bytef *>(Compressed.data()), &Size, reinterpret_cast<const Bytef *>(Plain.data()), Plain.size(), Z_BEST_COMPRESSION) != Z_OK) return {};
	Compressed.resize(Size);
	return "MIOCFG1:" + Base64(Compressed);
}
inline bool Decode(std::string Text, TValues &Values)
{
	Values.clear();
	if(Text.size() > MAX_SIZE * 2) return false;
	Text.erase(0, Text.find_first_not_of(" \r\n\t"));
	const auto Last = Text.find_last_not_of(" \r\n\t");
	if(Last != std::string::npos) Text.resize(Last + 1);
	if(Text.compare(0, 8, "MIOCFG1:") != 0) return false;
	std::string Compressed;
	if(!Unbase64(Text.substr(8), Compressed)) return false;
	std::string Plain(MAX_SIZE, '\0');
	uLongf Size = Plain.size();
	if(uncompress(reinterpret_cast<Bytef *>(Plain.data()), &Size, reinterpret_cast<const Bytef *>(Compressed.data()), Compressed.size()) != Z_OK) return false;
	Plain.resize(Size);
	TValues Parsed;
	for(size_t Pos = 0; Pos < Plain.size();)
	{
		const auto End = Plain.find('\n', Pos), Eq = Plain.find('=', Pos);
		if(End == std::string::npos || Eq == std::string::npos || Eq >= End || Eq == Pos || Eq - Pos > 128 || Parsed.size() >= 2048) return false;
		const std::string Key = Plain.substr(Pos, Eq - Pos);
		for(char C : Key) if(!((C >= 'a' && C <= 'z') || (C >= '0' && C <= '9') || C == '_')) return false;
		std::string Value;
		if(!Unbase64(Plain.substr(Eq + 1, End - Eq - 1), Value) || Value.size() > 8192 || Value.find('\0') != std::string::npos || !str_utf8_check(Value.c_str()) || !Parsed.emplace(Key, Value).second) return false;
		Pos = End + 1;
	}
	if(Parsed.empty()) return false;
	Values = std::move(Parsed);
	return true;
}
}
#endif
