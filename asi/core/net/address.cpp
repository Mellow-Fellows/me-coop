// Copyright © 2026 Konstantin Köppe and Dominik König (Mellow Fellows) and contributors (see CONTRIBUTORS)
// SPDX-License-Identifier: LicenseRef-MellowFellows-Noncommercial-1.0
// See LICENSE.md.
#include "core/net/address.hpp"

#include <winsock2.h>
#include <ws2tcpip.h>
#include <iphlpapi.h>

#include <cstdio>
#include <cstdlib>

#include "core/session/protocol.hpp"

namespace netaddr {

std::string Local() {
    ULONG size = 16 * 1024;
    std::string best;
    for (int attempt = 0; attempt < 2; ++attempt) {
        std::string buffer(size, '\0');
        auto* list = reinterpret_cast<IP_ADAPTER_ADDRESSES*>(buffer.data());
        ULONG r = GetAdaptersAddresses(AF_INET, GAA_FLAG_SKIP_ANYCAST | GAA_FLAG_SKIP_MULTICAST | GAA_FLAG_SKIP_DNS_SERVER, nullptr, list, &size);
        if (r == ERROR_BUFFER_OVERFLOW) continue;
        if (r != NO_ERROR) return {};
        for (auto* a = list; a; a = a->Next) {
            if (a->OperStatus != IfOperStatusUp || a->IfType == IF_TYPE_SOFTWARE_LOOPBACK) continue;
            for (auto* u = a->FirstUnicastAddress; u; u = u->Next) {
                auto const* in = reinterpret_cast<sockaddr_in const*>(u->Address.lpSockaddr);
                unsigned char const* b = reinterpret_cast<unsigned char const*>(&in->sin_addr);
                if (b[0] == 127 || (b[0] == 169 && b[1] == 254)) continue;
                char text[32];
                snprintf(text, sizeof text, "%u.%u.%u.%u", b[0], b[1], b[2], b[3]);
                bool lan = b[0] == 10 || (b[0] == 192 && b[1] == 168) || (b[0] == 172 && b[1] >= 16 && b[1] <= 31);
                if (best.empty() || lan) best = text;
                if (lan) return best;
            }
        }
        break;
    }
    return best;
}

void Split(std::string const& typed, std::string* host, uint16_t* port) {
    *host = typed, *port = mecoop::proto::kDefaultPort;
    size_t const colon = typed.rfind(':');
    if (colon == std::string::npos || typed.find(':') != colon) return;
    char* end = nullptr;
    unsigned long const p = strtoul(typed.c_str() + colon + 1, &end, 10);
    if (colon + 1 == typed.size() || *end || !p || p > 65535) return;
    *host = typed.substr(0, colon), *port = static_cast<uint16_t>(p);
}

}
