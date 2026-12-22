#ifndef GAME_CLIENT_COMPONENTS_MIO_IRC_H
#define GAME_CLIENT_COMPONENTS_MIO_IRC_H
#include <game/client/component.h>
#include <atomic>
#include <chrono>
#include <deque>
#include <mutex>
#include <string>
#include <thread>
class CMioIrc : public CComponent
{
    std::thread m_Worker;
    std::atomic<bool> m_Stop{false}, m_Done{true}, m_Joined{false};
    std::mutex m_Mutex;
    std::deque<std::string> m_Incoming, m_Outgoing;
    bool m_Attempted=false;
    std::chrono::steady_clock::time_point m_NextConnect{};
    void Post(std::string Text);
    void Connect();
    void Run(std::string Host,int Port,bool Tls,std::string Channel,std::string Nick);
public:
    ~CMioIrc() override;
    int Sizeof() const override { return sizeof(*this); }
    void OnShutdown() override { m_Stop=true; if(m_Worker.joinable()) m_Worker.join(); }
    void OnConsoleInit() override;
    void OnRender() override;
    bool Send(const char *pText);
};
#endif
