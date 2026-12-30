// SPDX-License-Identifier: GPL-3.0-only
// The keys and buttons of every machine (ag_buttons.h, ag_pads.h): scripts/test_buttons.sh
#include "ag_buttons.cpp"
#include "ag_pads.cpp"
#include "ag_program_buttons.cpp"
#include <cstdio>
#include <random>

using namespace ag;
using namespace ag::pads;
namespace fs = std::filesystem;
static int failed = 0;
static void check(bool ok, const std::string &what) { if (!ok) { printf("NOT RIGHT: %s\n", what.c_str()); failed++; } }

/* ---- the usual keys and buttons of each machine, written down a second time: they have to stay what they are ---- */
struct Keymap { SDL_Scancode button[16], stick[2][4]; };
static const SDL_Scancode ways[2][4] = { { SDL_SCANCODE_UP, SDL_SCANCODE_DOWN, SDL_SCANCODE_LEFT, SDL_SCANCODE_RIGHT }, { SDL_SCANCODE_I, SDL_SCANCODE_K, SDL_SCANCODE_J, SDL_SCANCODE_L } };
static const SDL_Scancode rows[2][8] = { { SDL_SCANCODE_A, SDL_SCANCODE_S, SDL_SCANCODE_D, SDL_SCANCODE_Z, SDL_SCANCODE_X, SDL_SCANCODE_C, SDL_SCANCODE_Q, SDL_SCANCODE_W },
                                         { SDL_SCANCODE_F, SDL_SCANCODE_G, SDL_SCANCODE_H, SDL_SCANCODE_V, SDL_SCANCODE_B, SDL_SCANCODE_N, SDL_SCANCODE_R, SDL_SCANCODE_T } };
static const SDL_Scancode fours[2][8] = { { SDL_SCANCODE_A, SDL_SCANCODE_S, SDL_SCANCODE_D, SDL_SCANCODE_F, SDL_SCANCODE_Q, SDL_SCANCODE_W, SDL_SCANCODE_E, SDL_SCANCODE_R },
                                          { SDL_SCANCODE_G, SDL_SCANCODE_H, SDL_SCANCODE_B, SDL_SCANCODE_N, SDL_SCANCODE_T, SDL_SCANCODE_Y, SDL_SCANCODE_V, SDL_SCANCODE_M } };
/* (but for two opposite ways at once: of them only the one pressed last, ag_ways.h) */
static Pad then(int player, const Keymap (&layout)[2], const unsigned char *k)
{
    static AgWays cross[kPlayers], by_keys[kPlayers][2];
    Pad p = now[player];
    if (player > 1) { p.held = ag_ways(&cross[player], p.held, UP); return p; }
    const Keymap &m = layout[player];
    for (int b = 0; b < 16; b++) if (m.button[b] && k[m.button[b]]) p.held |= 1u << b;
    for (int s = 0; s < 2; s++) {
        unsigned held = 0;
        for (int way = 0; way < 4; way++) if (m.stick[s][way] && k[m.stick[s][way]]) held |= 1u << way;
        held = ag_ways(&by_keys[player][s], held, 0);
        auto on = [held](int way) { return held >> way & 1 ? 32767 : 0; };
        const int y = on(1) - on(0), x = on(3) - on(2);
        if (x) p.stick[s][0] = (int16_t)x;
        if (y) p.stick[s][1] = (int16_t)y;
    }
    for (int t = 0; t < 2; t++) if (const auto key = m.button[t ? R2 : L2]; key && k[key]) p.trigger[t] = 255;
    p.held = ag_ways(&cross[player], p.held, UP);
    return p;
}
static uint16_t cabinet_then(int player, int has, const unsigned char *k)
{
    uint16_t v = 0;
    auto set = [&v](int bit, bool on) { if (on) v |= (uint16_t)(1u << bit); };
    static AgWays first[kPlayers], second_stick[kPlayers];
    auto one_way = [&v, has, player]() {
        v = (uint16_t)ag_ways(&first[player], v, CUP);
        return has & TWO_STICKS ? (uint16_t)ag_ways(&second_stick[player], v, CB1 + 4) : v;
    };
    const Pad &p = now[player];
    static const Button four[8] = { SOUTH, EAST, WEST, NORTH, L1, R1, L2, R2 }, six[8] = { WEST, NORTH, R1, SOUTH, EAST, R2, L1, L2 };
    for (int i = 0; i < 4; i++) set(CUP + i, p.way(UP + i));
    if (has & TWO_STICKS) {
        for (int i = 0; i < 4; i++) set(CB1 + i, p.on(four[i]) || (i < 2 && p.on(i ? R1 : L1)) || (i > 1 && p.on(i == 3 ? R2 : L2)));
        set(CB1 + 4, p.stick[1][1] < -16000); set(CB1 + 5, p.stick[1][1] > 16000); set(CB1 + 6, p.stick[1][0] < -16000); set(CB1 + 7, p.stick[1][0] > 16000);
    } else for (int i = 0; i < 8; i++) set(CB1 + i, p.on((has & SIX_BUTTONS ? six : four)[i]));
    set(CSTART, p.on(START)); set(CCOIN, p.on(SELECT));
    const int half = player;
    set(CSTART, k[SDL_SCANCODE_1 + half]); set(CCOIN, k[SDL_SCANCODE_5 + half]);
    if (half > 1) return one_way();
    static const SDL_Scancode second[2][4] = { { SDL_SCANCODE_W, SDL_SCANCODE_S, SDL_SCANCODE_A, SDL_SCANCODE_D }, { SDL_SCANCODE_T, SDL_SCANCODE_G, SDL_SCANCODE_F, SDL_SCANCODE_H } };
    for (int i = 0; i < 4; i++) set(CUP + i, k[ways[half][i]]);
    if (has & TWO_STICKS) {
        for (int i = 0; i < 3; i++) set(CB1 + i, k[rows[half][3 + i]]);
        for (int i = 0; i < 4; i++) set(CB1 + 4 + i, k[second[half][i]]);
    } else for (int i = 0; i < 8; i++) set(CB1 + i, k[(has & SIX_BUTTONS ? rows : fours)[half][i]]);
    return one_way();
}
static const Keymap kDolphin[2] = {
    { { SDL_SCANCODE_A, SDL_SCANCODE_S, SDL_SCANCODE_5, SDL_SCANCODE_1, SDL_SCANCODE_T, SDL_SCANCODE_G, SDL_SCANCODE_V, SDL_SCANCODE_B, SDL_SCANCODE_D, SDL_SCANCODE_F,
        SDL_SCANCODE_Q, SDL_SCANCODE_W, SDL_SCANCODE_E, SDL_SCANCODE_R, SDL_SCANCODE_UNKNOWN, SDL_SCANCODE_UNKNOWN },
      { { SDL_SCANCODE_UP, SDL_SCANCODE_DOWN, SDL_SCANCODE_LEFT, SDL_SCANCODE_RIGHT }, { SDL_SCANCODE_I, SDL_SCANCODE_K, SDL_SCANCODE_J, SDL_SCANCODE_L } } },
    { { SDL_SCANCODE_G, SDL_SCANCODE_H, SDL_SCANCODE_6, SDL_SCANCODE_2, SDL_SCANCODE_UNKNOWN, SDL_SCANCODE_UNKNOWN, SDL_SCANCODE_UNKNOWN, SDL_SCANCODE_UNKNOWN, SDL_SCANCODE_B, SDL_SCANCODE_N,
        SDL_SCANCODE_T, SDL_SCANCODE_Y, SDL_SCANCODE_V, SDL_SCANCODE_M, SDL_SCANCODE_UNKNOWN, SDL_SCANCODE_UNKNOWN },
      { { SDL_SCANCODE_I, SDL_SCANCODE_K, SDL_SCANCODE_J, SDL_SCANCODE_L }, { SDL_SCANCODE_UNKNOWN, SDL_SCANCODE_UNKNOWN, SDL_SCANCODE_UNKNOWN, SDL_SCANCODE_UNKNOWN } } } };
