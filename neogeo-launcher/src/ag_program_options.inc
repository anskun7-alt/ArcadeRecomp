// SPDX-License-Identifier: GPL-3.0-only
// The settings of the programs that play a machine by themselves (ag_engines.h), as far as a player needs them: chosen on
// the launcher's pages like those of the engines in our own player (ag_options.cpp includes this). A line here goes when its
// machine moves into our player: its engine says then itself what it has.
//   where it goes: a section and a name in the program's own settings file, or a word of its command line
const std::vector<Value> kOffOn = { { "false", "Off" }, { "true", "On" } }, kVolume = { { "25", "25 %" }, { "50", "50 %" }, { "75", "75 %" }, { "100", "100 %" } },
                         kLoud = { { "0", "Off" }, { "64", "25 %" }, { "128", "50 %" }, { "192", "75 %" }, { "256", "100 %" } };
const char *const kSharp = "Draws them with more points than the console did. Choose less if a game becomes slow.";
const std::vector<Program> programs = {
    // PlayStation 2: PCSX2.ini
    { "ps2", "EmuCore/GS", "upscale_multiplier", "Sharpness of 3D scenes", kSharp, "1", { { "1", "As on the console" }, { "2", "2 times (for 1280x720)" }, { "3", "3 times (for 1920x1080)" }, { "4", "4 times (for 2560x1440)" }, { "6", "6 times (for 4K)" } } },
    { "ps2", "EmuCore/GS", "AspectRatio", "Shape of the picture", "Wide is for games with a wide picture in their own settings, and with the setting below.", "Auto 4:3/3:2", { { "Auto 4:3/3:2", "As the game has it" }, { "16:9", "Wide (16:9)" }, { "Stretch", "The whole window" } } },
    { "ps2", "EmuCore", "EnableWideScreenPatches", "More at both sides", "For the games PCSX2 knows a change for: they show more of the scene. Choose the shape \"Wide\" too.", "false", kOffOn },
    { "ps2", "EmuCore", "EnableNoInterlacingPatches", "Picture without trembling lines", "For the games PCSX2 knows a change for.", "false", kOffOn },
    { "ps2", "EmuCore/GS", "TVShader", "Look of an old television", "", "0", { { "0", "Off" }, { "1", "Lines" }, { "5", "Lines and dots" } } },
    { "ps2", "EmuCore", "EnableFastBoot", "The console's own start", "", "true", { { "true", "Go straight to the game" }, { "false", "Show it" } } },
    { "ps2", "SPU2/Output", "StandardVolume", "Volume", "", "100", kVolume },
    // Wii and GameCube: words of Dolphin's command line
    { "dolphin", "Graphics.Settings", "InternalResolution", "Sharpness of 3D scenes", kSharp, "1", { { "1", "As on the console" }, { "2", "2 times (for 1280x720)" }, { "3", "3 times (for 1920x1080)" }, { "4", "4 times (for 2560x1440)" }, { "6", "6 times (for 4K)" } } },
    { "dolphin", "Graphics.Settings", "AspectRatio", "Shape of the picture", "", "0", { { "0", "As the game has it" }, { "1", "Wide (16:9)" }, { "2", "4:3" }, { "3", "The whole window" } } },
    { "dolphin", "Graphics.Settings", "wideScreenHack", "More at both sides", "For games that only know a 4:3 picture: 3D scenes show more. At the edges things can come and go.", "False", { { "False", "Off" }, { "True", "On" } } },
    { "dolphin", "Graphics.Settings", "MSAA", "Smooth edges", "", "1", { { "1", "Off" }, { "2", "A little" }, { "4", "More" }, { "8", "Most" } } },
    { "dolphin", "Dolphin.DSP", "Volume", "Volume", "", "100", kVolume },
    // PSP: ppsspp.ini
    { "psp", "Graphics", "InternalResolution", "Sharpness of 3D scenes", kSharp, "0", { { "0", "As sharp as the window" }, { "1", "As on the PSP" }, { "2", "2 times" }, { "3", "3 times" }, { "4", "4 times" } } },
    { "psp", "DisplayLayout.Landscape", "DisplayStretch", "Shape of the picture", "", "False", { { "False", "As on the PSP" }, { "True", "The whole window" } } },
    { "psp", "Graphics", "TexScalingLevel", "Finer drawings", "Smooths the drawings that the scenes are covered with. For a fast PC.", "1", { { "1", "Off" }, { "2", "2 times" }, { "3", "3 times" }, { "4", "4 times" } } },
    { "psp", "Graphics", "TextureFiltering", "Smoothing", "", "1", { { "1", "As the game has it" }, { "2", "Sharp points" }, { "3", "Smooth" }, { "4", "Best" } } },
    { "psp", "Graphics", "FrameSkip", "For a slow PC", "Leaves out pictures, so that the game keeps its speed.", "0", { { "0", "Show every picture" }, { "1", "Leave out every second one" }, { "2", "Leave out two of three" } } },
    { "psp", "Sound", "GameVolume", "Volume", "", "100", kVolume },
    // Nintendo DS: melonDS.toml
    { "nds", "Instance0.Window0", "ScreenLayout", "The two screens", "", "0", { { "0", "As on the DS" }, { "1", "One above the other" }, { "2", "Side by side" }, { "3", "One large, both small" } } },
    { "nds", "Instance0.Window0", "ScreenSizing", "Size of the screens", "", "0", { { "0", "Both the same" }, { "1", "The upper one larger" }, { "2", "The lower one larger" }, { "3", "The livelier one larger" }, { "4", "Only the upper one" }, { "5", "Only the lower one" } } },
    { "nds", "3D.GL", "ScaleFactor", "Sharpness of 3D scenes", kSharp, "1", { { "1", "As on the DS" }, { "2", "2 times" }, { "4", "4 times" }, { "6", "6 times" } }, "3D", "Renderer", "1", "0" },
    { "nds", "Instance0.Window0", "ScreenFilter", "Look", "", "true", { { "true", "Smooth" }, { "false", "Sharp points" } } },
    // Dreamcast, NAOMI and Atomiswave: emu.cfg
    { "dc", "config", "rend.Resolution", "Sharpness of 3D scenes", kSharp, "480", { { "480", "As on the console" }, { "960", "2 times" }, { "1440", "3 times" }, { "1920", "4 times" } } },
    { "dc", "config", "rend.WideScreen", "More at both sides", "3D scenes show more on a wide screen. At the edges things can come and go.", "no", { { "no", "Off" }, { "yes", "On" } } },
    { "dc", "config", "rend.WidescreenGameHacks", "Changes for a wide picture", "For the games Flycast knows a change for: the whole game becomes wide, without faults at the edges.", "no", { { "no", "Off" }, { "yes", "On" } } },
    { "dc", "config", "rend.TextureFiltering", "Smoothing", "", "0", { { "0", "As the game has it" }, { "1", "Sharp points" }, { "2", "Smooth" } } },
    { "dc", "config", "Dreamcast.Region", "Console sold in", "", "1", { { "0", "Japan" }, { "1", "USA" }, { "2", "Europe" } } },
    { "dc", "config", "Dreamcast.Language", "Language", "Games with several languages ask the console for it.", "1", { { "0", "Japanese" }, { "1", "English" }, { "2", "German" }, { "3", "French" }, { "4", "Spanish" }, { "5", "Italian" } } },
    { "dc", "config", "aica.Volume", "Volume", "", "100", kVolume },
    // other arcade games: words of MAME's command line
    { "mame", "-", "filter", "Look", "", "1", { { "1", "Smooth" }, { "0", "Sharp points" } } },
    { "mame", "-", "keepaspect", "Shape of the picture", "", "1", { { "1", "As in the arcade" }, { "0", "The whole window" } } },
    { "mame", "-", "autoframeskip", "For a slow PC", "Leaves out pictures when the PC is too slow, so that the game keeps its speed.", "0", { { "0", "Show every picture" }, { "1", "Leave out some" } } },
    // adventure games: scummvm.ini
    { "scummvm", "scummvm", "subtitles", "Words on the screen", "", "false", { { "false", "Where there is no voice" }, { "true", "With the voices too" } } },
    { "scummvm", "scummvm", "talkspeed", "How long words stay", "", "60", { { "30", "Long" }, { "60", "Middle" }, { "120", "Short" } } },
    { "scummvm", "scummvm", "filtering", "Look", "", "false", { { "false", "Sharp points" }, { "true", "Smooth" } } },
    { "scummvm", "scummvm", "aspect_ratio", "Shape of the picture", "", "true", { { "true", "As the screens of then showed it" }, { "false", "As it was drawn" } } },
    { "scummvm", "scummvm", "music_volume", "Volume of the music", "", "192", kLoud },
    { "scummvm", "scummvm", "speech_volume", "Volume of the voices", "", "192", kLoud },
    { "scummvm", "scummvm", "sfx_volume", "Volume of the sounds", "", "192", kLoud },
    // MSX: words of openMSX's own language, in the script the launcher gives it
    { "msx", "set", "scale_algorithm", "Look", "", "simple", { { "simple", "Sharp points" }, { "hq", "Smoothed" }, { "TV", "Television" }, { "RGBtriplet", "Coloured dots" } } },
    { "msx", "set", "scanline", "Lines of the television", "", "20", { { "0", "Off" }, { "20", "Thin" }, { "50", "Strong" } } },
    { "msx", "set", "blur", "Softness", "", "50", { { "0", "None" }, { "50", "Middle" }, { "100", "Soft" } } },
    { "msx", "set", "master_volume", "Volume", "", "75", kVolume },
};
