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

/*! \file commfzone.c
    \brief Coin / medal I/O sub-board of Fantasy Zone (medal game, fanzonem).

    No documentation of this board exists (neither in the workspace nor on
    the web: MAME's stv.cpp only notes that fanzonem "will throw a Door Open
    due of missing sub-board comms" and that the game "require SH2's SCI
    serial port emulated, to communicate with coin/medal-related I/O
    board"). The protocol below is read in the code of the game ROM (cart
    offset + 06003000h = WORK RAM-H address). Nothing here was checked on
    the real board.

    Link (sci.c): master SH-2 SCI, asynchronous, 8 bits, no parity, 1 stop
    bit, SMR = 00h, BRR = 0Ah, SCR = 70h (RIE, TE, RE), internal clock.

    Frame (both directions):
        F0  d0 .. dn-1  sum  F1
    sum = (d0 + .. + dn-1) & 7Fh. Every byte inside the frame is < F0.
    The game sends 9 data bytes (frame built at 06009148); the board also
    9: the receiver (0600935C - 060093D8) stores F0 at 060562E0, the 9 data
    bytes after it and the sum as the 11th byte, checks the sum of the 9
    data bytes, then copies the 12 bytes to 060562C8. Data byte n is at
    060562C9 + n. (A frame with 10 data bytes only passes by chance, when
    all of them are zero: the game answers FF.)
    The game's receiver (0600935C) counts 11 bytes after F0 (F0, 9 data, sum)
    and checks the sum on the 11th: the closing F1 is never tested (it is
    ignored when it arrives with no frame open).
    Single bytes outside a frame: F2 = frame received, FF = frame refused.

    The game waits for a frame from the board (state 2 of the machine at
    06009218, 180 frames timer set at 06009170); if none arrives it shows
    ERROR 305 (code 131h, call at 060093FC). It also shows it after 3
    refused frames (06009308).
    Data byte 0 (060562C9, function 06009068) is the mode wanted by the
    board: while it is 0 the game stays in mode 0 and restarts it for ever
    (black screen, 0600A308 clears the VRAM); 1 puts the game in mode 1
    (06004062), the TEST MENU, and EXIT brings it back there; 2 shows an
    error whose code is data byte 3. 03 is the default: the attract demo
    runs (with PORT-B door bits low, see peripheral.c) and the game then
    repeats it in its own frames. Data byte 1 (060562CA) has bits 40h and 20h tested
    (06008D66, 06008D74, 06009632), data byte 2 (060562CB) 1Fh, 7 and bit
    40h (06008D82, near the DOOR OPEN code 0600A26E). The rest is not
    decoded yet. The game sends 02 01 00 00 00 03 04 00 NN, NN a counter
    (7 bits) that goes up by one for each frame, about every 16 frames.

    Boss sequence (screen 06056420 = 2, 0600CADC), read in the ROM and
    checked in game: the board has a part in it, see "Boss sequence" below.
    Data byte 0 of the game frames is then the phase of the sequence + 19
    (06008C22), data byte 1 bits 4:0 an index: the data of index 15 are the
    damage done to the boss since the last such frame (BCD, 0600CAB0). A
    frame of the board with type 12 in data byte 1 bits 4:0 carries in data
    bytes 3-6 the BCD damage of the four stations (0600C898); 0600C9CA adds
    them and compares the sum with 12, 24 ... 84, 99.

    Data byte 7 (060562D0) bit 10h (06008D90): while it is 0 and 9 targets
    are destroyed, 0600A042 forbids the random pick of sequence 7 (06054955),
    which leads to the 10th one: the boss never comes. The same bit is also
    tested by 0600DD22 (role not established), so it is only set from 9
    destroyed targets on. When the real board sets it is not known.

    What this device does (hypothesis, to be confirmed):
      - a status frame (9 data bytes) as soon as the console resets (the receiver of the
        SCI is off until the game turns it on, the bytes wait),
      - for every valid frame of the game: F2, then a status frame,
      - for FF (refused): the last status frame again.

    Settings (environment variables, read once):
      KRONOS_FZ_STATUS=<hex>   the 9 status bytes, 18 hex digits
                               (default 030000000000000000: mode 3, the
                               game runs), every byte is masked with 7Fh
      KRONOS_FZ_IDLE=<n>       status frame when nothing was exchanged with
                               the game for n frames (default 60, 0 = never)
      KRONOS_FZ_PERIOD=<n>     > 0: sends the status frame again every n
                               times the SCI asks for a byte while the line
                               is idle (default 0 = never)
      KRONOS_FZ_COIN=0         turns off the coin injection, on by default (HYPOTHESIS, to be checked in
                               game): each host COIN 1 / COIN 2 press is
                               counted (peripheral.c, PerTakeCoinPresses())
                               and put, capped at 7, in bits 2:0 of data
                               byte 2 of the next status frame only (the
                               game credits it through 0600D28A, +1 credit
                               per pulse, max 99). A refused frame (FF) is
                               sent again with the same pulses; the pulses
                               are lost if the game never answers.
                               Sensors (data byte 7, bits 3:0) are not
                               simulated: set them with KRONOS_FZ_STATUS.
*/

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "commfzone.h"
#include "yabause.h"
#include "peripheral.h"
#include "memory.h"

