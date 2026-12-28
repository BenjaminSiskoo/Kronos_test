/*  Copyright 2003-2005 Guillaume Duhamel
    Copyright 2004-2006 Theo Berkau
    Copyright 2006      Anders Montonen

    This file is part of Yabause.

    Yabause is free software; you can redistribute it and/or modify
    it under the terms of the GNU General Public License as published by
    the Free Software Foundation; either version 2 of the License, or
    (at your option) any later version.

    Yabause is distributed in the hope that it will be useful,
    but WITHOUT ANY WARRANTY; without even the implied warranty of
    MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the
    GNU General Public License for more details.

    You should have received a copy of the GNU General Public License
    along with Yabause; if not, write to the Free Software
    Foundation, Inc., 51 Franklin Street, Fifth Floor, Boston, MA 02110-1301  USA
*/

/*! \file yabause.c
    \brief Yabause main emulation functions and interface for the ports
*/


#include <sys/types.h>
#ifdef WIN32
#include <windows.h>
#endif
#include <string.h>
#include <stdio.h>
#include <stdlib.h>
#include "yabause.h"
#include "cheat.h"
#include "cs0.h"
#include "cs2.h"
#include "debug.h"
#include "error.h"
#include "memory.h"
#include "m68kcore.h"
#include "peripheral.h"
#include "pclub.h"
#include "scsp.h"
#include "scspdsp.h"
#include "scu.h"
#include "sh2core.h"
#include "smpc.h"
#include "ygl.h"
#include "vdp2.h"
#include "yui.h"
#include "vdp1.h"

#include "bios.h"
#include "movie.h"
#include "osdcore.h"
#include "stv.h"
#include "db.h"
#include "netlink.h"

#ifdef HAVE_LIBSDL
#if defined(__APPLE__) || defined(GEKKO)
 #ifdef HAVE_LIBSDL2
  #include <SDL2/SDL.h>
 #else
  #include <SDL/SDL.h>
 #endif
#else
 #include "SDL.h"
#endif
#endif
#if defined(_MSC_VER) || !defined(HAVE_SYS_TIME_H)
#include <time.h>
#else
#include <sys/time.h>
#endif
#ifdef _arch_dreamcast
#include <arch/timer.h>
#endif
#ifdef GEKKO
#include <ogc/lwp_watchdog.h>
#endif
#ifdef PSP
#include "psp/common.h"
#endif


#ifdef SYS_PROFILE_H
 #include SYS_PROFILE_H
#else
 #define DONT_PROFILE
 #include "profile.h"
#endif

#if defined(HAVE_GDBSTUB) && HAVE_GDBSTUB
    #include "gdb/stub.h"
#endif
#if defined(HAVE_SH2TRACE) && HAVE_SH2TRACE
    #include "trace/trace.h"
#endif
#if defined(HAVE_REWIND) && HAVE_REWIND
    #include "rewind.h"
#endif

/* The GDB stub (breakpoints) and the SH-2 tracer both need the SH-2 debug
   interpreter: it is forced when one of them is requested. */
#if defined(HAVE_GDBSTUB) && HAVE_GDBSTUB && defined(HAVE_SH2TRACE) && HAVE_SH2TRACE
    #define YAB_SH2_CORE(t) TraceSelectSH2Core(GdbStubSelectSH2Core(t))
#elif defined(HAVE_GDBSTUB) && HAVE_GDBSTUB
    #define YAB_SH2_CORE(t) GdbStubSelectSH2Core(t)
#elif defined(HAVE_SH2TRACE) && HAVE_SH2TRACE
    #define YAB_SH2_CORE(t) TraceSelectSH2Core(t)
#else
    #define YAB_SH2_CORE(t) (t)
#endif

#include "perfetto_trace.h"

#ifdef _USE_PERFETTO_TRACE_

#include <fstream>
PERFETTO_TRACK_EVENT_STATIC_STORAGE();
#endif

//#define DEBUG_ACCURACY

// Enable the master SH-2's instruction cache (CCR bit 0, CE) right before
// jumping to the game's entry point, matching real Saturn boot ROM
// behavior. The call to do this was present but broken (wrong signature:
// missing the SH2_struct* context argument that OnchipWriteByte actually
// takes, see sh2core.c) and left commented out, so the cache has always
// started disabled here.
//
// CORRECTION vs. this define's original changelog wording: this is NOT
// a cosmetic no-op. sh2core.c's CacheRead/WriteByte/Word/Long implement a
// real 4-way tagged cache with LRU replacement over LowWRAM/HiWRAM,
// including an A-Bus contention cycle penalty (SH2UpdateABusAccess) --
// but ALL of it is gated by the separate yabsys.usecache flag (exposed
// as the 'kronos_usecache' frontend option, default OFF). So:
//   - usecache=0 (default): enableCache() early-returns, this change is
//     a genuine no-op, exactly like before.
//   - usecache=1 (user opted in): this now correctly starts the game
//     with the cache active, like real hardware, instead of leaving it
//     off until/unless the game's own code happens to touch CCR again.
// Set to 0 to revert to the previous (cache-disabled-at-boot) behavior
// if this regresses anything for usecache=1 users.
#define YAB_ENABLE_MSH2_CACHE_AT_BOOT 1

// Note : l'ancien reglage YAB_QUICKLOAD_CORRECT_IP_SIZE a ete retire.
// Il remplacait l'ecriture de 16 secteurs par max(taille_IP_lue, 8000H),
// alors que la specification (ST-040-R4-051795 / TECH#11, champ IP SIZE en
// E0H) borne l'IP a 8000H = les 16 secteurs de la zone systeme. La valeur
// lue ne pouvait donc jamais depasser ce que l'on chargeait deja, et sur un
// disque non conforme elle faisait lire hors de la zone systeme. Voir le
// commentaire dans YabauseQuickLoadGame().

#define THREAD_LOG //printf

//////////////////////////////////////////////////////////////////////////////
yabsys_struct yabsys;
u64 tickfreq;
//todo this ought to be in scspdsp.c
ScspDsp scsp_dsp = { 0 };

//////////////////////////////////////////////////////////////////////////////

#ifndef NO_CLI
void print_usage(const char *program_name) {
   YuiMsg("Yabause v" VERSION "\n");
   YuiMsg("\n"
          "Purpose:\n"
          "  This program is intended to be a Sega Saturn emulator\n"
          "\n"
          "Usage: %s [OPTIONS]...\n", program_name);
   YuiMsg("   -h         --help                 Print help and exit\n");
   YuiMsg("   -b STRING  --bios=STRING          bios file\n");
   YuiMsg("   -l STRING  --language=STRING      english, deutsch, french, spanish,\n                                     italian, japanese\n");
   YuiMsg("   -i STRING  --iso=STRING           iso/cue file\n");
   YuiMsg("   -c STRING  --cdrom=STRING         cdrom path\n");
   YuiMsg("   -ns        --nosound              turn sound off\n");
   YuiMsg("   -a         --autostart            autostart emulation\n");
   YuiMsg("   -f         --fullscreen           start in fullscreen mode\n");
}
#endif

//////////////////////////////////////////////////////////////////////////////


static int64_t nextFrameTime = 0;
static int autoframeskipenab=0;

#ifdef TIMING_SWAP
void YuiTimedSwapBuffers(){
  /* "unsigned u64" n'est pas un type (ne compilait pas avec TIMING_SWAP) ;
     %ld ne correspond pas a un u64 */
  u64 now = YabauseGetTicks();
  YuiSwapBuffers();
  YuiMsg("delay %lld\n", (long long)(YabauseGetTicks() - now));
}
#endif

static int fpsframecount = 0;
static int vdp1fpsframecount = 0;
static int emuframecount = 0;   /* emulated frames, drawn or skipped */
static double fps = 0.0;
static double vdp1fps = 0.0;
static double emufps = 0.0;
static u64 fpsticks = 0;

/* Frame pacing
   The frame rate is the exact fraction frameRateNum / frameRateDen Hz
   (NTSC 60000/1001 = 59.94 Hz, PAL 50/1 = 50 Hz, see YabauseSetVideoFormat).
   One frame lasts tickfreq * frameRateDen / frameRateNum ticks:
   yabsys.OneFrameTime holds the integer part and frameTimeRem the remainder,
   which frameTimeFrac carries from one frame to the next so that the long
   term rate stays exact whatever the resolution of the tick counter.

   nextFrameTime is an absolute deadline. It is only moved forward by one
   frame period per frame, so a frame that ends late (host hiccup, oversleep)
   is paid back by the following ones instead of being lost. It is only
   re-based on "now" when the emulation is really behind (more than
   SYNC_MAX_LAG_DIV-th of a second), or after a reset/resume. */
static u64 frameRateNum = 60000;
static u64 frameRateDen = 1001;
static u64 frameTimeRem = 0;
static u64 frameTimeFrac = 0;

/* Sound samples per frame. The SCSP runs at 44100 Hz (22.5792 MHz / 512)
   whatever the video standard, so a frame lasts 44100 * frameRateDen /
   frameRateNum samples: 882 in PAL, 735.735 in NTSC. scspSampleFrac carries
   the fractional part from frame to frame, so NTSC frames get 735 or 736
   samples and a second of emulation gives exactly 44100 samples, in step with
   the frame pacing (59.94 Hz) and with the audio output. It used to be
   44100 / 60 = 735 samples per frame, i.e. 44056 samples per second at
   59.94 Hz: the output buffer slowly ran dry. */
static u64 scspSampleFrac = 0;

/* Microseconds handed to the SMPC and the CD block, see SubSystemUs(). */
static u64 subUsFrac = 0;

/* Fraction of SH-2 cycle carried between decilines, see
   SH2CyclesForDeciline(). */
static u64 sh2CycleFrac = 0;

/* The OS sleep is only precise to about a millisecond (Windows timer
   granularity, scheduler latency elsewhere): sleep until SYNC_SPIN_US before
   the deadline, then yield until the deadline itself. */
#ifdef WIN32
#define SYNC_SPIN_US (2000)
#else
#define SYNC_SPIN_US (500)
#endif
#define SYNC_MAX_LAG_DIV (10)

/* Emulation speed in percent of the real speed (tool-assisted speedruns:
   slow motion and fast forward). It only changes the host deadline of the
   frames: the emulated machine runs exactly the same frames whatever the
   speed, so it has no effect on an input movie. 100 = exact frame rate. */
#define SPEED_PERCENT_MIN (1)
#define SPEED_PERCENT_MAX (1000)
static int speedPercent = 100;
/* Fast forward: no host deadline at all (seeking in a movie). */
static int turboOn = 0;

void YabauseSetTurbo(int on) {
  on = on ? 1 : 0;
  if (on == turboOn) return;
  turboOn = on;
  nextFrameTime = 0;
  frameTimeFrac = 0;
  fpsticks = 0;
}

int YabauseGetTurbo(void) {
  return turboOn;
}

void YabauseSetSpeedPercent(int percent) {
  if (percent < SPEED_PERCENT_MIN) percent = SPEED_PERCENT_MIN;
  if (percent > SPEED_PERCENT_MAX) percent = SPEED_PERCENT_MAX;
  if (percent == speedPercent) return;
  speedPercent = percent;
  /* new period: start again from "now" */
  nextFrameTime = 0;
  frameTimeFrac = 0;
  fpsticks = 0;
}

int YabauseGetSpeedPercent(void) {
  return speedPercent;
}

static void advanceFrameDeadline(void) {
  if (speedPercent != 100) {
    /* tickfreq * frameRateDen * 100 / (frameRateNum * speed): the fraction
       of a tick lost per frame does not matter outside the real speed */
    nextFrameTime += (int64_t)((yabsys.tickfreq * frameRateDen * 100) /
                               (frameRateNum * (u64)speedPercent));
    return;
  }
  nextFrameTime += (int64_t)yabsys.OneFrameTime;
  frameTimeFrac += frameTimeRem;
  if (frameTimeFrac >= frameRateNum) {
    frameTimeFrac -= frameRateNum;
    nextFrameTime++;
  }
}

/* Timing state that the save states (memory.c) do not hold: the fractions
   carried from one frame / deciline to the next, and the frame counter.
   Without them, a machine restored from a save state does not hand out
   exactly the same cycles as the machine that reached the same frame from
   power-on (the cycles each SH-2 overran its last slice are in the same
   case): the two drift apart after a few frames, and a movie re-recorded
   from a save state does not replay. movie.c stores them in its block of
   the save state (SaveMovieInState / MovieReadState). */
void YabauseSyncStateGet(u64 *v) {
  int i;
  for (i = 0; i < YAB_SYNC_STATE_WORDS; i++) v[i] = 0;
  v[0] = scspSampleFrac;
  v[1] = subUsFrac;
  v[2] = sh2CycleFrac;
  /* cycles overrun by each SH-2 (sh2ExecuteSync), signed */
  v[3] = (MSH2 != NULL) ? (u32)MSH2->cdiff : 0;
  v[4] = (SSH2 != NULL) ? (u32)SSH2->cdiff : 0;
  v[5] = yabsys.frame_count;
  v[6] = (MSH2 != NULL) ? MSH2->cycleLost : 0;
  v[7] = (SSH2 != NULL) ? SSH2->cycleLost : 0;
}

void YabauseSyncStateSet(const u64 *v) {
  scspSampleFrac = v[0];
  subUsFrac = v[1];
  sh2CycleFrac = v[2];
  if (MSH2 != NULL) {
    MSH2->cdiff = (int)(u32)v[3];
    MSH2->cycleLost = (u32)v[6];
  }
  if (SSH2 != NULL) {
    SSH2->cdiff = (int)(u32)v[4];
    SSH2->cycleLost = (u32)v[7];
  }
  yabsys.frame_count = (u32)v[5];
}

static void syncVideoMode(void) {
  int64_t now;
  YuiEndOfFrame();
  now = (int64_t)YabauseGetTicks();
  if (nextFrameTime == 0) {
    nextFrameTime = now;
    frameTimeFrac = 0;
  }
  if ((isAutoFrameSkip() == 0) && !turboOn) {
    const int64_t spin = (int64_t)((yabsys.tickfreq * SYNC_SPIN_US) / 1000000);
    if (nextFrameTime - now > spin) {
      u64 us = ((u64)(nextFrameTime - now - spin) * 1000000) / yabsys.tickfreq;
      /* The value returned by YabThreadUSleep (the part of the request
         shorter than the sleep granularity) is not added to the deadline
         any more: it was pushing every following frame late. */
      YabThreadUSleep((u32)us);
      now = (int64_t)YabauseGetTicks();
    }
    while (now < nextFrameTime) {
      YabThreadYield();
      now = (int64_t)YabauseGetTicks();
    }
  }
  /* Too far behind: forget the lost time instead of running flat out to
     catch it up. */
  if (now - nextFrameTime > (int64_t)(yabsys.tickfreq / SYNC_MAX_LAG_DIV)) {
    nextFrameTime = now;
    frameTimeFrac = 0;
  }
  advanceFrameDeadline();
  /* The deadline used to be re-based on "now" each time the FPS counter
     started a new second (fpsframecount == 0): the time slept past the
     deadline was lost once per second, hence the 59/60 and 49/50 readings.
     Pacing and FPS measurement are now independent. */
}

