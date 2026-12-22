#ifndef ENGINE_CLIENT_MIO_DUMMY_PROXY_PROTOCOL_H
#define ENGINE_CLIENT_MIO_DUMMY_PROXY_PROTOCOL_H
#include <base/net.h>

#include <engine/client.h>

#include <cstring>
#include <vector>
namespace MioProxy
{
	inline const char *Validate(const CMioDummyProxy &Settings)
	{
		if(Settings.m_Type < 0 || Settings.m_Type > 2) return "Select a valid proxy protocol";
		if(Settings.m_Type != 0)
		{
			if(!Settings.m_aLink[0]) return "Paste a VLESS or VMess connection link";
			const char *pPrefix = Settings.m_Type == 1 ? "vless://" : "vmess://";
			return std::strncmp(Settings.m_aLink, pPrefix, 8) ? "Link protocol does not match the selected proxy type" : nullptr;
		}
		if(!Settings.m_aHost[0])
			return nullptr;
		for(const char *p = Settings.m_aHost; *p; ++p)
			if(static_cast<unsigned char>(*p) <= 32 || *p == '/' || *p == '@')
				return "Enter only the proxy host; use the separate port and login fields";
		int Port = 0;
		if(!Settings.m_aPort[0])
			return "Enter a SOCKS5 port from 1 to 65535";
		for(const char *p = Settings.m_aPort; *p; ++p)
		{
			if(*p < '0' || *p > '9')
				return "Enter a SOCKS5 port from 1 to 65535";
			Port = Port * 10 + *p - '0';
		}
		if(Port < 1 || Port > 65535)
			return "Enter a SOCKS5 port from 1 to 65535";
		if(bool(Settings.m_aUser[0]) != bool(Settings.m_aPassword[0]))
			return "Enter both proxy username and password, or leave both empty";
		return nullptr;
	}

	template<class TTransfer, class TResolve, class TFail>
	bool Associate(const CMioDummyProxy &Settings, const NETADDR &Proxy, NETADDR &Relay,
		TTransfer Transfer, TResolve Resolve, TFail Fail)
	{
		const bool Auth = Settings.m_aUser[0] != 0;
		unsigned char aHello[] = {5, 1, static_cast<unsigned char>(Auth ? 2 : 0)};
		unsigned char aReply[4];
		if(!Transfer(aHello, sizeof(aHello), true) || !Transfer(aReply, 2, false))
			return false;
		if(aReply[0] != 5 || aReply[1] != (Auth ? 2 : 0))
		{
			Fail("Proxy rejected the authentication method");
			return false;
		}
		if(Auth)
		{
			std::vector<unsigned char> Request{1, static_cast<unsigned char>(std::strlen(Settings.m_aUser))};
			Request.insert(Request.end(), Settings.m_aUser, Settings.m_aUser + std::strlen(Settings.m_aUser));
			Request.push_back(std::strlen(Settings.m_aPassword));
			Request.insert(Request.end(), Settings.m_aPassword, Settings.m_aPassword + std::strlen(Settings.m_aPassword));
			const bool Ok = Transfer(Request.data(), Request.size(), true) && Transfer(aReply, 2, false);
			std::memset(Request.data(), 0, Request.size());
			if(!Ok)
				return false;
			if(aReply[0] != 1 || aReply[1] != 0)
			{
				Fail("Proxy username or password rejected");
				return false;
			}
		}
		unsigned char aAssociate[] = {5, 3, 0, 1, 0, 0, 0, 0, 0, 0};
		if(!Transfer(aAssociate, sizeof(aAssociate), true) || !Transfer(aReply, 4, false))
			return false;
		if(aReply[0] != 5 || aReply[1] || aReply[2])
		{
			Fail("Proxy does not allow SOCKS5 UDP ASSOCIATE");
			return false;
		}
		unsigned char aAddress[258]{};
		if(aReply[3] == 1 || aReply[3] == 4)
		{
			const int IpSize = aReply[3] == 1 ? 4 : 16;
			if(!Transfer(aAddress, IpSize + 2, false))
				return false;
			Relay.type = IpSize == 4 ? NETTYPE_IPV4 : NETTYPE_IPV6;
			std::memcpy(Relay.ip, aAddress, IpSize);
			Relay.port = (int(aAddress[IpSize]) << 8) | aAddress[IpSize + 1];
			bool Wildcard = true;
			for(int i = 0; i < IpSize; ++i)
				Wildcard &= aAddress[i] == 0;
			if(Wildcard)
			{
				const auto Port = Relay.port;
				Relay = Proxy;
				Relay.port = Port;
			}
		}
		else if(aReply[3] == 3)
		{
			unsigned char Length;
			if(!Transfer(&Length, 1, false))
				return false;
			if(!Length)
				return Fail("Proxy returned an empty relay hostname");
			if(!Transfer(aAddress, int(Length) + 2, false))
				return false;
			char aHost[256];
			std::memcpy(aHost, aAddress, Length);
			aHost[Length] = 0;
			if(std::strlen(aHost) != Length || !Resolve(aHost, Relay))
			{
				Fail("Proxy UDP relay lookup failed");
				return false;
			}
			Relay.port = (int(aAddress[Length]) << 8) | aAddress[Length + 1];
		}
		else
		{
			Fail("Proxy returned an unsupported UDP relay address");
			return false;
		}
		if(!Relay.port)
		{
			Fail("Proxy returned a zero UDP relay port");
			return false;
		}
		return true;
	}
}
#endif
