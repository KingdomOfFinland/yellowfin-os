/*
 * cp437.h - Yellowfin's 8-bit text encoding.
 * The keyboard, the console and the Selawik font all use these codes.
 */
#ifndef CP437_H
#define CP437_H

/* Unicode code point -> one Yellowfin character */
static inline char yf_cp437(unsigned cp)
{
    switch (cp) {
    case 0xE4: return (char)0x84;          /* a umlaut */
    case 0xF6: return (char)0x94;          /* o umlaut */
    case 0xE5: return (char)0x86;          /* a ring */
    case 0xC4: return (char)0x8E;
    case 0xD6: return (char)0x99;
    case 0xC5: return (char)0x8F;
    case 0xE9: case 0xE8: return 'e';
    case 0xFC: return 'u';
    case 0xDC: return 'U';
	case 0xA9: return (char)0xB8;          /* placeholder for (C) */
    case 0xA0: return ' ';
    case 0xAB: case 0xBB: case 0x201C: case 0x201D: case 0x201E: return '"';
    case 0x2018: case 0x2019: case 0x201A: return '\'';
    case 0xB7: case 0x2022: return '*';
    case 0x2013: case 0x2014: case 0x2212: return '-';
    }
    return cp < 128 ? (char)cp : '?';
}

/* a printable character typed on the keyboard, including the Finnish ones */
static inline int yf_typed(int k)
{
    return (k >= 32 && k < 127) || k == 0x84 || k == 0x94 || k == 0x86 ||
           k == 0x8E || k == 0x99 || k == 0x8F;
}

#endif