void resetSyncVideo(void) {
  nextFrameTime = 0;
  frameTimeFrac = 0;
  fpsticks = 0; /* restart the FPS measurement window too */
  resetFrameSkip();
}

/* SH-2 clock (SMPC User's Manual ST-169-R1, "DOT SEL OFF Status"): the PLL
 * runs the SH-2, VDP1 and VDP2 at 26.8741 MHz (NTSC) / 26.6875 MHz (PAL) in
 * 320 mode, and at 28.6364 MHz (NTSC) / 28.4375 MHz (PAL) after CKCHG352.
 * Per frame (NTSC 60/1.001 Hz, PAL 50 Hz):
 *   NTSC 320: 448350 cycles (1704.8 per line of 263)
 *   NTSC 352: 477750 cycles (1816.5 per line)
 *   PAL  320: 533750 cycles (1705.3 per line of 313)
 *   PAL  352: 568750 cycles (1817.1 per line)
 * See SH2CyclesForDeciline(). */
#define SH2_CLOCK_NTSC_320 26874100
#define SH2_CLOCK_NTSC_352 28636400
#define SH2_CLOCK_PAL_320  26687500
#define SH2_CLOCK_PAL_352  28437500
#define MIN_STEP_RUN (32)

#define DECILINE_STEP     (18)
#define HBLANKOUT_STEP    (1)
#define HBLANKIN_IT_STEP  (10)
#define HBLANKIN_STEP     (11)
#define VBLANKIN_IT_STEP  (13)
#define VBLANKIN_STEP     (14)
#define VBLANKOUT_IT_STEP (15)
#define VBLANKOUT_STEP    (16)
/* Vrai debut du H-Blank (bord droit) pour l'IRL2 de l'esclave : HCNT 320
   sur 427 en 320 points (ST-210, precaution 31 : Timer 1 = 1AAH comptes par
   ligne), 352 sur 455 en 352 points, soit 75 a 77 % de la ligne (position
   du bord droit : Ymir vdp.cpp hTimings, faute de documentation VDP2).
   NTSC : la deciligne 14 commence au cycle 1367 sur 1817 ; PAL : la
   deciligne 12 commence au cycle 1292 sur 1702. */
#define SLAVE_HBLANKIN_STEP_NTSC (14)
#define SLAVE_HBLANKIN_STEP_PAL  (12)

static const u32 cycles[DECILINE_STEP][2][2] = {
  {{12,12},{1,1}}, //HBlankout //Start of displayed line
  {{128,128},{4,5}},
  {{128,128},{5,4}},
  {{128,128},{5,5}},
  {{128,128},{4,4}},
  {{128,128},{5,4}},
  {{128,128},{5,5}},
  {{128,128},{5,4}},
  {{128,128},{5,5}},
  {{128,128},{5,4}},
  {{25,25},{4,4}},  //HBLANKIN_IT_STEP
  {{103,103},{5,5}}, //HBLANKIN_STEP
  {{50,50},{1,2}}, //1292 cycles //End of displayed line
  {{25,25},{1,1}}, // Vblankin on Vblankline
  {{125,125},{5,4}}, // Vblankin on Vblankline
  {{40,40},{2,1}}, // Vblankout on MaxLine
  {{15,25},{1,1}}, // Vblankout on MaxLine
  {{155,260},{5,9}}
};

/* SH-2 time of a deciline (first column of cycles[]).
 *
 * The column adds up to 1702 per line in PAL and 1817 in NTSC, whatever the
 * clock: CurSH2FreqType, set by CKCHG320/CKCHG352, was stored and never used.
 * An NTSC game in 320 mode -- the default after the BIOS, and most games --
 * ran its SH-2s 6.6 % too fast (1817 x 263 = 477871 cycles per frame instead
 * of 448350), a PAL game in 352 mode 6.4 % too slow (1702 x 313 = 532726
 * instead of 568750).
 *
 * The column is now only the share of the line given to each deciline, as
 * the second column is for SubSystemUs(): SH2CyclesForDeciline() converts it
 * into SH-2 cycles so that a frame gets exactly clock * frameRateDen /
 * frameRateNum cycles, carrying the fraction from one deciline to the next.
 * The fraction is cleared on a clock change (YabauseChangeTiming) and on a
 * video format change. */
/* declared with the frame pacing variables, see YabauseSyncStateGet() */

static u32 SH2WeightPerLine(int ntsc) {
  u32 sum = 0;
  int i;
  for (i = 0; i < DECILINE_STEP; i++)
    sum += cycles[i][0][ntsc];
  return sum;
}

static u64 SH2ClockHz(void) {
  const int is352 = (yabsys.CurSH2FreqType == CLKTYPE_28MHZ);
  if (yabsys.IsPal)
    return is352 ? SH2_CLOCK_PAL_352 : SH2_CLOCK_PAL_320;
  return is352 ? SH2_CLOCK_NTSC_352 : SH2_CLOCK_NTSC_320;
}

static int SH2CyclesForDeciline(u32 weight) {
  const int ntsc = !yabsys.IsPal;
  const u64 den = (u64)SH2WeightPerLine(ntsc) * (u64)yabsys.MaxLineCount * frameRateNum;
  u32 c;
  if (den == 0)
    return (int)weight;
  sh2CycleFrac += (u64)weight * SH2ClockHz() * frameRateDen;
  c = (u32)(sh2CycleFrac / den);
  sh2CycleFrac -= (u64)c * den;
  return (int)c;
}

/* SMPC and CD block time (second column of cycles[], in microseconds).
 *
 * The column adds up to 68 per line, in PAL and in NTSC, and was handed out
 * as is: 68 x 313 = 21284 us per PAL frame instead of 20000 (+6.4 %),
 * 68 x 263 = 17884 us per NTSC frame instead of 16683 (+7.2 %). The SMPC
 * commands and the CD block (sector rate, periodic reports, seeks) therefore
 * ran 6 to 7 % faster than the SH-2, the VDPs and the SCSP; CD-DA sectors
 * arrived faster than the SCSP played them (see CDDA_PERIOD_NOMINAL in
 * scsp.c). A line lasts 20000 / 313 = 63.9 us in PAL and 16683 / 263 =
 * 63.4 us in NTSC, which integers per deciline cannot give.
 *
 * The column is now only the share of the line given to each deciline:
 * SubSystemUs() converts it into microseconds so that a frame gets exactly
 * 1000000 * frameRateDen / frameRateNum us (20000 in PAL, 16683.3 in NTSC),
 * carrying the fraction from one deciline to the next like scspSampleFrac. */
static u32 SubSystemWeightPerLine(int ntsc) {
  u32 sum = 0;
  int i;
  for (i = 0; i < DECILINE_STEP; i++)
    sum += cycles[i][1][ntsc];
  return sum;
}

static u32 SubSystemUs(u32 weight) {
  const int ntsc = !yabsys.IsPal;
  const u64 den = (u64)SubSystemWeightPerLine(ntsc) * (u64)yabsys.MaxLineCount * frameRateNum;
  u32 us;
  if (den == 0)
    return weight;
  subUsFrac += (u64)weight * 1000000 * frameRateDen;
  us = (u32)(subUsFrac / den);
  subUsFrac -= (u64)us * den;
  return us;
}

void YabauseChangeTiming(int freqtype) {

   yabsys.DecilineCount = 0;
   yabsys.LineCount = 0;
   yabsys.CurSH2FreqType = freqtype;
   sh2CycleFrac = 0;   /* SH2CyclesForDeciline(): new clock */

   MSH2->cycleFrac = 0;
   SSH2->cycleFrac = 0;
}

//////////////////////////////////////////////////////////////////////////////
extern int tweak_backup_file_size;
extern YabSem * g_scsp_ready;
extern YabSem * g_cpu_ready;

static void sh2ExecuteSync( SH2_struct* sh, int req ) {
   int unbiasedReq = req + sh->cdiff;
   if (unbiasedReq > 0) {
     int sh2start = sh->cycles;
     SH2Exec(sh, unbiasedReq);
     sh->cdiff = unbiasedReq - (sh->cycles-sh2start);
   } else {
     sh->cdiff += req;
   }
}

int YabauseSh2Init(yabauseinit_struct *init)
{
   // Need to set this first, so init routines see it
   yabsys.usecache = init->usecache;
   yabsys.vsyncon = init->vsyncon;
   yabsys.wireframe_mode = init->wireframe_mode;
   yabsys.isRotated = 0;
   nextFrameTime = 0;

   // Initialize both cpu's
   if (SH2Init(YAB_SH2_CORE(init->sh2coretype)) != 0)
   {
      YabSetError(YAB_ERR_CANNOTINIT, _("SH2"));
      return -1;
   }

   if ((BiosRom = T2MemoryInit(0x80000)) == NULL)
      return -1;

   if ((HighWram = T2MemoryInit(0x100000)) == NULL)
      return -1;

   if ((LowWram = T2MemoryInit(0x100000)) == NULL)
      return -1;

   BackupInit(init->buppath, init->extend_backup);

   // NetLink modem: address/port to dial and TCP port to listen on
   NetlinkSetConfig(init->modemip, init->modemport);
   if (CartInit(init->cartpath, init->carttype) != 0)
   {
      YabSetError(YAB_ERR_CANNOTINIT, _("Cartridge"));
      return -1;
   }
   if (STVSingleInit(init->stvgamepath, init->stvbiospath, init->eepromdir, init->stv_favorite_region) != 0) {
     if (STVInit(init->stvgame, init->cartpath, init->eepromdir, init->stv_favorite_region) != 0)
     {
       YabSetError(YAB_ERR_CANNOTINIT, _("STV emulation"));
       return -1;
     }
   }

   MappedMemoryInit();

   MSH2->cycleFrac = 0;
   MSH2->cycleLost = 0;
   MSH2->cdiff = 0;

   SSH2->cycleFrac = 0;
   SSH2->cycleLost = 0;
   SSH2->cdiff = 0;
   return 0;
}

#ifdef _USE_PERFETTO_TRACE_

std::unique_ptr<perfetto::TracingSession> myTracingSession;

void InitializePerfetto() {
  perfetto::TracingInitArgs args;
  args.backends = perfetto::kInProcessBackend;

  perfetto::Tracing::Initialize(args);
  perfetto::TrackEvent::Register();
}

std::unique_ptr<perfetto::TracingSession> StartTracing() {
  perfetto::TraceConfig cfg;
  cfg.add_buffers()->set_size_kb(1024);
  auto* ds_cfg = cfg.add_data_sources()->mutable_config();
  ds_cfg->set_name("track_event");

  auto tracing_session = perfetto::Tracing::NewTrace();
  tracing_session->Setup(cfg);
  tracing_session->StartBlocking();
  return tracing_session;
}

void StopTracing(std::unique_ptr<perfetto::TracingSession> tracing_session) {
  perfetto::TrackEvent::Flush();

  // Stop tracing and read the trace data.
  tracing_session->StopBlocking();
  std::vector<char> trace_data(tracing_session->ReadTraceBlocking());

  // Write the result into a file.
  // Note: To save memory with longer traces, you can tell Perfetto to write
  // directly into a file by passing a file descriptor into Setup() above.
  std::ofstream output;
  output.open("kronos.pftrace", std::ios::out | std::ios::binary);
  output.write(&trace_data[0], std::streamsize(trace_data.size()));
  output.close();
  PERFETTO_LOG(
      "Trace written in kronos.pftrace file. To read this trace in "
      "text form, run `./tools/traceconv text kronos.pftrace`");
}
#endif

/* ---------------------------------------------------------------------------
   INSTRUMENTATION TEMPORAIRE - Device Reign (T-27810G), ecran noir avec
   musique apres la video. Ne pas pousser.

   Active toute seule pour ce jeu (ou avec la variable d'environnement
   KRONOS_DR). Fichiers ecrits dans le dossier courant, sans toucher a
   l'emulation :
   - kronos_dr.log : changements d'etat video/CD a chaque trame, et toutes
     les 60 trames l'etat des deux SH-2, leurs PC les plus frequents, VDP1,
     VDP2, SCU et CD block ;
   - kronos_dr_*.bin : Work RAM, VRAM, CRAM et cache SH-2, reecrits toutes
     les 600 trames (le dernier vidage est celui du blocage).
   --------------------------------------------------------------------------- */
#define DR_HASH 4096
#define DR_TOP 24
typedef struct { u32 pc; u32 n; } dr_pc_struct;
static int drActive = 0;
static FILE *drLog = NULL;
static u32 drFrame = 0;
static dr_pc_struct drHist[2][DR_HASH];

static void DrSetGame(const char *game_code)
{
   drActive = (getenv("KRONOS_DR") != NULL) ||
              (game_code != NULL && strcmp(game_code, "T-27810G") == 0);
   drFrame = 0;
   memset(drHist, 0, sizeof(drHist));
   if (drActive)
      YuiMsg("DR instrumentation active: kronos_dr.log\n");
}

static void DrAddPC(int cpu, u32 pc)
{
   u32 i = (pc >> 1) & (DR_HASH - 1);
   int k;
   for (k = 0; k < 32; k++) {
      dr_pc_struct *e = &drHist[cpu][(i + k) & (DR_HASH - 1)];
      if (e->n == 0) e->pc = pc;
      if (e->pc == pc) { e->n++; return; }
   }
}

static void DrSample(void)
{
   sh2regs_struct r;
   SH2GetRegisters(MSH2, &r);
   DrAddPC(0, r.PC);
   if (yabsys.IsSSH2Running) {
      SH2GetRegisters(SSH2, &r);
      DrAddPC(1, r.PC);
   }
}

