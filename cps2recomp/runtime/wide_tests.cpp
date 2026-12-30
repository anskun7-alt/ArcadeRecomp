// SPDX-License-Identifier: GPL-3.0-only
// Part of cps2recomp, added by ArcadeRecomp.
//
// Widescreen: "is it in the picture?" (wide_tests.h).
#include "wide_tests.h"

#include "game.h"
#include "lift.h"

#include <cstdio>
#include <cstdlib>
#include <unordered_map>
#include <unordered_set>

namespace cps2recomp::wide {

namespace {
    int g_left = 0, g_right = 0;
    bool g_looked = false;
    struct Test {
        uint8_t reg;    // Dn
        uint16_t most;  // 180 + 2M
        uint32_t next;  // after the cmpi, or for a "bmi out" after it
    };
    std::unordered_map<uint32_t, Test> g_tests, g_lefts;
    std::unordered_set<uint32_t> g_also, g_not;
    struct Between {
        uint8_t reg, from; // Dn, and An of what it is compared with
        int16_t at;        // ... and where from An
        bool left;
        uint32_t next;
    };
    std::unordered_map<uint32_t, Between> g_betweens;
    struct Edge {
        int left, right;
    };
    std::unordered_map<uint32_t, Edge> g_edges;

    uint16_t Code(uint32_t address) {
        const uint8_t *at = ProgramOpcodes(address);
        return static_cast<uint16_t>(at[0] << 8 | at[1]);
    }

    void Subtract(M68K &c, uint16_t from, uint16_t what) {
        const uint16_t rest = static_cast<uint16_t>(from - what);
        c.flagN = rest & 0x8000;
        c.flagZ = rest == 0;
        c.flagC = from < what;
        c.flagV = ((from ^ what) & (from ^ rest)) & 0x8000;
    }

    // The compare, with the wide picture's columns counted: Dn stays as the game has it, only the flags say what they would say there
    bool Compare(M68K &c) {
        if (!g_left && !g_right) {
            return false;
        }
        const Test &test = g_tests.at(c.pc);
        const uint16_t place = static_cast<uint16_t>(c.d[test.reg] + g_left), most = static_cast<uint16_t>(test.most + g_left + g_right);
        Subtract(c, place, most);
        c.pc = test.next;
        return true;
    }
    // The "out if left of the camera" before it
    bool LeftOf(M68K &c) {
        const Test &test = g_lefts.at(c.pc);
        const auto place = static_cast<int16_t>(c.d[test.reg]);
        if (place >= 0 || place < -g_left) {
            return false;
        }
        c.pc = test.next;
        return true;
    }

    // One of the two compares of "between": the place it asks for further out, Dn as it was
    bool CompareBetween(M68K &c) {
        if (!g_left && !g_right) {
            return false;
        }
        const Between &test = g_betweens.at(c.pc);
        Subtract(c, static_cast<uint16_t>(c.d[test.reg] + (test.left ? -g_left : g_right)), Ram16((c.a[test.from] + test.at) & 0xFFFFFF));
        c.pc = test.next;
        return true;
    }
    // An addi.w, subi.w or cmpi.w with an edge as its number, or a move.w of the camera's place
    bool MovedEdge(M68K &c) {
        if (!g_left && !g_right) {
            return false;
        }
        const Edge &edge = g_edges.at(c.pc);
        const uint16_t op = Code(c.pc), number = Code(c.pc + 2);
        const int by = edge.left * g_left + edge.right * g_right;
        if ((op & 0xF1FF) == 0x302D) {
            uint32_t &to = c.d[(op >> 9) & 7];
            const uint16_t place = static_cast<uint16_t>(Ram16((c.a[5] + static_cast<int16_t>(number)) & 0xFFFFFF) + by);
            to = (to & 0xFFFF0000u) | place;
            c.flagN = place & 0x8000;
            c.flagZ = place == 0;
            c.flagC = c.flagV = false;
            c.pc += 4;
            return true;
        }
        uint32_t &reg = c.d[op & 7];
        const uint16_t was = static_cast<uint16_t>(reg);
        const uint16_t what = static_cast<uint16_t>((op & 0xFF00) == 0x0600 ? -(number + by) : number - by);
        Subtract(c, was, what);
        if ((op & 0xFF00) != 0x0C00) {
            reg = (reg & 0xFFFF0000u) | static_cast<uint16_t>(was - what);
            c.flagX = c.flagC;
        }
        c.pc += 4;
        return true;
    }

    // The sub.w <the camera>,Dn that ends at `end`: from (An), d16(An) or a word's own address
    bool SubBefore(uint32_t end, int reg) {
        const auto sub = [&](uint32_t at, int mode, int which) {
            const uint16_t op = Code(at);
            return (op & 0xF1C0) == 0x9040 && ((op >> 9) & 7) == reg && ((op >> 3) & 7) == mode && (which < 0 || (op & 7) == which);
        };
        return sub(end - 2, 2, -1) || sub(end - 4, 5, -1) || sub(end - 4, 7, 0) || sub(end - 6, 7, 1);
    }

