// SPDX-License-Identifier: GPL-3.0-only
// ArcadeRecomp addition (not cps2recomp's), for tests: controllers that are not there, as neogeo-launcher/src/devices.cpp
// has them for the other engines. AG_TEST_PADS="count:pad.button@from-to;..." connects so many and holds their buttons
// (SDL's gamepad buttons; 100 + n: the axis n all the way to its end, 200 + n: to its beginning) from one turn of the
// window's loop to another; AG_TEST_PADS_NAME: what they are called ("PS4 Controller")
#pragma once

#include <SDL3/SDL.h>

#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>
#include <vector>

namespace arcaderecomp {
inline void TestPads() {
    static const char *const text = std::getenv("AG_TEST_PADS");
    if (!text || !*text) {
        return;
    }
    static std::vector<SDL_Joystick *> made;
    static long frame = -1;
    if (++frame == 0) {
        const char *said = std::getenv("AG_TEST_PADS_NAME");
        static const std::string name = said ? said : "Xbox 360 Controller";
        static const struct { const char *in; Uint16 vendor, product; } kKnown[] = {
            {"PS4", 0x054c, 0x09cc}, {"PS5", 0x054c, 0x0ce6}, {"PS3", 0x054c, 0x0268}, {"Switch", 0x057e, 0x2009}, {"", 0x045e, 0x028e}};
        for (int i = 0; i < std::atoi(text); i++) {
            SDL_VirtualJoystickDesc desc;
            SDL_INIT_INTERFACE(&desc);
            desc.type = SDL_JOYSTICK_TYPE_GAMEPAD;
            desc.naxes = SDL_GAMEPAD_AXIS_COUNT;
            desc.nbuttons = 15;
            desc.name = name.c_str();
            for (const auto &known : kKnown) {
                if (name.find(known.in) != std::string::npos) {
                    desc.vendor_id = known.vendor, desc.product_id = known.product;
                    break;
                }
            }
            const SDL_JoystickID id = SDL_AttachVirtualJoystick(&desc);
            made.push_back(id ? SDL_OpenJoystick(id) : nullptr);
            fprintf(stderr, "test: controller %d: %s, %s\n", i + 1, id ? SDL_GetJoystickNameForID(id) : SDL_GetError(),
                    id ? SDL_GetGamepadStringForType(SDL_GetGamepadTypeForID(id)) : "");
        }
    }
    for (SDL_Joystick *pad : made) {
        for (int b = 0; pad && b < 15; b++) {
            SDL_SetJoystickVirtualButton(pad, b, false);
        }
        for (int a = 0; pad && a < SDL_GAMEPAD_AXIS_COUNT; a++) {
            SDL_SetJoystickVirtualAxis(pad, a, a >= SDL_GAMEPAD_AXIS_LEFT_TRIGGER ? -32768 : 0);
        }
    }
    for (const char *c = std::strchr(text, ':'); c && *c;) {
        int pad = 0, button = 0, used = 0;
        long from = 0, to = 0;
        if (std::sscanf(c + 1, "%d.%d@%ld-%ld%n", &pad, &button, &from, &to, &used) != 4) {
            break;
        }
        if (frame >= from && frame < to && pad >= 0 && pad < static_cast<int>(made.size()) && made[pad]) {
            if (button >= 100) {
                SDL_SetJoystickVirtualAxis(made[pad], button % 100, button < 200 ? 32767 : -32768);
            } else {
                SDL_SetJoystickVirtualButton(made[pad], button, true);
            }
        }
        c += 1 + used;
    }
}
}
