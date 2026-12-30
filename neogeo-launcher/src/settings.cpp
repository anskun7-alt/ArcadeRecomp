/* Launcher settings (see settings.h). Plain "key=value" files, written atomically. */
#include "settings.h"
#include "platform.h"
#include "ag_paths.h"

#include <SDL.h>

#include <algorithm>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <climits>
#include <sys/stat.h>

extern "C" void ngl_input_defaults(NglInputMap *m)
{
    static const int keys[NGI_PLAYERS][NGI_COUNT] = {
        { SDL_SCANCODE_UP, SDL_SCANCODE_DOWN, SDL_SCANCODE_LEFT, SDL_SCANCODE_RIGHT,
          SDL_SCANCODE_A, SDL_SCANCODE_S, SDL_SCANCODE_D, SDL_SCANCODE_F, SDL_SCANCODE_RETURN, SDL_SCANCODE_BACKSPACE,
          0, 0, 0, 0, SDL_SCANCODE_5, 0 },
        { SDL_SCANCODE_I, SDL_SCANCODE_K, SDL_SCANCODE_J, SDL_SCANCODE_L,
          SDL_SCANCODE_7, SDL_SCANCODE_8, SDL_SCANCODE_9, SDL_SCANCODE_0, SDL_SCANCODE_2, SDL_SCANCODE_3,
          0, 0, 0, 0, SDL_SCANCODE_6, 0 },
    };
    static const int pad[NGI_COUNT] = {
        SDL_CONTROLLER_BUTTON_DPAD_UP, SDL_CONTROLLER_BUTTON_DPAD_DOWN, SDL_CONTROLLER_BUTTON_DPAD_LEFT,
        SDL_CONTROLLER_BUTTON_DPAD_RIGHT, SDL_CONTROLLER_BUTTON_X, SDL_CONTROLLER_BUTTON_A, SDL_CONTROLLER_BUTTON_Y,
        SDL_CONTROLLER_BUTTON_B, SDL_CONTROLLER_BUTTON_START, SDL_CONTROLLER_BUTTON_BACK,
        SDL_CONTROLLER_BUTTON_RIGHTSHOULDER, SDL_CONTROLLER_BUTTON_LEFTSHOULDER, NGI_PAD_NONE, NGI_PAD_NONE,
        NGI_PAD_NONE,   /* COIN: in arcade mode SELECT inserts coins too */
        NGI_PAD_NONE,   /* A+B+C+D */
    };
    for (int p = 0; p < NGI_PLAYERS; p++)
        for (int i = 0; i < NGI_COUNT; i++) { m->key[p][i] = keys[p][i]; m->pad[p][i] = pad[i]; }
}

