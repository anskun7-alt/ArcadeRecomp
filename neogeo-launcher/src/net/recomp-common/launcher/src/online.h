// ArcadeRecomp: stand-in for cps2recomp's launcher/src/online.h. Only used to tell the match service this
// machine's addresses on its own networks (ngl_net.cpp has the function).
#pragma once

#include <string>
#include <vector>

namespace launcher {
struct LocalAddress {
    std::string address;
    std::string kind;
};
std::vector<LocalAddress> local_addresses();
} // namespace launcher
