/* The buttons on a game's own picture of a control panel ("How to play" in Metal Slug and in The King of Fighters), as they are on
 * the controller or keyboard in use: each button gets the sign and the colour of the one that does this, drawn with the dots, the
 * colours and the shading of the game's own picture. What the game says in words stays as it is, and so do the letters beside the
 * buttons, which those words name. Only the picture that is shown changes, nothing in the game.
 *
 * The pieces of such a picture (tiles of the C ROM) are found by what is in them: any edition of a game that has them will do, and
 * any other game with the same picture. */
#pragma once
#include <stdbool.h>
#include <stdint.h>
#ifdef __cplusplus
extern "C" {
#endif

enum { CAP_OWN, CAP_RED, CAP_YELLOW, CAP_GREEN, CAP_BLUE, CAP_PINK };      /* OWN: as the game has it */
/* sign: "[]", "><", "/\", "()" (PlayStation's), "^", "v", "<-", "->" (arrows), or up to three letters and figures; "": the game's
   own button, without a sign */
typedef struct { uint8_t colour; char sign[4]; } CapSign;

bool button_art_find(const uint8_t *crom, uint32_t size);                  /* does this game have a picture we know? (its C ROM; it stays there) */
void button_art_signs(const CapSign s[4]);                                 /* for the game's A, B, C and D */
void button_art_next(void);                                                /* a picture is done: when no such button was in it, the next ones may be in other colours */

/* for video.c */
extern bool button_art_on;
/* a piece of a sprite is drawn: with the sign on it, NULL: as the game has it. now: the colours as they are */
const uint8_t *button_art_tile(uint32_t tile, int palette, const uint16_t *now);
/* the colour of a dot of such a piece (its number in the palette, 0 to 0xFFF) */
uint16_t button_art_colour(int dot, const uint16_t *now);

#ifdef __cplusplus
}
#endif