static void DrCpu(const char *name, SH2_struct *sh, int cpu)
{
   sh2regs_struct r;
   int i, k;
   SH2GetRegisters(sh, &r);
   fprintf(drLog, "%s PC=%08X PR=%08X SR=%08X GBR=%08X VBR=%08X MACH=%08X MACL=%08X\n",
           name, (unsigned)r.PC, (unsigned)r.PR, (unsigned)r.SR.all,
           (unsigned)r.GBR, (unsigned)r.VBR, (unsigned)r.MACH, (unsigned)r.MACL);
   fprintf(drLog, "  R");
   for (i = 0; i < 16; i++)
      fprintf(drLog, " %08X", (unsigned)r.R[i]);
   fprintf(drLog, "\n  CCR=%02X cacheOn=%u sleep=%u blocked=%02X TIER=%02X FTCSR=%02X IPRA=%04X IPRB=%04X\n",
           sh->onchip.CCR, sh->cacheOn, sh->isSleeping, sh->isBlocked,
           sh->onchip.TIER, sh->onchip.FTCSR, sh->onchip.IPRA, sh->onchip.IPRB);
   fprintf(drLog, "  PC frequents:");
   for (k = 0; k < DR_TOP; k++) {
      int best = -1;
      for (i = 0; i < DR_HASH; i++)
         if (drHist[cpu][i].n && (best < 0 || drHist[cpu][i].n > drHist[cpu][best].n))
            best = i;
      if (best < 0) break;
      fprintf(drLog, " %08X:%u", (unsigned)drHist[cpu][best].pc, (unsigned)drHist[cpu][best].n);
      drHist[cpu][best].n = 0;
   }
   fprintf(drLog, "\n");
   memset(drHist[cpu], 0, sizeof(drHist[cpu]));
}

static void DrDump(const char *name, const void *data, size_t size)
{
   FILE *f;
   if (data == NULL) return;
   f = fopen(name, "wb");
   if (f == NULL) return;
   fwrite(data, 1, size, f);
   fclose(f);
}

static void DrCache(void)
{
   SH2_struct *cpu[2];
   FILE *f = fopen("kronos_dr_cache.bin", "wb");
   int i;
   if (f == NULL) return;
   cpu[0] = MSH2;
   cpu[1] = SSH2;
   for (i = 0; i < 2; i++) {
      fwrite(cpu[i]->DataArray, 1, sizeof(cpu[i]->DataArray), f);
#ifdef USE_CACHE
      fwrite(cpu[i]->cacheTagArray, 1, sizeof(cpu[i]->cacheTagArray), f);
#endif
   }
   fclose(f);
}

static void DrEndFrame(void)
{
   static u32 last[14];
   u32 now[14];

   if (drLog == NULL) {
      drLog = fopen("kronos_dr.log", "w");
      if (drLog == NULL) { drActive = 0; return; }
      fprintf(drLog, "usecache=%d bios_emule=%d pal=%d\n",
              yabsys.usecache, yabsys.emulatebios, yabsys.IsPal);
   }
   drFrame++;

   now[0] = Vdp2Regs->TVMD;
   now[1] = Vdp2Regs->BGON;
   now[2] = Vdp2Regs->CLOFEN;
   now[3] = Vdp2Regs->CLOFSL;
   now[4] = Vdp2Regs->COAR;
   now[5] = Vdp2Regs->COBR;
   now[6] = Vdp2Regs->PRINA | ((u32)Vdp2Regs->PRINB << 16);
   now[7] = Vdp1Regs->PTMR;
   now[8] = Vdp1Regs->FBCR;
   now[9] = ScuRegs->IMS;
   now[10] = Cs2Area->status;
   now[11] = yabsys.IsSSH2Running;
   now[12] = MSH2->onchip.CCR;
   now[13] = SSH2->onchip.CCR;
   if (drFrame == 1 || memcmp(now, last, sizeof(now)) != 0) {
      fprintf(drLog, "T%u TVMD=%04X BGON=%04X CLOFEN=%04X CLOFSL=%04X COAR=%04X COBR=%04X PRIN=%08X "
                     "PTMR=%04X FBCR=%04X IMS=%08X CD=%02X SSH2=%u CCR=%02X/%02X\n",
              (unsigned)drFrame, (unsigned)now[0], (unsigned)now[1], (unsigned)now[2],
              (unsigned)now[3], (unsigned)now[4], (unsigned)now[5], (unsigned)now[6],
              (unsigned)now[7], (unsigned)now[8], (unsigned)now[9], (unsigned)now[10],
              (unsigned)now[11], (unsigned)now[12], (unsigned)now[13]);
      memcpy(last, now, sizeof(now));
   }

   if ((drFrame % 60) == 0) {
      fprintf(drLog, "=== trame %u ===\n", (unsigned)drFrame);
      DrCpu("MSH2", MSH2, 0);
      DrCpu("SSH2", SSH2, 1);
      fprintf(drLog, "VDP2 TVSTAT=%04X EXTEN=%04X SPCTL=%04X CCCTL=%04X PRIR=%04X COAG=%04X COAB=%04X COBG=%04X COBB=%04X\n",
              Vdp2Regs->TVSTAT, Vdp2Regs->EXTEN, Vdp2Regs->SPCTL, Vdp2Regs->CCCTL, Vdp2Regs->PRIR,
              Vdp2Regs->COAG, Vdp2Regs->COAB, Vdp2Regs->COBG, Vdp2Regs->COBB);
      fprintf(drLog, "VDP1 TVMR=%04X FBCR=%04X PTMR=%04X EDSR=%04X LOPR=%04X COPR=%04X\n",
              Vdp1Regs->TVMR, Vdp1Regs->FBCR, Vdp1Regs->PTMR, Vdp1Regs->EDSR,
              Vdp1Regs->LOPR, Vdp1Regs->COPR);
      fprintf(drLog, "SCU IMS=%08X IST=%08X D0EN=%08X D1EN=%08X D2EN=%08X DSTA=%08X\n",
              (unsigned)ScuRegs->IMS, (unsigned)ScuRegs->IST, (unsigned)ScuRegs->D0EN,
              (unsigned)ScuRegs->D1EN, (unsigned)ScuRegs->D2EN, (unsigned)ScuRegs->DSTA);
      fprintf(drLog, "CD status=%02X FAD=%u HIRQ=%04X MASK=%04X CR=%04X %04X %04X %04X\n",
              Cs2Area->status, (unsigned)Cs2Area->FAD, Cs2Area->reg.HIRQ, Cs2Area->reg.HIRQMASK,
              Cs2Area->reg.CR1, Cs2Area->reg.CR2, Cs2Area->reg.CR3, Cs2Area->reg.CR4);
      fflush(drLog);
   }

   if ((drFrame % 600) == 0) {
      DrDump("kronos_dr_wramh.bin", HighWram, 0x100000);
      DrDump("kronos_dr_wraml.bin", LowWram, 0x100000);
      DrDump("kronos_dr_vdp1ram.bin", Vdp1Ram, 0x80000);
      DrDump("kronos_dr_vdp2ram.bin", Vdp2Ram, 0x80000);
      DrDump("kronos_dr_cram.bin", Vdp2ColorRam, 0x1000);
      DrDump("kronos_dr_vdp2regs.bin", Vdp2Regs, sizeof(Vdp2));
      DrCache();
      fprintf(drLog, "--- vidage memoire ecrit, trame %u ---\n", (unsigned)drFrame);
      fflush(drLog);
   }
}

/* Reglages de temps propres a un jeu, d'apres le code produit 'game_code'
   (NULL : aucun) : ancien cout du fetch SH-2 (SH2LegacyFetchDBList) et
   ancienne fin de l'INTBACK (SmpcLegacyIntbackDBList), utils/src/db.c.
   Le modele de temps du fetch repart de lignes vides. */
static void YabauseApplyTimingDBForCode(const char *game_code)
{
   int legacy, legacyBus;
   DrSetGame(game_code); /* instrumentation Device Reign */
   SH2FetchCachePurge(NULL);
   legacy = DBLookupLegacySH2FetchTimingForCode(game_code);
   legacyBus = DBLookupLegacySH2BusTimingForCode(game_code);
   SH2SetLegacyFetchTiming(legacy);
   SH2SetLegacyBusTiming(legacyBus);
   if (legacy && legacyBus)
      YuiMsg("SH2 legacy instruction fetch and bus access timing for this game (game database)\n");
   else if (legacy)
      YuiMsg("SH2 legacy instruction fetch timing for this game (game database)\n");
   legacy = DBLookupLegacySmpcIntbackTimingForCode(game_code);
   SmpcSetLegacyIntbackTiming(legacy);
   if (legacy)
      YuiMsg("SMPC legacy INTBACK end timing for this game (game database)\n");
}

/* Reglage "cache SH-2" de l'utilisateur (yabauseinit_struct.usecache), garde
   pour le changement de disque : YabauseApplyDiscTimingDB() n'a pas la
   structure d'initialisation. */
static int userUseCache = 0;
/* Idem pour le reglage "timing SH-2 rapide" (sh2_fast_timing). */
static int userSH2FastTiming = 0;

/* Emulation du cache SH-2 pour le jeu 'game_code' : reglage de l'utilisateur,
   force a 1 pour les jeux de SH2CacheDBList (utils/src/db.c). Ces jeux
   dependent du cache reel des SH-2 et se bloquent ou s'affichent mal sans
   son emulation (Tennis Arena : ecran noir apres le BIOS). Le reglage de
   l'utilisateur est repris a chaque changement de jeu, et seulement renforce
   pour les jeux de la liste.
   yabsys.usecache peut etre modifie ici : les structures du cache sont
   initialisees par SH2Init() quel que soit le reglage, et l'emulation ne
   demarre qu'a l'ecriture de CCR par le jeu (enableCache()).
   Chaque CPU suit ensuite son CCR.CE (cacheOn n'est change que par une
   ecriture de CCR, enableCache()/disableCache()) : apres un changement de
   disque, le BIOS a deja ecrit CCR avec l'ancien reglage, et le nouveau jeu
   ne le reecrit pas forcement. Les etiquettes sont invalidees au passage
   a 1 (CCR.CP, SH7604 Hardware Manual 8.4.6) : le cache repart vide, sans
   effet sur les donnees puisqu'il est en ecriture immediate. */
static void YabauseApplySH2CacheForCode(const char *game_code)
{
   const int previous = yabsys.usecache;
   SH2_struct *cpu[2];
   int i;

   yabsys.usecache = userUseCache;
   if ((yabsys.usecache == 0) && DBLookupForceSH2CacheForCode(game_code)) {
      yabsys.usecache = 1;
      YuiMsg("SH2 cache emulation enabled for this game (game database)\n");
   }

   SH2SetFastTiming(userSH2FastTiming && !yabsys.usecache &&
                    !DBLookupNeedsAccurateSH2TimingForCode(game_code));
   if (userSH2FastTiming)
      YuiMsg(SH2FastTiming ? "Fast SH2 timing enabled\n"
                           : "Accurate SH2 timing kept for this game or with SH2 cache emulation\n");

   cpu[0] = MSH2;
   cpu[1] = SSH2;
   for (i = 0; i < 2; i++) {
      if (cpu[i] == NULL)
         continue;
      if ((yabsys.usecache != 0) && (cpu[i]->onchip.CCR & 0x01)) {
         if ((previous == 0) || (cpu[i]->cacheOn == 0))
            InvalidateCache(cpu[i]);
         enableCache(cpu[i]);
      } else {
         /* Passage d'un jeu de la liste a un autre sans emulation du cache :
            les CPU ne doivent pas garder le cache actif du jeu precedent (un
            reset ne remet pas cacheOn a 0). */
         cpu[i]->cacheOn = 0;
      }
   }
}

/* Appele par Cs2ForceCloseTray() (cs2.c) apres un changement de disque :
   le jeu suivant demarre par le BIOS sans YabauseInit(), donc sans
   YabauseApplySH2CacheDB(). Avant, les reglages du jeu precedent restaient
   actifs : apres Space Jam, Batman Forever (Saturn) tournait avec
   l'ancienne fin de l'INTBACK et affichait "NO PAD IN PORT 1".
   C'est aussi le chemin de Qt quand un jeu est ouvert alors que
   l'emulation tourne (Fichier > Ouvrir ISO apres un demarrage sur le BIOS,
   ou par-dessus un autre jeu) : l'emulation du cache de SH2CacheDBList n'y
   etait pas appliquee et le jeu tournait sans elle.
   Le code est lu par Cs2ReadDiscGameCode(), qui ne touche pas a l'etat du
   CD block (Cs2GetIP(), utilise au demarrage, change la connexion du
   CD et prend un bloc du tampon). */
void YabauseApplyDiscTimingDB(void)
{
   char code[16];
   const char *game_code = Cs2ReadDiscGameCode(code, sizeof(code)) ? code : NULL;
   YabauseApplyTimingDBForCode(game_code);
   YabauseApplySH2CacheForCode(game_code);
}

static void YabauseApplySH2CacheDB(yabauseinit_struct *init)
{
   userUseCache = init->usecache;
   userSH2FastTiming = init->sh2_fast_timing;
   Cs2GetIP(0);
   YabauseApplySH2CacheForCode(Cs2GetCurrentGmaecode());
   /* Reglages de temps du jeu (SH2LegacyFetchDBList, SH2LegacyFetchOnlyDBList,
      SmpcLegacyIntbackDBList, utils/src/db.c), voir
      YabauseApplyTimingDBForCode(). Apres un simple changement de disque,
      c'est YabauseApplyDiscTimingDB() qui s'en charge. */
   YabauseApplyTimingDBForCode(Cs2GetCurrentGmaecode());
}

