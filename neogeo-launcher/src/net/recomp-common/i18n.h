// ArcadeRecomp: stand-in for cps2recomp's recomp-common/i18n.h (English only).
#pragma once

#include <initializer_list>
#include <string>

namespace recomp {
namespace i18n {
    inline const char *Tr(const char *english) { return english; }
    inline std::string Tr(const std::string &english) { return english; }
    // "{}" in turn, or "{1}", "{2}" by number
    inline std::string TrFormat(const char *pattern, std::initializer_list<std::string> args) {
        std::string out;
        size_t next = 0;
        for (const char *at = pattern; *at; at++) {
            if (at[0] == '{' && at[1] == '}') {
                if (next < args.size()) out += *(args.begin() + next);
                next++;
                at++;
            } else if (at[0] == '{' && at[1] >= '1' && at[1] <= '9' && at[2] == '}') {
                const size_t n = static_cast<size_t>(at[1] - '1');
                if (n < args.size()) out += *(args.begin() + n);
                at += 2;
            } else {
                out += *at;
            }
        }
        return out;
    }
} // namespace i18n
using i18n::Tr;
using i18n::TrFormat;
} // namespace recomp
