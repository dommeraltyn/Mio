#ifndef ENGINE_SHARED_MIO_CLIENT_IDENTITY_H
#define ENGINE_SHARED_MIO_CLIENT_IDENTITY_H

namespace MioIdentity
{
struct SProfile
{
    int m_Version;
    const char *m_pVersion;
    bool m_Best;
};
// Best profile: BestProjectTeam/BestClient src/game/version.h and bestclient/version.h.
// Public wire identities, kept consistent for main and managed dummy connections.
inline constexpr SProfile DDNet201{20010, "DDNet 20.1", false};
inline constexpr SProfile DDNet200{20000, "DDNet 20.0", false};
inline constexpr SProfile Best{20011, "BestClient 3.1 closed-beta", true};
inline constexpr SProfile Extra[] = {
    {19020, "DDNet 19.2 (ef67c53f23176082)", false},
    {19080, "TClient 10.8.6 (82d946145072e18f9513ba2427538971)", false},
    {19080, "E-Client v1.6.1 (11b25d0734e731f960ae2f0db49d37a8)", false},
    {19080, "RClient 2.2.2 (15457692727da55839c47254ca16b0e5)", false},
    {19020, "DDNet 19.2 (569d454803266ea3)", false},
    {17030, "Infclass 0.1.8 (82a5364353c06455)", false},
    {16040, "DDNet 16.4 (12250be6a78b2c84)", false},
    {17042, "DDNet 17.4.2 (aa1ee6709d931d77)", false},
    {19030, "FeX 6.1.19.3 (13d551bb30b4195a)", false},
    {2, "FeX 6.1.19.3 (13d551bb30b4195a)", false},
};
inline constexpr const SProfile *Profile(int Mode)
{
    return Mode == 1 ? &DDNet201 : Mode == 2 ? &DDNet200 : Mode == 3 ? &Best : Mode >= 4 && Mode <= 13 ? &Extra[Mode - 4] : nullptr;
}
}
#endif