/* defined in peripheral.c (repeated here so a local peripheral.h without it still builds cleanly) */
u32 PerTakeCoinPresses(int index);

#define FZ_STATUS_LEN   9
#define FZ_TXQ_SIZE     512
#define FZ_RXF_SIZE     64
#define FZ_STATE_VERSION 2
#define FZ_BOSS_STATE   17       /* phase, frames, damage, frames over, verdict */

#define FZ_START 0xF0
#define FZ_END   0xF1
#define FZ_ACK   0xF2
#define FZ_NAK   0xFF

static u8  fz_txq[FZ_TXQ_SIZE];   /* bytes to the game */
static u32 fz_txn, fz_txi;
static u8  fz_rx[FZ_RXF_SIZE];    /* frame being received from the game */
static u32 fz_rxn;
static int fz_inframe;
static u8  fz_status[FZ_STATUS_LEN] = { 0x03 }; /* 03: game mode, tested (01 = test menu, 00 = restart loop, 02 = error) */
static u32 fz_period, fz_idle;
static int fz_coin;              /* KRONOS_FZ_COIN */
static u32 fz_pulses;            /* coin presses waiting for the next new frame */
static u8  fz_last[FZ_STATUS_LEN]; /* data of the last frame sent (resent on FF) */
static u32 fz_idle_frames = 60;  /* KRONOS_FZ_IDLE */
static u32 fz_last_frame;        /* frame of the last exchange with the game */
static int fz_resync;            /* state just loaded: restart the idle timer */
static u32 fz_frames_in, fz_frames_out;

static int  fz_env_done;
static int  fz_plugged;

/* work RAM-H of the game */
#define FZ_SCREEN           0x56420   /* 1 = game, 2 = boss, 4 = attract */
#define FZ_LEVEL            0x54966   /* 0 = round 1 */
#define FZ_BOSS_PHASE       0x563F4
#define FZ_BOSS_TIME        0x563F6   /* frames left in the fight, 2400 = 40 s */

/* ===== Boss sequence =====
 * The game reports its phase and waits for a code of the board in data byte 0;
 * the usual 03 aborts the sequence while the phase is 1 to 11. The codes are
 * read in 0600CADC. What the real board does with them is not known:
 *  - the boss is destroyed when the damage of this station (the only one
 *    emulated) reaches 100, the first value above the last step of the gauge
 *    (99). One byte holds 99, the last point goes to station 2;
 *  - 28 = victory (coins to collect with the lever), 29 = time is up: names
 *    given from what the game shows;
 *  - the coins are collected in phase 9 as long as the board repeats 28
 *    (0600CE78 leaves on any other code): the length is a choice, 10 s;
 *  - the end of the fight is taken from the countdown of the game;
 *  - after a victory the board asks for the next round (1 to 7, then 1: the
 *    tables of the ROM that depend on the round hold 7 entries). */