static int YabauseFullInit(yabauseinit_struct *init)
{
#ifdef _USE_PERFETTO_TRACE_
  InitializePerfetto();
  myTracingSession = StartTracing();

TRACE_EMULATOR("YabauseInit");

#endif
   // Need to set this first, so init routines see it
   yabsys.usecache = init->usecache;
   yabsys.vsyncon = init->vsyncon;
   yabsys.wireframe_mode = init->wireframe_mode;
   yabsys.skipframe = init->skipframe;
   yabsys.isRotated = 0;
   nextFrameTime = 0;

   // Initialize both cpu's
   if (SH2Init(YAB_SH2_CORE(init->sh2coretype)) != 0)
   {
      YabSetError(YAB_ERR_CANNOTINIT, _("SH2"));
      return -1;
   }

   if ((BiosRom = T2MemoryInit(0x80000)) == NULL)
      return -1;

   if ((HighWram = T2MemoryInit(0x100000)) == NULL)
      return -1;

   if ((LowWram = T2MemoryInit(0x100000)) == NULL)
      return -1;

   if (BackupInit(init->buppath, init->extend_backup) != 0)
   {
      YabSetError(YAB_ERR_CANNOTINIT, _("Backup Ram"));
      return -1;
   }
   // check if format is needed?

   if (Cs2Init(init->cdcoretype, init->cdpath, init->mpegpath) != 0)
   {
      YabSetError(YAB_ERR_CANNOTINIT, _("CS2"));
      return -1;
   }

   // Now that we have some informations on current game, trying to auto-detect required settings
   if (init->auto_cart != 0)
      DBLookup(&init->carttype, &init->cartpath, init->supportdir);

   // Some games need the SH2 cache emulation whatever the user setting is
   YabauseApplySH2CacheDB(init);

   // NetLink modem: address/port to dial and TCP port to listen on
   NetlinkSetConfig(init->modemip, init->modemport);
   if (CartInit(init->cartpath, init->carttype) != 0)
   {
      YabSetError(YAB_ERR_CANNOTINIT, _("Cartridge"));
      return -1;
   }

   if (STVSingleInit(init->stvgamepath, init->stvbiospath, init->eepromdir, init->stv_favorite_region) != 0) {
     if (STVInit(init->stvgame, init->cartpath, init->eepromdir, init->stv_favorite_region) != 0)
     {
       YabSetError(YAB_ERR_CANNOTINIT, _("STV emulation"));
       return -1;
     }
   }

   MappedMemoryInit();

   MSH2->cycleFrac = 0;
   MSH2->cycleLost = 0;
   MSH2->cdiff = 0;

   SSH2->cycleFrac = 0;
   SSH2->cycleLost = 0;
   SSH2->cdiff = 0;

   if (VideoInit(init->vidcoretype) != 0)
   {
      YabSetError(YAB_ERR_CANNOTINIT, _("Video"));
      return -1;
   }

// Fix : Enum doesn't exist without those defines
#if defined(HAVE_LIBGL) || defined(__ANDROID__) || defined(IOS)
   // Settings
   VideoSetSetting(VDP_SETTING_FILTERMODE,init->video_filter_type);
   VideoSetSetting(VDP_SETTING_UPSCALMODE,init->video_upscale_type);
   VideoSetSetting(VDP_SETTING_RESOLUTION_MODE, init->resolution_mode);
   VideoSetSetting(VDP_SETTING_ASPECT_RATIO, init->stretch);
   VideoSetSetting(VDP_SETTING_WIREFRAME, init->wireframe_mode);
   VideoSetSetting(VDP_SETTING_MESH_MODE, init->meshmode);
   VideoSetSetting(VDP_SETTING_BANDING_MODE, init->bandingmode);
#endif

   // Initialize input core
   if (PerInit(init->percoretype) != 0)
   {
      YabSetError(YAB_ERR_CANNOTINIT, _("Peripheral"));
      return -1;
   }

   if (ScuInit() != 0)
   {
      YabSetError(YAB_ERR_CANNOTINIT, _("SCU"));
      return -1;
   }

   if (M68KInit(init->m68kcoretype) != 0)
   {
      YabSetError(YAB_ERR_CANNOTINIT, _("M68K"));
      return -1;
   }

   if (ScspInit(init->sndcoretype) != 0)
   {
      YabSetError(YAB_ERR_CANNOTINIT, _("SCSP/M68K"));
      return -1;
   }

   if (Vdp1Init() != 0)
   {
      YabSetError(YAB_ERR_CANNOTINIT, _("VDP1"));
      return -1;
   }

   if (Vdp2Init() != 0)
   {
      YabSetError(YAB_ERR_CANNOTINIT, _("VDP2"));
      return -1;
   }

   if (SmpcInit(init->regionid, init->basetime, init->smpcpath, init->languageid) != 0)
   {
      YabSetError(YAB_ERR_CANNOTINIT, _("SMPC"));
      return -1;
   }

   if (CheatInit() != 0)
   {
      YabSetError(YAB_ERR_CANNOTINIT, _("Cheat System"));
      return -1;
   }

   YabauseChangeTiming(CLKTYPE_26MHZ);

   if (init->vsyncon == 0)
      EnableAutoFrameSkip();

#ifdef YAB_PORT_OSD
   OSDChangeCore(init->osdcoretype);
#else
   OSDChangeCore(OSDCORE_DEFAULT);
#endif
   if (yabsys.isSTV == 0) {
	   if (init->biospath != NULL && strlen(init->biospath))
	   {
		   if (LoadBios(init->biospath) != 0)
		   {
			   YabSetError(YAB_ERR_FILENOTFOUND, (void *)init->biospath);
			   return -2;
		   }
		   yabsys.emulatebios = 0;
	   }
	   else {
		   yabsys.emulatebios = 1;
       T2WriteLong(BiosRom, 0x04, 0x06002000); // set base stack pointer
       BiosInitRomVectors(BiosRom); // table des vecteurs de la ROM (lectures des jeux)
     }
   }
   else yabsys.emulatebios = 0;

   yabsys.usequickload = 0;

   YabauseResetNoLoad();

   if (init->skip_load)
   {
	   return 0;
   }

   if (yabsys.usequickload || yabsys.emulatebios)
   {
      if (YabauseQuickLoadGame() != 0)
      {
         if (yabsys.emulatebios)
         {
            YabSetError(YAB_ERR_CANNOTINIT, _("Game"));
            return -2;
         }
         else
            YabauseResetNoLoad();
      }
   }

   /* ST-V with a CD-UNIT (Sport Fishing 2): the board is NTSC whatever the
      region of the disc (a PAL disc used to switch the machine to PAL). */
   if (!STVHasCdUnit() && Cs2GetRegionID() >= 0xA) YabauseSetVideoFormat(VIDEOFORMATTYPE_PAL);
   else YabauseSetVideoFormat(VIDEOFORMATTYPE_NTSC);

#if defined(HAVE_GDBSTUB) && HAVE_GDBSTUB
   /* Off unless --gdb=PORT / KRONOS_GDB_PORT (see ctrl/include/gdb/stub.h). */
   GdbStubInit(MSH2, 0);
#endif

#if defined(HAVE_SH2TRACE) && HAVE_SH2TRACE
   /* Off unless --trace=FILE / KRONOS_TRACE_FILE (see ctrl/include/trace/trace.h). */
   TraceInit();
#endif

   fpsticks = YabauseGetTicks();
   return 0;
}

static int YabauseRefreshInit(yabauseinit_struct *init) {
  Cs2DeInit();
  if (Cs2Init(init->cdcoretype, init->cdpath, init->mpegpath) != 0)
  {
     YabSetError(YAB_ERR_CANNOTINIT, _("CS2"));
     return -1;
  }

  // Release whatever cartridge/STV state is currently loaded *before*
  // recreating it. Order matters: STVDeInit() still needs CartridgeArea
  // (it reads CartridgeArea->carttype) so it must run before CartDeInit()
  // frees/NULLs that struct. Without this, switching STV games leaked the
  // previous ~48MB cart ROM buffer and left the previous game's eeprom
  // file handle open, which is what caused the intermittent "stuck on the
  // first game" behavior when picking a new STV game at runtime.
  STVDeInit();
  CartDeInit();

  if (init->auto_cart != 0)
     DBLookup(&init->carttype, &init->cartpath, init->supportdir);

  YabauseApplySH2CacheDB(init);

  // NetLink modem: address/port to dial and TCP port to listen on
  NetlinkSetConfig(init->modemip, init->modemport);
  if (CartInit(init->cartpath, init->carttype) != 0)
  {
     YabSetError(YAB_ERR_CANNOTINIT, _("Cartridge"));
     return -1;
  }

  if (STVSingleInit(init->stvgamepath, init->stvbiospath, init->eepromdir, init->stv_favorite_region) != 0) {
    if (STVInit(init->stvgame, init->cartpath, init->eepromdir, init->stv_favorite_region) != 0)
    {
      YabSetError(YAB_ERR_CANNOTINIT, _("STV emulation"));
      return -1;
    }
  }

  MappedMemoryInit();

  if (yabsys.isSTV == 0) {
    if (init->biospath != NULL && strlen(init->biospath))
    {
      if (LoadBios(init->biospath) != 0)
      {
        YabSetError(YAB_ERR_FILENOTFOUND, (void *)init->biospath);
        return -2;
      }
      yabsys.emulatebios = 0;
    }
    else {
      yabsys.emulatebios = 1;
      T2WriteLong(BiosRom, 0x04, 0x06002000); // set base stack pointer
      BiosInitRomVectors(BiosRom); // table des vecteurs de la ROM (lectures des jeux)
    }
  }
  else {
    yabsys.emulatebios = 0;
  }

  yabsys.usequickload = 0;

  YabauseResetNoLoad();

  /* The performance SH-2 core keeps, per address, the already decoded
     instruction handler (cacheCode[] in sh2int.c). It is only emptied by
     SH2KronosInterpreterInit() (SH2Init(), first start) and by
     SH2WriteNotify() on a CPU write. The new BIOS (loadBios()), the new
     cartridge ROM and the cleared Work RAM / VRAM / Sound RAM above are
     written without notification, so after a game change the CPU kept
     executing the handlers decoded from the previous game's BIOS: Baku Baku
     (JP BIOS) then Batman Forever (EU BIOS) ended in an endless "SH2 address
     error: W32 @ FFFFFE92" loop at 20004108 (BIOS), a long write where the new
     BIOS does a byte write. Empty the decode cache of both CPUs, as for a
     loaded state. */
  SH2PostLoadState(MSH2);
  SH2PostLoadState(SSH2);

  if (init->skip_load)
  {
    return 0;
  }

  if (yabsys.usequickload || yabsys.emulatebios)
  {
     if (YabauseQuickLoadGame() != 0)
     {
        if (yabsys.emulatebios)
        {
           YabSetError(YAB_ERR_CANNOTINIT, _("Game"));
           return -2;
        }
        else
           YabauseResetNoLoad();
     }
  }

  /* ST-V with a CD-UNIT: always NTSC (see YabauseInit). */
  if (!STVHasCdUnit() && Cs2GetRegionID() >= 0xA) YabauseSetVideoFormat(VIDEOFORMATTYPE_PAL);
  else YabauseSetVideoFormat(VIDEOFORMATTYPE_NTSC);

  YabSemTryWait(g_cpu_ready);
  YabSemPost(g_cpu_ready);
  YabSemTryWait(g_scsp_ready);
  YabSemPost(g_scsp_ready);
  return 0;
}

int YabauseInit(yabauseinit_struct *init)
{
#if defined(HAVE_REWIND) && HAVE_REWIND
  RewindClear();   /* another game / another start: the old states do not fit */
#endif
  if (BiosRom == NULL) return YabauseFullInit(init);
  else return YabauseRefreshInit(init);
}

//////////////////////////////////////////////////////////////////////////////

void YabFlushBackups(void)
{
  BackupFlush();
  CartFlush();
}

//////////////////////////////////////////////////////////////////////////////

void YabauseDeInit(void) {

#if defined(HAVE_REWIND) && HAVE_REWIND
   RewindDeInit();
#endif
#if defined(HAVE_GDBSTUB) && HAVE_GDBSTUB
   GdbStubDeInit();
#endif
#if defined(HAVE_SH2TRACE) && HAVE_SH2TRACE
   TraceDeInit();
#endif
   STVDeInit();
   Vdp2DeInit();
   Vdp1DeInit();

   SH2DeInit();

   if (BiosRom)
      T2MemoryDeInit(BiosRom);
   BiosRom = NULL;

   if (HighWram)
      T2MemoryDeInit(HighWram);
   HighWram = NULL;

   if (LowWram)
      T2MemoryDeInit(LowWram);
   LowWram = NULL;

   BackupDeinit();

   CartDeInit();
   Cs2DeInit();
   ScuDeInit();
   ScspDeInit();
   SmpcDeInit();
   PerDeInit();
   VideoDeInit();
   CheatDeInit();

#ifdef _USE_PERFETTO_TRACE_
   StopTracing(std::move(myTracingSession));
#endif
}

//////////////////////////////////////////////////////////////////////////////

/* Etat de YabauseEmulateSlice (voir plus bas) : tranche d'image en cours. */
static int sliceActive = 0;
static u64 sliceScspFrameCycles = 0;
static u64 sliceScspFedCycles = 0;

void YabauseResetNoLoad(void) {
   sliceActive = 0; /* une tranche en cours est abandonnee */
   SH2Reset(MSH2);
   YabauseStopSlave();
   memset(HighWram, 0, 0x100000);
   memset(LowWram, 0, 0x100000);

   /* VRAM VDP1, VRAM/CRAM VDP2 et Sound RAM : remises a zero comme a la
      mise sous tension (calloc dans les Init). Elles gardaient le contenu
      du jeu precedent : un jeu lance apres un autre, ou apres un reset,
      demarrait avec des donnees que le premier lancement n'avait pas
      (et un film d'entrees pouvait diverger, movie.c). Fait avant les
      Reset des puces : ScspReset() remet le 68000 a zero apres. */
   if (Vdp1Ram != NULL) {
      memset(Vdp1Ram, 0, 0x80000);
      Vdp1External.updateVdp1Ram = 1;
      vdp1Ram_update_start = 0x0;
      vdp1Ram_update_end = 0x80000;
   }
   Vdp2ClearMemory();
   if (SoundRam != NULL)
      memset(SoundRam, 0, 0x80000);

   // Reset CS0 area here
   // Reset CS1 area here
   Cs2Reset();
   ScuReset(1);
   ScspReset();
   Vdp1Reset();
   Vdp2Reset();
   SmpcReset();
   /* ST-V IOGA registers (PORT_DIRECTION, output latches, RS-422): reset
      with the machine. They used to be cleared by PerPortReset(), which
      also runs when the controllers are reconfigured during a game. */
   PerIogaReset();
   PClubReset(); /* ST-V Print Club board, when the game has one */

   nextFrameTime = 0;
   /* Phase du partage des echantillons SCSP entre les trames (735/736 en
      NTSC). Elle n'etait jamais remise a zero : apres un reset, la
      repartition des cycles du 68000 dependait de la duree de la session
      precedente (et la relecture d'un film divergeait). */
   scspSampleFrac = 0;
   /* Same for the two other fractions carried from one deciline to the
      next (microseconds of the SMPC / CD block, SH-2 cycles): they were
      only cleared by a video format change, so after a reset the first
      decilines got one microsecond or one cycle more or less depending on
      what had run before, and an input movie replayed from the reset could
      diverge from its recording. */
   subUsFrac = 0;
   sh2CycleFrac = 0;
   /* And the cycles each SH-2 ran beyond its last slice, which
      sh2ExecuteSync() takes back from the next one: they were only cleared
      at YabauseInit(), so the first slice after a reset was shortened by
      what the previous game had overrun (0 to a few cycles). */
   if (MSH2 != NULL) {
      MSH2->cdiff = 0;
      MSH2->cycleLost = 0;
   }
   if (SSH2 != NULL) {
      SSH2->cdiff = 0;
      SSH2->cycleLost = 0;
   }

   SH2PowerOn(MSH2);
}

