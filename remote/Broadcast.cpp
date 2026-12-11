// System headers only (no JUCE): winsock2.h has to come before anything that includes windows.h
#include "remote/Broadcast.h"

#ifdef _WIN32
 #ifndef NOMINMAX
  #define NOMINMAX
 #endif
 #include <winsock2.h>
 #include <ws2tcpip.h>
 #include <iphlpapi.h>
 #pragma comment (lib, "iphlpapi.lib")
 #pragma comment (lib, "ws2_32.lib")
#else
 #include <arpa/inet.h>
 #include <ifaddrs.h>
 #include <net/if.h>
 #include <netinet/in.h>
#endif

#include <algorithm>
#include <cstdint>

namespace WUJA_REMOTE_NAMESPACE
{
std::vector<std::string> getBroadcastAddresses()
{
    std::vector<std::string> result;

    // Address and mask in host byte order
    auto add = [&result] (uint32_t address, uint32_t mask)
    {
        if ((address >> 24) == 127 || (address >> 16) == 0xa9fe || mask == 0 || ~mask < 3)
            return;

        const uint32_t b = address | ~mask;
        const auto text = std::to_string (b >> 24) + "." + std::to_string ((b >> 16) & 255) + "."
                        + std::to_string ((b >> 8) & 255) + "." + std::to_string (b & 255);
        if (std::find (result.begin(), result.end(), text) == result.end())
            result.push_back (text);
    };

   #ifdef _WIN32
    ULONG size = 16 * 1024;
    std::vector<unsigned char> buffer;
    for (int attempt = 0; attempt < 3; ++attempt)
    {
        buffer.resize (size);
        auto* adapters = reinterpret_cast<IP_ADAPTER_ADDRESSES*> (buffer.data());
        const auto status = GetAdaptersAddresses (AF_INET, GAA_FLAG_SKIP_ANYCAST | GAA_FLAG_SKIP_MULTICAST | GAA_FLAG_SKIP_DNS_SERVER,
                                                  nullptr, adapters, &size);
        if (status == ERROR_BUFFER_OVERFLOW)
            continue;
        if (status != NO_ERROR)
            break;

        for (auto* adapter = adapters; adapter != nullptr; adapter = adapter->Next)
        {
            if (adapter->OperStatus != IfOperStatusUp)
                continue;

            for (auto* unicast = adapter->FirstUnicastAddress; unicast != nullptr; unicast = unicast->Next)
            {
                const auto* address = reinterpret_cast<const sockaddr_in*> (unicast->Address.lpSockaddr);
                const auto prefix = unicast->OnLinkPrefixLength;
                if (address->sin_family == AF_INET && prefix > 0 && prefix <= 30)
                    add (ntohl (address->sin_addr.s_addr), 0xffffffffu << (32 - prefix));
            }
        }
        break;
    }
   #else
    ifaddrs* list = nullptr;
    if (getifaddrs (&list) == 0)
    {
        for (auto* i = list; i != nullptr; i = i->ifa_next)
            if (i->ifa_addr != nullptr && i->ifa_netmask != nullptr && i->ifa_addr->sa_family == AF_INET && (i->ifa_flags & IFF_UP) != 0)
                add (ntohl (reinterpret_cast<const sockaddr_in*> (i->ifa_addr)->sin_addr.s_addr),
                     ntohl (reinterpret_cast<const sockaddr_in*> (i->ifa_netmask)->sin_addr.s_addr));
        freeifaddrs (list);
    }
   #endif

    return result;
}
}
