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

/*! \file onsei.c
    \brief Voice recognition sub-board ("ONSEI BOARD") of Magical Zunou
    Power (magzun). High level emulation.

    No documentation of this board exists (none in the workspace; MAME's
    stv.cpp only lists a "microphone" to emulate over the serial connection).
    Everything below is read in the code of the game (flash.ic13, program at
    file offset + 06004000h). Nothing was checked on the real board.

    Link: RS-422 of the IOGA 315-5649, NOT the SH-2 SCI.
      write register a: wait FLAG & 3 == 0, TXD2 = data, TXD1 = a  (0604A6C8)
      read register a:  TXD1 = a | 80h, then RXD1 / RXD2 are read while
                        FLAG & 0Ch != 0; the answer is the RXD2 byte (0604A6EE)

    Registers of the board:
      1, 4, 6  outputs (lamps), written by 0604B2B0 / 0604B2F4 / 0604B380
      3        control lines: bit 0 HA0, bit 1 HA1, bit 2 = 0 selects the
               host port of the voice processor, bit 3 = 0 selects a second
               chip, bit 4 = its address (0) / data (1) line
      7        8-bit data bus of those two chips
    The second chip has 19 registers (0604B118, 0604B17C); registers 0 and 1
    are set to 1Fh and faded around the recognition (0604B1F0): taken as an
    audio attenuator. It is only stored here.

    Voice processor host port (16-bit): HA1:HA0 = 00 data low, 01 data high,
    10 status (bit 0 HWEF = the host may write, bit 1 HREF = a word is
    waiting; names taken from the error strings of the game). Reading the low
    byte leaves the word, reading the high byte takes it.
    The pin names look like the NEC uPD7701x host interface: not verified.

    Reply words: bits 15:14 and 10:8 errors, bit 7 "send the parameters",
    bit 6 busy (every command ends when the game reads a word with it clear,
    0604AA0C); while listening bits 2:0 are 1-6, then 7 when a result is
    ready.

    Commands (first word) and what the game sends after them:
      0001  sync / stop                       (0604BED8, 0604ABBC)
      0002  new vocabulary: count             (0604AD84)
      0003  one word: 0, Shift-JIS codes, 0
      0005  start listening: 0 or 1           (0604AE20, "TALKSTART")
      0007  stop listening                    (0604AE70)
      0006  result: count n, n words          (0604AEEC)
      0064 / 0066  word lists: count n, n words  (0604AF4C / 0604AFA2)
      0065 / 0067  two parameters             (0604AC30)
      03E8  prepare a memory read: space, 2, address, count   (0604AFF8)
      03E9  read it: count words
      03EA  memory write: space, 2, address, count, count words (0604B0A2)

    Result block (index = word of the reply, parser 0604A49E / 0604A638):
      1 error (0 = good), 2 number of candidates, 6 + 2i vocabulary index of
      candidate i (negative = none), 7 + 2i its score (the quiz rejects an
      answer above 900h, 0602DF80).

    The recognition itself is not emulated: OnseiSay() gives the board the
    word the player "says". The user interface that calls it is not written
    yet. For tests, KRONOS_ONSEI_ANSWER=<index> makes the board hear that
    word one second after each start.

    Not saved in save states. */

#include <stdlib.h>
#include <string.h>

#include "onsei.h"
#include "peripheral.h"
#include "yui.h"

#define ST_HWEF 0x01
#define ST_HREF 0x02

#define W_ACK    0x0080
#define W_DONE   0x0000   /* bit 6 (busy) clear */
#define W_LISTEN 0x0001
#define W_RESULT 0x0007

#define CTL_HA0     0x01
#define CTL_HA1     0x02
#define CTL_NCS_DSP 0x04
#define CTL_NCS_AUX 0x08
#define CTL_AUX_A0  0x10

#define RESULT_WORDS 15   /* words after the count */
#define SCORE_GOOD   0x0100
#define AUX_REGS     32
#define ANSWER_DELAY 60   /* status polls (about one per frame) before the test answer */

/* kind of the word at the head of the reply queue */
enum { R_PLAIN, R_LISTEN };
enum { P_CMD, P_COUNT, P_WORD_FIRST, P_WORD, P_LISTEN, P_TWO, P_MEMHDR, P_MEMDATA };

#define QUEUE_SIZE 0x4000

static u16 q[QUEUE_SIZE];
static u8  qk[QUEUE_SIZE];
static u32 qhead, qlen;

static int  state;
static u16  command, hdr[4];
static u32  nparam, remaining, mem_count;

