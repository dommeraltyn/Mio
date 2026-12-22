#ifndef ENGINE_CLIENT_MIO_XRAY_PROCESS_H
#define ENGINE_CLIENT_MIO_XRAY_PROCESS_H

#include "mio_xray_config.h"
#include <base/fs.h>
#include <base/net.h>
#include <base/mem.h>
#include <base/process.h>
#include <base/secure.h>
#include <engine/client.h>

#include <chrono>
#include <filesystem>
#include <fstream>
#include <thread>

// One core per connected slot. Ownership follows the slot through dummy switches.
class CMioXrayProcess
{
    std::filesystem::path m_Directory;
#if !defined(CONF_PLATFORM_ANDROID)
    PROCESS m_Process = INVALID_PROCESS;
#endif
public:
    ~CMioXrayProcess()
    {
#if !defined(CONF_PLATFORM_ANDROID)
        if(m_Process != INVALID_PROCESS) process_kill(m_Process);
#endif
        if(!m_Directory.empty())
        {
            std::error_code Error;
            std::filesystem::remove_all(m_Directory, Error);
        }
    }
    template<class TAlive>
    bool Start(CMioDummyProxy &Settings, const char *pCore, TAlive Alive, std::string &Error)
    {
#if defined(CONF_PLATFORM_ANDROID)
        Error = "Xray-core requires the desktop client";
        return false;
#else
        char aSecret[49]; secure_random_password(aSecret, sizeof(aSecret), 48);
        str_copy(Settings.m_aUser, "mio"); str_copy(Settings.m_aPassword, aSecret);
        // Reserve a candidate loopback TCP port before asking the core to bind it.
        NETADDR Bind{}; Bind.type = NETTYPE_IPV4; Bind.ip[0] = 127; Bind.ip[3] = 1;
        bool Found = false;
        for(int i = 0; i < 32; ++i)
        {
            Bind.port = 20000 + secure_rand_below(40000);
            auto Socket = net_tcp_create(Bind);
            if(Socket) { net_tcp_close(Socket); Found = true; break; }
        }
        if(!Found) { Error = "No free local port for Xray-core"; return false; }
        std::string Config;
        if(!MioXray::Build(Settings.m_aLink, Settings.m_Type, Bind.port, Settings.m_aUser, Settings.m_aPassword, Config, Error)) return false;
        try
        {
            char aDirectoryId[33]; secure_random_password(aDirectoryId, sizeof(aDirectoryId), 32);
            auto Directory = std::filesystem::temp_directory_path() / (std::string("mio-xray-") + aDirectoryId);
            if(!std::filesystem::create_directory(Directory)) { Error = "Could not create private Xray configuration directory"; return false; }
            m_Directory = Directory;
            std::filesystem::permissions(m_Directory, std::filesystem::perms::owner_all, std::filesystem::perm_options::replace);
            const auto File = m_Directory / "config.json";
            { std::ofstream Output(File, std::ios::binary); Output << Config; if(!Output) { Error = "Could not write Xray configuration"; return false; } }
            std::filesystem::permissions(File, std::filesystem::perms::owner_read | std::filesystem::perms::owner_write, std::filesystem::perm_options::replace);
            const std::string Path = File.string();
            const char *apArgs[] = {"run", "-config", Path.c_str()};
            m_Process = process_execute(pCore, EShellExecuteWindowState::BACKGROUND, apArgs, std::size(apArgs));
        }
        catch(const std::filesystem::filesystem_error &) { Error = "Could not prepare private Xray configuration"; return false; }
        if(m_Process == INVALID_PROCESS) { Error = "Could not start Xray-core; check the core path"; return false; }
        while(Alive())
        {
            if(!process_is_alive(m_Process)) { Error = "Xray-core exited; check the link and core path"; return false; }
            NETADDR Local{}; Local.type = NETTYPE_IPV4;
            auto Socket = net_tcp_create(Local);
            if(!Socket) { Error = "Could not open local proxy socket"; return false; }
            net_set_non_blocking(Socket);
            net_tcp_connect(Socket, &Bind);
            int Status = 0;
            for(int i = 0; i < 10 && Alive() && Status == 0; ++i)
            { Status = net_tcp_connect_status(Socket); if(!Status) std::this_thread::sleep_for(std::chrono::milliseconds(10)); }
            net_tcp_close(Socket);
            if(Status == 1)
            {
                str_copy(Settings.m_aHost, "127.0.0.1");
                str_format(Settings.m_aPort, sizeof(Settings.m_aPort), "%d", Bind.port);
                Settings.m_Type = 0;
                mem_zero(Settings.m_aLink, sizeof(Settings.m_aLink));
                return true;
            }
            std::this_thread::sleep_for(std::chrono::milliseconds(25));
        }
        Error = "Xray-core startup timed out";
        return false;
#endif
    }
};
#endif
