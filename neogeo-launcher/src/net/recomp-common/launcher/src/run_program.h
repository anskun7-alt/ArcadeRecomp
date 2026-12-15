// ArcadeRecomp: stand-in for cps2recomp's launcher/src/run_program.h. netplay.cpp makes its requests to the match
// code service through it (as curl's arguments). Here no request ever leaves this machine: with the service "off"
// none is made, and with the launcher's connection codes (ngl_net.cpp, LocalService) the answers the service would
// give are made up here from the other player's addresses, which the two players passed each other themselves.
#pragma once

#include <filesystem>
#include <string>
#include <vector>

namespace launcher {
// (curl's arguments as netplay.cpp's Http gives them; `out`: the answer's body, a line break and the HTTP status)
int run_program(const std::filesystem::path &program, const std::vector<std::string> &args, std::string *out);
inline std::filesystem::path curl_program() { return {}; }
} // namespace launcher
