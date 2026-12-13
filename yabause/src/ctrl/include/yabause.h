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

#ifndef YABAUSE_H
#define YABAUSE_H

#include "core.h"

#ifdef __cplusplus
extern "C" {
#endif

typedef struct
{
   int percoretype;
   int sh2coretype;
   int vidcoretype;
   int sndcoretype;
   int m68kcoretype;
   int cdcoretype;
   int carttype;
   u8 regionid;
   u8 languageid;
   const char* stvgame;
   const char *biospath;
   const char *cdpath;
   const char *buppath;
   const char *smpcpath;
   const char *mpegpath;
   const char *cartpath;
   const char *stvbiospath;
   const char *stvgamepath;
   const char *supportdir;
   const char *eepromdir;
   const char *modemip;
   const char *modemport;
   int vsyncon; // 1 = frame limiter ON (paced to the video rate), 0 = limiter OFF (unpaced:
                // YabauseInit() then calls EnableAutoFrameSkip()). Misleading name kept: the field is
                // set by the Qt, Linux and libretro ports; see isAutoFrameSkip() for the meaning.
   int clocksync;  // 1 = sync internal clock to emulation, 0 = realtime clock
   u32 basetime;   // Initial time in clocksync mode (0 = start w/ system time)
   int usethreads;
   int numthreads;
   int osdcoretype;
   int skip_load;//skip loading in YabauseInit so tests can be run without a bios
   int video_filter_type;
   int video_upscale_type;
   int polygon_generation_mode;
   int stretch;
   int meshmode;
   int bandingmode;
   int resolution_mode;
   int extend_backup;
   int usecache;
   int sh2_fast_timing; // 0 = timing SH-2 precis (defaut)
   int skipframe; //This should be used for real frame skip mechanism
   int wireframe_mode;
   int stv_favorite_region;
   int auto_cart;
} yabauseinit_struct;

#define CLKTYPE_26MHZ           0
#define CLKTYPE_28MHZ           1

#define VIDEOFORMATTYPE_NTSC    0
#define VIDEOFORMATTYPE_PAL     1

#ifndef NO_CLI
void print_usage(const char *program_name);
#endif

void YabauseChangeTiming(int freqtype);
int YabauseInit(yabauseinit_struct *init);
int YabauseSh2Init(yabauseinit_struct *init);
void YabFlushBackups(void);
void YabauseDeInit(void);
void YabauseResetNoLoad(void);
void YabauseReset(void);
void YabauseResetButton(void);
int YabauseExec(void);
void YabauseStartSlave(void);
void YabauseStopSlave(void);
u64 YabauseGetTicks(void);
void YabauseSetVideoFormat(int type);
void YabauseSetSkipframe(int skipframe);
void YabauseSpeedySetup(void);
int YabauseQuickLoadGame(void);
void YabauseApplyDiscTimingDB(void);

void EnableAutoFrameSkip(void);
int isAutoFrameSkip(void);
void DisableAutoFrameSkip(void);

/* Automatic display skip while the frame limiter is off (vsync OFF in the
   Qt port, or fast forward): the drawing of a VDP2 frame is dropped when the
   GPU has not finished the previous one, so that the emulation never waits
   for it. Opt-in (off by default): libretro, whose frontend paces the
   frames, does not use it. Never active during an input movie. The emulated
   machine is not affected, only what is drawn. */
void YabauseSetAdaptiveSkip(int on);
int YabauseAdaptiveSkipActive(void);

/* Emulation speed in percent (1..1000, 100 = real speed): host pacing
   only, the emulated frames are the same at any speed. */
void YabauseSetSpeedPercent(int percent);
int YabauseGetSpeedPercent(void);
/* Fast forward: frames are not paced at all while it is on. */
void YabauseSetTurbo(int on);
int YabauseGetTurbo(void);

/* Timing fractions and frame counter missing from the save states, stored
   by movie.c in its block of the state (see yabause.c). */
#define YAB_SYNC_STATE_WORDS 8
void YabauseSyncStateGet(u64 *v);
void YabauseSyncStateSet(const u64 *v);

#define YABSYS_TIMING_BITS  20
#define YABSYS_TIMING_MASK  ((1 << YABSYS_TIMING_BITS) - 1)

typedef struct
{
   int DecilineCount;
   int LineCount;
   int VBlankLineCount;
   int MaxLineCount;
   u32 DecilineStop;  // Fixed point
   u32 DecilineUsec;  // Fixed point
   u32 UsecFrac;      // Fixed point
   int CurSH2FreqType;
   int IsPal;
   int isRotated;
   u8 isSTV;
   u8 isReloadingImage;
   u8 IsSSH2Running;
   u64 OneFrameTime;
   u64 tickfreq;
   int emulatebios;
   int usequickload;
   u32 frame_count;
   int usecache;
   int vsyncon; // 1 = limiter ON, 0 = limiter OFF (see yabauseinit_struct)
   int skipframe;
   int wireframe_mode;
   int stvInputType;
   int vdp1cycles;
   /* Taille, en cycles, de la tranche d'entrelacement des deux SH-2 dans
      YabauseEmulate() ; 0 = MIN_STEP_RUN. Reglee par jeu (ST-V : init du
      jeu dans stv.c), remise a 0 au chargement de chaque jeu ST-V. */
   int sh2StepRun;
} yabsys_struct;

extern yabsys_struct yabsys;

int YabauseEmulate(void);

/* Emulation par tranches pour le debogueur : au plus maxDecilines pas de
 * 1/YabauseSliceDecilinesPerLine() de ligne (-1 = jusqu'a la fin de l'image),
 * le reste de l'image est repris a l'appel suivant. YabauseEmulate() equivaut
 * a YabauseEmulateSlice(-1). */
int YabauseEmulateSlice(int maxDecilines);
int YabauseSliceIsMidFrame(void);
int YabauseSliceGetPosition(void);   /* ligne * pas par ligne + pas ; 0 entre deux images */
int YabauseSliceGetLength(void);     /* nombre de pas de l'image */
int YabauseSliceDecilinesPerLine(void);
int YabauseSliceRunTo(int pos);      /* -1 si pos est deja passee */
int YabauseSliceNextEvent(int ev);   /* 0 HBlank-OUT, 1 HBlank-IN, 2 VBlank-IN, 3 VBlank-OUT ; -1 si aucun */
extern void resetSyncVideo(void);

extern void dropFrameDisplay();
extern void resetFrameSkip();

extern u32 saved_scsp_cycles;
u32 YabauseGetCpuTime();

#ifdef __cplusplus
}
#endif


#endif