static const Keymap kPsp[2] = {
    { { SDL_SCANCODE_A, SDL_SCANCODE_D, SDL_SCANCODE_5, SDL_SCANCODE_1, SDL_SCANCODE_UP, SDL_SCANCODE_DOWN, SDL_SCANCODE_LEFT, SDL_SCANCODE_RIGHT,
        SDL_SCANCODE_S, SDL_SCANCODE_F, SDL_SCANCODE_Q, SDL_SCANCODE_W, SDL_SCANCODE_UNKNOWN, SDL_SCANCODE_UNKNOWN, SDL_SCANCODE_UNKNOWN, SDL_SCANCODE_UNKNOWN },
      { { SDL_SCANCODE_I, SDL_SCANCODE_K, SDL_SCANCODE_J, SDL_SCANCODE_L }, {} } },
    { { SDL_SCANCODE_G, SDL_SCANCODE_B, SDL_SCANCODE_6, SDL_SCANCODE_2, SDL_SCANCODE_I, SDL_SCANCODE_K, SDL_SCANCODE_J, SDL_SCANCODE_L,
        SDL_SCANCODE_H, SDL_SCANCODE_N, SDL_SCANCODE_T, SDL_SCANCODE_Y, SDL_SCANCODE_UNKNOWN, SDL_SCANCODE_UNKNOWN, SDL_SCANCODE_UNKNOWN, SDL_SCANCODE_UNKNOWN },
      { { SDL_SCANCODE_I, SDL_SCANCODE_K, SDL_SCANCODE_J, SDL_SCANCODE_L }, {} } } };

static std::mt19937 chance(20261228);
static bool same(const Pad &a, const Pad &b, uint32_t of = ~0u)
{
    return (a.held & of) == (b.held & of) && !memcmp(a.stick, b.stick, sizeof a.stick) && !memcmp(a.trigger, b.trigger, sizeof a.trigger);
}
/* something held on a controller, as ag::pads::update() has it: a trigger counts as pressed when it is far enough down */
static void any_pad(int player)
{
    Pad &p = now[player];
    p = {};
    p.there = true;
    for (int b = 0; b < kButtons; b++) if (b != L2 && b != R2 && chance() % 5 == 0) p.held |= 1u << b;
    for (int t = 0; t < 2; t++) { p.trigger[t] = (uint8_t)(chance() % 3 ? 0 : chance() % 256); if (p.trigger[t] > 93) p.held |= 1u << (t ? R2 : L2); }
    for (auto &s : p.stick) for (auto &v : s) v = (int16_t)(chance() % 4 ? 0 : (int)(chance() % 65536) - 32768);
}
static void any_keys(unsigned char *k, size_t n)
{
    memset(k, 0, n);
    for (const auto &w : ways) for (const auto s : w) k[s] = chance() % 6 == 0;
    for (const auto &r : rows) for (const auto s : r) k[s] = chance() % 6 == 0;
    for (const auto &r : fours) for (const auto s : r) k[s] = chance() % 6 == 0;
    for (int s = SDL_SCANCODE_1; s <= SDL_SCANCODE_0; s++) k[s] = chance() % 6 == 0;
}

static std::string text_of(const std::string &file)
{
    std::ifstream f(fs::u8path(file), std::ios::binary);
    return std::string((std::istreambuf_iterator<char>(f)), {});
}

