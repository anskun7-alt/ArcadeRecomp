# Online play for the Neo Geo Launcher (ArcadeRecomp)

`port/netplay.cpp`, `port/netplay.h`, `port/first_to.h`, `port/portmap.h` and `port/turn.h` are **copies** from
github.com/tmcleroy/cps2recomp, commit 9b61346, GPL-3.0-only (see `LICENSE` here), Copyright (C) 2026 Tommy McLeroy.
The last three are unchanged: copy them again from a newer cps2recomp to update.

`port/netplay.cpp` and `port/netplay.h` have the changes below, each marked "ArcadeRecomp" (put them back after copying
a newer file). The same two files, to the letter, are in `cps2recomp/port/`: a change belongs in both.

1. A joining side's own UDP port can be fixed with the environment variable `ARCADERECOMP_NET_LOCAL_PORT`, for
   the launcher's direct codes (`patches/cps2recomp_arcaderecomp.patch`).
2. The host's say (2026-12-15): two functions the program must provide, `arcaderecomp::Admit(name, from)` (asked
   in the host's hello handling before a new player gets a link: 0 not answered yet, 1 let in, -1 turned away with
   "The host did not let you in.", their place at the service freed) and `arcaderecomp::KickAsked()` (asked at the
   top of `Netplay::Ready`: the host ends the match with "The host removed you from the match."). `../ngl_net.cpp`
   has both. The CPS clone has the same change (`scripts/netplay_host_say_patch.py` makes it in either copy), answered
   there by `port/host_say.cpp`.

3. `Netplay::Arrived` (2026-12-26, also in `port/netplay.h`): the real controls of a frame as soon as every side's
   are here, for games another program plays (`../ag_online.cpp`).

4. `Netplay::SendOwn` and `Netplay::own` (2026-12-26, also in `port/netplay.h`): packets of kind 65 go to the other
   machine and come from it as they are. Two PSPs talk over them (`../ag_online.cpp`, `../ag_adhoc.cpp`): what is lost is
   sent again there. A copy without it ignores them.

5. The lobby (2026-12-26 and 27): `Settings::lobby`, `newer` and `most`, `Guests`, `Places`, `Complete`, `StartMatch`,
   `TurnOut`, `Asked`; packets of kind 66 (the host is being asked, or it is full) and 67 (the match is for another number
   of players now: come in again); and a third function the program must provide, `arcaderecomp::AskerLeft(from)`.
   Everybody waits in the lobby until the host starts the match, which goes once every place is taken. A copy without the
   lobby still plays a match of two, and is told to get the newest version for a bigger one. Who may come in is decided in
   `../ag_lobby.h`; the lobby is drawn by `../lobby_ui.cpp`, and in a Capcom game by `cps2recomp/port/lobby_card.cpp`.

6. `port.soonShown` (2026-12-28): said of the last frames a rollback runs again, whose object lists the picture shown is made
   from. A Capcom game's wide picture looks beside the board's picture in those (`Port::LookBeside`,
   `cps2recomp/runtime/beside.h`); here nobody asks.

`recomp-common/launcher/src/winhttp_curl.h` is also an unchanged copy (the match service asked with WinHTTP).

A program built with these files is under GPL-3.0 as a whole.

Everything else in this folder is ours: small stand-ins for the cps2recomp headers that `netplay.cpp` includes,
so that it builds against the Neo Geo machine instead of the CPS one.

| File | Stands in for |
|---|---|
| `port/port.h` | cps2recomp's `Port`: the frame, the state kept and put back, the hash (`../ngl_net.cpp` has the code) |
| `port/game_info.h` | the game's name as the two sides compare it |
| `runtime/game.h` | `Machine`, `Game`, the features (the Neo Geo side has none that a match shares) |
| `fight/battle.h`, `fight/session.h` | the fighting games' round counting and training (none here yet) |
| `recomp-common/i18n.h` | translations (English only) |
| `recomp-common/launcher/src/online.h`, `run_program.h` | the match code service's helpers (turned off: direct address only) |
| `shim/SDL3/SDL.h`, `shim/zlib.h` | SDL3's process functions (not used on Windows) and zlib (miniz has the same functions) |

The service for match codes is off (`settings.service = "off"`) unless the launcher names one (`--net-service`, from
`online_service.txt`): a match is then joined by the host's address, and the code contacts nothing but the other player.
