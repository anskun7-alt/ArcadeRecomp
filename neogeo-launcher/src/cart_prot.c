/* Protection and encryption of Neo Geo cartridges (milestone M5). Ported from MAME
 * src/devices/bus/neogeo/prot_*.cpp, glue from src/mame/snk/neogeo.cpp (license: BSD-3-Clause; copyright-
 * holders: S. Smith, David Haywood, Fabio Priuli, iq_132, Razoola, Mr.K). Algorithms only, no ROM contents;
 * decryption happens at load time from the user's sets. Runtime protection affecting addresses below $200000
 * (kof98: header overlay $100-$103) is written directly into the 68k view ng->ram, so that the interpreter
 * and the recompiled code (which reads RAM/ROM below $200000 without the bus) see the same thing. */
#include "ngcd.h"
#include "savestate.h"
#include <stdlib.h>
#include <string.h>
#include <strings.h>

enum { P_NONE, P_KOF98, P_MSLUGX, P_TABLE };
static int prot;

/* bitswap like MAME: arguments from the highest to the lowest result bit */
static uint32_t bitswap(uint32_t v, int n, const int *b)
{
    uint32_t r = 0;
    for (int i = 0; i < n; i++) r |= ((v >> b[i]) & 1u) << (n - 1 - i);
    return r;
}
#define BITSWAP(v, ...) bitswap((v), sizeof((int[]){__VA_ARGS__}) / sizeof(int), (int[]){__VA_ARGS__})

/* ---------- CMC42/CMC50 (prot_cmc.cpp) ---------------------------------------------------------- */
#include "cart_prot_tables.inc"
static const uint8_t *type0_t03, *type0_t12, *type1_t03, *type1_t12, *address_8_15_xor1, *address_8_15_xor2,
                     *address_16_23_xor1, *address_16_23_xor2, *address_0_7_xor;

static void cmc_decrypt(uint8_t *r0, uint8_t *r1, uint8_t c0, uint8_t c1, const uint8_t *table0hi,
                        const uint8_t *table0lo, const uint8_t *table1, int base, int invert)
{
    uint8_t tmp = table1[(base & 0xff) ^ address_0_7_xor[(base >> 8) & 0xff]];
    uint8_t xor0 = (table0hi[(base >> 8) & 0xff] & 0xfe) | (tmp & 0x01);
    uint8_t xor1 = (tmp & 0xfe) | (table0lo[(base >> 8) & 0xff] & 0x01);
    if (invert) { *r0 = c1 ^ xor0; *r1 = c0 ^ xor1; }
    else        { *r0 = c0 ^ xor0; *r1 = c1 ^ xor1; }
}

static void cmc_gfx_decrypt(uint8_t *rom, uint32_t rom_size, int extra_xor)
{
    uint8_t *buf = malloc(rom_size);
    for (int rpos = 0; rpos < (int)(rom_size / 4); rpos++) {
        cmc_decrypt(&buf[4*rpos+0], &buf[4*rpos+3], rom[4*rpos+0], rom[4*rpos+3], type0_t03, type0_t12, type1_t03, rpos, (rpos >> 8) & 1);
        cmc_decrypt(&buf[4*rpos+1], &buf[4*rpos+2], rom[4*rpos+1], rom[4*rpos+2], type0_t12, type0_t03, type1_t12, rpos,
                    ((rpos >> 16) ^ address_16_23_xor2[(rpos >> 8) & 0xff]) & 1);
    }
    for (int rpos = 0; rpos < (int)(rom_size / 4); rpos++) {
        int baser = rpos ^ extra_xor;
        baser ^= address_8_15_xor1[(baser >> 16) & 0xff] << 8;
        baser ^= address_8_15_xor2[baser & 0xff] << 8;
        baser ^= address_16_23_xor1[baser & 0xff] << 16;
        baser ^= address_16_23_xor2[(baser >> 8) & 0xff] << 16;
        baser ^= address_0_7_xor[(baser >> 8) & 0xff];
        if (rom_size == 0x3000000) baser = rpos < 0x2000000/4 ? (baser & (0x2000000/4 - 1)) : 0x2000000/4 + (baser & (0x1000000/4 - 1));
        else if (rom_size == 0x6000000) baser = rpos < 0x4000000/4 ? (baser & (0x4000000/4 - 1)) : 0x4000000/4 + (baser & (0x1000000/4 - 1));
        else baser &= (rom_size / 4) - 1;
        memcpy(&rom[4*rpos], &buf[4*baser], 4);
    }
    free(buf);
}

static void cmc_set_tables(int cmc50)
{
    type0_t03 = cmc50 ? kof2000_type0_t03 : kof99_type0_t03;
    type0_t12 = cmc50 ? kof2000_type0_t12 : kof99_type0_t12;
    type1_t03 = cmc50 ? kof2000_type1_t03 : kof99_type1_t03;
    type1_t12 = cmc50 ? kof2000_type1_t12 : kof99_type1_t12;
    address_8_15_xor1 = cmc50 ? kof2000_address_8_15_xor1 : kof99_address_8_15_xor1;
    address_8_15_xor2 = cmc50 ? kof2000_address_8_15_xor2 : kof99_address_8_15_xor2;
    address_16_23_xor1 = cmc50 ? kof2000_address_16_23_xor1 : kof99_address_16_23_xor1;
    address_16_23_xor2 = cmc50 ? kof2000_address_16_23_xor2 : kof99_address_16_23_xor2;
    address_0_7_xor = cmc50 ? kof2000_address_0_7_xor : kof99_address_0_7_xor;
}

/* FIX data sits at the end of the C-ROM */
static void cmc_sfix_decrypt(const uint8_t *rom, uint32_t rom_size, uint8_t *fixed, uint32_t fixed_size)
{
    const uint8_t *src = rom + rom_size - fixed_size;
    for (uint32_t i = 0; i < fixed_size; i++)
        fixed[i] = src[(i & ~0x1fu) + ((i & 7) << 2) + ((~i & 8) >> 2) + ((i & 0x10) >> 4)];
}

