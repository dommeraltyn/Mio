#ifndef GAME_CLIENT_COMPONENTS_MUSIC_WIDGET_H
#define GAME_CLIENT_COMPONENTS_MUSIC_WIDGET_H
#include <algorithm>
#include <array>
#include <cmath>
#include <mutex>
#include <optional>
#include <string>

namespace MusicWidget
{
constexpr float Width=320.f;
inline float Height(bool Lyrics) { return Lyrics?134.f:116.f; }
inline float Approach(float Current,float Target,float Dt,float Speed=14.f)
{
    return Current+(Target-Current)*(1.f-std::exp(-std::clamp(Dt,0.f,.1f)*Speed));
}
template<typename T> std::string TrackKey(const T &Track)
{
    return Track.m_PlayerId+"\n"+Track.m_TrackId+"\n"+Track.m_Title+"\n"+Track.m_Artist;
}
// Consume each seek once and discard it if the selected player/track changed.
class CSeekRequest
{
    std::mutex m_Mutex;
    std::string m_Key;
    double m_Seconds=-1;
public:
    void Queue(const std::string &Key,double Seconds)
    {
        if(!std::isfinite(Seconds) || Seconds<0) return;
        std::scoped_lock Lock(m_Mutex);m_Key=Key;m_Seconds=Seconds;
    }
    std::optional<double> Take(const std::string &Key)
    {
        std::scoped_lock Lock(m_Mutex);
        const double Seconds=m_Seconds;m_Seconds=-1;
        return Key==m_Key && Seconds>=0?std::optional<double>(Seconds):std::nullopt;
    }
};
struct SAnimation
{
    std::string m_Key,m_Title,m_Artist,m_OldTitle,m_OldArtist;
    float m_Age=1.f,m_Play=0,m_Progress=0,m_Rotation=0,m_Time=0,m_CardHover=0,m_SeekHover=0;
    std::array<float,3> m_Hover{},m_Press{};
    bool m_Seeking=false;
    float m_SeekRatio=0,m_SeekFeedback=0;
    void Update(const std::string &Key,const std::string &Title,const std::string &Artist,float Progress,bool Playing,float Dt,bool Animate)
    {
        Dt=std::clamp(Dt,0.f,.1f);
        if(Key!=m_Key || Title!=m_Title || Artist!=m_Artist)
        {
            m_OldTitle=m_Title;m_OldArtist=m_Artist;m_Title=Title;m_Artist=Artist;m_Key=Key;
            m_Age=0;m_Progress=Progress;m_Seeking=false;m_SeekFeedback=0;
        }
        m_Age=std::min(1.f,m_Age+Dt/.38f);
        m_Play=Animate?Approach(m_Play,Playing?1.f:0.f,Dt,9.f):(Playing?1.f:0.f);
        m_Progress=Animate && std::abs(Progress-m_Progress)<.04f?Approach(m_Progress,Progress,Dt,12.f):Progress;
        m_Rotation+=Dt*m_Play*.85f;m_Time+=Dt;
        m_SeekFeedback=std::max(0.f,m_SeekFeedback-Dt);
        if(!Animate) m_Age=1.f;
    }
};
}
#endif
