#ifndef ENGINE_SHARED_MIO_EDITION_H
#define ENGINE_SHARED_MIO_EDITION_H

inline constexpr int MIO_DUMMY_LIMIT = 63;
#define MIO_EDITION_NAME "Community"
inline constexpr int MioPremiumFeature(int Value) { return Value; }
inline constexpr bool MioWatermarkEnabled(int Value) { return Value != 0; }

#endif