static int m1_address_scramble(int address, uint16_t key)
{
    static const int p1[8][16] = {
        {15,14,10,7,1,2,3,8,0,12,11,13,6,9,5,4}, {7,1,8,11,15,9,2,3,5,13,4,14,10,0,6,12},
        {8,6,14,3,10,7,15,1,4,0,2,5,13,11,12,9}, {2,8,15,9,3,4,11,7,13,6,0,10,1,12,14,5},
        {1,13,6,15,14,3,8,10,9,4,7,12,5,2,0,11}, {11,15,3,4,7,0,9,2,6,14,12,1,8,5,10,13},
        {10,5,13,8,6,15,1,14,11,9,3,0,12,7,4,2}, {9,3,7,0,2,12,4,11,14,10,5,8,15,13,1,6},
    };
    int block = (address >> 16) & 7, aux = address & 0xffff;
    aux ^= BITSWAP(key, 12,0,2,4,8,15,7,13,10,1,3,6,11,9,14,5);
    const int *q = p1[block];
    aux = BITSWAP(aux, q[15],q[14],q[13],q[12],q[11],q[10],q[9],q[8],q[7],q[6],q[5],q[4],q[3],q[2],q[1],q[0]);
    aux ^= m1_address_0_7_xor[(aux >> 8) & 0xff];
    aux ^= m1_address_8_15_xor[aux & 0xff] << 8;
    aux = BITSWAP(aux, 7,15,14,6,5,13,12,4,11,3,10,2,9,1,8,0);
    return (block << 16) | aux;
}

static void cmc50_m1_decrypt(void)
{
    if (ng->m1_size < 0x80000) {                   /* MAME region "audiocrypt" is 512 KiB, the rest 0 */
        ng->m1 = realloc(ng->m1, 0x80000);
        memset(ng->m1 + ng->m1_size, 0, 0x80000 - ng->m1_size);
    }
    uint16_t key = 0;                                  /* sum of the first 64 KiB (sum16) */
    for (int i = 0; i < 0x10000; i++) key += ng->m1[i];
    uint8_t *buf = malloc(0x80000);
    for (int i = 0; i < 0x80000; i++) buf[i] = ng->m1[m1_address_scramble(i, key)];
    memcpy(ng->m1, buf, 0x80000);
    ng->m1_size = 0x80000;
    free(buf);
}

/* ---------- SMA (prot_sma.cpp) ---------------------------------------------------------------- */
enum { SMA_NONE, SMA_KOF99, SMA_GAROU, SMA_MSLUG3, SMA_KOF2000 };
static int sma;
static uint16_t sma_rng;

/* words of the P-ROM (stored big-endian) */
static inline uint16_t pw(uint32_t i) { return rd16(ng->prom + 2 * i); }
static inline void spw(uint32_t i, uint16_t v) { wr16(ng->prom + 2 * i, v); }

static void sma_data_swap(const int *b)           /* data lines across the banks (from $100000, 8 MiB) */
{
    for (uint32_t i = 0x100000 / 2; i < (0x100000 + 0x800000) / 2; i++) spw(i, (uint16_t)bitswap(pw(i), 16, b));
}
static void sma_bank_addr_swap(uint32_t len, uint32_t blk, int nb, const int *b)
{
    uint16_t *buffer = malloc(blk);
    for (uint32_t i = 0; i < len / 2; i += blk / 2) {
        for (uint32_t j = 0; j < blk / 2; j++) buffer[j] = pw(0x100000 / 2 + i + j);
        for (uint32_t j = 0; j < blk / 2; j++) spw(0x100000 / 2 + i + j, buffer[bitswap(j, nb, b)]);
    }
    free(buffer);
}
static void sma_fixed(uint32_t src, const int *b)  /* convert the fixed part ($000000-$0BFFFF) */
{
    for (uint32_t i = 0; i < 0x0c0000 / 2; i++) spw(i, pw(src / 2 + bitswap(i, 19, b)));
}

static void sma_decrypt_68k(void)
{
    switch (sma) {
    case SMA_KOF99:
        sma_data_swap((int[]){13,7,3,0,9,4,5,6,1,12,8,14,10,11,2,15});
        sma_bank_addr_swap(0x600000, 0x800, 10, (int[]){6,2,4,9,8,3,1,7,0,5});
        sma_fixed(0x700000, (int[]){18,11,6,14,17,16,5,8,10,12,0,4,3,2,7,9,15,13,1});
        break;
    case SMA_GAROU:
        sma_data_swap((int[]){13,12,14,10,8,2,3,1,5,9,11,4,15,0,6,7});
        sma_fixed(0x710000, (int[]){18,4,5,16,14,7,9,6,13,17,15,3,1,2,12,11,8,10,0});
        sma_bank_addr_swap(0x800000, 0x8000, 14, (int[]){9,4,8,3,13,6,2,7,0,12,1,11,10,5});
        break;
    case SMA_MSLUG3:
        sma_data_swap((int[]){4,11,14,3,1,13,0,7,2,8,12,15,10,9,5,6});
        sma_fixed(0x5d0000, (int[]){18,15,2,1,13,3,0,9,6,16,4,11,5,7,12,17,14,10,8});
        sma_bank_addr_swap(0x800000, 0x10000, 15, (int[]){2,11,0,14,6,4,13,8,9,3,10,7,5,12,1});
        break;
    case SMA_KOF2000:
        sma_data_swap((int[]){12,8,11,3,15,14,7,0,10,13,6,5,9,2,1,4});
        sma_bank_addr_swap(0x63a000, 0x800, 10, (int[]){4,1,3,8,6,2,7,0,9,5});
        sma_fixed(0x73a000, (int[]){18,8,4,15,13,3,14,16,2,6,17,7,12,10,0,5,11,1,9});
        break;
    }
}

