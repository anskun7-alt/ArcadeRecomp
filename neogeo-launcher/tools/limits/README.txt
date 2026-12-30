The limits of a game's own program, moved outwards for the wider view
=====================================================================

A Neo Geo game is made for a screen of 320 dots: beyond 0 and 320 it takes shots away, makes no enemies yet and stops
the player. These limits are numbers in its 68000 program. A table here says where they are; the translator
(m68krecomp --limits) then writes "number + margin" into the C code instead of the number. The player's file is not
touched. Each group of limits has a margin at the left and one at the right, set while the game runs (ngl_limits_set,
recomp_rt.h): the wide picture is not always shown with the old one in its middle. With both 0 it is exactly the original, to the cycle.

One file for each game, named after its id: <id>.txt (arcade-launcher.exe game.zip --print-id). A line:

    [MODULE:]ADDRESS KIND GROUP      # anything

MODULE   PROM (the first megabyte; left out: this one), BANK0, BANK1 ... as the preparation's log names them.
ADDRESS  of the instruction, hexadecimal, as the 68000 sees it.
KIND     what happens to it:
   R     the number in the instruction + the right margin (a right edge:  cmpi.w #$140,d0 ; bgt)
   L     the number in the instruction - the left margin (a left edge:    cmpi.w #0,d0 ; blt)
   S     the number in the instruction + both (the width of a zone whose left end is moved too)
   W     cmpi, an unsigned range test 0 <= x < number (cmpi.w #$140,d0 ; bcc): the operand + left, the number + both
   r l s the value read (the source of move, movea, add, sub, cmp; the operand of tst, cmpi) + right, - left, + both
   z     the same, + left (tst.w x ; bmi  is a left edge at 0)
   m n   add, sub with a register as destination; a fourth word is a number (hexadecimal): the register is first brought to
         at most (m) or at least (n) that number (the last cell of a grid)
   f     a move whose flags are tested (move.w x,d0 ; bmi): the flags of the value + left; the value stays
GROUP    0-3, each with margins of its own:
   0     when shots, effects and objects outside the picture are taken away
   1     what an enemy does near the edges
   2     where the stage makes its objects and enemies
   3     how far the player walks

Two lines of another kind, both may be left out (addresses of the work RAM, hexadecimal):
    @camera STOP POSITION            words: where the camera stops at the right, and where it is, in the same count. Then the
                                     wider picture finds a stage's part that is cut off after the last screen (stage_cut)
    @hold GROUP FIRST NEXT ROUTINE   that group keeps the arcade's limits while an object with this routine (its first long)
                                     is in the game's list (FIRST: the first object, NEXT: the offset of the pointer)

A thing that goes to a fixed place just outside the screen (-64, 384) and is taken away there needs that place moved too
(L 0, R 0): otherwise it stops before the new limit and never goes.
A right edge tested without a sign (cmpi #$120,d0 ; bls or bhi) needs W, not R: beyond the new left edge the place is
below 0 and would count as far right.
An instruction with a long (cmpi.l #$200000,d0) means a place kept as 16.16: the margin counts in its upper word.
A line that fits no instruction stops the preparation with an error.
A game whose table has changed is prepared anew by itself (generation.txt keeps the table's signature); all others stay.