#define FZ_BOSS_REPLY       30       /* frames before an answer */
#define FZ_BOSS_COINS       600      /* frames of coin collection */
#define FZ_BOSS_ATTACK      240      /* frames of counterattack: a choice, long
                                        enough for the charge of round 1 and the
                                        explosion of the ship */
#define FZ_BOSS_GRACE       60       /* frames after the countdown, last reports */
#define FZ_BOSS_KILL        100
#define FZ_BOSS_ROUNDS      7
#define FZ_PROGRESS         0x5496C  /* targets destroyed, 10 = boss */
#define FZ_PROGRESS_GATE    9
#define FZ_BOSS_GATE        0x10     /* data byte 7: the 10th target may come */

static int fz_boss_phase = -1;       /* -1 = no boss sequence */
static u32 fz_boss_since;            /* frames in this phase */
static u32 fz_boss_damage;
static u32 fz_boss_over;             /* frames since the countdown ended */
static u8  fz_boss_verdict;          /* 0 = fighting, 28 or 29 */
static int fz_boss_gate;             /* data byte 7 bit 10h, set every frame */
static int fz_boss_code = -1;        /* data byte 0 to send, -1 = fz_status */

static u8 FzBcd(u32 v)
{
   return (u8)(((v / 10) << 4) | (v % 10));
}

/* Frame accepted from the game. */
static void FzBossReport(const u8 * d)
{
   u32 i, v = 0;
   if (fz_boss_phase != 8 || fz_boss_verdict != 0 || d[0] != 27 || (d[1] & 31) != 15)
      return;
   for (i = 3; i <= 6; i++)
      v = v * 100 + (d[i] >> 4) * 10 + (d[i] & 15);
   if (v < 1000)
      fz_boss_damage += v;
   if (fz_boss_damage > FZ_BOSS_KILL)
      fz_boss_damage = FZ_BOSS_KILL;
}

/* Boss part of a status frame. */
static void FzBossStatus(u8 * d)
{
   if (fz_boss_code < 0)
      return;
   d[0] = (u8)fz_boss_code;
   if (fz_boss_phase >= 8)
   {
      d[1] = 12;
      d[3] = FzBcd(fz_boss_damage > 99 ? 99 : fz_boss_damage);
      d[4] = (fz_boss_damage >= FZ_BOSS_KILL) ? 1 : 0;
      d[5] = d[6] = 0;
   }
}

static void FzBossReset(void)
{
   fz_boss_phase = -1;
   fz_boss_since = 0;
   fz_boss_damage = 0;
   fz_boss_over = 0;
   fz_boss_verdict = 0;
   fz_boss_code = -1;
}

/* Boss part of a status frame: the permission for the 10th target. */
static void FzBossGate(u8 * d)
{
   if (fz_boss_gate)
      d[7] |= FZ_BOSS_GATE;
}

/* Called once per frame, for fanzonem only. */
static void FzBossFrame(void)
{
   int p, late, code = 3;

   fz_boss_gate = T2ReadWord(HighWram, FZ_SCREEN) == 1
               && T2ReadByte(HighWram, FZ_PROGRESS) >= FZ_PROGRESS_GATE;
   if (T2ReadWord(HighWram, FZ_SCREEN) != 2)
   {
      FzBossReset();
      return;
   }
   p = T2ReadWord(HighWram, FZ_BOSS_PHASE);
   if (p != fz_boss_phase)
   {
      if (p == 8)
      {
         fz_boss_damage = 0;
         fz_boss_over = 0;
         fz_boss_verdict = 0;
      }
      if (p == 9)      /* victory: next round, bits 5:3 of data byte 2 */
      {
         const u32 next = (T2ReadWord(HighWram, FZ_LEVEL) + 1) % FZ_BOSS_ROUNDS;
         fz_status[2] = (u8)((fz_status[2] & ~0x38) | (next << 3));
      }
      fz_boss_phase = p;
      fz_boss_since = 0;
   }
   fz_boss_since++;
   late = fz_boss_since >= FZ_BOSS_REPLY;
   switch (p)
   {
   case 0:  code = 20; break;
   case 1:  code = late ? 25 : 20; break;
   case 6:  code = late ? 26 : 25; break;
   case 7:  code = late ? 27 : 26; break;
   case 8:
      if (fz_boss_verdict == 0)
      {
         if (fz_boss_damage >= FZ_BOSS_KILL)
         {
            if (late)
               fz_boss_verdict = 28;
         }
         else if (T2ReadWord(HighWram, FZ_BOSS_TIME) != 0)
            fz_boss_over = 0;
         else if (++fz_boss_over >= FZ_BOSS_GRACE)
            fz_boss_verdict = 29;
      }
      code = fz_boss_verdict ? fz_boss_verdict : 27;
      break;
   case 9:  code = (fz_boss_since >= FZ_BOSS_COINS) ? 31 : 28; break;
   case 10: code = (fz_boss_since >= FZ_BOSS_ATTACK) ? 31 : 29; break;
   case 12: code = late ? 3 : 31; break;
   default: code = 3; break;
   }
   fz_boss_code = code;
}