/* ---- the settings files of the programs that read the keys themselves, as the launcher wrote them before keys could be chosen ---- */
static std::string ps2_then(bool before = false)      /* before: as version 0.8 wrote them */
{
    static const char *const pad[][3] = {
        { "Up", "Up", "DPadUp" }, { "Right", "Right", "DPadRight" }, { "Down", "Down", "DPadDown" }, { "Left", "Left", "DPadLeft" }, { "Cross", "A", "FaceSouth" }, { "Circle", "S", "FaceEast" }, { "L1", "D", "LeftShoulder" }, { "Square", "Z", "FaceWest" },
        { "Triangle", "X", "FaceNorth" }, { "R1", "C", "RightShoulder" }, { "L2", "Q", "+LeftTrigger" }, { "R2", "W", "+RightTrigger" }, { "Start", "1", "Start" }, { "Select", "5", "Back" }, { "L3", "3", "LeftStick" }, { "R3", "4", "RightStick" },
        { "LUp", "I", "-LeftY" }, { "LRight", "L", "+LeftX" }, { "LDown", "K", "+LeftY" }, { "LLeft", "J", "-LeftX" }, { "RUp", "T", "-RightY" }, { "RRight", "H", "+RightX" }, { "RDown", "G", "+RightY" }, { "RLeft", "F", "-RightX" } };
    static const char *const other[][2] = { { "L1", "D" }, { "Square", "Z" }, { "Triangle", "X" }, { "R1", "C" }, { "L2", "Q" }, { "R2", "W" }, { "RRight", "H" }, { "RLeft", "F" } };
    static const char *const is[][2] = { { "L1", "Q" }, { "Square", "D" }, { "Triangle", "F" }, { "R1", "W" }, { "L2", "E" }, { "R2", "R" }, { "RRight", "B" }, { "RLeft", "V" } };
    std::string t = "[UI]\nStartPaused = false\n\n[Hotkeys]\nSaveStateToSlot = Keyboard/F5\nTogglePause = Keyboard/P\nScreenshot = Keyboard/F8\n\n[Pad]\nMultitapPort1 = false\n\n";
    for (int player = 0; player < 2; player++) {
        const std::string n = std::to_string(player + 1), c = "SDL-" + std::to_string(player) + "/";
        t += "[Pad" + n + "]\nType = DualShock2\nDeadzone = 0\n";
        for (const auto &b : pad) {
            const char *key = b[1];
            for (const auto &o : before ? other : is) if (!strcmp(o[0], b[0])) key = o[1];
            if (!player) t += std::string(b[0]) + " = Keyboard/" + key + "\n";
            if (!player && !strcmp(b[0], "Start")) t += "Start = Keyboard/Return\n";
            t += std::string(b[0]) + " = " + c + b[2] + "\n";
        }
        t += "LargeMotor = " + c + "LargeMotor\nSmallMotor = " + c + "SmallMotor\n\n";
    }
    return t;
}
/* the same text with one word in place of another */
static std::string with(std::string t, const std::string &a, const std::string &b) { t.replace(t.find(a), a.size(), b); return t; }
static const char nds_then[] = "PauseLostFocus = true\n\n[Instance0]\nSaveFilePath = \"\"\n\n[Instance0.Keyboard]\nA = 65\nB = 83\nX = 68\nY = 70\nL = 81\nR = 87\nStart = 49\nSelect = 53\n"
    "Up = 16777235\nDown = 16777237\nLeft = 16777234\nRight = 16777236\nHK_Pause = 80\n\n[Instance0.Joystick]\nA = 1\nB = 0\n";
static const char dc_then[] = "[analog]\n\n[combo]\n\n[digital]\n"
    "bind0 = 4:btn_a\nbind1 = 22:btn_b\nbind2 = 7:btn_x\nbind3 = 9:btn_y\nbind4 = 20:btn_trigger_left\nbind5 = 26:btn_trigger_right\n"
    "bind6 = 30:btn_start\nbind7 = 82:btn_dpad1_up\nbind8 = 81:btn_dpad1_down\nbind9 = 80:btn_dpad1_left\nbind10 = 79:btn_dpad1_right\n"
    "bind11 = 12:btn_analog_up\nbind12 = 14:btn_analog_down\nbind13 = 13:btn_analog_left\nbind14 = 15:btn_analog_right\n"
    "bind15 = 43:btn_menu\nbind16 = 62:btn_quick_save_ram\nbind17 = 66:btn_jump_state_ram\n\n[emulator]\ndead_zone = 10\nversion = 4\n";
static const char naomi_then[] = "[analog]\n\n[combo]\n\n[digital]\n"
    "bind0 = 4:btn_a\nbind1 = 22:btn_b\nbind2 = 7:btn_c\nbind3 = 29:btn_x\nbind4 = 27:btn_y\nbind5 = 6:btn_z\n"
    "bind6 = 30:btn_start\nbind7 = 82:btn_dpad1_up\nbind8 = 81:btn_dpad1_down\nbind9 = 80:btn_dpad1_left\nbind10 = 79:btn_dpad1_right\n"
    "bind11 = 12:btn_analog_up\nbind12 = 14:btn_analog_down\nbind13 = 13:btn_analog_left\nbind14 = 15:btn_analog_right\n"
    "bind15 = 43:btn_menu\nbind16 = 62:btn_quick_save_ram\nbind17 = 66:btn_jump_state_ram\nbind18 = 34:btn_d\nbind19 = 38:btn_dpad2_up\nbind20 = 59:btn_dpad2_down\n"
    "bind21 = 20:btn_trigger_left\nbind22 = 26:btn_trigger_right\n\n[emulator]\ndead_zone = 10\nversion = 4\n";
