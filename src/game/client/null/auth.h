// Mio: stub of the Null auth module for the ported avoid engine.
// Everything the engine asks for is granted; nothing phones home.
#ifndef GAME_CLIENT_NULL_AUTH_H
#define GAME_CLIENT_NULL_AUTH_H

#include <cstdint>

#define NULL_AUTH_INLINE inline

namespace null_guard {
inline uint64_t CodeIntegrityWord() { return 0; }
}

class CNullAuth
{
public:
        enum
        {
                FEATURE_DUMMY = 0,
                FEATURE_HOLDING,
                FEATURE_SERIAL,
                FEATURE_NEVERDIE,
                FEATURE_NEVERDIE_TUNE,
                FEATURE_NEVERDIE_SPEND,
                FEATURE_HAMMER_HOLDER,
                FEATURE_HAMMERRANGE,
                FEATURE_EDGE,
                FEATURE_DODGING,
                FEATURE_V4,
                FEATURE_DIAGNOSTICS,
        };
        struct SNullModule
        {
                float m_PlanTerminalError;
                float m_PlanTerminalSpeed;
                float m_PlanProgress;
                float m_PlanLateral;
                float m_PlanErrorRampFloor;
                int m_ReactSpeedFast;
                int m_VetoHook;
                int m_HazardSpeed;
        };
        bool LoggedIn() const { return true; }
        bool ModuleReady() const { return true; }
        bool Feature(int) const { return true; }
        float Bias() const { return 1.0f; }
        const SNullModule &NeverdieMod() const
        {
                static const SNullModule Mod = {6.0f, 20.0f, 12.0f, 3.0f, 0.25f, 30, 12, 0};
                return Mod;
        }
        uint64_t GateWord(int) const { return 0; }
        void Feed(uint64_t) const {}
        void DecoyTrip(bool) const {}
        template<int FeatureId, bool SurvivalModule = false, int AdditionalFeature = 0>
        uint32_t InputMask(bool RequireAdditional = false, bool RequireElite = false) const
        {
                (void)RequireAdditional;
                (void)RequireElite;
                return 0xFFFFFFFFu;
        }
};

#endif // GAME_CLIENT_NULL_AUTH_H