static u16  vocab[ONSEI_MAX_WORDS][ONSEI_WORD_LEN];
static int  nwords, wordpos;
static int  listening, heard = -1;
static u32  polls;
static int  test_answer = -1;

static u8 txd2, ctl, aux_addr, dsp_lo;
static u8 regs[8], aux[AUX_REGS];

static void Push(u16 w, u8 kind) {
   if (qlen >= QUEUE_SIZE)
      return;
   q[(qhead + qlen) % QUEUE_SIZE] = w;
   qk[(qhead + qlen) % QUEUE_SIZE] = kind;
   qlen++;
}

static void Flush(void) { qhead = qlen = 0; }

void OnseiReset(void) {
   Flush();
   state = P_CMD;
   command = 0;
   nparam = remaining = mem_count = 0;
   nwords = wordpos = 0;
   listening = 0;
   heard = -1;
   polls = 0;
   txd2 = 0;
   ctl = CTL_NCS_DSP | CTL_NCS_AUX;
   aux_addr = dsp_lo = 0;
   memset(regs, 0, sizeof(regs));
   memset(aux, 0, sizeof(aux));
   memset(vocab, 0, sizeof(vocab));
}

int OnseiIsListening(void) { return listening; }
int OnseiWordCount(void) { return nwords; }

const u16 * OnseiWord(int i) {
   return (i >= 0 && i < nwords) ? vocab[i] : NULL;
}

int OnseiSay(int i) {
   if (!listening || i < 0 || i >= nwords)
      return -1;
   heard = i;
   return 0;
}

/* Hiragana and the long vowel mark of a Shift-JIS word, as UTF-8 (log). */
static void WordToUtf8(const u16 *w, char *out, size_t size) {
   size_t n = 0;
   while (*w && n + 4 < size) {
      u32 u = '?';
      if (*w >= 0x829F && *w <= 0x82F1) u = 0x3041 + (*w - 0x829F);
      else if (*w == 0x815B) u = 0x30FC;
      if (u < 0x80) out[n++] = (char)u;
      else {
         out[n++] = (char)(0xE0 | (u >> 12));
         out[n++] = (char)(0x80 | ((u >> 6) & 0x3F));
         out[n++] = (char)(0x80 | (u & 0x3F));
      }
      w++;
   }
   out[n] = 0;
}

static void StartListening(void) {
   int i;
   listening = 1;
   heard = -1;
   polls = 0;
   YuiMsg("ONSEI: listening, %d words\n", nwords);
   for (i = 0; i < nwords; i++) {
      char s[ONSEI_WORD_LEN * 3 + 1];
      WordToUtf8(vocab[i], s, sizeof(s));
      YuiMsg("ONSEI:   %3d %s\n", i, s);
   }
}

static void PushResult(void) {
   u16 r[RESULT_WORDS + 1];
   int i;
   memset(r, 0, sizeof(r));
   r[0] = RESULT_WORDS;
   for (i = 6; i <= RESULT_WORDS; i++)
      r[i] = 0xFFFF;
   if (heard >= 0) {
      r[2] = 1;
      r[6] = (u16)heard;
      r[7] = SCORE_GOOD;
   }
   for (i = 0; i <= RESULT_WORDS; i++)
      Push(r[i], R_PLAIN);
   Push(0, R_PLAIN);
}

static void Command(u16 w) {
   Flush();
   command = w;
   nparam = 0;
   switch (w) {
   case 0x0001: listening = 0; Push(W_DONE, R_PLAIN); break;
   case 0x0002: Push(W_ACK, R_PLAIN); state = P_COUNT; break;
   case 0x0003: Push(W_ACK, R_PLAIN); state = P_WORD_FIRST; break;
   case 0x0005: Push(W_ACK, R_PLAIN); state = P_LISTEN; break;
   case 0x0006: Push(W_ACK, R_PLAIN); PushResult(); listening = 0; break;
   case 0x0007: listening = 0; Push(0, R_PLAIN); break;
   case 0x0064:
   case 0x0066: Push(W_ACK, R_PLAIN); Push(0, R_PLAIN); Push(0, R_PLAIN); break;
   case 0x0065:
   case 0x0067: Push(W_ACK, R_PLAIN); remaining = 2; state = P_TWO; break;
   case 0x03E8:
   case 0x03EA: Push(W_ACK, R_PLAIN); state = P_MEMHDR; break;
   case 0x03E9: {
      u32 i;
      Push(W_ACK, R_PLAIN);
      /* the memory of the processor is not modelled: zeros */
      for (i = 0; i < mem_count && qlen + 1 < QUEUE_SIZE; i++)
         Push(0, R_PLAIN);
      Push(0, R_PLAIN);
      break;
   }
   case 0x0000: break;
   default:
      YuiMsg("ONSEI: unknown command %04X\n", w);
      Push(W_DONE, R_PLAIN);
      break;
   }
}

