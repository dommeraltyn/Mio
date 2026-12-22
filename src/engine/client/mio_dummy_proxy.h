#ifndef ENGINE_CLIENT_MIO_DUMMY_PROXY_H
#define ENGINE_CLIENT_MIO_DUMMY_PROXY_H
#include "mio_dummy_proxy_protocol.h"
#include "mio_xray_process.h"

#include <base/net.h>
#include <base/system.h>
#include <base/time.h>

#include <engine/shared/jobs.h>

#include <chrono>
#include <cstring>
#include <thread>
#include <vector>

// DNS and SOCKS negotiation run in an engine worker, never in the game loop.
class CSocks5AssociateJob : public IJob
{
	CMioDummyProxy m_Settings;
	std::string m_Core;
	std::shared_ptr<CMioXrayProcess> m_pCore;
	NETSOCKET m_Control = nullptr;
	int64_t m_Deadline = 0;
	bool Alive() const { return State() != STATE_ABORTED && time_get() < m_Deadline; }
	bool Transfer(void *pData, int Size, bool Send)
	{
		int Offset = 0;
		while(Offset < Size && Alive())
		{
			const int Count = Send ? net_tcp_send(m_Control, static_cast<unsigned char *>(pData) + Offset, Size - Offset) :
						 net_tcp_recv(m_Control, static_cast<unsigned char *>(pData) + Offset, Size - Offset);
			if(Count > 0)
				Offset += Count;
			else if(!Send && Count == 0)
				return Fail("Proxy closed the connection");
			else if(Count < 0 && !net_would_block())
				return Fail("Proxy TCP connection failed");
			else
				std::this_thread::sleep_for(std::chrono::milliseconds(5));
		}
		return Offset == Size || Fail("Proxy handshake timed out");
	}
	bool Fail(const char *pError)
	{
		str_copy(m_aError, pError);
		return false;
	}
	void Run() override
	{
		m_Deadline = time_get() + time_freq() * 10;
        if(m_Settings.m_Type != 0)
        {
            m_pCore = std::make_shared<CMioXrayProcess>();
            std::string Error;
            if(!m_pCore->Start(m_Settings, m_Core.c_str(), [this] { return Alive(); }, Error))
            { Fail(Error.c_str()); return; }
        }
		NETADDR Proxy{};
		if(net_host_lookup(m_Settings.m_aHost, &Proxy, NETTYPE_IPV4 | NETTYPE_IPV6))
		{
			Fail("Proxy host lookup failed");
			return;
		}
		if(!Alive())
		{
			Fail("Proxy host lookup timed out");
			return;
		}
		Proxy.port = str_toint(m_Settings.m_aPort);
		NETADDR Bind{};
		Bind.type = Proxy.type;
		m_Control = net_tcp_create(Bind);
		if(!m_Control)
		{
			Fail("Could not open proxy TCP socket");
			return;
		}
		net_set_non_blocking(m_Control);
		if(net_tcp_connect(m_Control, &Proxy) == -2)
		{
			Fail("Proxy address family is unavailable");
			return;
		}
		int Status = 0;
		while(Alive() && (Status = net_tcp_connect_status(m_Control)) == 0)
			std::this_thread::sleep_for(std::chrono::milliseconds(5));
		if(Status != 1 || !Alive())
		{
			Fail("Could not connect to proxy within 10 seconds");
			return;
		}
		if(!MioProxy::Associate(m_Settings, Proxy, m_Relay, [this](void *pData, int Size, bool Send) { return Transfer(pData, Size, Send); }, [](const char *pHost, NETADDR &Address) { return net_host_lookup(pHost, &Address, NETTYPE_IPV4 | NETTYPE_IPV6) == 0; }, [this](const char *pError) { return Fail(pError); }))
			return;
		if(!Alive())
		{
			Fail("Proxy handshake timed out");
			return;
		}
		m_Success = true;
		mem_zero(m_Settings.m_aPassword, sizeof(m_Settings.m_aPassword));
		m_Settings = {};
	}

public:
	NETADDR m_Relay{};
	bool m_Success = false;
	char m_aError[128]{};
	explicit CSocks5AssociateJob(const CMioDummyProxy &Settings, std::string Core = {}) : m_Settings(Settings), m_Core(std::move(Core)) { Abortable(true); }
	~CSocks5AssociateJob() override
	{
		if(m_Control)
			net_tcp_close(m_Control);
		mem_zero(m_Settings.m_aPassword, sizeof(m_Settings.m_aPassword));
		m_Settings = {};
	}
	std::shared_ptr<CMioXrayProcess> TakeCore() { return std::move(m_pCore); }
	NETSOCKET TakeControl()
	{
		auto Socket = m_Control;
		m_Control = nullptr;
		return Socket;
	}
};
#endif
