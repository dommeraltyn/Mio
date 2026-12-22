#ifndef BASE_SOCKS5_H
#define BASE_SOCKS5_H
#include "net.h"

#include <cstring>

namespace Socks5
{
	inline bool Same(const NETADDR &A, const NETADDR &B)
	{
		const unsigned Type = A.type & (NETTYPE_IPV4 | NETTYPE_IPV6);
		return Type == (B.type & (NETTYPE_IPV4 | NETTYPE_IPV6)) && A.port == B.port &&
		       (Type == NETTYPE_IPV4 || Type == NETTYPE_IPV6) && std::memcmp(A.ip, B.ip, Type == NETTYPE_IPV4 ? 4 : 16) == 0;
	}
	inline int Encode(unsigned char *pOut, int Capacity, const NETADDR &Peer, const void *pData, int Size)
	{
		const int Type = Peer.type & (NETTYPE_IPV4 | NETTYPE_IPV6);
		const int IpSize = Type == NETTYPE_IPV4 ? 4 : Type == NETTYPE_IPV6 ? 16 :
										     0;
		if(!IpSize || Size < 0 || Capacity < 6 + IpSize || Size > Capacity - 6 - IpSize)
			return -1;
		pOut[0] = pOut[1] = pOut[2] = 0;
		pOut[3] = IpSize == 4 ? 1 : 4;
		std::memcpy(pOut + 4, Peer.ip, IpSize);
		pOut[4 + IpSize] = Peer.port >> 8;
		pOut[5 + IpSize] = Peer.port & 255;
		if(Size)
			std::memcpy(pOut + 6 + IpSize, pData, Size);
		return Size + 6 + IpSize;
	}
	inline int Decode(const unsigned char *pData, int Size, NETADDR &Peer)
	{
		if(Size < 4 || pData[0] || pData[1] || pData[2])
			return -1;
		const int IpSize = pData[3] == 1 ? 4 : pData[3] == 4 ? 16 :
								       0;
		if(!IpSize || Size < 6 + IpSize)
			return -1;
		Peer = {};
		Peer.type = IpSize == 4 ? NETTYPE_IPV4 : NETTYPE_IPV6;
		std::memcpy(Peer.ip, pData + 4, IpSize);
		Peer.port = (int(pData[4 + IpSize]) << 8) | pData[5 + IpSize];
		return 6 + IpSize;
	}
}
#endif
