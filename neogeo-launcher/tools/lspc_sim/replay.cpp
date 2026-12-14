// LSPC2 replay: VRAM at the start of a frame + the launcher's LSPC writes (line, pixel) -> per display line
// the C-ROM addresses (PCK1) and line buffer X loads (LD1/LD2) the chip produces.
#include "Vtb.h"
#include "Vtb__Dpi.h"
#include "Vtb_tb.h"
#include "Vtb_lspc2_a2_sync.h"
#include "verilated.h"
#include "svdpi.h"
#include <cstdio>
#include <cstdlib>
#include <vector>
struct W { long t; int reg, val; };
// graphics from the launcher (prefix.gfx: plane order, size, sprite tiles; prefix.fix: 128 KiB FIX tiles)
static std::vector<uint8_t> gfx, fixr; static int planes[4];
static int cr_half = getenv("CR_HALF") ? atoi(getenv("CR_HALF")) : 0, cr_rev = getenv("CR_REV") ? atoi(getenv("CR_REV")) : 0;
static int sr_mode = getenv("SR_MODE") ? atoi(getenv("SR_MODE")) : 1;
// diagnostics: FIXLATCH (FIX map latch / S fetch), FBLOG (FIX bank per fetch), SRLOG (slow VRAM reads, SCB1 latches)
static const bool d_fixlatch = getenv("FIXLATCH"), d_fblog = getenv("FBLOG"), d_srlog = getenv("SRLOG");
static uint8_t rev8(uint8_t b) { b = (b & 0xF0) >> 4 | (b & 0x0F) << 4; b = (b & 0xCC) >> 2 | (b & 0x33) << 2; return (b & 0xAA) >> 1 | (b & 0x55) << 1; }
// one 8-pixel half row as the ZMC2 takes it: byte k = bit plane k
static uint32_t half_row(uint32_t tile, int row, int right) {
  if (gfx.empty()) return 0;
  uint32_t ntiles = gfx.size() / 128; if (!ntiles) return 0;
  uint32_t mask = 1; while (mask < ntiles) mask <<= 1;   // address lines as the core's CROM_MASK
  tile &= mask - 1; if (tile >= ntiles) return 0;          // beyond the ROMs: nothing loaded there
  int blk = (right ? 0 : 2) + (row >= 8 ? 1 : 0);
  const uint8_t *p = &gfx[tile * 128 + blk * 32 + (row & 7) * 4];
  uint8_t pl[4] = {0, 0, 0, 0};
  for (int k = 0; k < 4; k++) pl[planes[k]] = cr_rev ? rev8(p[k]) : p[k];
  return pl[0] | pl[1] << 8 | pl[2] << 16 | (uint32_t)pl[3] << 24;
}
long long crom_get(int a) {   // a = {ext, C_LATCH}: tile (20 bits) and 4 row bits
  uint32_t tile = ((uint32_t)a >> 4), row = a & 15;
  uint64_t l = half_row(tile, row, 0), r = half_row(tile, row, 1);
  return (long long)(cr_half ? (r << 32 | l) : (l << 32 | r));
}
int srom_get(int a) {         // {FIX bank, S_LATCH}: bank (2 bits), tile (12 bits), half, row (3 bits)
  if (fixr.empty()) return 0;
  uint32_t tile = ((uint32_t)a >> 4 & 0xFFF) | ((uint32_t)a >> 16 & 3) << 12; int h = a >> 3 & 1, row = a & 7;
  static const uint8_t col_off[4] = { 0x10, 0x18, 0x00, 0x08 };
  uint32_t fm = 1; while (fm < fixr.size()) fm <<= 1;
  uint32_t off = (tile * 32) & (fm - 1); if (off >= fixr.size()) return 0;
  const uint8_t *td = &fixr[off];
  int c0 = (h ^ (sr_mode & 1)) ? 2 : 0;    // pixel pair index of the first byte
  uint8_t b0 = td[col_off[c0] + row], b1 = td[col_off[c0 + 1] + row];
  if (sr_mode & 2) { b0 = (uint8_t)(b0 << 4 | b0 >> 4); b1 = (uint8_t)(b1 << 4 | b1 >> 4); }
  return (sr_mode & 4) ? (b0 << 8 | b1) : (b1 << 8 | b0);
}
int main(int argc, char **argv) {
  if (argc < 2) { fprintf(stderr, "usage: replay prefix\n"); return 1; }
  std::string pre = argv[1];
  Vtb *t = new Vtb; svSetScope(svGetScopeFromName("TOP.tb"));
  static uint16_t v[0x8800]; static uint8_t lo[0x10000];
  FILE *f = fopen((pre + ".vram").c_str(), "rb"); fread(v, 2, 0x8800, f); fclose(f);
  f = fopen((pre + ".lo").c_str(), "rb"); fread(lo, 1, 0x10000, f); fclose(f);
  for (int i = 0; i < 0x10000; i++) lo_set(i, lo[i]);
  if ((f = fopen((pre + ".gfx").c_str(), "rb"))) { uint32_t n = 0; fread(planes, 4, 4, f); fread(&n, 4, 1, f); gfx.resize(n); fread(gfx.data(), 1, n, f); fclose(f); }
  if ((f = fopen((pre + ".fix").c_str(), "rb"))) { fseek(f, 0, SEEK_END); long n = ftell(f); fseek(f, 0, SEEK_SET);
    fixr.resize(n); fread(fixr.data(), 1, n, f); fclose(f);
    // FIXLAST: a decrypted set for a core without bank switching for this game holds the last 128 KiB first
    if (getenv("FIXLAST") && n > 0x20000) fixr.erase(fixr.begin(), fixr.end() - 0x20000); }
  t->cmc_type = getenv("CMC") ? atoi(getenv("CMC")) & 3 : 0;
  std::vector<W> ws; unsigned ra = 0, rm = 0, rmode = 0, ran = 0, rtim = 0, ratim = 0;
  f = fopen((pre + ".wr").c_str(), "r"); char ln[256];
  fgets(ln, sizeof ln, f); sscanf(ln, "regs %x %x %x %x %x %x", &ra, &rm, &rmode, &ran, &rtim, &ratim);
  while (fgets(ln, sizeof ln, f)) { int vp, px, rg; unsigned val; if (sscanf(ln, "%d %d %x %x", &vp, &px, &rg, &val) == 4)
      ws.push_back({ (long)vp * 384 + px, rg, (int)val }); }
  fclose(f);
  // a long write (move.l) is logged as two words with the end of the instruction; the 68000 puts the first word
  // on the bus 4 cycles (2 pixels) earlier
  for (size_t i = 0; i + 1 < ws.size(); i++)
    if (ws[i + 1].t == ws[i].t && ws[i + 1].reg == ws[i].reg + 2) ws[i].t -= 2;
  // HLE BIOS calls write many words at one instant; a 68000 needs at least 12 cycles (6 px) per move.w, so
  // spread bursts at that pace (only the final VRAM content of such a burst can be compared)
  for (size_t i = 1; i < ws.size(); i++) if (ws[i].t < ws[i - 1].t + 2 && ws[i].t <= ws[i - 1].t) ws[i].t = ws[i - 1].t + 6;
  t->cpu_we_n = 1; t->cpu_oe_n = 1; t->reset_n = 0;
  FILE *o = nullptr; int prev_pck = 0, pld1 = 0, pld2 = 0; unsigned pfa = 0xFFFF;
  long now = 0; int pp = 0; long fbase = 0;
  // frames recorded (NGL_LSPCLOG=prefix:F:N): the last one is compared, the ones before give the chips their history
  int nframes = getenv("FRAMES") ? atoi(getenv("FRAMES")) : 1; long lastf = nframes - 1;
  auto tick = [&]() { t->clk = 0; t->eval(); t->clk = 1; t->eval();
    if (!o) return;
    bool lg = now >= lastf * 264L * 384 && now < (lastf + 1) * 264L * 384;   // the compared (last) frame
    int p = t->pixelc, r = t->rasterc;
    if (p != pp) { int vp = r >= 0x100 ? r - 0x100 : r - 0xF8 + 256; int od = p >= 0x100 ? p - 0x100 : p - 0x80 + 256;
      long nn = (long)vp * 384 + od + fbase; if (nn < now - 1000) { fbase += 264L * 384; nn += 264L * 384; } now = nn; pp = p; }
    if (lg && t->pck1n && !prev_pck) fprintf(o, "C %03x %03x %06x %d %x\n", r, p, (unsigned)t->pbus, t->tb->nPOE, t->tb->C_LATCH_EXT);
    if (lg && t->ld1 && !pld1) fprintf(o, "L1 %03x %03x %06x\n", r, p, (unsigned)t->pbus);
    if (lg && t->ld2 && !pld2) fprintf(o, "L2 %03x %03x %06x\n", r, p, (unsigned)t->pbus);
    unsigned fa = t->fva; if (lg && fa != pfa && fa < 0x180 && t->cwe) fprintf(o, "N %03x %03x %d\n", r, p, fa);
    if (lg && fa != pfa && fa >= 0x200 && fa < 0x380 && t->cwe) fprintf(o, "P %03x %03x %d %ld\n", r, p, fa - 0x200, now);
    pfa = fa;
    { static int pe = 0; int e = t->tb->LSPC->SCY_SYNC__DOT__CLK_SPR_PAL_EN; if (lg && pe && d_fixlatch) fprintf(o, "FL %03x %03x %03x\n", r, p, t->sva); pe = e;
      static int p2 = 0; int e2 = t->tb->PCK2_EN_N; if (lg && e2 && !p2 && d_fixlatch) fprintf(o, "P2 %03x %03x %04x\n", r, p, (unsigned)t->pbus & 0xFFFF); p2 = e2; }
    { static unsigned psa = 0xFFFF; unsigned sa = t->sva; if (lg && sa != psa && sa >= 0x7000 && sa < 0x7500 && t->bwe) fprintf(o, "FR %03x %03x %04x\n", r, p, sa); psa = sa; }
    { static int pcw = 1, pbw = 1; if (!t->cwe && pcw && (t->fva & 0x7FF) < 0x600) { fprintf(o, "WF %03x %03x %04x %ld\n", r, p, 0x8000 + t->fva, now); }
     
      if (!t->bwe && pbw) { fprintf(o, "WS %03x %03x %04x %ld %04x\n", r, p, t->sva, now, t->svd_out); }
      pcw = t->cwe; pbw = t->bwe; }
    { static int pt = 0; int ti = !t->ipl1 && t->ipl0; if (ti && !pt) fprintf(o, "IRQ %ld %d %d\n", now, (int)(now / 384), (int)(now % 384)); pt = ti; }
    { static int pe = 0; if (lg && t->en6 && !pe) fprintf(o, "X %03x %03x %03x\n", r, p, t->pa); pe = t->en6; }
    if (d_fblog) { static int p2 = 0; int e2 = t->tb->PCK2_EN_N; if (lg && p2 && !e2) fprintf(o, "FB %03x %03x %d %04x %03x %d %06x\n", r, p, t->tb->FIX_BANK, t->tb->S_LATCH, t->tb->FIXMAP_ADDR & 0x7FF, t->cmc_type, (unsigned)t->pbus); p2 = e2; }
    if (d_srlog) { static unsigned ps = 0xFFFF; unsigned sa = t->sva; if (lg && sa != ps && sa < 0x7000 && t->bwe) fprintf(o, "SR %03x %03x %04x %04x\n", r, p, sa, t->tb->svq); ps = sa; }
    if (d_srlog) { auto *L = t->tb->LSPC; static int pa = 0, pt = 0;
      if (lg && L->SCY_SYNC__DOT__CLK_SPR_TILE_EN && !pt) fprintf(o, "ST %03x %03x E=%04x sva=%04x\n", r, p, L->SCY_SYNC__DOT__E, t->sva);
      if (lg && L->SCY_SYNC__DOT__CLK_SPR_ATTR_EN && !pa) fprintf(o, "SA %03x %03x E=%04x sva=%04x\n", r, p, L->SCY_SYNC__DOT__E, t->sva);
      pa = L->SCY_SYNC__DOT__CLK_SPR_ATTR_EN; pt = L->SCY_SYNC__DOT__CLK_SPR_TILE_EN; }
    prev_pck = t->pck1n; pld1 = t->ld1; pld2 = t->ld2; };
  for (int i = 0; i < 100; i++) tick();
  t->reset_n = 1;
  // set up during the line before the second start of raster $100, so the frame starts in time
  int seen = 0, pr = t->rasterc;
  while (seen < 2) { tick(); if (t->rasterc == 0x0FF && pr != 0x0FF) seen++; pr = t->rasterc; }
  for (int i = 0; i < 0x8800; i++) vram_set(i, v[i]);
  auto cpu_write = [&](int reg, int val) {
    t->cpu_a = reg >> 1; t->cpu_dout = val; t->cpu_we_n = 0;
    for (int i = 0; i < 8; i++) tick();
    t->cpu_we_n = 1; tick(); tick();
  };
  // registers (address and modulo; the mode only for auto animation)
  cpu_write(0x8, rtim >> 16); cpu_write(0xA, rtim & 0xFFFF); cpu_write(0x6, rmode); cpu_write(0xC, 7);
  cpu_write(0x4, rm); cpu_write(0x0, ra);
  while (!(t->rasterc == 0x100 && t->pixelc == 0x100)) tick();
  for (int i = 0; i < 4; i++) tick();   // past the frame's animation step (raster bit 8 rises), as in the launcher's log
  // auto animation state as in the launcher (counter; frames until the next step: the chip counts up to $FF)
  t->tb->LSPC->AA_SYNC__DOT__AA_CNT_FULL = ran & 15;
  t->tb->LSPC->AA_SYNC__DOT__TIMER_CNT = 0xFF - (ratim & 0xFF);
  size_t wi = 0;
  o = fopen((pre + ".sim").c_str(), "w"); pp = t->pixelc; now = 0;
  long tend = nframes * 264L * 384;
  while (now < tend) {
    while (wi < ws.size() && ws[wi].t <= now) { fprintf(o, "CPU %ld %x %04x\n", now, ws[wi].reg, ws[wi].val); cpu_write(ws[wi].reg, ws[wi].val); wi++; }
    tick();
  }
  fclose(o); delete t; return 0;
}