static uint32_t sma_bank_base(uint16_t sel)
{
    static const int kof99_off[64] = { 0x000000,0x100000,0x200000,0x300000, 0x3cc000,0x4cc000,0x3f2000,0x4f2000,
        0x407800,0x507800,0x40d000,0x50d000, 0x417800,0x517800,0x420800,0x520800, 0x424800,0x524800,0x429000,0x529000,
        0x42e800,0x52e800,0x431800,0x531800, 0x54d000,0x551000,0x567000,0x592800, 0x588800,0x581800,0x599800,0x594800, 0x598000 };
    static const int garou_off[64] = { 0x000000,0x100000,0x200000,0x300000, 0x280000,0x380000,0x2d0000,0x3d0000,
        0x2f0000,0x3f0000,0x400000,0x500000, 0x420000,0x520000,0x440000,0x540000, 0x498000,0x598000,0x4a0000,0x5a0000,
        0x4a8000,0x5a8000,0x4b0000,0x5b0000, 0x4b8000,0x5b8000,0x4c0000,0x5c0000, 0x4c8000,0x5c8000,0x4d0000,0x5d0000,
        0x458000,0x558000,0x460000,0x560000, 0x468000,0x568000,0x470000,0x570000, 0x478000,0x578000,0x480000,0x580000,
        0x488000,0x588000,0x490000,0x590000, 0x5d0000,0x5d8000,0x5e0000,0x5e8000, 0x5f0000,0x5f8000,0x600000 };
    static const int mslug3_off[64] = { 0x000000,0x020000,0x040000,0x060000, 0x070000,0x090000,0x0b0000,0x0d0000,
        0x0e0000,0x0f0000,0x120000,0x130000, 0x140000,0x150000,0x180000,0x190000, 0x1a0000,0x1b0000,0x1e0000,0x1f0000,
        0x200000,0x210000,0x240000,0x250000, 0x260000,0x270000,0x2a0000,0x2b0000, 0x2c0000,0x2d0000,0x300000,0x310000,
        0x320000,0x330000,0x360000,0x370000, 0x380000,0x390000,0x3c0000,0x3d0000, 0x400000,0x410000,0x440000,0x450000,
        0x460000,0x470000,0x4a0000,0x4b0000, 0x4c0000 };
    static const int kof2000_off[64] = { 0x000000,0x100000,0x200000,0x300000, 0x3f7800,0x4f7800,0x3ff800,0x4ff800,
        0x407800,0x507800,0x40f800,0x50f800, 0x416800,0x516800,0x41d800,0x51d800, 0x424000,0x524000,0x523800,0x623800,
        0x526000,0x626000,0x528000,0x628000, 0x52a000,0x62a000,0x52b800,0x62b800, 0x52d000,0x62d000,0x52e800,0x62e800,
        0x618000,0x619000,0x61a000,0x61a800 };
    switch (sma) {
    case SMA_KOF99:   return 0x100000 + kof99_off[BITSWAP(sel, 5,12,10,8,6,14)];
    case SMA_GAROU:   return 0x100000 + garou_off[BITSWAP(sel, 12,14,6,7,9,5)];
    case SMA_MSLUG3:  return 0x100000 + mslug3_off[BITSWAP(sel, 9,3,6,15,12,14)];
    case SMA_KOF2000: return 0x100000 + kof2000_off[BITSWAP(sel, 5,10,3,7,14,15)];
    }
    return 0x100000;
}

static uint16_t sma_random(void)
{
    uint16_t old = sma_rng;
    uint16_t nb = ((sma_rng >> 2) ^ (sma_rng >> 3) ^ (sma_rng >> 5) ^ (sma_rng >> 6) ^ (sma_rng >> 7) ^
                   (sma_rng >> 11) ^ (sma_rng >> 12) ^ (sma_rng >> 15)) & 1;
    sma_rng = (uint16_t)((sma_rng << 1) | nb);
    return old;
}

/* ---------- PCM2 (prot_pcm2.cpp) and kof2k2 (prot_kof2k2.cpp) -------------------------------- */
static void pcm2_decrypt(uint8_t *ym, uint32_t size, int value)   /* address lines in blocks of value bytes */
{
    uint8_t *buf = malloc(value);
    for (uint32_t i = 0; i + value <= size; i += value) {
        memcpy(buf, ym + i, value);
        for (int j = 0; j < value / 2; j++) memcpy(ym + i + 2 * j, buf + 2 * (j ^ (value / 4)), 2);
    }
    free(buf);
}

static void pcm2_swap(uint8_t *ym, uint32_t size, int value)
{
    static const uint32_t addrs[7][2] = { {0x000000,0xa5000}, {0xffce20,0x01000}, {0xfe2cf6,0x4e001}, {0xffac28,0xc2000},
                                          {0xfeb2c0,0x0a000}, {0xff14ea,0xa7001}, {0xffb440,0x02000} };
    static const uint8_t xordata[7][8] = {
        {0xf9,0xe0,0x5d,0xf3,0xea,0x92,0xbe,0xef}, {0xc4,0x83,0xa8,0x5f,0x21,0x27,0x64,0xaf},
        {0xc3,0xfd,0x81,0xac,0x6d,0xe7,0xbf,0x9e}, {0xc3,0xfd,0x81,0xac,0x6d,0xe7,0xbf,0x9e},
        {0xcb,0x29,0x7d,0x43,0xd2,0x3a,0xc2,0xb4}, {0x4b,0xa4,0x63,0x46,0xf0,0x91,0xea,0x62},
        {0x4b,0xa4,0x63,0x46,0xf0,0x91,0xea,0x62} };
    if (size < 0x1000000) { port_log("cart: V-ROM smaller than 16 MiB, PCM2 swap skipped\n"); return; }
    uint8_t *buf = malloc(0x1000000);
    memcpy(buf, ym, 0x1000000);
    for (uint32_t i = 0; i < 0x1000000; i++) {
        uint32_t j = BITSWAP(i, 23,22,21,20,19,18,17,0,15,14,13,12,11,10,9,8,7,6,5,4,3,2,1,16);
        j ^= addrs[value][1];
        uint32_t d = (i + addrs[value][0]) & 0xffffff;
        ym[j] = buf[d] ^ xordata[value][j & 7];
    }
    free(buf);
}

