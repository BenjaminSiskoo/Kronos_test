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

/*! \file commsatyatter.c
    \brief Satellite station of Yatterman Plus (yattrmnp) on the SCI.

    No Sega document of this cabinet exists in the workspace. The protocol
    below was read in the code of the game (dump of the high work RAM,
    addresses of that copy) and checked against traces of the real game
    running on Kronos:

    - Poll (main -> station): F0 b1 b2 b3 b4 b5 b6 b7 sum F1, b3 = station
      (00..0F), b2 = 03..07, b1 = game phase. The game sends the next poll
      only when it got the complete answer (06015B62 / 06015A34).
    - Answer (station -> main): F0 b1..b7 sum F2, sum = (b1+..+b7) & 7F.
      Dispatcher 060157D8: it first switches on b2, then on b1 (jump table
      060158C8):
        b2 = 02  b4..b7 = BCD mission parameters (0600FED8):
                   b4 time limit in seconds        -> [06074440] -> [060508E0]
                   b5 medals to put in the safe    -> [0607443C] -> [060508DC]
                   b6 reward in medals ("gohoubi") -> [06074448]
                   b7 not used by the mission screen
        b1 = 00..02, 04 (main start), 07 (start, [06074430] = 1),
             08 / 09 (seat, [06074438] = 0 / 1 = mission type),
             0A..0E ([0607444C] = 1, [06074450] = 0), 0B ([0607444C] =
             [06074450] = 1: mission accepted), 10, 11 (arm the coin,
             [060747B0] = 0 and [0607446C] = 1: step type 4 of a scenario),
             12 (jackpot award, amount in BCD in b4..b7, needs [060747B0] = 0:
             adds 1 to the JACKPOT soft meter and the amount to TOTAL OUT,
             sets [06074468]: step type 5 of a scenario), 13.
        any other b1 (we send 03): no effect.
    - The cartoon scenarios of mode 7 wait for these two messages: step types
      in the table 06042ECC + scenario * 0x6C + step * 4 (scenarios 0..13).
      They are sent only while the game waits for them. A coin key sends
      nothing: sent on a coin, 11 + 12 counted a jackpot at every press
      (checked on the soft meters). The real jackpot amount is unknown: 1.
    - Mission of type 1 (09): when the medal counter [060508DC] reaches 0
      the game sends the out-of-band poll F0 08 00 <station> .. (b2 = 0,
      06015EFC) and waits for [0607444C] != 0 and [06074450] == 1
      (060065FC..06006618). The station answers b1 = 0B.
      A mission that times out sends nothing: the game ends it by itself.
    - "WAITING FOR MAIN START": the game waits for [0607445C] != 0 while its
      sequencer [06050834] is 3 (06016262); the b1 = 04 answer sets it.

    The medals themselves are not RS-422: the safe sensor S3 is PORT-B bit 0
    of the I/O gate array (peripheral.c, MEDAL key).

    Mission parameters: 30 s, 3 medals, reward 5. The game takes them from
    the satellite; the real barème is unknown. KRONOS_YATTER_MISSION=
    "seconds,medals,reward" (decimal) overrides them.
*/

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "commsatyatter.h"
#include "sh2core.h"
#include "core.h"
#include "yabause.h"
#include "memory.h"
#include "osdcore.h"
#include "scu.h"

extern yabsys_struct yabsys;

#define YS_FIFO 64
#define YS_MISSION_DELAY 300  /* frames between the start event and the seat/mission event */
/* while the game waits for MAIN START, the reply is repeated every YS_MAINSTART_PERIOD polls
   (was 100: a reply lost after a soft reboot left the game on "WAITING FOR MAIN START") */
#define YS_MAINSTART_PERIOD 5
#define YS_MAINSTART_ADDR 0x06050834 /* game sequencer, 3 = waiting for MAIN START */
#define YS_MODE_ADDR 0x060743D8      /* game mode: 6 = mission */
#define YS_STEP_ADDR  0x06074358 /* scenario step */
#define YS_SCEN_ADDR  0x0607435C /* scenario number */
#define YS_SCSTATE_ADDR 0x060743DC /* 3 = scenario interpreter running */
#define YS_STEPTYPE_TABLE 0x06042ECC
#define YS_SCEN_COUNT 14
#define YS_STEP_COUNT 27
#define YS_JP_RESEND 30       /* polls before an unanswered 11 / 12 is sent again */
#define YS_STATE_VERSION 1

static u8  ys_fifo[YS_FIFO];
static int ys_head, ys_tail;
static u8  ys_rx[16];
static int ys_n, ys_in;

static int ys_start_pending;
static int ys_jp_key = -1, ys_jp_wait; /* scenario step already answered (not saved) */
static int ys_mainstart_wait;
static int ys_mission_pending;
static u32 ys_mission_at;
static int ys_end_pending;