namespace ngl {

/* "82,81,80,..." <-> one row of the input map */
static void parse_ints(const std::string &v, int *out, int n, int lo, int hi)
{
    const char *c = v.c_str();
    for (int i = 0; i < n && *c; i++) {
        char *end;
        long x = strtol(c, &end, 10);
        if (end == c) break;
        if (x >= lo && x <= hi) out[i] = (int)x;
        c = *end == ',' ? end + 1 : end;
    }
}
static std::string join_ints(const int *v, int n)
{
    std::string s;
    for (int i = 0; i < n; i++) s += (i ? "," : "") + std::to_string(v[i]);
    return s;
}

static bool read_input_binding(const std::string &key, const std::string &value, NglInputMap &input)
{
    if (key.size() < 3 || key[0] != 'p' || key[1] < '1' || key[1] >= '1' + NGI_PLAYERS) return false;
    int player = key[1] - '1';
    if (key.compare(2, std::string::npos, ".keys") == 0)
        parse_ints(value, input.key[player], NGI_COUNT, 0, SDL_NUM_SCANCODES - 1);
    else if (key.compare(2, std::string::npos, ".pad") == 0)
        parse_ints(value, input.pad[player], NGI_COUNT, NGI_PAD_NONE, NGI_PAD_RT);
    else return false;
    return true;
}

static std::string fmt_input(const NglInputMap &input)
{
    std::string text;
    for (int p = 0; p < NGI_PLAYERS; p++) {
        std::string player = "p" + std::to_string(p + 1);
        text += player + ".keys=" + join_ints(input.key[p], NGI_COUNT) + "\n";
        text += player + ".pad=" + join_ints(input.pad[p], NGI_COUNT) + "\n";
    }
    return text;
}

static std::string env_or(const char *var, const std::string &fallback)
{
    const char *v = getenv(var);
    return v && *v ? std::string(v) : fallback;
}
std::string home_dir() { return env_or("HOME", "/tmp"); }
std::string config_dir() { return ag::paths::config(); }
std::string data_dir() { return ag::paths::data(); }
std::string cache_dir() { return ag::paths::cache(); }
bool file_exists(const std::string &p) { struct stat st; return stat(p.c_str(), &st) == 0; }
void make_dirs(const std::string &p)
{
    std::string cur;
    for (size_t i = 0; i < p.size(); i++) {
        cur += p[i];
        if (p[i] == '/' && cur.size() > 1 && cur[cur.size() - 2] != ':') plat_mkdir(cur.c_str());   /* not "C:/" */
    }
    plat_mkdir(p.c_str());
}
std::string file_stem(const std::string &p)
{
    size_t s = p.rfind('/');
    std::string b = s == std::string::npos ? p : p.substr(s + 1);
    size_t d = b.rfind('.');
    return d == std::string::npos ? b : b.substr(0, d);
}

std::string exe_dir() { return ag::paths::package(); }

/* the shader tree shipped with the launcher (third_party/shaders, installed as share/neogeo-launcher/shaders) */
std::string bundled_shader_dir()
{
    static std::string dir;
    static bool done = false;
    if (done) return dir;
    done = true;
    const std::string e = exe_dir();
    const std::string cands[] = { env_or("NGL_SHADER_ROOT", ""), e + "/shaders", e + AG_INSTALLED "/shaders",
                                  e + "/../../third_party/shaders", e + "/../third_party/shaders" };
    for (auto &c : cands) {
        if (c.empty() || !file_exists(c + "/LICENSES.md")) continue;
        char buf[4096];
        dir = plat_realpath(c.c_str(), buf, sizeof buf) ? buf : c;
        break;
    }
    return dir;
}

/* presets from the bundled tree are stored relative to it ("bundled:sonkun/..."), because its absolute path
   changes between installs and on every start of an AppImage */
static const char BUNDLED[] = "bundled:";
std::string preset_to_setting(const std::string &path)
{
    const std::string b = bundled_shader_dir();
    if (!b.empty() && path.size() > b.size() && path.compare(0, b.size(), b) == 0 && path[b.size()] == '/')
        return BUNDLED + path.substr(b.size() + 1);
    return path;
}
std::string preset_from_setting(const std::string &value)
{
    if (value.compare(0, sizeof BUNDLED - 1, BUNDLED) == 0) {
        const std::string b = bundled_shader_dir();
        return b.empty() ? std::string() : b + "/" + value.substr(sizeof BUNDLED - 1);
    }
    return value;
}

/* reads key=value lines; calls f(key, value) */
template <class F> static void read_kv(const std::string &path, F f)
{
    FILE *fp = fopen(path.c_str(), "r");
    if (!fp) return;
    char line[4096];
    while (fgets(line, sizeof line, fp)) {
        line[strcspn(line, "\r\n")] = 0;
        if (line[0] == '#') continue;
        char *eq = strchr(line, '=');
        if (!eq) continue;
        *eq = 0;
        f(std::string(line), std::string(eq + 1));
    }
    fclose(fp);
}

static bool write_atomic(const std::string &path, const std::string &text)
{
    std::string tmp = path + ".tmp";
    FILE *fp = fopen(tmp.c_str(), "w");
    if (!fp) return false;
    fwrite(text.data(), 1, text.size(), fp);
    fclose(fp);
    return plat_rename(tmp.c_str(), path.c_str()) == 0;
}

static std::string fmt_params(const ShaderParams &p)
{
    std::string out;
    char buf[64];
    for (auto &kv : p) { snprintf(buf, sizeof buf, "%g", kv.second); out += "param." + kv.first + "=" + buf + "\n"; }
    return out;
}

Settings load_settings()
{
    Settings s;
    read_kv(ag::paths::settings(), [&](const std::string &k, const std::string &v) {
        int i = atoi(v.c_str());
        if (k == "rom_dir" && !v.empty()) s.rom_dirs.push_back(v);
        else if (k == "rom_file" && !v.empty()) s.rom_files.push_back(v);
        else if (k == "find_games") s.find_games = i != 0;
        else if (k == "scale") s.scale = std::clamp(i, 1, 8);
        else if (k == "fullscreen") s.fullscreen = i != 0;
        else if (k == "game_fullscreen") s.game_fullscreen = i != 0;
        else if (k == "exclusive_fullscreen") s.exclusive_fullscreen = i != 0;
        else if (k == "auto_load_state") s.auto_load_state = i != 0;
        else if (k == "auto_check_updates") s.auto_check_updates = i != 0;
        else if (k == "auto_install_updates") s.auto_install_updates = i != 0;
        else if (k == "auto_retranslate") s.auto_retranslate = i != 0;
        else if (k == "text_size") s.text_size = std::clamp(i, 0, 2);
        else if (k == "region") s.region = std::clamp(i, 0, 2);
        else if (k == "mvs") s.mvs = i != 0;
        else if (k == "free_play") s.free_play = i != 0;
        else if (k == "scale_mode") s.scale_mode = std::clamp(i, 0, 1);
        else if (k == "fullscreen_integer_scale")
            s.fullscreen_integer_scale = std::clamp(i, 0, MAX_FULLSCREEN_INTEGER_SCALE);
        else if (k == "aspect") s.aspect = std::clamp(i, 0, 5);
        else if (k == "sides") s.sides = std::clamp(i, 0, 1);
        else if (k == "wide_hud") s.wide_hud = std::clamp(i, 0, 1);
        else if (k == "wide_limits") s.wide_limits = std::clamp(i, 0, 1);
        else if (k == "picture_v") s.picture_v = i;
        else if (k == "theme") s.theme = std::clamp(i, 0, 1);
        else if (k == "covers") s.covers = std::clamp(i, 0, 1);
        else if (k == "thumb_style") s.thumb_style = std::clamp(i, 0, 2);
        else if (k == "thumb_size") s.thumb_size = std::clamp(i, 0, 2);
        else if (k == "banner_style") s.banner_style = std::clamp(i, 0, 1);
        else if (k == "library_list") s.library_list = i != 0;
        else if (k == "net_door") s.net_door = std::clamp(i, 0, 3);
        else if (k == "net_players") s.net_players = std::clamp(i, 2, 4);
        else if (k == "net_name") s.net_name = v.substr(0, 10);
        else if (k == "net_tag") s.net_tag = v.substr(0, 4);
        else if (k == "picture_width") s.picture_width = std::clamp(i, (int)WIDTH_AUTO, (int)WIDTH_320);
        else if (k == "smooth") s.smooth = i == 1 || (i == 2 && std::getenv("AG_LOOK_TRIAL")) ? (int)i : 0;
        else if (k == "volume") s.volume = std::clamp(i, 0, 100);
        else if (k == "ui_sounds") s.ui_sounds = i != 0;
        else if (k == "frame_rate") s.frame_rate = std::clamp(i, 0, 2);
        else if (k == "shader_dir") s.shader_dir = v;
        else if (k == "shader_on") s.shader_on = i != 0;
        else if (k == "shader") s.shader = v;
        else if (k.rfind("param.", 0) == 0) s.shader_params[k.substr(6)] = (float)atof(v.c_str());
        else if (k.size() > 3 && k[0] == 'p' && k[1] >= '1' && k[1] <= '4' && k.compare(2, std::string::npos, ".keyboard") == 0) s.devices.keyboard[k[1] - '1'] = v;
        else if (k.size() > 3 && k[0] == 'p' && k[1] >= '1' && k[1] <= '4' && k.compare(2, std::string::npos, ".controller") == 0) s.devices.pad[k[1] - '1'] = v;
        else read_input_binding(k, v, s.input);
    });
    /* ArcadeRecomp: 16:9 is the default shape now; a settings file from before that still on plain 4:3 is moved once */
    if (s.picture_v < 2) { if (s.aspect == ASPECT_4_3) s.aspect = ASPECT_WIDE; s.picture_v = 2; }
    /* and the true wider view is the default once it exists: 16:9 WIDE (stretched edges) is moved to it once */
    if (s.picture_v < 3) { if (s.aspect == ASPECT_WIDE) s.aspect = ASPECT_MORE; s.picture_v = 3; }
    return s;
}

void remember_game_fullscreen(bool on)
{
    Settings s = load_settings();
    if (s.game_fullscreen == on) return;
    s.game_fullscreen = on;
    save_settings(s);
}

void save_settings(const Settings &s)
{
    make_dirs(config_dir());
    std::string t = "# Neo Geo Launcher settings\n";
    for (auto &d : s.rom_dirs) t += "rom_dir=" + d + "\n";
    for (auto &d : s.rom_files) t += "rom_file=" + d + "\n";
    char buf[512];
    snprintf(buf, sizeof buf, "scale=%d\nfullscreen=%d\nregion=%d\nscale_mode=%d\naspect=%d\nsmooth=%d\nvolume=%d\nshader_on=%d\ntext_size=%d\n",
             s.scale, s.fullscreen, s.region, s.scale_mode, s.aspect, s.smooth, s.volume, s.shader_on, s.text_size);
    t += buf;
    t += "find_games=" + std::to_string(s.find_games) + "\n";
    t += "ui_sounds=" + std::to_string(s.ui_sounds ? 1 : 0) + "\n";
    t += "game_fullscreen=" + std::to_string(s.game_fullscreen ? 1 : 0) + "\n";
    t += "exclusive_fullscreen=" + std::to_string(s.exclusive_fullscreen) + "\n";
    t += "auto_load_state=" + std::to_string(s.auto_load_state) + "\n";
    t += "auto_check_updates=" + std::to_string(s.auto_check_updates) + "\n";
    t += "auto_install_updates=" + std::to_string(s.auto_install_updates) + "\n";
    t += "auto_retranslate=" + std::to_string(s.auto_retranslate) + "\n";
    t += "fullscreen_integer_scale=" + std::to_string(s.fullscreen_integer_scale) + "\n";
    t += "picture_width=" + std::to_string(s.picture_width) + "\n";
    t += "sides=" + std::to_string(s.sides) + "\n";
    t += "wide_hud=" + std::to_string(s.wide_hud) + "\n";
    t += "wide_limits=" + std::to_string(s.wide_limits) + "\n";
    t += "picture_v=" + std::to_string(s.picture_v) + "\ntheme=" + std::to_string(s.theme) + "\ncovers=" + std::to_string(s.covers) + "\nthumb_style=" + std::to_string(s.thumb_style) + "\nthumb_size=" + std::to_string(s.thumb_size) +
         "\nbanner_style=" + std::to_string(s.banner_style) + "\nlibrary_list=" + std::to_string(s.library_list ? 1 : 0) + "\nnet_door=" + std::to_string(s.net_door) + "\n";
    t += "net_name=" + s.net_name + "\nnet_tag=" + s.net_tag + "\nnet_players=" + std::to_string(s.net_players) + "\n";
    t += "frame_rate=" + std::to_string(s.frame_rate) + "\n";
    t += "mvs=" + std::to_string(s.mvs ? 1 : 0) + "\nfree_play=" + std::to_string(s.free_play ? 1 : 0) + "\n";
    t += fmt_input(s.input);
    for (int p = 0; p < 4; p++) {
        const std::string player = "p" + std::to_string(p + 1);
        if (!s.devices.keyboard[p].empty()) t += player + ".keyboard=" + s.devices.keyboard[p] + "\n";
        if (!s.devices.pad[p].empty()) t += player + ".controller=" + s.devices.pad[p] + "\n";
    }
    t += "shader_dir=" + s.shader_dir + "\nshader=" + s.shader + "\n";
    t += fmt_params(s.shader_params);
    write_atomic(ag::paths::settings(), t);
}

const std::vector<int> &cpu_speed_values()
{
    static const std::vector<int> v = { 100, 125, 150, 200, 300 };
    return v;
}
std::vector<std::string> cpu_speed_names()
{
    std::vector<std::string> n;
    for (int p : cpu_speed_values()) n.push_back(p == 100 ? "ORIGINAL" : std::to_string(p) + " %");
    return n;
}
int cpu_speed_index(int percent)
{
    const auto &v = cpu_speed_values();
    for (size_t i = 0; i < v.size(); i++) if (v[i] == percent) return (int)i;
    return 0;
}

std::string game_settings_name(const std::string &game_path)
{
    std::string n = file_stem(game_path);
    for (auto &c : n) if (c == '/' || c == '\\') c = '_';
    return n;
}

GameSettings load_game_settings(const std::string &name)
{
    GameSettings gs;
    NglInputMap input;
    ngl_input_defaults(&input);
    read_kv(ag::paths::game_settings() + "/" + name + ".ini", [&](const std::string &k, const std::string &v) {
        int i = atoi(v.c_str());
        if (k == "region") gs.region = std::clamp(i, -1, 2);
        else if (k == "system") gs.system = std::clamp(i, -1, 1);
        else if (k.rfind("dip", 0) == 0 && k.size() > 3) { int n = atoi(k.c_str() + 3); if (n >= 0 && n < 10) gs.dip[n] = i; }
        else if (k.rfind("count", 0) == 0 && k.size() > 5) { int n = atoi(k.c_str() + 5); if (n >= 0 && n < 2) gs.count[n] = i; }
        else if (k == "shader_mode") gs.shader_mode = std::clamp(i, 0, 2);
        else if (k == "picture_width") gs.picture_width = std::clamp(i, (int)WIDTH_GLOBAL, (int)WIDTH_320);
        else if (k == "shader") gs.shader = v;
        else if (k == "favourite") gs.favourite = i != 0;
        else if (k == "cpu_speed") gs.cpu_speed = std::clamp(i, 100, 400);
        else if (k.rfind("param.", 0) == 0) gs.shader_params[k.substr(6)] = (float)atof(v.c_str());
        else if (read_input_binding(k, v, input)) gs.input = input;
    });
    return gs;
}

void save_game_settings(const std::string &name, const std::string &title, const GameSettings &gs)
{
    make_dirs(ag::paths::game_settings());
    std::string t = "# " + title + "\n";
    char buf[64];
    snprintf(buf, sizeof buf, "region=%d\n", gs.region); t += buf;
    if (gs.system >= 0) { snprintf(buf, sizeof buf, "system=%d\n", gs.system); t += buf; }
    for (int i = 0; i < 10; i++) if (gs.dip[i] >= 0) { snprintf(buf, sizeof buf, "dip%d=%d\n", i, gs.dip[i]); t += buf; }
    for (int i = 0; i < 2; i++) if (gs.count[i] >= 0) { snprintf(buf, sizeof buf, "count%d=%d\n", i, gs.count[i]); t += buf; }
    snprintf(buf, sizeof buf, "shader_mode=%d\n", gs.shader_mode); t += buf;
    if (gs.picture_width != WIDTH_GLOBAL) t += "picture_width=" + std::to_string(gs.picture_width) + "\n";
    if (!gs.shader.empty()) t += "shader=" + gs.shader + "\n";
    if (gs.favourite) t += "favourite=1\n";
    if (gs.cpu_speed != 100) { snprintf(buf, sizeof buf, "cpu_speed=%d\n", gs.cpu_speed); t += buf; }
    if (gs.input) t += fmt_input(*gs.input);
    t += fmt_params(gs.shader_params);
    write_atomic(ag::paths::game_settings() + "/" + name + ".ini", t);
}

void save_game_controls(const std::string &name, const std::string &title, const std::optional<NglInputMap> &input)
{
    GameSettings disk = load_game_settings(name);
    disk.input = input;
    save_game_settings(name, title, disk);
}

PlayStats load_play_stats(const std::string &name)
{
    PlayStats ps;
    read_kv(ag::paths::stats() + "/" + name + ".ini", [&](const std::string &k, const std::string &v) {
        long long i = atoll(v.c_str());
        if (k == "seconds") ps.seconds = std::max(0LL, i);
        else if (k == "last_played") ps.last_played = std::max(0LL, i);
    });
    return ps;
}

void save_play_stats(const std::string &name, const PlayStats &ps)
{
    make_dirs(ag::paths::stats());
    char buf[96];
    snprintf(buf, sizeof buf, "seconds=%lld\nlast_played=%lld\n", ps.seconds, ps.last_played);
    write_atomic(ag::paths::stats() + "/" + name + ".ini", buf);
}

bool load_picture_uses_edges(const std::string &name)
{
    bool edges = false;
    read_kv(ag::paths::picture_settings() + "/" + name + ".ini", [&](const std::string &k, const std::string &v) {
        if (k == "uses_edges") edges = v == "1";
    });
    return edges;
}

void save_picture_uses_edges(const std::string &name)
{
    make_dirs(ag::paths::picture_settings());
    write_atomic(ag::paths::picture_settings() + "/" + name + ".ini", "uses_edges=1\n");
}

int load_picture_covered(const std::string &name)
{
    int covered = 0;
    read_kv(ag::paths::picture_settings() + "/" + name + ".ini", [&](const std::string &k, const std::string &v) {
        if (k == "covered") covered = v == "1" ? 1 : -1;
    });
    return covered;
}

void save_picture_covered(const std::string &name, bool covered)
{
    make_dirs(ag::paths::picture_settings());
    write_atomic(ag::paths::picture_settings() + "/" + name + ".ini", covered ? "covered=1\n" : "covered=0\n");
}

} // namespace ngl
