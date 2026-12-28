// ESP-NOW (net/now.h) on the web target: a page in a browser has no radio other boards could hear. The API is here so
// that a firmware calling it builds for the web as it is; Start answers Failed, as on a board whose radio is taken.
#include "net/now.h"

namespace CardenzaHAL::Now {

Result Start(const Config&)
{
    return Result::Failed;
}

void Stop() {}

bool Running()
{
    return false;
}

Address Self()
{
    return {};
}

Result Send(const Address&, const void*, std::size_t)
{
    return Result::NotRunning;
}

Result Broadcast(const void*, std::size_t)
{
    return Result::NotRunning;
}

Result AddPeer(const Address&, const uint8_t*)
{
    return Result::NotRunning;
}

void RemovePeer(const Address&) {}

bool Receive(Message&, uint32_t)
{
    return false;
}

Status GetStatus()
{
    return {};
}

}  // namespace CardenzaHAL::Now