static void sector_swap(uint32_t base, int n, const int *sec)   /* reorder the P-ROM in 512 KiB sectors */
{
    uint8_t *dst = malloc((size_t)n * 0x80000);
    memcpy(dst, ng->prom + base, (size_t)n * 0x80000);
    for (int i = 0; i < n; i++) memcpy(ng->prom + base + i * 0x80000, dst + sec[i], 0x80000);
    free(dst);
}
enum { K2_NONE, K2_KOF2002, K2_SAMSHO5, K2_SAMSH5SP };
static void kof2k2_decrypt_68k(int v)
{
    static const int k2[8] = { 0x100000,0x280000,0x300000,0x180000,0x000000,0x380000,0x200000,0x080000 };
    static const int s5[16] = { 0x000000,0x080000,0x700000,0x680000,0x500000,0x180000,0x200000,0x480000,
                                0x300000,0x780000,0x600000,0x280000,0x100000,0x580000,0x400000,0x380000 };
    static const int s5sp[16] = { 0x000000,0x080000,0x500000,0x480000,0x600000,0x580000,0x700000,0x280000,
                                  0x100000,0x680000,0x400000,0x780000,0x200000,0x380000,0x300000,0x180000 };
    if (v == K2_KOF2002) sector_swap(0x100000, 8, k2);          /* kof2002 and matrim */
    else if (v == K2_SAMSHO5) sector_swap(0, 16, s5);
    else if (v == K2_SAMSH5SP) sector_swap(0, 16, s5sp);
}

/* ---------- PVC (prot_pvc.cpp): mslug5, svc, kof2003 ------------------------------------------- */
enum { PVC_NONE, PVC_MSLUG5, PVC_SVC, PVC_KOF2003 };
static int pvc;
static uint16_t pvc_ram[0x1000];                   /* cartridge RAM $2FE000-$2FFFFF */

/* MAME works on the host storage (little-endian host: byte-swapped 68k words, BYTE_XOR_LE = 0). For our big-
 * endian storage: host index h = address ^ 1 (checked with Python at rom[0x100002|i] on the mslug5 header:
 * only this reading yields "NEO-GEO"). */
static void pvc_decrypt_68k(int v)
{
    static const uint8_t ms5_x1[32] = { 0xc2,0x4b,0x74,0xfd,0x0b,0x34,0xeb,0xd7,0x10,0x6d,0xf9,0xce,0x5d,0xd5,0x61,0x29,0xf5,0xbe,0x0d,0x82,0x72,0x45,0x0f,0x24,0xb3,0x34,0x1b,0x99,0xea,0x09,0xf3,0x03 };
    static const uint8_t ms5_x2[32] = { 0x36,0x09,0xb0,0x64,0x95,0x0f,0x90,0x42,0x6e,0x0f,0x30,0xf6,0xe5,0x08,0x30,0x64,0x08,0x04,0x00,0x2f,0x72,0x09,0xa0,0x13,0xc9,0x0b,0xa0,0x3e,0xc2,0x00,0x40,0x2b };
    static const uint8_t svc_x1[32] = { 0x3b,0x6a,0xf7,0xb7,0xe8,0xa9,0x20,0x99,0x9f,0x39,0x34,0x0c,0xc3,0x9a,0xa5,0xc8,0xb8,0x18,0xce,0x56,0x94,0x44,0xe3,0x7a,0xf7,0xdd,0x42,0xf0,0x18,0x60,0x92,0x9f };
    static const uint8_t svc_x2[32] = { 0x69,0x0b,0x60,0xd6,0x4f,0x01,0x40,0x1a,0x9f,0x0b,0xf0,0x75,0x58,0x0e,0x60,0xb4,0x14,0x04,0x20,0xe4,0xb9,0x0d,0x10,0x89,0xeb,0x07,0x30,0x90,0x50,0x0e,0x20,0x26 };
    static const uint8_t k3_x2[32]  = { 0x2f,0x02,0x60,0xbb,0x77,0x01,0x30,0x08,0xd8,0x01,0xa0,0xdf,0x37,0x0a,0xf0,0x65,0x28,0x03,0xd0,0x23,0xd3,0x03,0x70,0x42,0xbb,0x06,0xf0,0x28,0xba,0x0f,0xf0,0x7a };
    uint8_t *rom = ng->prom;
    const uint8_t *x1 = v == PVC_MSLUG5 ? ms5_x1 : svc_x1, *x2 = v == PVC_MSLUG5 ? ms5_x2 : v == PVC_SVC ? svc_x2 : k3_x2;
    uint32_t top = v == PVC_KOF2003 ? 0x900000 : 0x800000;
    uint8_t *buf = malloc(top);
    if (v == PVC_KOF2003) for (uint32_t i = 0; i < 0x100000; i++) rom[0x800000 + i] ^= rom[0x100002 | i];
    for (uint32_t i = 0; i < 0x100000; i++) rom[i] ^= x1[(i ^ 1) % 0x20];
    for (uint32_t i = 0x100000; i < 0x800000; i++) rom[i] ^= x2[(i ^ 1) % 0x20];
    for (uint32_t i = 0x100000; i < 0x800000; i += 4) {               /* host i+1/i+2 = address i/i+3 */
        uint16_t w = (uint16_t)(rom[i] | rom[i + 3] << 8);
        w = v == PVC_KOF2003 ? (uint16_t)BITSWAP(w, 15,14,13,12,5,4,7,6,9,8,11,10,3,2,1,0)
                             : (uint16_t)BITSWAP(w, 15,14,13,12,10,11,8,9,6,7,4,5,3,2,1,0);
        rom[i] = (uint8_t)w; rom[i + 3] = w >> 8;
    }
    if (v != PVC_KOF2003) {                        /* mslug5 / svc */
        memcpy(buf, rom, 0x800000);
        for (int i = 0; i < 16; i++) {
            int ofst = (i & 0xf0) + (v == PVC_MSLUG5 ? BITSWAP(i & 0x0f, 7,6,5,4,1,0,3,2) : BITSWAP(i & 0x0f, 7,6,5,4,2,3,0,1));
            memcpy(&rom[i * 0x10000], &buf[ofst * 0x10000], 0x10000);
        }
        for (uint32_t i = 0x100000; i < 0x800000; i += 0x100) {
            uint32_t ofst = v == PVC_MSLUG5
                ? (i & 0xf000ff) + ((i & 0x000f00) ^ 0x00700) + (BITSWAP((i & 0x0ff000) >> 12, 5,4,7,6,1,0,3,2) << 12)
                : (i & 0xf000ff) + ((i & 0x000f00) ^ 0x00a00) + (BITSWAP((i & 0x0ff000) >> 12, 4,5,6,7,1,0,3,2) << 12);
            memcpy(&rom[i], &buf[ofst], 0x100);
        }
        memcpy(buf, rom, 0x800000);
        memcpy(&rom[0x100000], &buf[0x700000], 0x100000);
        memcpy(&rom[0x200000], &buf[0x100000], 0x600000);
    } else {                                       /* kof2003 */
        for (int i = 0; i < 16; i++) {
            int ofst = (i & 0xf0) + BITSWAP(i & 0x0f, 7,6,5,4,0,1,2,3);
            memcpy(&buf[i * 0x10000], &rom[ofst * 0x10000], 0x10000);
        }
        for (uint32_t i = 0x100000; i < 0x900000; i += 0x100) {
            uint32_t ofst = (i & 0xf000ff) + ((i & 0x000f00) ^ 0x00800) + (BITSWAP((i & 0x0ff000) >> 12, 4,5,6,7,1,0,3,2) << 12);
            memcpy(&buf[i], &rom[ofst], 0x100);
        }
        memcpy(&rom[0x000000], &buf[0x000000], 0x100000);
        memcpy(&rom[0x100000], &buf[0x800000], 0x100000);
        memcpy(&rom[0x200000], &buf[0x100000], 0x700000);
    }
    free(buf);
}

