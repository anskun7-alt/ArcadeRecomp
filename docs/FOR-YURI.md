# Arcade Games: for Yuri

Version 0.9, 30 December 2026. What was added, changed and fixed since the last report (26 December, test version 26e2003), what we tested, and what comes next.

**Download:** [ArcadeLauncher-0.9-windows.zip](https://github.com/anskun7-alt/ArcadeRecomp/releases/tag/v0.9), 264 MB. Unpack all of it into a new folder, open `arcade-launcher.exe`, press **+ Add games**, then **Play**. The source is on the branch [ans/joined](https://github.com/anskun7-alt/ArcadeRecomp/tree/ans/joined).

## In short

- **Add a copy and play.** Nothing to build, and nothing to download besides the games. A game gets ready by itself as soon as it is added.
- **43 machines in one library.** 22 of the 32 engines already run in our own player, with one menu, the same keys and the same saved games. The goal is one engine for all of them.
- **The wide picture is played in, not only seen.** Fighters, shots and enemies go to the new edges.
- **Online with a lobby.** The host sees who asks to join, and lets in or turns away each one. Not yet tested between two homes.
- **A controller is enough** for the whole launcher, and the screen shows the buttons of the controller in use.
- **Less than half the download:** 264 MB instead of 595 in version 0.7.
- **What remains is a list of 17 steps for Yuri's AI, Astra.** Astra chooses first, and we do what Astra leaves out: [the list](STEPS-FOR-ASTRA.md). It begins with [the visuals](#the-visuals-a-request-to-yuris-astra).

![A tab in the library for every console you have games of](pictures/library.png) ![A guide for every console: what you need, how to add it, what happens then](pictures/guides.png)
![AG Settings has a page for every console, here the Nintendo DS](pictures/settings.png) ![Private match: choose the game, how many play, and who may come in](pictures/private-match.png)

## New since 26 December

### More machines

| Games | What plays them | What the player adds |
|---|---|---|
| NES, Super Nintendo, Game Boy, Mega Drive, PC Engine and 11 more older consoles | ten small engines in our own player | the game, also in a ZIP |
| Saturn, Sega CD, 32X, PC Engine CD, Lynx, Jaguar, ColecoVision, Vectrex, Virtual Boy, Pokémon mini, Game & Watch, DOS | the same way | the game. Some need a system file of the player's own, and the launcher names it |
| Nintendo 64 | **now in our own window,** with our menu, online too | the game, as before |
| PSP, PlayStation 2, Dreamcast | PPSSPP, PCSX2 and Flycast, separate programs | the disc. PlayStation 2 needs the player's own BIOS |
| Adventure games, MSX | ScummVM and openMSX, separate programs | the game's folder or ZIP |
| Arcade boards NAOMI and Atomiswave | Flycast. Prepared: nobody here has such a game, so none was played | the set and its BIOS |

### The picture

- **More of the stage on a wide screen:** Metal Slug 5, The King of Fighters '97 and '97 Plus, Street Fighter Alpha, Alpha 3 and II, Final Fight, Cadillacs and Dinosaurs, The Punisher, and Metal Slug X for the PlayStation (the American disc). "Play on a wide screen" in the AG Menu goes back to the arcade's own limits.
- **Nintendo 64 games are drawn wider,** and keep their pace: where the graphics chip cannot keep up, fewer points are drawn until it can.
- **Full screen without a border and without the taskbar** for every game. F11 or Alt+Enter goes to a window and back.
- **Being worked on: a look with smoother lines,** "Clean lines". Faces, hair and thin lines are drawn anew from the game's own picture, and nothing in the game is changed. It is fast enough now, but not offered in any menu yet: see [the request to Yuri's Astra](#the-visuals-a-request-to-yuris-astra).

### Playing together

- **A lobby for every match.** Two people at one PC can take two places. The host can remove somebody and wait for another, and starts when all places are taken.
- **Online now:** Neo Geo for 2; Capcom for 2, Cadillacs and Dinosaurs for up to 4; Nintendo 64 for up to 4; other arcade games (MAME), PlayStation, the older consoles, and PSP games with a wireless mode.
- **Not online yet:** Nintendo DS, Dreamcast, PlayStation 2, adventure games and MSX. Wii and GameCube only in Dolphin's own window.

### One launcher, one look

- **AG Menu and AG Settings everywhere** in our players, in one font and one style, with the red AG. AG Settings has every console's picture, sound and keys in one place.
- **PlayStation, Xbox and Nintendo buttons** in their own shapes, names and colours. They show only while a controller is used.
- **Own keys and buttons** for every kind of game, for all games or for one.
- **A line above the games** shows how far a new game is, and can cancel it. Another game can be played meanwhile.

### Fixed

| What was wrong | Now |
|---|---|
| At the edges of the wide picture figures came in loose pieces or stood in the wrong place (Metal Slug 5, Cadillacs and Dinosaurs) | They are whole, and in front of or behind each other as they should be |
| Metal Slug 5 froze when left and right were held together | It goes on |
| Super Smash Bros. was slow in a large window, and its sound broke off | 60 pictures a second on a laptop's built-in graphics, without a break in the sound |
| Buttons were mixed up in DS games on a PS4 controller, and on Nintendo controllers | Right for PS4, Xbox and Nintendo |
| Hosting from inside a Capcom game let everybody in | The host is asked |
| In MAME games our menu keys also pressed switches of the game | They no longer reach the game |
| Leaving a game with a controller took seven presses | Start and Select together, then Quit |

All changes by version: [What changed](WHAT-CHANGED.md).

## What we tested

All on one Windows 11 PC, with keys and controllers pressed by a test program.

| Test | Result |
|---|---|
| 5 Capcom and 9 Neo Geo games, added and played | pass |
| Four versions of Street Fighter II | played, with the data of a collection instead of an original ZIP |
| The King of Fighters '97 and '97 Plus in the wide picture | the computer played them to the end |
| Metal Slug X in the wide picture | all six missions, in stretches, each to its boss. A strip or a corner at the edge can be wrong for a moment |
| Super Smash Bros. and Mario Kart 64 | a fight and a race played by the computer; online for 2, 3 and 4 the same game on every side |
| 38 free games and test programs on the 16 older consoles | start, save, load and go on where they were closed |
| PSP and PlayStation 2 | Metal Slug XX was played into its first level, Jet Li: Rise to Honor into its first fight |
| The launcher with a controller alone | every page can be reached and left again, at three window sizes |
| Online for 2, 3 and 4, also through the real match service | pass, but all launchers were on this one PC |
| The 0.9 package | every engine opens and starts, and all 63 Capcom parts load |

### Not tested

- **Online between two homes.** This is the test we miss most.
- Real controllers (a PS4 controller is next), sound from the speakers, and a second PC with this version.
- 54 of the 63 Capcom games. They load, but we have no copy to play. Marvel vs. Capcom is one of them.
- Any game of NAOMI or Atomiswave, any Wii game, a real arcade monitor.

Everything that works, with its limits: [STATUS.md](STATUS.md).

## The visuals: a request to Yuri's Astra

Ans would like Yuri's Astra to recreate the visuals of the games. Ours, the look "Clean lines", is fine as a starting point. **Astra's should look even better.** Here is everything we know, also what still goes wrong in ours.

### What it should become

- **The same game, drawn for a screen of today.** The same figures, poses, colours and moves. How the game plays, computes and saves is not touched.
- **Lines** are straight or evenly curved, never random. No strokes across walls, floors or crowds.
- **Faces and hair** are at least as good as the original: the same expression, and hair in clean strands.
- **Hands and feet** have every finger and every toe, in the right number and length.
- **Shades** are like in a good illustration: soft where a body is round, sharp where cloth or metal has an edge. No flat patches, and no smear.
- **Walls, floors, trees and crowds** keep their material: stone stays stone.

### What still goes wrong in ours

| Where | What happens |
|---|---|
| **Toes:** Ryu and Ken in Street Fighter Alpha 3, the barefoot enemy in Final Fight | They become claws or small hooks of different lengths, or run together into one point |
| **Fingers and fists:** Ryu, Cody in Final Fight, Nick Fury in The Punisher | Fingers melt into each other. Cody's fist looks like a letter B, and Nick Fury's back hand is a smooth ball without fingers |
| **Shoes:** Mai's sandals in The King of Fighters '97 | The red toe caps become blobs |
| **Small faces:** Ryu beside his large portrait | Eyes and brows run into one dark patch. Large portraits are good |
| **Hair** | Better than at first. It can get better still: strands drawn as strands |
| **Stone and concrete:** the street in Final Fight | The grain turns soft, like watercolour |
| **Stripes and frames** | The striped building behind Hannah in Cadillacs and Dinosaurs loses some stripes. The white frame of the energy bar in Street Fighter Alpha 3 waves a little |
| **Small black points:** elbows and window sills in Final Fight | They are in the original artwork, but large they look like holes. They should become what they are meant to be: a shadow, a button, a gap |
| **Pace:** Metal Slug X for the PlayStation | 179 of 4,500 pictures came slightly late |

**What must not come back** from our first tries: flat patches and hard strokes ("like a kid painted over a masterpiece", in Ans's words), crowds that look like a child's drawing, an extra limb or a trail behind a body, and loose pieces at the edges of the picture.

### Why ours stops there

A finger is two or three points wide in the original, and the gap between two fingers is one. Our look only compares neighbouring points. It does not know that it is drawing a hand, so it cannot count the fingers. Whoever does better has to know what is in the picture.

### Two ways to do it

**1. A better way of drawing, for all games at once.** It gets the game's picture and gives back one that is four times as wide and high. The place for it is ready: `ag::lines::Picture::draw` in `ag_lines.h`. Neo Geo, Capcom, PlayStation and the older consoles all go through it. What is missing is something that has learned what hands, faces and hair look like, for example a small trained network on the graphics chip. It has about 8 thousandths of a second for a picture; ours takes 4 to 6.

**2. New artwork for one game.** Every figure and every background is drawn anew, four times as large, and shown in place of the old one. That can look best of all. But the launcher cannot load such artwork yet, so we would build that part first; a game has thousands of pieces in several colours; and it is new work for each game.

We suggest the first way for all games, and the second as a trial with one.

### The rules

- **The original picture stays the default,** and Yuri's look of the launcher too. The new visuals are a choice until Yuri and Ans decide otherwise.
- **Nothing made from a commercial game goes into Git or into the download,** neither pictures of it nor artwork redrawn from it: that belongs to the game's owner. A way of drawing that works on the player's PC, from the player's own copy, is fine. For public examples there are [free games](TESTING-GUIDE.md#free-games-to-test-with).
- **What is added must fit the licence GPL-3.0,** also the data of a trained network.

### How we judge it

1. The original and the new picture of the same moment, large and side by side. One shape that looks worse than the original means: not ready.
2. Count the fingers and the toes.
3. Ten seconds of play: nothing flickers, doubles or leaves a trail.
4. 60 pictures a second on an ordinary laptop.
5. The games to look at: Street Fighter Alpha 3, Final Fight, The Punisher, Cadillacs and Dinosaurs, The King of Fighters '97, Metal Slug 5, and Metal Slug X for the PlayStation.

**A good first step:** only a hand, a foot and a face, for Ans and Yuri to look at, before anything else is drawn. Ans has our tries beside the original and sends them.

## What comes next

Everything that remains is in [17 steps for Yuri's AI, Astra](STEPS-FOR-ASTRA.md), also as a PDF: `Arcade-Games-Steps-For-Astra.pdf`. Each step says what to do, where in the code, what to watch, and when it is done.

| Steps | What |
|---|---|
| 1 and 2 | The visuals: first a hand, a foot and a face, then every game |
| 3 to 10 | One engine for every game: PSP, Dreamcast, DS, PlayStation 2, GameCube, Wii, other arcade games, adventure games and MSX come into our own window, and Neo Geo and Capcom behind the same plug |
| 11 | Online for the machines that cannot do it yet |
| 12 to 16 | A launcher that sleeps, a page "Storage" and a backup, the picture filters, the known faults, new machines |
| 17 | The questions about licences |

**Please let Astra answer first:** "taken" or "left out" beside every step. What is left out, Ans's side does. Until then we start none of them, so that nothing is done twice.

## Please decide

1. **Online:** your rule was "No multiplayer claim for this pilot". May it stay in now?
2. **Other machines:** do they belong in Alpha 4, or in a version after it? PSP was "on hold" in your plan. Ans wanted it, and it is built.
3. **One engine for every game:** is it the right main goal, and are its steps in the right order?
4. **The soft click in the menus:** keep it, keep it but off at first, or take it out?
5. **The weakest PC** the games should run on: which one?
6. **Selling it:** if that is ever the plan, some questions about licences come first: [what has to be settled](LICENCE-CHECK.md).

And please play one online match with Ans, from two homes. Note the game, how long it ran, and whether both of you saw the same.
