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

#include <functional>
#include <string>
#include <vector>

namespace arcade {

/* The colours are Arcade Launcher's own, in two sets: dark ("neon dusk": deep violet) and light ("daylight").
   A coral-to-amber glow for what is pressed, cyan/teal for what is chosen. The layout follows cps2recomp's launcher. */
extern ImU32 BG, BG_TOP, BAR, SURFACE, SURFACE_HI, TEXT, SECOND, THIRD, LINE, CONTROL, CONTROL_HOVER, CONTROL_ACTIVE,
             ACCENT, ACCENT_HOVER, ON_ACCENT, ACCENT_SOFT, HOT1, HOT2, DANGER, SUCCESS, WARN, ROW_LINE, FIELD, DISABLED;
void set_theme(bool light);
bool light_theme();
/* the window's own title bar in the colours of the theme (Windows 11; on Windows 10 dark or light) */
void title_bar(SDL_Window *win);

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
void ag_mark(ImDrawList *dl, ImVec2 at, float s, ImU32 col);   /* the slanted AG: 47 x 27 points from its corner */
std::string nice(const std::string &label);
/* a message: one written as a sentence stays as it is, one in capitals goes through nice() */
std::string message(const std::string &text);
/* A message, in the launcher and over every running game alike (the Capcom games': cps2recomp/port/over_game.h, Note): a card near
   the bottom of (at, size), with a round mark for its kind. "What it is. More about it.": the first sentence is its title. Buttons
   and keys in it are written as in keys(). age, left: the ms since it came, and until it goes. true: it moves, draw it again soon */
enum class Mark { SAY, GOOD, BUSY, BAD };
Mark mark_of(const std::string &text);       /* its kind, told by its words */
Uint32 note_ms(const std::string &text);     /* how long it takes to read */
bool note(ImDrawList *dl, ImVec2 at, ImVec2 size, float s, const std::string &text, Uint32 age, Uint32 left);

/* a controller's button as it looks: "A" or "Cross" round and in its colour, "LB" or "Start" as a cap, "RS" the right
   stick, "<>" and "^v" the directions of the D-pad. h: how high; its width is pad_w */
extern bool plain_buttons;               /* the controller used has no colours on its A, B, X and Y (Nintendo's) */
float pad_w(const std::string &name, float h);
void pad(ImDrawList *dl, const std::string &name, float x, float y, float h);
/* a line of text with such buttons in it: "{A} play     {B} back"; and with a key of the keyboard: "{key:F1} menu" */
float keys_w(ImFont *f, float size, const std::string &t);
void keys(ImDrawList *dl, ImFont *f, float size, float x, float y, ImU32 col, const std::string &t);
/* the categories of a page while a controller is used: tabs in one row between the two buttons that go through them, as over the
   library's games. at, width, h: the row; size: its letters. Those that have no room are left out at the ends, "..." in their place.
   each(i, a, b) is asked before a tab is drawn, with where it is; true: the pointer is on it. focused: the keys are on the row */
float tab_row_w(float size, const std::vector<std::string> &names, const std::string &previous, const std::string &next);
void tab_row(ImDrawList *dl, ImVec2 at, float width, float h, float size, const std::vector<std::string> &names, int shown, bool focused,
             const std::string &previous, const std::string &next, const std::function<bool(int, ImVec2, ImVec2)> &each);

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
/* Windows' own "choose files" window, several at once. which: 0 game files, 1 ROM sets (.zip), 2 programs (.exe), 3 pictures (one) */
bool pick_files_native(void *owner, const std::string &title, int which, std::vector<std::string> &files);
const std::vector<std::string> &file_endings(int which);   /* of those files, in small letters and without the dot */
/* where people keep files: "Downloads" and its path, and so on */
std::vector<std::pair<std::string, std::string>> usual_folders(bool pictures);

} // namespace arcade