/* the lines of each section, in any order; a "bind" is only numbered */
static std::vector<std::string> lines_of(const std::string &text)
{
    std::vector<std::string> v;
    std::string section, line;
    for (std::stringstream s(text); std::getline(s, line);) {
        if (line.empty()) continue;
        if (line[0] == '[') section = line;
        else v.push_back(section + " " + (line.rfind("bind", 0) == 0 ? line.substr(line.find('=')) : line));
    }
    std::sort(v.begin(), v.end());
    return v;
}
static bool has(const std::string &text, const std::string &section, const std::string &line)
{
    const auto v = lines_of(text);
    return std::binary_search(v.begin(), v.end(), section + " " + line);
}
static void programs(const std::string &folder)
{
    const struct { const char *kind, *of; std::string then, before; } all[] = {
        { "ps2", "south", ps2_then(), ps2_then(true) }, { "nds", "east", nds_then, with(nds_then, "Y = 70", "Y = 90") }, { "dc", "south", dc_then, with(dc_then, "9:btn_y", "29:btn_y") }, { "naomi", "button1", naomi_then, naomi_then } };
    for (const auto &a : all) {
        const std::string name = a.kind, file = folder + "/" + name + " settings", note = folder + "/" + name + " note";
        const auto put = [&](const std::string &t) { std::ofstream(fs::u8path(file), std::ios::binary) << t; };
        const auto *k = buttons::find(name);
        check(k && k->program, name + ": it has a page");
        if (!k) continue;
        size_t of = 0;
        for (size_t i = 0; i < k->inputs.size(); i++) if (k->inputs[i].id == a.of) of = i;

        /* the usual keys of version 0.8 become the ones of today */
        check(name == "naomi" || lines_of(a.before) != lines_of(a.then), name + ": (the test's own lists)");
        put(a.before);
        program_buttons::write(name, "", file, note, 1);
        check(lines_of(text_of(file)) == lines_of(a.then), name + ": the usual keys of version 0.8 are still there:\n" + text_of(file));
        fs::remove(fs::u8path(note));
        /* what this launcher wrote stays, and so does the rest of the file */
        put(a.then);
        program_buttons::write(name, "", file, note, 1);
        check(lines_of(text_of(file)) == lines_of(a.then), name + ": the usual keys and buttons are others than before:\n" + text_of(file));
        /* a new file, with nothing of them in it */
        std::string bare;
        {
            std::string line;
            const auto usual = buttons::usual(*k);
            const program_buttons::Said s{ *k, usual, true, 1 };
            const auto lines = name == "ps2" ? program_buttons::pcsx2(s) : name == "nds" ? program_buttons::melonds(s) : program_buttons::flycast(s);
            std::set<std::string> ours;
            for (const auto &l : lines) ours.insert(l.name + " = " + l.value);
            for (std::stringstream t(a.then); std::getline(t, line);) if (line.rfind("bind", 0) && !ours.count(line)) bare += line + "\n";
        }
        fs::remove(fs::u8path(note));
        put(bare);
        program_buttons::write(name, "", file, note, 1);
        check(lines_of(bare).size() < 25 && lines_of(text_of(file)) == lines_of(a.then), name + ": a new file:\n" + text_of(file));
        put(name == "nds" || name == "ps2" ? "[Else]\nit = 1\n" : "");   /* not even its section */
        program_buttons::write(name, "", file, note, 1);
        check(lines_of(text_of(file)).size() > 10, name + ": an empty file");
        put(a.then);

        /* a key for all games, another one for one game, and back */
        auto m = buttons::usual(*k), g = m;
        m.key[0][of] = SDL_SCANCODE_P; g.key[0][of] = SDL_SCANCODE_KP_4;
        if (k->inputs[of].pad != buttons::KEY_ONLY) m.pad[0][of] = R2;
        buttons::save(*k, "", m); buttons::save(*k, "Game", g);
        program_buttons::write(name, "Another", file, note, 1);
        const std::string t = text_of(file);
        check(name == "ps2" ? has(t, "[Pad1]", "Cross = Keyboard/P") && has(t, "[Pad1]", "Cross = SDL-0/+RightTrigger") && !has(t, "[Pad1]", "Cross = Keyboard/A") && !has(t, "[Hotkeys]", "TogglePause = Keyboard/P") && has(t, "[Hotkeys]", "Screenshot = Keyboard/F8")
            : name == "nds" ? has(t, "[Instance0.Keyboard]", "A = 80") && has(t, "[Instance0.Keyboard]", "HK_Pause = -1") && has(t, "[Instance0.Joystick]", "A = 1")
            : has(t, "[digital]", "= 19:btn_a") && !has(t, "[digital]", "= 4:btn_a") && has(t, "[digital]", "= 43:btn_menu"), name + ": a key of the player's own:\n" + t);
        program_buttons::write(name, "Game", file, note, 1);
        const std::string u = text_of(file);
        check(name == "ps2" ? has(u, "[Pad1]", "Cross = Keyboard/Numpad4") && has(u, "[Hotkeys]", "TogglePause = Keyboard/P") : name == "nds" ? has(u, "[Instance0.Keyboard]", "A = 536870964")
            : has(u, "[digital]", "= 92:btn_a"), name + ": one game's own:\n" + u);
        buttons::share(*k, "Game"); buttons::save(*k, "", buttons::usual(*k));
        program_buttons::write(name, "Game", file, note, 1);
        check(lines_of(text_of(file)) == lines_of(a.then), name + ": the usual ones again:\n" + text_of(file));

        /* set in the program's own window: it stays, until something is chosen here */
        std::string own = text_of(file);
        const std::string from = name == "ps2" ? "Circle = Keyboard/S" : name == "nds" ? "B = 83" : "22:btn_b", to = name == "ps2" ? "Circle = Keyboard/M" : name == "nds" ? "B = 77" : "16:btn_b";
        own.replace(own.find(from), from.size(), to);
        put(own);
        program_buttons::write(name, "", file, note, 1);
        check(text_of(file) == own, name + ": what was set in the program itself is lost");
        buttons::save(*k, "", m);
        program_buttons::write(name, "", file, note, 1);
        check(lines_of(text_of(file)) == lines_of(t), name + ": what is chosen here counts");
        buttons::save(*k, "", buttons::usual(*k));
    }
    /* every key that can be chosen is one for all of them, but what a keyboard here has not got */
    for (int s = SDL_SCANCODE_A; s <= SDL_SCANCODE_KP_PERIOD; s++) check(!program_buttons::qt(s, true).name.empty() || s == SDL_SCANCODE_ESCAPE || s == SDL_SCANCODE_TAB || s == SDL_SCANCODE_NONUSHASH, std::string("PCSX2 has no name for ") + SDL_GetScancodeName((SDL_Scancode)s));
    using program_buttons::key_in;
    check(key_in("ps2", SDL_SCANCODE_KP_PLUS) == SDL_SCANCODE_KP_PLUS && key_in("ps2", SDL_SCANCODE_RCTRL) == SDL_SCANCODE_LCTRL && key_in("nds", SDL_SCANCODE_RSHIFT) == SDL_SCANCODE_RSHIFT && key_in("dc", SDL_SCANCODE_RSHIFT) == SDL_SCANCODE_RSHIFT, "keys as the programs know them");
    int places[12];
    check(!program_buttons::ds_pad("", places) && places[0] == EAST && places[1] == SOUTH && places[7] == START && places[8] == UP, "DS: the usual buttons");
    auto m = buttons::usual(*buttons::find("nds"));
    std::swap(m.pad[0][4], m.pad[0][5]);
    buttons::save(*buttons::find("nds"), "Game", m);
    check(program_buttons::ds_pad("Game", places) && places[0] == SOUTH && places[1] == EAST && !program_buttons::ds_pad("Another", places), "DS: a game's own buttons");
}