//////////////////////////////////////////////////////////////////////////////

static void YabauseResetMachine(int fromProgram) {

   YabauseResetNoLoad();

   /* Films d'entrees (movie.c) : memoire SMPC du film au demarrage d'une
      lecture, arret du film sur un reset demande par l'utilisateur. Un
      SYSRES est emis par le programme emule : il se rejoue a l'identique
      et n'arrete pas le film. */
   if (!fromProgram)
      MovieResetHook();

   if (yabsys.usequickload || yabsys.emulatebios)
   {
      if (YabauseQuickLoadGame() != 0)
      {
         if (yabsys.emulatebios)
            YabSetError(YAB_ERR_CANNOTINIT, _("Game"));
         else
            YabauseResetNoLoad();
      }
   }
}

void YabauseReset(void) {
   YabauseResetMachine(0);
}


//////////////////////////////////////////////////////////////////////////////

void YabauseResetButton(void) {
   // This basically emulates the reset button behaviour of the saturn. This
   // is the better way of reseting the system since some operations (like
   // backup ram access) shouldn't be interrupted and this allows for that.

   SmpcResetButton();
}

//////////////////////////////////////////////////////////////////////////////

int YabauseExec(void) {
  TRACE_EMULATOR("YabauseExec");
#if 0
	//automatically advance lag frames, this should be optional later
	if (FrameAdvanceVariable > 0 && LagFrameFlag == 1){
		FrameAdvanceVariable = NeedAdvance; //advance a frame
		YabauseEmulate();
		FrameAdvanceVariable = Paused; //pause next time
		return(0);
	}

	if (FrameAdvanceVariable == Paused){
		ScspMuteAudio(SCSP_MUTE_SYSTEM);
		return(0);
	}

	if (FrameAdvanceVariable == NeedAdvance){  //advance a frame
		FrameAdvanceVariable = Paused; //pause next time
		ScspUnMuteAudio(SCSP_MUTE_SYSTEM);
		YabauseEmulate();
	}

	if (FrameAdvanceVariable == RunNormal ) { //run normally
		ScspUnMuteAudio(SCSP_MUTE_SYSTEM);
		YabauseEmulate();
	}
#else
  // ScspUnMuteAudio(SCSP_MUTE_SYSTEM);
  YabauseEmulate();
#endif
	return 0;
}

//////////////////////////////////////////////////////////////////////////////
int saved_centicycles;

u32 YabauseGetCpuTime(){

  return MSH2->cycles;
}

//////////////////////////////////////////////////////////////////////////////
static void FPSDisplay(void)
{
  const u64 now = YabauseGetTicks();
  const double target = (double)frameRateNum / (double)frameRateDen;

  fpsframecount++;
  emuframecount++;
  if ((fpsticks == 0) || (now < fpsticks))
  {
    /* start (or restart after a reset/resume) of a measurement window */
    fpsticks = now;
    fpsframecount = 0;
    vdp1fpsframecount = 0;
    emuframecount = 0;
  }
  else if ((now - fpsticks) >= yabsys.tickfreq)
  {
    /* Frames per second = frames shown / real elapsed time of the window.
       Counting whole frames in a one second window could only give 59 or 60
       for a 59.94 Hz output (and 49 or 51 around 50 Hz as soon as a frame
       fell on the edge of the window). */
    const double elapsed = (double)(now - fpsticks);
    fps = (fpsframecount > 0) ? ((double)fpsframecount * (double)yabsys.tickfreq) / elapsed : 0.0;
    vdp1fps = (vdp1fpsframecount > 0) ? ((double)vdp1fpsframecount * (double)yabsys.tickfreq) / elapsed : 0.0;
    emufps = ((double)emuframecount * (double)yabsys.tickfreq) / elapsed;
    fpsframecount = 0;
    vdp1fpsframecount = 0;
    emuframecount = 0;
    fpsticks = now;
  }
  /* The measurement stays exact (fractional); only the display is rounded
     to the nearest integer, so 59.94 Hz shows as 60 and 50 Hz as 50. */
  if (isAutoFrameSkip() == 0) {
    OSDPushMessage(OSDMSG_FPS, 1, "VDP2 %02.0f/%02.0f FPS", fps, target);
    OSDPushMessage(OSDMSG_VDP1_FPS, 1, "VDP1 %02.0f FPS", vdp1fps);
  } else if (YabauseAdaptiveSkipActive()) {
    /* Frames are dropped on purpose: VDP2 = frames really drawn, EMU =
       frames emulated per second (the speed of the emulation). */
    OSDPushMessage(OSDMSG_FPS, 1, "VDP2 %02.0f FPS (EMU %02.0f)", fps, emufps);
    OSDPushMessage(OSDMSG_VDP1_FPS, 1, "VDP1 %02.0f FPS", vdp1fps);
  } else {
    OSDPushMessage(OSDMSG_FPS, 1, "VDP2 %02.0f FPS", fps);
    OSDPushMessage(OSDMSG_VDP1_FPS, 1, "VDP1 %02.0f FPS", vdp1fps);
  }
}

void addVdp1Framecount (){
  vdp1fpsframecount++;
}

void dropFrameDisplay() {
  fpsframecount--;
  if (fpsframecount < -1) fpsframecount = -1;
}

u32 YabauseGetFrameCount() {
  return yabsys.frame_count;
}

//#define YAB_STATICS
void SyncCPUtoSCSP();
u64 g_m68K_dec_cycle = 0;


/* ---- Emulation par tranches (debogueur : pas sous l'image) ---------------
 * YabauseEmulate() n'est plus qu'un appel de YabauseEmulateSlice(-1). Une
 * tranche execute au plus maxDecilines pas de 1/DECILINE_STEP de ligne, puis
 * rend la main au milieu de l'image. L'appel suivant reprend la ou on s'est
 * arrete, sans refaire le debut d'image (RAZ des compteurs de cycles, entree
 * des manettes, son). Tant que sliceActive vaut 0 la fonction se comporte
 * exactement comme avant. Le cycle son de l'image en cours (scsp_*_cycles)
 * est garde ici entre deux tranches. */
int YabauseEmulate(void) {
   return YabauseEmulateSlice(-1);
}

int YabauseSliceIsMidFrame(void) {
   return sliceActive;
}

/* Position dans l'image : ligne * DECILINE_STEP + deciline. 0 entre deux
 * images (la trame suivante n'a pas commence). */
int YabauseSliceGetPosition(void) {
   return sliceActive ? (yabsys.LineCount * DECILINE_STEP + yabsys.DecilineCount) : 0;
}

int YabauseSliceGetLength(void) {
   return yabsys.MaxLineCount * DECILINE_STEP;
}

int YabauseSliceDecilinesPerLine(void) {
   return DECILINE_STEP;
}

/* Avance jusqu'a la position pos (voir YabauseSliceGetPosition) : le pas
 * numero pos n'est pas encore execute. pos = YabauseSliceGetLength() va
 * jusqu'a la fin de l'image. -1 si pos est derriere la position courante. */
int YabauseSliceRunTo(int pos) {
   const int cur = YabauseSliceGetPosition();
   if (pos < cur) return -1;
   if (pos == cur) return 0;
   if (pos > YabauseSliceGetLength()) pos = YabauseSliceGetLength();
   return YabauseEmulateSlice(pos - cur);
}

/* Position (apres le pas qui le declenche) du prochain evenement de ligne :
 * 0 debut de ligne visible (HBlank-OUT), 1 HBlank-IN, 2 VBlank-IN,
 * 3 VBlank-OUT. Strictement apres la position courante, ou -1 s'il n'y en a
 * plus dans cette image. */
int YabauseSliceNextEvent(int ev) {
   const int cur = YabauseSliceGetPosition();
   const int len = YabauseSliceGetLength();
   int step, line, pos;
   switch (ev) {
   case 0: step = HBLANKOUT_STEP; break;
   case 1: step = HBLANKIN_STEP; break;
   case 2: step = VBLANKIN_STEP; break;
   case 3: step = VBLANKOUT_STEP; break;
   default: return -1;
   }
   if (ev <= 1) {
      for (line = 0; line < yabsys.MaxLineCount; line++) {
         pos = line * DECILINE_STEP + step + 1;
         if (pos > cur) return pos;
      }
      return -1;
   }
   line = (ev == 2) ? yabsys.VBlankLineCount : (yabsys.MaxLineCount - 2);
   pos = line * DECILINE_STEP + step + 1;
   return (pos > cur && pos <= len) ? pos : -1;
}

int YabauseEmulateSlice(int maxDecilines) {
   int ret = 0;

   unsigned int m68kcycles;       // Integral M68k cycles per call
   unsigned int m68kcenticycles;  // 1/100 M68k cycles per call

   u32 scsp_frame_samples;
   u64 scsp_frame_cycles = sliceScspFrameCycles;
   u64 scsp_fed_cycles = sliceScspFedCycles;
   u64 cpu_emutime = 0;

   if (!sliceActive) {
   yabsys.frame_count++;

   /* Outputs that depend on time (SBom Joycard turbo / SLOW switch), before
      DoMovie() records the port data or replaces them with a movie's. */
   PerInputFrameUpdate();

   DoMovie();

   /* Ecriture differee du fichier de RAM de sauvegarde apres une ecriture
    * directe (hors fonctions BUP de haut niveau), voir memory.c. */
   BackupAutoFlush();

   /* SMPC SYSRES (0Dh) emis par le programme (voir SmpcSYSRES) : remise a
      zero de la machine comme le bouton Reset, au debut de la trame. */
   if (SmpcTakeSysres())
      YabauseResetMachine(1);

   MSH2->cycles = 0;
   MSH2->divcycles = 0;
   MSH2->frtcycles = 0;
   /* wdtcycles / WDTExec() is the same "last cycles" scheme as FRT: it
      must go back to 0 with cycles. It was left at last frame's value,
      so the first WDTExec() of each frame computed cycles - wdtcycles <
      0, i.e. about 2^32 cycles as an unsigned: an enabled watchdog /
      interval timer jumped and overflowed once per frame. */
   MSH2->wdtcycles = 0;
   // MSH2->depth = 0;
   // SSH2->depth = 0;
   SSH2->cycles = 0;
   SSH2->divcycles = 0;
   SSH2->frtcycles = 0;
   SSH2->wdtcycles = 0;
//   SH2OnFrame(MSH2);
//   SH2OnFrame(SSH2);
   TRACE_EMULATOR("YabauseEmulate");
   yabsys.LineCount = 0;
   yabsys.DecilineCount = 0;

   /* The sound thread gets its cycles line by line (see ScspSyncToLine in
      scsp.c) and the frame handshake with it is done at the end of the
      frame, once it has been given the whole frame. */
   scspSampleFrac += (u64)44100 * frameRateDen;
   scsp_frame_samples = (u32)(scspSampleFrac / frameRateNum);
   scspSampleFrac -= (u64)scsp_frame_samples * frameRateNum;
   /* the sound thread must know where this frame ends before it gets the
      first cycles of it */
   ScspSetFrameSamples(scsp_frame_samples);
   /* 256 68000 cycles (11.2896 MHz) per sample */
   scsp_frame_cycles = (u64)scsp_frame_samples * 256;
   scsp_fed_cycles = 0;
   sliceActive = 1;
   }

   while (yabsys.LineCount < yabsys.MaxLineCount && maxDecilines != 0)
   {
      if (maxDecilines > 0) maxDecilines--;
      PROFILE_START("Total Emulation");
      VIDCore->setupFrame();
#ifdef YAB_STATICS
		 u64 current_cpu_clock = YabauseGetTicks();
#endif

#ifdef YAB_STATICS
		 cpu_emutime += (YabauseGetTicks() - current_cpu_clock) * 1000000 / yabsys.tickfreq;
#endif
    if (yabsys.DecilineCount == HBLANKOUT_STEP)
    {
      PROFILE_START("hblankout");
      ScuSendHBlankOUT(); /* IRL2 de l'esclave retombe (voir scu.c) */
      Vdp1StartVisibleLine();
      Vdp2StartVisibleLine();
      PROFILE_STOP("hblankout");
    }
    if(yabsys.DecilineCount == HBLANKIN_IT_STEP) //Hblankin
    {
      // HBlankIN
      PROFILE_START("hblankin");
      Vdp2HBlankIN_It();
      PROFILE_STOP("hblankin");
    }
    if (yabsys.DecilineCount == (yabsys.IsPal ? SLAVE_HBLANKIN_STEP_PAL : SLAVE_HBLANKIN_STEP_NTSC))
      ScuSendSlaveHBlankIN(); /* IRL2 de l'esclave au vrai debut du H-Blank (voir scu.c) */
    if(yabsys.DecilineCount == HBLANKIN_STEP) //Hblankin
    {
      // HBlankIN
      PROFILE_START("hblankin");
      Vdp1HBlankIN();
      Vdp2HBlankIN();
      PROFILE_STOP("hblankin");
    }
    if ((yabsys.DecilineCount == VBLANKIN_IT_STEP) && (yabsys.LineCount == yabsys.VBlankLineCount))
    {

      PROFILE_START("vblankin");
      // VBlankIN
      SmpcINTBACKEnd();
      /* Once per frame: medal/ticket hopper sensor pulses and digital
         trackball nudge (no-op unless a PATOCAR/MICROMBC game is loaded). */
      PerHopperExec();
      PerTrackballExec();
      PerSfishExec();
      Vdp2VBlankIN_It();
      Vdp1VBlankIN_It();
      PROFILE_STOP("vblankin");
    }
    if ((yabsys.DecilineCount == VBLANKIN_STEP) && (yabsys.LineCount == yabsys.VBlankLineCount))
    {
      PROFILE_START("vblankin_out");
      Vdp2VBlankIN();
      Vdp1VBlankIN();
      PROFILE_STOP("vblankin_out");
      CheatDoPatches(MSH2);
    }

    if ((yabsys.DecilineCount == VBLANKOUT_IT_STEP) && (yabsys.LineCount == (yabsys.MaxLineCount-2))) {
      // VBlankOUT
      PROFILE_START("VDP2");
      Vdp2VBlankOUT_It();
      PROFILE_STOP("VDP2");
    }

    if ((yabsys.DecilineCount == VBLANKOUT_STEP) && (yabsys.LineCount == (yabsys.MaxLineCount-2))) {
      // VBlankOUT
      PROFILE_START("VDP2");
      Vdp2VBlankOUT();
      Vdp1VBlankOUT();
      PROFILE_STOP("VDP2");
    }

    THREAD_LOG("Unlock MSH2\n");

    /* SH-2 cycles of this deciline for the current clock (see
       SH2CyclesForDeciline) */
    int nb_cycles = SH2CyclesForDeciline(cycles[yabsys.DecilineCount][0][!yabsys.IsPal]);
    while (nb_cycles > 0) {
      /* Les deux SH-2 s'executent a tour de role, le maitre d'abord, par
         tranches de step_run cycles : un CPU peut donc voir une ecriture de
         l'autre jusqu'a une tranche "dans le futur". Les jeux dont la
         synchronisation maitre/esclave ne tolere pas cet ecart demandent une
         tranche plus courte (yabsys.sh2StepRun, voir stv.c). */
      const int step_run = (yabsys.sh2StepRun > 0) ? yabsys.sh2StepRun : MIN_STEP_RUN;
      int cycles_to_run = (nb_cycles >= step_run)?step_run:nb_cycles;
      nb_cycles -= cycles_to_run;
      sh2ExecuteSync(MSH2, cycles_to_run);
      if (yabsys.IsSSH2Running) {
        sh2ExecuteSync(SSH2, cycles_to_run);
      }
      if (drActive) DrSample(); /* instrumentation Device Reign */
      PROFILE_START("SCU");
      ScuExec(cycles_to_run);
      PROFILE_STOP("SCU");
    }

    {
      /* SMPC and CD block time of this deciline, in exact microseconds
         (see SubSystemUs) */
      const u32 sub_us = SubSystemUs(cycles[yabsys.DecilineCount][1][!yabsys.IsPal]);
      PROFILE_START("SMPC");
      SmpcExec(sub_us);
      PROFILE_STOP("SMPC");
      PROFILE_START("CDB");
      Cs2Exec(sub_us);
      PROFILE_STOP("CDB");
      /* NetLink modem (UART timings, call progress); returns at once
         when no NetLink cartridge is plugged in */
      NetlinkExec(sub_us);
    }
    // }
      // printf("Deciline %d line %d\n", yabsys.DecilineCount, yabsys.LineCount);
      yabsys.DecilineCount  = (yabsys.DecilineCount+1)%DECILINE_STEP;
      if (yabsys.DecilineCount == 0) {
        yabsys.LineCount++;
        {
          /* sound cycles up to the end of this line; the sum over the frame
             is exactly one frame of cycles */
          u64 target = scsp_frame_cycles * (u64)yabsys.LineCount / (u64)yabsys.MaxLineCount;
          if (target > scsp_fed_cycles) {
            ScspAddCycles(target - scsp_fed_cycles);
            scsp_fed_cycles = target;
          }
          /* keep the 68000 within a few lines of the SH2; at every line
             during an input movie, so that the 68000 and the SH-2 never run
             at the same time (deterministic replay, see movie.c) */
          if ((((yabsys.LineCount & 7) == 0) || ScspGetStrictSync()) && yabsys.LineCount < yabsys.MaxLineCount)
            ScspSyncToLine();
        }
      }
      PROFILE_STOP("Total Emulation");
   }

   if (yabsys.LineCount < yabsys.MaxLineCount) {
      /* tranche finie au milieu de l'image */
      sliceScspFrameCycles = scsp_frame_cycles;
      sliceScspFedCycles = scsp_fed_cycles;
      return ret;
   }
   sliceActive = 0;
   if (drActive) DrEndFrame(); /* instrumentation Device Reign */

   /* all of this frame's sound cycles have been handed out: wait for the
      sound thread to run them and release it for the next frame (the
      remainder covers a line count that changed during the frame) */
   if (scsp_fed_cycles < scsp_frame_cycles)
      ScspAddCycles(scsp_frame_cycles - scsp_fed_cycles);
   /* The sound thread sleeps on g_scsp_set_cyc_cond when it has run all the
      cycles it was given. The condition carries no state: a ScspAddCycles()
      signal sent between its check of newCycles and its wait is lost, and it
      then sleeps with the last cycles of the frame still queued -- while
      SyncCPUtoSCSP() below waits for it to reach the end of the frame.
      Deadlock (pthread builds: Linux, macOS, Android, libretro; seen in the
      first frames of a game). ScspSyncToLine() wakes it again until those
      cycles are run, as it already does every 8 lines during the frame. */
   ScspSyncToLine();
   SyncCPUtoSCSP();

   /* End of the emulated frame, sound thread included: lag frame
      accounting, snapshots and pause requests of the movie code. */
   MovieFrameEnd();
#if defined(HAVE_REWIND) && HAVE_REWIND
   RewindFrameEnd();
#endif

#if defined(HAVE_GDBSTUB) && HAVE_GDBSTUB
   /* Frame boundary: a GDB connection is accepted / Ctrl-C seen here. */
   GdbStubFrame();
#endif
#if defined(HAVE_SH2TRACE) && HAVE_SH2TRACE
   TraceFrame();
#endif

   syncVideoMode();
   FPSDisplay();

#ifdef SH2_HANG_WATCH
   /* One sample per frame is enough: the detector works on the deltas of the
      backward-branch counters, not on live PC sampling. */
   SH2HangWatchFrame(MSH2);
   if (yabsys.IsSSH2Running)
      SH2HangWatchFrame(SSH2);
#endif

#ifdef YAB_STATICS
   YuiMsg("CPUTIME = %" PRId64 " @ %d \n", cpu_emutime, yabsys.frame_count );
#if 1
   if (yabsys.frame_count >= 4000 ) {
     static FILE * pfm = NULL;
     if (pfm == NULL) {
#ifdef ANDROID
       pfm = fopen("/mnt/sdcard/cpu.txt", "w");
#else
       pfm = fopen("cpu.txt", "w");
#endif
     }
     if (pfm) {
       fprintf(pfm, "%d\t%" PRId64 "\n", yabsys.frame_count, cpu_emutime);
       fflush(pfm);
     }
     if( yabsys.frame_count >= 6100) {
       fclose(pfm);
       exit(0);
     }
   }
#endif
#endif

   return ret;
}


