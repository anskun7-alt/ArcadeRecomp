/* Launcher settings shared by the library frontend (gui.cpp) and the game window (present.cpp).
 *   ~/.config/neogeo-launcher/launcher.ini        global: ROM folders, video, audio, shader, region, controls
 *   ~/.config/neogeo-launcher/games/<name>.ini     per game: region, system, soft DIPs, shader, controls, favourite
 *   ~/.local/share/neogeo-launcher/stats/<name>.ini  per game: play time, last start (written by the game)
 * <name> is the set name of a cartridge ZIP or the file name (without extension) of a CD image. */
#pragma once
#include "input.h"

#include <map>
#include <optional>
#include <string>
#include <vector>

namespace ngl {

std::string home_dir();
std::string config_dir();
std::string cache_dir();
std::string data_dir();
void make_dirs(const std::string &path);
bool file_exists(const std::string &path);
std::string file_stem(const std::string &path);

enum ScaleMode { SCALE_FIT = 0, SCALE_INTEGER = 1 };
constexpr int MAX_FULLSCREEN_INTEGER_SCALE = 20;
/* ArcadeRecomp: ASPECT_WIDE and ASPECT_ZOOM fill a wide screen (up to 16:9). WIDE keeps the middle of the picture
   nearly in shape and stretches the edges more; ZOOM fills the width and cuts the top and bottom */
enum Aspect { ASPECT_4_3 = 0, ASPECT_SQUARE = 1, ASPECT_STRETCH = 2, ASPECT_WIDE = 3, ASPECT_ZOOM = 4 };
enum PictureWidth { WIDTH_GLOBAL = -1, WIDTH_AUTO = 0, WIDTH_304 = 1, WIDTH_320 = 2 };

using ShaderParams = std::map<std::string, float>;

struct Settings {
    std::vector<std::string> rom_dirs;
    int scale = 3;                /* initial window scale */
    bool fullscreen = false;
    bool exclusive_fullscreen = false;
    bool auto_load_state = false;
    bool auto_check_updates = false;
    bool auto_install_updates = false;
    bool auto_retranslate = false; /* rebuild libraries of an older translator generation in the background */
    int text_size = 1;            /* library menu text: 0 small, 1 medium, 2 large */
    int region = 0;               /* 0 Japan, 1 USA, 2 Europe */
    bool mvs = false;             /* cartridges in arcade mode (MVS) instead of home mode (AES) */
    bool free_play = true;        /* arcade mode: start without coins */
    int scale_mode = SCALE_FIT;
    int fullscreen_integer_scale = 0; /* 0 = largest integer scale that fits */
    int aspect = ASPECT_WIDE;     /* ArcadeRecomp: a wide screen is filled by default (the user asked for 16:9) */
    int picture_v = 0;            /* ArcadeRecomp: 2 once an older settings file's 4:3 was moved to 16:9 WIDE */
    int theme = 0;                /* ArcadeRecomp: the launcher's colours: 0 dark, 1 light */
    int covers = 0;               /* ArcadeRecomp: a game's picture: 0 its official cover (fetched), 1 its last screen */
    int sides = 1;                /* ArcadeRecomp: beside a 4:3 picture on a wide screen: 0 black, 1 the picture's own glow */
    int picture_width = WIDTH_320;
    bool smooth = false;          /* bilinear filter when no shader is active */
    int volume = 100;             /* percent */
    int frame_rate = 1;           /* 0 original (59.60 Hz, for VRR), 1 60 Hz with vsync, 2 auto (experimental) */
    std::string shader_dir;       /* optional own preset folder ("MY PRESETS"); the bundled ones are always listed */
    bool shader_on = false;
    std::string shader;           /* .slangp preset, "bundled:<path>" for the shipped ones */
    ShaderParams shader_params;   /* parameter overrides for that preset */
    NglInputMap input;            /* controls for all players */
    Settings() { ngl_input_defaults(&input); }
};

struct GameSettings {
    int region = -1;              /* -1 = global default */
    int system = -1;              /* cartridges: -1 global default, 0 home (AES), 1 arcade (MVS) */
    int dip[10];
    int count[2];
    int shader_mode = 0;          /* 0 = global default, 1 = off, 2 = own preset */
    int picture_width = WIDTH_GLOBAL;
    std::string shader;
    ShaderParams shader_params;
    bool favourite = false;
    int cpu_speed = 100;          /* 68000 clock in percent (overclock), 100 = original */
    std::optional<NglInputMap> input; /* empty = use global controls */
    GameSettings() { for (int &d : dip) d = -1; count[0] = count[1] = -1; }
};

/* choices of the per game CPU SPEED setting */
const std::vector<int> &cpu_speed_values();
std::vector<std::string> cpu_speed_names();
int cpu_speed_index(int percent);

Settings load_settings();
void save_settings(const Settings &s);
std::string game_settings_name(const std::string &game_path);
GameSettings load_game_settings(const std::string &name);
void save_game_settings(const std::string &name, const std::string &title, const GameSettings &gs);
void save_game_controls(const std::string &name, const std::string &title, const std::optional<NglInputMap> &input);
/* play statistics, kept apart from the settings: the game process writes them while it runs */
struct PlayStats {
    long long seconds = 0;        /* total time played (game running, in-game menu closed) */
    long long last_played = 0;    /* Unix time of the last start, 0 = never */
};
PlayStats load_play_stats(const std::string &name);
void save_play_stats(const std::string &name, const PlayStats &ps);
/* Neo Geo CD picture width (issue #45): whether the game was seen drawing in the outer 8 pixels left or
   right, measured from its own picture and kept per game */
bool load_picture_uses_edges(const std::string &name);
void save_picture_uses_edges(const std::string &name);
std::string exe_dir();
std::string bundled_shader_dir();                       /* empty if not found */
std::string preset_to_setting(const std::string &path);  /* bundled presets -> "bundled:<relative path>" */
std::string preset_from_setting(const std::string &value);

} // namespace ngl
