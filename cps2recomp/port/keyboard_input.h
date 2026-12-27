// SPDX-License-Identifier: GPL-3.0-only
// Copyright (C) 2026 cps2recomp contributors. Part of cps2recomp.
#pragma once

#include "bindings.h"
#ifdef AG_CPS_MODULE
#include "../../neogeo-launcher/src/ag_keyboards.h" // (which keyboard a key came from)
#endif
#include "../machine/machine.h"

#include <algorithm>
#include <array>

namespace port {

// The SDL window and its gameplay sampler must agree on who owns each physical Alt key.
class KeyboardInput {
public:
    KeyboardInput(const Bindings &bindings, const BoundTable &table) : bindings(bindings), table(table) {}

    bool Bound(SDL_Scancode key) const {
        for (int player = 0; player < table.table.players; ++player) {
            for (int action = 0; action < table.table.count; ++action) {
                if (bindings.key[player][action] == key) return true;
            }
        }
        return false;
    }

    bool ShortcutAlt(SDL_Keymod mods) const {
        return ((mods & SDL_KMOD_LALT) && !Bound(SDL_SCANCODE_LALT)) ||
               ((mods & SDL_KMOD_RALT) && !Bound(SDL_SCANCODE_RALT));
    }

    enum class Shortcut { None, Fullscreen, Screenshot, Scene, Clip, Record, Replay };
    Shortcut KeyDown(SDL_Scancode key, SDL_Keymod mods, bool repeat) {
        if (repeat || Bound(key)) return Shortcut::None;
        if (key == SDL_SCANCODE_F11) return Shortcut::Fullscreen;
        if (key == SDL_SCANCODE_RETURN) {
            // Remember which action this press started even if Alt comes up before Return.
            fullscreenReturn = ShortcutAlt(mods);
            return fullscreenReturn ? Shortcut::Fullscreen : Shortcut::None;
        }
        if (key != SDL_SCANCODE_F12) return Shortcut::None;
        if (ShortcutAlt(mods)) return (mods & SDL_KMOD_SHIFT) ? Shortcut::Replay : Shortcut::Record;
        if (mods & SDL_KMOD_SHIFT) return Shortcut::Scene;
        if (mods & SDL_KMOD_CTRL) return Shortcut::Clip;
        return Shortcut::Screenshot;
    }

    // The in-game menu also reads Return (Confirm). Keep a fullscreen press out of both
    // consumers through release, including polls where Alt has already come up.
    const bool *Poll(const bool *keys, int count) {
        if (!keys[SDL_SCANCODE_RETURN]) fullscreenReturn = false;
        if (!fullscreenReturn) return keys;
        std::copy_n(keys, std::min(count, static_cast<int>(filtered.size())), filtered.begin());
        filtered[SDL_SCANCODE_RETURN] = false;
        return filtered.data();
    }

    // The keys one player plays with, and whose layout they are: with a keyboard of their own (Arcade Games: the
    // launcher's controls page, AG_PLAYER_KEYBOARDS), that keyboard with player 1's keys; else what is shared.
    uint16_t ReadPlayer(const bool *keys, int player, bool zoomHeld, bool captured) const {
#ifdef AG_CPS_MODULE
        static const ag::keyboards::Owners owners = ag::keyboards::parse_owners(std::getenv("AG_PLAYER_KEYBOARDS"));
        if (ag::keyboards::any(owners) && player < ag::keyboards::kPlayers) {
            static_assert(sizeof(bool) == 1 && SDL_SCANCODE_COUNT == ag::keyboards::kKeys);
            static ag::keyboards::Keys made;
            const auto *own = ag::keyboards::keys_of(owners, player, reinterpret_cast<const unsigned char *>(keys), made);
            return Read(reinterpret_cast<const bool *>(own), owners[static_cast<size_t>(player)].empty() ? player : 0, zoomHeld, captured);
        }
#endif
        return Read(keys, player, zoomHeld, captured);
    }

    uint16_t Read(const bool *keys, int player, bool zoomHeld, bool captured) const {
        if (captured) return 0;
        uint16_t held = 0;
        for (int action = 0; action < table.table.count; ++action) {
            const SDL_Scancode key = bindings.key[player][action];
            if (key == SDL_SCANCODE_UNKNOWN || !keys[key]) continue;
            if (zoomHeld && (key == SDL_SCANCODE_Q || key == SDL_SCANCODE_E || key == SDL_SCANCODE_W ||
                             key == SDL_SCANCODE_UP || key == SDL_SCANCODE_DOWN || key == SDL_SCANCODE_LEFT || key == SDL_SCANCODE_RIGHT)) {
                continue;
            }
            held |= table.bits[action];
        }
        if (player == 0 && keys[SDL_SCANCODE_RETURN] && !Bound(SDL_SCANCODE_RETURN)) {
            held |= cps2recomp::kStart;
        }
        return held;
    }

private:
    const Bindings &bindings;
    const BoundTable &table;
    bool fullscreenReturn = false;
    std::array<bool, SDL_SCANCODE_COUNT> filtered{};
};
} // namespace port
