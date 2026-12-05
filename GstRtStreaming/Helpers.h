#pragma once

#include <string>

#include "Types.h"


namespace GstRtStreaming
{

bool IsMDNSResolveRequired();
bool IsEndOfCandidatesSupported();
bool IsAddTurnServerSupported();
bool IsIceGatheringStateBroken();
bool IsIceAgentAvailable();
bool IsMinMaxRtpPortAvailable();
bool IsTimestamperAvailable();

IceServerType ParseIceServerType(const std::string& iceServer);

void TryResolveMDNSIceCandidate(
    const std::string& candidate,
    std::string* resolvedCandidate);

}
