#include "mio_irc.h"
#include <engine/console.h>
#include <engine/shared/config.h>
#include <game/client/gameclient.h>
#include <curl/curl.h>
#include <base/str.h>
#include <base/secure.h>
#include <algorithm>
#include <chrono>

namespace {
bool SafeToken(const std::string &Text)
{
    return !Text.empty() && std::all_of(Text.begin(),Text.end(),[](unsigned char c) { return c>32 && c<127 && c!=':' && c!=',' && c!='@' && c!='/' && c!='\\'; });
}
std::string MessageText(std::string Text)
{
    Text.erase(std::remove_if(Text.begin(),Text.end(),[](unsigned char c) { return c<32 || c==127; }),Text.end());
    if(Text.size()>350) { Text.resize(350); str_utf8_fix_truncation(Text.data()); Text.resize(str_length(Text.c_str())); }
    return Text;
}
}
CMioIrc::~CMioIrc() { OnShutdown(); }
void CMioIrc::Post(std::string Text)
{
    std::lock_guard<std::mutex> Lock(m_Mutex);
    if(m_Incoming.size()<128) m_Incoming.push_back(std::move(Text));
}
bool CMioIrc::Send(const char *pText)
{
    auto Text=MessageText(pText);
    if(Text.empty()) return false;
    {
        std::lock_guard<std::mutex> Lock(m_Mutex);
        if(m_Outgoing.size()>=8) { GameClient()->Echo("[IRC] Send queue is full; wait before sending again."); return false; }
        m_Outgoing.push_back(std::move(Text));
    }
    g_Config.m_ClMioIrcEnabled=1;
    if(!m_Joined) {
        if(m_Done) { m_Attempted=false; m_NextConnect={}; }
        GameClient()->Echo("[IRC] Connecting; message queued until channel join.");
    }
    return true;
}
void CMioIrc::Connect()
{
    if(m_Worker.joinable()) { if(!m_Done) return; m_Worker.join(); }
    if(!g_Config.m_ClMioIrcServer[0]) {
        str_copy(g_Config.m_ClMioIrcServer,"irc.libera.chat");
        if(!g_Config.m_ClMioIrcChannel[0] || str_comp(g_Config.m_ClMioIrcChannel,"#mio")==0)
            str_copy(g_Config.m_ClMioIrcChannel,"##mio-client");
    }
    const std::string Host=g_Config.m_ClMioIrcServer,Channel=g_Config.m_ClMioIrcChannel;
    std::string Nick=g_Config.m_ClMioIrcNick;
    if(!SafeToken(Host) || Host.find_first_of("?#%")!=std::string::npos || !SafeToken(Channel) || Channel[0]!='#') {
        Post("[IRC] Set a valid server and #channel in Client > IRC."); return;
    }
    if(Nick.empty()) Nick=g_Config.m_PlayerName;
    for(char &c:Nick) if(!((c>='a'&&c<='z') || (c>='A'&&c<='Z') || (c>='0'&&c<='9') || c=='_')) c='_';
    Nick="Mio_"+Nick.substr(0,16);
    if(!g_Config.m_ClMioIrcNick[0]) {
        unsigned char Random[3]; secure_random_fill(Random,sizeof(Random));
        char Suffix[8]; str_format(Suffix,sizeof(Suffix),"_%02x%02x%02x",Random[0],Random[1],Random[2]);
        Nick+=Suffix;
    }
    m_Stop=false; m_Done=false; m_Joined=false;
    m_Worker=std::thread(&CMioIrc::Run,this,Host,g_Config.m_ClMioIrcPort,g_Config.m_ClMioIrcTls!=0,Channel,Nick);
}
void CMioIrc::OnConsoleInit()
{
    Console()->Register("mio_irc_connect","",CFGFLAG_CLIENT,[](IConsole::IResult *,void *p) { auto *Self=static_cast<CMioIrc *>(p); g_Config.m_ClMioIrcEnabled=1; Self->m_Attempted=false; Self->m_NextConnect={}; },this,"Connect to the configured IRC server");
    Console()->Register("mio_irc_disconnect","",CFGFLAG_CLIENT,[](IConsole::IResult *,void *p) { g_Config.m_ClMioIrcEnabled=0; static_cast<CMioIrc *>(p)->m_Stop=true; },this,"Disconnect IRC");
    Console()->Register("irc","r[message]",CFGFLAG_CLIENT,[](IConsole::IResult *r,void *p) { static_cast<CMioIrc *>(p)->Send(r->GetString(0)); },this,"Send to IRC from game chat: :irc message");
}
void CMioIrc::OnRender()
{
    if(!g_Config.m_ClMioIrcEnabled) {
        m_Stop=true; m_Attempted=false; m_NextConnect={};
        std::lock_guard<std::mutex> Lock(m_Mutex);
        m_Outgoing.clear();
    }
    else if(m_Done && std::chrono::steady_clock::now()>=m_NextConnect) {
        m_Attempted=true;
        m_NextConnect=std::chrono::steady_clock::now()+std::chrono::seconds(15);
        Connect();
    }
    std::deque<std::string> Messages;
    { std::lock_guard<std::mutex> Lock(m_Mutex); Messages.swap(m_Incoming); }
    for(const auto &Message:Messages) GameClient()->Echo(Message.c_str());
}
void CMioIrc::Run(std::string Host,int Port,bool Tls,std::string Channel,std::string Nick)
{
    CURL *Curl=curl_easy_init();
    if(!Curl) { Post("[IRC] Network initialization failed."); m_Done=true; return; }
    const std::string Url=std::string(Tls?"https://":"http://")+Host+":"+std::to_string(Port);
    curl_easy_setopt(Curl,CURLOPT_URL,Url.c_str());
    curl_easy_setopt(Curl,CURLOPT_PROXY,"");
    curl_easy_setopt(Curl,CURLOPT_CONNECT_ONLY,1L);
    curl_easy_setopt(Curl,CURLOPT_CONNECTTIMEOUT_MS,10000L);
    curl_easy_setopt(Curl,CURLOPT_NOSIGNAL,1L);
    curl_easy_setopt(Curl,CURLOPT_SSL_VERIFYPEER,1L);
    curl_easy_setopt(Curl,CURLOPT_SSL_VERIFYHOST,2L);
    curl_easy_setopt(Curl,CURLOPT_NOPROGRESS,0L);
    curl_easy_setopt(Curl,CURLOPT_XFERINFODATA,this);
    curl_easy_setopt(Curl,CURLOPT_XFERINFOFUNCTION,+[](void *Data,curl_off_t,curl_off_t,curl_off_t,curl_off_t)->int { return static_cast<CMioIrc *>(Data)->m_Stop?1:0; });
    const auto Result=curl_easy_perform(Curl);
    if(Result!=CURLE_OK) { if(!m_Stop) Post(std::string("[IRC] Connection failed: ")+curl_easy_strerror(Result)); curl_easy_cleanup(Curl); m_Done=true; return; }
    Post("[IRC] Connected; registering...");
    std::string Out="NICK "+Nick+"\r\nUSER "+Nick+" 0 * :Mio Client\r\n",Input;
    size_t Sent=0; int NickRetries=0;
    auto LastMessage=std::chrono::steady_clock::now();
    const auto Started=LastMessage;
    bool Registered=false,Failed=false;
    while(!m_Stop && !Failed) {
        const auto Now=std::chrono::steady_clock::now();
        if(!Registered && Now-Started>std::chrono::seconds(20)) { Post("[IRC] Registration timed out."); break; }
        if(Sent==Out.size()) {
            Out.clear(); Sent=0;
            if(m_Joined && Now-LastMessage>=std::chrono::milliseconds(800)) {
                std::string Message;
                { std::lock_guard<std::mutex> Lock(m_Mutex); if(!m_Outgoing.empty()) { Message=std::move(m_Outgoing.front()); m_Outgoing.pop_front(); } }
                if(!Message.empty()) { Out="PRIVMSG "+Channel+" :"+Message+"\r\n"; Post("[IRC] <"+Nick+"> "+Message); LastMessage=Now; }
            }
        }
        if(Sent<Out.size()) {
            size_t Count=0; const auto Code=curl_easy_send(Curl,Out.data()+Sent,Out.size()-Sent,&Count);
            if(Code!=CURLE_OK && Code!=CURLE_AGAIN) break;
            Sent+=Count;
        }
        char Buffer[4096]; size_t Count=0;
        const auto Code=curl_easy_recv(Curl,Buffer,sizeof(Buffer),&Count);
        if(Code==CURLE_OK && Count==0) break;
        if(Code!=CURLE_OK && Code!=CURLE_AGAIN) break;
        if(Count) Input.append(Buffer,Count);
        if(Input.size()>65536) break;
        size_t End;
        while((End=Input.find('\n'))!=std::string::npos) {
            std::string Line=Input.substr(0,End); Input.erase(0,End+1);
            if(!Line.empty() && Line.back()=='\r') Line.pop_back();
            if(Line.rfind("PING ",0)==0) { Out+="PONG "+Line.substr(5)+"\r\n"; continue; }
            const size_t Space=Line.find(' '); const size_t Body=Line.find(" :",Space);
            const std::string Command=Space==std::string::npos?"":Line.substr(Space+1,Line.find(' ',Space+1)-Space-1);
            if(Command=="001") { Registered=true; Out+="JOIN "+Channel+"\r\n"; }
            else if(Command=="433" && NickRetries++<3) { Nick+="_"; Out+="NICK "+Nick+"\r\n"; }
            else if(Command=="366") { m_Joined=true; Post("[IRC] Joined "+Channel+". Send with :irc message"); }
            else if(Command=="PRIVMSG" && Body!=std::string::npos && str_comp_nocase(Line.substr(Space+9,Body-Space-9).c_str(),Channel.c_str())==0) {
                const size_t Bang=Line.find('!');
                const std::string From=Line.substr(1,(Bang==std::string::npos?Space:Bang)-1);
                Post("[IRC] <"+From+"> "+MessageText(Line.substr(Body+2)));
            } else if(Line.rfind("ERROR",0)==0 || Command=="403" || Command=="471" || Command=="473" || Command=="474" || Command=="475" || Command=="464") { Post("[IRC] Server rejected registration or channel join."); Failed=true; }
        }
        std::this_thread::sleep_for(std::chrono::milliseconds(20));
    }
    curl_easy_cleanup(Curl); m_Joined=false;
    Post("[IRC] Disconnected; reconnecting while IRC is enabled."); m_Done=true;
}