static void pvc_ram_written(int offset)
{
    if (offset == 0xff0) {                         /* unpack colour */
        uint16_t pen = pvc_ram[0xff0];
        uint8_t b = ((pen & 0x000f) << 1) | ((pen & 0x1000) >> 12);
        uint8_t g = ((pen & 0x00f0) >> 3) | ((pen & 0x2000) >> 13);
        uint8_t r = ((pen & 0x0f00) >> 7) | ((pen & 0x4000) >> 14);
        uint8_t sh = (pen & 0x8000) >> 15;
        pvc_ram[0xff1] = (uint16_t)((g << 8) | b);
        pvc_ram[0xff2] = (uint16_t)((sh << 8) | r);
    } else if (offset >= 0xff4 && offset <= 0xff5) {   /* pack colour */
        uint16_t gb = pvc_ram[0xff4], sr = pvc_ram[0xff5];
        pvc_ram[0xff6] = (uint16_t)(((gb & 0x001e) >> 1) | ((gb & 0x1e00) >> 5) | ((sr & 0x001e) << 7) |
                                    ((gb & 0x0001) << 12) | ((gb & 0x0100) << 5) | ((sr & 0x0001) << 14) | ((sr & 0x0100) << 7));
    }
    if (offset >= 0xff8) {                          /* bank switch (neogeo.cpp write_bankprot_pvc) */
        uint32_t bank = (uint32_t)((pvc_ram[0xff8] >> 8) | (pvc_ram[0xff9] << 8));
        pvc_ram[0xff8] = (uint16_t)((pvc_ram[0xff8] & 0xfe00) | 0x00a0);
        pvc_ram[0xff9] &= 0x7fff;
        cart_set_bank_base(bank + 0x100000);
    }
}

/* ---------- game table (cartridge classes cmc/sma/pcm2/pvc/kof2k2 in MAME) ----------------------- */
typedef struct { const char *set; int cmc50, key, fixbank, sma, k2, pcm2dec, pcm2swap, pvc, bigfix, fix128, cartram; } ProtGame;
/* fix128: a CMC50 set with a 128 KiB FIX region (MAME "cslot1:fixed" 0x20000: Jockey Grand Prix).
   cartram: 8 KiB of battery-backed RAM on the board at $200000-$201FFF (MAME neogeo_cmc_jockeygp_cart_device,
   NEOGEO_JOCKEYGP: ram_r/ram_w). It starts zeroed and is kept in save states, like the MVS backup RAM. */
/* bigfix: a CMC42 set with the larger, banked character set (512 KiB FIX cut from the C-ROM end; CMC50 sets
   always have it). Clones are listed when MAME gives them the same cartridge class as their parent
   (cartslot_fixed in neogeo.cpp); clones with their own class (garouh, mslug3a, kof2003h, kf2k2pls) are not.
   fixbank: FIX bank switching, 1 = per line (MAME), 2 = per tile (MAME), 3 = none, always the default bank 3:
   Metal Slug 5 (NEO-PVC board) writes the line-bank pattern for bank 2 at row 0 like Metal Slug 3 and 4, but its
   attract text and logo are in bank 3 (Geolith does not bank it either; with line banking its arcade-mode
   "METAL SLUG 5 / INSERT COIN / CREDIT" overlay was blank). KOF 2002 has no FIX banking either: its characters
   are in bank 3, the last 128 KiB (MAME's 128 KiB "fixed" region is cut from the C-ROM end; with bank 0 the FIX
   layer showed garbage). */