    // bhi, bls, bcc, bcs, bge, blt, bgt, ble
    bool Branches(uint16_t op) {
        const int which = op >> 8;
        return (which >= 0x62 && which <= 0x65) || (which >= 0x6C && which <= 0x6F);
    }

    void Look() {
        g_looked = true;
        for (uint32_t at = 0x400; InProgram(at + 8); at += 2) {
            const uint16_t op = Code(at);
            if ((op & 0xFFF8) != 0x0C40 || !Branches(Code(at + 4)) || g_not.count(at) || HasHook(at)) {
                continue; // (cmpi.w #,Dn, then a branch by it)
            }
            const int reg = op & 7;
            const uint16_t most = Code(at + 2);
            uint32_t from = at;
            int margin = 0;
            if (Code(at - 4) == (0x0640 | reg)) {
                margin = static_cast<int16_t>(Code(at - 2));
                from = at - 4;
            } else if (Code(at - 4) == (0x0440 | reg)) {
                margin = -static_cast<int16_t>(Code(at - 2));
                from = at - 4;
            }
            const bool told = g_also.count(at);
            if (margin < 0 || margin > 0x100 || (!told && most != 0x180 + 2 * margin)) {
                continue;
            }
            // (bmi or blt out, short or long)
            uint32_t left = 0;
            const uint16_t branch = Code(from - 2), branchLong = Code(from - 4);
            const auto isLeft = [](uint16_t code) { return (code & 0xFF00) == 0x6B00 || (code & 0xFF00) == 0x6D00; };
            if (isLeft(branch) && (branch & 0xFF) && SubBefore(from - 2, reg)) {
                left = from - 2;
            } else if (isLeft(branchLong) && !(branchLong & 0xFF) && SubBefore(from - 4, reg)) {
                left = from - 4;
            } else if (!told && !SubBefore(from, reg)) {
                continue;
            }
            g_tests[at] = {static_cast<uint8_t>(reg), most, at + 4};
            AddHook(at, "WideTest", Compare);
            if (left && !HasHook(left)) {
                g_lefts[left] = {static_cast<uint8_t>(reg), most, from};
                AddHook(left, "WideTestLeft", LeftOf);
            }
        }
        for (uint32_t at = 0x400; InProgram(at + 24); at += 2) {
            const uint16_t op = Code(at), branch = Code(at + 4);
            if ((op & 0xF1F8) != 0xB068 || !Branches(branch) || g_not.count(at) || HasHook(at)) {
                continue; // (cmp.w d(An),Dn, then a branch by it)
            }
            const uint16_t reg = (op >> 9) & 7;
            const uint32_t add = at + ((branch & 0xFF) ? 6 : 8), second = add + 4;
            if (Code(add) != (0x0640 | reg) || Code(second) != op || Code(second + 2) != Code(at + 2) || !Branches(Code(second + 4))) {
                continue;
            }
            const int in = Code(at - 4) == (0x0640 | reg) ? Code(at - 2) : 0;
            if (in >= 0x60 || 2 * in + Code(add + 2) != 0x180 || HasHook(second)) {
                continue;
            }
            const Between between{static_cast<uint8_t>(reg), static_cast<uint8_t>(op & 7), static_cast<int16_t>(Code(at + 2)), true, at + 4};
            g_betweens[at] = between;
            g_betweens[second] = {between.reg, between.from, between.at, false, second + 4};
            AddHook(at, "WideBetweenLeft", CompareBetween);
            AddHook(second, "WideBetweenRight", CompareBetween);
        }
        for (const auto &[at, edge] : g_edges) {
            AddHook(at, "WideMovedEdge", MovedEdge);
        }
        if (getenv("CPS2RECOMP_WIDE_TESTS_SAY")) { // (for finding things out)
            fprintf(stderr, "wide tests: %zu places, %zu of them with a left side of their own; %zu between; %zu edges\n", g_tests.size(),
                    g_lefts.size(), g_betweens.size() / 2, g_edges.size());
            for (const auto &[at, test] : g_tests) {
                fprintf(stderr, "wide test %06X %X\n", at, test.most);
            }
        }
    }
} // namespace

void TestsReach(int left, int right) {
    static const bool off = getenv("CPS2RECOMP_WIDE_TESTS") && !atoi(getenv("CPS2RECOMP_WIDE_TESTS")); // (for tests: 0, not done)
    g_left = off ? 0 : left;
    g_right = off ? 0 : right;
    if (!g_looked && (g_left || g_right)) {
        Look();
    }
}

void AlsoTests(std::initializer_list<uint32_t> places) {
    g_also.insert(places);
}

void NotTests(std::initializer_list<uint32_t> places) {
    g_not.insert(places);
}

void MoveEdges(std::initializer_list<Moved> places) {
    for (const Moved &moved : places) {
        g_edges[moved.place] = {moved.left, moved.right};
    }
}

} // namespace cps2recomp::wide