static int ys_param_sec = 30, ys_param_medals = 3, ys_param_reward = 5;
static int ys_cfg_done = 0;

static u8 YsBcd(int v)
{
   if (v < 0) v = 0;
   if (v > 99) v = 99;
   return (u8)(((v / 10) << 4) | (v % 10));
}

static void YsConfig(void)
{
   const char * e;
   int a, b, c;
   if (ys_cfg_done) return;
   ys_cfg_done = 1;
   e = getenv("KRONOS_YATTER_MISSION");
   if (e != NULL && sscanf(e, "%d,%d,%d", &a, &b, &c) == 3)
   {
      ys_param_sec = a; ys_param_medals = b; ys_param_reward = c;
   }
}

static void YsPush(u8 b)
{
   int n = (ys_tail + 1) % YS_FIFO;
   if (n != ys_head) { ys_fifo[ys_tail] = b; ys_tail = n; }
}

static void YsReset(void)
{
   YsConfig();
   ys_head = ys_tail = 0;
   ys_n = ys_in = 0;
   ys_start_pending = 0;
   ys_jp_key = -1; ys_jp_wait = 0;
   ys_mainstart_wait = 0;
   ys_mission_pending = 0;
   ys_mission_at = 0;
   ys_end_pending = 0;
}

/* Coin keys: nothing goes on the serial link (see the header). The medals of
   the cabinet are I/O sensors (peripheral.c). */
void YatterSatCoin(void)
{
}

void YatterSatStart(void)
{
   if (ys_start_pending < 9) ys_start_pending++;
}

static int YsIsYattrmnp(void);

/* Message the running scenario is waiting for: 0x11, 0x12 or 0 (none). */
static u8 YsScenarioWait(void)
{
   u32 scen, step, type;
   int key;
   u8 msg;

   if (MSH2 == NULL || HighWram == NULL || !YsIsYattrmnp() ||
       SH2MappedMemoryReadLong(MSH2, YS_MODE_ADDR) != 7 ||
       SH2MappedMemoryReadLong(MSH2, YS_SCSTATE_ADDR) != 3)
   {
      ys_jp_key = -1;
      return 0;
   }
   scen = SH2MappedMemoryReadLong(MSH2, YS_SCEN_ADDR);
   step = SH2MappedMemoryReadLong(MSH2, YS_STEP_ADDR);
   if (scen >= YS_SCEN_COUNT || step >= YS_STEP_COUNT) return 0;
   type = SH2MappedMemoryReadLong(MSH2, YS_STEPTYPE_TABLE + scen * 0x6C + step * 4);
   if (type == 4) msg = 0x11;
   else if (type == 5) msg = 0x12;
   else { ys_jp_key = -1; return 0; }

   key = (int)(scen * YS_STEP_COUNT + step);
   if (key == ys_jp_key && ++ys_jp_wait < YS_JP_RESEND) return 0;
   ys_jp_key = key;
   ys_jp_wait = 0;
   return msg;
}

/* One complete poll received: build and queue the answer. */
static void YsReply(void)
{
   u8 f[9];
   int i, sum = 0;
   const u32 frame = (u32)yabsys.frame_count;


   f[0] = 0xF0;
   f[1] = 0x03; f[2] = 0x00; f[3] = ys_rx[3]; f[4] = f[5] = f[6] = f[7] = 0;

   /* A mission (game mode 6) is running: START / seat events must not restart it. */
   if (MSH2 != NULL && HighWram != NULL && SH2MappedMemoryReadLong(MSH2, YS_MODE_ADDR) == 6)
   {
      if (ys_start_pending || ys_mission_pending)
      {
         ys_start_pending = 0;
         ys_mission_pending = 0;
      }
   }

   /* out-of-band poll "mission done" (type 1): F0 08 00 .. */
   if (ys_rx[1] == 0x08 && ys_rx[2] == 0x00)
   {
      ys_end_pending = 1;
   }

   if (MSH2 != NULL && HighWram != NULL &&
       SH2MappedMemoryReadLong(MSH2, YS_MAINSTART_ADDR) == 3)
   {
      if (ys_mainstart_wait == 0)
      {
         f[1] = 0x04;
      }
      if (++ys_mainstart_wait >= YS_MAINSTART_PERIOD) ys_mainstart_wait = 0;
   }
   else
      ys_mainstart_wait = 0;

   if (f[1] == 0x03)
   {
      if (ys_end_pending)
      {
         f[1] = 0x0B; ys_end_pending = 0;
      }
      else if (ys_mission_pending && (s32)(frame - ys_mission_at) >= 0)
      {
         f[1] = 0x09; f[2] = 0x02;
         f[4] = YsBcd(ys_param_sec); f[5] = YsBcd(ys_param_medals); f[6] = YsBcd(ys_param_reward); f[7] = 0;
         ys_mission_pending = 0;
      }
      else if (ys_start_pending > 0)
      {
         f[1] = 0x07; ys_start_pending--;
         ys_mission_pending = 1; ys_mission_at = frame + YS_MISSION_DELAY;
      }
      else
      {
         const u8 msg = YsScenarioWait();
         if (msg == 0x11)
            f[1] = 0x11;
         else if (msg == 0x12)
         {
            f[1] = 0x12; f[2] = 0x01; f[7] = 0x01;
         }
      }
   }

   for (i = 1; i <= 7; i++) sum += f[i];
   f[8] = (u8)(sum & 0x7F);
   for (i = 0; i < 9; i++) YsPush(f[i]);
   YsPush(0xF2);
}