static const ProtGame games[] = {
    /* set         CMC50 key    FIX SMA          kof2k2       PCM2 addresses / swap, PVC, bigfix */
    { "kof99",      0, 0x00, 1, SMA_KOF99,   K2_NONE,     0, -1 },
    { "kof99h",     0, 0x00, 1, SMA_KOF99,   K2_NONE,     0, -1 },
    { "kof99e",     0, 0x00, 1, SMA_KOF99,   K2_NONE,     0, -1 },
    { "kof99k",     0, 0x00, 1, SMA_KOF99,   K2_NONE,     0, -1 },
    { "kof99ka",    0, 0x00, 1, SMA_NONE,    K2_NONE,     0, -1 },
    { "garou",      0, 0x06, 1, SMA_GAROU,   K2_NONE,     0, -1, PVC_NONE, 1 },
    { "garouha",    0, 0x06, 1, SMA_GAROU,   K2_NONE,     0, -1, PVC_NONE, 1 },
    { "mslug3",     0, 0xad, 1, SMA_MSLUG3,  K2_NONE,     0, -1, PVC_NONE, 1 },
    { "mslug3h",    0, 0xad, 1, SMA_NONE,    K2_NONE,     0, -1, PVC_NONE, 1 },
    { "kof2000",    1, 0x00, 2, SMA_KOF2000, K2_NONE,     0, -1 },
    { "kof2000n",   1, 0x00, 2, SMA_NONE,    K2_NONE,     0, -1 },
    { "kof2001",    1, 0x1e, 1, SMA_NONE,    K2_NONE,     0, -1 },
    { "kof2001h",   1, 0x1e, 1, SMA_NONE,    K2_NONE,     0, -1 },
    { "sengoku3",   0, 0xfe, 1, SMA_NONE,    K2_NONE,     0, -1 },
    { "sengoku3a",  0, 0xfe, 1, SMA_NONE,    K2_NONE,     0, -1 },
    { "zupapa",     0, 0xbd, 1, SMA_NONE,    K2_NONE,     0, -1 },
    { "ganryu",     0, 0x07, 1, SMA_NONE,    K2_NONE,     0, -1 },
    { "s1945p",     0, 0x05, 1, SMA_NONE,    K2_NONE,     0, -1 },
    { "preisle2",   0, 0x9f, 1, SMA_NONE,    K2_NONE,     0, -1 },
    { "bangbead",   0, 0xf8, 1, SMA_NONE,    K2_NONE,     0, -1 },
    { "nitd",       0, 0xff, 1, SMA_NONE,    K2_NONE,     0, -1 },
    { "mslug4",     1, 0x31, 1, SMA_NONE,    K2_NONE,     8, -1 },
    { "mslug4h",    1, 0x31, 1, SMA_NONE,    K2_NONE,     8, -1 },
    { "rotd",       1, 0x3f, 1, SMA_NONE,    K2_NONE,    16, -1 },
    { "rotdh",      1, 0x3f, 1, SMA_NONE,    K2_NONE,    16, -1 },
    { "pnyaa",      1, 0x2e, 1, SMA_NONE,    K2_NONE,     4, -1 },
    { "pnyaaa",     1, 0x2e, 1, SMA_NONE,    K2_NONE,     4, -1 },
    { "kof2002",    1, 0xec, 3, SMA_NONE,    K2_KOF2002,  0,  0 },
    { "matrim",     1, 0x6a, 2, SMA_NONE,    K2_KOF2002,  0,  1 },
    { "samsho5",    1, 0x0f, 1, SMA_NONE,    K2_SAMSHO5,  0,  4 },
    { "samsho5a",   1, 0x0f, 1, SMA_NONE,    K2_SAMSHO5,  0,  4 },
    { "samsho5h",   1, 0x0f, 1, SMA_NONE,    K2_SAMSHO5,  0,  4 },
    { "samsh5sp",   1, 0x0d, 1, SMA_NONE,    K2_SAMSH5SP, 0,  6 },
    { "samsh5sph",  1, 0x0d, 1, SMA_NONE,    K2_SAMSH5SP, 0,  6 },
    { "samsh5spho", 1, 0x0d, 1, SMA_NONE,    K2_SAMSH5SP, 0,  6 },
    { "mslug5",     1, 0x19, 3, SMA_NONE,    K2_NONE,     0,  2, PVC_MSLUG5 },
    { "mslug5h",    1, 0x19, 3, SMA_NONE,    K2_NONE,     0,  2, PVC_MSLUG5 },
    { "svc",        1, 0x57, 2, SMA_NONE,    K2_NONE,     0,  3, PVC_SVC },
    { "kof2003",    1, 0x9d, 2, SMA_NONE,    K2_NONE,     0,  5, PVC_KOF2003 },
    { "jockeygp",   1, 0xac, 1, SMA_NONE,    K2_NONE,     0, -1, PVC_NONE, 0, 1, 1 },
    { "jockeygpa",  1, 0xac, 1, SMA_NONE,    K2_NONE,     0, -1, PVC_NONE, 0, 1, 1 },
};
static uint16_t cart_ram[0x1000];
static const ProtGame *pg;
int cart_fix_banktype;
static uint16_t kof98_default[2];
static uint16_t mslugx_cmd, mslugx_counter;

/* ---------- kof98 (prot_kof98.cpp) ------------------------------------------------------------- */
static void kof98_decrypt_68k(uint8_t *src)
{
    uint8_t *dst = malloc(0x200000);
    static const uint32_t sec[] = { 0x000000, 0x100000, 0x000004, 0x100004, 0x10000a, 0x00000a, 0x10000e, 0x00000e };
    static const uint32_t pos[] = { 0x000, 0x004, 0x00a, 0x00e };
    memcpy(dst, src, 0x200000);
    for (int i = 0x800; i < 0x100000; i += 0x200) {
        for (int j = 0; j < 0x100; j += 0x10) {
            for (int k = 0; k < 16; k += 2) {
                memcpy(&src[i + j + k],         &dst[i + j + sec[k / 2] + 0x100], 2);
                memcpy(&src[i + j + k + 0x100], &dst[i + j + sec[k / 2]],         2);
            }
            if (i >= 0x080000 && i < 0x0c0000) {
                for (int k = 0; k < 4; k++) {
                    memcpy(&src[i + j + pos[k]],         &dst[i + j + pos[k]],         2);
                    memcpy(&src[i + j + pos[k] + 0x100], &dst[i + j + pos[k] + 0x100], 2);
                }
            } else if (i >= 0x0c0000) {
                for (int k = 0; k < 4; k++) {
                    memcpy(&src[i + j + pos[k]],         &dst[i + j + pos[k] + 0x100], 2);
                    memcpy(&src[i + j + pos[k] + 0x100], &dst[i + j + pos[k]],         2);
                }
            }
        }
        memcpy(&src[i + 0x000000], &dst[i + 0x000000], 2);
        memcpy(&src[i + 0x000002], &dst[i + 0x100000], 2);
        memcpy(&src[i + 0x000100], &dst[i + 0x000100], 2);
        memcpy(&src[i + 0x000102], &dst[i + 0x100100], 2);
    }
    memmove(&src[0x100000], &src[0x200000], 0x400000);
    free(dst);
}

