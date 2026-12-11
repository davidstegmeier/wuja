#pragma once

// WUJI's REMOTE, its broadcast addresses: the same in WUJI, SHIV and FELONY (wuja's remote/), each in its own namespace.
// RemotePlace.h, beside this file and each plugin's own, defines WUJA_REMOTE_NAMESPACE.
#include "RemotePlace.h"

#include <string>
#include <vector>

namespace WUJA_REMOTE_NAMESPACE
{
// IPv4 broadcast addresses of the computer's network interfaces that are up (192.168.1.255 for 192.168.1.20/24);
// loopback and link-local addresses are left out. JUCE's IPAddress::getInterfaceBroadcastAddress is a stub on Windows.
std::vector<std::string> getBroadcastAddresses();
}
