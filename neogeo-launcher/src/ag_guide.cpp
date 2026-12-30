// SPDX-License-Identifier: GPL-3.0-only
#include "ag_guide.h"
#include "ag_bios.h"
#include "ag_engines.h"
#include "ag_machines.h"
#include "ag_parts.h"
#include <algorithm>
#include <filesystem>
#include <sstream>

namespace ag::guide {
namespace fs = std::filesystem;
static const char *const kStart = "START HERE", *const kArcade = "ARCADE", *const kSony = "SONY", *const kNintendo = "NINTENDO", *const kSega = "SEGA",
                  *const kMore = "MORE CONSOLES", *const kComputers = "COMPUTERS";
static const char *const kPacked = "Also packed in a .zip, .7z or .rar, one game or many.";
static const char *const kPackedDisc = "Also packed in a .zip, .7z or .rar.";
static const char *const kNoFile = "Not needed. The games start by themselves.";

/* " gb sgb " -> ".gb", ".sgb" */
static void endings(Page &p)
{
    for (const auto &id : p.machines) if (const auto *m = machines::find(id)) {
        std::istringstream in(m->endings);
        for (std::string e; in >> e;) if (std::find(p.files.begin(), p.files.end(), "." + e) == p.files.end()) p.files.push_back("." + e);
    }
}
/* how a player's copy is called: the launcher keeps some of them under names of its own */
static std::string usual_name(const bios::File &f)
{
    const std::string m = f.machine;
    return m == "ps2" ? "scph39001.bin or another number" : m == "saturn" ? "sega_101.bin or mpr-17933.bin" : m == "32x" ? "32X_M_BIOS.bin, 32X_S_BIOS.bin and 32X_G_BIOS.bin" : f.name;
}
/* the system files of these machines, each once: of several versions of one any will do, and some come in parts */
static void system_files(Page &p, bool all = false)
{
    std::vector<std::string> names;
    for (const auto &f : bios::all) {
        if (!all && std::find(p.machines.begin(), p.machines.end(), f.machine) == p.machines.end()) continue;
        if (std::find(names.begin(), names.end(), f.name) != names.end()) continue;
        names.push_back(f.name);
        const auto same = std::find_if(p.needs.begin(), p.needs.end(), [&](const Need &n) { return n.what == f.what; });
        if (same != p.needs.end()) { same->files++; same->here += bios::have(f); }
        else p.needs.push_back({ f.what, f.needed, 1, bios::have(f) ? 1 : 0, usual_name(f) });
    }
}
static void board_file(Page &p, const char *zip, const char *of)
{
    std::error_code x;
    p.needs.push_back({ std::string(zip) + ", " + of, true, 1, fs::exists(fs::u8path(bios::folder() + "/" + zip), x) ? 1 : 0 });
}
/* who can play it online: what the launcher itself goes by */
static void online(Page &p)
{
    bool can = false, two = false;
    for (const auto &id : p.machines) {
        const auto *m = machines::find(id);
        two = two || !m || m->players > 1;
        can = can || (engines::match_can(id) && (!m || m->players > 1));
    }
    if (can) p.online = "Yes, for two" + std::string(p.id == "snes" || p.id == "ps1" || p.id == "psp" || p.id == "n64" || p.id == "mame" ? ", and up to four where the game can" : "") +
                        ". Before the first match the launcher checks by itself that the game runs the same on both PCs.";
    else if (two) p.online = "Not yet. Play it together at one PC.";
}
/* What happens when the file is there, on every page in the same order. The words go by what plays the machine: its games
   are saved and left in other ways as long as it is a program of its own (ag_engines.h) */
static void after(Page &p)
{
    const std::string m = p.machines.front(), engine = m == "naomi" ? "dc" : m;
    const bool neo = m == "neogeo", ours = neo || m == "cps" || engines::in_our_player(m), pc = m == "dos";
    const auto packs = parts::engines();
    p.then.push_back({ "Ready", std::string("The game's card is in your library at once, in the tab of its console.") +
        (neo ? " Then the launcher makes the game ready, once: that takes a minute or a few, and the card shows how far it is. With several games one follows the other, and Play puts one first."
         : p.packed == kPackedDisc ? " A packed disc is unpacked first, once: that takes a few minutes, and as much room on the drive as the disc is big. The card shows how far it is." : "") });
    if (std::find(packs.begin(), packs.end(), engine) != packs.end())
        p.then.push_back({ "First start", "The first game you play here opens a few seconds later than the next ones: the launcher unpacks what plays it, once." });
    p.then.push_back({ "Play", ours ? std::string("The game opens in full screen. F11 makes it a window. ") + (pc ? "F12" : "F1") + ", or Start and Select together on a controller, opens the AG Menu: save, picture, sound, buttons, and Quit."
                                    : "The game opens in full screen. To leave it, hold Start and Select on the controller for two seconds, or press Alt+F4." });
    p.then.push_back({ "Save", m == "nds" || m == "dolphin" ? "Save in the game, as on the console. Shift+F1 also keeps the place where you are, and F1 goes back to it."
                             : m == "scummvm" ? "The game is kept by itself once a minute, and Continue goes on from there. The game's own menu saves too."
                             : pc ? "The AG Menu keeps the place where you are. When you close the game, Continue goes on from there."
                             : m == "mame" ? "F5 keeps the place where you are, and F9 goes back to it. When you close the game, Continue goes on from there. MAME cannot do that with every game: the game's page says so."
                             : std::string("F5 keeps the place where you are, and F9 goes back to it. When you close the game, Continue goes on from there.") +
                               (neo || m == "cps" || m == "naomi" ? "" : m == "msx" ? " The MSX's own F5 key is F6." : " What the game saves itself is kept too.") });
}

std::vector<Page> pages()
{
    std::vector<Page> all;
    auto add = [&](const char *group, const char *id, const char *name, const char *lead) -> Page & {
        all.emplace_back();
        Page &p = all.back();
        p.id = id; p.group = group; p.name = name; p.lead = lead;
        return p;
    };
    /* a console with cartridges: one file is one game */
    auto cartridge = [&](const char *group, const char *id, const char *name, const char *lead, std::vector<std::string> machines = {}) -> Page & {
        Page &p = add(group, id, name, lead);
        p.machines = machines.empty() ? std::vector<std::string>{ id } : machines;
        p.packed = kPacked;
        p.steps = { "Press + Add games and choose the game's file, or the ZIP it came in.", "Press Play." };
        p.buttons = id;
        endings(p); system_files(p); online(p);
        if (p.needs.empty()) p.without = kNoFile;
        return p;
    };
    /* one with discs */
    auto disc = [&](const char *group, const char *id, const char *name, const char *lead, std::vector<std::string> files) -> Page & {
        Page &p = add(group, id, name, lead);
        p.machines = { id };
        p.files = std::move(files);
        p.packed = kPackedDisc;
        const bool cue = std::find(p.files.begin(), p.files.end(), ".cue") != p.files.end();
        p.steps = { cue ? "Press + Add games and choose the disc's file: the .chd, or the .cue. The .bin files that belong to a .cue stay beside it."
                        : "Press + Add games and choose the disc's file, or the ZIP it came in.", "Press Play." };
        p.buttons = id;
        system_files(p); online(p);
        if (p.needs.empty()) p.without = kNoFile;
        return p;
    };

    /* ---- for everybody ---- */
    {
        Page &p = add(kStart, "start", "Add your first game", "No game comes with the launcher. You add copies of your own games, and every console gets its own tab in the library.");
        p.steps = { "Press + Add games and choose a game's file. Or drop files, or a whole folder, onto this window.",
                    "The launcher looks into the file, finds out which console it is for and puts it in that console's tab.",
                    "Press Play." };
        p.then = { { "Ready", "The game is in the library at once. A Neo Geo game gets ready first, once: about a minute, in a line over the games that shows how far it is. It comes into the library when Play works at once. Packed discs are unpacked at the first start." },
                   { "First start", "The first game of a console can open a few seconds later than the next ones: the launcher unpacks what plays it, once." },
                   { "Play", "The game opens in full screen. F11 makes it a window. F1, or Start and Select together on a controller, opens the AG Menu: save, picture, sound, buttons, and Quit." },
                   { "Save", "F5 keeps the place where you are, and F9 goes back to it. When you close the game, Continue goes on from there." },
                   { "Online", "A game that can be played online has Host match on its page. Play online with a friend, in this list, says how." } };
        p.notes = { "Leave a ZIP as it is. You need not unpack it or give it another name.",
                    "Your files stay where they are. If you move or delete one, its game leaves the list.",
                    "Many games at once: Add folder takes everything in a folder, three folders deep.",
                    "A game that still lacks a file stands under Not ready, and its page says which file.",
                    "In this list you see for every console what you need, how to add it, and what happens then." };
    }
    {
        Page &p = add(kStart, "bios", "System files (BIOS)", "Some consoles only start with a system file of their own, the BIOS. It belongs to the console's maker, so it is not in the launcher: you add the one of your own console.");
        p.steps = { "Press + Add games and choose the system file, just like a game. It may have any name, and it may be in a ZIP.",
                    "The launcher knows it by what is in it, and keeps a copy.",
                    "The games that waited for it under Not ready can be played at once." };
        system_files(p, true);
        board_file(p, "naomi.zip", "for arcade games of NAOMI");
        board_file(p, "awbios.zip", "for arcade games of Atomiswave");
        std::stable_partition(p.needs.begin(), p.needs.end(), [](const Need &n) { return n.must; });
        p.notes = { "PCSX2 is on this PC already? Then the launcher finds its PlayStation 2 BIOS by itself.",
                    "All other consoles need none." };
    }
    {
        Page &p = add(kStart, "online", "Play online with a friend", "You both need this same version of the launcher and the same game file.");
        p.steps = { "Choose the game in your library and press Host match. A short code appears. It is copied already.",
                    "Send the code to your friend, in any chat.",
                    "Your friend opens Private match, pastes the code and presses Join.",
                    "You see who asks. Let them in, and start the match when everybody is there." };
        p.notes = { "The game runs on your PC and on your friend's at the same time. Only what you press goes over the line, so it needs no fast internet, but the same version and the same game file on both sides.",
                    "The match service does not run your game. It keeps the list of public rooms, turns your address into a short code and brings the two PCs together.",
                    "A game for two at one console becomes a game for two over the internet: your friend's controller is the second one. A PSP game is played through its own wireless mode: host the match, then choose Ad Hoc or multiplayer in the game.",
                    "Windows may ask once whether the launcher may use the network. Allow it.",
                    "No Host match on a game's page? Then it cannot be played online yet. Its console's page in this list says so too.",
                    "Public rooms shows matches that are open to everybody." };
    }
    {
        Page &p = add(kStart, "controllers", "Controllers and keys", "PlayStation, Xbox, Nintendo and most other controllers work, by cable and over Bluetooth.");
        p.steps = { "Connect the controller. The buttons shown in the launcher change to its own.",
                    "The first controller is player 1, the next one player 2, up to four. Another order: Controllers and keyboards.",
                    "Other keys or buttons for a console: open its page in this list and press Keys and buttons." };
        p.notes = { "In a game, F1 opens the AG Menu. On a controller press Start and Select together (PS4: Options and Share. Xbox: Menu and View).",
                    "DS4Windows and programs like it are not needed. Close them first." };
    }

    /* ---- arcade ---- */
    {
        Page &p = add(kArcade, "neogeo", "Neo Geo", "SNK's arcade boards and its console: Metal Slug, The King of Fighters, Samurai Shodown and many more.");
        p.machines = { "neogeo" };
        p.files = { ".zip", ".neo", ".cue", ".chd" };
        p.packed = ".zip and .neo for cartridges. .cue and .chd for the discs of the Neo Geo CD.";
        p.steps = { "Press + Add games and choose the game's ZIP as it is, for example mslug5.zip. Do not unpack it.",
                    "Press Play." };
        p.without = "Not needed. If your own neogeo.zip lies in the same folder, the original start picture is shown too.";
        p.notes = { "On a wide screen you see more of the stage. Metal Slug 5 and The King of Fighters '97 are also played there, up to the new edges. AG Settings, Display, Play on a wide screen: with the arcade's own limits.",
                    "Neo Geo CD: choose the .cue file and leave the disc's other files beside it." };
        p.online = "Yes, for two.";
        p.buttons = "neogeo";
    }
    {
        Page &p = add(kArcade, "cps", "Capcom CPS1 and CPS2", "Street Fighter, Marvel vs. Capcom, Final Fight, Darkstalkers, The Punisher and others.");
        p.machines = { "cps" };
        p.files = { ".zip" };
        p.packed = "The arcade game's ZIP, with the files as MAME has them.";
        p.steps = { "Press + Add games and choose the game's ZIP as it is, for example sf2.zip or mvsc.zip. Do not unpack it.", "Press Play." };
        p.without = kNoFile;
        p.notes = { "Some versions of a game use files of its main version. If a part is missing, the game stands under Not ready and says which ZIP it needs.",
                    "On a wide screen the fighting games, Final Fight, Cadillacs and Dinosaurs and The Punisher show more of the stage and are played there too. AG Settings, Display, Play on a wide screen: with the arcade's own limits, as a fight online always has them." };
        p.buttons = "cps";
    }
    {
        Page &p = add(kArcade, "mame", "Other arcade games", "Thousands of arcade games of all other makers, played by MAME inside the launcher.");
        p.machines = { "mame" };
        p.files = { ".zip" };
        p.packed = "The game's ZIP, with the files as MAME 0.289 has them.";
        p.steps = { "Press + Add games and choose the game's ZIP as it is. Do not unpack it.",
                    "If the game also uses the ZIP of its main version, the launcher names it. Put that ZIP into the same folder.",
                    "Press Play." };
        p.without = "Only a few games need one. The launcher names it then.";
        p.notes = { "Not every game can be saved: its page says so.", "A ZIP for a much older MAME may lack files. The launcher says so when you add it." };
        p.buttons = "mame";
        online(p);
    }
    {
        Page &p = add(kArcade, "naomi", "NAOMI and Atomiswave", "Sega's later arcade boards: Marvel vs. Capcom 2, Metal Slug 6, Crazy Taxi and more than 300 others.");
        p.machines = { "naomi" };
        p.files = { ".zip", ".chd" };
        p.packed = "The game's ZIP. Games on a disc need its .chd too.";
        p.steps = { "Add the system file of its board once: naomi.zip for most games, awbios.zip for Atomiswave. Leave that ZIP as it is.",
                    "Press + Add games and choose the game's ZIP as it is.",
                    "Only for games on a disc: make a folder with the ZIP's name beside it, and put the .chd file into that folder.",
                    "Press Play." };
        board_file(p, "naomi.zip", "for NAOMI games");
        board_file(p, "awbios.zip", "for Atomiswave games");
        p.notes = { "A few games need another system file. The launcher names it.", "We could not try a real game of these boards yet." };
        p.buttons = "naomi";
        online(p);
    }

    /* ---- Sony ---- */
    disc(kSony, "ps1", "PlayStation", "The first PlayStation. Its games are discs, played from a copy of the disc.", { ".cue", ".chd", ".pbp", ".iso" })
        .notes = { "If a game's sticks do nothing: AG Menu, Controls, Controller, Dualshock, sticks on. (The console's pad had a button for that.)",
                   "Metal Slug X (the American disc) shows more of the stage at both sides. AG Menu, Display, Picture shape: Original goes back." };
    {
        Page &p = disc(kSony, "ps2", "PlayStation 2", "Its games are discs, played from a copy of the disc. The console's system file is needed once.", { ".iso", ".chd" });
        p.steps = { "Once: press + Add games and choose the BIOS of your console, for example scph39001.bin. If PCSX2 is on this PC, the launcher finds its BIOS by itself.",
                    "Press + Add games and choose the game: the .iso, the .chd or the ZIP it came in.",
                    "Press Play." };
        p.notes = { "Any version of the BIOS will do. If you add several, the latest is used." };
    }
    {
        Page &p = disc(kSony, "psp", "PSP", "Sony's handheld. Games come as a copy of the disc, or as a download from the store.", { ".iso", ".cso", ".chd", ".pbp" });
        p.steps = { "Press + Add games and choose the game's file, or the ZIP it came in.", "Press Play." };
        p.notes = { "Several players at one PC: PSPs on this PC, on the game's page, gives each of you a PSP. Then choose the game's own wireless mode (Ad Hoc)." };
        p.online = "Yes, up to four, in games with a wireless mode (Ad Hoc). Host the match, then choose that mode in the game.";
    }

    /* ---- Nintendo ---- */
    cartridge(kNintendo, "nes", "NES", "The Nintendo Entertainment System, called Famicom in Japan.").notes = { "Famicom disks (.fds) are not played yet." };
    cartridge(kNintendo, "snes", "Super Nintendo", "The Super Nintendo, called Super Famicom in Japan.");
    cartridge(kNintendo, "n64", "Nintendo 64", "Super Smash Bros., Mario Kart 64, Super Mario 64 and others, for one to four players.");
    {
        Page &p = disc(kNintendo, "dolphin", "GameCube and Wii", "The games of both consoles, played from a copy of the disc.", { ".iso", ".rvz", ".wbfs", ".gcm", ".wia", ".ciso", ".dol" });
        p.steps = { "Press + Add games and choose the game's file, or the ZIP it came in.", "Press Play." };
        p.notes = { "Wii: which controller the game sees (Wii Remote, Nunchuk, Classic Controller) is chosen on the game's page." };
        p.online = "Only in Dolphin's own window for now: Online with Dolphin, on the game's page.";
        p.buttons = "gc";
    }
    cartridge(kNintendo, "gb", "Game Boy, Color and Advance", "All three handhelds. Each has a tab of its own in the library.", { "gb", "gbc", "gba" });
    {
        Page &p = cartridge(kNintendo, "nds", "Nintendo DS", "The handheld with two screens. The mouse is the pen.");
        p.online = "Not yet.";
    }
    cartridge(kNintendo, "vb", "Virtual Boy", "Nintendo's red 3D console, shown as a flat picture.");
    cartridge(kNintendo, "pokemini", "Pok\u00e9mon mini", "The smallest of Nintendo's handhelds.");
    cartridge(kNintendo, "gw", "Game & Watch", "The small LCD games of the eighties.");

    /* ---- Sega ---- */
    cartridge(kSega, "md", "Mega Drive", "Called Genesis in America.").files.push_back(".bin");
    cartridge(kSega, "sms", "Master System, Game Gear", "Sega's 8-bit console and its handheld, and the SG-1000 before them.", { "sms", "gg", "sg1000" });
    {
        Page &p = cartridge(kSega, "32x", "Sega 32X", "The add-on for the Mega Drive. Its three system files are needed once.");
        p.steps.insert(p.steps.begin(), "Once: press + Add games and choose the three system files of the 32X, or a ZIP with them.");
    }
    disc(kSega, "segacd", "Sega CD", "The disc drive for the Mega Drive, called Mega-CD outside America.", { ".cue", ".chd", ".iso" });
    disc(kSega, "saturn", "Sega Saturn", "Its games are discs, played from a copy of the disc.", { ".cue", ".chd", ".ccd" });
    {
        Page &p = disc(kSega, "dc", "Dreamcast", "Its games are discs, played from a copy of the disc.", { ".gdi", ".cdi", ".chd" });
        p.steps = { "Press + Add games and choose the disc's file: the .chd, the .cdi or the .gdi. The files that belong to a .gdi stay beside it.", "Press Play." };
    }

    /* ---- others ---- */
    {
        Page &p = cartridge(kMore, "a2600", "Atari 2600 and 7800", "Atari's two consoles with cartridges.", { "a2600", "a7800" });
        p.files.push_back(".bin");
        p.notes = { "Many other files end in .bin too. So choose a .bin game with + Add games: in a folder it is passed over." };
    }
    cartridge(kMore, "lynx", "Atari Lynx", "Atari's handheld, held upright in some games.");
    cartridge(kMore, "jaguar", "Atari Jaguar", "Atari's last console.");
    cartridge(kMore, "pce", "PC Engine", "Called TurboGrafx-16 in America. The games of the SuperGrafx play too.");
    {
        Page &p = disc(kMore, "pcecd", "PC Engine CD", "The discs of the PC Engine, called TurboGrafx-CD in America. They need a system card, once.", { ".cue", ".chd" });
        p.steps.insert(p.steps.begin(), "Once: press + Add games and choose the Super System Card 3, for example syscard3.pce.");
    }
    cartridge(kMore, "ngp", "Neo Geo Pocket", "SNK's handheld, and the Color after it.", { "ngp", "ngpc" });
    cartridge(kMore, "ws", "WonderSwan", "Bandai's handheld, and the Color after it. Some games are held upright.", { "ws", "wsc" });
    {
        Page &p = cartridge(kMore, "coleco", "ColecoVision", "A console of 1982, with its system file.");
        p.steps.insert(p.steps.begin(), "Once: press + Add games and choose the ColecoVision's BIOS, for example colecovision.rom.");
    }
    {
        Page &p = cartridge(kMore, "vectrex", "Vectrex", "The console with a screen of its own that draws in lines.");
        p.steps.insert(p.steps.begin(), "Once: press + Add games and choose the Vectrex's system file.");
    }

    /* ---- computers ---- */
    {
        Page &p = add(kComputers, "dos", "DOS games", "PC games from before Windows.");
        p.machines = { "dos" };
        p.files = { ".zip", ".dosz" };
        p.packed = "The whole game in one ZIP.";
        p.steps = { "Press + Add games and choose the game's ZIP as it is, with all its files in it.", "Press Play. If the game has several programs, choose one in the list that opens." };
        p.without = kNoFile;
        p.notes = { "The keys are the PC's own, so the AG Menu is on F12 here.", "Click the picture, and the mouse belongs to the game." };
    }
    {
        Page &p = cartridge(kComputers, "msx", "MSX", "The Japanese home computer, and its games on cartridges.");
        p.files.insert(p.files.begin(), ".rom");
        p.notes = { "Games on disk or tape are not taken yet." };
        p.buttons.clear();
    }
    {
        Page &p = add(kComputers, "scummvm", "Adventure games", "Point-and-click adventures such as Monkey Island and Day of the Tentacle, played by ScummVM.");
        p.machines = { "scummvm" };
        p.packed = "The game's whole folder, or a ZIP of it.";
        p.steps = { "Press Add folder and choose the folder with all the game's files, or add a ZIP of it with + Add games. The launcher finds out which game it is.", "Press Play. The mouse does the rest." };
        p.without = kNoFile;
    }
    for (auto &p : all) if (!p.machines.empty()) after(p);
    return all;
}

std::string of(const std::string &machine)
{
    for (const auto &p : pages()) if (p.id == machine || std::find(p.machines.begin(), p.machines.end(), machine) != p.machines.end()) return p.id;
    return "";
}
}