void SyncCPUtoSCSP() {
  //LOG("[SH2] WAIT SCSP");
    YabSemWait(g_scsp_ready);
    // YabThreadWake(YAB_THREAD_SCSP);
    YabSemPost(g_cpu_ready);
  //LOG("[SH2] START SCSP");
}

//////////////////////////////////////////////////////////////////////////////

void YabauseStartSlave(void) {
   if (yabsys.IsSSH2Running == 1) return;
   if (yabsys.emulatebios)
   {
      SH2MappedMemoryWriteLong(SSH2, 0xFFFFFFE0, 0xA55A03F1); // BCR1
      SH2MappedMemoryWriteLong(SSH2, 0xFFFFFFE4, 0xA55A00FC); // BCR2
      SH2MappedMemoryWriteLong(SSH2, 0xFFFFFFE8, 0xA55A5555); // WCR
      SH2MappedMemoryWriteLong(SSH2, 0xFFFFFFEC, 0xA55A0070); // MCR

      SH2MappedMemoryWriteWord(SSH2, 0xFFFFFEE0, 0x0000); // ICR
      SH2MappedMemoryWriteWord(SSH2, 0xFFFFFEE2, 0x0000); // IPRA
      SH2MappedMemoryWriteWord(SSH2, 0xFFFFFE60, 0x0F00); // IPRB : FRT niveau 15
      SH2MappedMemoryWriteWord(SSH2, 0xFFFFFE62, 0x6061); // VCRA
      SH2MappedMemoryWriteWord(SSH2, 0xFFFFFE64, 0x6263); // VCRB
      SH2MappedMemoryWriteWord(SSH2, 0xFFFFFE66, 0x6465); // VCRC
      SH2MappedMemoryWriteWord(SSH2, 0xFFFFFE68, 0x6600); // VCRD
      SH2MappedMemoryWriteWord(SSH2, 0xFFFFFEE4, 0x6869); // VCRWDT
      SH2MappedMemoryWriteLong(SSH2, 0xFFFFFFA8, 0x0000006C); // VCRDMA1
      SH2MappedMemoryWriteLong(SSH2, 0xFFFFFFA0, 0x0000006D); // VCRDMA0
      SH2MappedMemoryWriteLong(SSH2, 0xFFFFFF0C, 0x0000006E); // VCRDIV
      /* TIER est un registre 8 bits (SH7604 Hardware Manual 11.2.4 et
         annexe A) : ICIE = 1 (capture d'entree FRT, ST-202 4.4), bit 0
         toujours a 1. Il etait ecrit en acces long en FFFFFE10, ce qui
         touche aussi FTCSR, FRCH et FRCL sur la console. */
      SH2MappedMemoryWriteByte(SSH2, 0xFFFFFE10, 0x81); // TIER

      /* Cache de l'esclave purge puis active (CCR = 10H puis 01H, sequence
         de ST-TECH-28 6.2 (1) et du SH7604 Hardware Manual, chapitre 8),
         comme pour le maitre au lancement du jeu (YAB_ENABLE_MSH2_CACHE_AT_BOOT).
         Apres le reset, CCR = 00H (SH7604 Hardware Manual 8.2) : sans cela l'esclave executait le code du
         jeu cache inactif, chaque lecture d'instruction allant en Work RAM-H,
         plusieurs fois plus lentement que sur la console.

         Ishin no Arashi (T-7645G) et Yuukyuu Gensoukyoku Ensemble (T-27808G),
         ecran noir au premier lancement : la commande 08H de l'esclave
         (initialisation, 060583D2) construit trois tables de 400H octets a
         partir de 060EF138 (0605833E) ; elles debordent sur la file
         maitre->esclave qui commence en 060EF538. Le maitre y ecrit la trame
         suivante (30H, 0, 4, puis 2CH en 260EF550) une ligne apres l'envoi de
         la commande 08H. Cache inactif, l'esclave n'avait pas encore ecrit la
         premiere ligne de ses tables : il ecrasait la file apres le maitre,
         la commande 2CH devenait 08090A0BH, relue comme une nouvelle
         commande 08H au premier retour au debut de la file ; la
         reinitialisation ecrasait les commandes suivantes, la commande 4
         (liste VDP1, pose 060FFCA8) n'etait plus jamais executee et le
         maitre attendait l'image en 0604C394. Le jeu ne passait qu'en le
         lancant apres un autre jeu du meme moteur, l'esclave ayant garde son
         cache actif. ST-202 et ST-TECH-28 (4.4) ne donnent pas CCR pour
         l'esclave ; la valeur se deduit du temps que le jeu suppose. */
      OnchipWriteByte(SSH2, 0x092, 0x10); // CCR : CP = 1 (purge)
      OnchipWriteByte(SSH2, 0x092, 0x01); // CCR : CE = 1 (cache actif, 4 voies)

      SH2GetRegisters(SSH2, &SSH2->regs);
      SSH2->regs.R[15] = Cs2GetSlaveStackAdress();
      SSH2->regs.VBR = 0x06000400;
      SSH2->regs.PC = SH2MappedMemoryReadLong(SSH2, 0x06000250);
      /* Filet de securite : si le jeu a explicitement remis l'entree a 0,
         on parque l'esclave sur la boucle installee par BiosInit() plutot
         que de le lancer a l'adresse 0. */
      if (SSH2->regs.PC == 0)
         SSH2->regs.PC = 0x06000614;
      if (SH2MappedMemoryReadLong(SSH2, 0x060002AC) != 0)
         SSH2->regs.R[15] = SH2MappedMemoryReadLong(SSH2, 0x060002AC);

      SSH2->regs.SR.part.I = 0;
      SH2SetRegisters(SSH2, &SSH2->regs);
   }
   else {
     SH2PowerOn(SSH2);
     SH2GetRegisters(SSH2, &SSH2->regs);
     SSH2->regs.PC = 0x20000200;
     SH2SetRegisters(SSH2, &SSH2->regs);

   }

   yabsys.IsSSH2Running = 1;
}

//////////////////////////////////////////////////////////////////////////////

void YabauseStopSlave(void) {
   if (yabsys.IsSSH2Running == 0) return;
   SH2Reset(SSH2);
   yabsys.IsSSH2Running = 0;
}

//////////////////////////////////////////////////////////////////////////////

u64 YabauseGetTicks(void) {
#ifdef WIN32
    LARGE_INTEGER ticks;
    if (!QueryPerformanceCounter(&ticks))
    {
        YuiMsg("GetCounter failed!\n");
    }
    return ticks.QuadPart;
#elif defined(_arch_dreamcast)
   return (u64) timer_ms_gettime64();
#elif defined(GEKKO)
   return gettime();
#elif defined(PSP)
   return sceKernelGetSystemTimeWide();
#elif defined(ANDROID)
	struct timespec clock_time;
	clock_gettime(CLOCK_REALTIME , &clock_time);
	return (u64)clock_time.tv_sec * 1000000 + clock_time.tv_nsec/1000;
#elif defined(HAVE_GETTIMEOFDAY)
   struct timeval tv;
   gettimeofday(&tv, NULL);
   return (u64)tv.tv_sec * 1000000 + tv.tv_usec;
#elif defined(HAVE_LIBSDL)
   return (u64)SDL_GetTicks();
#endif
}

//////////////////////////////////////////////////////////////////////////////

void YabauseSetVideoFormat(int type) {
   if (Vdp2Regs == NULL) return;
   yabsys.IsPal = (type == VIDEOFORMATTYPE_PAL);
   yabsys.MaxLineCount = type ? 313 : 263;
#ifdef WIN32
   QueryPerformanceFrequency((LARGE_INTEGER *)&yabsys.tickfreq);
#elif defined(_arch_dreamcast)
   yabsys.tickfreq = 1000;
#elif defined(GEKKO)
   yabsys.tickfreq = secs_to_ticks(1);
#elif defined(PSP)
   yabsys.tickfreq = 1000000;
#elif defined(ANDROID)
   yabsys.tickfreq = 1000000;
#elif defined(HAVE_GETTIMEOFDAY)
   yabsys.tickfreq = 1000000;
#elif defined(HAVE_LIBSDL)
   yabsys.tickfreq = 1000;
#endif
   /* NTSC: 60/1.001 Hz, PAL: 50 Hz, kept as an exact fraction. */
   if (type) {
      frameRateNum = 50;
      frameRateDen = 1;
   } else {
      frameRateNum = 60000;
      frameRateDen = 1001;
   }
   yabsys.OneFrameTime = (yabsys.tickfreq * frameRateDen) / frameRateNum;
   frameTimeRem = (yabsys.tickfreq * frameRateDen) % frameRateNum;
   frameTimeFrac = 0;
   scspSampleFrac = 0;
   subUsFrac = 0;
   sh2CycleFrac = 0;
   /* TVSTAT bit 0 (PAL) is how a game learns which video standard it is
      running on. An OR can only ever set it: once the bit is 1 it stays 1,
      and VIDEOFORMATTYPE_NTSC is 0, so the NTSC branch of every caller ORs
      nothing and cannot undo it. Vdp2Reset() then preserves the bit
      deliberately (TVSTAT &= 0x1), so a single PAL pass pins the flag for
      the rest of the session and an NTSC disc keeps reporting PAL.
      Assign the bit instead of OR-ing it. */
   Vdp2Regs->TVSTAT = (Vdp2Regs->TVSTAT & ~0x1) | (type & 0x1);
   ScspChangeVideoFormat(type);
   YabauseChangeTiming(yabsys.CurSH2FreqType);
}