static void HostWrite(u16 w) {
   switch (state) {
   case P_CMD:
      Command(w);
      return;
   case P_COUNT:
      nwords = 0;
      memset(vocab, 0, sizeof(vocab));
      break;
   case P_WORD_FIRST: /* always 0 */
      wordpos = 0;
      state = P_WORD;
      return;
   case P_WORD:
      if (w != 0) {
         if (nwords < ONSEI_MAX_WORDS && wordpos < ONSEI_WORD_LEN - 1)
            vocab[nwords][wordpos++] = w;
         return;
      }
      if (nwords < ONSEI_MAX_WORDS)
         nwords++;
      break;
   case P_LISTEN:
      Flush();
      StartListening();
      Push(W_LISTEN, R_LISTEN);
      state = P_CMD;
      return;
   case P_TWO:
      if (--remaining)
         return;
      break;
   case P_MEMHDR:
      hdr[nparam++] = w;
      if (nparam < 4)
         return;
      if (command == 0x03E8) {
         mem_count = hdr[3];
         break;
      }
      remaining = hdr[3];
      if (remaining) {
         state = P_MEMDATA;
         return;
      }
      break;
   case P_MEMDATA:
      if (--remaining)
         return;
      break;
   }
   /* end of the parameters */
   Flush();
   Push(W_DONE, R_PLAIN);
   state = P_CMD;
}

static u16 Head(void) {
   u16 w;
   if (!qlen)
      return 0;
   w = q[qhead];
   if (qk[qhead] == R_LISTEN) {
      if (test_answer >= 0 && heard < 0 && polls >= ANSWER_DELAY)
         OnseiSay(test_answer);
      if (heard >= 0)
         w = W_RESULT;
   }
   return w;
}

static u8 DspRead(void) {
   u8 v;
   if (ctl & CTL_HA1) {
      if (listening)
         polls++;
      return (u8)(ST_HWEF | (qlen ? ST_HREF : 0));
   }
   if (!(ctl & CTL_HA0))
      return (u8)Head();
   v = (u8)(Head() >> 8);
   if (qlen) {
      qhead = (qhead + 1) % QUEUE_SIZE;
      qlen--;
   }
   return v;
}

static u8 RegRead(u8 reg) {
   if (reg == 7) {
      if (!(ctl & CTL_NCS_DSP))
         return DspRead();
      if (!(ctl & CTL_NCS_AUX))
         return aux[aux_addr % AUX_REGS];
      return 0xFF;
   }
   return regs[reg & 7];
}

static void RegWrite(u8 reg, u8 v) {
   regs[reg & 7] = v;
   if (reg == 3) {
      ctl = v;
   } else if (reg == 7) {
      if (!(ctl & CTL_NCS_DSP) && !(ctl & CTL_HA1)) {
         if (ctl & CTL_HA0)
            HostWrite((u16)((v << 8) | dsp_lo));
         else
            dsp_lo = v;
      } else if (!(ctl & CTL_NCS_AUX)) {
         if (ctl & CTL_AUX_A0)
            aux[aux_addr % AUX_REGS] = v;
         else
            aux_addr = v;
      }
   }
}

void OnseiSerialTx(int channel, u8 data) {
   if (channel == 1) {
      txd2 = data;
      return;
   }
   if (data & 0x80)
      PerIogaSerialReceive(1, RegRead(data & 7));
   else
      RegWrite(data & 7, txd2);
}

void OnseiEnable(int on) {
   static int plugged = 0;
   if (on) {
      const char *e = getenv("KRONOS_ONSEI_ANSWER");
      test_answer = (e != NULL && e[0] != 0) ? atoi(e) : -1;
      OnseiReset();
      PerIogaSerialSetPeer(0, OnseiSerialTx);
      PerIogaSerialSetPeer(1, OnseiSerialTx);
      PerIogaSerialSetResetHook(OnseiReset);
      plugged = 1;
   } else if (plugged) {
      PerIogaSerialSetPeer(0, NULL);
      PerIogaSerialSetPeer(1, NULL);
      PerIogaSerialSetResetHook(NULL);
      plugged = 0;
   }
}