static int FzHex(char c)
{
   if (c >= '0' && c <= '9') return c - '0';
   if (c >= 'a' && c <= 'f') return c - 'a' + 10;
   if (c >= 'A' && c <= 'F') return c - 'A' + 10;
   return -1;
}

static void FzReadEnv(void)
{
   const char * v;
   if (fz_env_done)
      return;
   fz_env_done = 1;

   v = getenv("KRONOS_FZ_STATUS");
   if (v != NULL)
   {
      u32 i;
      for (i = 0; i < FZ_STATUS_LEN; i++)
      {
         const int h = FzHex(v[2 * i]);
         const int l = (h >= 0) ? FzHex(v[2 * i + 1]) : -1;
         if (h < 0 || l < 0)
            break;
         fz_status[i] = (u8)(((h << 4) | l) & 0x7F);
      }
   }
   /* Coin injection is on by default: the game checks the serial coin pulses
      against the coin sensor / shot counts (ERROR 311 TOO LOW CHACKER IN when
      sensors fire without pulses). KRONOS_FZ_COIN=0 turns it off. */
   fz_coin = 1;
   v = getenv("KRONOS_FZ_COIN");
   if (v != NULL && v[0] != 0 && atoi(v) <= 0)
      fz_coin = 0;
   v = getenv("KRONOS_FZ_PERIOD");
   if (v != NULL && atoi(v) > 0)
      fz_period = (u32)atoi(v);
   v = getenv("KRONOS_FZ_IDLE");
   if (v != NULL && v[0] != 0)
      fz_idle_frames = (u32)atoi(v);
}

static void FzPush(u8 b)
{
   if (fz_txn < FZ_TXQ_SIZE)
      fz_txq[fz_txn++] = b;
}

/* Frame from the 9 data bytes in fz_last. */
static void FzPushLast(void)
{
   u32 i;
   u32 sum = 0;
   FzPush(FZ_START);
   for (i = 0; i < FZ_STATUS_LEN; i++)
   {
      FzPush(fz_last[i]);
      sum += fz_last[i];
   }
   FzPush((u8)(sum & 0x7F));
   FzPush(FZ_END);
   fz_frames_out++;
   fz_last_frame = yabsys.frame_count;
}

/* New status frame: the base status, plus the coin pulses (KRONOS_FZ_COIN). */
static void FzPushStatus(void)
{
   memcpy(fz_last, fz_status, FZ_STATUS_LEN);
   FzBossStatus(fz_last);
   FzBossGate(fz_last);
   if (fz_coin)
   {
      u32 n;
      fz_pulses += PerTakeCoinPresses(0) + PerTakeCoinPresses(1);
      n = (fz_pulses > 7) ? 7 : fz_pulses;
      if (n != 0)
      {
         fz_last[2] = (u8)((fz_last[2] & ~0x07) | n);
         fz_pulses -= n;
      }
   }
   FzPushLast();
}

