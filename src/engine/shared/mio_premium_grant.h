#ifndef ENGINE_SHARED_MIO_PREMIUM_GRANT_H
#define ENGINE_SHARED_MIO_PREMIUM_GRANT_H

#include <base/time.h>

// Return lease data, rather than a single authorization boolean. Callers check
// the deadline themselves; the UI's IsPremium() is not an authorization oracle.
struct SMioPremiumGrant
{
	int64_t m_Start = 0;
	int64_t m_End = 0;
	int64_t m_Frequency = 0;

	bool Valid() const
	{
		const int64_t Now = time_get();
		return m_Frequency > 0 && m_Frequency == time_freq() &&
			m_Start >= 0 && Now >= m_Start && m_End > Now &&
			m_End > m_Start && (m_End - m_Start) / m_Frequency <= 300;
	}
};

SMioPremiumGrant MioPremiumGrant();

#endif
