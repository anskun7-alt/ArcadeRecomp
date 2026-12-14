/* ROM DAT files (issue #44): titles for the library from a .dat or .xml file in a ROM folder.
   Reads Logiqx XML (<game>/<machine> with <description>, <year>, <manufacturer>) and ClrMamePro text
   (game ( name ... description "..." year ... manufacturer "..." )). */
#pragma once
#include <map>
#include <string>

namespace ngl {

struct DatEntry {
    std::string title, year, maker;
};

/* Adds the entries of one DAT text; keys are lower-case game names (the file name without extension).
   Returns the number of entries read. */
int dat_parse(const std::string &text, std::map<std::string, DatEntry> &out);

/* Every .dat and .xml file directly in dir (at most 64 MiB each). */
std::map<std::string, DatEntry> dat_load_dir(const std::string &dir);

}