//////////////////////////////////////////////////////////////////////////////

void YabauseSetSkipframe(int skipframe) {
   yabsys.skipframe = skipframe;
}

//////////////////////////////////////////////////////////////////////////////

void YabauseSpeedySetup(void)
{
   u32 data;
   int i;

   if (yabsys.emulatebios)
      BiosInit(MSH2);
   else
   {
      // Setup the vector table area, etc.(all bioses have it at 0x00000600-0x00000810)
      for (i = 0; i < 0x210; i+=4)
      {
         data = SH2MappedMemoryReadLong(MSH2, 0x00000600+i);
         SH2MappedMemoryWriteLong(MSH2, 0x06000000+i, data);
      }

      // Setup the bios function pointers, etc.(all bioses have it at 0x00000820-0x00001100)
      for (i = 0; i < 0x8E0; i+=4)
      {
         data = SH2MappedMemoryReadLong(MSH2, 0x00000820+i);
         SH2MappedMemoryWriteLong(MSH2, 0x06000220+i, data);
      }

      // I'm not sure this is really needed
      for (i = 0; i < 0x700; i+=4)
      {
         data = SH2MappedMemoryReadLong(MSH2, 0x00001100+i);
         SH2MappedMemoryWriteLong(MSH2, 0x06001100+i, data);
      }

      // Fix some spots in 0x06000210-0x0600032C area
      SH2MappedMemoryWriteLong(MSH2, 0x06000234, 0x000002AC);
      SH2MappedMemoryWriteLong(MSH2, 0x06000238, 0x000002BC);
      SH2MappedMemoryWriteLong(MSH2, 0x0600023C, 0x00000350);
      SH2MappedMemoryWriteLong(MSH2, 0x06000240, 0x32524459);
      SH2MappedMemoryWriteLong(MSH2, 0x0600024C, 0x00000000);
      SH2MappedMemoryWriteLong(MSH2, 0x06000268, SH2MappedMemoryReadLong(MSH2, 0x00001344));
      SH2MappedMemoryWriteLong(MSH2, 0x0600026C, SH2MappedMemoryReadLong(MSH2, 0x00001348));
      SH2MappedMemoryWriteLong(MSH2, 0x0600029C, SH2MappedMemoryReadLong(MSH2, 0x00001354));
      SH2MappedMemoryWriteLong(MSH2, 0x060002C4, SH2MappedMemoryReadLong(MSH2, 0x00001104));
      SH2MappedMemoryWriteLong(MSH2, 0x060002C8, SH2MappedMemoryReadLong(MSH2, 0x00001108));
      SH2MappedMemoryWriteLong(MSH2, 0x060002CC, SH2MappedMemoryReadLong(MSH2, 0x0000110C));
      SH2MappedMemoryWriteLong(MSH2, 0x060002D0, SH2MappedMemoryReadLong(MSH2, 0x00001110));
      SH2MappedMemoryWriteLong(MSH2, 0x060002D4, SH2MappedMemoryReadLong(MSH2, 0x00001114));
      SH2MappedMemoryWriteLong(MSH2, 0x060002D8, SH2MappedMemoryReadLong(MSH2, 0x00001118));
      SH2MappedMemoryWriteLong(MSH2, 0x060002DC, SH2MappedMemoryReadLong(MSH2, 0x0000111C));
      SH2MappedMemoryWriteLong(MSH2, 0x06000328, 0x000004C8);
      SH2MappedMemoryWriteLong(MSH2, 0x0600032C, 0x00001800);

      // Fix SCU interrupts
      for (i = 0; i < 0x80; i+=4)
         SH2MappedMemoryWriteLong(MSH2, 0x06000A00+i, 0x0600083C);
   }

   // Set the cpu's, etc. to sane states

   // Set CD block to a sane state
   Cs2Area->reg.HIRQ = 0xFC1;
   Cs2Area->isdiskchanged = 0;
   Cs2Area->reg.CR1 = (Cs2Area->status << 8) | ((Cs2Area->options & 0xF) << 4) | (Cs2Area->repcnt & 0xF);
   Cs2Area->reg.CR2 = (Cs2Area->ctrladdr << 8) | Cs2Area->track;
   Cs2Area->reg.CR3 = (Cs2Area->index << 8) | ((Cs2Area->FAD >> 16) & 0xFF);
   Cs2Area->reg.CR4 = (u16) Cs2Area->FAD;
   Cs2Area->satauth = 4;

   // Set Master SH2 registers accordingly
   SH2GetRegisters(MSH2, &MSH2->regs);
   for (i = 0; i < 15; i++)
      MSH2->regs.R[i] = 0x00000000;
   MSH2->regs.R[15] = 0x06002000;
   MSH2->regs.SR.all = 0x00000000;
   MSH2->regs.GBR = 0x00000000;
   MSH2->regs.VBR = 0x06000000;
   MSH2->regs.MACH = 0x00000000;
   MSH2->regs.MACL = 0x00000000;
   MSH2->regs.PR = 0x00000000;
   SH2SetRegisters(MSH2, &MSH2->regs);

   // Set SCU registers to sane states
   ScuRegs->D1AD = ScuRegs->D2AD = 0;
   ScuRegs->D0EN = 0x101;
   ScuRegs->IST = 0x2006;
   ScuRegs->AIACK = 0x1;
   ScuRegs->ASR0 = ScuRegs->ASR1 = 0x1FF01FF0;
   ScuRegs->AREF = 0x1F;
   ScuRegs->RSEL = 0x1;

   // Set SMPC registers to sane states
   SmpcRegs->COMREG = 0x10;
   SmpcInternalVars->resd = 0;
   SmpcInternalVars->sndres = 0; /* le BIOS a demarre le CPU son */

   // Set VDP1 registers to sane states
   Vdp1Regs->EDSR = 3;
   Vdp1Regs->localX = 160;
   Vdp1Regs->localY = 112;
   Vdp1Regs->systemclipX2 = 319;
   Vdp1Regs->systemclipY2 = 223;

   // Set VDP2 registers to sane states
   memset(Vdp2Regs, 0, sizeof(Vdp2));
   Vdp2Regs->TVMD = 0x8000;
   /* TVSTAT bit 0 (PAL) : le memset ci-dessus l'effacait. Le demarrage par
      YabauseInit() le retablit ensuite avec YabauseSetVideoFormat(), mais pas
      YabauseReset() ni Cs2ForceCloseTray() (image ouverte en cours
      d'emulation) : un disque PAL demarrait alors sur une machine cadencee a
      50 Hz qui se declarait NTSC. On garde le bit du standard courant. */
   Vdp2Regs->TVSTAT = 0x020A | (yabsys.IsPal ? 0x0001 : 0x0000);
   Vdp2Regs->CYCA0L = 0x0F44;
   Vdp2Regs->CYCA0U = 0xFFFF;
   Vdp2Regs->CYCA1L = 0xFFFF;
   Vdp2Regs->CYCA1U = 0xFFFF;
   Vdp2Regs->CYCB0L = 0xFFFF;
   Vdp2Regs->CYCB0U = 0xFFFF;
   Vdp2Regs->CYCB1L = 0xFFFF;
   Vdp2Regs->CYCB1U = 0xFFFF;
   Vdp2Regs->BGON = 0x0001;
   Vdp2Regs->PNCN0 = 0x8000;
   Vdp2Regs->MPABN0 = 0x0303;
   Vdp2Regs->MPCDN0 = 0x0303;
   Vdp2Regs->ZMXN0.all = 0x00010000;
   Vdp2Regs->ZMYN0.all = 0x00010000;
   Vdp2Regs->ZMXN1.all = 0x00010000;
   Vdp2Regs->ZMYN1.all = 0x00010000;
   Vdp2Regs->BKTAL = 0x4000;
   Vdp2Regs->SPCTL = 0x0020;
   Vdp2Regs->PRINA = 0x0007;
   Vdp2Regs->CLOFEN = 0x0001;
   Vdp2Regs->COAR = 0x0200;
   Vdp2Regs->COAG = 0x0200;
   Vdp2Regs->COAB = 0x0200;
}

//////////////////////////////////////////////////////////////////////////////

