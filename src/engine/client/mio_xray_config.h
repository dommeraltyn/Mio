#ifndef ENGINE_CLIENT_MIO_XRAY_CONFIG_H
#define ENGINE_CLIENT_MIO_XRAY_CONFIG_H

#include <base/str.h>
#include <engine/shared/json.h>
#include <engine/shared/jsonwriter.h>

#include <algorithm>
#include <map>
#include <memory>
#include <string>
#include <vector>

namespace MioXray
{
inline std::string Quote(const std::string &Value)
{
    CJsonStringWriter Writer;
    Writer.WriteStrValue(Value.c_str());
    return Writer.GetOutputString();
}
inline bool DecodeUrl(const std::string &In, std::string &Out)
{
    Out.clear();
    auto Hex = [](char C) { return C >= '0' && C <= '9' ? C - '0' : C >= 'a' && C <= 'f' ? C - 'a' + 10 : C >= 'A' && C <= 'F' ? C - 'A' + 10 : -1; };
    for(size_t i = 0; i < In.size(); ++i)
    {
        unsigned char C = In[i];
        if(C == '%')
        {
            if(i + 2 >= In.size() || Hex(In[i + 1]) < 0 || Hex(In[i + 2]) < 0) return false;
            C = Hex(In[i + 1]) * 16 + Hex(In[i + 2]); i += 2;
        }
        if(C < 32 || C == 127) return false;
        Out += char(C);
    }
    return true;
}
inline bool PortNumber(const std::string &Value, int &Port)
{
    if(Value.empty() || Value.size() > 5) return false;
    Port = 0;
    for(char C : Value) { if(C < '0' || C > '9') return false; Port = Port * 10 + C - '0'; }
    return Port >= 1 && Port <= 65535;
}

// Import standard VLESS URIs and VMess base64 JSON without executing their content.
inline bool Build(const char *pLink, int Type, int LocalPort, const std::string &Login, const std::string &Password, std::string &Config, std::string &Error)
{
    Config.clear(); Error.clear();
    auto Fail = [&](const char *pError) { Error = pError; return false; };
    const std::string Link(pLink);
    std::map<std::string, std::string> V;
    std::string Host, Id, PortText, Encryption = "none", Cipher = "auto";
    if(Type == 1)
    {
        if(Link.rfind("vless://", 0) != 0) return Fail("Paste a vless:// link for VLESS");
        const size_t End = Link.find_first_of("?#", 8);
        std::string Authority = Link.substr(8, End == std::string::npos ? End : End - 8);
        const size_t At = Authority.rfind('@');
        if(At == std::string::npos || !DecodeUrl(Authority.substr(0, At), Id)) return Fail("VLESS link is missing a user ID");
        Authority.erase(0, At + 1);
        if(Authority.empty()) return Fail("VLESS link is missing its server");
        if(Authority[0] == '[')
        {
            const size_t Close = Authority.find(']');
            if(Close == std::string::npos || Close + 1 >= Authority.size() || Authority[Close + 1] != ':') return Fail("Invalid IPv6 proxy address");
            Host = Authority.substr(1, Close - 1); PortText = Authority.substr(Close + 2);
        }
        else
        {
            const size_t Colon = Authority.rfind(':');
            if(Colon == std::string::npos) return Fail("VLESS link is missing a port");
            Host = Authority.substr(0, Colon); PortText = Authority.substr(Colon + 1);
        }
        if(End != std::string::npos && Link[End] == '?')
        {
            const auto Fragment = Link.find('#', End);
            std::string Query = Link.substr(End + 1, Fragment == std::string::npos ? Fragment : Fragment - End - 1);
            for(size_t Pos = 0; Pos < Query.size();)
            {
                size_t Next = Query.find('&', Pos); if(Next == std::string::npos) Next = Query.size();
                const auto Pair = Query.substr(Pos, Next - Pos); const auto Equal = Pair.find('=');
                if(Equal != std::string::npos)
                {
                    std::string Key, Value;
                    if(!DecodeUrl(Pair.substr(0, Equal), Key) || !DecodeUrl(Pair.substr(Equal + 1), Value)) return Fail("Invalid percent encoding in proxy link");
                    V[Key] = Value;
                }
                Pos = Next + 1;
            }
        }
        if(!V["encryption"].empty()) Encryption = V["encryption"];
    }
    else if(Type == 2)
    {
        if(Link.rfind("vmess://", 0) != 0) return Fail("Paste a vmess:// link for VMess");
        std::string Encoded = Link.substr(8, Link.find('#', 8) == std::string::npos ? std::string::npos : Link.find('#', 8) - 8);
        std::replace(Encoded.begin(), Encoded.end(), '-', '+'); std::replace(Encoded.begin(), Encoded.end(), '_', '/');
        while(Encoded.size() % 4) Encoded += '=';
        std::vector<char> Decoded(Encoded.size() + 1);
        const int Size = str_base64_decode(Decoded.data(), Decoded.size() - 1, Encoded.c_str());
        if(Size <= 0) return Fail("Invalid VMess base64 data");
        std::unique_ptr<json_value, decltype(&json_value_free)> Json(json_parse(Decoded.data(), Size), json_value_free);
        if(!Json || Json->type != json_object) return Fail("VMess link must contain a JSON object");
        auto Get = [&](const char *pName) -> std::string {
            const auto &Value = (*Json)[pName];
            if(Value.type == json_string) return std::string(Value.u.string.ptr, Value.u.string.length);
            if(Value.type == json_integer) return std::to_string(Value.u.integer);
            return {};
        };
        Host = Get("add"); Id = Get("id"); PortText = Get("port");
        V["type"] = Get("net"); V["security"] = Get("tls"); V["sni"] = Get("sni");
        V["host"] = Get("host"); V["path"] = Get("path"); V["alpn"] = Get("alpn"); V["fp"] = Get("fp");
        V["serviceName"] = Get("path");
        if(!Get("scy").empty()) Cipher = Get("scy");
        if(!Get("aid").empty() && Get("aid") != "0") return Fail("VMess requires AEAD (alterId 0)");
        if(!Get("type").empty() && Get("type") != "none") return Fail("VMess transport header type is unsupported");
    }
    else return Fail("Choose VLESS or VMess");
    int Port;
    if(!PortNumber(PortText, Port)) return Fail("Proxy port must be from 1 to 65535");
    if(Host.empty() || Id.empty() || Host.find_first_of(" /@\\\t\r\n") != std::string::npos || Id.find('\0') != std::string::npos) return Fail("Proxy link has an invalid server or user ID");
    std::string Network = V["type"].empty() ? "tcp" : V["type"];
    if(Network == "raw") Network = "tcp";
    if(Network != "tcp" && Network != "ws" && Network != "grpc" && Network != "httpupgrade" && Network != "xhttp") return Fail("Supported transports: TCP, WS, gRPC, HTTPUpgrade, XHTTP");
    std::string Security = V["security"].empty() ? "none" : V["security"];
    if(Security != "none" && Security != "tls" && Security != "reality") return Fail("Supported transport security: none, TLS, REALITY");
    if(Type == 2 && Security == "reality") return Fail("REALITY requires VLESS");
    if(!V["headerType"].empty() && V["headerType"] != "none") return Fail("TCP header obfuscation is unsupported");
    if(!V["flow"].empty() && V["flow"] != "xtls-rprx-vision") return Fail("Unsupported VLESS flow");
    const auto Q = [](const std::string &S) { return Quote(S); };
    std::string User = "\"id\":" + Q(Id);
    if(Type == 1) User += ",\"encryption\":" + Q(Encryption) + ",\"flow\":" + Q(V["flow"]);
    else User += ",\"security\":" + Q(Cipher);
    std::string Stream = "\"network\":" + Q(Network) + ",\"security\":" + Q(Security);
    const std::string Sni = V["sni"].empty() ? Host : V["sni"];
    if(Security == "tls")
    {
        Stream += ",\"tlsSettings\":{\"serverName\":" + Q(Sni) + ",\"fingerprint\":" + Q(V["fp"].empty() ? "chrome" : V["fp"]);
        if(!V["alpn"].empty())
        {
            Stream += ",\"alpn\":[";
            size_t Pos = 0;
            while(Pos < V["alpn"].size())
            {
                auto End = V["alpn"].find(',', Pos); if(End == std::string::npos) End = V["alpn"].size();
                if(Pos) Stream += ',';
                Stream += Q(V["alpn"].substr(Pos, End - Pos)); Pos = End + 1;
            }
            Stream += ']';
        }
        Stream += '}';
    }
    if(Security == "reality")
    {
        if(V["pbk"].empty()) return Fail("REALITY link is missing its public key");
        Stream += ",\"realitySettings\":{\"serverName\":" + Q(Sni) + ",\"fingerprint\":" + Q(V["fp"].empty() ? "chrome" : V["fp"]) + ",\"publicKey\":" + Q(V["pbk"]) + ",\"shortId\":" + Q(V["sid"]) + ",\"spiderX\":" + Q(V["spx"]) + "}";
    }
    if(Network == "ws") Stream += ",\"wsSettings\":{\"path\":" + Q(V["path"].empty() ? "/" : V["path"]) + ",\"headers\":{\"Host\":" + Q(V["host"].empty() ? Host : V["host"]) + "}}";
    if(Network == "grpc") Stream += ",\"grpcSettings\":{\"serviceName\":" + Q(V["serviceName"]) + ",\"multiMode\":" + std::string(V["mode"] == "multi" ? "true" : "false") + "}";
    if(Network == "httpupgrade" || Network == "xhttp")
        Stream += ",\"" + Network + "Settings\":{\"path\":" + Q(V["path"].empty() ? "/" : V["path"]) + ",\"host\":" + Q(V["host"].empty() ? Host : V["host"]) + (Network == "xhttp" ? ",\"mode\":" + Q(V["mode"].empty() ? "auto" : V["mode"]) : "") + "}";
    Config = "{\"log\":{\"loglevel\":\"none\"},\"inbounds\":[{\"listen\":\"127.0.0.1\",\"port\":" + std::to_string(LocalPort) + ",\"protocol\":\"socks\",\"settings\":{\"auth\":\"password\",\"accounts\":[{\"user\":" + Q(Login) + ",\"pass\":" + Q(Password) + "}],\"udp\":true,\"ip\":\"127.0.0.1\"}}],\"outbounds\":[{\"protocol\":" + Q(Type == 1 ? "vless" : "vmess") + ",\"settings\":{\"vnext\":[{\"address\":" + Q(Host) + ",\"port\":" + std::to_string(Port) + ",\"users\":[{" + User + "}]}]},\"streamSettings\":{" + Stream + "}}]}";
    return true;
}
}
#endif
