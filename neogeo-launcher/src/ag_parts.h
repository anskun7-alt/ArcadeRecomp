// SPDX-License-Identifier: GPL-3.0-only
#pragma once
// Parts of the package that lie in it packed, so that it is small to download (scripts/pack_parts.py makes them):
//   engines/<id>.part            what a separate engine has in its folder engines/<id>
//   runtime/capcom.whole         one of the Capcom parts (ag-<game>-v1.dll), and
//   runtime/ag-<game>-v1.part    each of them, as what is different from that one
// A part is opened when a game first needs it, into <cache>/parts. That folder can always be deleted: it is made again. What
// is not packed is used where it lies, as in every build from the source. Each part has a mark, made from its contents: an
// engine that is the same in a new version of the launcher is not opened again, and one that is not never passes for it.
// The lists that the library reads for every file (engines/mame/arcade-games.tsv) and the licences are never packed.
#ifdef __cplusplus
#include <string>
#include <vector>
extern "C"
#endif
int ag_parts_main(int argc, char **argv);           /* --ag-parts */

#ifdef __cplusplus
namespace ag::parts {
std::string engine(const std::string &id);          // where its files are once it is opened; "": it is not packed
std::string mark(const std::string &id);            // of a packed engine; "": it is not packed
std::string core(const std::string &file);          // the library of a machine (ag_machines.h), "../engines/..." too
std::string capcom(const std::string &name);        // "ag-sfa-v1": the file in the package, a .dll or a .part; "": neither
bool waits(const std::string &path);                // the part this path belongs to is still to be opened: this start takes longer
// path: any file or folder that one of these named. Opens its part if that is still to be done; a Capcom .part becomes the
// path of its DLL. false: why says it in words for the player
bool open(std::string &path, std::string &why);
bool whole(const std::string &path);                // a Capcom part: is everything there and undamaged? Writes nothing
std::vector<std::string> engines();                 // the packed ones
}
#endif
