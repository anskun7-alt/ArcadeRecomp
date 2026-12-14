/* ROM DAT files (datfile.h) */
#include "datfile.h"

#include <cctype>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <dirent.h>
#include <sys/stat.h>

namespace ngl {
namespace {

std::string lower(std::string s)
{
    for (auto &c : s) c = (char)tolower((unsigned char)c);
    return s;
}

std::string trim(const std::string &s)
{
    size_t a = 0, b = s.size();
    while (a < b && isspace((unsigned char)s[a])) a++;
    while (b > a && isspace((unsigned char)s[b - 1])) b--;
    return s.substr(a, b - a);
}

void put_utf8(std::string &o, unsigned long c)
{
    if (c < 0x80) o += (char)c;
    else if (c < 0x800) { o += (char)(0xC0 | c >> 6); o += (char)(0x80 | (c & 0x3F)); }
    else if (c < 0x10000) { o += (char)(0xE0 | c >> 12); o += (char)(0x80 | (c >> 6 & 0x3F)); o += (char)(0x80 | (c & 0x3F)); }
    else if (c < 0x110000) {
        o += (char)(0xF0 | c >> 18); o += (char)(0x80 | (c >> 12 & 0x3F));
        o += (char)(0x80 | (c >> 6 & 0x3F)); o += (char)(0x80 | (c & 0x3F));
    }
}

std::string xml_text(const std::string &s)
{
    std::string o;
    for (size_t i = 0; i < s.size(); i++) {
        if (s[i] != '&') { o += s[i]; continue; }
        size_t semi = s.find(';', i);
        if (semi == std::string::npos || semi - i > 10) { o += s[i]; continue; }
        std::string ent = s.substr(i + 1, semi - i - 1);
        if (ent == "amp") o += '&';
        else if (ent == "lt") o += '<';
        else if (ent == "gt") o += '>';
        else if (ent == "quot") o += '"';
        else if (ent == "apos") o += '\'';
        else if (ent.size() > 1 && ent[0] == '#')
            put_utf8(o, ent[1] == 'x' || ent[1] == 'X' ? strtoul(ent.c_str() + 2, nullptr, 16) : strtoul(ent.c_str() + 1, nullptr, 10));
        else { o += s[i]; continue; }
        i = semi;
    }
    return trim(o);
}

/* value of attribute name="..." inside one tag */
std::string xml_attr(const std::string &tag, const char *name)
{
    std::string key = std::string(name) + "=";
    for (size_t at = tag.find(key); at != std::string::npos; at = tag.find(key, at + 1)) {
        if (at > 0 && !isspace((unsigned char)tag[at - 1])) continue;
        size_t q = at + key.size();
        if (q >= tag.size() || (tag[q] != '"' && tag[q] != '\'')) continue;
        size_t end = tag.find(tag[q], q + 1);
        if (end == std::string::npos) return "";
        return xml_text(tag.substr(q + 1, end - q - 1));
    }
    return "";
}

std::string xml_child(const std::string &body, const char *name)
{
    std::string open = std::string("<") + name, close = std::string("</") + name + ">";
    size_t a = body.find(open);
    while (a != std::string::npos && body[a + open.size()] != '>' && !isspace((unsigned char)body[a + open.size()]))
        a = body.find(open, a + 1);
    if (a == std::string::npos) return "";
    size_t start = body.find('>', a);
    if (start == std::string::npos || body[start - 1] == '/') return "";
    size_t end = body.find(close, start);
    return end == std::string::npos ? "" : xml_text(body.substr(start + 1, end - start - 1));
}

int parse_xml(const std::string &t, std::map<std::string, DatEntry> &out)
{
    int n = 0;
    for (size_t at = 0; (at = t.find('<', at)) != std::string::npos; at++) {
        const char *kind = !t.compare(at + 1, 5, "game ") || !t.compare(at + 1, 5, "game\t") ? "game" :
                           !t.compare(at + 1, 8, "machine ") || !t.compare(at + 1, 8, "machine\t") ? "machine" : nullptr;
        if (!kind) continue;
        size_t tag_end = t.find('>', at);
        if (tag_end == std::string::npos) break;
        std::string tag = t.substr(at, tag_end - at);
        std::string close = std::string("</") + kind + ">";
        size_t end = tag[tag.size() - 1] == '/' ? tag_end : t.find(close, tag_end);
        if (end == std::string::npos) break;
        std::string body = t.substr(tag_end + 1, end - tag_end - 1);
        std::string name = xml_attr(tag, "name");
        DatEntry e{ xml_child(body, "description"), xml_child(body, "year"), xml_child(body, "manufacturer") };
        if (!name.empty() && !e.title.empty()) { out[lower(name)] = e; n++; }
        at = end;
    }
    return n;
}

/* ClrMamePro: a token is a quoted string, a bracket or a run of other characters */
struct Lexer {
    const std::string &t; size_t i = 0;
    explicit Lexer(const std::string &text) : t(text) {}
    bool next(std::string &tok, bool &quoted)
    {
        while (i < t.size() && isspace((unsigned char)t[i])) i++;
        if (i >= t.size()) return false;
        quoted = t[i] == '"';
        if (quoted) {
            size_t end = t.find('"', i + 1);
            if (end == std::string::npos) end = t.size();
            tok = t.substr(i + 1, end - i - 1);
            i = end + 1;
        } else if (t[i] == '(' || t[i] == ')') {
            tok = t.substr(i++, 1);
        } else {
            size_t s = i;
            while (i < t.size() && !isspace((unsigned char)t[i]) && t[i] != '(' && t[i] != ')') i++;
            tok = t.substr(s, i - s);
        }
        return true;
    }
};

int parse_cmp(const std::string &t, std::map<std::string, DatEntry> &out)
{
    Lexer lx(t);
    std::string tok; bool quoted;
    int n = 0;
    while (lx.next(tok, quoted)) {
        if (quoted || (tok != "game" && tok != "machine" && tok != "resource")) continue;
        if (!lx.next(tok, quoted) || quoted || tok != "(") continue;
        std::string name; DatEntry e;
        int depth = 1;
        while (depth > 0 && lx.next(tok, quoted)) {
            if (!quoted && tok == "(") { depth++; continue; }
            if (!quoted && tok == ")") { depth--; continue; }
            if (depth != 1 || quoted) continue;
            std::string key = tok, value;
            if (key != "name" && key != "description" && key != "year" && key != "manufacturer") continue;
            if (!lx.next(value, quoted)) break;
            if (!quoted && (value == "(" || value == ")")) { depth += value == "(" ? 1 : -1; continue; }
            value = trim(value);
            if (key == "name") name = value;
            else if (key == "description") e.title = value;
            else if (key == "year") e.year = value;
            else e.maker = value;
        }
        if (!name.empty() && !e.title.empty()) { out[lower(name)] = e; n++; }
    }
    return n;
}

}   // namespace

int dat_parse(const std::string &text, std::map<std::string, DatEntry> &out)
{
    size_t first = text.find_first_not_of(" \t\r\n\xEF\xBB\xBF");
    if (first != std::string::npos && text[first] == '<') return parse_xml(text, out);
    return parse_cmp(text, out);
}

std::map<std::string, DatEntry> dat_load_dir(const std::string &dir)
{
    std::map<std::string, DatEntry> out;
    DIR *d = opendir(dir.c_str());
    if (!d) return out;
    while (dirent *e = readdir(d)) {
        std::string name = e->d_name;
        if (name.size() < 5 || name[0] == '.') continue;
        std::string x = lower(name.substr(name.size() - 4));
        if (x != ".dat" && x != ".xml") continue;
        std::string p = dir + "/" + name;
        struct stat st;
        if (stat(p.c_str(), &st) || !S_ISREG(st.st_mode) || st.st_size > 64 * 1024 * 1024) continue;
        FILE *f = fopen(p.c_str(), "rb");
        if (!f) continue;
        std::string text((size_t)st.st_size, '\0');
        size_t got = fread(&text[0], 1, text.size(), f);
        fclose(f);
        text.resize(got);
        dat_parse(text, out);
    }
    closedir(d);
    return out;
}

}
