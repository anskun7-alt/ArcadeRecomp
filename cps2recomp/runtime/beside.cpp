// SPDX-License-Identifier: GPL-3.0-only
// Copyright (C) 2026 Tommy McLeroy. Part of cps2recomp.
//
// What stands beside the board's picture (beside.h).
#include "beside.h"

#include "machine.h"

#include <algorithm>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <vector>

namespace cps2recomp::beside {

namespace {
    constexpr int kColumns = 128;
    // An object list as Video::LatchObjects has it: its words in use
    using List = std::vector<uint16_t>;
    // Where the game makes its lists: a CPS-2's two banks of object memory, or a CPS-1's places in video memory, the last
    // three that its register named
    constexpr int kPlaces = 3;
    struct Place {
        int64_t at = -1; // (a CPS-2's bank; a CPS-1's address in video memory; -1: none)
        std::vector<uint8_t> before, second;
        List copy;
        bool made = false; // (the copy has made a list there)
    } g_places[kPlaces];
    // The last frames' lists: the board's, and the copy's of the same frame. So many that those from before a frame put back
    // (a rollback's, run-ahead's) are still there when it runs again: its picture is made from them
    struct Pair {
        List board, copy;
    };
    constexpr int kKept = 24;
    Pair g_kept[kKept];
    int g_newest = 0;
    bool g_want = false, g_looking = false;
    int g_shift = 0;
    // (for tests, CPS2RECOMP_BESIDE_SAY=1: how it went, every 60 lists)
    uint64_t g_lists = 0, g_found = 0, g_fuller = 0, g_more = 0, g_not = 0;

    size_t Bytes(const Machine &machine) {
        return machine.Cps1() ? Machine::kCps1List : 0x2000;
    }
    const uint8_t *Memory(const Machine &machine, int64_t at) {
        return machine.Cps1() ? &machine.videoRam[static_cast<size_t>(at)] : &machine.objectRam[at ? 0x2000 : 0];
    }
    // The list there, up to the entry that ends it
    List Read(const Machine &machine, int64_t at) {
        const uint8_t *bytes = Memory(machine, at);
        const uint8_t *second = machine.Cps1() ? nullptr : machine.SecondHalfOf(static_cast<int>(at));
        const size_t words = Bytes(machine) / 2;
        List list;
        list.reserve(words);
        for (size_t n = 0; n < words; n += 4) {
            uint16_t entry[4];
            for (int k = 0; k < 4; k++) {
                entry[k] = static_cast<uint16_t>((bytes[(n + k) * 2] << 8) | bytes[(n + k) * 2 + 1]);
            }
            if (second) {
                entry[1] = native_video::WithSecondHalf(entry[1], second[n / 4]);
            }
            if (machine.Cps1() ? (entry[3] & 0xFF00) == 0xFF00 : (entry[1] >= 0x8000 || entry[3] >= 0xFF00)) {
                break;
            }
            list.insert(list.end(), entry, entry + 4);
        }
        return list;
    }
    // Whether `whole` has every entry of `part`, in the same order
    bool Has(const List &whole, const List &part) {
        size_t at = 0;
        for (size_t n = 0; n < part.size(); n += 4, at += 4) {
            while (at < whole.size() && memcmp(&whole[at], &part[n], 8) != 0) {
                at += 4;
            }
            if (at >= whole.size()) {
                return false;
            }
        }
        return true;
    }
    void Places(const Machine &machine) {
        if (!machine.Cps1()) {
            g_places[0].at = 0;
            g_places[1].at = 1;
            g_places[2].at = -1;
            return;
        }
        const int64_t now = (static_cast<int64_t>(machine.cpsA[0]) * 256) & ~int64_t(0x7FF) & 0x3FFFF;
        if (now + static_cast<int64_t>(Machine::kCps1List) > static_cast<int64_t>(machine.videoRam.size())) {
            return;
        }
        int place = 0;
        while (place < kPlaces - 1 && g_places[place].at != now) {
            place++;
        }
        for (; place > 0; place--) {
            std::swap(g_places[place], g_places[place - 1]);
        }
        g_places[0].at = now;
    }
} // namespace

void Want(bool on, int shift) {
    static const bool off = getenv("CPS2RECOMP_BESIDE") && !atoi(getenv("CPS2RECOMP_BESIDE")); // (for tests: 0, not done)
    g_shift = shift;
    if (g_want != (on && !off)) {
        g_want = !g_want;
        for (Pair &pair : g_kept) {
            pair = {};
        }
        for (Place &place : g_places) {
            place.made = false;
        }
    }
}

bool Wanted() {
    return g_want;
}

int Reach(int margin) {
    return margin || !g_looking ? margin : kColumns;
}
int ReachLeft(int margin) {
    return margin || !g_looking ? margin : kColumns / 2 + g_shift;
}
int ReachRight(int margin) {
    return margin || !g_looking ? margin : kColumns / 2 - g_shift;
}

void Start(const Machine &machine) {
    g_looking = true;
    Places(machine);
    for (Place &place : g_places) {
        place.made = false;
        if (place.at >= 0) {
            const uint8_t *bytes = Memory(machine, place.at);
            place.before.assign(bytes, bytes + Bytes(machine));
        }
    }
}

void Done(const Machine &machine) {
    g_looking = false;
    for (Place &place : g_places) {
        if (place.at >= 0 && memcmp(Memory(machine, place.at), place.before.data(), place.before.size()) != 0) {
            place.copy = Read(machine, place.at);
            place.made = true;
        }
    }
}

void FrameRan(const Machine &machine) {
    for (Place &place : g_places) {
        if (!place.made) {
            continue;
        }
        place.made = false;
        List board = Read(machine, place.at);
        if (Has(place.copy, board)) {
            g_newest = (g_newest + 1) % kKept;
            g_kept[g_newest] = {std::move(board), std::move(place.copy)};
        } else {
            g_not++;
        }
    }
}

void Fuller(uint16_t *list, int &last) {
    static const bool say = getenv("CPS2RECOMP_BESIDE_SAY") != nullptr;
    const size_t size = static_cast<size_t>(last + 4);
    g_lists++;
    for (int n = 0; n < kKept; n++) {
        const Pair &pair = g_kept[(g_newest + kKept - n) % kKept];
        if (pair.board.size() != size || pair.copy.empty() || memcmp(pair.board.data(), list, size * 2) != 0) {
            continue;
        }
        g_found++;
        if (pair.copy.size() > size) {
            g_fuller++;
            g_more += (pair.copy.size() - size) / 4;
            std::copy(pair.copy.begin(), pair.copy.end(), list);
            last = static_cast<int>(pair.copy.size()) - 4;
        }
        break;
    }
    if (say && g_lists % 60 == 0) {
        fprintf(stderr, "beside: of %llu lists %llu had a copy, %llu of them with more, %.1f objects each; %llu copies did not have the board's\n",
                static_cast<unsigned long long>(g_lists), static_cast<unsigned long long>(g_found), static_cast<unsigned long long>(g_fuller),
                g_fuller ? static_cast<double>(g_more) / static_cast<double>(g_fuller) : 0.0, static_cast<unsigned long long>(g_not));
    }
}

} // namespace cps2recomp::beside