static void FzReset(void)
{
   FzReadEnv();
   fz_txn = fz_txi = 0;
   fz_rxn = 0;
   fz_inframe = 0;
   fz_idle = 0;
   fz_resync = 0;
   fz_pulses = 0;
   FzBossReset();
   fz_boss_gate = 0;
   memcpy(fz_last, fz_status, FZ_STATUS_LEN);
   fz_frames_in = fz_frames_out = 0;
   fz_last_frame = yabsys.frame_count;
   FzPushStatus();
}

/* One character shifted out by the game. */
static void FzTransmit(int cpu, u8 data, int sync)
{
   (void)cpu;
   (void)sync;

   fz_last_frame = yabsys.frame_count;
   if (data == FZ_START)
   {
      fz_inframe = 1;
      fz_rxn = 0;
      return;
   }

   if (data == FZ_END && fz_inframe)
   {
      u32 i, sum = 0;
      int ok;

      fz_inframe = 0;
      /* The game always builds 9 data bytes + the sum (frame builder at
         06009148, count 9 in r6): anything else is refused. */
      ok = (fz_rxn == FZ_STATUS_LEN + 1);
      if (ok)
      {
         for (i = 0; i < FZ_STATUS_LEN; i++)
            sum += fz_rx[i];
         ok = ((sum & 0x7F) == (u32)(fz_rx[FZ_STATUS_LEN] & 0x7F));
      }
      fz_frames_in++;

      if (ok)
      {
         FzBossReport(fz_rx);
         FzPush(FZ_ACK);
         FzPushStatus();
      }
      else
         FzPush(FZ_NAK);
      return;
   }

   if (fz_inframe)
   {
      if (data >= FZ_START)
      {
         /* a control byte in the middle of a frame: frame lost */
         fz_inframe = 0;
      }
      else if (fz_rxn < FZ_RXF_SIZE)
         fz_rx[fz_rxn++] = data;
      return;
   }

   /* FF: frame refused, send the last one again. F2 (accepted) and stray bytes are ignored. */
   if (data == FZ_NAK)
      FzPushLast();
}

/* Next character for the game, 1 = there is one. */
static int FzReceive(int cpu, u8 * data, int sync)
{
   (void)cpu;
   (void)sync;

   if (fz_txi < fz_txn)
   {
      *data = fz_txq[fz_txi++];
      if (fz_txi == fz_txn)
         fz_txi = fz_txn = 0;
      fz_idle = 0;
      return 1;
   }

   /* The game starts its communication again by itself (leaving the test
      menu, errors...): its 180 frames timer waits for a frame of the board
      (06009170, state 2), the board has to speak first. If nothing was
      exchanged for fz_idle_frames frames and the game is not in the middle
      of a frame, a status frame is sent. In normal operation the game sends
      one every 16 frames, so this never happens. */
   if (fz_idle_frames != 0 && !fz_inframe)
   {
      const u32 now = yabsys.frame_count;
      if (fz_resync)
      {
         /* a state was loaded: yabsys.frame_count may be restored after
            this device, so the timer restarts here, not in FzLoadState */
         fz_resync = 0;
         fz_last_frame = now;
      }
      else if (now < fz_last_frame)
         fz_last_frame = now;
      else if (now - fz_last_frame >= fz_idle_frames)
      {
         FzPushStatus();
         *data = fz_txq[fz_txi++];
         return 1;
      }
   }

   if (fz_period != 0 && ++fz_idle >= fz_period)
   {
      fz_idle = 0;
      FzPushStatus();
      *data = fz_txq[fz_txi++];
      return 1;
   }
   return 0;
}

/* The game drives the SCI clock itself (SCR = 70h, CKE = 0). */
static u32 FzExternalBitCycles(int cpu)
{
   (void)cpu;
   return 0;
}

