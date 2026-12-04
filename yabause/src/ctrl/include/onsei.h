/*  Copyright 2026 Kronos team

    This file is part of Kronos.

    Kronos is free software; you can redistribute it and/or modify
    it under the terms of the GNU General Public License as published by
    the Free Software Foundation; either version 2 of the License, or
    (at your option) any later version.

    Kronos is distributed in the hope that it will be useful,
    but WITHOUT ANY WARRANTY; without even the implied warranty of
    MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the
    GNU General Public License for more details.

    You should have received a copy of the GNU General Public License
    along with Kronos; if not, write to the Free Software
    Foundation, Inc., 51 Franklin Street, Fifth Floor, Boston, MA 02110-1301  USA
*/

/*! \file onsei.h
    \brief Voice recognition sub-board ("ONSEI BOARD") of Magical Zunou
    Power (magzun), on the RS-422 channels of the IOGA 315-5649.
*/

#ifndef ONSEI_H
#define ONSEI_H

#include "core.h"

#ifdef __cplusplus
extern "C" {
#endif

#define ONSEI_MAX_WORDS 256
#define ONSEI_WORD_LEN  41   /* 40 Shift-JIS characters + 0 */

/** Plugs (1) or unplugs (0) the board on the two RS-422 channels. */
void OnseiEnable(int on);
void OnseiReset(void);

/** Byte sent by the game: channel 0 = TXD1 (register address, bit 7 = read),
    channel 1 = TXD2 (data, sent first). */
void OnseiSerialTx(int channel, u8 data);

/** 1 while the game waits for an answer. */
int OnseiIsListening(void);
/** Vocabulary the game has loaded: number of words, and word @p i as
    Shift-JIS codes ended by 0 (NULL if there is none). */
int OnseiWordCount(void);
const u16 * OnseiWord(int i);
/** The player "says" word @p i of the vocabulary. Returns 0 if the board
    was listening and the word exists, -1 otherwise. */
int OnseiSay(int i);

#ifdef __cplusplus
}
#endif

#endif
