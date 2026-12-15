// ArcadeRecomp: stand-in for cps2recomp's fight/battle.h. The Neo Geo side does not count rounds yet: no sets.
#pragma once

namespace cps2recomp::battle {
inline int RoundResultNow() { return 0; }
inline int RoundsToWin() { return 0; }
inline int RoundsWonNow(int) { return 0; }
inline bool OnlineSets() { return false; }
inline bool TwoPeopleNow() { return false; }
} // namespace cps2recomp::battle
