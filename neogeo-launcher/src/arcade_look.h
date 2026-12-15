/* SPDX-License-Identifier: GPL-3.0-only
 *
 * Arcade Launcher's look (ArcadeRecomp): the colours, sizes and small drawing helpers of the launcher's screens.
 * The palette and the proportions are those of cps2recomp's launcher in its tabbed layout (recomp-common/launcher/
 * src/ui.cpp, kMenu; layout.h; app.cpp's library_grid), (c) Tommy McLeroy and contributors, GPL-3.0: one launcher
 * for CPS and Neo Geo games that looks and works like the CPS one. Drawn with Dear ImGui's draw lists; text in
 * Segoe UI from the Windows fonts folder (the pixel font of the in-game menus when it is not there). */
#pragma once
#include "imgui.h"
#include <SDL.h>

#include <string>

namespace arcade {

/* The colours are Arcade Launcher's own, in two sets: dark ("neon dusk": deep violet) and light ("daylight").
   A coral-to-amber glow for what is pressed, cyan/teal for what is chosen. The layout follows cps2recomp's launcher. */
extern ImU32 BG, BG_TOP, BAR, SURFACE, SURFACE_HI, TEXT, SECOND, THIRD, LINE, CONTROL, CONTROL_HOVER, CONTROL_ACTIVE,
             ACCENT, ACCENT_HOVER, ON_ACCENT, ACCENT_SOFT, HOT1, HOT2, DANGER, SUCCESS, WARN, ROW_LINE, FIELD, DISABLED;
void set_theme(bool light);
bool light_theme();

/* a rounded box filled with a colour that runs from c0 to c1 (left to right, or top to bottom) */
void grad_rect(ImDrawList *dl, ImVec2 a, ImVec2 b, ImU32 c0, ImU32 c1, float rounding, ImDrawFlags corners = 0, bool down = false);
/* a soft light around a rounded box (behind what is drawn next) */
void glow(ImDrawList *dl, ImVec2 a, ImVec2 b, ImU32 col, float rounding, float spread);

/* a PNG fetched from the internet to a file (Windows): 1 got, 0 not there (the address has none), -1 no answer */
int fetch_png(const char *url, const char *file);

void load_fonts();                       /* after the pixel font is loaded */
ImFont *regular();
ImFont *semibold();
float scale(ImVec2 window, int text_size);   /* 1 at about 1180 x 700; text_size 0 small, 1 medium, 2 large */

float text_w(ImFont *f, float size, const std::string &t);
float text_h(ImFont *f, float size);
std::string fit_end(ImFont *f, float size, const std::string &t, float max_w);     /* "The King of Fi..." */
std::string fit_start(ImFont *f, float size, const std::string &t, float max_w);   /* "...ames/neogeo" */
void text(ImDrawList *dl, ImFont *f, float size, float x, float y, ImU32 col, const std::string &t);
/* the menus' texts are written in capitals for the pixel font: "ONLINE: HOST A MATCH" -> "Online: host a match"
   (names such as CPS, Neo Geo, CRT stay as they are written; paths and codes are left alone) */
std::string nice(const std::string &label);

bool over(ImVec2 a, ImVec2 b);           /* the pointer is inside */
bool clicked(ImVec2 a, ImVec2 b);        /* a left click inside, this frame */
enum ButtonKind { PRIMARY, SECONDARY, GHOST };
bool button(ImDrawList *dl, ImVec2 a, ImVec2 b, const std::string &label, ButtonKind kind, float s, bool enabled = true);
/* a filter pill at a, h high; its width comes back in w */
bool pill(ImDrawList *dl, ImVec2 a, float h, const std::string &label, bool active, float s, float *w);
void star(ImDrawList *dl, ImVec2 centre, float r, ImU32 col);

/* a picture file as a surface (BGRA): .bmp everywhere, .png and .jpg on Windows. nullptr: could not be read */
SDL_Surface *picture_load(const char *path);
/* Windows' own "choose a folder" window (owner: the launcher's window, HWND). false: closed without a choice,
   or not Windows */
bool pick_folder_native(void *owner, std::string &folder);

} // namespace arcade