int main(int argc, char **argv)
{
    /* the files are the test's own */
    const std::string folder = argc > 1 ? argv[1] : ".";
    plat_setenv("XDG_CONFIG_HOME", (folder + "/config").c_str());
    plat_setenv("XDG_CACHE_HOME", (folder + "/cache").c_str());
    static unsigned char k[SDL_NUM_SCANCODES];
    unsigned char *real = const_cast<unsigned char *>(SDL_GetKeyboardState(nullptr));   /* (cabinet() reads SDL's own) */

    /* every machine: names, and words of the file, only once; no key twice for a player, but where it was so before */
    for (const auto &kind : buttons::all()) {
        check(kind.inputs.size() <= buttons::kMost && kind.inputs.size() > 4 && kind.players >= 1 && kind.players <= kPlayers, kind.id + ": its size");
        check(buttons::find(kind.id) == &kind, kind.id + ": there is another one of this name");
        for (size_t i = 0; i < kind.inputs.size(); i++) for (size_t j = 0; j < i; j++) {
            const auto &a = kind.inputs[i], &b = kind.inputs[j];
            check(a.id != b.id && a.name != b.name, kind.id + ": " + a.name + " and " + b.name + " are called the same");
            check(kind.capcom || a.to != b.to, kind.id + ": " + a.name + " and " + b.name + " are the same button");
            check(a.pad < 0 || a.pad != b.pad, kind.id + ": " + a.name + " and " + b.name + " are on the same button of a controller");
            for (int p = 0; p < kPlayers; p++) check(!a.key[p] || a.key[p] != b.key[p] || (kind.id == "psp" && p == 1), kind.id + ": " + a.name + " and " + b.name + " have the same key");
        }
    }

    /* the usual ones are what they were */
    int tried = 0;
    for (const auto &m : machines::all) {
        if (!*m.file || m.computer || !strcmp(m.id, "n64")) continue;   /* (the Nintendo 64: below) */
        Keymap was[2] = {};
        uint32_t of = 0;
        for (int p = 0; p < 2; p++) {
            for (int i = 0; i < 4; i++) was[p].button[UP + i] = ways[p][i];
            if (*m.start) was[p].button[START] = p ? SDL_SCANCODE_2 : SDL_SCANCODE_1;
            if (*m.select) was[p].button[SELECT] = p ? SDL_SCANCODE_6 : SDL_SCANCODE_5;
            const bool four = strstr(" ps1 nes snes gb gbc gba vectrex ", (std::string(" ") + m.id + " ").c_str());
            int at = 0;                           /* (A S D F the buttons, Q W E R the ones at the front) */
            for (size_t i = 0; i < m.buttons.size() && i < 8; i++) if (const int id = m.buttons[i].id; id >= 0 && *m.buttons[i].name)
                was[p].button[id] = !four ? rows[p][i] : id == L1 ? fours[p][4] : id == R1 ? fours[p][5] : id == L2 ? fours[p][6] : id == R2 ? fours[p][7] : fours[p][at++];
        }
        of = ~0u;
        const auto c = buttons::controls(m.id, "a game");
        for (int n = 0; n < 4000; n++, tried++) for (int p = 0; p < kPlayers; p++) {
            any_pad(p); any_keys(k, sizeof k);
            if (!same(hands(p, c, -1, k), then(p, was, k), of)) { check(false, std::string(m.id) + ": the usual keys and buttons are others than before"); n = 4000; break; }
        }
    }
    {   /* the Nintendo 64: each key of player 1, one after the other; its two sticks, and a C button that is on another one too */
        static const struct { SDL_Scancode key; int button, stick, axis, way; } is[] = {
            { SDL_SCANCODE_A, SOUTH }, { SDL_SCANCODE_S, WEST }, { SDL_SCANCODE_D, L2 }, { SDL_SCANCODE_Q, L1 }, { SDL_SCANCODE_F, R1 }, { SDL_SCANCODE_1, START }, { SDL_SCANCODE_T, UP }, { SDL_SCANCODE_G, DOWN },
            { SDL_SCANCODE_V, LEFT }, { SDL_SCANCODE_B, RIGHT }, { SDL_SCANCODE_UP, -1, 0, 1, -1 }, { SDL_SCANCODE_DOWN, -1, 0, 1, 1 }, { SDL_SCANCODE_LEFT, -1, 0, 0, -1 }, { SDL_SCANCODE_RIGHT, -1, 0, 0, 1 },
            { SDL_SCANCODE_I, -1, 1, 1, -1 }, { SDL_SCANCODE_K, -1, 1, 1, 1 }, { SDL_SCANCODE_J, -1, 1, 0, -1 }, { SDL_SCANCODE_L, -1, 1, 0, 1 } };
        const auto *n64 = buttons::find("n64");
        auto more = buttons::usual(*n64);
        for (size_t i = 0; i < n64->inputs.size(); i++) if (n64->inputs[i].id == "c_up") more.pad[0][i] = NORTH;
        buttons::save(*n64, "Another", more);
        const auto c = buttons::controls("n64", ""), other = buttons::controls("n64", "Another");
        for (int p = 0; p < kPlayers; p++) now[p] = Pad();
        for (const auto &w : is) {
            memset(k, 0, sizeof k);
            k[w.key] = 1;
            const Pad one = hands(0, c, -1, k), two = hands(1, c, -1, k);
            bool right = w.button >= 0 ? one.held == 1u << w.button : !one.held;
            for (int s = 0; s < 2; s++) for (int a = 0; a < 2; a++) right &= one.stick[s][a] == (w.button < 0 && s == w.stick && a == w.axis ? w.way * 32767 : 0);
            check(right && !two.held && !two.stick[0][0] && !two.stick[0][1] && !two.stick[1][0] && !two.stick[1][1], std::string("Nintendo 64: the key ") + SDL_GetScancodeName(w.key));
            tried++;
        }
        memset(k, 0, sizeof k);
        now[0].held = 1u << NORTH;
        check(!hands(0, c, -1, k).stick[1][1] && hands(0, other, -1, k).stick[1][1] == -32767 && !hands(0, other, -1, k).on(NORTH), "Nintendo 64: C up on a button of the player's choice");
        buttons::share(*n64, "Another");
        /* Super Smash Bros. has its own: attack W, special E, grab D, shield S, taunt Q, jump Space; and what the player chose for the machine counts there too */
        now[0] = Pad();
        const auto held = [&](const buttons::Controls &by, SDL_Scancode key) { memset(k, 0, sizeof k); k[key] = 1; return hands(0, by, -1, k); };
        auto smash = buttons::controls("n64", "smash_brothers");
        check(held(smash, SDL_SCANCODE_W).held == 1u << SOUTH && held(smash, SDL_SCANCODE_E).held == 1u << WEST && held(smash, SDL_SCANCODE_D).held == 1u << R1 && held(smash, SDL_SCANCODE_S).held == 1u << L2 &&
              held(smash, SDL_SCANCODE_Q).held == 1u << L1 && held(smash, SDL_SCANCODE_SPACE).stick[1][1] == -32767 && !held(smash, SDL_SCANCODE_A).held && held(smash, SDL_SCANCODE_LEFT).stick[0][0] == -32767, "Super Smash Bros.: its keys");
        auto chosen = buttons::usual(*n64);
        for (size_t i = 0; i < n64->inputs.size(); i++) if (n64->inputs[i].id == "south") chosen.key[0][i] = SDL_SCANCODE_E;
        buttons::save(*n64, "", chosen);
        smash = buttons::controls("n64", "smash_brothers");
        check(held(smash, SDL_SCANCODE_E).held == 1u << SOUTH && held(smash, SDL_SCANCODE_S).held == 1u << WEST && !held(smash, SDL_SCANCODE_W).held, "Super Smash Bros.: the player's own keys of the Nintendo 64");
        buttons::save(*n64, "", buttons::usual(*n64));
        /* a usual key that the player gave to another button, in an older version for example, is that one's */
        const auto *snes = buttons::find("snes");
        auto older = buttons::usual(*snes);
        for (size_t i = 0; i < snes->inputs.size(); i++) if (snes->inputs[i].id == "l1") older.key[0][i] = SDL_SCANCODE_S;
        buttons::save(*snes, "", older);
        const auto by = buttons::controls("snes", "a game");
        check(held(by, SDL_SCANCODE_S).held == 1u << L1 && !held(by, SDL_SCANCODE_Q).held && held(by, SDL_SCANCODE_A).held, "a usual key on another button is only that one's");
        buttons::save(*snes, "", buttons::usual(*snes));
    }
    /* (both remember which of two opposite ways was pressed last: they begin with none) */
    memset(k, 0, sizeof k);
    for (int p = 0; p < kPlayers; p++) { now[p] = Pad(); hands(p, buttons::controls("gc", ""), -1, k); then(p, kDolphin, k); }
    for (int n = 0; n < 20000; n++, tried++) for (int p = 0; p < kPlayers; p++) {
        any_pad(p); any_keys(k, sizeof k);
        if (!same(hands(p, buttons::controls("gc", ""), -1, k), then(p, kDolphin, k), ~(1u << SELECT | 1u << L1))) { check(false, "GameCube: other than before"); n = 20000; break; }   /* (it has neither) */
        Pad was = then(p, kDolphin, k), is = hands(p, buttons::controls("wii", ""), -1, k);
        if (!same(is, was)) { check(false, "Wii: other than before"); n = 20000; break; }
        is = hands(p, buttons::controls("wiic", ""), -1, k);
        if (!same(is, was)) { check(false, "Wii with the Classic Controller: other than before"); n = 20000; break; }
        /* (Q and W were L and R on a PSP as well as D and C: they are free now) */
        if (!same(hands(p, buttons::controls("psp", ""), -1, k), then(p, kPsp, k))) { check(false, "PSP: other than before"); n = 20000; break; }
        if (n > 2000) n += 9;
    }
    for (int has : { 0, (int)SIX_BUTTONS, (int)TWO_STICKS, SIX_BUTTONS | TWO_STICKS }) {
        const auto c = buttons::controls(buttons::arcade_kind(has), "");
        for (int n = 0; n < 20000; n++, tried++) for (int p = 0; p < kPlayers; p++) {
            any_pad(p); any_keys(real, SDL_NUM_SCANCODES);
            if (cabinet(p, has, c) != cabinet_then(p, has, real)) { check(false, "arcade " + std::to_string(has) + ": other than before"); n = 20000; break; }
        }
        memset(real, 0, SDL_NUM_SCANCODES);
    }
    /* two opposite ways never reach a game together, and the one pressed last does */
    {
        const auto c = buttons::controls("snes", "");
        memset(k, 0, sizeof k);
        now[0] = {};
        k[SDL_SCANCODE_LEFT] = 1; check(hands(0, c, -1, k).held == 1u << LEFT, "left alone");
        k[SDL_SCANCODE_RIGHT] = 1; check(hands(0, c, -1, k).held == 1u << RIGHT && hands(0, c, -1, k).held == 1u << RIGHT, "right after left");
        now[0].held = 1u << UP; check(hands(0, c, -1, k).held == (1u << RIGHT | 1u << UP), "and up on a controller beside them");
        now[0].held = 0; k[SDL_SCANCODE_RIGHT] = 0; check(hands(0, c, -1, k).held == 1u << LEFT, "left, still held");
        k[SDL_SCANCODE_LEFT] = 0; hands(0, c, -1, k);
        k[SDL_SCANCODE_LEFT] = k[SDL_SCANCODE_RIGHT] = 1; check(!hands(0, c, -1, k).held, "both in the same moment");
        memset(k, 0, sizeof k); hands(0, c, -1, k);
        for (int n = 0; n < 20000; n++, tried++) for (int p = 0; p < kPlayers; p++) {
            any_pad(p); any_keys(k, sizeof k);
            const uint32_t h = hands(p, c, -1, k).held >> UP;
            if ((h & 3) == 3 || (h >> 2 & 3) == 3) { check(false, "two opposite ways at once"); n = 20000; break; }
        }
    }
    /* a second player at the same keyboard of a GameCube: keys of both are theirs */
    {
        const auto c = buttons::controls("gc", "");
        memset(k, 0, sizeof k);
        now[0] = {};
        k[SDL_SCANCODE_I] = k[SDL_SCANCODE_G] = k[SDL_SCANCODE_UP] = k[SDL_SCANCODE_A] = 1;   /* (I and G are the second one's too) */
        const Pad alone = hands(0, c, -1, k), beside = hands(0, c, 1, k);
        check(alone.stick[1][1] == -32767 && alone.on(DOWN) && alone.on(SOUTH), "GameCube: the first player alone");
        check(!beside.stick[1][1] && !beside.on(DOWN) && beside.on(SOUTH) && beside.stick[0][1] == -32767, "GameCube: the first player beside a second one");
    }

    /* what a player chooses: used, kept, and only what was changed */
    const auto *snes = buttons::find("snes");
    auto at = [](const buttons::Kind &kind, const char *id) { for (size_t i = 0; i < kind.inputs.size(); i++) if (kind.inputs[i].id == id) return i; return (size_t)0; };
    {
        auto m = buttons::load(*snes);
        const size_t b = at(*snes, "south"), a = at(*snes, "east");
        m.key[0][b] = SDL_SCANCODE_RETURN; m.pad[0][b] = R2; m.pad[0][a] = -1;
        check(buttons::save(*snes, "", m), "it is saved");
        check(buttons::own(*snes, "") && !buttons::own(*snes, "Game [!] = 1"), "all games have it, one has none of its own");
        const auto back = buttons::load(*snes, "Game [!] = 1");
        check(!memcmp(&back, &m, sizeof m), "what is saved comes back");
        const std::string text = text_of(paths::config() + "/buttons.ini");
        check(text == "[snes]\nkeyboard1.south = Return\ngamepad1.south = righttrigger\ngamepad1.east = none\n", "only what was changed is in the file:\n" + text);
        const auto c = buttons::controls("snes", "");
        memset(k, 0, sizeof k);
        now[0] = now[1] = {};
        now[0].held = 1u << R2 | 1u << EAST | 1u << L3; now[0].trigger[1] = 200;
        Pad p = hands(0, c, -1, k);
        check(p.held == (1u << SOUTH | 1u << L3) && !p.trigger[1], "the right trigger is B, A is nothing, a button that the game has not got goes through");
        now[0] = {};
        now[0].held = 1u << SOUTH;
        check(!hands(0, c, -1, k).held, "where B was is nothing now");
        now[0] = {};
        k[SDL_SCANCODE_RETURN] = 1;
        check(hands(0, c, -1, k).held == 1u << SOUTH && uses(c, SDL_SCANCODE_RETURN) && !uses(c, SDL_SCANCODE_F1), "Enter is B");
        k[SDL_SCANCODE_A] = 1; k[SDL_SCANCODE_RETURN] = 0;
        check(!hands(0, c, -1, k).held, "A is no longer B");
        k[SDL_SCANCODE_A] = 0; k[SDL_SCANCODE_G] = 1;
        check(hands(1, c, -1, k).held == 1u << SOUTH, "player 2 has the usual ones");
        k[SDL_SCANCODE_G] = 0;

        /* one game's own: whole, so that it stays when those of all games change */
        auto g = back;
        g.key[1][a] = SDL_SCANCODE_KP_5;
        check(buttons::save(*snes, "Game [!] = 1", g) && buttons::own(*snes, "Game [!] = 1") && !buttons::own(*snes, "Another"), "a game has its own");
        check(buttons::save(*snes, "", buttons::usual(*snes)) && !buttons::own(*snes, ""), "all games: the usual ones again");
        auto now_ = buttons::load(*snes, "Game [!] = 1");
        check(!memcmp(&now_, &g, sizeof g), "the game's own stay");
        check(buttons::share(*snes, "Game [!] = 1") && !buttons::own(*snes, "Game [!] = 1"), "the game goes by all games again");
        now_ = buttons::load(*snes, "Game [!] = 1");
        const auto u = buttons::usual(*snes);
        check(!memcmp(&now_, &u, sizeof u), "and has the usual ones");
        check(text_of(paths::config() + "/buttons.ini").empty(), "nothing is left in the file");
    }
    /* a trigger keeps how far it is pressed, on the other side too; a button pressed for it is a trigger pressed down */
    {
        const auto *gc = buttons::find("gc");
        auto m = buttons::usual(*gc);
        m.pad[0][at(*gc, "l2")] = R2; m.pad[0][at(*gc, "r2")] = L1;
        buttons::save(*gc, "", m);
        const auto c = buttons::controls("gc", "");
        memset(k, 0, sizeof k);
        now[0] = {};
        now[0].trigger[1] = 60; now[0].trigger[0] = 90; now[0].held = 1u << L1;
        const Pad p = hands(0, c, -1, k);
        check(p.trigger[0] == 60 && p.trigger[1] == 255 && p.held == 1u << R2, "GameCube: the triggers, chosen the other way round");
        buttons::save(*gc, "", buttons::usual(*gc));
    }
    /* a Capcom game's are cps2recomp's words, in its own settings, and the rest of that file stays */
    {
        const auto kind = buttons::capcom("Attack | Jump", 2);
        check(kind.id == "cpsfew" && kind.inputs.size() == 8 && kind.inputs[4].name == "ATTACK" && kind.inputs[5].id == "mp" && kind.inputs[5].pad == SOUTH && kind.players == 2, "Attack and Jump");
        check(buttons::capcom("", 4).inputs.size() == 14, "a fighting game's");
        const std::string file = paths::cps_settings() + "/punisher/settings.ini";
        fs::create_directories(fs::u8path(file).parent_path());
        { std::ofstream f(fs::u8path(file), std::ios::binary); f << "; mine\r\n[video]\r\nscale = 3\r\n\r\n[keyboard1]\r\nlp = P\r\n[features]\r\nwidescreen = 1\r\n"; }
        auto m = buttons::load(kind, "punisher");
        check(m.key[0][4] == SDL_SCANCODE_P && buttons::own(kind, "punisher"), "what the game's own menu wrote is read");
        m.pad[1][5] = R1;
        check(buttons::save(kind, "punisher", m), "saved");
        const auto b = buttons::load(kind, "punisher");
        check(!memcmp(&b, &m, sizeof m), "and comes back");
        check(buttons::share(kind, "punisher") && !buttons::own(kind, "punisher"), "as all games again");
        const std::string left = text_of(file);
        check(left.find("; mine\n[video]\nscale = 3\n") == 0 && left.find("[features]\nwidescreen = 1\n") != left.npos && left.find("lp") == left.npos, "the other settings stay:\n" + left);
        m = buttons::usual(kind);
        m.key[0][5] = SDL_SCANCODE_SPACE;
        buttons::save(kind, "", m);
        check(fs::exists(fs::u8path(buttons::capcom_files() + "-others.ini")) && !fs::exists(fs::u8path(buttons::capcom_files() + "-fighters.ini")), "those of all games that name their buttons are in a file of their own");
    }
    /* an arcade game says what it has */
    {
        check(!buttons::arcade_known("sf2") && buttons::arcade("sf2").id == "mame", "not played yet");
        buttons::arcade_is("sf2", SIX_BUTTONS, { "Jab Punch", "Strong Punch", "Fierce Punch", "Short Kick", "Forward Kick", "Roundhouse Kick" });
        buttons::arcade_is("pang", 0, { "Button 1" });
        const auto kind = buttons::arcade("sf2");
        check(buttons::arcade_known("sf2") && kind.id == "mame6" && kind.inputs.size() == 12 && kind.inputs[4].name == "JAB PUNCH" && kind.inputs[4].pad == WEST, "Street Fighter II");
        check(buttons::arcade("pang").inputs.size() == 7, "one button");
        auto m = buttons::load(kind, "sf2");
        m.pad[0][4] = L1;
        buttons::save(kind, "sf2", m);
        now[0] = {};
        now[0].held = 1u << L1;
        check(cabinet(0, SIX_BUTTONS, buttons::controls(buttons::arcade_kind(SIX_BUTTONS), "sf2")) == 1u << CB1, "the left shoulder is the first button");
    }
    programs(folder);
    SDL_SetHint(SDL_HINT_VIDEODRIVER, "dummy");
    if (!SDL_InitSubSystem(SDL_INIT_VIDEO)) { programs(folder); SDL_QuitSubSystem(SDL_INIT_VIDEO); }   /* (with SDL's own table of what a key types) */
    if (failed) printf("%d things are not right\n", failed);
    else printf("The keys and buttons are right: %d machines, %d tries with the usual ones\n", (int)buttons::all().size(), tried);
    return failed != 0;
}
