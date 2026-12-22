#ifndef ENGINE_CLIENT_MIO_PROXY_POOL_H
#define ENGINE_CLIENT_MIO_PROXY_POOL_H
#include "mio_dummy_proxy_protocol.h"
#include <base/str.h>
#include <string>
#include <vector>
namespace MioProxyPool
{
inline bool Decode(const std::string &In,std::string &Out)
{
    Out.clear();
    const auto Hex=[](char C) { return C>='0'&&C<='9'?C-'0':C>='a'&&C<='f'?C-'a'+10:C>='A'&&C<='F'?C-'A'+10:-1; };
    for(size_t n=0;n<In.size();++n) {
        unsigned char C=In[n];
        if(C=='%') { if(n+2>=In.size() || Hex(In[n+1])<0 || Hex(In[n+2])<0) return false; C=Hex(In[n+1])*16+Hex(In[n+2]); n+=2; }
        if(C<=32 || C==127) return false;
        Out+=char(C);
    }
    return true;
}
inline bool Parse(const char *pList,std::vector<CMioDummyProxy> &Out)
{
    Out.clear(); std::string List=pList?pList:"";
    size_t Start=0;
    while(Start<List.size()) {
        size_t End=List.find_first_of(";\n",Start); if(End==std::string::npos) End=List.size();
        auto Item=List.substr(Start,End-Start); Start=End+1;
        const auto First=Item.find_first_not_of(" \t\r"); if(First==std::string::npos) continue;
        Item=Item.substr(First,Item.find_last_not_of(" \t\r")-First+1);
        if(Item.rfind("socks5://",0)==0) Item.erase(0,9);
        else if(Item.find("://")!=std::string::npos) return false;
        if(Item.find_first_of("/?#")!=std::string::npos || Out.size()>=64) return false;
        CMioDummyProxy Setting;
        const auto At=Item.rfind('@');
        if(At!=std::string::npos) {
            const auto Auth=Item.substr(0,At); const auto Colon=Auth.find(':');
            std::string User,Password;
            if(Colon==std::string::npos || !Decode(Auth.substr(0,Colon),User) || !Decode(Auth.substr(Colon+1),Password) ||
                User.empty() || Password.empty() || User.size()>255 || Password.size()>255) return false;
            str_copy(Setting.m_aUser,User.c_str()); str_copy(Setting.m_aPassword,Password.c_str()); Item.erase(0,At+1);
        }
        const auto Colon=Item.rfind(':'); if(Colon==std::string::npos) return false;
        auto Host=Item.substr(0,Colon); const auto Port=Item.substr(Colon+1);
        if(Host.size()>2 && Host.front()=='[' && Host.back()==']') Host=Host.substr(1,Host.size()-2);
        if(Host.empty() || Host.size()>255 || Port.empty() || Port.size()>5) return false;
        str_copy(Setting.m_aHost,Host.c_str()); str_copy(Setting.m_aPort,Port.c_str());
        if(MioProxy::Validate(Setting)) return false;
        Out.push_back(Setting);
    }
    return !Out.empty();
}
inline bool IsBan(const char *pReason)
{
    return pReason && (str_find_nocase(pReason,"banned") || str_find_nocase(pReason,"ip ban") ||
        str_find_nocase(pReason,"ban for") || str_find_nocase(pReason,"забан"));
}
}
#endif
