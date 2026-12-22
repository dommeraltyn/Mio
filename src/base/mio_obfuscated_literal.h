#ifndef BASE_MIO_OBFUSCATED_LITERAL_H
#define BASE_MIO_OBFUSCATED_LITERAL_H
#include <array>
#include <cstddef>
#include <cstdint>

namespace MioLiteral
{
	template<size_t N, uint32_t Seed>
	struct CEncoded
	{
		std::array<unsigned char, N> m_Data{};
		static constexpr unsigned char Mask(size_t i) { return static_cast<unsigned char>((Seed + uint32_t(i) * 0x9e3779b9u) ^ ((Seed >> 8) + uint32_t(i) * 73u)); }
		constexpr CEncoded(const char (&Text)[N])
		{
			for(size_t i = 0; i < N; ++i)
				m_Data[i] = static_cast<unsigned char>(Text[i]) ^ Mask(i);
		}
#if defined(__GNUC__)
		__attribute__((noinline))
#elif defined(_MSC_VER)
		__declspec(noinline)
#endif
		std::array<char, N> Decode() const
		{
			std::array<char, N> Result{};
			const volatile unsigned char *p = m_Data.data();
			for(size_t i = 0; i < N; ++i)
				Result[i] = static_cast<char>(p[i] ^ Mask(i));
			return Result;
		}
	};
}
// Decoded buffers are temporaries; callers must copy rather than retain pointers.
#if defined(NDEBUG)
#define MIO_LITERAL(Text) ([] { static constexpr MioLiteral::CEncoded<sizeof(Text), uint32_t(__LINE__) * 2654435761u> Encoded(Text); return Encoded.Decode(); }().data())
#else
#define MIO_LITERAL(Text) Text
#endif
#endif