static void kof98_overlay(uint16_t w0, uint16_t w1)   /* header $100-$103 in the 68k view */
{
    wr16(&ng->ram[0x100], w0);
    wr16(&ng->ram[0x102], w1);
}

/* ---------- loading ------------------------------------------------------------------------- */
/* Called after loading the regions (before the header check); set = short name of the set */
/* Is the set a known protected set? (before loading: then no rejection because of a missing S-ROM/SMA) */
bool cart_prot_known(const char *set)
{
    for (size_t i = 0; i < sizeof games / sizeof *games; i++) if (!strcasecmp(games[i].set, set)) return true;
    return false;
}

/* decrypted: the data is already decrypted (.neo file): only the run-time parts (SMA and PVC banking, FIX bank
   type, kof98 overlay) are set up, and the sizes are made the same as after decrypting a MAME set */
void cart_prot_load(const char *set, bool decrypted)
{
    prot = P_NONE; pg = NULL; sma = SMA_NONE; pvc = PVC_NONE; cart_fix_banktype = 0;
    for (size_t i = 0; i < sizeof games / sizeof *games; i++) if (!strcasecmp(games[i].set, set)) pg = &games[i];
    if (pg) {
        prot = P_TABLE; sma = pg->sma; cart_fix_banktype = pg->fixbank;
        memset(cart_ram, 0, sizeof cart_ram);
        pvc = pg->pvc;
        if (decrypted) {
            /* the decrypted M1 of a CMC50 set is 512 KiB (MAME "audiocrypt"), zero after the program; .neo files
               keep only the used part */
            if (pg->cmc50 && ng->m1_size < 0x80000) {
                uint8_t *m = calloc(1, 0x80000);
                memcpy(m, ng->m1, ng->m1_size);
                free(ng->m1); ng->m1 = m; ng->m1_size = 0x80000;
            }
            if (sma) ng->prom_size = 0x900000;
            /* the FIX data from the C-ROM end like for a ZIP set: a decrypted C-ROM holds it in the same place,
               while the S part of a .neo can hold just one bank or other data (issue #48, KOF 2001 from
               NeoBuilder: garbled FIX layer; on 21 local files the S part was always a piece of this data) */
            uint32_t fs = !pg->fix128 && (pg->cmc50 || pg->bigfix) ? 0x80000 : 0x20000;
            if (ng->crom && ng->crom_size >= fs) {
                static uint8_t derived[0x80000];
                cmc_sfix_decrypt(ng->crom, ng->crom_size, derived, fs);
                bool used = false;
                for (uint32_t i = fs - 0x20000; i < fs && !used; i++) used = derived[i] != 0;
                if (used) {
                    memset(ng->fix, 0, sizeof ng->fix);
                    memcpy(ng->fix, derived, fs);
                    ng->fix_size = fs;
                }
            }
            port_log("cart: %s (decrypted data%s%s)\n", set, sma ? ", SMA" : "", pvc ? ", PVC" : "");
            return;
        }
        if (sma) sma_decrypt_68k();
        if (pg->k2) kof2k2_decrypt_68k(pg->k2);
        if (pvc) pvc_decrypt_68k(pvc);
        if (pg->pcm2swap >= 0) pcm2_swap(ng->vroma, ng->vroma_size, pg->pcm2swap);
        if (pg->pcm2dec) pcm2_decrypt(ng->vroma, ng->vroma_size, pg->pcm2dec);
        cmc_set_tables(pg->cmc50);
        cmc_gfx_decrypt(ng->crom, ng->crom_size, pg->key);
        /* size of the FIX data cut from the end of the C-ROM: 512 KiB on all CMC50 sets and on the CMC42 sets
           with the larger, banked character set (bigfix: Garou, Metal Slug 3: their HUD uses FIX banks 0-2) */
        uint32_t fs = !pg->fix128 && (pg->cmc50 || pg->bigfix) ? 0x80000 : 0x20000;
        memset(ng->fix, 0, sizeof ng->fix);
        cmc_sfix_decrypt(ng->crom, ng->crom_size, ng->fix, fs);
        ng->fix_size = fs;
        if (pg->cmc50) cmc50_m1_decrypt();
        if (sma) ng->prom_size = 0x900000;
        port_log("cart: %s decrypted (%s, key %02x%s)\n", set, pg->cmc50 ? "CMC50" : "CMC42", pg->key, sma ? ", SMA" : "");
        return;
    }
    if (!strncasecmp(set, "kof98", 5) && strcasecmp(set, "kof98h")) {   /* kof98h (AES) is not encrypted */
        prot = P_KOF98;
        if (ng->prom_size >= 0x600000) {
            if (!decrypted) kof98_decrypt_68k(ng->prom);   /* .neo: decrypted, with the unused last MiB */
            ng->prom_size = 0x500000;
        }
        kof98_default[0] = rd16(ng->prom + 0x100);
        kof98_default[1] = rd16(ng->prom + 0x102);
        port_log("cart: kof98 protection (P-ROM decrypted, header overlay)\n");
    } else if (!strcasecmp(set, "mslugx")) {
        prot = P_MSLUGX;
        port_log("cart: mslugx protection\n");
    }
}