/* ---- Skip the FMV (cartoon scenes of mode 7) : Qt action F8 (UIYabause.cpp) ----------------------------------
   Found in the game code (Work RAM-H dump) :
     mode 7 = handler 06014444, which calls SCENARIO_EXEC (060124F8) every frame; a return value of 2 means "scenario
     finished" and the game switches to the next mode by itself.
     SCENARIO_EXEC is a state machine [060743DC] 0..3; state 3 is a byte-code interpreter. Step [06074358] (0..27) is read
     from the table at 060425D4 + scenario*112 ([0607435C], 0..13); step counters [0607434C] [06074350] [06074354].
     Scenarios 0..13: step 25 starts the last scene of the scenario (with its music), step 27 is END (clears VDP2 VRAM,
     returns 2). Scenarios 14 and 15 use another table and are not skipped.
   The skip writes step 27 and clears the counters; the game then ends the FMV and switches mode by itself.
   It waits for the credit [060743FC] to be counted (credit 0 at the skip made the game fall back to mode 0), 900 frames
   at most. The request is ignored when the running game is not Yatterman Plus (yattrmnp): the code of the game is
   recognised in Work RAM-H (SET_MODE 06013CA0, mode 7 handler 06014444, SCENARIO_EXEC 060124F8, S loader 06016442). */
#define YS_SKIP_STEP_END 27
#define YS_SKIP_CREDIT_WAIT 900

static volatile int ys_skip_request = 0;

static int YsIsYattrmnp(void)
{
   static int known = 0;
   if (known) return 1;
   if (HighWram == NULL) return 0;
   if (T2ReadLong(HighWram, 0x13CA0) == 0x4F227FFCu && T2ReadLong(HighWram, 0x13CA4) == 0xD3372F42u &&
       T2ReadLong(HighWram, 0x14444) == 0xD219D11Au && T2ReadLong(HighWram, 0x14448) == 0x410B6422u &&
       T2ReadLong(HighWram, 0x124F8) == 0x2FE62FD6u && T2ReadLong(HighWram, 0x124FC) == 0x2FC62FB6u &&
       /* S loader 06016442: T2ReadLong aligns the address on 4 bytes, so aligned words are compared */
       T2ReadLong(HighWram, 0x16440) == 0x0009E500u && T2ReadLong(HighWram, 0x16444) == 0x970FD30Du &&
       T2ReadLong(HighWram, 0x16448) == 0x66327401u)
      known = 1;
   return known;
}

int YatterSatIsGame(void)
{
   return YsIsYattrmnp();
}

void YatterSkipFmvRequest(void)
{
   if (!YsIsYattrmnp()) return;   /* another game: nothing happens */
   ys_skip_request = 1;
}

static void YsSkipFmv(u32 frame)
{
   static u32 wait_since = 0;
   if (!ys_skip_request) return;
   if (HighWram == NULL || !YsIsYattrmnp()) { ys_skip_request = 0; return; }
   if (T2ReadLong(HighWram, 0x743D8) != 7) { ys_skip_request = 0; wait_since = 0; return; }  /* not in mode 7 */
   if (T2ReadLong(HighWram, 0x743DC) != 3) return;                   /* interpreter not running yet */
   if (T2ReadLong(HighWram, 0x7435C) >= 14) { ys_skip_request = 0; return; } /* scenarios 14, 15 : other table */
   if (T2ReadLong(HighWram, 0x74358) >= YS_SKIP_STEP_END) { ys_skip_request = 0; return; }
   if (T2ReadLong(HighWram, 0x743FC) == 0)                           /* credit not counted yet */
   {
      if (wait_since == 0) wait_since = frame;
      if ((frame - wait_since) < YS_SKIP_CREDIT_WAIT) return;
   }
   wait_since = 0;
   T2WriteLong(HighWram, 0x74358, YS_SKIP_STEP_END);
   T2WriteLong(HighWram, 0x7434C, 0);
   T2WriteLong(HighWram, 0x74350, 0);
   T2WriteLong(HighWram, 0x74354, 0);
   ys_skip_request = 0;
}

