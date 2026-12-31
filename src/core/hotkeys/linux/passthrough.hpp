#pragma once
#include <string>

namespace Soundux::Objects
{
    bool sharingWaylandKeys();
    bool keyboardPlaybackBlocked();
    std::string waylandSharingStatus();
    std::string configureWaylandSharing();
}