int YabauseQuickLoadGame(void)
{
   partition_struct * lgpartition;
   u8 *buffer;
   u32 addr;
   u32 size;
   u32 blocks;
   unsigned int i, i2;
   dirrec_struct dirrec;
   char ipproduct[11];

   Cs2Area->outconcddev = Cs2Area->filter + 0;
   Cs2Area->outconcddevnum = 0;
   Cs2Area->cdi->ReadTOC(Cs2Area->TOC);


   /* cdip -- le SYSTEM ID du disque : 1st read address (F0H), STACK-M (E8H),
      STACK-S (ECH) -- n'est renseigne QUE par Cs2GetIP().

      Or les trois appelants de cette fonction font, dans cet ordre :
          YabauseQuickLoadGame();
          if (Cs2GetRegionID() >= 0xA) ...
      c'est-a-dire le chargement AVANT la lecture du SYSTEM ID. Au demarrage a
      froid, cdip sort tout juste du calloc() de Cs2Init() et vaut encore
      entierement zero quand on arrive ici : l'appel a Cs2ChangeCDCore() fait
      depuis Cs2Init() ne remplit rien, car il precede Cs2Reset(), donc tous les
      blocs CD ont encore size == 0 au lieu de -1, Cs2AllocateBlock() echoue et
      Cs2GetIP() ressort sans avoir rien lu.

      Consequence en BIOS emule : plus bas,
          MSH2->regs.PC    = Cs2GetMasterExecutionAdress();  -> 0
          MSH2->regs.R[15] = Cs2GetMasterStackAdress();      -> 0
      car cdip n'est pas NULL et ces accesseurs renvoyaient donc le champ, pas
      leur valeur de repli. Le maitre part a l'adresse 0 avec une pile nulle :
      rien ne s'execute, VDP1 ne dessine jamais, l'ecran reste noir pendant que
      VDP2 continue a compter ses trames.

      Cela ne se voyait pas toujours : Cs2ForceCloseTray() appelle
      Cs2ChangeCDCore(), donc Cs2GetRegionID(), AVANT YabauseQuickLoadGame() --
      une fermeture de tiroir remplissait cdip a temps. D'ou un BIOS emule qui
      "marche parfois". */
   Cs2GetIP(1);

   // read in lba 0/FAD 150
   if ((lgpartition = Cs2ReadUnFilteredSector(150)) == NULL)
      return -1;

   // Make sure we're dealing with a saturn game
   buffer = lgpartition->block[lgpartition->numblocks - 1]->data;

   YabauseSpeedySetup();

   if (memcmp(buffer, "SEGA SEGASATURN", 15) == 0)
   {
      /* Numero de produit, SYSTEM ID offset 20H (ST-040-R4, table 4.1).
         Il faut le copier MAINTENANT : plus bas, "buffer" est reaffecte a
         chaque secteur lu puis le bloc CD est rendu par Cs2FreeBlock(), si
         bien qu'au moment des tests par jeu il ne designe plus l'IP mais le
         dernier secteur du 1st read file dans un bloc deja libere. */
      memcpy(ipproduct, buffer + 0x20, 10);
      ipproduct[10] = '\0';

      // figure out how many more sectors we need to read
      size = (buffer[0xE0] << 24) |
             (buffer[0xE1] << 16) |
             (buffer[0xE2] << 8) |
              buffer[0xE3];
      blocks = size >> 11;
      if ((size % 2048) != 0)
         blocks++;

      /* IP SIZE (ST-040-R4-051795 / TECH#11, offset E0H) : "Range 1000H to
         8000H". La zone systeme du disque fait exactement 16 secteurs de
         2048 octets = 8000H, et l'IP y est contenu en entier.

         Charger les 16 secteurs est donc toujours un sur-ensemble de l'IP
         legal : on ne peut ni tronquer un jeu, ni sortir de la zone
         systeme. C'est ce que faisait le code d'origine ; l'etiquette
         "Lastbronx" etait trompeuse, ce n'est pas un contournement propre
         a un jeu.

         Prendre max(taille_lue, 8000H) etait en revanche dangereux : le
         champ E0H n'est pas fiable sur les disques non conformes
         (homebrew, compilations, images reconstruites), et une valeur
         aberrante faisait lire des secteurs au-dela de LBA 15 -- le
         descripteur ISO9660 et les tables de chemins -- puis les recopier
         en 6002000H et suivants, voire echouer la lecture et faire
         remonter YAB_ERR_CANNOTINIT. */
      if (size > 16 * 2048)
         LOG("IP size %08X hors specification (1000H-8000H), borne a 8000H\n", size);
      size = 16 * 2048;
      blocks = 16;

      // Figure out where to load the first program
      addr = (buffer[0xF0] << 24) |
             (buffer[0xF1] << 16) |
             (buffer[0xF2] << 8) |
              buffer[0xF3];

      // Free Block
      lgpartition->size = 0;
      Cs2FreeBlock(lgpartition->block[lgpartition->numblocks - 1]);
      lgpartition->blocknum[lgpartition->numblocks - 1] = 0xFF;
      lgpartition->numblocks = 0;

      // Copy over ip to 0x06002000
      for (i = 0; i < blocks; i++)
      {
         if ((lgpartition = Cs2ReadUnFilteredSector(150+i)) == NULL)
            return -1;

         buffer = lgpartition->block[lgpartition->numblocks - 1]->data;

         if (size >= 2048)
         {
            for (i2 = 0; i2 < 2048; i2++)
               SH2MappedMemoryWriteByte(MSH2, 0x06002000 + (i * 0x800) + i2, buffer[i2]);
         }
         else
         {
            for (i2 = 0; i2 < size; i2++)
               SH2MappedMemoryWriteByte(MSH2, 0x06002000 + (i * 0x800) + i2, buffer[i2]);
         }

         size -= 2048;

         // Free Block
         lgpartition->size = 0;
         Cs2FreeBlock(lgpartition->block[lgpartition->numblocks - 1]);
         lgpartition->blocknum[lgpartition->numblocks - 1] = 0xFF;
         lgpartition->numblocks = 0;
      }

      SH2WriteNotify(MSH2, 0x6002000, blocks<<11);

      // Ok, now that we've loaded the ip, now it's time to load the
      // First Program

      // Figure out where the first program is located
      if ((lgpartition = Cs2ReadUnFilteredSector(166)) == NULL)
         return -1;

      // Figure out root directory's location

      // Retrieve directory record's lba
      Cs2CopyDirRecord(lgpartition->block[lgpartition->numblocks - 1]->data + 0x9C, &dirrec);

      // Free Block
      lgpartition->size = 0;
      Cs2FreeBlock(lgpartition->block[lgpartition->numblocks - 1]);
      lgpartition->blocknum[lgpartition->numblocks - 1] = 0xFF;
      lgpartition->numblocks = 0;

      // Now then, fetch the root directory's records
      if ((lgpartition = Cs2ReadUnFilteredSector(dirrec.lba+150)) == NULL)
         return -1;

      buffer = lgpartition->block[lgpartition->numblocks - 1]->data;

      // Skip the first two records, read in the last one
      for (i = 0; i < 3; i++)
      {
         Cs2CopyDirRecord(buffer, &dirrec);
         buffer += dirrec.recordsize;
      }

      size = dirrec.size;
      blocks = size >> 11;
      if ((dirrec.size % 2048) != 0)
         blocks++;

      // Free Block
      lgpartition->size = 0;
      Cs2FreeBlock(lgpartition->block[lgpartition->numblocks - 1]);
      lgpartition->blocknum[lgpartition->numblocks - 1] = 0xFF;
      lgpartition->numblocks = 0;

      /* 1st READ ADDRESS a 0 : "Transfer is not performed when 0H"
         (ST-040-R4, 4.3). On le chargeait quand meme, en 00000000H. */
      if (addr == 0)
         blocks = 0;

      // Copy over First Program to addr
      for (i = 0; i < blocks; i++)
      {
         if ((lgpartition = Cs2ReadUnFilteredSector(150+dirrec.lba+i)) == NULL)
            return -1;

         buffer = lgpartition->block[lgpartition->numblocks - 1]->data;

         if (size >= 2048)
         {
            for (i2 = 0; i2 < 2048; i2++)
               SH2MappedMemoryWriteByte(MSH2, addr + (i * 0x800) + i2, buffer[i2]);
         }
         else
         {
            for (i2 = 0; i2 < size; i2++)
               SH2MappedMemoryWriteByte(MSH2, addr + (i * 0x800) + i2, buffer[i2]);
         }

         size -= 2048;

         // Free Block
         lgpartition->size = 0;
         Cs2FreeBlock(lgpartition->block[lgpartition->numblocks - 1]);
         lgpartition->blocknum[lgpartition->numblocks - 1] = 0xFF;
         lgpartition->numblocks = 0;
      }

      if (blocks != 0)
         SH2WriteNotify(MSH2, addr, blocks<<11);

      // Now setup SH2 registers to start executing at ip code
      SH2GetRegisters(MSH2, &MSH2->regs);
      /* Numeros de vecteur des modules integres du SH-2 maitre, tels que
         le boot ROM les laisse : Saturn System Library User's Guide
         (ST-162-R1, "Master SH2 Vector Initial Settings") :
            60H-63H SCI, 64H FRT capture d'entree, 65H FRT comparaison,
            66H FRT debordement, 68H WDT, 69H BSC, 6CH DMAC voie 1,
            6DH DMAC voie 0, 6EH DIVU.
         Seuls VCRC (capture 64H, mais comparaison a 0) et VCRWDT etaient
         poses : un jeu qui utilise la comparaison du FRT, la DMAC ou le DIVU
         par interruption recevait le vecteur 0 (entree 6000000H de la table,
         le rte par defaut de BiosInit) au lieu de son gestionnaire.
         Double Switch (T-16207H) installe son gestionnaire en 65H
         (SYS_SETSINT) ; il n'etait jamais appele, le compteur qu'il
         incremente (06047D50) restait a 0 et le maitre l'attendait sans fin
         en 06011792 (ecran noir). L'esclave recoit deja ces valeurs dans
         YabauseStartSlave(). */
      MSH2->onchip.VCRA = 0x6061;
      MSH2->onchip.VCRB = 0x6263;
      MSH2->onchip.VCRC = 0x6465;
      MSH2->onchip.VCRD = 0x6600;
      MSH2->onchip.VCRWDT = 0x6869;
      MSH2->onchip.VCRDMA0 = 0x6D;
      MSH2->onchip.VCRDMA1 = 0x6C;
      MSH2->onchip.VCRDIV = 0x6E;
      MSH2->onchip.IPRB = 0x0F00;
      /* ICR.VECMD (bit 0) : 0 = auto-vecteur, 1 = vecteur fourni par le
         peripherique externe. Sur Saturn c'est le SCU qui presente le numero
         de vecteur sur le bus, et le boot ROM met donc VECMD a 1 -- ce que le
         demarrage rapide court-circuite, puisqu'il n'execute jamais le boot
         ROM.

         Avec VECMD a 0, SH2EvaluateInterrupt() prend la branche auto-vecteur :
             intVector = 0x40 + (irl >> 1)
         Le VBlank OUT, presente par le SCU au niveau 14 avec le vecteur 41H,
         partait donc sur le vecteur 47H (System Manager). Le BIOS emule
         construit une table 1 pour 1 en 6000A00H, si bien que le jeu tombait
         sur le rts par defaut au lieu de son propre gestionnaire.

         Pire : ScuAcceptInterrupt() n'est appele QUE dans la branche vecteur
         externe. Le verrou currentInterrupt du SCU n'etait donc jamais relache,
         et ScuTestInterruptMask() ressortait aussitot ("if (currentInterrupt <=
         i) return;") pour toutes les interruptions suivantes. Une seule
         interruption etait delivree sur toute la partie.

         Le vrai BIOS n'etait pas touche : ses vecteurs 40H a 5FH pointent tous
         sur un repartiteur commun qui relit l'etat du SCU, donc arriver par le
         mauvais vecteur ne se voyait pas. */
      MSH2->onchip.ICR |= 0x0001;
      /* Point d'entree : le groupe des codes de zone, en 6002E00H, et NON
         l'adresse du 1st read.

         ST-040-R4 (Disc Format Standards Specification Sheet) :
         - table 4.1 : l'IP est SYSTEM ID (100H), code de securite (D00H),
           groupe des codes de zone (20H a 100H), puis l'AIP. Le groupe des
           codes de zone commence donc en 6002000H + 100H + D00H = 6002E00H ;
         - 4.6 : l'AIP "is executed immediately after the area code is
           executed", les codes de zone se terminant chacun par un saut vers
           le suivant puis vers l'AIP ;
         - 4.7 : "When the 1st Read Address is set, the 1st Read File is read
           but not executed." C'est l'AIP qui decide ou continuer.

         Le BIOS emule sautait directement au 1st read et sautait l'AIP.
         Virtua Cop (MK-81015) : son AIP saute en 6004000H, au milieu du 1st
         read file charge en 6003C00H. Le debut de ce fichier (6003C00H) est
         un chargeur qui n'est jamais execute sur console : il recopie par le
         DMAC du SH-2 des donnees de la WORK RAM-L (00278000H, 002F4000H) en
         6004000H et 60C0000H. En BIOS emule ces zones sont vides : le
         programme etait ecrase par des zeros, puis le saut en 6004000H
         tombait sur une instruction invalide et le maitre restait dans la
         boucle d'exception en 600060AH (VDP1 a 0 image/s, ecran noir).

         Le code de securite (100H-DFFH) n'est pas execute : c'est le boot
         ROM qui l'utilise pour afficher le logo. */
      MSH2->regs.PC = Cs2GetMasterExecutionAdress();
      MSH2->regs.R[15] = Cs2GetMasterStackAdress();
      SH2SetRegisters(MSH2, &MSH2->regs);
#if YAB_ENABLE_MSH2_CACHE_AT_BOOT
      OnchipWriteByte(MSH2, 0x092, 0x01); // CCR: CE=1 (cache enable), matches real boot ROM
#endif

      Cs2InitializeCDSystem();
      Cs2Area->reg.CR1 = 0x48fc;
      Cs2Area->reg.CR2 = 0x0;
      Cs2Area->reg.CR3 = 0x0;
      Cs2Area->reg.CR4 = 0x0;
      Cs2ResetSelector();
      Cs2GetToc();

      // LANGRISSER Dramatic Edition #531 (Japan, product code T-2507G --
      // Japan-exclusive release, no other region to worry about).
      // This game uses Color ram data written by BIOS
      // So it need to write them before start game on no bios mode.
      // Was applied unconditionally to every game in emulatebios mode;
      // gated to the actual game via the IP.BIN product number (offset
      // 0x20, per the Disc Format Standards Specification Sheet) so
      // other games' boot-time color RAM isn't clobbered with values
      // that only make sense for this one.
      if (strncmp(ipproduct, "T-2507G", 7) == 0)
      {
      Vdp2WriteWord(MSH2, NULL, 0x0E,0); // set color mode to 0
      Vdp2ColorRamWriteWord(MSH2, Vdp2ColorRam, 0x0, 0x8000);
      Vdp2ColorRamWriteWord(MSH2, Vdp2ColorRam, 0x2, 0x9908);
      Vdp2ColorRamWriteWord(MSH2, Vdp2ColorRam, 0x4, 0xCA94);
      Vdp2ColorRamWriteWord(MSH2, Vdp2ColorRam, 0x6, 0xF39C);
      Vdp2ColorRamWriteWord(MSH2, Vdp2ColorRam, 0x8, 0xFBDE);
      Vdp2ColorRamWriteWord(MSH2, Vdp2ColorRam, 0xA, 0xFB16);
      Vdp2ColorRamWriteWord(MSH2, Vdp2ColorRam, 0xC, 0x9084);
      Vdp2ColorRamWriteWord(MSH2, Vdp2ColorRam, 0xE, 0xF20C);
      Vdp2ColorRamWriteWord(MSH2, Vdp2ColorRam, 0x10, 0xF106);
      Vdp2ColorRamWriteWord(MSH2, Vdp2ColorRam, 0x12, 0xF18A);
      Vdp2ColorRamWriteWord(MSH2, Vdp2ColorRam, 0x14, 0xB9CE);
      Vdp2ColorRamWriteWord(MSH2, Vdp2ColorRam, 0x16, 0xA14A);
      Vdp2ColorRamWriteWord(MSH2, Vdp2ColorRam, 0x18, 0xE318);
      Vdp2ColorRamWriteWord(MSH2, Vdp2ColorRam, 0x1A, 0xEB5A);
      Vdp2ColorRamWriteWord(MSH2, Vdp2ColorRam, 0x1C, 0xF39C);
      Vdp2ColorRamWriteWord(MSH2, Vdp2ColorRam, 0x1E, 0xFBDE);
      Vdp2ColorRamWriteWord(MSH2, Vdp2ColorRam, 0xFF, 0x0000);
      }

      /* Initialisation de la VRAM VDP1. Ce n'est PAS un contournement pour
         Radiant Silvergun : c'est une tache du boot ROM, qui laisse la
         liste de commandes terminee avant de rendre la main au jeu.

         Une table de commandes fait 20H octets et son premier mot est
         CMDCTRL, dont le bit 15 est le bit de fin de liste. Ecrire 8000H
         tous les 20H marque donc chaque emplacement comme "fin de liste".

         Sans cela la VRAM VDP1 sort de YabauseResetNoLoad() entierement a
         zero : CMDCTRL = 0000H, soit "dessin de sprite normal, saut au
         suivant", sans aucun code de fin. Des que le jeu arme PTMR, le
         parcours de vdp1.c (while (!(command & 0x8000) ...)) deroule des
         milliers de commandes nulles et n'atteint jamais la fin de liste :
         aucune trame VDP1 ne se termine, le compteur VDP1 reste a 0 et
         l'ecran reste noir, pendant que VDP2 continue a compter ses trames.

         Le reserver a un seul numero de produit privait tous les autres
         jeux de cette initialisation. */
      for (int i = 0; i < 0x80000; i += 0x20) {
        Vdp1RamWriteWord(NULL, Vdp1Ram, i, 0x8000);
      }

   }
   else
   {
      // Ok, we're not. Time to bail!

      // Free Block
      lgpartition->size = 0;
      Cs2FreeBlock(lgpartition->block[lgpartition->numblocks - 1]);
      lgpartition->blocknum[lgpartition->numblocks - 1] = 0xFF;
      lgpartition->numblocks = 0;

      return -1;
   }

   return 0;
}

//////////////////////////////////////////////////////////////////////////////

//////////////////////////////////////////////////////////////////////////////

/* The frame limiter only concerns the host: switching it on or off must not
   change what the emulated machine does. Both functions used to call
   YabauseSetVideoFormat(), which clears the cycle / microsecond / sample
   fractions carried between frames and puts the line counters back to 0
   (YabauseChangeTiming), i.e. it shifted the emulated timing each time the
   limiter was toggled: an input movie recorded or replayed across a toggle
   (fast forward) no longer matched. Only the host deadline is reset. */
void EnableAutoFrameSkip(void)
{
   autoframeskipenab = 1;
   nextFrameTime = 0;
   frameTimeFrac = 0;
}

int isAutoFrameSkip(void)
{
   return autoframeskipenab;
}

/* Automatic display skip, see yabause.h. The limiter is "off" when the
   automatic frame skip flag is set (vsync OFF) or in fast forward. A speed
   other than 100 % is paced, so it never skips. An input movie keeps every
   frame drawn (video capture of a replay, screenshots, Lua frame hooks). */
static int adaptiveSkipOn = 0;

void YabauseSetAdaptiveSkip(int on)
{
   adaptiveSkipOn = on ? 1 : 0;
}

int YabauseAdaptiveSkipActive(void)
{
   if (!adaptiveSkipOn) return 0;
   if (!(autoframeskipenab || turboOn)) return 0;
   if (speedPercent != 100 && !turboOn) return 0;
   if (MovieIsActive()) return 0;
   return 1;
}


//////////////////////////////////////////////////////////////////////////////

void DisableAutoFrameSkip(void)
{
   autoframeskipenab = 0;
   nextFrameTime = 0;
   frameTimeFrac = 0;
}

//////////////////////////////////////////////////////////////////////////////