static void FzSaveState(void ** stream)
{
   u8 v = FZ_STATE_VERSION;
   u32 n;
   MemStateWrite((void *)&v, 1, 1, stream);
   MemStateWrite((void *)fz_status, 1, FZ_STATUS_LEN, stream);
   n = fz_txn - fz_txi;
   MemStateWrite((void *)&n, sizeof(n), 1, stream);
   if (n)
      MemStateWrite((void *)(fz_txq + fz_txi), 1, n, stream);
   {
      u8 b[FZ_BOSS_STATE];
      const u32 w[4] = { (u32)fz_boss_phase, fz_boss_since, fz_boss_damage, fz_boss_over };
      memcpy(b, w, sizeof(w));
      b[16] = fz_boss_verdict;
      MemStateWrite((void *)b, 1, FZ_BOSS_STATE, stream);
   }
}

static int FzLoadState(const u8 * data, u32 size)
{
   u32 n;
   if (data == NULL || size < 1 + FZ_STATUS_LEN + sizeof(n) || data[0] < 1 || data[0] > FZ_STATE_VERSION)
      return -1;
   memcpy(&n, data + 1 + FZ_STATUS_LEN, sizeof(n));
   if (n > FZ_TXQ_SIZE || size < 1 + FZ_STATUS_LEN + sizeof(n) + n)
      return -1;
   if (data[0] >= 2 && size < 1 + FZ_STATUS_LEN + sizeof(n) + n + FZ_BOSS_STATE)
      return -1;
   FzBossReset();               /* version 1: no boss data */
   if (data[0] >= 2)
   {
      const u8 * b = data + 1 + FZ_STATUS_LEN + sizeof(n) + n;
      u32 w[4];
      memcpy(w, b, sizeof(w));
      fz_boss_phase = (int)w[0];
      fz_boss_since = w[1];
      fz_boss_damage = w[2];
      fz_boss_over = w[3];
      fz_boss_verdict = b[16];
   }
   memcpy(fz_status, data + 1, FZ_STATUS_LEN);
   memcpy(fz_last, fz_status, FZ_STATUS_LEN);
   fz_pulses = 0;
   memcpy(fz_txq, data + 1 + FZ_STATUS_LEN + sizeof(n), n);
   fz_txi = 0;
   fz_txn = n;
   fz_rxn = 0;
   fz_inframe = 0;
   fz_idle = 0;
   fz_resync = 1;
   return 0;
}

static CommPortDevice FzoneDevice = {
   "Fantasy Zone medal game I/O sub-board",
   FzReset,
   FzTransmit,
   FzReceive,
   FzExternalBitCycles,
   FzSaveState,
   FzLoadState
};

CommPortDevice * FzoneGetDevice(void)
{
   return &FzoneDevice;
}

void FzoneEnable(int on)
{
   if (on)
   {
      fz_plugged = 1;
      SCISetCommPortDevice(&FzoneDevice);
   }
   else if (fz_plugged || SCIGetCommPortDevice() == &FzoneDevice)
   {
      fz_plugged = 0;
      if (SCIGetCommPortDevice() == &FzoneDevice)
         SCISetCommPortDevice(NULL);
   }
}

/* ===== Round music: an addition, NOT emulation =====
 * The game shows a title ("PROME", "HOT SNOW"...) for a round, but the code
 * analysed so far only asks for BGM 0-C from the SOUND TEST. This plays one BGM
 * per round (level word 06054966, from the card) by dropping commands in the
 * game's own sound queue (0605610C: +1 write index, +4 32 longwords). It starts
 * on the first shot and stops in the shop and in the attract. The list is one
 * of the two 8-BGM lists found in the game ROM (06042268 has BGM A for round 5,
 * 060422A8 has BGM 9); their use by the game is not established. */
#define FZ_SOUND_QUEUE      0x5610C
#define FZ_STEP             0x56422
#define FZ_PLAYED_FLAG      0x56298
#define FZ_IDLE_TIMER       0x564F8
#define FZ_FADE_FRAMES      150
#define FZ_CMD_INIT         0xA00001FF
#define FZ_CMD_STOP         0xA0031EFF
#define FZ_CMD_SHOP_IN      0xA01133FF
#define FZ_CMD_SHOP_OUT     0xA01134FF
#define FZ_CMD_SHOT         0xA01101FF
#define FZ_CMD_SHOT_UPGRADE 0xA01102FF
#define FZ_CMD_BGM(n)       (0xA01000FF | ((u32)(n) << 8))

