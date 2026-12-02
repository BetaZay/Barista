#pragma once

#include <array>
#include <atomic>
#include <cstdint>

namespace barista::api::windows
{
struct Endpoint
{
    uint16_t port;
    std::array<uint8_t, 32> key;
};
bool DiscoverEndpoint(Endpoint& endpoint, const std::atomic_bool& stopping);
}