/* Called once per frame by the input code (PerInputFrameUpdate). */
void YatterSatFrame(void)
{
   YsSkipFmv((u32)yabsys.frame_count);
}

static void YsTransmit(int cpu, u8 data, int sync)
{
   (void)cpu; (void)sync;
   if (data == 0xF0) { ys_n = 0; ys_in = 1; ys_rx[ys_n++] = data; return; }
   if (!ys_in) return; /* F2 / FF acknowledges of the game */
   if (data == 0xF1)
   {
      ys_in = 0;
      if (ys_n == 9) YsReply();
      return;
   }
   if (data > 0xEF) { ys_in = 0; return; }
   if (ys_n < (int)sizeof(ys_rx)) ys_rx[ys_n++] = data;
}

static int YsReceive(int cpu, u8 * data, int sync)
{
   (void)cpu; (void)sync;
   if (ys_head == ys_tail) { *data = 0xFF; return 0; }
   *data = ys_fifo[ys_head];
   ys_head = (ys_head + 1) % YS_FIFO;
   return 1;
}

static u32 YsExternalBitCycles(int cpu) { (void)cpu; return 0; }

//////////////////////////////////////////////////////////////////////////////
// Save states. Format (version 1): u8 version, s32 coin_pending, start_pending,
// coin_stage, mainstart_wait, mission_pending, end_pending, s32 mission delay
// (frames left, 0 if none), s32 head, tail, n, in, u8 fifo[64], u8 rx[16].
//////////////////////////////////////////////////////////////////////////////

static void YsW8(void ** stream, u8 v) { MemStateWrite((void *)&v, 1, 1, stream); }
static void YsW32(void ** stream, s32 v) { MemStateWrite((void *)&v, sizeof(v), 1, stream); }

static void YsSaveState(void ** stream)
{
   s32 left = 0;
   if (ys_mission_pending)
   {
      left = (s32)(ys_mission_at - (u32)yabsys.frame_count);
      if (left < 0) left = 0;
   }
   YsW8(stream, YS_STATE_VERSION);
   YsW32(stream, 0); /* was: coins pending */
   YsW32(stream, ys_start_pending);
   YsW32(stream, 0); /* was: coin stage */
   YsW32(stream, ys_mainstart_wait);
   YsW32(stream, ys_mission_pending);
   YsW32(stream, ys_end_pending);
   YsW32(stream, left);
   YsW32(stream, ys_head);
   YsW32(stream, ys_tail);
   YsW32(stream, ys_n);
   YsW32(stream, ys_in);
   MemStateWrite((void *)ys_fifo, 1, YS_FIFO, stream);
   MemStateWrite((void *)ys_rx, 1, sizeof(ys_rx), stream);
}

static int YsLoadState(const u8 * data, u32 size)
{
   const u32 need = 1 + 11 * 4 + YS_FIFO + sizeof(ys_rx);
   s32 v[11];
   int i;
   if (size < need || data[0] != YS_STATE_VERSION)
      return -1;
   for (i = 0; i < 11; i++)
      memcpy(&v[i], data + 1 + 4 * i, 4);
   if (v[7] < 0 || v[7] >= YS_FIFO || v[8] < 0 || v[8] >= YS_FIFO ||
       v[9] < 0 || v[9] > (int)sizeof(ys_rx) || v[0] < 0 || v[0] > 99 || v[1] < 0 || v[1] > 9 ||
       v[2] < 0 || v[2] > 1 || v[6] < 0 || v[6] > 100000)
      return -1;
   ys_start_pending = v[1];
   ys_jp_key = -1; ys_jp_wait = 0;
   ys_mainstart_wait = (v[3] >= 0 && v[3] < YS_MAINSTART_PERIOD) ? v[3] : 0;
   ys_mission_pending = v[4] ? 1 : 0;
   ys_end_pending = v[5] ? 1 : 0;
   ys_mission_at = (u32)yabsys.frame_count + (u32)v[6];
   ys_head = v[7]; ys_tail = v[8]; ys_n = v[9]; ys_in = v[10] ? 1 : 0;
   memcpy(ys_fifo, data + 1 + 44, YS_FIFO);
   memcpy(ys_rx, data + 1 + 44 + YS_FIFO, sizeof(ys_rx));
   return 0;
}

static CommPortDevice YsDevice = {
   "Yatterman Plus satellite",
   YsReset,
   YsTransmit,
   YsReceive,
   YsExternalBitCycles,
   YsSaveState,
   YsLoadState
};

CommPortDevice * YatterSatGetDevice(void)
{
   return &YsDevice;
}