static const u8 fz_round_bgm[7] = { 0x0, 0x6, 0x7, 0x8, 0xA, 0xB, 0xC };

static void FzQueueSound(u32 cmd)
{
   const u8 w = T2ReadByte(HighWram, FZ_SOUND_QUEUE + 1) & 31;
   T2WriteLong(HighWram, FZ_SOUND_QUEUE + 4 + w * 4, cmd);
   T2WriteByte(HighWram, FZ_SOUND_QUEUE + 1, (w + 1) & 31);
}

/* Start 1 leaves the attract: an addition, NOT emulation.
   Called once per frame, for fanzonem only. */
void FzSkipAttractFrame(int start)
{
   static int prev;
   const int edge = start && !prev;
   prev = start;
   if (!edge || T2ReadWord(HighWram, FZ_SCREEN) != 4)
      return;
   T2WriteWord(HighWram, FZ_IDLE_TIMER, 7200);  /* inactivity timer, 2 minutes */
   T2WriteWord(HighWram, FZ_PLAYED_FLAG, 1);
   T2WriteWord(HighWram, FZ_STEP, 18);          /* last attract step: back to the game */
}

#define FZ_ERROR            0x54A02  /* code of the error on screen (06004BEE) */
#define FZ_ERR_ROMCHANGE    10       /* ROM HAS CHANGED */

/* Addition, not emulation: with no saved memory the game finds no ROM id in
   it (060042C0), shows error 10 and waits for a button before it initialises
   the memory and reboots (060058DA). Dismiss that error, and only that one. */
static void FzFirstBootFrame(void)
{
   if (HighWram != NULL && T2ReadWord(HighWram, FZ_ERROR) == FZ_ERR_ROMCHANGE)
      T2WriteWord(HighWram, FZ_ERROR, 0);
}

/* Called once per frame, for fanzonem only. */
void FzLevelMusicFrame(void)
{
   static u32 wait;
   static int armed, inshop, playing = -1;      /* -1 = silent */
   static u8 seen;
   const u8 wr = T2ReadByte(HighWram, FZ_SOUND_QUEUE + 1) & 31;
   const u16 level = T2ReadWord(HighWram, FZ_LEVEL);
   const int attract = T2ReadWord(HighWram, FZ_SCREEN) == 4;
   int shop_entered = 0, want = -1;

   FzFirstBootFrame();
   FzBossFrame();

   while (seen != wr)
   {
      const u32 cmd = T2ReadLong(HighWram, FZ_SOUND_QUEUE + 4 + seen * 4);
      seen = (u8)((seen + 1) & 31);
      if (cmd == FZ_CMD_INIT)
      {
         armed = inshop = 0;
         playing = -1;
         wait = 0;
      }
      else if (cmd == FZ_CMD_SHOP_IN && !inshop)
         inshop = shop_entered = 1;
      else if (cmd == FZ_CMD_SHOP_OUT)
         inshop = 0;
      else if (cmd == FZ_CMD_SHOT || cmd == FZ_CMD_SHOT_UPGRADE)
         armed = 1;
   }
   if (attract)
      armed = inshop = 0;
   if (wait > 0)
      wait--;                                   /* previous BGM fading out */

   if (armed && !inshop && level < 7)
      want = fz_round_bgm[level];

   if (want != playing)
   {
      if (playing >= 0)
      {
         FzQueueSound(FZ_CMD_STOP);
         if (shop_entered)
            FzQueueSound(FZ_CMD_SHOP_IN);       /* in case the stop cut it */
         playing = -1;
         wait = FZ_FADE_FRAMES;
      }
      else if (wait == 0)
      {
         FzQueueSound(FZ_CMD_BGM(want));
         playing = want;
      }
   }
   seen = (u8)(T2ReadByte(HighWram, FZ_SOUND_QUEUE + 1) & 31);
}
