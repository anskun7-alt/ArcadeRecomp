/* Static Z80 translation table of one cartridge or CD: every instruction the translator found in the
   M1 ROM or disc drivers (tools/recomp_z80.py), with its encoding key (0x000-0x0FF unprefixed, 0x100 ED, 0x200 DD,
   0x300 FD, 0x400 CB, 0x500 DD CB, 0x600 FD CB; low byte = final opcode byte). The launcher
   runs the compiled encoding named here; release builds accept only these entries. Data only.
   The game library exports it as ngl_z80_game. */
#pragma once
#include <stddef.h>
#include <stdint.h>

#define Z80_GAME_FORMAT 1

typedef struct { uint16_t key; uint8_t length; uint8_t bytes[4]; } Z80GameCode;   /* length 0: none */
typedef struct { uint32_t physical; Z80GameCode code; } Z80GameBanked;            /* by M1 offset */
typedef struct { uint16_t address; Z80GameCode code; } Z80GameRam;                /* by address */
typedef struct {
    uint32_t format;                        /* Z80_GAME_FORMAT */
    uint32_t crc, size;                     /* of the whole M1 ROM */
    const Z80GameCode *fixed;               /* $0000-$7FFF, 0x8000 entries */
    const Z80GameBanked *banked; size_t banked_count;
    const Z80GameRam *ram; size_t ram_count;
} Z80GameTable;

#ifdef __cplusplus
extern "C" {
#endif
const Z80GameTable *z80_game_table(void);              /* compiled-in table (local tests), or NULL */
void sound_set_z80_game(const Z80GameTable *table);    /* table of the loaded game library */
#ifdef __cplusplus
}
#endif