void cart_prot_reset(void)
{
    mslugx_cmd = mslugx_counter = 0;
    sma_rng = 0x2345;
    memset(pvc_ram, 0, sizeof pvc_ram);
    if (prot == P_KOF98) kof98_overlay(kof98_default[0], kof98_default[1]);
}

static void add_media_bank(uint32_t *offsets, size_t *count, uint32_t offset)
{
    if (offset >= ng->prom_size) return;
    for (size_t i = 0; i < *count; i++)
        if (offsets[i] == offset) return;
    offsets[(*count)++] = offset;
}

size_t cart_media_banks(uint32_t offsets[CART_MAX_MEDIA_BANKS])
{
    /* PVC: the window can start at any byte offset ($2FFFF0/$2FFFF2), but code runs from the 1 MiB banks the
       program selects with constants (Metal Slug 5 $00025A: move.w (n+1)<<12,$2FFFF2; move.w #0,$2FFFF0);
       the other offsets serve data reads (KOF 2003 and SVC select hundreds while drawing). The strict mode
       stops if code ever runs in a window without a module. */
    size_t count = 0;
    for (unsigned selector = 0; selector < 8; selector++)
        add_media_bank(offsets, &count, cart_standard_bank_base(selector));
    if (sma)
        for (unsigned selector = 0; selector <= UINT16_MAX; selector++)
            add_media_bank(offsets, &count, sma_bank_base((uint16_t)selector));
    return count;
}

/* ---------- runtime ------------------------------------------------------------------------- */
/* word accesses to the cartridge from $200000; true = served by the protection */
bool cart_prot_read16(uint32_t a, uint16_t *v)
{
    if (pg && pg->cartram && a < 0x202000) { *v = cart_ram[(a - 0x200000) >> 1]; return true; }
    if (pvc && a >= 0x2FE000) { *v = pvc_ram[(a - 0x2FE000) >> 1]; return true; }
    if (sma) {
        if (a == 0x2FE446 && sma != SMA_NONE) { *v = 0x9A37; return true; }
        if ((sma == SMA_KOF99 && (a == 0x2FFFF8 || a == 0x2FFFFA)) || (sma == SMA_GAROU && (a == 0x2FFFCC || a == 0x2FFFF0)) ||
            (sma == SMA_KOF2000 && (a == 0x2FFFD8 || a == 0x2FFFDA))) { *v = sma_random(); return true; }
    }
    if (prot == P_MSLUGX && a >= 0x2FFFE0 && a <= 0x2FFFEF) {
        uint16_t res = 0;
        if (mslugx_cmd == 0x0001) {
            res = (ng->ram[0xDEDD2 + ((mslugx_counter >> 3) & 0xFFF)] >> (~mslugx_counter & 7)) & 1;
            mslugx_counter++;
        } else if (mslugx_cmd == 0x0FFF) {
            int32_t select = (int32_t)rd16(&ng->ram[0x10F00A]) - 1;
            res = (ng->ram[0xDEDD2 + ((select >> 3) & 0x0FFF)] >> (~select & 7)) & 1;
        }
        *v = res;
        return true;
    }
    return false;
}

bool cart_prot_write8(uint32_t a, uint8_t v)     /* byte accesses (PVC RAM with mask like COMBINE_DATA) */
{
    if (pg && pg->cartram && a < 0x202000) {
        uint16_t *w = &cart_ram[(a - 0x200000) >> 1];
        *w = (a & 1) ? (uint16_t)((*w & 0xff00) | v) : (uint16_t)((*w & 0x00ff) | v << 8);
        return true;
    }
    if (pvc && a >= 0x2FE000) {
        int o = (int)((a - 0x2FE000) >> 1);
        pvc_ram[o] = (a & 1) ? (uint16_t)((pvc_ram[o] & 0xff00) | v) : (uint16_t)((pvc_ram[o] & 0x00ff) | v << 8);
        pvc_ram_written(o);
        return true;
    }
    return cart_prot_write16(a & ~1u, v);
}

bool cart_prot_write16(uint32_t a, uint16_t v)
{
    if (pg && pg->cartram && a < 0x202000) { cart_ram[(a - 0x200000) >> 1] = v; return true; }
    if (pvc && a >= 0x2FE000) { int o = (int)((a - 0x2FE000) >> 1); pvc_ram[o] = v; pvc_ram_written(o); return true; }
    if (sma) {
        uint32_t reg = sma == SMA_KOF99 ? 0x2FFFF0 : sma == SMA_GAROU ? 0x2FFFC0 : sma == SMA_MSLUG3 ? 0x2FFFE4 : 0x2FFFEC;
        if (a == reg) { cart_set_bank_base(sma_bank_base(v)); return true; }
    }
    if (prot == P_MSLUGX && a >= 0x2FFFE0 && a <= 0x2FFFEF) {
        switch ((a - 0x2FFFE0) >> 1) {
        case 0: mslugx_cmd = 0; break;
        case 1: case 2: mslugx_cmd |= v; break;
        case 5: mslugx_counter = 0; mslugx_cmd = 0; break;
        }
        return true;
    }
    if (prot == P_KOF98 && a == 0x20AAAA) {
        if (v == 0x0090) kof98_overlay(0x00C2, 0x00FD);
        else if (v == 0x00F0) kof98_overlay(0x4E45, 0x4F2D);   /* "NE" "O-" */
        return true;
    }
    return false;
}

/* save states: run-time registers of the protection chips (the decrypted ROMs are not state) */
void cart_prot_state(ngstate_t *s)
{
    ST_IO(s, mslugx_cmd);
    ST_IO(s, mslugx_counter);
    ST_IO(s, sma_rng);
    ST_IO(s, pvc_ram);
    if (pg && pg->cartram) ST_IO(s, cart_ram);   /* only for these boards: other states keep their layout */
}
