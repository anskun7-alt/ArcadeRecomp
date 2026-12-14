/* NGL: 68000 base cycles that Musashi's table gets wrong, measured against fx68k (the cycle exact 68000 of the
 * MiSTer cores) for every opcode; applied once to the 68000 table. */
static void ngl_correct_timings(unsigned char *cycles)
{
    unsigned op;
	for (op = 0; op < 0x10000; op++) {
		unsigned hi = op >> 12, mode = (op >> 3) & 7, opm = (op >> 6) & 7, ea = op & 0x3f;
		int reg_direct = mode <= 1, imm = ea == 0x3c, d = 0;
		if (hi == 0x8 || hi == 0x9 || hi == 0xc || hi == 0xd) {
			if (opm == 2 && reg_direct && !((hi == 0x8 || hi == 0xc) && mode == 1)) d = 2;   /* ADD/SUB/AND/OR.L Rn,Dn: 8 */
			else if (opm == 7 && (hi == 0x9 || hi == 0xd) && reg_direct) d = 2;               /* ADDA/SUBA.L Rn,An: 8 */
			else if (opm <= 1 && imm) d = -2;                                                 /* ADD/SUB/AND/OR.B/W #,Dn: 8 */
			else if (opm == 3 && (hi == 0x9 || hi == 0xd) && imm) d = -2;                     /* ADDA/SUBA.W #,An: 12 */
		}
		else if ((op & 0xf1f8) == 0x5048) d = 4;                                                  /* ADDQ.W #,An: 8 */
		else if ((op & 0xfff8) == 0x0280) d = 2;                                                  /* ANDI.L #,Dn: 16 */
		else if ((op & 0xf1ff) == 0x013c) d = 2;                                                  /* BTST Dn,#: 10 */
		else if ((op & 0xffc0) == 0x4ac0 && mode >= 2 && ea != 0x3a && ea != 0x3b && ea != 0x3c) d = -4;  /* TAS <mem>: 14+ */
		if (d && cycles[op]) cycles[op] = (unsigned char)(cycles[op] + d);
	}
}
