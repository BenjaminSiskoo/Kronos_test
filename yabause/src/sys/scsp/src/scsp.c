/*
 * Copyright 2004 Stephane Dallongeville
 * Copyright 2004-2007 Theo Berkau
 * Copyright 2006 Guillaume Duhamel
 * Copyright 2012 Chris Lord
 *
 * This file is part of Yabause.
 *
 * Yabause is free software; you can redistribute it and/or modify
 * it under the terms of the GNU General Public License as published by
 * the Free Software Foundation; either version 2 of the License, or
 * (at your option) any later version.
 *
 * Yabause is distributed in the hope that it will be useful,
 * but WITHOUT ANY WARRANTY; without even the implied warranty of
 * MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the
 * GNU General Public License for more details.
 *
 * You should have received a copy of the GNU General Public License
 * along with Yabause; if not, write to the Free Software
 * Foundation, Inc., 51 Franklin Street, Fifth Floor, Boston, MA 02110-1301  USA
 */

/*! \file scsp.c
    \brief SCSP emulation functions.
*/

////////////////////////////////////////////////////////////////
// Custom Sound Processor

// note: model2 scsp is mapped to 0x100000~0x100ee4 of the space, but seems to
//       have additional hw ports ($40a~$410)
// note: it seems that the user interrupt is used by the sound driver to reset
//       the subsystem

//--------------------------------------------------------------
//
// Common Control Register (CCR)
//
//      $+00      $+01
// $400 ---- --12 3333 4444 1:MEM4MB memory size 2:DAC18B dac for digital output 3:VER version number 4:MVOL
// $402 ---- ---1 1222 2222 1:RBL ring buffer length 2:RBP lead address
// $404 ---1 2345 6666 6666 1:MOFULL out fifo full 2:MOEMP empty 3:MIOVF overflow 4:MIFULL in 5:MIEMP 6:MIBUF
// $406 ---- ---- 1111 1111 1:MOBUF midi output data buffer
// $408 1111 1222 2334 4444 1:MSLC monitor slot 2:CA call address 3:SGC Slot phase 4:EG Slot envelope
// $40a ---- ---- ---- ----
// $40c ---- ---- ---- ----
// $40e ---- ---- ---- ----
// $410 ---- ---- ---- ----
// $412 1111 1111 1111 111- 1:DMEAL transfer start address (sound)
// $414 1111 2222 2222 222- 1:DMEAH transfer start address hi 2:DRGA start register address (dsp)
// $416 -123 4444 4444 444- 1:DGATE transfer gate 0 clear 2:DDIR direction 3:DEXE start 4:DTLG data count
// $418 ---- -111 2222 2222 1:TACTL timer a prescalar control 2:TIMA timer a count data
// $41a ---- -111 2222 2222 1:TBCTL timer b prescalar control 2:TIMB timer b count data
// $41c ---- -111 2222 2222 2:TCCTL timer c prescalar control 2:TIMC timer c count data
// $41e ---- -111 1111 1111 1:SCIEB allow sound cpu interrupt
// $420 ---- -111 1111 1111 1:SCIPD request sound cpu interrupt
// $422 ---- -111 1111 1111 1:SCIRE reset sound cpu interrupt
// $424 ---- ---- 1111 1111 1:SCILV0 sound cpu interrupt level bit0
// $426 ---- ---- 1111 1111 1:SCILV1 sound cpu interrupt level bit1
// $428 ---- ---- 1111 1111 1:SCILV2 sound cpu interrupt level bit2
// $42a ---- -111 1111 1111 1:MCIEB allow main cpu interrupt
// $42c ---- -111 1111 1111 1:MCIPD request main cpu interrupt
// $42e ---- -111 1111 1111 1:MCIRE reset main cpu interrupt
//
//--------------------------------------------------------------
//
// Individual Slot Register (ISR)
//
//     $+00      $+01
// $00 ---1 2334 4556 7777 1:KYONEX 2:KYONB 3:SBCTL 4:SSCTL 5:LPCTL 6:PCM8B 7:SA start address
// $02 1111 1111 1111 1111 1:SA start address
// $04 1111 1111 1111 1111 1:LSA loop start address
// $06 1111 1111 1111 1111 1:LEA loop end address
// $08 1111 1222 2234 4444 1:D2R decay 2 rate 2:D1R decay 1 rate 3:EGHOLD eg hold mode 4:AR attack rate
// $0a -122 2233 3334 4444 1:LPSLNK loop start link 2:KRS key rate scaling 3:DL decay level 4:RR release rate
// $0c ---- --12 3333 3333 1:STWINH stack write inhibit 2:SDIR sound direct 3:TL total level
// $0e 1111 2222 2233 3333 1:MDL modulation level 2:MDXSL modulation input x 3:MDYSL modulation input y
// $10 -111 1-22 2222 2222 1:OCT octave 2:FNS frequency number switch
// $12 1222 2233 4445 5666 1:LFORE 2:LFOF 3:PLFOWS 4:PLFOS 5:ALFOWS 6:ALFOS
// $14 ---- ---- -111 1222 1:ISEL input select 2:OMXL input mix level
// $16 1112 2222 3334 4444 1:DISDL 2:DIPAN 3:EFSDL 4:EFPAN
//
//--------------------------------------------------------------

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <stdarg.h>
#include <math.h>
#include <limits.h>
#if defined(_MSC_VER)
#include <intrin.h>
#endif
#include <stdbool.h>

#include "cs2.h"
#include "debug.h"
#include "error.h"
#include "memory.h"
#include "m68kcore.h"
#include "scu.h"
#include "yabause.h"
#include "stv.h"
#include "scsp.h"
#include "scspdsp.h"
#include "threads.h"
#include "vdp2.h"
#include "mpegcard.h"
#include "rax.h"
#include "yui.h"

#ifndef max
#define max(a,b) (((a) > (b)) ? (a) : (b))
#endif

#ifndef min
#define min(a,b) (((a) < (b)) ? (a) : (b))
#endif


#if 0
#include "windows/aviout.h"
#endif

#ifdef PSP
# include "psp/common.h"

/* Macro to write a variable's value through the cache to main memory */
# define WRITE_THROUGH(var)  (*(u32 *)((u32)&(var) | 0x40000000) = (var))

/* Macro to flush SCSP state so it can be read from the ME */
# define FLUSH_SCSP()  sceKernelDcacheWritebackRange(&scsp, sizeof(scsp))

#else  // !PSP
# define WRITE_THROUGH(var)  /*nothing*/
# define FLUSH_SCSP()  /*nothing*/
#endif

int new_scsp_outbuf_pos = 0;
s32 new_scsp_outbuf_l[900] = { 0 };
s32 new_scsp_outbuf_r[900] = { 0 };
int new_scsp_cycles = 0;
int g_scsp_lock = 0;

/* Generateur des tables de bruit des LFO. rand() n'etait jamais initialise
   et son etat depend de tout ce que l'hote a tire avant : les tables (et
   donc la modulation de hauteur/amplitude, visible par la position de
   lecture des slots) changeaient d'une session a l'autre. Un generateur
   fixe, remis a la meme graine a chaque remplissage, rend le bruit
   identique a chaque demarrage (necessaire a la relecture des films,
   movie.c). */
static u32 scsp_noise_seed = 1;
static void scsp_noise_reset(void) { scsp_noise_seed = 0x2545F491u; }
static u32 scsp_noise_rand(void)
{
   scsp_noise_seed = scsp_noise_seed * 1103515245u + 12345u;
   return (scsp_noise_seed >> 16) & 0x7FFF;
}

/* 1 pendant un film (movie.c) : ScspSyncToLine() attend toujours que le
   thread son ait fini, sans limite, et est appele a chaque ligne. Le 68000
   et les SH-2 ne tournent alors jamais en meme temps : l'entrelacement est
   le meme a chaque execution. */
static volatile int scsp_strict_sync = 0;
void ScspSetStrictSync(int strict) { scsp_strict_sync = strict ? 1 : 0; }
int ScspGetStrictSync(void) { return scsp_strict_sync; }

static volatile int fps = 60;


#include "sh2core.h"


YabSem * g_scsp_ready = NULL;
YabSem * g_cpu_ready = NULL;
YabMutex * g_scsp_set_cyc_mtx = NULL;
YabMutex * g_scsp_set_cond_mtx = NULL;
YabCond * g_scsp_set_cyc_cond = NULL;

/* Samples in the current frame, set by the main thread at the start of each
   frame (ScspSetFrameSamples): 882 in PAL, 735 or 736 in NTSC (59.94 Hz). */
static volatile u32 scsp_frame_samples = 735;

void ScspSetFrameSamples(u32 samples)
{
  if (samples == 0)
    return;
  if (g_scsp_set_cyc_mtx != NULL)
    YabThreadLock(g_scsp_set_cyc_mtx);
  scsp_frame_samples = samples;
  if (g_scsp_set_cyc_mtx != NULL)
    YabThreadUnLock(g_scsp_set_cyc_mtx);
}

#define CLOCK_SYNC_SHIFT (4)

enum EnvelopeStates
{
   ATTACK = 1,
   DECAY1,
   DECAY2,
   RELEASE
};

//0x30 to 0x3f only
const u8 attack_rate_table[][4] =
{
   { 4,4,4,4 },//0x30
   { 3,4,4,4 },
   { 3,4,3,4 },
   { 3,3,3,4 },

   { 3,3,3,3 },
   { 2,3,3,3 },
   { 2,3,2,3 },
   { 2,2,2,3 },

   { 2,2,2,2 },
   { 1,2,2,2 },
   { 1,2,1,2 },
   { 1,1,1,2 },

   { 1,1,1,1 },//0x3c
   { 1,1,1,1 },//0x3d
   { 1,1,1,1 },//0x3e
   { 1,1,1,1 },//0x3f
};

const u8 decay_rate_table[][4] =
{
   { 1,1,1,1 },//0x30
   { 2,1,1,1 },
   { 2,1,2,1 },
   { 2,2,2,1 },

   { 2,2,2,2 },
   { 4,2,2,2 },
   { 4,2,4,2 },
   { 4,4,4,2 },

   { 4,4,4,4 },
   { 8,4,4,4 },
   { 8,4,8,4 },
   { 8,8,8,4 },

   { 8,8,8,8 },//0x3c
   { 8,8,8,8 },//0x3d
   { 8,8,8,8 },//0x3e
   { 8,8,8,8 },//0x3f
};

#define EFFECTIVE_RATE_END 0xffff

//effective rate step table
//settings 0x2 to 0x5, then repeats with bigger shifts
//EFFECTIVE_RATE_END represents going back to the beginning of a row since
//the number of steps is not the same for each setting
#define MAKE_TABLE(SHIFT) \
   { 8192 >> SHIFT, 4096 >> SHIFT, 4096 >> SHIFT, EFFECTIVE_RATE_END,EFFECTIVE_RATE_END,EFFECTIVE_RATE_END,EFFECTIVE_RATE_END, EFFECTIVE_RATE_END }, \
   { 8192 >> SHIFT, 4096 >> SHIFT, 4096 >> SHIFT, 4096 >> SHIFT, 4096 >> SHIFT, 4096 >> SHIFT, 4096 >> SHIFT, EFFECTIVE_RATE_END }, \
   { 4096 >> SHIFT, EFFECTIVE_RATE_END,EFFECTIVE_RATE_END,EFFECTIVE_RATE_END,EFFECTIVE_RATE_END, EFFECTIVE_RATE_END,EFFECTIVE_RATE_END , EFFECTIVE_RATE_END }, \
   { 4096 >> SHIFT, 4096 >> SHIFT, 4096 >> SHIFT, 2048 >> SHIFT, 2048 >> SHIFT, EFFECTIVE_RATE_END, EFFECTIVE_RATE_END, EFFECTIVE_RATE_END },

const u16 envelope_table[][8] =
{
   MAKE_TABLE(0)
   MAKE_TABLE(1)
   MAKE_TABLE(2)
   MAKE_TABLE(3)
   MAKE_TABLE(4)
   MAKE_TABLE(5)
   MAKE_TABLE(6)
   MAKE_TABLE(7)
   MAKE_TABLE(8)
   MAKE_TABLE(9)
   MAKE_TABLE(10)
   MAKE_TABLE(11)
   MAKE_TABLE(12)
};

//unknown stored bits are unknown1-5
struct SlotRegs
{
   u8 kx;
   u8 kb;
   u8 sbctl;
   u8 ssctl;
   u8 lpctl;
   u8 pcm8b;
   u32 sa;
   u16 lsa;
   u16 lea;
   u8 d2r;
   u8 d1r;
   u8 hold;
   u8 ar;
   u8 unknown1;
   u8 ls;
   u8 krs;
   u8 dl;
   u8 rr;
   u8 unknown2;
   u8 si;
   u8 sd;
   u16 tl;
   u8 mdl;
   u8 mdxsl;
   u8 mdysl;
   u8 unknown3;
   u8 oct;
   u8 unknown4;
   u16 fns;
   u8 re;
   u8 lfof;
   u8 plfows;
   u8 plfos;
   u8 alfows;
   u8 alfos;
   u8 unknown5;
   u8 isel;
   u8 imxl;
   u8 disdl;
   u8 dipan;
   u8 efsdl;
   u8 efpan;
};

struct SlotState
{
   u16 wave;
   int backwards;
   enum EnvelopeStates envelope;
   s16 output;
   u16 attenuation;
   int step_count;
   u32 sample_counter;
   u32 envelope_steps_taken;
   s32 waveform_phase_value;
   s32 sample_offset;
   u32 address_pointer;
   u32 lfo_counter;
   u32 lfo_pos;    // LFO step count, free running (noise waveform)
   u32 lfo_phase;  // saw / square / triangle position, held at 0 by LFORE

   int num;
   int is_muted;
   int keyed;   // internal KEY_ON state latched by KYONEX (ST-077-R2 Figure 4.8)
};

struct Slot
{
   //registers
   struct SlotRegs regs;

   //internal state
   struct SlotState state;
};

struct Scsp
{
   /* SOUS : anneau de 64 mots, deux generations de 32 sorties de slot
      (ST-077-R2 p.45-46), parcouru d'une case par pas de slot. */
   u16 sound_stack[64];
   /* position courante de l'anneau, avancee de 1 a chaque pas de slot
      (32 fois par echantillon), voir op2 / op7 */
   u32 sound_stack_pos;
   struct Slot slots[32];

   int debug_mode;
}new_scsp = {0};

//samples per step through a 256 entry lfo table
//
// One LFO period is 256 steps, so a step lasts 44100 / (256 * f) samples,
// f being the LFOF frequency of ST-077-R2 Table 4.21. Entries 9 and 0xA
// were swapped (0x0BC = 0.92 Hz on LFOF 9, 0x0DC = 0.78 Hz on LFOF 0xA)
// and 0xB was 0x08C (1.23 Hz); the table gives 0.78, 0.92 and 1.10 Hz,
// i.e. 220.9, 187.2 and 156.6 samples per step: 0x0DC, 0x0BC, 0x09C.
const int lfo_step_table[0x20] = {
   0x3fc,//0    0.17 Hz
   0x37c,//1    0.19 Hz
   0x2fc,//2    0.23 Hz
   0x27c,//3    0.27 Hz
   0x1fc,//4    0.34 Hz
   0x1bc,//5    0.39 Hz
   0x17c,//6    0.45 Hz
   0x13c,//7    0.55 Hz
   0x0fc,//8    0.68 Hz
   0x0dc,//9    0.78 Hz
   0x0bc,//0xa  0.92 Hz
   0x09c,//0xb  1.10 Hz
   0x07c,//0xc
   0x06c,//0xd
   0x05c,//0xe
   0x04c,//0xf

   0x03c,//0x10
   0x034,//0x11
   0x02c,//0x12
   0x024,//0x13
   0x01c,//0x14
   0x018,//0x15
   0x014,//0x16
   0x010,//0x17
   0x00c,//0x18
   0x00a,//0x19
   0x008,//0x1a
   0x006,//0x1b
   0x004,//0x1c
   0x003,//0x1d
   0x002,//0x1e
   0x001,//0x1f
};

struct PlfoTables
{
   s8 saw_table[256];
   s8 square_table[256];
   s8 tri_table[256];
   s8 noise_table[256];
};

struct PlfoTables plfo;

struct AlfoTables
{
   u8 saw_table[256];
   u8 square_table[256];
   u8 tri_table[256];
   u8 noise_table[256];
};

struct AlfoTables alfo;

/* Pitch LFO depth, ST-077-R2 Table 4.24 (p.79): PLFOS = 0 "No effect", then
   +-7, +-13.5, +-27, +-55, +-112, +-230 and +-494 cents for a full-scale LFO.
   The depth is a pitch ratio, the same at every octave. The PLFO value used
   to be added to the phase increment after the octave shift: PLFOS = 0 still
   modulated (by a quarter of the LFO), and the depth in cents changed with
   OCT (about 27 cents at OCT = 0 for PLFOS = 7, x2 per octave below, /2 per
   octave above). plfo_mult[PLFOS][PLFO & 0xFF] is the Q16 pitch ratio. */
static const double plfos_cents[8] = { 0.0, 7.0, 13.5, 27.0, 55.0, 112.0, 230.0, 494.0 };
static u32 plfo_mult[8][256];

static void fill_plfo_mult(void)
{
   int s, v;
   for (s = 0; s < 8; s++)
      for (v = 0; v < 256; v++)
      {
         double cents = ((double)(s8)v / 128.0) * plfos_cents[s];
         plfo_mult[s][v] = (u32)(65536.0 * pow(2.0, cents / 1200.0) + 0.5);
      }
}

static YabSem *m68counterCond;

void scsp_main_interrupt (u32 id);
void scsp_sound_interrupt (u32 id);
void* ScspAsynMainCpu( void * p );

void fill_plfo_tables()
{
   int i;

   //saw
   for (i = 0; i < 256; i++)
   {
      if (i < 128)
         plfo.saw_table[i] = i;
      else
         plfo.saw_table[i] = -256 + i;
   }

   //square
   for (i = 0; i < 256; i++)
   {
      if (i < 128)
         plfo.square_table[i] = 127;
      else
         plfo.square_table[i] = -128;
   }

   //triangular
   for (i = 0; i < 256; i++)
   {
      if (i < 64)
         plfo.tri_table[i] = i * 2;
      else if (i < 192)
         plfo.tri_table[i] = 255 - (i * 2);
      else
         plfo.tri_table[i] = (i * 2) - 512;
   }

   //noise
   scsp_noise_reset();
   for (i = 0; i < 256; i++)
   {
      plfo.noise_table[i] = scsp_noise_rand() & 0xff;
   }
}

void fill_alfo_tables()
{
   int i;

   //saw
   for (i = 0; i < 256; i++)
   {
      alfo.saw_table[i] = i;
   }

   //square
   for (i = 0; i < 256; i++)
   {
      if (i < 128)
         alfo.square_table[i] = 0;
      else
         alfo.square_table[i] = 0xff;
   }

   //triangular
   for (i = 0; i < 256; i++)
   {
      if (i < 128)
         alfo.tri_table[i] = i * 2;
      else
         alfo.tri_table[i] = 255 - (i * 2);
   }

   //noise
   scsp_noise_reset();
   for (i = 0; i < 256; i++)
   {
      alfo.noise_table[i] = scsp_noise_rand() & 0xff;
   }
}

void change_envelope_state(struct Slot * slot, enum EnvelopeStates new_state);

// ST-077-R2 (LPCTL, "Loop Control Register"): loop processing and sound
// memory access end only (1) after release, when the attenuation reaches its
// maximum, or (2) when the loop is off and the read point reaches LEA.
// A slot still keyed on keeps its address generator running even when its
// envelope has decayed to silence (D1R/D2R), so CA ($408) keeps moving.
// Case (2) is turned into a release at max attenuation in op2.
static INLINE int slot_is_stopped(const struct Slot * slot)
{
   return (slot->state.envelope == RELEASE) && (slot->state.attenuation >= 0x3bf);
}

// A stopped slot no longer has a current address: its address generator is
// back at the start of the waveform, so CA ($408) reads 0 for it.
// TNN Motor Sports Hardcore 4x4 depends on this: it keys off its timing slot
// (slot 1, loop over SA+0..LEA) and then polls CA until it reads 0 again
// (loop at 0603BAAE-0603BAD8). The slot has no audible output once stopped,
// and the next key-on restarts from offset 0 anyway, so only CA changes.
static INLINE void slot_stop_address(struct Slot * slot)
{
   slot->state.sample_offset = 0;
   slot->state.backwards = 0;
}

// Loop end as seen by the address generator.
// ST-077-R2: LSA and LEA are 16-bit sample counts from SA, and the loop end is
// detected by a coincidence comparator on the address counter (Figure 4.19).
// That counter is 16 bits wide as well: CA ($408) reads back its bits 15-12,
// "the LSB indicates 4K (4096) samples". LEA = 0000H therefore ends the loop
// only when the counter wraps from FFFFH back to 0000H, i.e. after 65536
// samples - the only way to describe a buffer of exactly 64K samples.
// The SEGA sound driver sets up its PCM stream buffer that way: Defcon 5 streams
// its FMV audio through a 128 KB 16-bit ring (SA = 06000H, LSA = LEA = 0000H,
// LPCTL = 1). Comparing the offset against a literal 0 sent it back to LSA on
// every sample, so the slot never left sample 0, CA stayed 0, the driver
// reported a play position of 0 at 7A0H (ST-166 "PCM Play Address"), the game
// believed its ring never drained and stopped decoding once it filled.
static INLINE s32 slot_loop_end(const struct Slot * slot)
{
   return slot->regs.lea ? (s32)slot->regs.lea : 0x10000;
}

//pg, plfo
void op1(struct Slot * slot)
{
   u32 oct = slot->regs.oct ^ 8;
   // FNS is 10 bits (FNS[9:0], ST-077-R2 p.73), pitch = (1024 + FNS) / 1024
   u32 fns = 0x400 | (slot->regs.fns & 0x3ff);
   u32 phase_increment = fns << oct;
   int plfo_val = 0;

   if (slot_is_stopped(slot))
      return;

   if (slot->state.lfo_counter % lfo_step_table[slot->regs.lfof] == 0)
   {
      slot->state.lfo_counter = 0;
      slot->state.lfo_pos = (slot->state.lfo_pos + 1) & 0xff;
      slot->state.lfo_phase = (slot->state.lfo_phase + 1) & 0xff;
   }

   // LFORE (ST-077-R2 p.76): 1 resets the LFO, writing 0 starts it again.
   // The reset does not apply to the noise waveform (p.37): noise reads the
   // free-running lfo_pos. This core ignored LFORE.
   if (slot->regs.re)
      slot->state.lfo_phase = 0;

   if (slot->regs.plfos != 0)
   {
      if (slot->regs.plfows == 0)
         plfo_val = plfo.saw_table[slot->state.lfo_phase];
      else if (slot->regs.plfows == 1)
         plfo_val = plfo.square_table[slot->state.lfo_phase];
      else if (slot->regs.plfows == 2)
         plfo_val = plfo.tri_table[slot->state.lfo_phase];
      else
         plfo_val = plfo.noise_table[slot->state.lfo_pos];

      phase_increment = (u32)(((u64)phase_increment *
                               plfo_mult[slot->regs.plfos][plfo_val & 0xff]) >> 16);
   }

   slot->state.waveform_phase_value &= (1 << 18) - 1;//18 fractional bits
   slot->state.waveform_phase_value += phase_increment;
}

//address pointer calculation
//modulation data read
void op2(struct Slot * slot, struct Scsp * s)
{
   s32 md_out = 0;
   s32 sample_delta = slot->state.waveform_phase_value >> 18;

   if (slot_is_stopped(slot))
      return;

   /* Modulation FM, ST-077-R2 (registres SOUS / MDL / MDXSL / MDYSL p.46,
      figures 4.28 a 4.31 p.53-57, equation 4.1 p.58, exemples p.60-64,
      tableau 4.17 p.67).

      SOUS est un anneau de 64 mots qui contient deux generations de sorties
      de slot (generation A en 100600H, B en 100640H, un mot par slot). Le
      slot k de l'echantillon t ecrit en (32 t + k) mod 64, six pas apres son
      entree dans le pipeline (OP7, figure 4.31). MDXSL / MDYSL (6 bits) sont
      relatifs au slot courant : il lit (32 t + k + MDSL) mod 64, ce qui donne
      exactement l'equation 4.1 du manuel (de 1CH a 3BH : derniere generation,
      sinon l'echantillon d'avant). Exemple du manuel pour une auto-
      contre-reaction : 20H = dernier echantillon, 00H = echantillon d'avant.

      Ce coeur utilisait une pile a places fixes indexee par
      (slot + MDSL) & 0x1F (5 bits) : avec MDXSL = 20H et MDYSL = 00H, X et Y
      lisaient tous deux l'echantillon d'avant, le cas que le manuel deconseille
      p.60 parce qu'il fait osciller la contre-reaction ("oscillation may occur
      as the same sample is input"). Il ne tenait pas compte non plus de
      STWINH (voir op7). Resultat : un souffle a la place du son FM dans
      l'intro de Taisen Tanto-R Sashissu (ST-V), slots SA = 04A80, LEA = 7F,
      MDL = 10, MDXSL = 20H, MDYSL = 00H.

      Calcul (p.54 et p.66-67) : ZD = XD / 2 + YD / 2 (les deux entrees sont
      divisees par 2 avant l'addition) ; pour ZD maximal le decalage
      d'adresse vaut 32 mots a MDL = 5 et double a chaque pas jusqu'a 32768 a
      MDL = F (tableau 4.17), soit ZD >> (15 - MDL). MDL = 0 a 4 : pas de
      modulation (tableau 4.15). */
   if (slot->regs.mdl >= 5)
   {
      const u32 x_sel = (s->sound_stack_pos - 1 + slot->regs.mdxsl) & 0x3f;
      const u32 y_sel = (s->sound_stack_pos - 1 + slot->regs.mdysl) & 0x3f;
      const s32 xd = (s16)s->sound_stack[x_sel];
      const s32 yd = (s16)s->sound_stack[y_sel];
      const s32 zd = (xd >> 1) + (yd >> 1);

      md_out = zd >> (15 - slot->regs.mdl);
   }

   //address pointer

   if (slot->regs.lpctl == 0)//no loop
   {
      slot->state.sample_offset += sample_delta;
      if (slot->state.sample_offset >= slot_loop_end(slot))
      {
         // ST-077-R2 end condition (2): the slot stops as if released.
         slot->state.attenuation = 0x3ff;
         change_envelope_state(slot, RELEASE);
         slot_stop_address(slot);
      }
   }
   else if (slot->regs.lpctl == 1)//normal loop
   {
      slot->state.sample_offset += sample_delta;

      if (slot->state.sample_offset >= slot_loop_end(slot))
         slot->state.sample_offset = slot->regs.lsa;
   }
   else if (slot->regs.lpctl == 2)//reverse
   {
      // ST-077-R2 LPCTL, figure 4.10 "Reversal Loop" : lecture en avant de
      // SA jusqu'a LSA seulement, puis en arriere de LEA vers LSA, en
      // repartant de LEA a chaque passage. Mednafen (scsp.inc) fait de meme :
      // au passage de LoopStart l'adresse est renvoyee a LoopEnd et lue a
      // l'envers. L'ancien code lisait d'abord en avant jusqu'a LEA (la
      // boucle etait jouee une fois a l'endroit avant d'etre inversee).
      if (!slot->state.backwards)
      {
         slot->state.sample_offset += sample_delta;
         if (slot->state.sample_offset >= slot->regs.lsa)
         {
            slot->state.sample_offset = (s32)slot->regs.lea - (slot->state.sample_offset - (s32)slot->regs.lsa);
            slot->state.backwards = 1;
         }
      }
      else
      {
         //backwards
         slot->state.sample_offset -= sample_delta;
         if (slot->state.sample_offset <= slot->regs.lsa)
            slot->state.sample_offset += (s32)slot->regs.lea - (s32)slot->regs.lsa;
      }
   }
   else if (slot->regs.lpctl == 3)//ping pong
   {
      if(!slot->state.backwards)
         slot->state.sample_offset += sample_delta;
      else
         slot->state.sample_offset -= sample_delta;

      if (!slot->state.backwards)
      {
         if (slot->state.sample_offset >= slot->regs.lea)
         {
            slot->state.sample_offset = slot->regs.lea;
            slot->state.backwards = 1;
         }
      }
      else
      {
         if (slot->state.sample_offset <= slot->regs.lsa)
         {
            slot->state.sample_offset = slot->regs.lsa;
            slot->state.backwards = 0;
         }
      }
   }

   if (!slot->regs.pcm8b)
      slot->state.address_pointer = (s32)slot->regs.sa + (slot->state.sample_offset + md_out) * 2;
   else
      slot->state.address_pointer = (s32)slot->regs.sa + (slot->state.sample_offset + md_out);
}


// Generateur de bruit interne (SSCTL = 1) : registre a decalage de 17 bits,
// avance une fois par slot et par echantillon (Mednafen, ss/scsp.inc :
// LFSR = (LFSR >> 1) | (((LFSR >> 5) ^ LFSR) & 1) << 16, valeur initiale 1).
static u32 scsp_noise_lfsr = 1;

//waveform dram read
// SSCTL (source de l'echantillon, ST-077-R2) : 0 = RAM son, 1 = bruit
// interne, 2 et 3 = donnee nulle. Le compteur d'adresse avance dans tous les
// cas (op2), CA reste donc valable pour un slot muet.
// Ce coeur lisait toujours la RAM son : I Love Mickey Mouse utilise le slot 31
// comme horloge (SSCTL = 2, SA = 0, OCT = 5, DISDL = 7) et ses operateurs FM
// sont aussi en SSCTL = 2 ; ils jouaient le tampon audio en 00000 a 32 fois
// sa vitesse (fragment qui se repete par-dessus la musique) et saturaient le
// son au lancement du jeu depuis le menu.
// The noise generator state is passed in so that the slot preview of the
// debugger (ScspSlotDebugAudio) can run op3 on its own copy without touching
// the one of the running sound chip.
static void op3_lfsr(struct Slot * slot, u32 * noise_lfsr)
{
   u32 addr = (slot->state.address_pointer);
   u32 lfsr = *noise_lfsr;

   *noise_lfsr = (lfsr >> 1) | ((((lfsr >> 5) ^ lfsr) & 1) << 16);

   if (slot_is_stopped(slot))
      return;

   switch (slot->regs.ssctl)
   {
   case 0:
      if (!slot->regs.pcm8b)
        slot->state.wave = SoundRamReadWord(NULL, SoundRam, addr); //SoundRamReadWord(addr);
      else
        slot->state.wave = SoundRamReadByte(NULL, SoundRam, addr) << 8; //SoundRamReadByte(addr) << 8;
      break;
   case 1:
      slot->state.wave = (u16)(lfsr << 8);
      break;
   default:
      slot->state.wave = 0;
      break;
   }

   // SBCTL (ST-077-R2 tableau 4.11) : bit 0 inverse les bits autres que le
   // bit de signe, bit 1 inverse le bit de signe de la donnee d'entree, quelle
   // que soit sa source (Mednafen : SBXOR = 0000/7FFF/8000/FFFF). Ce coeur
   // l'ignorait.
   if (slot->regs.sbctl & 1)
      slot->state.wave ^= 0x7FFF;
   if (slot->regs.sbctl & 2)
      slot->state.wave ^= 0x8000;

   slot->state.output = slot->state.wave;
}

void op3(struct Slot * slot)
{
   op3_lfsr(slot, &scsp_noise_lfsr);
}

void change_envelope_state(struct Slot * slot, enum EnvelopeStates new_state)
{
  if (slot->state.envelope != new_state) {
   slot->state.envelope = new_state;
   slot->state.step_count = 0;
  }
}

int need_envelope_step(int effective_rate, u32 sample_counter, struct Slot* slot)
{
   if (sample_counter == 0)
      return 0;

   if (effective_rate == 0 || effective_rate == 1)
   {
      return 0;//never step
   }
   else if (effective_rate >= 0x30)
   {
      if ((sample_counter & 1) == 0)
      {
         slot->state.envelope_steps_taken++;
         return 1;
      }
      else
         return 0;
   }
   else
   {
      int pos = effective_rate - 2;

      int result = 0;

      int value = envelope_table[pos][slot->state.step_count];

      if (sample_counter % value == 0)
      {
         result = 1;

         slot->state.envelope_steps_taken++;
         slot->state.step_count++;

         if (envelope_table[pos][slot->state.step_count] == EFFECTIVE_RATE_END)
            slot->state.step_count = 0;//reached the end of the array
      }

      return result;
   }
   return 0;
}

s32 get_rate(struct Slot * slot, int rate)
{
   s32 result = 0;

   // AR, D1R, D2R, RR = 00H: "minimum change" (0), ST-077-R2 p.40-42. Key
   // rate scaling only scales a rate that is set: with KRS < FH a rate of 0
   // used to become 2 x KRS + OCT, so a sustain with D2R = 0 kept decaying
   // and a release with RR = 0 still ended.
   if (rate == 0)
      return 0;

   if (slot->regs.krs == 0xf)
      result = rate * 2;
   else
   {
      result = (slot->regs.krs * 2) + (rate * 2) + ((slot->regs.fns >> 9) & 1);
      result = (8 ^ slot->regs.oct) + (result - 8);
   }

   if (result <= 0)
      return 0;

   if (result >= 0x3c)
      return 0x3c;

   return result;
}

void do_decay(struct Slot * slot, int rate_in)
{
   int rate = get_rate(slot, rate_in);
   int sample_mod_4 = slot->state.envelope_steps_taken & 3;
   int decay_rate;

   if (rate <= 0x30)
      decay_rate = decay_rate_table[0][sample_mod_4];
   else
      decay_rate = decay_rate_table[rate - 0x30][sample_mod_4];

   if (need_envelope_step(rate, slot->state.sample_counter, slot))
   {
      if (slot->state.attenuation < 0x3bf) {
         slot->state.attenuation += decay_rate;
      }
   }
}

//interpolation
//eg
void op4(struct Slot * slot)
{
   int sample_mod_4 = slot->state.envelope_steps_taken & 3;

   if (slot_is_stopped(slot))
      return;

   if (slot->state.envelope == ATTACK)
   {
      // AR is used as written (ST-077-R2 p.40-41: 00H = minimum change,
      // 1FH = maximum). Every AR below 10H used to be played as 10H, for
      // all games ("for Darius Gaiden", an old Yabause workaround with no
      // documented cause), and was even forced into the register.
      int rate = get_rate(slot, slot->regs.ar);

      // LPSLNK = 1 (ST-077-R2 p.42-44): the attack ends when the read
      // address reaches the loop start (SA + LSA). An attack that reaches
      // its maximum level first stays there until then. Ignored before.
      if (slot->regs.ls && slot->state.sample_offset >= slot->regs.lsa)
      {
         change_envelope_state(slot, DECAY1);
      }
      else if (slot->state.attenuation != 0)
      {
         int need_step = need_envelope_step(rate, slot->state.sample_counter, slot);

         if (need_step)
         {
            int attack_rate = 0;

            if (rate <= 0x30)
               attack_rate = attack_rate_table[0][sample_mod_4];
            else
               attack_rate = attack_rate_table[rate - 0x30][sample_mod_4];
            slot->state.attenuation -= ((slot->state.attenuation >> attack_rate)) + 1;

            if (slot->state.attenuation == 0 && !slot->regs.ls)
               change_envelope_state(slot, DECAY1);
         }
      }
   }
   else if (slot->state.envelope == DECAY1)
   {
      do_decay(slot,slot->regs.d1r);
      if ((slot->state.attenuation >> 5) >= slot->regs.dl){
         change_envelope_state(slot, DECAY2);
       }
   }
   else if (slot->state.envelope == DECAY2){
      do_decay(slot, slot->regs.d2r);}
   else if (slot->state.envelope == RELEASE){
      do_decay(slot, slot->regs.rr);}

   // ST-077-R2 end condition (1): release reached maximum attenuation.
   if (slot_is_stopped(slot))
      slot_stop_address(slot);
}

s16 apply_volume(u16 tl, u16 slot_att, const s16 s)
{
   s32 sample_att = 0;
   s32 v = 0;

   v += tl * 4;
   v += slot_att;
   if (v > 0x3ff)
     v = 0x3ff;

   sample_att = (s * ((v & 0x3F) ^ 0x7F)) >> ((v >> 6) + 7);

   return sample_att;
}

//level 1
void op5(struct Slot * slot)
{
   if (slot->state.attenuation >= 0x3bf)
   {
      slot->state.output = 0;
      return;
   }
   else
   {
      int alfo_val = 0;
      int lfo_add = 0;
      u16 eg_level;
      s16 sample = 0;

      if (slot->regs.alfows == 0)
         alfo_val = alfo.saw_table[slot->state.lfo_phase];
      else if (slot->regs.alfows == 1)
         alfo_val = alfo.square_table[slot->state.lfo_phase];
      else if (slot->regs.alfows == 2)
         alfo_val = alfo.tri_table[slot->state.lfo_phase];
      else if (slot->regs.alfows == 3)
         alfo_val = alfo.noise_table[slot->state.lfo_pos];

      // Direct Sound
      if( slot->regs.sd ){
        sample = slot->state.output;
      }else{
        /* ST-077-R2 Table 4.24 : ALFOS = 0 -> aucun effet ; sinon ALFO[7:0]
         * decale de (7 - ALFOS), soit 255 pas de 0,094 dB (24 dB) a ALFOS = 7.
         * Le code d'origine ajoutait ((ALFO + 1) >> (7 - ALFOS)) << 1 : profondeur
         * doublee (48 dB a ALFOS = 7) et jusqu'a 4 pas parasites a ALFOS = 0.
         * Ymir (hw/scsp/scsp.cpp, SlotProcessStep3_2) : alfoOutput = ALFO >>
         * (7 - ALFOS), 0 si ALFOS = 0 (recoupement, la doc suffit ici). */
        lfo_add = (slot->regs.alfos != 0) ? (alfo_val >> (7 - slot->regs.alfos)) : 0;
        /* EGHOLD = 1 (ST-077-R2 p.40): during the attack the EG output is
           held at 000H (maximum level); the attack itself still runs at AR
           and sets how long the hold lasts before decay 1. The register
           write used to force AR to 1FH instead (no hold time, and AR read
           back as 1FH). */
        eg_level = (slot->regs.hold && slot->state.envelope == ATTACK) ? 0 : slot->state.attenuation;
        sample = apply_volume(slot->regs.tl, eg_level + lfo_add, slot->state.output);
      }
      slot->state.output = sample;
   }
}

//level 2
void op6(struct Slot * slot)
{

}

//sound stack write
// Ecriture dans l'anneau SOUS a la case du slot (position courante - 6 : le
// slot ecrit ici est entre dans le pipeline six pas plus tot, figure 4.31),
// voir op2. STWINH = 1 interdit cette ecriture (ST-077-R2 p.46) : la case
// garde sa valeur precedente. Ce coeur l'ignorait.
void op7(struct Slot * slot, struct Scsp*s)
{
   if (!slot->regs.si)
      s->sound_stack[(s->sound_stack_pos - 6) & 0x3f] = slot->state.output;

   slot->state.sample_counter++;
   slot->state.lfo_counter++;
}

struct DebugInstrument
{
   u32 sa;
   int is_muted;
};

// 24 entries were used up by the first few sound effects and the music of a
// game: every sample keyed on after that could not be listed nor muted.
#define NUM_DEBUG_INSTRUMENTS 256

// Entries are appended by the thread that runs the sound chip and read by the
// debugger window: an entry is filled before the count that publishes it is
// incremented (volatile keeps the compiler from reordering the two stores),
// otherwise the window could pick up an entry whose address was not written
// yet and list a bogus 0x00000 sample.
static volatile struct DebugInstrument debug_instruments[NUM_DEBUG_INSTRUMENTS];
static volatile int debug_instrument_pos = 0;

void scsp_debug_search_instruments(const u32 sa, int* found, int * offset)
{
   int i = 0;
   *found = 0;
   // Only the entries that were actually registered are searched. The table is
   // zero-filled, so searching all of it made sa == 0 (an empty entry) always
   // "found": muting that empty entry muted the next instrument registered and
   // a real instrument at address 0 could never be added.
   for (i = 0; i < debug_instrument_pos; i++)
   {
      if (debug_instruments[i].sa == sa)
      {
         *found = 1;
         break;
      }
   }

   *offset = i;
}

void scsp_debug_add_instrument(u32 sa)
{
   int found = 0, offset = 0;
   int pos = debug_instrument_pos;

   if (pos >= NUM_DEBUG_INSTRUMENTS)
      return;

   scsp_debug_search_instruments(sa, &found, &offset);

   //new instrument discovered
   if (!found)
   {
      debug_instruments[pos].sa = sa;
      debug_instruments[pos].is_muted = 0;
      debug_instrument_pos = pos + 1;
   }
}

void scsp_debug_instrument_set_mute(u32 sa, int mute)
{
   int found = 0, offset = 0;
   scsp_debug_search_instruments(sa, &found, &offset);

   if (offset >= NUM_DEBUG_INSTRUMENTS)
      return;

   if (found)
      debug_instruments[offset].is_muted = mute;
}

int scsp_debug_instrument_check_is_muted(u32 sa)
{
   int found = 0, offset = 0;
   scsp_debug_search_instruments(sa, &found, &offset);

   if (offset >= NUM_DEBUG_INSTRUMENTS)
      return 0;

   if (found && debug_instruments[offset].is_muted)
      return 1;

   return 0;
}

int scsp_debug_instrument_count(void)
{
   return debug_instrument_pos;
}

int scsp_debug_instrument_capacity(void)
{
   return NUM_DEBUG_INSTRUMENTS;
}

void scsp_debug_instrument_get_data(int i, u32 * sa, int * is_muted)
{
   if(i < 0 || i >= NUM_DEBUG_INSTRUMENTS)
      return;

   *sa = debug_instruments[i].sa;
   *is_muted = debug_instruments[i].is_muted;
}

void scsp_debug_set_mode(int mode)
{
   int i;

   // Samples are recorded at key on. A sound that was already playing when the
   // debugger got turned on (the music loop, typically) would only show up at
   // its next key on, which may never come: record the slots sounding now.
   if (mode && !new_scsp.debug_mode)
   {
      for (i = 0; i < 32; i++)
      {
         if (new_scsp.slots[i].state.keyed && !slot_is_stopped(&new_scsp.slots[i]))
            scsp_debug_add_instrument(new_scsp.slots[i].regs.sa);
      }
   }

   new_scsp.debug_mode = mode;
}

void scsp_debug_instrument_clear()
{
   int i;

   debug_instrument_pos = 0;
   for (i = 0; i < NUM_DEBUG_INSTRUMENTS; i++)
   {
      debug_instruments[i].sa = 0;
      debug_instruments[i].is_muted = 0;
   }
}

void scsp_debug_get_envelope(int chan, int * env, int * state)
{
   if (chan < 0 || chan > 31)
   {
      *env = 0x3FF;
      *state = 0;
      return;
   }
   *env = new_scsp.slots[chan].state.attenuation;
   *state = new_scsp.slots[chan].state.envelope;
}

int ScspDebugGetSlotInfo(int chan, u32 *sa, u32 *nsamples, int *pcm8b, int *lpctl, int *keyed)
{
   const struct SlotRegs *r;
   if (chan < 0 || chan > 31)
      return 0;
   r = &new_scsp.slots[chan].regs;
   *sa = r->sa;
   *nsamples = r->lea;
   *pcm8b = r->pcm8b;
   *lpctl = r->lpctl;
   *keyed = (new_scsp.slots[chan].state.keyed || r->kb) ? 1 : 0;
   return (r->lea != 0) || *keyed;
}

// ST-077-R2 : adresse d'un mot de l'anneau = (offset & ((0x2000 << RBL) - 1)) + (RBP << 12),
// en mots de 16 bits (scspdsp.c, io_addr).
int ScspDebugGetDspRing(u32 *addr, u32 *size)
{
   int i, used = 0;
   for (i = 0; i < 128; i++)
      if (scsp_dsp.mpro[i] != 0) { used = 1; break; }
   if (!used)
      return 0;
   *addr = ((u32)scsp_dsp.rbp << 12) * 2;
   *size = (0x2000u << scsp_dsp.rbl) * 2;
   return 1;
}

// Start address of the sample a slot plays, as used to identify instruments
u32 scsp_debug_get_slot_sa(int chan)
{
   if (chan < 0 || chan > 31)
      return 0;
   return new_scsp.slots[chan].regs.sa;
}



// ST-077-R2 Figure 4.8 (KEY_ON and KEY_OFF Sequence): KYONEX latches each
// slot's KYONB into an internal KEY_ON state. A KYONEX that finds KYONB = 1
// on a slot already in the ON state is ignored ("Ignore"); only a slot that
// went through KEY_OFF can be keyed on again.
// That state is not the envelope: a one-shot that reaches LEA stops as if
// released (end condition (2), op2) but stays keyed on until its KYONB is
// cleared. Testing the envelope instead restarted every finished one-shot
// whose KYONB was still 1 on the next KYONEX, i.e. whenever the sound driver
// started any other sound. The SEGA driver leaves KYONB set on its one-shots:
// Defcon 5's gunshot (slots 18/19, 8-bit, no loop) played again each time
// another sound was keyed on, three or four times per shot.
// Internal state of a slot at key on. Shared with ScspSlotResetDebug() so that
// the slot preview of the debugger starts exactly like the real key on.
static void slot_keyon_state(struct Slot * slot)
{
   slot->state.keyed = 1;
   change_envelope_state(slot, ATTACK);
   slot->state.attenuation = 0x280;
   slot->state.sample_counter = 0;
   slot->state.sample_offset = 0;
   slot->state.envelope_steps_taken = 0;

   if ( !slot->regs.pcm8b && (slot->regs.sa&0x01) ) {
     slot->regs.sa &= 0xFFFFFE ;
   }
}

void keyon(struct Slot * slot)
{
   if (!slot->state.keyed)
   {
      slot_keyon_state(slot);

#if 0
      LOG("kx:%d kb:%d sbctl:%d ssctl:%d lpctl:%d pcm8b:%d"
        " sa:%X lsa:%d, lea:%d d2r:%d d1r:%d hold:%d"
        " ar:%d ls:%d krs:%d dl:%d rr:%d si:%d sd:%d tl:%X"
        " mdl:%d mdxsl:%d mdysl:%d oct:%d fns:%d re:%d lfof:%d"
        " plfows:%d plfos:%d alfows:%d alfos:%d isel:%d imxl:%d disdl:%d"
        " dipan:%d efsdl:%d efpan:%d",
        slot->regs.kx,
        slot->regs.kb,
        slot->regs.sbctl,
        slot->regs.ssctl,
        slot->regs.lpctl,
        slot->regs.pcm8b,
        slot->regs.sa,
        slot->regs.lsa,
        slot->regs.lea,
        slot->regs.d2r,
        slot->regs.d1r,
        slot->regs.hold,
        slot->regs.ar,
        slot->regs.ls,
        slot->regs.krs,
        slot->regs.dl,
        slot->regs.rr,
        slot->regs.si,
        slot->regs.sd,
        slot->regs.tl,
        slot->regs.mdl,
        slot->regs.mdxsl,
        slot->regs.mdysl,
        slot->regs.oct,
        slot->regs.fns,
        slot->regs.re,
        slot->regs.lfof,
        slot->regs.plfows,
        slot->regs.plfos,
        slot->regs.alfows,
        slot->regs.alfos,
        slot->regs.isel,
        slot->regs.imxl,
        slot->regs.disdl,
        slot->regs.dipan,
        slot->regs.efsdl,
        slot->regs.efpan);
#endif

      if (new_scsp.debug_mode)
         scsp_debug_add_instrument(slot->regs.sa);
   }
   //otherwise ignore
}

void keyoff(struct Slot * slot)
{
   slot->state.keyed = 0;
   change_envelope_state(slot, RELEASE);

   // Key-off of a slot whose envelope had already decayed to silence:
   // it stops right away (ST-077-R2 end condition (1)).
   if (slot_is_stopped(slot))
      slot_stop_address(slot);
}

void keyonex(struct Scsp *s)
{
   int channel;
   for (channel = 0; channel < 32; channel++)
   {
     if (s->slots[channel].regs.kb) {

       //if ( s->slots[channel].state.envelope == RELEASE) {
       //LOG("keyon %d", channel);
       //}
       keyon(&s->slots[channel]);
     }
     else {
       //if ( s->slots[channel].state.envelope != RELEASE) {
       //  LOG("keyoff %d state %d", channel, s->slots[channel].state.envelope );
       //}
       keyoff(&s->slots[channel]);
     }
   }
}

void scsp_slot_write_byte(struct Scsp *s, u32 addr, u8 data)
{
   int slot_num = (addr >> 5) & 0x1f;
   struct Slot * slot = &s->slots[slot_num];
   u32 offset = (addr - (0x20 * slot_num));

   //SCSPLOG("Slot Write %d:%d \n", slot_num, addr);

   switch (offset)
   {
   case 0:
      slot->regs.kb = (data >> 3) & 1;//has to be done first

      if ((data >> 4) & 1) { //keyonex
        keyonex(s);
      }

      slot->regs.sbctl = (data >> 1) & 3;
      slot->regs.ssctl = (slot->regs.ssctl & 1) | ((data & 1) << 1);
      break;
   case 1:
      slot->regs.ssctl = (slot->regs.ssctl & 2) | ((data >> 7) & 1);
      slot->regs.lpctl = (data >> 5) & 3;
      slot->regs.pcm8b = (data >> 4) & 1;
      slot->regs.sa = (slot->regs.sa & 0xffff) | ((data & 0xf) << 16);
      break;
   case 2:
      slot->regs.sa = (slot->regs.sa & 0xf00ff) | (data << 8);
      break;
   case 3:
      slot->regs.sa = (slot->regs.sa & 0xfff00) | data;
      break;
   case 4:
      slot->regs.lsa = (slot->regs.lsa & 0x00ff) | (data << 8);
      break;
   case 5:
      slot->regs.lsa = (slot->regs.lsa & 0xff00) | data;
      break;
   case 6:
      slot->regs.lea = (slot->regs.lea & 0x00ff) | (data << 8);
      break;
   case 7:
      slot->regs.lea = (slot->regs.lea & 0xff00) | data;
      break;
   case 8:
      slot->regs.d2r = (data >> 3) & 0x1f;
      slot->regs.d1r = (slot->regs.d1r & 3) | ((data & 0x7) << 2);
      break;
   case 9:
      slot->regs.d1r = (slot->regs.d1r & 0x1c) | ((data >> 6) & 3);
      slot->regs.hold = (data >> 5) & 1;
      slot->regs.ar = data & 0x1f;   // EGHOLD: see op5
      break;
   case 10:
      slot->regs.unknown1 = (data >> 7) & 1;
      slot->regs.ls = (data >> 6) & 1;
      slot->regs.krs = (data >> 2) & 0xf;
      slot->regs.dl = (slot->regs.dl & 0x7) | ((data & 3) << 3);
      break;
   case 11:
      slot->regs.dl = (slot->regs.dl & 0x18) | ((data >> 5) & 7);
      slot->regs.rr = data & 0x1f;
      break;
   case 12:
      slot->regs.unknown2 = (data >> 2) & 3;
      slot->regs.si = (data >> 1) & 1;
      slot->regs.sd = data & 1;
      break;
   case 13:
      slot->regs.tl = data;
      break;
   case 14:
      slot->regs.mdl = (data >> 4) & 0xf;
      slot->regs.mdxsl = (slot->regs.mdxsl & 0x3) | ((data & 0xf) << 2);
      break;
   case 15:
      slot->regs.mdxsl = (slot->regs.mdxsl & 0x3C) | ((data >> 6) & 3);
      slot->regs.mdysl = data & 0x3f;
      break;
   case 16:
      slot->regs.unknown3 = (data >> 7) & 1;
      slot->regs.oct = (data >> 3) & 0xf;
      slot->regs.unknown4 = (data >> 2) & 1;
      slot->regs.fns = (slot->regs.fns & 0xff) | ((data & 0x3) << 8);   // FNS[9:8], bit 10 is unknown4
      break;
   case 17:
      slot->regs.fns = (slot->regs.fns & 0x300) | data;
      break;
   case 18:
      slot->regs.re = (data >> 7) & 1;
      slot->regs.lfof = (data >> 2) & 0x1f;
      slot->regs.plfows = data & 3;
      break;
   case 19:
      slot->regs.plfos = (data >> 5) & 7;
      slot->regs.alfows = (data >> 3) & 3;
      slot->regs.alfos = data & 7;
      break;
   case 20:
      //nothing here
      break;
   case 21:
      slot->regs.unknown5 = (data >> 7) & 1;
      slot->regs.isel = (data >> 3) & 0xf;
      slot->regs.imxl = data & 7;
      break;
   case 22:
      slot->regs.disdl = (data >> 5) & 7;
      slot->regs.dipan = data & 0x1f;
      break;
   case 23:
      slot->regs.efsdl = (data >> 5) & 7;
      slot->regs.efpan = data & 0x1f;
      break;
   default:
      break;
   }
}

u8 scsp_slot_read_byte(struct Scsp *s, u32 addr)
{
   int slot_num = (addr >> 5) & 0x1f;
   struct Slot * slot = &s->slots[slot_num];
   u32 offset = (addr - (0x20 * slot_num));
   u8 data = 0;

   switch (offset)
   {
   case 0:
      data |= slot->regs.kb << 3;
      data |= slot->regs.sbctl << 1;
      data |= (slot->regs.ssctl >> 1) & 1;
      break;
   case 1:
      data |= (slot->regs.ssctl & 1) << 7;
      data |= slot->regs.lpctl << 5;
      data |= slot->regs.pcm8b << 4;
      data |= (slot->regs.sa & 0xf0000) >> 16;
      break;
   case 2:
      data |= (slot->regs.sa & 0xff00) >> 8;
      break;
   case 3:
      data |= slot->regs.sa & 0xff;
      break;
   case 4:
      data |= (slot->regs.lsa & 0xff00) >> 8;
      break;
   case 5:
      data |= slot->regs.lsa & 0xff;
      break;
   case 6:
      data |= (slot->regs.lea & 0xff00) >> 8;
      break;
   case 7:
      data |= slot->regs.lea & 0xff;
      break;
   case 8:
      data |= slot->regs.d2r << 3;
      data |= slot->regs.d1r >> 2;
      break;
   case 9:
      data |= slot->regs.d1r << 6;
      data |= slot->regs.hold << 5;
      data |= slot->regs.ar;
      break;
   case 10:
      data |= slot->regs.unknown1 << 7;
      data |= slot->regs.ls << 6;
      data |= slot->regs.krs << 2;
      data |= slot->regs.dl >> 3;
      break;
   case 11:
      data |= slot->regs.dl << 5;
      data |= slot->regs.rr;
      break;
   case 12:
      data |= slot->regs.unknown2 << 2;
      data |= slot->regs.si << 1;
      data |= slot->regs.sd;
      break;
   case 13:
      data |= slot->regs.tl;
      break;
   case 14:
      data |= slot->regs.mdl << 4;
      data |= slot->regs.mdxsl >> 2;
      break;
   case 15:
      data |= slot->regs.mdxsl << 6;
      data |= slot->regs.mdysl;
      break;
   case 16:
      data |= slot->regs.unknown3 << 7;
      data |= slot->regs.oct << 3;
      data |= slot->regs.unknown4 << 2;
      data |= slot->regs.fns >> 8;
      break;
   case 17:
      data |= slot->regs.fns;
      break;
   case 18:
      data |= slot->regs.re << 7;
      data |= slot->regs.lfof << 2;
      data |= slot->regs.plfows;
      break;
   case 19:
      data |= slot->regs.plfos << 5;
      data |= slot->regs.alfows << 3;
      data |= slot->regs.alfos;
      break;
   case 20:
      //nothing
      break;
   case 21:
      data |= slot->regs.unknown5 << 7;
      data |= slot->regs.isel << 3;
      data |= slot->regs.imxl;
      break;
   case 22:
      data |= slot->regs.disdl << 5;
      data |= slot->regs.dipan;
      break;
   case 23:
      data |= slot->regs.efsdl << 5;
      data |= slot->regs.efpan;
      break;
   }

   return data;
}

void scsp_slot_write_word(struct Scsp *s, u32 addr, u16 data)
{
   int slot_num = (addr >> 5) & 0x1f;
   struct Slot * slot = &s->slots[slot_num];
   u32 offset = (addr - (0x20 * slot_num));

   //SCSPLOG("Slot Write %d:%d\n", slot_num, addr);

   switch (offset >> 1)
   {
   case 0:
      slot->regs.kb = (data >> 11) & 1;//has to be done before keyonex

      if (data & (1 << 12)){
        keyonex(s);
      }

      slot->regs.sbctl = (data >> 9) & 3;
      slot->regs.ssctl = (data >> 7) & 3;
      slot->regs.lpctl = (data >> 5) & 3;
      slot->regs.pcm8b = (data >> 4) & 1;
      slot->regs.sa = (slot->regs.sa & 0xffff) | ((data & 0xf) << 16);
      break;
   case 1:
      slot->regs.sa = (slot->regs.sa & 0xf0000) | data;
      break;
   case 2:
      slot->regs.lsa = data;
      break;
   case 3:
      slot->regs.lea = data;
      break;
   case 4:
      slot->regs.d2r = data >> 11;
      slot->regs.d1r = (data >> 6) & 0x1f;
      slot->regs.hold = (data >> 5) & 1;
      slot->regs.ar = data & 0x1f;   // EGHOLD: see op5
      break;
   case 5:
      slot->regs.unknown1 = (data >> 15) & 1;
      slot->regs.ls = (data >> 14) & 1;
      slot->regs.krs = (data >> 10) & 0xf;
      slot->regs.dl = (data >> 5) & 0x1f;
      slot->regs.rr = data & 0x1f;
      break;
   case 6:
      slot->regs.unknown2 = (data >> 10) & 3;
      slot->regs.si = (data >> 9) & 1;
      slot->regs.sd = (data >> 8) & 1;
      slot->regs.tl = data & 0xff;
      break;
   case 7:
      slot->regs.mdl = (data >> 12) & 0xf;
      slot->regs.mdxsl = (data >> 6) & 0x3f;
      slot->regs.mdysl = data & 0x3f;
      break;
   case 8:
      slot->regs.unknown3 = (data >> 15) & 1;
      slot->regs.unknown4 = (data >> 10) & 1;
      slot->regs.oct = (data >> 11) & 0xf;
      slot->regs.fns = data & 0x3ff;   // FNS[9:0] (ST-077-R2 p.73), bit 10 is unknown4
      break;
   case 9:
      slot->regs.re = (data >> 15) & 1;
      slot->regs.lfof = (data >> 10) & 0x1f;
      slot->regs.plfows = (data >> 8) & 3;
      slot->regs.plfos = (data >> 5) & 7;
      slot->regs.alfows = (data >> 3) & 3;
      slot->regs.alfos = data & 7;
      break;
   case 10:
      slot->regs.unknown5 = (data >> 7) & 1;
      slot->regs.isel = (data >> 3) & 0xf;
      slot->regs.imxl = data & 7;
      break;
   case 11:
      slot->regs.disdl = (data >> 13) & 7;
      slot->regs.dipan = (data >> 8) & 0x1f;
      slot->regs.efsdl = (data >> 5) & 7;
      slot->regs.efpan = data & 0x1f;
      break;
   default:
      break;
   }
}

u16 scsp_slot_read_word(struct Scsp *s, u32 addr)
{
   int slot_num = (addr >> 5) & 0x1f;
   struct Slot * slot = &s->slots[slot_num];
   u32 offset = (addr - (0x20 * slot_num));
   u16 data = 0;

   switch (offset >> 1)
   {
   case 0:
      //keyonex not stored
      data |= slot->regs.kb << 11;
      data |= slot->regs.sbctl << 9;
      data |= slot->regs.ssctl << 7;
      data |= slot->regs.lpctl << 5;
      data |= slot->regs.pcm8b << 4;
      data |= (slot->regs.sa >> 16) & 0xf;
      break;
   case 1:
      data = slot->regs.sa & 0xffff;
      break;
   case 2:
      data = slot->regs.lsa;
      break;
   case 3:
      data = slot->regs.lea;
      break;
   case 4:
      data |= slot->regs.d2r << 11;
      data |= slot->regs.d1r << 6;
      data |= slot->regs.hold << 5;
      data |= slot->regs.ar;
      break;
   case 5:
      data |= slot->regs.unknown1 << 15;
      data |= slot->regs.ls << 14;
      data |= slot->regs.krs << 10;
      data |= slot->regs.dl << 5;
      data |= slot->regs.rr;
      break;
   case 6:
      data |= slot->regs.unknown2 << 10;
      data |= slot->regs.si << 9;
      data |= slot->regs.sd << 8;
      data |= slot->regs.tl;
      break;
   case 7:
      data |= slot->regs.mdl << 12;
      data |= slot->regs.mdxsl << 6;
      data |= slot->regs.mdysl;
      break;
   case 8:
      data |= slot->regs.unknown3 << 15;
      data |= slot->regs.oct << 11;
      data |= slot->regs.unknown4 << 10;
      data |= slot->regs.fns;
      break;
   case 9:
      data |= slot->regs.re << 15;
      data |= slot->regs.lfof << 10;
      data |= slot->regs.plfows << 8;
      data |= slot->regs.plfos << 5;
      data |= slot->regs.alfows << 3;
      data |= slot->regs.alfos;
      break;
   case 10:
      data |= slot->regs.unknown5 << 7;
      data |= slot->regs.isel << 3;
      data |= slot->regs.imxl;
      break;
   case 11:
      data |= slot->regs.disdl << 13;
      data |= slot->regs.dipan << 8;
      data |= slot->regs.efsdl << 5;
      data |= slot->regs.efpan;
      break;
   }
   return data;
}

void get_panning(int pan, int * pan_val_l, int * pan_val_r)
{
   if (pan & 0x10)
   {
      //negative values
      *pan_val_l = 0;
      *pan_val_r = pan & 0xf;
   }
   else
   {
      *pan_val_l = pan & 0xf;
      *pan_val_r = 0;
   }
}

/* Pan attenuation: 3 dB per step (ST-241-042795 section 7.2, "Details on SCSP Pan
 * (32 Levels)": 01h = -3 dB ... 0Eh = -42 dB, 0Fh = -infinity). The mixer used
 * to shift by the pan amount, i.e. 6 dB per step, twice the real attenuation.
 * An even step is an exact shift (6 dB per 2 steps), an odd one adds -3 dB
 * (x 181/256 = 0.707). @p amount is the low 4 bits of the pan value. */
static s32 scsp_pan_apply(s32 v, int amount)
{
   if (amount >= 15)
      return 0;                         /* -infinity */
   v >>= (amount >> 1);
   if (amount & 1)
      v = (v * 181) >> 8;
   return v;
}

int get_sdl_shift(int sdl)
{
   if (sdl == 0)
      return 16;//-infinity
   else return (7 - sdl);
}

void generate_sample(struct Scsp * s, int rbp, int rbl, s16 * out_l, s16* out_r, int mvol, s16 cd_in_l, s16 cd_in_r)
{
   int step_num = 0;
   int i = 0;
   int mvol_shift = 0;
   s32 outl32 = 0;
   s32 outr32 = 0;

   //run 32 steps to generate 1 full sample (512 clock cycles at 22579200hz)
   //7 operations happen simultaneously on different channels due to pipelining
   for (step_num = 0; step_num < 32; step_num++)
   {
      int last_step = (step_num - 6) & 0x1f;
      int debug_muted = 0;

      // op7 d'abord : un slot ecrit dans SOUS au meme pas que l'OP2 qui le
      // lit doit etre visible (ST-077-R2 p.57 : jusqu'a 27 slots ecrits sont
      // utilisables par le slot 0, limite 3BH de l'equation 4.1).
      op7(&s->slots[(step_num - 6) & 0x1f],s);//sound stack write
      op1(&s->slots[step_num]);//phase, pitch lfo
      op2(&s->slots[(step_num - 1) & 0x1f],s);//address pointer, modulation data read
      op3(&s->slots[(step_num - 2) & 0x1f]);//waveform dram read
      op4(&s->slots[(step_num - 3) & 0x1f]);//interpolation, eg, amplitude lfo
      op5(&s->slots[(step_num - 4) & 0x1f]);//level calc 1
      op6(&s->slots[(step_num - 5) & 0x1f]);//level calc 2
      s->sound_stack_pos = (s->sound_stack_pos + 1) & 0x3f;

      if (s->debug_mode)
      {
         if (scsp_debug_instrument_check_is_muted(s->slots[last_step].regs.sa))
            debug_muted = 1;
      }

      if (!debug_muted)
      {
         int disdl = get_sdl_shift(s->slots[last_step].regs.disdl);

         s16 disdl_applied = (s->slots[last_step].state.output >> disdl);

         s16 mixs_input = s->slots[last_step].state.output >>
            get_sdl_shift(s->slots[last_step].regs.imxl);

         int pan_val_l = 0, pan_val_r = 0;

         get_panning(s->slots[last_step].regs.dipan, &pan_val_l, &pan_val_r);

         outl32 = outl32 + scsp_pan_apply(disdl_applied, pan_val_l);
         outr32 = outr32 + scsp_pan_apply(disdl_applied, pan_val_r);
         scsp_dsp.mixs[s->slots[last_step].regs.isel] += (mixs_input * 16);
      }
   }

   scsp_dsp.rbp = rbp;
   scsp_dsp.rbl = rbl;

   scsp_dsp.exts[0] = cd_in_l;
   scsp_dsp.exts[1] = cd_in_r;

   if (scsp_dsp.updated){

	   for (i = 127; i >= 0; --i)
	   {
		   if( scsp_dsp.mpro[i] != 0 )
			   break;
	   }
	   scsp_dsp.last_step = i + 1;
	   scsp_dsp.updated = 0;
   }

   // BUG CORRIGE : ScspDspCheckBreakpoints() existe et est documentee dans
   // scspdsp.h ("Called once per MPRO step ... from the scsp.c sample
   // loop, right before ScspDspExec()") mais n'etait appelee nulle part
   // dans tout le projet -- les breakpoints DSP SCSP ne pouvaient donc
   // jamais se declencher, meme une fois l'UI (UIDebugSCSPDSP) cablee sur
   // ScspDspAddCodeBreakpoint()/ScspDspSetBreakpointCallBack().
   for (i = 0; i < scsp_dsp.last_step; i++) {
      ScspDspCheckBreakpoints(i);
      ScspDspExec(&scsp_dsp, i, SoundRam);
   }

   if (!scsp_dsp.mdec_ct){
     scsp_dsp.mdec_ct = (0x2000 << rbl);
   }
   scsp_dsp.mdec_ct--;

   for (i = 0; i < 16; i++)
      scsp_dsp.mixs[i] = 0;

   for (i = 0; i < 18; i++)//16,17 are exts0/1
   {
      int efsdl = get_sdl_shift(s->slots[i].regs.efsdl);
      s16 efsdl_applied = 0;

      int pan_val_l = 0, pan_val_r = 0;
      s16 panned_l = 0, panned_r = 0;

      if (i < 16)
        efsdl_applied = (scsp_dsp.efreg[i] >> efsdl);
      else if (i == 16)
        efsdl_applied = scsp_dsp.exts[0] >>  efsdl;
      else if (i == 17)
        efsdl_applied = scsp_dsp.exts[1] >>  efsdl;

      get_panning(s->slots[i].regs.efpan, &pan_val_l, &pan_val_r);

      panned_l = (s16)scsp_pan_apply(efsdl_applied, pan_val_l);
      panned_r = (s16)scsp_pan_apply(efsdl_applied, pan_val_r);

      outl32 = outl32 + panned_l;
      outr32 = outr32 + panned_r;
   }
   mvol_shift = 0xf - mvol;

   /* Volume general : pas de 3 dB (0,5 bit par pas), 0 = silence. Kronos decalait de (15 - MVOL) bits entiers, soit
    * 6 dB par pas (MVOL=12 : -18 dB au lieu de -9 dB). Formule d'Ymir (hw/scsp/scsp.cpp, applyMasterVolume) : decalage
    * de mvol_shift/2 bits puis, pour un pas impair, x0,75. (Reference externe : pas trouvee dans les docs du projet.) */
   if (mvol == 0)
   {
      outl32 = 0;
      outr32 = 0;
   }
   else
   {
      outl32 = (outl32 * 256) >> (mvol_shift >> 1);
      outr32 = (outr32 * 256) >> (mvol_shift >> 1);
      if (mvol_shift & 1)
      {
         outl32 -= outl32 >> 2;
         outr32 -= outr32 >> 2;
      }
      outl32 >>= 8;
      outr32 >>= 8;
   }
   *out_l = min(SHRT_MAX, max(SHRT_MIN, outl32));
   *out_r = min(SHRT_MAX, max(SHRT_MIN, outr32));
}

void new_scsp_reset(struct Scsp* s)
{
   int slot_num;
   memset(s, 0, sizeof(struct Scsp));

   for (slot_num = 0; slot_num < 32; slot_num++)
   {
      s->slots[slot_num].state.attenuation = 0x3FF;
      s->slots[slot_num].state.envelope = RELEASE;
      s->slots[slot_num].state.num = slot_num;
   }

   fill_plfo_tables();
   fill_alfo_tables();
   fill_plfo_mult();

   memset(&scsp_dsp, 0, sizeof(ScspDsp));

   new_scsp_outbuf_pos = 0;
   new_scsp_cycles = 0;
}

////////////////////////////////////////////////////////////////

#ifndef PI
#define PI 3.14159265358979323846
#endif

#define SCSP_FREQ         44100                                     // SCSP frequency

#define SCSP_RAM_SIZE     0x080000                                  // SCSP RAM size
#define SCSP_RAM_MASK     (SCSP_RAM_SIZE - 1)

#define SCSP_MIDI_IN_EMP  0x01                                      // MIDI flags
#define SCSP_MIDI_IN_FUL  0x02
#define SCSP_MIDI_IN_OVF  0x04
#define SCSP_MIDI_OUT_EMP 0x08
#define SCSP_MIDI_OUT_FUL 0x10

#define SCSP_ENV_RELEASE  3                                         // Envelope phase
#define SCSP_ENV_SUSTAIN  2
#define SCSP_ENV_DECAY    1
#define SCSP_ENV_ATTACK   0

#define SCSP_FREQ_HB      19                                        // Freq counter int part
#define SCSP_FREQ_LB      10                                        // Freq counter float part

#define SCSP_ENV_HB       10                                        // Env counter int part
#define SCSP_ENV_LB       10                                        // Env counter float part

#define SCSP_LFO_HB       10                                        // LFO counter int part
#define SCSP_LFO_LB       10                                        // LFO counter float part

#define SCSP_ENV_LEN      (1 << SCSP_ENV_HB)                        // Env table len
#define SCSP_ENV_MASK     (SCSP_ENV_LEN - 1)                        // Env table mask

#define SCSP_FREQ_LEN     (1 << SCSP_FREQ_HB)                       // Freq table len
#define SCSP_FREQ_MASK    (SCSP_FREQ_LEN - 1)                       // Freq table mask

#define SCSP_LFO_LEN      (1 << SCSP_LFO_HB)                        // LFO table len
#define SCSP_LFO_MASK     (SCSP_LFO_LEN - 1)                        // LFO table mask

#define SCSP_ENV_AS       0                                         // Env Attack Start
#define SCSP_ENV_DS       (SCSP_ENV_LEN << SCSP_ENV_LB)             // Env Decay Start
#define SCSP_ENV_AE       (SCSP_ENV_DS - 1)                         // Env Attack End
#define SCSP_ENV_DE       (((2 * SCSP_ENV_LEN) << SCSP_ENV_LB) - 1) // Env Decay End

#define SCSP_ATTACK_R     (u32) (8 * 44100)
#define SCSP_DECAY_R      (u32) (12 * SCSP_ATTACK_R)

////////////////////////////////////////////////////////////////

typedef struct slot_t
{
  u8 swe;      // stack write enable
  u8 sdir;     // sound direct
  u8 pcm8b;    // PCM sound format

  u8 sbctl;    // source bit control
  u8 ssctl;    // sound source control
  u8 lpctl;    // loop control

  u8 key;      // KEY_ state
  u8 keyx;     // still playing regardless the KEY_ state (hold, decay)

  s8 *buf8;    // sample buffer 8 bits
  s16 *buf16;  // sample buffer 16 bits

  u32 fcnt;    // phase counter
  u32 finc;    // phase step adder
  u32 finct;   // non adjusted phase step

  s32 ecnt;    // envelope counter
  s32 *einc;    // envelope current step adder
  s32 einca;   // envelope step adder for attack
  s32 eincd;   // envelope step adder for decay 1
  s32 eincs;   // envelope step adder for decay 2
  s32 eincr;   // envelope step adder for release
  s32 ecmp;    // envelope compare to raise next phase
  u32 ecurp;   // envelope current phase (attack / decay / release ...)
  s32 env;     // envelope multiplier (at time of last update)

  void (*enxt)(struct slot_t *);  // envelope function pointer for next phase event

  u32 lfocnt;   // lfo counter
  s32 lfoinc;   // lfo step adder

  u32 sa;       // start address
  u32 lsa;      // loop start address
  u32 lea;      // loop end address

  s32 tl;       // total level
  s32 sl;       // sustain level

  s32 ar;       // attack rate
  s32 dr;       // decay rate
  s32 sr;       // sustain rate
  s32 rr;       // release rate

  s32 *arp;     // attack rate table pointer
  s32 *drp;     // decay rate table pointer
  s32 *srp;     // sustain rate table pointer
  s32 *rrp;     // release rate table pointer

  u32 krs;      // key rate scale

  s32 *lfofmw;  // lfo frequency modulation waveform pointer
  s32 *lfoemw;  // lfo envelope modulation waveform pointer
  u8 lfofms;    // lfo frequency modulation sensitivity
  u8 lfoems;    // lfo envelope modulation sensitivity
  u8 fsft;      // frequency shift (used for freq lfo)

  u8 mdl;       // modulation level
  u8 mdx;       // modulation source X
  u8 mdy;       // modulation source Y

  u8 imxl;      // input sound level
  u8 disll;     // direct sound level left
  u8 dislr;     // direct sound level right
  u8 efsll;     // effect sound level left
  u8 efslr;     // effect sound level right

  u8 eghold;    // eg type envelope hold
  u8 lslnk;     // loop start link (start D1R when start loop adr is reached)

  // NOTE: Previously there were u8 pads here to maintain 4-byte alignment.
  //       There are current 22 u8's in this struct and 1 u16. This makes 24
  //       bytes, so there are no pads at the moment.
  //
  //       I'm not sure this is at all necessary either, but keeping this note
  //       in case.
} slot_t;

typedef struct scsp_t
{
  u32 mem4b;            // 4mbit memory
  u32 mvol;             // master volume

  u32 rbl;              // ring buffer lenght
  u32 rbp;              // ring buffer address (pointer)

  u32 mslc;             // monitor slot
  u32 ca;               // call address
  u32 sgc;              // phase
  u32 eg;               // envelope

  u32 dmea;             // dma memory address start
  u32 drga;             // dma register address start
  u32 dmfl;             // dma flags (direction / gate 0 ...)
  u32 dmlen;            // dma transfer len

  u8 midinbuf[4];       // midi in buffer
  u8 midoutbuf[4];      // midi out buffer
  u8 midincnt;          // midi in buffer size
  u8 midoutcnt;         // midi out buffer size
  u8 midflag;           // midi flag (empty, full, overflow ...)
  u8 midflag2;          // midi flag 2 (here only for alignement)

  s32 timacnt;          // timer A counter
  u32 timasd;           // timer A step diviser
  s32 timbcnt;          // timer B counter
  u32 timbsd;           // timer B step diviser
  s32 timccnt;          // timer C counter
  u32 timcsd;           // timer C step diviser

  u32 scieb;            // allow sound cpu interrupt
  u32 scipd;            // pending sound cpu interrupt

  u32 scilv0;           // IL0 M68000 interrupt pin state
  u32 scilv1;           // IL1 M68000 interrupt pin state
  u32 scilv2;           // IL2 M68000 interrupt pin state

  u32 mcieb;            // allow main cpu interrupt
  u32 mcipd;            // pending main cpu interrupt

  u8 *scsp_ram;         // scsp ram pointer
  void (*mintf)(void);  // main cpu interupt function pointer
  void (*sintf)(u32);   // sound cpu interrupt function pointer

  s32 stack[32 * 2];    // two last generation slot output (SCSP STACK)
  slot_t slot[32];      // 32 slots
} scsp_t;

////////////////////////////////////////////////////////////////

static s32 scsp_env_table[SCSP_ENV_LEN * 2];  // envelope curve table (attack & decay)

static s32 scsp_lfo_sawt_e[SCSP_LFO_LEN];     // lfo sawtooth waveform for envelope
static s32 scsp_lfo_squa_e[SCSP_LFO_LEN];     // lfo square waveform for envelope
static s32 scsp_lfo_tri_e[SCSP_LFO_LEN];      // lfo triangle waveform for envelope
static s32 scsp_lfo_noi_e[SCSP_LFO_LEN];      // lfo noise waveform for envelope

static s32 scsp_lfo_sawt_f[SCSP_LFO_LEN];     // lfo sawtooth waveform for frequency
static s32 scsp_lfo_squa_f[SCSP_LFO_LEN];     // lfo square waveform for frequency
static s32 scsp_lfo_tri_f[SCSP_LFO_LEN];      // lfo triangle waveform for frequency
static s32 scsp_lfo_noi_f[SCSP_LFO_LEN];      // lfo noise waveform frequency

static s32 scsp_attack_rate[0x40 + 0x20];     // envelope step for attack
static s32 scsp_decay_rate[0x40 + 0x20];      // envelope step for decay
static s32 scsp_null_rate[0x20];              // null envelope step

static s32 scsp_lfo_step[32];                 // directly give the lfo counter step

static s32 scsp_tl_table[256];                // table of values for total level attentuation

static u8 scsp_reg[0x1000];

static u8 *scsp_isr;
static u8 *scsp_ccr;
static u8 *scsp_dcr;


static scsp_t   scsp;                         // SCSP structure



#define CDDA_NUM_BUFFERS	2*75

static union {
   u8 data[CDDA_NUM_BUFFERS*2352];
} cddabuf;
static unsigned int cdda_next_in=0;               // Next sector buffer offset to receive into
static volatile u32 cdda_out_left;              // Bytes of CDDA left to output
static u32 cdda_rd_pos = 0;                     // Next byte to output (sound thread only)

/* CD-DA ring buffer, single producer / single consumer.
 *
 * The producer is the main thread (Cs2ReadFilteredSector -> ScspReceiveCDDA,
 * one 2352-byte sector at a time), the consumer is the sound thread
 * (new_scsp_run_sample, 4 bytes per output sample). cdda_out_left was
 * updated by both with plain "+= 2352" / "-= 4": a read-modify-write of one
 * thread landing in the middle of the other's was lost, and the read
 * position, recomputed from cdda_next_in - cdda_out_left, then jumped. The
 * read position is now owned by the consumer (cdda_rd_pos), the write
 * position by the producer (cdda_next_in), and only the fill level is
 * shared, through atomic adds. */
static INLINE u32 cdda_left_get(void)
{
#if defined(_MSC_VER)
   return (u32)_InterlockedOr((volatile long *)&cdda_out_left, 0);
#else
   return __atomic_load_n(&cdda_out_left, __ATOMIC_ACQUIRE);
#endif
}

static INLINE void cdda_left_add(s32 delta)
{
#if defined(_MSC_VER)
   _InterlockedExchangeAdd((volatile long *)&cdda_out_left, (long)delta);
#else
   __atomic_fetch_add(&cdda_out_left, (u32)delta, __ATOMIC_ACQ_REL);
#endif
}

/* CD-DA feed rate.
 *
 * ST-162 1.7 (d): CD-DA is always read at standard speed, 75 sectors per
 * second, i.e. exactly the 44100 x 4 bytes per second the SCSP plays.
 * The CD block clock used to run 6.4 % (PAL) / 7.2 % (NTSC) fast: the "CDB"
 * column of the cycle table in yabause.c was handed out as 68 us per line
 * (now converted to exact microseconds, see SubSystemUs in yabause.c).
 * CD-DA sectors therefore arrived about 5 per second faster than the SCSP
 * played them. ScspReceiveCDDA was meant
 * to correct that (slower reads above 3/4 of the buffer), but the play loop
 * in Cs2Exec_unit called Cs2SetTiming(1) right after it and put the period
 * back to 40000: the 150-sector buffer filled up in 25-30 s, then every new
 * sector overwrote audio not yet played (Spot Goes to Hollywood: in-game
 * music fine at first, garbled after 20-30 s).
 *
 * The period of the next CD-DA sector is now adjusted around 40000
 * (13333 us * 3, Cs2SetTiming) in proportion to the amount of audio
 * buffered, so the buffer settles near CDDA_TARGET_SECTORS. With the CD
 * clock now exact this only absorbs the rounding of the frame-sized bursts
 * of the two threads, but it still holds for a clock error up to
 * +/- 20 %. That keeps about 0.1 s of audio
 * ahead of the SCSP: enough to ride out the frame-sized bursts of the sound
 * thread, and the FAD reported to the game stays close to what is heard.
 * Cs2Exec_unit no longer overrides this period for CD-DA sectors. */
#define CDDA_SECTOR_BYTES     2352
#define CDDA_PERIOD_NOMINAL   40000   /* 13333.333 us * 3, 75 sectors/s */
#define CDDA_TARGET_SECTORS   8
#define CDDA_PERIOD_STEP      1250    /* per sector away from the target */
#define CDDA_PERIOD_MIN       32000   /* 1.25x */
#define CDDA_PERIOD_MAX       48000   /* 0.83x */

////////////////////////////////////////////////////////////////

static void scsp_env_null_next(slot_t *slot);
static void scsp_release_next(slot_t *slot);
static void scsp_sustain_next(slot_t *slot);
static void scsp_decay_next(slot_t *slot);
static void scsp_attack_next(slot_t *slot);
static void scsp_slot_update_keyon(slot_t *slot);

//////////////////////////////////////////////////////////////////////////////

static int scsp_mute_flags = 0;
static int scsp_volume = 100;

/* Output level of the emulator (a host feature, not Saturn hardware). It is
   applied here, once, to the samples that go to the output ring, so that every
   sound core behaves the same: the sound cores themselves stay at unity.
   Gain in Q16, 65536 = original level. Above unity a soft clipper replaces the
   hard 16 bit clamp of the sound cores. */
#define SCSP_GAIN_UNITY   65536
#define SCSP_GAIN_MAX     (4 * SCSP_GAIN_UNITY)
#define SCSP_CLIP_KNEE    24576
static volatile s32 scsp_out_gain = SCSP_GAIN_UNITY;
static volatile s32 scsp_cdda_gain = SCSP_GAIN_UNITY;
static volatile int scsp_mute_on_turbo = 0;

/* Linear below the knee, then a curve with the same slope at the knee that
   tends to full scale without reaching it. */
static s32 scsp_soft_clip(s64 v)
{
  const s64 range = 32767 - SCSP_CLIP_KNEE;
  s64 a = (v < 0) ? -v : v;
  if (a > SCSP_CLIP_KNEE) {
    s64 d = a - SCSP_CLIP_KNEE;
    a = SCSP_CLIP_KNEE + (range * d) / (d + range);
  }
  return (s32)((v < 0) ? -a : a);
}

static s32 scsp_apply_gain(s32 sample, s32 gain)
{
  if (gain == SCSP_GAIN_UNITY)
    return sample;              /* bit exact */
  if (gain < SCSP_GAIN_UNITY)
    return (s32)(((s64)sample * gain) / SCSP_GAIN_UNITY);
  return scsp_soft_clip(((s64)sample * gain) / SCSP_GAIN_UNITY);
}
static bool thread_running = false;
static int scsp_sample_count = 0;
static int scsp_checktime = 0;
////////////////////////////////////////////////////////////////
// Misc

static int
scsp_round (double val)
{
  return (int)(val + 0.5);
}


////////////////////////////////////////////////////////////////
// Interrupts

static INLINE void
scsp_trigger_main_interrupt (u32 id)
{
  SCSPLOG ("scsp main interrupt accepted %.4X\n", id);
  scsp.mintf();
}

void scsp_check_interrupt() {
  unsigned mask_test;
  unsigned lvmasked[3];
  unsigned level = 0;

  mask_test = scsp.scipd & scsp.scieb;
  if (mask_test &~0xFF)
    mask_test = (mask_test & 0xFF) | 0x80;

  lvmasked[0] = (scsp.scilv0 & mask_test) << 0;
  lvmasked[1] = (scsp.scilv1 & mask_test) << 1;
  lvmasked[2] = (scsp.scilv2 & mask_test) << 2;

  for (unsigned i = 0; i < 8; i++)
  {
    unsigned l = (lvmasked[0] & 0x1) | (lvmasked[1] & 0x2) | (lvmasked[2] & 0x4);

    if (l > level)
      level = l;

    lvmasked[0] >>= 1;
    lvmasked[1] >>= 1;
    lvmasked[2] >>= 1;
  }
  if (level != 0) {
    SCSPLOG("SCSP LV0=%08X, LV1=%08X, LV2=%08X, SCIPD = %08X, SCIEB = %08X\n",
      scsp.scilv0, scsp.scilv1, scsp.scilv2, scsp.scipd, scsp.scieb);
  }
  /* Always drive the line, 0 included: once SCIRE has cleared the last
     pending source the 68000 IRQ must drop (see M68KMusashiSetIRQ). */
  scsp.sintf(level);
}

static INLINE void
scsp_trigger_sound_interrupt (u32 id)
{
   /* The IRQ level is the highest level among ALL pending and enabled
      sources (Mednafen RecalcSoundInt), not the level of the source that
      just fired: a timer A (level 3) firing while a level-5 source was
      still pending used to lower the line to 3. scsp_check_interrupt()
      computes that maximum and drives the line (0 included). */
   (void)id;
   scsp_check_interrupt();
}

////////////////////////////////////////////////////////////////

void scsp_main_interrupt (u32 id)
{
//  if (scsp.mcipd & id) return;
//  if (id != 0x400) SCSPLOG("scsp main interrupt %.4X\n", id);

  scsp.mcipd |= id;
  WRITE_THROUGH (scsp.mcipd);

  if (scsp.mcieb & id)
    scsp_trigger_main_interrupt (id);
}

void scsp_sound_interrupt (u32 id)
{
//  if (scsp.scipd & id) return;

//  SCSPLOG ("scsp sound interrupt %.4X\n", id);

  scsp.scipd |= id;
  WRITE_THROUGH (scsp.scipd);

  if (scsp.scieb & id)
    scsp_trigger_sound_interrupt (id);
}

/* ===== Option de compatibilite : son de Yatterman Plus (ST-V yattrmnp) =====
 * Le SH2 envoie "A2 01 00 FF" au pilote 68K du jeu (MVOL = 0) et aucune commande ne remonte ensuite le
 * volume ; les sequences du pilote n'avancent que sur des octets MIDI-in 0xF8. Le mecanisme materiel qui rend
 * le son audible n'est pas identifie : cette compatibilite n'emule PAS le materiel. Les ports Qt et
 * libretro l'activent toujours (aucune option). Activee ET jeu reconnu comme Yatterman Plus :
 *   - une ecriture de MVOL a 0 devient 15 (volume maximal) ;
 *   - 0,8 octet MIDI-in 0xF8 par image est injecte. */
#define YATTER_COMPAT_MVOL 15
#define YATTER_COMPAT_MIDI_X100 80
/* Fantasy Zone: values chosen by ear, no hardware reference. */
#define FZ_COMPAT_MIDI_X100 720
/* Fantasy Zone listening balance, percent. The 68000 driver pans the sequenced
 * music fully to one output (left here) and the sound effects and the shop tune
 * fully to the other (right). */
#define FZ_GAIN_MUSIC 800
#define FZ_GAIN_SFX   140
/* Mono downmix of the final output (Qt option "Sound/MonoDownmix"), off by
   default. Fantasy Zone has its own mix, see is_fantasyzone(). */
static volatile int scsp_mono_downmix = 0;
void ScspSetMonoDownmix(int enable) { scsp_mono_downmix = enable ? 1 : 0; }
int ScspGetMonoDownmix(void) { return scsp_mono_downmix; }

/* Fantasy Zone: apply the balance, then play both sides on both speakers. They
 * are summed, not averaged: each source lives on one side only. */
static int is_fantasyzone(void)
{
  return yabsys.isSTV && yabsys.stvInputType == FANZONEM;
}

static s32 clamp16(s32 v)
{
  return (v > 32767) ? 32767 : (v < -32768) ? -32768 : v;
}
static volatile int yatter_compat = 0;

void
ScspSetYatterCompat (int enable)
{
  yatter_compat = enable ? 1 : 0;
}

/* Fantasy Zone (ST-V fanzonem) uses the same 68000 sound driver and always gets
 * the same two substitutes, as soon as the game is loaded. */
/* The loaded game, from the ST-V game table. The Work RAM signature of
 * YatterSatIsGame() is not reliable for this. */
static int is_yatterman(void)
{
  return yabsys.isSTV && yabsys.stvInputType == YATTERMNP;
}

static int compat_mvol(void)
{
  if (yabsys.isSTV && yabsys.stvInputType == FANZONEM)
    return YATTER_COMPAT_MVOL;
  return (yatter_compat && is_yatterman()) ? YATTER_COMPAT_MVOL : 0;
}

static int compat_clock(void)
{
  if (yabsys.isSTV && yabsys.stvInputType == FANZONEM)
    return FZ_COMPAT_MIDI_X100;
  return (yatter_compat && is_yatterman()) ? YATTER_COMPAT_MIDI_X100 : 0;
}

static int compat_mvol_floor(int v)
{
  return (v == 0) ? compat_mvol() : v;
}

void scsp_midi_in_send (u8 data);

/* Fantasy Zone: the clock bytes are spread evenly over the frame, from the
 * sound thread: 7.2 bytes arriving at once would overflow the 4-byte MIDI-in
 * FIFO. @p cycles 68000 cycles ran out of @p frame_cycles. */
static void fz_midi_clock_run(int cycles, int frame_cycles)
{
  static s64 acc;
  const s64 one = (s64)100 * frame_cycles;
  if (!(yabsys.isSTV && yabsys.stvInputType == FANZONEM) || frame_cycles <= 0)
    return;
  acc += (s64)FZ_COMPAT_MIDI_X100 * cycles;
  while (acc >= one)
  {
    scsp_midi_in_send(0xF8);
    acc -= one;
  }
}

static void compat_midi_clock(void)
{
  static int acc;
  static u32 lastf = 0xFFFFFFFFu;
  int x100;
  if (yabsys.isSTV && yabsys.stvInputType == FANZONEM) return; /* fz_midi_clock_run() */
  if (yabsys.frame_count == lastf) return;
  x100 = compat_clock();
  if (x100 <= 0) return;
  lastf = (u32)yabsys.frame_count;
  acc += x100;
  while (acc >= 100) { scsp_midi_in_send(0xF8); acc -= 100; }
}

////////////////////////////////////////////////////////////////
// Direct Memory Access
// 100412h	DMEA[15:1] -
// 100414h	DMEA[19:16]	DRGA[11:1] -
// 100416h - GA	DI	EX	DTLG[11:1]
// ST-077-R2 p.101-102:
// - DDIR = 0: sound memory (DMEA) -> SCSP registers (DRGA); DDIR = 1: the
//   other way. The DDIR = 1 branch had its two addresses swapped: it read
//   the register area at the DMEA offset and wrote sound RAM at DRGA.
// - DGATE = 1: the destination is cleared to 0 (the source is not touched).
//   It was ignored (the test was commented out).
// - DEXE goes back to 0 at the end of the transfer. DTLG is left as written
//   (the end of the transfer also cleared DTLG[11:8] in the readback).
static void
scsp_dma (void)
{
  const int gate = (scsp.dmfl & 0x40) != 0;
  u32 cnt = scsp.dmlen >> 1;
  u32 i;

  if (scsp.dmfl & 0x20)
    {
      // SCSP registers -> sound RAM
      SCSPLOG ("scsp dma: scsp_ram(%08lx) <- reg(%08lx) * %08lx\n",
               scsp.dmea, scsp.drga, scsp.dmlen);
      u32 from = scsp.drga;
      u32 to = scsp.dmea;
      for (i = 0; i < cnt; i++) {
        u16 val = gate ? 0 : scsp_r_w(NULL, NULL, from);
        SoundRamWriteWord(NULL, SoundRam, to, val);
        from += 2;
        to += 2;
      }

    }
  else
    {
      // sound RAM -> SCSP registers
      SCSPLOG ("scsp dma: scsp_ram(%08lx) -> reg(%08lx) * %08lx\n",
               scsp.dmea, scsp.drga, scsp.dmlen);
      u32 from = scsp.dmea;
      u32 to = scsp.drga;
      for (i = 0; i < cnt; i++) {
        u16 val = gate ? 0 : SoundRamReadWord(NULL, SoundRam, from);
        scsp_w_w(NULL, NULL, to,val);
        from += 2;
        to += 2;
      }
    }
  scsp.dmfl &= ~0x10;
  scsp_ccr[0x16 ^ 3] &= ~0x10;

  scsp_sound_interrupt (0x10);
  scsp_main_interrupt (0x10);
}

////////////////////////////////////////////////////////////////
// Key ON/OFF event handler

static void
scsp_slot_keyon (slot_t *slot)
{
  // key need to be released before being pressed ;)
  if (slot->ecurp == SCSP_ENV_RELEASE)
    {
      SCSPLOG ("key on slot %d. 68K PC = %08X slot->sa = %08X slot->lsa = %08X "
               "slot->lea = %08X\n", slot - &(scsp.slot[0]), M68K->GetPC(),
               slot->sa, slot->lsa, slot->lea >> SCSP_FREQ_LB);

      // set buffer, loop start/end address of the slot
      if (slot->pcm8b)
        {
          slot->buf8 = (s8*) &(scsp.scsp_ram[slot->sa]);
          if ((slot->sa + (slot->lea >> SCSP_FREQ_LB)) > SCSP_RAM_MASK)
            slot->lea = (SCSP_RAM_MASK - slot->sa) << SCSP_FREQ_LB;
        }
      else
        {
          slot->buf16 = (s16*) &(scsp.scsp_ram[slot->sa & ~1]);
          if ((slot->sa + (slot->lea >> (SCSP_FREQ_LB - 1))) > SCSP_RAM_MASK)
            slot->lea = (SCSP_RAM_MASK - slot->sa) << (SCSP_FREQ_LB - 1);
        }

      slot->fcnt = 0;                 // reset frequency counter
      slot->ecnt = SCSP_ENV_AS;       // reset envelope counter (probably wrong,
                                      // should convert decay to attack?)
      slot->env = 0;                  // reset envelope

      slot->einc = &slot->einca;      // envelope counter step is attack step
      slot->ecurp = SCSP_ENV_ATTACK;  // current envelope phase is attack
      slot->ecmp = SCSP_ENV_AE;       // limit reach to next event (Attack End)
      slot->enxt = scsp_attack_next;  // function pointer to next event
    }
}

static void
scsp_slot_keyoff (slot_t *slot)
{
  // key need to be pressed before being released ;)
  if (slot->ecurp != SCSP_ENV_RELEASE)
    {
      SCSPLOG ("key off slot %d\n", slot - &(scsp.slot[0]));

      // if we still are in attack phase at release time, convert attack to decay
      if (slot->ecurp == SCSP_ENV_ATTACK)
        slot->ecnt = SCSP_ENV_DE - slot->ecnt;
      slot->einc = &slot->eincr;
      slot->ecmp = SCSP_ENV_DE;
      slot->ecurp = SCSP_ENV_RELEASE;
      slot->enxt = scsp_release_next;
    }
}

static void
scsp_slot_keyonoff (void)
{
  slot_t *slot;

  for(slot = &(scsp.slot[0]); slot < &(scsp.slot[32]); slot++)
    {
      if (slot->key)
        scsp_slot_keyon (slot);
      else
        scsp_slot_keyoff (slot);
    }
}

/*
   Envelope Events Handler

   Max EG level = 0x3FF      /|\
                            / | \
                           /  |  \_____
   Min EG level = 0x000 __/   |  |    |\___
                          A   D1 D2   R
*/

static void
scsp_env_null_next (UNUSED slot_t *slot)
{
  // only to prevent null call pointer...
}

static void
scsp_release_next (slot_t *slot)
{
  // end of release happened, update to process the next phase...

  slot->ecnt = SCSP_ENV_DE;
  slot->einc = NULL;
  slot->ecmp = SCSP_ENV_DE + 1;
  slot->enxt = scsp_env_null_next;
}

static void
scsp_sustain_next (slot_t *slot)
{
  // end of sustain happened, update to process the next phase...

  slot->ecnt = SCSP_ENV_DE;
  slot->einc = NULL;
  slot->ecmp = SCSP_ENV_DE + 1;
  slot->enxt = scsp_env_null_next;
}

static void
scsp_decay_next (slot_t *slot)
{
  // end of decay happened, update to process the next phase...

  slot->ecnt = slot->sl;
  slot->einc = &slot->eincs;
  slot->ecmp = SCSP_ENV_DE;
  slot->ecurp = SCSP_ENV_SUSTAIN;
  slot->enxt = scsp_sustain_next;
}

static void
scsp_attack_next (slot_t *slot)
{
  // end of attack happened, update to process the next phase...

  slot->ecnt = SCSP_ENV_DS;
  slot->einc = &slot->eincd;
  slot->ecmp = slot->sl;
  slot->ecurp = SCSP_ENV_DECAY;
  slot->enxt = scsp_decay_next;
}

////////////////////////////////////////////////////////////////
// Slot Access

static void
scsp_slot_refresh_einc (slot_t *slot, u32 adsr_bitmask)
{
  if (slot->arp && (adsr_bitmask & 0x1))
    slot->einca = slot->arp[(14 - slot->fsft) >> slot->krs];
  if (slot->drp && (adsr_bitmask & 0x2))
    slot->eincd = slot->drp[(14 - slot->fsft) >> slot->krs];
  if (slot->srp && (adsr_bitmask & 0x4))
    slot->eincs = slot->srp[(14 - slot->fsft) >> slot->krs];
  if (slot->rrp && (adsr_bitmask & 0x8))
    slot->eincr = slot->rrp[(14 - slot->fsft) >> slot->krs];
}

static void
scsp_slot_set_b (u32 s, u32 a, u8 d)
{

  slot_t *slot = &(scsp.slot[s]);

  //SCSPLOG("slot %d : reg %.2X = %.2X\n", s, a & 0x1F, d);

  scsp_isr[a ^ 3] = d;

  switch (a & 0x1F)
    {
    case 0x00: // KX/KB/SBCTL/SSCTL(high bit)
      slot->key = (d >> 3) & 1;
      slot->sbctl = (d >> 1) & 3;
      slot->ssctl = (slot->ssctl & 1) + ((d & 1) << 1);

      if (d & 0x10){
        SCSPLOG("slot %d : KeyOn", s);
        scsp_slot_keyonoff();
      }
      return;

    case 0x01: // SSCTL(low bit)/LPCTL/8B/SA(highest 4 bits)
      slot->ssctl = (slot->ssctl & 2) + ((d >> 7) & 1);
      slot->lpctl = (d >> 5) & 3;

      slot->pcm8b = d & 0x10;
      slot->sa = (slot->sa & 0x0FFFF) + ((d & 0xF) << 16);
      slot->sa &= SCSP_RAM_MASK;

      if (slot->ecnt < SCSP_ENV_DE) scsp_slot_update_keyon (slot);

      return;

    case 0x02: // SA(next highest byte)
      slot->sa = (slot->sa & 0xF00FF) + (d << 8);
      slot->sa &= SCSP_RAM_MASK;

      if (slot->ecnt < SCSP_ENV_DE) scsp_slot_update_keyon (slot);
      return;

    case 0x03: // SA(low byte)
      slot->sa = (slot->sa & 0xFFF00) + d;
      slot->sa &= SCSP_RAM_MASK;

      if (slot->ecnt < SCSP_ENV_DE) scsp_slot_update_keyon (slot);
      return;

    case 0x04: // LSA(high byte)
      slot->lsa = (slot->lsa & (0x00FF << SCSP_FREQ_LB)) +
                  (d << (8 + SCSP_FREQ_LB));
      return;

    case 0x05: // LSA(low byte)
      slot->lsa = (slot->lsa & (0xFF00 << SCSP_FREQ_LB)) +
                  (d << SCSP_FREQ_LB);
      return;

    case 0x06: // LEA(high byte)
      slot->lea = (slot->lea & (0x00FF << SCSP_FREQ_LB)) +
                  (d << (8 + SCSP_FREQ_LB));
      return;

    case 0x07: // LEA(low byte)
      slot->lea = (slot->lea & (0xFF00 << SCSP_FREQ_LB)) +
                  (d << SCSP_FREQ_LB);
      return;

    case 0x08: // D2R/D1R(highest 3 bits)
      slot->sr = (d >> 3) & 0x1F;
      slot->dr = (slot->dr & 0x03) + ((d & 7) << 2);

      if (slot->sr)
        slot->srp = &scsp_decay_rate[slot->sr << 1];
      else
        slot->srp = &scsp_null_rate[0];

      if (slot->dr)
        slot->drp = &scsp_decay_rate[slot->dr << 1];
      else
        slot->drp = &scsp_null_rate[0];

      scsp_slot_refresh_einc (slot, 0x2 | 0x4);
      return;

    case 0x09: // D1R(lowest 2 bits)/EGHOLD/AR
      slot->dr = (slot->dr & 0x1C) + ((d >> 6) & 3);
      slot->eghold = d & 0x20;
      slot->ar = d & 0x1F;

      if (slot->dr)
        slot->drp = &scsp_decay_rate[slot->dr << 1];
      else
        slot->drp = &scsp_null_rate[0];

      if (slot->ar)
        slot->arp = &scsp_attack_rate[slot->ar << 1];
      else
        slot->arp = &scsp_null_rate[0];

      scsp_slot_refresh_einc (slot, 0x1 | 0x2);
      return;

    case 0x0A: // LPSLNK/KRS/DL(highest 2 bits)
      slot->lslnk = d & 0x40;
      slot->krs = (d >> 2) & 0xF;

      if (slot->krs == 0xF)
        slot->krs = 4;
      else
        slot->krs >>= 2;

      slot->sl &= 0xE0 << SCSP_ENV_LB;
      slot->sl += (d & 3) << (8 + SCSP_ENV_LB);
      slot->sl += SCSP_ENV_DS; // adjusted for envelope compare (ecmp)

      scsp_slot_refresh_einc (slot, 0xF);
      return;

    case 0x0B: // DL(lowest 3 bits)/RR
      slot->sl &= 0x300 << SCSP_ENV_LB;
      slot->sl += (d & 0xE0) << SCSP_ENV_LB;
      slot->sl += SCSP_ENV_DS; // adjusted for envelope compare (ecmp)
      slot->rr = d & 0x1F;

      if (slot->rr)
        slot->rrp = &scsp_decay_rate[slot->rr << 1];
      else
        slot->rrp = &scsp_null_rate[0];

      scsp_slot_refresh_einc (slot, 0x8);
      return;

    case 0x0C: // STWINH/SDIR
      slot->sdir = d & 2;
      slot->swe = d & 1;
      return;

    case 0x0D: // TL
      slot->tl = scsp_tl_table[(d & 0xFF)];
      return;

    case 0x0E: // MDL/MDXSL(highest 4 bits)
      slot->mdl = (d >> 4) & 0xF; // need to adjust for correct shift
      slot->mdx = (slot->mdx & 3) + ((d & 0xF) << 2);
      return;

    case 0x0F: // MDXSL(lowest 2 bits)/MDYSL
      slot->mdx = (slot->mdx & 0x3C) + ((d >> 6) & 3);
      slot->mdy = d & 0x3F;
      return;

    case 0x10: // OCT/FNS(highest 2 bits)
      if (d & 0x40)
        slot->fsft = 23 - ((d >> 3) & 0xF);
      else
        slot->fsft = ((d >> 3) & 7) ^ 7;

      slot->finct = (slot->finct & 0x7F80) + ((d & 3) << (8 + 7));
      slot->finc = (0x20000 + slot->finct) >> slot->fsft;

      scsp_slot_refresh_einc (slot, 0xF);
      return;

    case 0x11: // FNS(low byte)
      slot->finct = (slot->finct & 0x18000) + (d << 7);
      slot->finc = (0x20000 + slot->finct) >> slot->fsft;
      return;

    case 0x12: // LFORE/LFOF/PLFOWS
      if (d & 0x80)
        {
          slot->lfoinc = -1;
          return;
        }
      else if (slot->lfoinc == -1)
        {
          slot->lfocnt = 0;
        }

      slot->lfoinc = scsp_lfo_step[(d >> 2) & 0x1F];

      switch (d & 3)
        {
        case 0:
          slot->lfofmw = scsp_lfo_sawt_f;
          return;

        case 1:
          slot->lfofmw = scsp_lfo_squa_f;
          return;

        case 2:
          slot->lfofmw = scsp_lfo_tri_f;
          return;

        case 3:
          slot->lfofmw = scsp_lfo_noi_f;
          return;
        }

    case 0x13: // PLFOS/ALFOWS/ALFOS
      if ((d >> 5) & 7)
        slot->lfofms = ((d >> 5) & 7) + 7;
      else
        slot->lfofms = 31;

      if (d & 7)
        slot->lfoems = ((d & 7) ^ 7) + 4;
      else
        slot->lfoems = 31;

      switch ((d >> 3) & 3)
        {
        case 0:
          slot->lfoemw = scsp_lfo_sawt_e;
          return;

        case 1:
          slot->lfoemw = scsp_lfo_squa_e;
          return;

        case 2:
          slot->lfoemw = scsp_lfo_tri_e;
          return;

        case 3:
          slot->lfoemw = scsp_lfo_noi_e;
        }
      return;

    case 0x15: // ISEL/OMXL
      if (d & 7)
        slot->imxl = ((d & 7) ^ 7) + SCSP_ENV_HB;
      else
        slot->imxl = 31;
      return;

    case 0x16: // DISDL/DIPAN
      if (d & 0xE0)
        {
          // adjusted for envelope calculation
          // some inaccuracy in panning though...
          slot->dislr = slot->disll = (((d >> 5) & 7) ^ 7) + SCSP_ENV_HB;
          if (d & 0x10)
            {
              // Panning Left
              if ((d & 0xF) == 0xF)
                slot->dislr = 31;
              else
                slot->dislr += (d >> 1) & 7;
            }
          else
            {
              // Panning Right
              if ((d & 0xF) == 0xF)
                slot->disll = 31;
              else
                slot->disll += (d >> 1) & 7;
            }
        }
      else
        {
          slot->dislr = slot->disll = 31; // muted
        }
      return;

    case 0x17: // EFSDL/EFPAN
      if (d & 0xE0)
        {
          slot->efslr = slot->efsll = (((d >> 5) & 7) ^ 7) + SCSP_ENV_HB;
          if (d & 0x10)
            {
              // Panning Left
              if ((d & 0xF) == 0xF)
                slot->efslr = 31;
              else
                slot->efslr += (d >> 1) & 7;
            }
          else
            {
              // Panning Right
              if ((d & 0xF) == 0xF)
                slot->efsll = 31;
              else
                slot->efsll += (d >> 1) & 7;
            }
        }
      else
        {
          slot->efslr = slot->efsll = 31; // muted
        }
      return;
    }
}

static void
scsp_slot_set_w (u32 s, s32 a, u16 d)
{
  slot_t *slot = &(scsp.slot[s]);

  SCSPLOG ("slot %d : reg %.2X = %.4X\n", s, a & 0x1E, d);

  *(u16 *)&scsp_isr[a ^ 2] = d;

  switch (a & 0x1E)
    {
    case 0x00: // KYONEX/KYONB/SBCTL/SSCTL/LPCTL/PCM8B/SA(highest 4 bits)
      slot->key = (d >> 11) & 1;
      slot->sbctl = (d >> 9) & 3;
      slot->ssctl = (d >> 7) & 3;
      slot->lpctl = (d >> 5) & 3;

      slot->pcm8b = d & 0x10;
      slot->sa = (slot->sa & 0x0FFFF) | ((d & 0xF) << 16);
      slot->sa &= SCSP_RAM_MASK;

      if (slot->ecnt < SCSP_ENV_DE)
        scsp_slot_update_keyon(slot);

      if (d & 0x1000)
        scsp_slot_keyonoff();
      return;

    case 0x02: // SA(low word)
      slot->sa = (slot->sa & 0xF0000) | d;
      slot->sa &= SCSP_RAM_MASK;

      if (slot->ecnt < SCSP_ENV_DE)
        scsp_slot_update_keyon(slot);
      return;

    case 0x04: // LSA
      slot->lsa = d << SCSP_FREQ_LB;
      return;

    case 0x06: // LEA
      slot->lea = d << SCSP_FREQ_LB;
      return;

    case 0x08: // D2R/D1R/EGHOLD/AR
      slot->sr = (d >> 11) & 0x1F;
      slot->dr = (d >> 6) & 0x1F;
      slot->eghold = d & 0x20;
      slot->ar = d & 0x1F;

      if (slot->sr)
        slot->srp = &scsp_decay_rate[slot->sr << 1];
      else
        slot->srp = &scsp_null_rate[0];

      if (slot->dr)
        slot->drp = &scsp_decay_rate[slot->dr << 1];
      else
        slot->drp = &scsp_null_rate[0];

      if (slot->ar)
        slot->arp = &scsp_attack_rate[slot->ar << 1];
      else
        slot->arp = &scsp_null_rate[0];

      scsp_slot_refresh_einc (slot, 0x1 | 0x2 | 0x4);
      return;

    case 0x0A: // LPSLNK/KRS/DL/RR
      slot->lslnk = (d >> 8) & 0x40;
      slot->krs = (d >> 10) & 0xF;

      if (slot->krs == 0xF)
        slot->krs = 4;
      else
        slot->krs >>= 2;

      slot->sl = ((d & 0x3E0) << SCSP_ENV_LB) + SCSP_ENV_DS; // adjusted for envelope compare (ecmp)
      slot->rr = d & 0x1F;

      if (slot->rr)
        slot->rrp = &scsp_decay_rate[slot->rr << 1];
      else
        slot->rrp = &scsp_null_rate[0];

      scsp_slot_refresh_einc (slot, 0xF);
      return;

    case 0x0C: // STWINH/SDIR
      slot->sdir = (d >> 8) & 2;
      slot->swe = (d >> 8) & 1;
      slot->tl = scsp_tl_table[(d & 0xFF)];
      return;

    case 0x0E: // MDL/MDXSL/MDYSL
      slot->mdl = (d >> 12) & 0xF; // need to adjust for correct shift
      slot->mdx = (d >> 6) & 0x3F;
      slot->mdy = d & 0x3F;
      return;

    case 0x10: // OCT/FNS
      if (d & 0x4000)
        slot->fsft = 23 - ((d >> 11) & 0xF);
      else
        slot->fsft = (((d >> 11) & 7) ^ 7);

      slot->finc = ((0x400 + (d & 0x3FF)) << 7) >> slot->fsft;

      scsp_slot_refresh_einc (slot, 0xF);
      return;

    case 0x12: // LFORE/LFOF/PLFOWS/PLFOS/ALFOWS/ALFOS
      if (d & 0x8000)
        {
          slot->lfoinc = -1;
          return;
        }
      else if (slot->lfoinc == -1)
        {
          slot->lfocnt = 0;
        }

      slot->lfoinc = scsp_lfo_step[(d >> 10) & 0x1F];
      if ((d >> 5) & 7)
        slot->lfofms = ((d >> 5) & 7) + 7;
      else
        slot->lfofms = 31;

      if (d & 7)
        slot->lfoems = ((d & 7) ^ 7) + 4;
      else
        slot->lfoems = 31;

      switch ((d >> 8) & 3)
        {
        case 0:
          slot->lfofmw = scsp_lfo_sawt_f;
          break;

        case 1:
          slot->lfofmw = scsp_lfo_squa_f;
          break;

        case 2:
          slot->lfofmw = scsp_lfo_tri_f;
          break;

        case 3:
          slot->lfofmw = scsp_lfo_noi_f;
          break;
        }

      switch ((d >> 3) & 3)
        {
        case 0:
          slot->lfoemw = scsp_lfo_sawt_e;
          return;

        case 1:
          slot->lfoemw = scsp_lfo_squa_e;
          return;

        case 2:
          slot->lfoemw = scsp_lfo_tri_e;
          return;

        case 3:
          slot->lfoemw = scsp_lfo_noi_e;
        }
      return;

    case 0x14: // ISEL/OMXL
      if (d & 7)
        slot->imxl = ((d & 7) ^ 7) + SCSP_ENV_HB;
      else
        slot->imxl = 31;
      return;

    case 0x16: // DISDL/DIPAN/EFSDL/EFPAN
      if (d & 0xE000)
        {
          // adjusted fr enveloppe calculation
          // some accuracy lose for panning here...
          slot->dislr = slot->disll = (((d >> 13) & 7) ^ 7) + SCSP_ENV_HB;
          if (d & 0x1000)
            {
              // Panning Left
              if ((d & 0xF00) == 0xF00)
                slot->dislr = 31;
              else
                slot->dislr += (d >> 9) & 7;
            }
          else
            {
              // Panning Right
              if ((d & 0xF00) == 0xF00)
                slot->disll = 31;
              else
                slot->disll += (d >> 9) & 7;
            }
        }
      else
        {
          slot->dislr = slot->disll = 31; // muted
        }

      if (d & 0xE0)
        {
          slot->efslr = slot->efsll = (((d >> 5) & 7) ^ 7) + SCSP_ENV_HB;
          if (d & 0x10)
            {
              // Panning Left
              if ((d & 0xF) == 0xF)
                slot->efslr = 31;
              else
                slot->efslr += (d >> 1) & 7;
            }
          else
            {
              // Panning Right
              if ((d & 0xF) == 0xF)
                slot->efsll = 31;
              else
                slot->efsll += (d >> 1) & 7;
            }
        }
      else
        {
          slot->efslr = slot->efsll = 31; // muted
        }
      return;
    }
}

static u8
scsp_slot_get_b (u32 s, u32 a)
{
  u8 val = scsp_isr[a ^ 3];

  // Mask out keyonx
  if ((a & 0x1F) == 0x00) val &= 0xEF;

  SCSPLOG ("r_b slot %d (%.2X) : reg %.2X = %.2X\n", s, a, a & 0x1F, val);

  return val;
}

static u16 scsp_slot_get_w(u32 s, u32 a)
{
  u16 val = *(u16 *)&scsp_isr[a ^ 2];

  if ((a & 0x1E) == 0x00) return val &= 0xEFFF;

  SCSPLOG ("r_w slot %d (%.2X) : reg %.2X = %.4X\n", s, a, a & 0x1E, val);

  return val;
}

////////////////////////////////////////////////////////////////
// SCSP Access

/* A source already pending in MCIPD and enabled now in MCIEB reaches the
   SCU, whether MCIEB was written as a word or as bytes (the byte writes did
   not do it). */
static void
scsp_mcieb_changed (void)
{
  int i;
  for (i = 0; i < 11; i++)
    {
      if (scsp.mcieb & (1 << i) && scsp.mcipd & (1 << i))
        scsp_trigger_main_interrupt ((1 << i));
    }
}

/* Rebuilds the readback shadow of the common registers from the decoded
   values (states saved before the shadow index fix kept it elsewhere). */
static void
scsp_ccr_shadow_rebuild (void)
{
#define CCR_W(a, v) (*(u16 *)&scsp_ccr[((a) & 0x3E) ^ 2] = (u16)(v))
  CCR_W(0x00, (*(u16 *)&scsp_ccr[0x00 ^ 2] & 0x0100) | ((scsp.mem4b & 1) << 9) | (scsp.mvol & 0xF));
  CCR_W(0x02, ((scsp.rbl & 3) << 7) | (scsp.rbp & 0x7F));
  CCR_W(0x12, scsp.dmea & 0xFFFE);
  CCR_W(0x14, ((scsp.dmea >> 4) & 0x7000) | (scsp.drga & 0xFFE));
  CCR_W(0x16, ((scsp.dmfl & 0xF0) << 8) | (scsp.dmlen & 0xFFE));
  CCR_W(0x24, scsp.scilv0);
  CCR_W(0x26, scsp.scilv1);
  CCR_W(0x28, scsp.scilv2);
  CCR_W(0x2A, scsp.mcieb);
#undef CCR_W
}

static void
scsp_set_b (u32 a, u8 d)
{
  if ((a != 0x408) && (a != 0x41D))
    {
      //SCSPLOG("scsp : reg %.2X = %.2X\n", a & 0x3F, d);
    }

  /* Shadow of the common registers, read back by scsp_get_b / scsp_get_w at
     ((a & 0x3F) ^ 3). It was stored at (a ^ 3) with a = 400h-43Fh, i.e. at
     scsp_reg[800h-83Fh]: every register read back from the shadow (MVOL,
     MEM4MB, RBL/RBP, DMEA/DRGA/DTLG, SCILV0-2, MCIEB) read 0. */
  scsp_ccr[(a & 0x3F) ^ 3] = d;

  switch (a & 0x3F)
    {
    case 0x00: // MEM4MB/DAC18B
      scsp.mem4b = (d >> 1) & 0x1;
      if (scsp.mem4b)
        {
          M68K->SetFetch(0x000000, 0x080000, (pointer)SoundRam);
        }
      else
        {
          M68K->SetFetch(0x000000, 0x040000, (pointer)SoundRam);
          M68K->SetFetch(0x040000, 0x080000, (pointer)SoundRam);
          M68K->SetFetch(0x080000, 0x0C0000, (pointer)SoundRam);
          M68K->SetFetch(0x0C0000, 0x100000, (pointer)SoundRam);
        }
      return;

    case 0x01: // VER/MVOL
      scsp.mvol = d & 0xF;
      scsp.mvol = compat_mvol_floor(scsp.mvol);
      return;

    case 0x02: // RBL(high bit)
      scsp.rbl = (scsp.rbl & 1) | ((d & 1) << 1);
      return;

    case 0x03: // RBL(low bit)/RBP
      scsp.rbl = (scsp.rbl & 2) | ((d >> 7) & 1);
      scsp.rbp = (d & 0x7F);
      return;

    case 0x07: // MOBUF
      scsp_midi_out_send(d);
      return;

    case 0x08: // MSLC
      scsp.mslc = (d >> 3) & 0x1F;
      scsp_update_monitor ();
      return;

    case 0x12: // DMEAL(high byte)
      scsp.dmea = (scsp.dmea & 0x700FE) | (d << 8);
      return;

    case 0x13: // DMEAL(low byte)
      scsp.dmea = (scsp.dmea & 0x7FF00) | (d & 0xFE);
      return;

    case 0x14: // DMEAH(high byte)
      scsp.dmea = (scsp.dmea & 0xFFFE) | ((d & 0x70) << 12);
      scsp.drga = (scsp.drga & 0xFE) | ((d & 0xF) << 8);
      return;

    case 0x15: // DMEAH(low byte)
      scsp.drga = (scsp.drga & 0xF00) | (d & 0xFE);
      return;

    case 0x16: // DGATE/DDIR/DEXE/DTLG(upper 4 bits)
      scsp.dmlen = (scsp.dmlen & 0xFE) | ((d & 0xF) << 8);
      if ((scsp.dmfl = d & 0xF0) & 0x10) scsp_dma ();
      return;

    case 0x17: // DTLG(lower byte)
      scsp.dmlen = (scsp.dmlen & 0xF00) | (d & 0xFE);
      return;

    case 0x18: // TACTL
      scsp.timasd = d & 7;
      return;

    case 0x19: // TIMA
      scsp.timacnt = d << 8;
      return;

    case 0x1A: // TBCTL
      scsp.timbsd = d & 7;
      return;

    case 0x1B: // TIMB
      scsp.timbcnt = d << 8;
      return;

    case 0x1C: // TCCTL
      scsp.timcsd = d & 7;
      return;

    case 0x1D: // TIMC
      scsp.timccnt = d << 8;
      return;

    case 0x1E: // SCIEB(high byte)
    {
      int i;
      scsp.scieb = (scsp.scieb & 0xFF) | (d << 8);
      scsp_check_interrupt();
      return;
    }
    case 0x1F: // SCIEB(low byte)
    {
      int i;
      scsp.scieb = (scsp.scieb & 0x700) | d;
      scsp_check_interrupt();
      return;
    }
    case 0x21: // SCIPD(low byte)
      if (d & 0x20) scsp_sound_interrupt (0x20);
      return;

    case 0x22: // SCIRE(high byte)
      scsp.scipd &= ~(d << 8);
      scsp_check_interrupt();
      return;

    case 0x23: // SCIRE(low byte)
      scsp.scipd &= ~(u32)d;
      scsp_check_interrupt();
      return;

    case 0x25: // SCILV0
      scsp.scilv0 = d;
      scsp_check_interrupt();
      return;

    case 0x27: // SCILV1
      scsp.scilv1 = d;
      scsp_check_interrupt();
      return;

    case 0x29: // SCILV2
      scsp.scilv2 = d;
      scsp_check_interrupt();
      return;

    case 0x2A: // MCIEB(high byte)
      scsp.mcieb = (scsp.mcieb & 0xFF) | (d << 8);
      scsp_mcieb_changed();
      return;

    case 0x2B: // MCIEB(low byte)
      scsp.mcieb = (scsp.mcieb & 0x700) | d;
      scsp_mcieb_changed();
      return;

    case 0x2D: // MCIPD(low byte)
      if (d & 0x20)
        scsp_main_interrupt(0x20);
      return;

    case 0x2E: // MCIRE(high byte)
      scsp.mcipd &= ~(d << 8);
      return;

    case 0x2F: // MCIRE(low byte)
      scsp.mcipd &= ~(u32)d;
      return;
    }
}

static void
scsp_set_w (u32 a, u16 d)
{
  if ((a != 0x418) && (a != 0x41A) && (a != 0x422))
    {
      //SCSPLOG("scsp : reg w %.2X = %.4X\n", a & 0x3E, d);
    }

  //SCSPLOG("SCSP REG WRITE WORD: addr=%08X, val = %04X\n",a,d);

  /* same index as scsp_get_w (see scsp_set_b) */
  *(u16 *)&scsp_ccr[(a & 0x3E) ^ 2] = d;

  switch (a & 0x3E)
    {
    case 0x00: // MEM4MB/DAC18B/VER/MVOL
      scsp.mem4b = (d >> 9) & 0x1;
      scsp.mvol = d & 0xF;
      scsp.mvol = compat_mvol_floor(scsp.mvol);
      if (scsp.mem4b)
        {
          M68K->SetFetch(0x000000, 0x080000, (pointer)SoundRam);
        }
      else
        {
          M68K->SetFetch(0x000000, 0x040000, (pointer)SoundRam);
          M68K->SetFetch(0x040000, 0x080000, (pointer)SoundRam);
          M68K->SetFetch(0x080000, 0x0C0000, (pointer)SoundRam);
          M68K->SetFetch(0x0C0000, 0x100000, (pointer)SoundRam);
        }
      return;

    case 0x02: // RBL/RBP
      scsp.rbl = (d >> 7) & 3;
      scsp.rbp = (d & 0x7F);

      return;

    case 0x06: // MOBUF
      scsp_midi_out_send(d & 0xFF);
      return;

    case 0x08: // MSLC
      scsp.mslc = (d >> 11) & 0x1F;
      scsp_update_monitor();
      return;

    case 0x12: // DMEAL
      scsp.dmea = (scsp.dmea & 0x70000) | (d & 0xFFFE);
      return;

    case 0x14: // DMEAH/DRGA
      scsp.dmea = (scsp.dmea & 0xFFFE) | ((d & 0x7000) << 4);
      scsp.drga = d & 0xFFE;
      return;

    case 0x16: // DGATE/DDIR/DEXE/DTLG
      scsp.dmlen = d & 0xFFE;
      if ((scsp.dmfl = ((d >> 8) & 0xF0)) & 0x10) scsp_dma ();
      return;

    case 0x18: // TACTL/TIMA
      scsp.timasd = (d >> 8) & 7;
      scsp.timacnt = (d & 0xFF) << 8;
      return;

    case 0x1A: // TBCTL/TIMB
      scsp.timbsd = (d >> 8) & 7;
      scsp.timbcnt = (d & 0xFF) << 8;
      return;

    case 0x1C: // TCCTL/TIMC
      scsp.timcsd = (d >> 8) & 7;
      scsp.timccnt = (d & 0xFF) << 8;
      return;

    case 0x1E: // SCIEB
    {
      scsp.scieb = d;
      scsp_check_interrupt();
      return;
    }
    case 0x20: // SCIPD
      if (d & 0x20) scsp_sound_interrupt (0x20);
      return;

    case 0x22: // SCIRE
      scsp.scipd &= ~d;
      scsp_check_interrupt();
      return;

    case 0x24: // SCILV0
      scsp.scilv0 = d;
      scsp_check_interrupt();   /* comme l'ecriture octet : le niveau 68K doit etre recalcule */
      return;

    case 0x26: // SCILV1
      scsp.scilv1 = d;
      scsp_check_interrupt();   /* comme l'ecriture octet : le niveau 68K doit etre recalcule */
      return;

    case 0x28: // SCILV2
      scsp.scilv2 = d;
      scsp_check_interrupt();   /* comme l'ecriture octet : le niveau 68K doit etre recalcule */
      return;

    case 0x2A: // MCIEB
      scsp.mcieb = d;
      scsp_mcieb_changed();
      return;

    case 0x2C: // MCIPD
      if (d & 0x20) scsp_main_interrupt (0x20);
      return;

    case 0x2E: // MCIRE
      scsp.mcipd &= ~d;
      return;
    }
}

static u8
scsp_get_b (u32 a)
{
  a &= 0x3F;

  if ((a != 0x09) && (a != 0x21))
    {
      SCSPLOG("r_b s %.2X\n", a);
    }
//  if (a == 0x09) SCSPLOG("r_b scsp 09 = %.2X\n", ((scsp.slot[scsp.mslc].fcnt >> (SCSP_FREQ_LB + 12)) & 0x1) << 7);

  switch (a)
    {
    case 0x01: // VER/MVOL
      scsp_ccr[a ^ 3] &= 0x0F;
      break;

    case 0x04: // Midi flags register
      return scsp.midflag;

    case 0x05: // MIBUF
      return scsp_midi_in_read();

    case 0x07: // MOBUF
      return scsp_midi_out_read();

    case 0x08: // CA(highest 3 bits) -- register bits 10-8
      return (scsp.ca >> 8) & 0x07;

    case 0x09: // CA(lowest bit)/SGC/EG -- register bits 7 / 6-5 / 4-0
      return (scsp.ca & 0x80) | ((scsp.sgc & 3) << 5) | (scsp.eg & 0x1F);

    case 0x1E: // SCIEB(high byte)
      return (scsp.scieb >> 8);

    case 0x1F: // SCIEB(low byte)
      return scsp.scieb;

    case 0x20: // SCIPD(high byte)
      return (scsp.scipd >> 8);

    case 0x21: // SCIPD(low byte)
      return scsp.scipd;

    case 0x2C: // MCIPD(high byte)
      return (scsp.mcipd >> 8);

    case 0x2D: // MCIPD(low byte)
      return scsp.mcipd;
    }

  return scsp_ccr[a ^ 3];
}

static u16
scsp_get_w (u32 a)
{
  a &= 0x3E;

  if ((a != 0x20) && (a != 0x08))
    {
      SCSPLOG("r_w scsp : reg %.2X\n", a * 2);
    }

  switch (a)
    {
    case 0x00: // MEM4MB/DAC18B/VER/MVOL
      *(u16 *)&scsp_ccr[a ^ 2] &= 0xFF0F;
      break;

    case 0x04: // Midi flags/MIBUF
    {
      u16 d = (scsp.midflag << 8); // this needs to be done to keep midfi status before midi in read
      d |= scsp_midi_in_read();
      return d;
    }

    case 0x06: // MOBUF
      return scsp_midi_out_read();

    case 0x08: // CA/SGC/EG -- bits 10-7 / 6-5 / 4-0
      return (scsp.ca & 0x780) | ((scsp.sgc & 3) << 5) | (scsp.eg & 0x1F);

    case 0x18: // TACTL
      return (scsp.timasd << 8);

    case 0x1A: // TBCTL
      return (scsp.timbsd << 8);

    case 0x1C: // TCCTL
      return (scsp.timcsd << 8);

    case 0x1E: // SCIEB
      return scsp.scieb;

    case 0x20: // SCIPD
      return scsp.scipd;

    case 0x22:
      return scsp.scipd;

    case 0x2C: // MCIPD
      return scsp.mcipd;
    default:
      SCSPLOG("SCSP: unasined read %08X\n",a );
    }

  return *(u16 *)&scsp_ccr[a ^ 2];
}

////////////////////////////////////////////////////////////////
// Synth Slot
//
// Only the key-on part of the old slot generator is left: the per-sample
// renderer (scsp_slot_update_* for 8/16-bit, LFO and panning variants, and
// scsp_update() which mixed them with the CD-DA) was no longer called since
// the new generator (generate_sample / new_scsp_run_sample) replaced it.

#define SCSP_UPDATE_PHASE \
  if ((slot->fcnt += slot->finc) > slot->lea) \
  {                                           \
    if (slot->lpctl)                          \
      {                                       \
        slot->fcnt = slot->lsa;               \
      }                                       \
    else                                      \
      {                                       \
        slot->ecnt = SCSP_ENV_DE;             \
        return;                               \
      }                                       \
  }

////////////////////////////////////////////////////////////////

static void
scsp_slot_update_keyon (slot_t *slot)
{
  // set buffer, loop start/end address of the slot
  if (slot->pcm8b)
    {
      slot->buf8 = (s8*)&(scsp.scsp_ram[slot->sa]);

      if ((slot->sa + (slot->lea >> SCSP_FREQ_LB)) > SCSP_RAM_MASK)
        slot->lea = (SCSP_RAM_MASK - slot->sa) << SCSP_FREQ_LB;
    }
  else
    {
      slot->buf16 = (s16*)&(scsp.scsp_ram[slot->sa & ~1]);

      if ((slot->sa + (slot->lea >> (SCSP_FREQ_LB - 1))) > SCSP_RAM_MASK)
        slot->lea = (SCSP_RAM_MASK - slot->sa) << (SCSP_FREQ_LB - 1);
    }

  SCSP_UPDATE_PHASE
}


void
scsp_update_monitor(void)
{
   struct Slot *mon = &new_scsp.slots[scsp.mslc & 0x1F];

   // CA = bits 15-12 of the sample offset from SA (ST-077-R2), kept here as
   // offset >> 5 so that bits 10-7 of scsp.ca already sit where register
   // $408 wants them. A stopped slot reads back CA = 0 (slot_stop_address).
   if (slot_is_stopped(mon))
      scsp.ca = 0;
   else
      scsp.ca = mon->state.sample_offset >> 5;

   // SGC is 0 attack, 1 decay 1, 2 decay 2, 3 release. EnvelopeStates starts
   // at ATTACK = 1, so the raw enum was one too high: RELEASE (4) landed in
   // bit 7 (the CA LSB) and SGC read back as "attack".
   scsp.sgc = ((u32)mon->state.envelope - 1) & 3;

   // EG = top 5 bits of the envelope attenuation, 0x1F when fully decayed.
   // This generator parks a finished envelope at 0x3BF instead of 0x3FF,
   // which would read back as 0x1D forever: report it as 0x1F.
   if (mon->state.attenuation >= 0x3bf)
      scsp.eg = 0x1F;
   else
      scsp.eg = (mon->state.attenuation >> 5) & 0x1F;
#ifdef PSP
   WRITE_THROUGH(scsp.ca);
   WRITE_THROUGH(scsp.sgc);
   WRITE_THROUGH(scsp.eg);
#endif
}

void
scsp_update_timer (u32 len)
{
   scsp_sample_count += len;
   scsp.timacnt += len << (8 - scsp.timasd);

   if (scsp.timacnt >= 0xFF00)
   {
      scsp_sound_interrupt(0x40);
      scsp_main_interrupt(0x40);
      scsp.timacnt -= 0xFF00;
   }

   scsp.timbcnt += len << (8 - scsp.timbsd);

   if (scsp.timbcnt >= 0xFF00)
   {
      scsp_sound_interrupt(0x80);
      scsp_main_interrupt(0x80);
      scsp.timbcnt -= 0xFF00;
   }

   scsp.timccnt += len << (8 - scsp.timcsd);

   if (scsp.timccnt >= 0xFF00)
   {
      scsp_sound_interrupt(0x100);
      scsp_main_interrupt(0x100);
      scsp.timccnt -= 0xFF00;
   }

   // 1F interrupt can't be accurate here...
   if (len)
   {
      scsp_sound_interrupt(0x400);
      scsp_main_interrupt(0x400);
   }
}

////////////////////////////////////////////////////////////////
// MIDI

static YabMutex * g_scsp_midi_mtx = NULL;   /* FIFO MIDI-in : thread son (envoi) / thread 68K (lecture) */

void
scsp_midi_in_send (u8 data)
{
  int raise = 0;

  if (g_scsp_midi_mtx == NULL) g_scsp_midi_mtx = YabThreadCreateMutex();
  YabThreadLock(g_scsp_midi_mtx);

  if (scsp.midflag & SCSP_MIDI_IN_EMP)
    raise = 1;

  scsp.midflag &= ~SCSP_MIDI_IN_EMP;

  if (scsp.midincnt > 3)
    {
      scsp.midflag |= SCSP_MIDI_IN_OVF;
      YabThreadUnLock(g_scsp_midi_mtx);
      scsp_sound_interrupt(0x8);
      if (raise)
        scsp_main_interrupt(0x8);
      return;
    }

  scsp.midinbuf[scsp.midincnt++] = data;

  if (scsp.midincnt > 3) scsp.midflag |= SCSP_MIDI_IN_FUL;

  YabThreadUnLock(g_scsp_midi_mtx);

  /* The 68000 request is (re)asserted for every byte while the FIFO holds data:
     if the sound driver clears SCIPD (SCIRE) right after a byte arrived, a
     request raised only on "empty -> not empty" would be lost for good. */
  scsp_sound_interrupt(0x8);
  if (raise)
    scsp_main_interrupt(0x8);
}

void
scsp_midi_out_send (u8 data)
{
  scsp.midflag &= ~SCSP_MIDI_OUT_EMP;

  if (scsp.midoutcnt > 3) return;

  scsp.midoutbuf[scsp.midoutcnt++] = data;

  if (scsp.midoutcnt > 3) scsp.midflag |= SCSP_MIDI_OUT_FUL;
}

u8
scsp_midi_in_read (void)
{
  u8 data;
  int raise = 0, drained = 0;

  if (g_scsp_midi_mtx == NULL) g_scsp_midi_mtx = YabThreadCreateMutex();
  YabThreadLock(g_scsp_midi_mtx);

  scsp.midflag &= ~(SCSP_MIDI_IN_OVF | SCSP_MIDI_IN_FUL);

  if (scsp.midincnt > 0)
    {
      if (scsp.midincnt > 1)
        raise = 1;
      else
        {
          scsp.midflag |= SCSP_MIDI_IN_EMP;
          drained = 1;
        }

      data = scsp.midinbuf[0];

      switch ((--scsp.midincnt) & 3)
        {
        case 1:
          scsp.midinbuf[0] = scsp.midinbuf[1];
          break;

        case 2:
          scsp.midinbuf[0] = scsp.midinbuf[1];
          scsp.midinbuf[1] = scsp.midinbuf[2];
          break;

        case 3:
          scsp.midinbuf[0] = scsp.midinbuf[1];
          scsp.midinbuf[1] = scsp.midinbuf[2];
          scsp.midinbuf[2] = scsp.midinbuf[3];
          break;
        }

      YabThreadUnLock(g_scsp_midi_mtx);

      if (raise)
        {
          scsp_sound_interrupt(0x8);
          scsp_main_interrupt(0x8);
        }
      if (drained)
        {
          /* audio15 : FIFO MIDI-in vide => la demande MIDI-in (SCIPD/MCIPD bit 3) retombe. Le pilote 68K (ISR niveau 4,
             routine 2F00) ne l'acquitte jamais par SCIRE : sans cela l'interruption restait pendante, relisait un FIFO
             vide (0xFF = commande de reinitialisation du pilote) et le 68K redemarrait toutes les ~5 images. */
          scsp.scipd &= ~0x8u;
          scsp.mcipd &= ~0x8u;
          scsp_check_interrupt();
        }

      return data;
    }

  YabThreadUnLock(g_scsp_midi_mtx);
  return 0xFF;
}

u8
scsp_midi_out_read (void)
{
  u8 data;

  scsp.midflag &= ~SCSP_MIDI_OUT_FUL;

  if (scsp.midoutcnt > 0)
    {
      if (scsp.midoutcnt == 1)
        {
          scsp.midflag |= SCSP_MIDI_OUT_EMP;
          scsp_sound_interrupt(0x200);
          scsp_main_interrupt(0x200);
        }

      data = scsp.midoutbuf[0];

      switch (--scsp.midoutcnt & 3)
        {
        case 1:
          scsp.midoutbuf[0] = scsp.midoutbuf[1];
          break;

        case 2:
          scsp.midoutbuf[0] = scsp.midoutbuf[1];
          scsp.midoutbuf[1] = scsp.midoutbuf[2];
          break;

        case 3:
          scsp.midoutbuf[0] = scsp.midoutbuf[1];
          scsp.midoutbuf[1] = scsp.midoutbuf[2];
          scsp.midoutbuf[2] = scsp.midoutbuf[3];
          break;
        }

      return data;
    }

  return 0xFF;
}

////////////////////////////////////////////////////////////////
// Access

void FASTCALL
scsp_w_b (SH2_struct *context, UNUSED u8* m, u32 a, u8 d)
{
  a &= 0xFFF;

  if (a < 0x400)
    {
      scsp_isr[a ^ 3] = d;
      scsp_slot_write_byte(&new_scsp, a, d);
      FLUSH_SCSP ();
      return;
    }
  else if (a < 0x600)
    {
      if (a < 0x440)
        {
          scsp_set_b (a, d);
          FLUSH_SCSP ();
          return;
        }
    }
  else if (a < 0x700)
    {

    }
  else if (a >= 0x700 && a < 0x780)
  {
    u32 address = (a - 0x700)>>1;
    u16 current_val = (scsp_dsp.coef[address]<<3);
    if((a & 0x1) == 0){
      scsp_dsp.coef[address] = ((current_val & 0x00FF) | (u16)d<<8)>>3;
    }
    else{
      scsp_dsp.coef[address] = ((current_val & 0xFF00) | (u16)d)>>3;
    }
    return;
  }
  else if (a >= 0x780 && a < 0x7C0)
    {
    u32 address = (a - 0x780)>>1;
    u16 current_val = scsp_dsp.madrs[address];
    if ((a & 0x1) == 0){
      scsp_dsp.madrs[address] = (current_val & 0x00FF) | (u16)d << 8;
    }
    else{
      scsp_dsp.madrs[address] = (current_val & 0xFF00) | (u16)d;
    }
    return;
  }
  else if (a >= 0x800 && a < 0xC00){
    u32 address = (a - 0x800) / 8;
    u64 current_val = scsp_dsp.mpro[address];

    switch (a & 0xf)
    {
    case 0:
    case 8:
      scsp_dsp.mpro[address] = (current_val & 0x00ffffffffffffff) | (u64)d << (u64)56;
      break;
    case 1:
    case 9:
      scsp_dsp.mpro[address] = (current_val & 0xff00ffffffffffff) | (u64)d << (u64)48;
      break;
    case 2:
    case 10:
      scsp_dsp.mpro[address] = (current_val & 0xffff00ffffffffff) | (u64)d << (u64)40;
      break;
    case 3:
    case 11:
      scsp_dsp.mpro[address] = (current_val & 0xffffff00ffffffff) | (u64)d << (u64)32;
      break;
    case 4:
    case 12:
      scsp_dsp.mpro[address] = (current_val & 0xffffffff00ffffff) | (u64)d << (u64)24;
      break;
    case 5:
    case 13:
      scsp_dsp.mpro[address] = (current_val & 0xffffffffff00ffff) | (u64)d << (u64)16;
      break;
    case 6:
    case 14:
      scsp_dsp.mpro[address] = (current_val & 0xffffffffffff00ff) | (u64)d << (u64)8;
      break;
    case 7:
    case 15:
      scsp_dsp.mpro[address] = (current_val & 0xffffffffffffff00) | (u64)d;
      break;
    default:
      break;
    }
    scsp_dsp.updated = 1;
    return;
  }
  else if (a >= 0xEC0 && a <= 0xEDF)
  {
    u32 address = (a >> 1) & 0x1F;
    u16 current_val = scsp_dsp.efreg[address];
    if ((a & 0x1) == 0){
      scsp_dsp.efreg[address] = (current_val & 0x00FF) | ((u16)d << 8);
    }
    else{
      scsp_dsp.efreg[address] = (current_val & 0xFF00) | (u16)d;
    }
    return;
  }
  else if (a >= 0xC00 && a < 0xee4)
    {
      SCSPLOG("WARNING: scsp dsp internal w_b to %08lx w/ %02x\n", a, d);
      a &= 0x3ff;
      scsp_dcr[a ^ 3] = d;
      return;
    }

  SCSPLOG("WARNING: scsp w_b to %08lx w/ %02x\n", a, d);
}

////////////////////////////////////////////////////////////////

void FASTCALL
scsp_w_w (SH2_struct *context, UNUSED u8* m, u32 a, u16 d)
{
  if (a & 1)
    {
      SCSPLOG ("ERROR: scsp w_w misaligned : %.8X\n", a);
    }

  a &= 0xFFE;

  if (a < 0x400)
    {
      *(u16 *)&scsp_isr[a ^ 2] = d;
      scsp_slot_write_word(&new_scsp, a, d);
      FLUSH_SCSP ();
      return;
    }
  else if (a < 0x600)
    {
      if (a < 0x440)
        {
          scsp_set_w (a, d);
          FLUSH_SCSP ();
          return;
        }
    }
  else if (a >= 0x700 && a < 0x780)
  {
     u32 address = (a - 0x700) / 2;
     scsp_dsp.coef[address] = d >> 3;//lower 3 bits seem to be discarded
     return;
  }
  else if (a >= 0x780 && a < 0x7C0)
  {
     u32 address = (a - 0x780) / 2;
     scsp_dsp.madrs[address] = d;
     return;
  }else if (a >= 0x800 && a < 0xC00)
  {
     u32 address = (a - 0x800) / 8;
     u64 current_val = scsp_dsp.mpro[address];

     switch (a & 0xf)
     {
     case 0:
     case 8:
       scsp_dsp.mpro[address] = (current_val & 0x0000ffffffffffff) | (u64)d << (u64)48;
       break;
     case 2:
     case 0xa:
        scsp_dsp.mpro[address] = (current_val & 0xffff0000ffffffff) | (u64)d << (u64)32;
        break;
     case 4:
     case 0xc:
        scsp_dsp.mpro[address] = (current_val  & 0xffffffff0000ffff) | (u64)d << (u64)16;
        break;
     case 6:
     case 0xe:
        scsp_dsp.mpro[address] = (current_val & 0xffffffffffff0000) | d;
        break;
     default:
        break;
     }
     scsp_dsp.updated = 1;
     return;
  }
  else if (a >= 0xEC0 && a <= 0xEDF)
  {
     scsp_dsp.efreg[(a >> 1) & 0x1F] = d;
     return;
  }
  else if (a < 0xee4)
    {
      SCSPLOG("WARNING: scsp dsp internal w_w to %08lx w/ %04x\n", a, d);
      a &= 0x3ff;
      *(u16 *)&scsp_dcr[a ^ 2] = d;
      return;
    }

  SCSPLOG ("WARNING: scsp w_w to %08lx w/ %04x\n", a, d);
}

////////////////////////////////////////////////////////////////

void FASTCALL
scsp_w_d (SH2_struct *context, UNUSED u8* m, u32 a, u32 d)
{
  if (a & 3)
    {
      SCSPLOG ("ERROR: scsp w_d misaligned : %.8X\n", a);
    }

  a &= 0xFFC;

  if (a < 0x400)
    {
      *(u16 *)&scsp_isr[a ^ 2] = d >> 16;
      scsp_slot_write_word(&new_scsp, a + 0, d >> 16);
      *(u16 *)&scsp_isr[(a + 2) ^ 2] = d & 0xffff;
      scsp_slot_write_word(&new_scsp, a + 2, d & 0xffff);
      FLUSH_SCSP ();
      return;
    }
  else if (a < 0x600)
    {
      if (a < 0x440)
        {
          scsp_set_w (a + 0, d >> 16);
          scsp_set_w (a + 2, d & 0xFFFF);
          FLUSH_SCSP ();
          return;
        }
    }
  else if (a < 0xee4)
    {
      /* Sound stack + whole DSP register area (COEF/MADRS/MPRO/TEMP/MEMS/
         MIXS/EFREG/EXTS). The SCSP is a 16-bit device: on real hardware a
         long access is split into two 16-bit bus cycles, so do the same
         instead of dropping the access into scsp_dcr. */
      scsp_w_w (context, m, a + 0, (u16)(d >> 16));
      scsp_w_w (context, m, a + 2, (u16)(d & 0xFFFF));
      return;
    }

  SCSPLOG ("WARNING: scsp w_d to %08lx w/ %08lx\n", a, d);
}

////////////////////////////////////////////////////////////////

u8 FASTCALL
scsp_r_b (SH2_struct *context, UNUSED u8* m, u32 a)
{
  a &= 0xFFF;

  if (a < 0x400)
    {
      return scsp_slot_read_byte(&new_scsp, a);
    }
  else if (a < 0x600)
    {
      if (a < 0x440) return scsp_get_b(a);
    }
    else if (a < 0xee4)
    {
      /* Byte access to the DSP area: extract from the 16-bit register. */
      u16 val = scsp_r_w (context, m, a & ~1);
      return ((a & 1) == 0) ? (u8)(val >> 8) : (u8)(val & 0xFF);
    }

  SCSPLOG("WARNING: scsp r_b to %08lx\n", a);

  return 0;
}

////////////////////////////////////////////////////////////////

u16 FASTCALL
scsp_r_w (SH2_struct *context, UNUSED u8* m, u32 a)
{
  if (a & 1)
    {
      SCSPLOG ("ERROR: scsp r_w misaligned : %.8X\n", a);
    }

  a &= 0xFFE;

  if (a < 0x400)
    {
      return scsp_slot_read_word(&new_scsp, a);
    }
  else if (a < 0x600)
    {
      if (a < 0x440) return scsp_get_w (a);
    }
  else if (a < 0x700)
    {
      u32 addr = a - 0x600;
      return new_scsp.sound_stack[(addr / 2) & 0x3f];
    }
  else if (a >= 0x700 && a < 0x780)
  {
     u32 address = (a - 0x700) / 2;
     return scsp_dsp.coef[address] << 3;
  }
  else if (a >= 0x780 && a < 0x7C0)
  {
     u32 address = (a - 0x780) / 2;
     return scsp_dsp.madrs[address];
  }
  else if (a >= 0x800 && a < 0xC00)
  {
    u32 address = (a - 0x800) / 8;

    switch (a & 0xf)
    {
    case 0:
    case 8:
      return (scsp_dsp.mpro[address] >> (u64)48) & 0xffff;
      break;
    case 2:
    case 0xa:
      return (scsp_dsp.mpro[address] >> (u64)32) & 0xffff;
      break;
    case 4:
    case 0xc:
      return (scsp_dsp.mpro[address] >> (u64)16) & 0xffff;
      break;
    case 6:
    case 0xe:
      return scsp_dsp.mpro[address] & 0xffff;
      break;
    default:
      break;
    }
  } else if (a >= 0xE80 && a <= 0xEBF){
    if (!(a & 0x2)){
      return scsp_dsp.mixs[((a & 0x3F) >> 2)]&0x00000F;
    }
    else{
      return (scsp_dsp.mixs[((a & 0x3F) >> 2)]>>4)&0xFFFF;
    }
  }else if (a >= 0xEC0 && a <= 0xEDF){
    return scsp_dsp.efreg[ (a>>1) & 0x1F];
  }else if (a == 0xee0) {
    return scsp_dsp.exts[0];
  }else if (a == 0xee2) {
    return scsp_dsp.exts[1];
  }

  SCSPLOG ("WARNING: scsp r_w to %08lx\n", a);

  return 0;
}

////////////////////////////////////////////////////////////////

u32 FASTCALL
scsp_r_d (SH2_struct *context, UNUSED u8* m, u32 a)
{
  if (a & 3)
    {
      SCSPLOG ("ERROR: scsp r_d misaligned : %.8X\n", a);
    }

  a &= 0xFFC;

  if (a < 0x400)
    {
      return (scsp_slot_read_word(&new_scsp, a + 0) << 16) | scsp_slot_read_word(&new_scsp, a + 2);
    }
  else if (a < 0x600)
    {
      if (a < 0x440) return (scsp_get_w (a + 0) << 16) | scsp_get_w (a + 2);
    }
  else if (a < 0xee4)
    {
      /* Mirror of scsp_w_d: rebuild the long from two 16-bit reads so that
         read-back verification of the DSP program works. */
      return ((u32)scsp_r_w (context, m, a + 0) << 16)
           |  (u32)scsp_r_w (context, m, a + 2);
    }

  SCSPLOG("WARNING: scsp r_d to %08lx\n", a);

  return 0;
}

////////////////////////////////////////////////////////////////
// Interface

void
scsp_shutdown (void)
{

}

void
scsp_reset (void)
{
  slot_t *slot;

  memset(scsp_reg, 0, 0x1000);

  scsp.mem4b     = 0;
  scsp.mvol      = 0;
  scsp.rbl       = 0;
  scsp.rbp       = 0;
  scsp.mslc      = 0;
  scsp.ca        = 0;

  scsp.dmea      = 0;
  scsp.drga      = 0;
  scsp.dmfl      = 0;
  scsp.dmlen     = 0;

  scsp.midincnt  = 0;
  scsp.midoutcnt = 0;
  scsp.midflag   = SCSP_MIDI_IN_EMP | SCSP_MIDI_OUT_EMP;
  scsp.midflag2  = 0;

  scsp.timacnt   = 0xFF00;
  scsp.timbcnt   = 0xFF00;
  scsp.timccnt   = 0xFF00;
  scsp.timasd    = 0;
  scsp.timbsd    = 0;
  scsp.timcsd    = 0;

  scsp.mcieb     = 0;
  scsp.mcipd     = 0;
  scsp.scieb     = 0;
  scsp.scipd     = 0;
  scsp.scilv0    = 0;
  scsp.scilv1    = 0;
  scsp.scilv2    = 0;

  for(slot = &(scsp.slot[0]); slot < &(scsp.slot[32]); slot++)
    {
      memset(slot, 0, sizeof(slot_t));
      slot->ecnt = SCSP_ENV_DE;       // slot off
      slot->ecurp = SCSP_ENV_RELEASE;
      slot->dislr = slot->disll = 31; // direct level sound off
      slot->efslr = slot->efsll = 31; // effect level sound off

		// Make sure lfofmw/lfoemw have sane values
		slot->lfofmw = scsp_lfo_sawt_f;
		slot->lfoemw = scsp_lfo_sawt_e;
    }

    new_scsp_reset(&new_scsp);
}

void
scsp_init (u8 *scsp_ram, void (*sint_hand)(u32), void (*mint_hand)(void))
{
  u32 i, j;
  double x;

  scsp_shutdown ();

  scsp_isr = &scsp_reg[0x0000];
  scsp_ccr = &scsp_reg[0x0400];
  scsp_dcr = &scsp_reg[0x0700];

  scsp.scsp_ram = scsp_ram;
  scsp.sintf = sint_hand;
  scsp.mintf = mint_hand;

  for (i = 0; i < SCSP_ENV_LEN; i++)
    {
      // Attack Curve (x^7 ?)
      x = pow (((double)(SCSP_ENV_MASK - i) / (double)SCSP_ENV_LEN), 7);
      x *= (double)SCSP_ENV_LEN;
      scsp_env_table[i] = SCSP_ENV_MASK - (s32)x;

      // Decay curve (x = linear)
      x = pow (((double)i / (double)SCSP_ENV_LEN), 1);
      x *= (double)SCSP_ENV_LEN;
      scsp_env_table[i + SCSP_ENV_LEN] = SCSP_ENV_MASK - (s32)x;
    }

  for (i = 0, j = 0; i < 32; i++)
    {
      j += 1 << (i >> 2);

      // lfo freq
      x = (SCSP_FREQ / 256.0) / (double)j;

      // converting lfo freq in lfo step
      scsp_lfo_step[31 - i] = scsp_round(x * ((double)SCSP_LFO_LEN /
                                              (double)SCSP_FREQ) *
                                         (double)(1 << SCSP_LFO_LB));
    }

  // Calculate LFO (modulation) values
  scsp_noise_reset();
  for (i = 0; i < SCSP_LFO_LEN; i++)
    {
      // Envelope modulation
      scsp_lfo_sawt_e[i] = SCSP_LFO_MASK - i;

      if (i < (SCSP_LFO_LEN / 2))
        scsp_lfo_squa_e[i] = SCSP_LFO_MASK;
      else
        scsp_lfo_squa_e[i] = 0;

      if (i < (SCSP_LFO_LEN / 2))
        scsp_lfo_tri_e[i] = SCSP_LFO_MASK - (i * 2);
      else
        scsp_lfo_tri_e[i] = (i - (SCSP_LFO_LEN / 2)) * 2;

      scsp_lfo_noi_e[i] = scsp_noise_rand() & SCSP_LFO_MASK;

      // Frequency modulation
      scsp_lfo_sawt_f[(i + 512) & SCSP_LFO_MASK] = i - (SCSP_LFO_LEN / 2);

      if (i < (SCSP_LFO_LEN / 2))
        scsp_lfo_squa_f[i] = SCSP_LFO_MASK - (SCSP_LFO_LEN / 2) - 128;
      else
        scsp_lfo_squa_f[i] = 0 - (SCSP_LFO_LEN / 2) + 128;

      if (i < (SCSP_LFO_LEN / 2))
        scsp_lfo_tri_f[(i + 768) & SCSP_LFO_MASK] = (i * 2) -
                                                    (SCSP_LFO_LEN / 2);
      else
        scsp_lfo_tri_f[(i + 768) & SCSP_LFO_MASK] =
          (SCSP_LFO_MASK - ((i - (SCSP_LFO_LEN / 2)) * 2)) -
          (SCSP_LFO_LEN / 2) + 1;

      scsp_lfo_noi_f[i] = scsp_lfo_noi_e[i] - (SCSP_LFO_LEN / 2);
    }

  for(i = 0; i < 4; i++)
    {
      scsp_attack_rate[i] = 0;
      scsp_decay_rate[i] = 0;
    }

  for(i = 0; i < 60; i++)
    {
      x = 1.0 + ((i & 3) * 0.25);                  // bits 0-1 : x1.00, x1.25, x1.50, x1.75
      x *= (double)(1 << ((i >> 2)));              // bits 2-5 : shift bits (x2^0 - x2^15)
      x *= (double)(SCSP_ENV_LEN << SCSP_ENV_LB);  // adjust for table scsp_env_table

      scsp_attack_rate[i + 4] = scsp_round(x / (double)SCSP_ATTACK_R);
      scsp_decay_rate[i + 4] = scsp_round(x / (double)SCSP_DECAY_R);

      if (scsp_attack_rate[i + 4] == 0) scsp_attack_rate[i + 4] = 1;
      if (scsp_decay_rate[i + 4] == 0) scsp_decay_rate[i + 4] = 1;
    }

  scsp_attack_rate[63] = SCSP_ENV_AE;
  scsp_decay_rate[61] = scsp_decay_rate[60];
  scsp_decay_rate[62] = scsp_decay_rate[60];
  scsp_decay_rate[63] = scsp_decay_rate[60];

  for(i = 64; i < 96; i++)
    {
      scsp_attack_rate[i] = scsp_attack_rate[63];
      scsp_decay_rate[i] = scsp_decay_rate[63];
      scsp_null_rate[i - 64] = 0;
    }
#if 0
  for(i = 0; i < 96; i++)
    {
      SCSPLOG ("attack rate[%d] = %.8X -> %.8X\n", i, scsp_attack_rate[i],
               scsp_attack_rate[i] >> SCSP_ENV_LB);
      SCSPLOG ("decay rate[%d] = %.8X -> %.8X\n", i, scsp_decay_rate[i],
               scsp_decay_rate[i] >> SCSP_ENV_LB);
    }
#endif
  for(i = 0; i < 256; i++)
    scsp_tl_table[i] = scsp_round(pow(10, ((double)i * -0.3762) / 20) * 1024.0);

  scsp_reset();
  g_scsp_ready = YabThreadCreateSem(0);
  g_cpu_ready = YabThreadCreateSem(0);
  g_scsp_set_cyc_mtx = YabThreadCreateMutex();
  g_scsp_set_cond_mtx = YabThreadCreateMutex();
  g_scsp_set_cyc_cond  = YabThreadCreateCond();

  thread_running = true;
  YabThreadStart(YAB_THREAD_SCSP, ScspAsynMainCpu, NULL);
}

//////////////////////////////////////////////////////////////////////////////
// Yabause specific
//////////////////////////////////////////////////////////////////////////////

u8 *SoundRam = NULL;
ScspInternal *ScspInternalVars;
static SoundInterface_struct *SNDCore = NULL;
extern SoundInterface_struct *SNDCoreList[];

struct sounddata
{
  u32 *data32;
} scspchannel[2];

static u32 scspsoundlen;        // Samples to output per frame
static u32 scsplines;           // Lines per frame
static u32 scspsoundbufs;       // Number of "scspsoundlen"-sample buffers
static u32 scspsoundbufsize;    // scspsoundlen * scspsoundbufs
static u32 scspsoundgenpos;     // Offset of next byte to generate
static u32 scspsoundoutleft;    // Samples not yet sent to host driver

static int
scsp_alloc_bufs (void)
{
  if (scspchannel[0].data32)
    free(scspchannel[0].data32);
  scspchannel[0].data32 = NULL;
  if (scspchannel[1].data32)
    free(scspchannel[1].data32);
  scspchannel[1].data32 = NULL;

  scspchannel[0].data32 = (u32 *)calloc(scspsoundbufsize, sizeof(u32));
  if (scspchannel[0].data32 == NULL)
    return -1;
  scspchannel[1].data32 = (u32 *)calloc(scspsoundbufsize, sizeof(u32));
  if (scspchannel[1].data32 == NULL)
    return -1;

  return 0;
}

static u8 IsM68KRunning;
static s32 FASTCALL (*m68kexecptr)(s32 cycles);  // M68K->Exec or M68KExecBP
static s32 savedcycles;  // Cycles left over from the last M68KExec() call

//////////////////////////////////////////////////////////////////////////////

static u32 FASTCALL
c68k_byte_read (const u32 adr)
{
  u32 rtn = 0;
  if (adr < 0x100000) {
    if (adr < 0x80000) {
      rtn = SoundRamReadByte(NULL, SoundRam, adr);
    }
  }
  else if (adr < 0x101000) /* registres SCSP $100000-$100EE3 ; au-dela rien n'est decode : ne pas replier ($C00001 -> registre $001) */
    rtn = scsp_r_b(NULL, NULL, adr);
  /* 0x600000-0x67FFFF : non decode. Le sound driver du BIOS ST-V
     (" STV Master ") y lit un mot dont il tire l'etat des pieces (octet 4F1
     de la RAM son, actif a 0). Un bus non pilote lit a 1 : aucune piece.
     Renvoyer 0 faisait compter 2 pieces a chaque demarrage (credit en SRAM
     de sauvegarde) et le BIOS postait un evenement " piece " avant
     l'initialisation du driver son du jeu (Tsuribori Taikai : erreur
     d'adresse du SH-2 maitre en 06032F80 tant que le credit n'etait pas
     plein). */
  else if (adr >= 0x600000 && adr < 0x680000)
    rtn = 0xFF;
  return rtn;
}

//////////////////////////////////////////////////////////////////////////////

static void FASTCALL
c68k_byte_write (const u32 adr, u32 data)
{
  if (adr < 0x100000){
	 if (adr < 0x80000) {
	    SoundRamWriteByte(NULL, SoundRam, adr, data);
	}
  }
  else if (adr < 0x101000){
    scsp_w_b(NULL, NULL, adr, data);
  }
}

//////////////////////////////////////////////////////////////////////////////

/* exported to m68kd.c */
u32 FASTCALL
c68k_word_read (const u32 adr)
{
  u32 rtn = 0;
  if (adr < 0x100000) {
	if (adr < 0x80000) {
	    rtn = SoundRamReadWord(NULL, SoundRam, adr);
	}
  }
  else if (adr < 0x101000) /* registres SCSP $100000-$100EE3 ; au-dela rien n'est decode : ne pas replier ($C00001 -> registre $001) */
    rtn = scsp_r_w(NULL, NULL, adr);
  else if (adr >= 0x600000 && adr < 0x680000)
    rtn = 0xFFFF; /* voir c68k_byte_read */
  return rtn;
}

//////////////////////////////////////////////////////////////////////////////

static void FASTCALL
c68k_word_write (const u32 adr, u32 data)
{
  if (adr < 0x100000){
	if (adr < 0x80000) {
	    SoundRamWriteWord(NULL, SoundRam, adr, data);
	}
  }
  else if (adr < 0x101000){
    scsp_w_w(NULL, NULL, adr, data);
  }
}

//////////////////////////////////////////////////////////////////////////////

/* The 68000 runs in the sound thread. Musashi's m68k_set_irq() checks
   interrupts at once and, when the new level is above the mask, takes the
   interrupt right there: it pushes PC and SR on the 68000 stack, loads the
   vector and changes SR. Called from another thread -- an SH-2 writing an
   SCSP register, e.g. raising SCIPD bit 5 as a doorbell for the sound
   driver -- that exception processing ran in the middle of an instruction
   the sound thread was executing, on the same Musashi state. The 68000 came
   back with a corrupted stack frame or PC: tasks resumed with a wrong SR,
   execution jumped into data ("DEBUG" text at 0069C, line F exception), and
   the sound driver stopped answering the SH-2 mailbox (WWF In Your House:
   random in-game freeze, one voice looping).

   So the IRQ line is only driven from the sound thread. A request from any
   other thread just asks the sound thread to recompute the level from the
   SCSP interrupt registers before it runs the 68000 again (MM68KExec),
   which happens every few samples. */
#if defined(_MSC_VER)
#define SCSP_THREAD_LOCAL __declspec(thread)
#else
#define SCSP_THREAD_LOCAL __thread
#endif
static SCSP_THREAD_LOCAL int scsp_on_m68k_thread = 0;
static volatile int scsp_irq_recalc = 0;

static void
c68k_interrupt_handler (u32 level)
{
  if (scsp_on_m68k_thread)
    M68K->SetIRQ ((s32)level);   // send interrupt to 68k
  else
    scsp_irq_recalc = 1;         // applied by the sound thread (MM68KExec)
}

//////////////////////////////////////////////////////////////////////////////

static void
scu_interrupt_handler (void)
{
  // send interrupt to scu
  ScuSendSoundRequest ();
}

//////////////////////////////////////////////////////////////////////////////

/* Adressage de la RAM son, commun aux acces octet, mot et mot long, que
   l'acces vienne du SH-2, du 68000 ou du SCSP :
   - 00000-7FFFF : RAM son (4 Mbit, 512 Ko) ;
   - MEM4MB (bit 9 de 100400h) = 0 : seul 1 Mbit (128 Ko) est accessible et la
     RAM se repete tous les 128 Ko ; MEM4MB = 1 : les 4 Mbit ;
   - 80000-FFFFF (MEM4MB = 1) : non cable, lecture a FF (FFFF, FFFFFFFF),
     ecriture ignoree.
   Les acces octet masquaient sur 7FFFF : une lecture au-dela de 512 Ko
   revenait au debut de la RAM au lieu de rendre FF comme SoundRamReadWord /
   SoundRamReadLong, et une ecriture d'octet y modifiait la RAM alors que
   SoundRamWriteWord / SoundRamWriteLong l'ignorent. */
void SyncSh2And68k(SH2_struct *context);

u8 FASTCALL
SoundRamReadByte (SH2_struct *context, u8* mem, u32 addr)
{
  addr &= 0xFFFFF;
  u8 val = 0;

  /* Same B-bus cost as the word and long reads (SyncSh2And68k): an SH-2
     polling sound RAM byte by byte used to read it at Work RAM speed. The
     bus is held whether or not the address is wired. */
  if (context != NULL) SyncSh2And68k(context);

  // MEM4MB = 0 : 1 Mbit (128 Ko) seulement, la RAM se repete tous les 128 Ko
  if (scsp.mem4b == 0)
    addr &= 0x1FFFF;
  else if (addr > 0x7FFFF)
    return 0xFF;

  val = T2ReadByte(mem, addr);
  return val;
}

//////////////////////////////////////////////////////////////////////////////

/* Cost of an SH-2 write to sound RAM over the SCU B-bus.
 *
 * Reads already pay for the bus (SyncSh2And68k adds 50 cycles), but writes
 * were free: an SH-2 filling sound RAM ran at Work RAM speed. On hardware the
 * SCSP is on the B-bus and every 16-bit access holds it for a long time.
 * Mednafen (ss/scu.inc, BBusRW_DB_*_W1_*, SCSP branch) books 2 + 17 bus cycles
 * for a 16-bit (or 8-bit) SH-2 write, and 2 + 17 then 13 for the two halves of
 * a 32-bit one; the writes are posted, so a CPU that writes again right away
 * waits for the previous one to finish. A copy or clear loop therefore runs
 * at about one write per bus access time, which is what is charged here.
 *
 * Ginga Eiyuu Densetsu Plus depends on it. After its clock change the master
 * wakes the slave with a "build tables" command (0x08), rewrites the 68000
 * vector area of sound RAM (256 long writes at 25A00000, 06025EA4), then
 * queues the next commands for the slave. The slave's table (060F51D8, three
 * 1 KB planes) overlaps the command queue at 060F55D8. On hardware the sound
 * RAM loop keeps the master busy for several lines, the slave has written its
 * table first and the queued commands survive. With free writes the master
 * queued its commands first, the slave's table overwrote them, the "display
 * list" command never ran, the frame-ready flag (060FFCA8) stayed 0 and both
 * CPUs waited for each other forever (black screen after the video with the
 * debug core, stuck on the TrueMotion screen with the performance core).
 *
 * DMA and 68000 accesses pass context == NULL and are not charged here. */
#define SCSP_SH2_WRITE16_CYCLES 19   /* 2 + 17 */
#define SCSP_SH2_WRITE32_CYCLES 32   /* 2 + 17 + 13 */

static INLINE void SoundRamSh2WriteCost(SH2_struct *context, u32 cycles)
{
  if (context != NULL)
    SH2Core->AddCycle(context, cycles);
}

void FASTCALL
SoundRamWriteByte (SH2_struct *context, u8* mem, u32 addr, u8 val)
{
  addr &= 0xFFFFF;

  // MEM4MB = 0 : 1 Mbit (128 Ko) seulement, la RAM se repete tous les 128 Ko
  if (scsp.mem4b == 0)
    addr &= 0x1FFFF;
  else if (addr > 0x7FFFF)
    return;

  T2WriteByte (mem, addr, val);
  M68K->WriteNotify (addr, 1);
  SoundRamSh2WriteCost(context, SCSP_SH2_WRITE16_CYCLES);
}

//////////////////////////////////////////////////////////////////////////////

/* TAS.B from an SH-2 on sound RAM, done as one atomic read-modify-write.
 *
 * The 68000 runs in the sound thread, concurrently with the SH-2s. TAS.B
 * was a read followed by a separate write of (value | 80h): a 68000 store
 * landing between the two was overwritten. Sound drivers use exactly this
 * pattern for their mailbox semaphore -- the SH-2 spins on TAS.B while the
 * 68000 frees the byte -- so a release could be lost and both SH-2s then
 * spun forever on a semaphore nobody held. WWF In Your House: master and
 * slave both in the TAS.B loop at 0600850C on sound RAM 0007E, the 68000
 * idle, music stopped, picture frozen after a random time in game.
 *
 * An atomic fetch-or on the host byte makes a concurrent 68000 store land
 * either before (TAS sees 00 and takes the semaphore) or after (the store
 * wins), never in between. Returns the value before the write. */
u8 FASTCALL SoundRamTestAndSetByte(SH2_struct *context, u32 addr)
{
  u8 *p;
  u8 old;

  addr &= 0xFFFFF;
  // MEM4MB = 0 : 1 Mbit (128 Ko) seulement, la RAM se repete tous les 128 Ko
  if (scsp.mem4b == 0)
    addr &= 0x1FFFF;
  else if (addr > 0x7FFFF)
    return 0xFF;   /* non cable : lu a FF, ecriture ignoree */

#ifdef WORDS_BIGENDIAN
  p = &SoundRam[addr];
#else
  p = &SoundRam[addr ^ 1];
#endif
#if defined(_MSC_VER)
  old = (u8)_InterlockedOr8((volatile char *)p, (char)0x80);
#else
  old = __atomic_fetch_or(p, (u8)0x80, __ATOMIC_SEQ_CST);
#endif
  M68K->WriteNotify (addr, 1);
  SoundRamSh2WriteCost(context, SCSP_SH2_WRITE16_CYCLES);
  return old;
}

//////////////////////////////////////////////////////////////////////////////

// From CPU
static int mem_access_counter = 0;
void SyncSh2And68k(SH2_struct *context){
  if (IsM68KRunning) {
    // Memory Access cycle = 128 times per 44.1Khz
    // 28437500 / 4410 / 128 = 50
    SH2Core->AddCycle(context, 50);

    if (mem_access_counter++ >= 128) {
      YabThreadYield();
      mem_access_counter = 0;
    }
  }
}

u16 FASTCALL
SoundRamReadWord (SH2_struct *context, u8* mem, u32 addr)
{
  addr &= 0xFFFFF;
  u16 val = 0;

  /* bus cost charged for unwired addresses too, as in SoundRamReadLong */
  if (context != NULL) SyncSh2And68k(context);

  if (scsp.mem4b == 0)
    addr &= 0x1FFFF;
  else if (addr > 0x7FFFF)
    return 0xFFFF;

  val = T2ReadWord (mem, addr);

  return val;

}

//////////////////////////////////////////////////////////////////////////////

void FASTCALL
SoundRamWriteWord (SH2_struct *context, u8* mem, u32 addr, u16 val)
{
  addr &= 0xFFFFF;

  // MEM4MB = 0 : 1 Mbit (128 Ko) seulement, la RAM se repete tous les 128 Ko
  if (scsp.mem4b == 0)
    addr &= 0x1FFFF;
  else if (addr > 0x7FFFF)
    return;

  //SCSPLOG("SoundRamWriteWord %08X:%04X", addr, val);
  T2WriteWord (mem, addr, val);
  M68K->WriteNotify (addr, 2);
  SoundRamSh2WriteCost(context, SCSP_SH2_WRITE16_CYCLES);
}

//////////////////////////////////////////////////////////////////////////////

u32 FASTCALL
SoundRamReadLong (SH2_struct *context, u8* mem, u32 addr)
{
  addr &= 0xFFFFF;
  u32 val;

  if (context != NULL) SyncSh2And68k(context);

  // MEM4MB = 0 : 1 Mbit (128 Ko) seulement, la RAM se repete tous les 128 Ko
  if (scsp.mem4b == 0)
    addr &= 0x1FFFF;
  else if (addr > 0x7FFFF)
    return 0xFFFFFFFF;

  val = T2ReadLong(mem, addr);

  return val;

}

//////////////////////////////////////////////////////////////////////////////

void FASTCALL
SoundRamWriteLong (SH2_struct *context, u8* mem, u32 addr, u32 val)
{
  addr &= 0xFFFFF;

  // MEM4MB = 0 : 1 Mbit (128 Ko) seulement, la RAM se repete tous les 128 Ko
  if (scsp.mem4b == 0)
    addr &= 0x1FFFF;
  else if (addr > 0x7FFFF)
    return;

  //SCSPLOG("SoundRamWriteLong %08X:%08X", addr, val);
  T2WriteLong (mem, addr, val);
  M68K->WriteNotify (addr, 4);
  SoundRamSh2WriteCost(context, SCSP_SH2_WRITE32_CYCLES);
}

//////////////////////////////////////////////////////////////////////////////

int
ScspInit (int coreid)
{
  int i;

  if ((SoundRam = T2MemoryInit (0x80000)) == NULL)
    return -1;

  if ((ScspInternalVars = (ScspInternal *)calloc(1, sizeof(ScspInternal))) == NULL)
    return -1;

  if (M68K->Init () != 0)
    return -1;

  M68K->SetReadB (c68k_byte_read);
  M68K->SetReadW (c68k_word_read);
  M68K->SetWriteB (c68k_byte_write);
  M68K->SetWriteW (c68k_word_write);

  M68K->SetFetch (0x000000, 0x040000, (pointer)SoundRam);
  M68K->SetFetch (0x040000, 0x080000, (pointer)SoundRam);
  M68K->SetFetch (0x080000, 0x0C0000, (pointer)SoundRam);
  M68K->SetFetch (0x0C0000, 0x100000, (pointer)SoundRam);

  IsM68KRunning = 0;

  scsp_init (SoundRam, &c68k_interrupt_handler, &scu_interrupt_handler);
  ScspInternalVars->scsptiming1 = 0;
  ScspInternalVars->scsptiming2 = 0;

  for (i = 0; i < MAX_BREAKPOINTS; i++)
    ScspInternalVars->codebreakpoint[i].addr = 0xFFFFFFFF;
  ScspInternalVars->numcodebreakpoints = 0;
  /* same for the SCSP DSP list: left to zero, every free entry read as a
     breakpoint at address 00 in the debugger */
  ScspDspClearCodeBreakpoints ();
  ScspInternalVars->BreakpointCallBack = NULL;
  ScspInternalVars->inbreakpoint = 0;

  m68kexecptr = M68K->Exec;

  // Allocate enough memory for each channel buffer(may have to change)
  scspsoundlen = (fps == 50) ? 882 : 736; /* nominal, rounded up (59.94 Hz) */
  scsplines = 263;
  scspsoundbufs = 10; // should be enough to prevent skipping
  scspsoundbufsize = scspsoundlen * scspsoundbufs;
  if (scsp_alloc_bufs () < 0)
    return -1;

  // Reset output pointers
  scspsoundgenpos = 0;
  scspsoundoutleft = 0;

  g_scsp_lock = 0;

  return ScspChangeSoundCore (coreid);
}

//////////////////////////////////////////////////////////////////////////////

int
ScspChangeSoundCore (int coreid)
{
  int i;

  // Make sure the old core is freed
  if (SNDCore)
    SNDCore->DeInit();

  // So which core do we want?
  if (coreid == SNDCORE_DEFAULT)
    coreid = 0; // Assume we want the first one

  // Go through core list and find the id
  for (i = 0; SNDCoreList[i] != NULL; i++)
    {
      if (SNDCoreList[i]->id == coreid)
        {
          // Set to current core
          SNDCore = SNDCoreList[i];
          break;
        }
    }

  if (SNDCore == NULL)
    {
      SNDCore = &SNDDummy;
      return -1;
    }

  if (SNDCore->Init () == -1)
    {
      // Since it failed, instead of it being fatal, we'll just use the dummy
      // core instead

      // This might be helpful though.
      YabSetError (YAB_ERR_CANNOTINIT, (void *)SNDCore->Name);

      SNDCore = &SNDDummy;
    }

  if (SNDCore)
    {
      if (scsp_mute_flags) SNDCore->MuteAudio();
      else SNDCore->UnMuteAudio();
      /* the level is applied by scsp_apply_gain() */
      SNDCore->SetVolume(100);
    }

  return 0;
}

//////////////////////////////////////////////////////////////////////////////

void
ScspDeInit (void)
{
  /* the mutes asked by the user outlive the core: the front end keeps
     showing them */
  scsp_mute_flags &= (SCSP_MUTE_USER | SCSP_MUTE_FOCUS);
  thread_running = false;
  YabThreadCondSignal(g_scsp_set_cyc_cond);
  YabSemPost(g_cpu_ready);
  YabSemPost(g_scsp_ready);
  // YabThreadWake(YAB_THREAD_SCSP);
  YabThreadWait(YAB_THREAD_SCSP);

  if (scspchannel[0].data32)
    free(scspchannel[0].data32);
  scspchannel[0].data32 = NULL;

  if (scspchannel[1].data32)
    free(scspchannel[1].data32);
  scspchannel[1].data32 = NULL;

  if (SNDCore)
    SNDCore->DeInit();
  SNDCore = NULL;

  scsp_shutdown();

  /* the SCSP thread has been joined above */
  YabThreadFreeSem(g_scsp_ready);
  YabThreadFreeSem(g_cpu_ready);
  YabThreadFreeMutex(g_scsp_set_cyc_mtx);
  YabThreadFreeMutex(g_scsp_set_cond_mtx);
  YabThreadFreeCond(g_scsp_set_cyc_cond);
  g_scsp_ready = g_cpu_ready = NULL;
  g_scsp_set_cyc_mtx = g_scsp_set_cond_mtx = NULL;
  g_scsp_set_cyc_cond = NULL;

  free(ScspInternalVars);
  ScspInternalVars = NULL;

  if (SoundRam)
    T2MemoryDeInit (SoundRam);
  SoundRam = NULL;
}

//////////////////////////////////////////////////////////////////////////////

void
M68KStart (void)
{
  if (IsM68KRunning == 0) {
    M68K->Reset ();
    //ScspReset();
    savedcycles = 0;
    IsM68KRunning = 1;
  }
}

//////////////////////////////////////////////////////////////////////////////

void
M68KStop (void)
{
  if (IsM68KRunning == 1) {
    M68K->Reset();
    /* SNDOFF resets the SCSP along with the sound CPU (TECH#51: "If the Sound
       CPU and the SCSP must be reset, always have the SMPC issue the reset
       command", i.e. SNDON/SNDOFF). The documented start-up sequence relies
       on it: ST-166 "Starting the Sound Driver" issues SOUND OFF and then
       writes 02h to 25B00400 again, because MEM4MB is back to 1 Mbit.
       Only the registers are reset: sound RAM is kept across SNDOFF (SMPC
       manual, SNDOFF remarks).

       Independence Day depends on it. Its own 68000 program opens with
       move #$2000,SR and points every autovector at an error handler
       (writes an error code to $C88 and parks at $8C). The BIOS sound driver
       had left Timer B enabled (SCIEB=080h, SCILV1=080h) with the interrupt
       pending, so the game's program took a level 2 interrupt on its first
       instruction and never ran: MVOL stayed at the 0 the BIOS had faded to,
       no DSP program was loaded, and the game had no sound at all.

       Saturn only: on ST-V the 68000 is driven through PDR2 and this path is
       not the SMPC sound reset.

       MEM4MB (register 400h bit 9) is kept across SNDOFF. Kronos applies it
       to sound RAM accesses: with MEM4MB = 0 the RAM is folded every 128 KB
       (SoundRamReadXxx / SoundRamWriteXxx). Grand Slam (Virgin, USA) stops the sound CPU,
       then clears the whole 512 KB and builds its own sound RAM heap at
       25A0B000-25A7FFFF from the SH-2 before its new 68000 program sets
       MEM4MB again. With MEM4MB cleared by SNDOFF, the clear of 25A2B000
       folded onto 25A0B000 and wiped the heap header: every allocation in
       sound RAM failed, a NULL node went into a linked list and the master
       SH-2 walked into address errors on the loading screen. The game works
       on hardware, so MEM4MB cannot have dropped back to 1 Mbit there.
       Mednafen (ss/smpc.c TurnSoundCPUOff -> SOUND_Reset68K) and Ymir
       (SMPC::SNDOFF -> SCSP::SetCPUEnabled(false)) only reset the 68000 and
       leave every SCSP register, MEM4MB included, untouched. ST-166 and
       ST-241 ("Activating the sound driver") write 02h to 25B00400 after
       SOUND OFF as part of the power-on sequence, when sound memory and the
       SCSP are in an unknown state. Only the registers Independence Day needs
       cleared (timers, interrupts, slots) are reset here. */
    if (!yabsys.isSTV) {
      u32 mem4b = scsp.mem4b;
      scsp_reset();
      scsp.mem4b = mem4b;
      if (mem4b)
        *(u16 *)&scsp_ccr[0x00 ^ 2] |= 0x0200;   /* register 400h, MEM4MB */
      /* the reset cleared every pending interrupt: drop the 68000 IRQ line
         too (applied by the sound thread), so the next program does not
         start with a stale level asserted */
      scsp_check_interrupt();
    }
    IsM68KRunning = 0;
  }
}

//////////////////////////////////////////////////////////////////////////////

static u64 m68k_counter = 0;
static u64 m68k_counter_done = 0;


void ScspHalt(void) {
  ScspLockThread();
}

void
ScspReset (void)
{
  scsp_reset();
  RaxReset();
  ScspUnLockThread();
}

//////////////////////////////////////////////////////////////////////////////

int
ScspChangeVideoFormat (int type)
{
  fps = type ? 50.0 : 60.0;
  /* default until the main thread sets the real count of the frame */
  scsp_frame_samples = type ? 882 : 735;
  /* nominal samples per frame, rounded up (736 at 59.94 Hz) */
  scspsoundlen = type ? 882 : 736;
  scsplines = type ? 313 : 263;
  scspsoundbufsize = scspsoundlen * scspsoundbufs;

  if (scsp_alloc_bufs () < 0)
    return -1;

  SNDCore->ChangeVideoFormat (type ? 50 : 60);

  return 0;
}

//////////////////////////////////////////////////////////////////////////////

/* Process breakpoints in a separate function to avoid unnecessary register
 * spillage on the fast path (and to avoid too much block nesting) */
#ifdef __GNUC__
__attribute__((noinline))
#endif
static s32 FASTCALL M68KExecBP (s32 cycles);

void MM68KExec(s32 cycles)
{
  /* This thread runs the 68000: it may drive the IRQ line directly, and it
     applies here a level change requested from another thread (see
     c68k_interrupt_handler). */
  scsp_on_m68k_thread = 1;
  if (scsp_irq_recalc)
  {
    scsp_irq_recalc = 0;
    scsp_check_interrupt();
  }
  if (LIKELY(IsM68KRunning))
    {
      savedcycles += cycles;
      if (LIKELY((savedcycles) > 0))
        {
          savedcycles = savedcycles - (*m68kexecptr)(savedcycles);
        }
    }
}

void new_scsp_run_sample()
{
   s16 out_l = 0;
   s16 out_r = 0;

   s16 cd_in_l = 0;
   s16 cd_in_r = 0;

   s32 mix_l, mix_r;

   /* consumer side of the CD-DA ring (see cdda_left_get) */
   if (cdda_left_get() >= 4)
   {
      const u8 *buf = &cddabuf.data[cdda_rd_pos];

      cd_in_l = (s16)((buf[1] << 8) | buf[0]);
      cd_in_r = (s16)((buf[3] << 8) | buf[2]);

      /* user CD audio level (0..unity): not hardware, unity by default */
      if (scsp_cdda_gain != SCSP_GAIN_UNITY)
      {
         cd_in_l = (s16)(((s32)cd_in_l * (scsp_cdda_gain >> 2)) / (SCSP_GAIN_UNITY >> 2));
         cd_in_r = (s16)(((s32)cd_in_r * (scsp_cdda_gain >> 2)) / (SCSP_GAIN_UNITY >> 2));
      }

      cdda_rd_pos += 4;
      if (cdda_rd_pos >= sizeof(cddabuf.data))
         cdda_rd_pos = 0;
      cdda_left_add(-4);
   }

   scsp_update_timer(1);
   generate_sample(&new_scsp, scsp.rbp, scsp.rbl, &out_l, &out_r, scsp.mvol, cd_in_l, cd_in_r);

   /* Batman Forever (ST-V): the Acclaim RAX board runs in step with the
      SCSP, one output sample at a time, and its DACs are summed with the
      SCSP output like MAME's speaker routing. It runs even on a buffer
      overrun so that it keeps time. The 16-bit clamp is done later
      (ScspConvert32uto16s / sound cores), as for the Video CD card.
      No-op for every other game. */
   mix_l = out_l;
   mix_r = out_r;
   RaxRunSample(&mix_l, &mix_r);
   if (is_fantasyzone())
      mix_l = mix_r = clamp16(mix_l * FZ_GAIN_MUSIC / 100 + mix_r * FZ_GAIN_SFX / 100);
   else if (scsp_mono_downmix)
      mix_l = mix_r = (mix_l + mix_r) / 2;

   if (new_scsp_outbuf_pos < 900)
   {
      new_scsp_outbuf_l[new_scsp_outbuf_pos] = mix_l;
      new_scsp_outbuf_r[new_scsp_outbuf_pos] = mix_r;
   }
   else
   {
      //buffer overrun
   }

   scsp_update_monitor();
   new_scsp_outbuf_pos++;
}

void new_scsp_exec(s32 cycles)
{
   s32 cycles_temp = new_scsp_cycles - cycles;
   if (cycles_temp < 0)
   {
      new_scsp_run_sample();
      cycles_temp += 512;
   }
   new_scsp_cycles = cycles_temp;
}

//----------------------------------------------------------------------------

static s32 FASTCALL
M68KExecBP (s32 cycles)
{
  s32 cyclestoexec=cycles;
  s32 cyclesexecuted=0;
  int i;

  while (cyclesexecuted < cyclestoexec)
    {
      // Make sure it isn't one of our breakpoints
      for (i = 0; i < ScspInternalVars->numcodebreakpoints; i++)
        {
          if ((M68K->GetPC () == ScspInternalVars->codebreakpoint[i].addr) &&
              ScspInternalVars->inbreakpoint == 0)
            {
              ScspInternalVars->inbreakpoint = 1;
              if (ScspInternalVars->BreakpointCallBack)
                ScspInternalVars->BreakpointCallBack (ScspInternalVars->codebreakpoint[i].addr);
              ScspInternalVars->inbreakpoint = 0;
            }
        }

      // execute instructions individually
      cyclesexecuted += M68K->Exec(1);

    }
  return cyclesexecuted;
}

//////////////////////////////////////////////////////////////////////////////

void
ScspConvert32uto16s (s32 *srcL, s32 *srcR, s16 *dst, u32 len)
{
  u32 i;

  for (i = 0; i < len; i++)
    {
      // Left Channel
      if (*srcL > 0x7FFF)
        *dst = 0x7FFF;
      else if (*srcL < -0x8000)
        *dst = -0x8000;
      else
        *dst = *srcL;

      srcL++;
      dst++;

      // Right Channel
      if (*srcR > 0x7FFF)
        *dst = 0x7FFF;
      else if (*srcR < -0x8000)
        *dst = -0x8000;
      else
        *dst = *srcR;

      srcR++;
      dst++;
    }
}

//////////////////////////////////////////////////////////////////////////////

void
ScspReceiveCDDA (const u8 *sector)
{
   u32 left = cdda_left_get();
   s32 sectors;
   s32 period;

   /* producer side of the CD-DA ring (see cdda_left_get): never overwrite
      audio the sound thread has not played yet. With the feed rate below
      this only happens if the sound thread is stopped. */
   if (left + CDDA_SECTOR_BYTES <= sizeof(cddabuf.data))
   {
      memcpy(cddabuf.data + cdda_next_in, sector, CDDA_SECTOR_BYTES);
      if (sizeof(cddabuf.data) - cdda_next_in <= CDDA_SECTOR_BYTES)
         cdda_next_in = 0;
      else
         cdda_next_in += CDDA_SECTOR_BYTES;
      cdda_left_add(CDDA_SECTOR_BYTES);
      left += CDDA_SECTOR_BYTES;
   }
   else
   {
      SCSPLOG ("WARNING: CDDA buffer overrun, sector dropped\n");
   }

   /* period until the next CD-DA sector (see CDDA_PERIOD_NOMINAL); the
      play loop in Cs2Exec_unit keeps it for CD-DA sectors */
   sectors = (s32)(left / CDDA_SECTOR_BYTES);
   period = CDDA_PERIOD_NOMINAL + (sectors - CDDA_TARGET_SECTORS) * CDDA_PERIOD_STEP;
   if (period < CDDA_PERIOD_MIN)
      period = CDDA_PERIOD_MIN;
   else if (period > CDDA_PERIOD_MAX)
      period = CDDA_PERIOD_MAX;
   Cs2Area->_periodictiming = (u32)period;
}


static void MpegCardMixAudio(s32 *bufL, s32 *bufR, int len);

void new_scsp_update_samples(s32 *bufL, s32 *bufR, int scspsoundlen)
{
   int i;
   for (i = 0; i < new_scsp_outbuf_pos; i++)
   {
      if (i >= scspsoundlen)
         break;

      bufL[i] = new_scsp_outbuf_l[i];
      bufR[i] = new_scsp_outbuf_r[i];
   }

   new_scsp_outbuf_pos = 0;
}

//////////////////////////////////////////////////////////////////////////////
// Video CD Card (EXPERIMENTAL, see mpegcard.h). Real hardware feeds MPEG
// audio to the DAC bypassing SCSP synthesis entirely; additively mixing
// it into the same s32 accumulation buffers SCSP's own voices just wrote
// is the closest equivalent available here; the existing 16-bit clamp in
// ScspConvert32uto16s() already handles the (rare) case both are loud at
// once, the same way it already handles multiple loud SCSP voices.
//
// MpegCardPullAudioSamples() drains the decoder's own FIFO (see
// mpegcard.c) in whatever chunks it has ready -- typically 1152-sample
// MPEG audio frames, which don't line up evenly with SCSP's ~735/882
// samples per tick -- so this drains only up to `len` samples per call
// and lets the remainder sit in that FIFO for the next tick.
//
// Called from ScspExecAsync() (sound thread) on the samples of the frame
// just produced (new_scsp_outbuf_l/r), before they are copied into the
// ring buffer. new_scsp_update_samples() is no longer called since the
// per-frame ring-buffer copy (e0c8d2969), so mixing there was silent.
static void MpegCardMixAudio(s32 *bufL, s32 *bufR, int len)
{
   float samples[1024 * 2];
   int samplerate = 0;
   u32 got;
   int i;

   if (len <= 0)
      return;
   if (len > 1024)
      len = 1024; // clamp to `samples`'s capacity; scspsoundlen never gets
                   // anywhere near this in practice (max ~882 @ 50Hz)

   got = MpegCardPullAudioSamples(samples, (u32)len, &samplerate);

   // No resampling: Video CD audio is MPEG-1 Layer II at 44.1kHz (White
   // Book), the same rate this mixer runs at, so 1:1 is correct. Warn once
   // instead of silently playing a differently-clocked stream too fast or
   // too slow, which would be hard to diagnose from the sound alone.
   if (got > 0 && samplerate != 44100)
   {
      static int warned = 0;
      if (!warned)
      {
         warned = 1;
         YuiMsg("MPEG card: audio is %d Hz, not the expected 44100 Hz; playback speed will be off\n", samplerate);
      }
   }

   for (i = 0; i < (int)got; i++)
   {
      bufL[i] += (s32)(samples[i * 2] * 32767.0f);
      bufR[i] += (s32)(samples[i * 2 + 1] * 32767.0f);
   }
}

void ScspLockThread() {
  g_scsp_lock = 1;
}

void ScspUnLockThread() {
  g_scsp_lock = 0;
}


//////////////////////////////////////////////////////////////////////////////

u64 newCycles = 0;

/* Line-level synchronisation between the main thread (SH2) and the sound
   thread (68000 + SCSP).

   The main thread used to hand the sound thread a whole frame of cycles at
   the start of each frame. The sound thread then ran that frame as fast as
   the host allowed and waited for the next one, so within a frame the 68000
   was anywhere between one frame ahead of the SH2 and idle. A command the
   SH2 posted to the sound CPU after that point was only seen at the next
   frame, up to 16.7 ms late.

   Independence Day depends on the 68000 answering within about 1.7 ms: on
   the intro FMV the SH2 posts "play sound 0Ah on slot 0" to its 68000
   program (sound RAM 400h), then 27 lines later programs slot 0 itself for
   the movie's audio stream (16-bit, looped, LEA = 52B0h, 22 kHz). On the
   hardware the 68000 has set up sound 0Ah by then and the SH2's settings
   win. In Kronos the 68000 ran the command on the next frame and overwrote
   slot 0 with sound 0Ah's 8-bit one-shot, which then played the 16-bit
   stream as noise for 0.72 s and stopped: no FMV audio, only crackles.

   The cycles are now fed line by line (YabauseEmulate), and every few lines
   the main thread waits until the sound thread has run what it was given
   (ScspSyncToLine). The 68000 thus stays within a few lines of the SH2. */
static volatile u64 scsp_pending_inc = 0;   /* cycles taken but not yet run */
static volatile int scsp_frame_wait = 0;    /* sound thread parked at frame end */

void* ScspAsynMainCpu( void * p ){

  const int samplecnt = 256; // 11289600/44100
  int frame = 0;
  u64 cycleRequest = 0;
  u64 m68k_inc = 0; //how much remaining samples should be played

  while (thread_running)
  {
    /* End of the frame in 68000 cycles. Read under g_scsp_set_cyc_mtx each
       time cycles are taken: the main thread sets the sample count of the
       frame before it hands out its first cycles. */
    int framecnt = (int)(scsp_frame_samples * samplecnt);
    while (g_scsp_lock)
    {
	    YabThreadUSleep(1000);
    }

    YabThreadLock(g_scsp_set_cyc_mtx);
    cycleRequest = newCycles;
    newCycles = 0;
    m68k_inc += cycleRequest;
    scsp_pending_inc = m68k_inc;
    framecnt = (int)(scsp_frame_samples * samplecnt);
    YabThreadUnLock(g_scsp_set_cyc_mtx);
    if (cycleRequest == 0){
      YabThreadCondWait(g_scsp_set_cyc_cond, g_scsp_set_cond_mtx);
      YabThreadLock(g_scsp_set_cyc_mtx);
      cycleRequest = newCycles;
      newCycles = 0;
      m68k_inc += cycleRequest;
      scsp_pending_inc = m68k_inc;
      framecnt = (int)(scsp_frame_samples * samplecnt);
      YabThreadUnLock(g_scsp_set_cyc_mtx);
    }

    // Sync 44100KHz
    while (m68k_inc >= samplecnt)
    {
      m68k_inc = m68k_inc - samplecnt;
      MM68KExec(samplecnt);
      new_scsp_exec((samplecnt << 1));
      fz_midi_clock_run(samplecnt, framecnt);
      scsp_pending_inc = m68k_inc;

      frame += samplecnt;
      if (frame >= framecnt)
      {
        frame = frame - framecnt;
        ScspInternalVars->scsptiming2 = 0;
        ScspInternalVars->scsptiming1 = scsplines;
        ScspExecAsync();
        scsp_frame_wait = 1;
        YabSemPost(g_scsp_ready);
        // YabThreadYield();
        YabSemWait(g_cpu_ready);
        m68k_inc = 0;
        scsp_pending_inc = 0;
        scsp_frame_wait = 0;
        break;
      }
    }
  }
  // YabThreadWake(YAB_THREAD_SCSP);
  return NULL;
}

/* Called by the main thread every few lines: returns once the sound thread
   has run the cycles it was given, give or take one 256-cycle chunk. */
void ScspSyncToLine(void)
{
  u32 guard = 0;

  if (!thread_running)
    return;
  while (!g_scsp_lock && !scsp_frame_wait)
  {
    u64 pending;
    YabThreadLock(g_scsp_set_cyc_mtx);
    pending = newCycles + scsp_pending_inc;
    YabThreadUnLock(g_scsp_set_cyc_mtx);
    if (pending < 256)
      break;
    /* safety net: never hang the main thread on the sound thread. In strict
       mode (input movies) leaving early would let the 68000 run alongside
       the SH-2 and break determinism: keep waiting. */
    if (++guard > 2000000 && !scsp_strict_sync)
      break;
    /* the sound thread may have gone to sleep just before the last
       ScspAddCycles() signal: wake it again rather than wait forever */
    YabThreadCondSignal(g_scsp_set_cyc_cond);
    YabThreadYield();
  }
}

void ScspAddCycles(u64 cycles)
{
    YabThreadLock(g_scsp_set_cyc_mtx);
    newCycles += cycles;
    YabThreadUnLock(g_scsp_set_cyc_mtx);
    YabThreadCondSignal(g_scsp_set_cyc_cond);
}

void ScspExecAsync() {
  u32 audiosize;

  compat_midi_clock();


  if (ScspInternalVars->scsptiming1 >= scsplines)
  {
     /* Samples actually produced during this frame (one per 256 68000
        cycles, see new_scsp_exec): 882 in PAL, 735 or 736 in NTSC. The
        frame length is no longer a fixed scspsoundlen, so the samples are
        copied into the ring buffer one by one, wrapping at its end, instead
        of rewinding scspsoundgenpos to 0 (which would now leave a gap of
        stale samples at the end of the buffer). */
     u32 len = (new_scsp_outbuf_pos > 0) ? (u32)new_scsp_outbuf_pos : 0;
     u32 i;

     ScspInternalVars->scsptiming1 -= scsplines;
     ScspInternalVars->scsptiming2 = 0;

     if (len > 900)
        len = 900;  /* size of new_scsp_outbuf_l/r */
     if (len > scspsoundbufsize)
        len = scspsoundbufsize;

     /* Video CD Card: add the MPEG audio decoded for this frame to the
        samples the SCSP just produced, before they enter the ring buffer. */
     MpegCardMixAudio(new_scsp_outbuf_l, new_scsp_outbuf_r, (int)len);

     if (scspsoundoutleft + len > scspsoundbufsize)
     {
        u32 overrun = (scspsoundoutleft + len) - scspsoundbufsize;
        SCSPLOG("WARNING: Sound buffer overrun, %lu samples\n",
           (long)overrun);
        scspsoundoutleft -= overrun;
     }

     {
        /* fast forward mute sends silence rather than nothing: a sound core
           that loops over its buffer (OpenAL) would replay stale audio */
        const s32 gain = (scsp_mute_on_turbo && YabauseGetTurbo()) ? 0 : scsp_out_gain;

        for (i = 0; i < len; i++)
        {
           u32 pos = (scspsoundgenpos + i) % scspsoundbufsize;
           scspchannel[0].data32[pos] = (u32)scsp_apply_gain(new_scsp_outbuf_l[i], gain);
           scspchannel[1].data32[pos] = (u32)scsp_apply_gain(new_scsp_outbuf_r[i], gain);
        }
     }
     new_scsp_outbuf_pos = 0;
     scspsoundgenpos = (scspsoundgenpos + len) % scspsoundbufsize;
     scspsoundoutleft += len;
  }

  while (scspsoundoutleft > 0 &&
     (audiosize = SNDCore->GetAudioSpace()) > 0)
  {
     s32 outstart = (s32)scspsoundgenpos - (s32)scspsoundoutleft;

     if (outstart < 0)
        outstart += scspsoundbufsize;
     if (audiosize > scspsoundoutleft)
        audiosize = scspsoundoutleft;
     if (audiosize > scspsoundbufsize - outstart)
        audiosize = scspsoundbufsize - outstart;

    if (scsp_mute_flags == 0) {
     SNDCore->UpdateAudio(&scspchannel[0].data32[outstart],
        &scspchannel[1].data32[outstart], audiosize);
    }
     scspsoundoutleft -= audiosize;

#if 0
     ScspConvert32uto16s(&scspchannel[0].data32[outstart],
        &scspchannel[1].data32[outstart],
        (s16 *)stereodata16, audiosize);
     DRV_AviSoundUpdate(stereodata16, audiosize);
#endif
}

#ifdef USE_SCSPMIDI
  // Process Midi ports
  while (scsp.midincnt < 4)
  {
     u8 data;
     int isdata;

     data = SNDCore->MidiIn(&isdata);
     if (!isdata)
        break;
     scsp_midi_in_send(data);
  }


  while (scsp.midoutcnt)
  {
     SNDCore->MidiOut(scsp_midi_out_read());
  }
#endif

}

//////////////////////////////////////////////////////////////////////////////

void
M68KWriteNotify (u32 address, u32 size)
{
  M68K->WriteNotify (address, size);
}

//////////////////////////////////////////////////////////////////////////////

void
M68KGetRegisters (m68kregs_struct *regs)
{
  int i;

  if (regs != NULL)
    {
      for (i = 0; i < 8; i++)
        {
          regs->D[i] = M68K->GetDReg (i);
          regs->A[i] = M68K->GetAReg (i);
        }

      regs->SR = M68K->GetSR ();
      regs->PC = M68K->GetPC ();
    }
}

//////////////////////////////////////////////////////////////////////////////

void
M68KSetRegisters (m68kregs_struct *regs)
{
  int i;

  if (regs != NULL)
    {
      for (i = 0; i < 8; i++)
        {
          M68K->SetDReg (i, regs->D[i]);
          M68K->SetAReg (i, regs->A[i]);
        }

      M68K->SetSR (regs->SR);
      M68K->SetPC (regs->PC);
    }
}

//////////////////////////////////////////////////////////////////////////////

void
ScspMuteAudio (int flags)
{
  scsp_mute_flags |= flags;
  if (SNDCore && scsp_mute_flags) {
    SNDCore->MuteAudio ();
  }
}

//////////////////////////////////////////////////////////////////////////////

void
ScspUnMuteAudio (int flags)
{
  scsp_mute_flags &= ~flags;
  if (SNDCore && (scsp_mute_flags == 0)) {
    SNDCore->UnMuteAudio ();
  }
}

//////////////////////////////////////////////////////////////////////////////

void
ScspSetVolume (int volume)
{
  if (volume < 0) volume = 0;
  if (volume > 400) volume = 400;
  scsp_volume = volume;
  ScspSetOutputGain (((s32)volume * SCSP_GAIN_UNITY) / 100);
}

//////////////////////////////////////////////////////////////////////////////

void
ScspSetOutputGain (s32 gain)
{
  if (gain < 0) gain = 0;
  if (gain > SCSP_GAIN_MAX) gain = SCSP_GAIN_MAX;
  scsp_out_gain = gain;
}

//////////////////////////////////////////////////////////////////////////////

void
ScspSetCddaVolume (int percent)
{
  if (percent < 0) percent = 0;
  if (percent > 100) percent = 100;
  scsp_cdda_gain = ((s32)percent * SCSP_GAIN_UNITY) / 100;
}

//////////////////////////////////////////////////////////////////////////////

void
ScspSetMuteOnTurbo (int enable)
{
  scsp_mute_on_turbo = enable ? 1 : 0;
}

//////////////////////////////////////////////////////////////////////////////

void
M68KSetBreakpointCallBack (void (*func)(u32))
{
  ScspInternalVars->BreakpointCallBack = func;
}

//////////////////////////////////////////////////////////////////////////////

int
M68KAddCodeBreakpoint (u32 addr)
{
  int i;

  if (ScspInternalVars->numcodebreakpoints < MAX_BREAKPOINTS)
    {
      // Make sure it isn't already on the list
      for (i = 0; i < ScspInternalVars->numcodebreakpoints; i++)
        {
          if (addr == ScspInternalVars->codebreakpoint[i].addr)
            return -1;
        }

      ScspInternalVars->codebreakpoint[i].addr = addr;
      ScspInternalVars->numcodebreakpoints++;
      m68kexecptr = M68KExecBP;

      return 0;
    }

  return -1;
}

//////////////////////////////////////////////////////////////////////////////

void
M68KSortCodeBreakpoints (void)
{
  int i, i2;
  u32 tmp;

  for (i = 0; i < (MAX_BREAKPOINTS - 1); i++)
    {
      for (i2 = i+1; i2 < MAX_BREAKPOINTS; i2++)
        {
          if (ScspInternalVars->codebreakpoint[i].addr == 0xFFFFFFFF &&
              ScspInternalVars->codebreakpoint[i2].addr != 0xFFFFFFFF)
            {
              tmp = ScspInternalVars->codebreakpoint[i].addr;
              ScspInternalVars->codebreakpoint[i].addr =
                ScspInternalVars->codebreakpoint[i2].addr;
              ScspInternalVars->codebreakpoint[i2].addr = tmp;
            }
        }
    }
}

//////////////////////////////////////////////////////////////////////////////

int
M68KDelCodeBreakpoint (u32 addr)
{
  int i;
  if (ScspInternalVars->numcodebreakpoints > 0)
    {
      for (i = 0; i < ScspInternalVars->numcodebreakpoints; i++)
        {
          if (ScspInternalVars->codebreakpoint[i].addr == addr)
            {
              ScspInternalVars->codebreakpoint[i].addr = 0xFFFFFFFF;
              M68KSortCodeBreakpoints ();
              ScspInternalVars->numcodebreakpoints--;
              if (ScspInternalVars->numcodebreakpoints == 0)
                m68kexecptr = M68K->Exec;
              return 0;
            }
        }
    }

  return -1;
}

//////////////////////////////////////////////////////////////////////////////

m68kcodebreakpoint_struct *
M68KGetBreakpointList ()
{
  return ScspInternalVars->codebreakpoint;
}

//////////////////////////////////////////////////////////////////////////////

void
M68KClearCodeBreakpoints ()
{
  int i;
  for (i = 0; i < MAX_BREAKPOINTS; i++)
    ScspInternalVars->codebreakpoint[i].addr = 0xFFFFFFFF;

  ScspInternalVars->numcodebreakpoints = 0;
}

//////////////////////////////////////////////////////////////////////////////

int SoundSaveState(void ** stream)
{
  int i;
#ifndef IMPROVED_SAVESTATES
  u32 temp;
#endif
  int offset;
  u8 nextphase;

  offset = MemStateWriteHeader (stream, "SCSP", 5);

  // Save 68k registers first
  MemStateWrite((void *)&IsM68KRunning, 1, 1, stream);
  MemStateWrite((void *)&savedcycles, sizeof(s32), 1, stream);

#ifdef IMPROVED_SAVESTATES

  M68K->SaveState(stream);
#else
  for (i = 0; i < 8; i++)
    {
      temp = M68K->GetDReg (i);
      MemStateWrite((void *)&temp, 4, 1, stream);
    }

  for (i = 0; i < 8; i++)
    {
      temp = M68K->GetAReg (i);
      MemStateWrite((void *)&temp, 4, 1, stream);
    }

  temp = M68K->GetSR ();
  MemStateWrite((void *)&temp, 4, 1, stream);
  temp = M68K->GetPC ();
  MemStateWrite((void *)&temp, 4, 1, stream);
#endif

  MemStateWrite((void *)&new_scsp_outbuf_pos, sizeof(int), 1, stream);
  MemStateWrite((void *)&new_scsp_outbuf_l, sizeof(s32), 900, stream);
  MemStateWrite((void *)&new_scsp_outbuf_r, sizeof(s32), 900, stream);

  MemStateWrite((void *)&new_scsp_cycles, sizeof(int), 1, stream);
  MemStateWrite((void *)new_scsp.sound_stack, sizeof(u16), 64, stream);
  MemStateWrite((void *)&new_scsp.sound_stack_pos, sizeof(u32), 1, stream);   /* version 5 */
  for (i = 0; i < 32; i++) {
    MemStateWrite((void *)&new_scsp.slots[i].regs.kx, sizeof(u8), 1, stream);
    MemStateWrite((void *)&new_scsp.slots[i].regs.kb, sizeof(u8),  1,stream);
    MemStateWrite((void *)&new_scsp.slots[i].regs.sbctl, sizeof(u8), 1, stream);
    MemStateWrite((void *)&new_scsp.slots[i].regs.ssctl, sizeof(u8), 1, stream);
    MemStateWrite((void *)&new_scsp.slots[i].regs.lpctl, sizeof(u8), 1, stream);
    MemStateWrite((void *)&new_scsp.slots[i].regs.pcm8b, sizeof(u8), 1, stream);
    MemStateWrite((void *)&new_scsp.slots[i].regs.sa, sizeof(u32), 1, stream);
    MemStateWrite((void *)&new_scsp.slots[i].regs.lsa, sizeof(u16), 1, stream);
    MemStateWrite((void *)&new_scsp.slots[i].regs.lea, sizeof(u16), 1, stream);
    MemStateWrite((void *)&new_scsp.slots[i].regs.d2r, sizeof(u8), 1, stream);
    MemStateWrite((void *)&new_scsp.slots[i].regs.d1r, sizeof(u8), 1, stream);
    MemStateWrite((void *)&new_scsp.slots[i].regs.hold, sizeof(u8), 1, stream);
    MemStateWrite((void *)&new_scsp.slots[i].regs.ar, sizeof(u8),  1,stream);
    MemStateWrite((void *)&new_scsp.slots[i].regs.unknown1, sizeof(u8), 1, stream);
    MemStateWrite((void *)&new_scsp.slots[i].regs.ls, sizeof(u8),  1,stream);
    MemStateWrite((void *)&new_scsp.slots[i].regs.krs, sizeof(u8), 1, stream);
    MemStateWrite((void *)&new_scsp.slots[i].regs.dl, sizeof(u8), 1, stream);
    MemStateWrite((void *)&new_scsp.slots[i].regs.rr, sizeof(u8), 1, stream);
    MemStateWrite((void *)&new_scsp.slots[i].regs.unknown2, sizeof(u8), 1, stream);
    MemStateWrite((void *)&new_scsp.slots[i].regs.si, sizeof(u8), 1, stream);
    MemStateWrite((void *)&new_scsp.slots[i].regs.sd, sizeof(u8), 1, stream);
    MemStateWrite((void *)&new_scsp.slots[i].regs.tl, sizeof(u16), 1, stream);
    MemStateWrite((void *)&new_scsp.slots[i].regs.mdl, sizeof(u8), 1, stream);
    MemStateWrite((void *)&new_scsp.slots[i].regs.mdxsl, sizeof(u8), 1, stream);
    MemStateWrite((void *)&new_scsp.slots[i].regs.mdysl, sizeof(u8), 1, stream);
    MemStateWrite((void *)&new_scsp.slots[i].regs.unknown3, sizeof(u8), 1, stream);
    MemStateWrite((void *)&new_scsp.slots[i].regs.oct, sizeof(u8), 1, stream);
    MemStateWrite((void *)&new_scsp.slots[i].regs.unknown4, sizeof(u8), 1, stream);
    MemStateWrite((void *)&new_scsp.slots[i].regs.fns, sizeof(u16), 1, stream);
    MemStateWrite((void *)&new_scsp.slots[i].regs.re, sizeof(u8), 1, stream);
    MemStateWrite((void *)&new_scsp.slots[i].regs.lfof, sizeof(u8), 1, stream);
    MemStateWrite((void *)&new_scsp.slots[i].regs.plfows, sizeof(u8), 1, stream);
    MemStateWrite((void *)&new_scsp.slots[i].regs.plfos, sizeof(u8), 1, stream);
    MemStateWrite((void *)&new_scsp.slots[i].regs.alfows, sizeof(u8), 1, stream);
    MemStateWrite((void *)&new_scsp.slots[i].regs.alfos, sizeof(u8), 1, stream);
    MemStateWrite((void *)&new_scsp.slots[i].regs.unknown5, sizeof(u8), 1, stream);
    MemStateWrite((void *)&new_scsp.slots[i].regs.isel,  sizeof(u8), 1, stream);
    MemStateWrite((void *)&new_scsp.slots[i].regs.imxl, sizeof(u8), 1, stream);
    MemStateWrite((void *)&new_scsp.slots[i].regs.disdl, sizeof(u8), 1, stream);
    MemStateWrite((void *)&new_scsp.slots[i].regs.dipan, sizeof(u8), 1, stream);
    MemStateWrite((void *)&new_scsp.slots[i].regs.efsdl, sizeof(u8), 1, stream);
    MemStateWrite((void *)&new_scsp.slots[i].regs.efpan, sizeof(u8), 1, stream);

    MemStateWrite((void *)&new_scsp.slots[i].state.wave, sizeof(u16), 1, stream);
    MemStateWrite((void *)&new_scsp.slots[i].state.backwards, sizeof(int), 1, stream);
    MemStateWrite((void *)&new_scsp.slots[i].state.envelope, sizeof(int), 1, stream);
    MemStateWrite((void *)&new_scsp.slots[i].state.output, sizeof(s16), 1, stream);
    MemStateWrite((void *)&new_scsp.slots[i].state.attenuation, sizeof(u16), 1, stream);
    MemStateWrite((void *)&new_scsp.slots[i].state.step_count, sizeof(int), 1, stream);
    MemStateWrite((void *)&new_scsp.slots[i].state.sample_counter, sizeof(u32), 1, stream);
    MemStateWrite((void *)&new_scsp.slots[i].state.envelope_steps_taken, sizeof(u32), 1, stream);
    MemStateWrite((void *)&new_scsp.slots[i].state.waveform_phase_value, sizeof(s32), 1, stream);
    MemStateWrite((void *)&new_scsp.slots[i].state.sample_offset, sizeof(s32), 1, stream);
    MemStateWrite((void *)&new_scsp.slots[i].state.address_pointer, sizeof(u32), 1, stream);
    MemStateWrite((void *)&new_scsp.slots[i].state.lfo_counter, sizeof(u32), 1, stream);
    MemStateWrite((void *)&new_scsp.slots[i].state.lfo_pos, sizeof(u32), 1, stream);
    MemStateWrite((void *)&new_scsp.slots[i].state.num, sizeof(int), 1, stream);
    MemStateWrite((void *)&new_scsp.slots[i].state.is_muted, sizeof(int), 1, stream);
    /* version 5 */
    MemStateWrite((void *)&new_scsp.slots[i].state.keyed, sizeof(int), 1, stream);
    MemStateWrite((void *)&new_scsp.slots[i].state.lfo_phase, sizeof(u32), 1, stream);

  }


  // Now for the SCSP registers
  MemStateWrite((void *)scsp_reg, sizeof(u8), 0x1000, stream);

  //Plfo
  MemStateWrite((void *)plfo.saw_table, 256, 1, stream);
  MemStateWrite((void *)plfo.square_table, 256, 1, stream);
  MemStateWrite((void *)plfo.tri_table, 256, 1, stream);
  MemStateWrite((void *)plfo.saw_table, 256, 1, stream);
  //Alfo
  MemStateWrite((void *)alfo.saw_table, 256, 1, stream);
  MemStateWrite((void *)alfo.square_table, 256, 1, stream);
  MemStateWrite((void *)alfo.tri_table, 256, 1, stream);
  MemStateWrite((void *)alfo.saw_table, 256, 1, stream);

  // Sound RAM is important
  MemStateWrite((void *)SoundRam, 0x80000, 1, stream);

  MemStateWrite((void *)cddabuf.data, CDDA_NUM_BUFFERS*2352, 1, stream);

  // Write slot internal variables
  for (i = 0; i < 32; i++)
    {
      s32 einc;

#ifdef IMPROVED_SAVESTATES
      MemStateWrite((void *)&scsp.slot[i].swe, sizeof(u8), 1, stream);
      MemStateWrite((void *)&scsp.slot[i].sdir, sizeof(u8), 1, stream);
      MemStateWrite((void *)&scsp.slot[i].pcm8b, sizeof(u8), 1, stream);
      MemStateWrite((void *)&scsp.slot[i].sbctl, sizeof(u8), 1, stream);
      MemStateWrite((void *)&scsp.slot[i].ssctl, sizeof(u8), 1, stream);
      MemStateWrite((void *)&scsp.slot[i].lpctl, sizeof(u8), 1, stream);
#endif
      MemStateWrite((void *)&scsp.slot[i].key, 1, 1, stream);
#ifdef IMPROVED_SAVESTATES
      MemStateWrite((void *)&scsp.slot[i].keyx, sizeof(u8), 1, stream);
#endif
      //buf8,16 get regenerated on state load

      MemStateWrite((void *)&scsp.slot[i].fcnt, 4, 1, stream);
#ifdef IMPROVED_SAVESTATES
      MemStateWrite((void *)&scsp.slot[i].finc, sizeof(u32), 1, stream);
      MemStateWrite((void *)&scsp.slot[i].finct, sizeof(u32), 1, stream);
#endif
      MemStateWrite((void *)&scsp.slot[i].ecnt, 4, 1, stream);

      if (scsp.slot[i].einc == &scsp.slot[i].einca)
        einc = 0;
      else if (scsp.slot[i].einc == &scsp.slot[i].eincd)
        einc = 1;
      else if (scsp.slot[i].einc == &scsp.slot[i].eincs)
        einc = 2;
      else if (scsp.slot[i].einc == &scsp.slot[i].eincr)
        einc = 3;
      else
        einc = 4;

      MemStateWrite((void *)&einc, 4, 1, stream);

      //einca,eincd,eincs,eincr

      MemStateWrite((void *)&scsp.slot[i].ecmp, 4, 1, stream);
      MemStateWrite((void *)&scsp.slot[i].ecurp, 4, 1, stream);
#ifdef IMPROVED_SAVESTATES
      MemStateWrite((void *)&scsp.slot[i].env, sizeof(s32), 1, stream);
#endif
      /* FIX : nextphase n'etait affecte que si enxt valait l'une des cinq
       * fonctions connues ; sinon on ecrivait un octet non initialise
       * (comportement indefini, etat non reproductible). */
      nextphase = 0;
      if (scsp.slot[i].enxt == scsp_env_null_next)
        nextphase = 0;
      else if (scsp.slot[i].enxt == scsp_release_next)
        nextphase = 1;
      else if (scsp.slot[i].enxt == scsp_sustain_next)
        nextphase = 2;
      else if (scsp.slot[i].enxt == scsp_decay_next)
        nextphase = 3;
      else if (scsp.slot[i].enxt == scsp_attack_next)
        nextphase = 4;
      MemStateWrite((void *)&nextphase, 1, 1, stream);

      MemStateWrite((void *)&scsp.slot[i].lfocnt, 4, 1, stream);
      MemStateWrite((void *)&scsp.slot[i].lfoinc, 4, 1, stream);
#ifdef IMPROVED_SAVESTATES
      MemStateWrite((void *)&scsp.slot[i].sa, sizeof(u32), 1, stream);
      MemStateWrite((void *)&scsp.slot[i].lsa, sizeof(u32), 1, stream);
      MemStateWrite((void *)&scsp.slot[i].lea , sizeof(u32), 1, stream);

      MemStateWrite((void *)&scsp.slot[i].tl, sizeof(s32), 1, stream);
      MemStateWrite((void *)&scsp.slot[i].sl, sizeof(s32), 1, stream);

      MemStateWrite((void *)&scsp.slot[i].ar, sizeof(s32), 1, stream);
      MemStateWrite((void *)&scsp.slot[i].dr, sizeof(s32), 1, stream);
      MemStateWrite((void *)&scsp.slot[i].sr, sizeof(s32), 1, stream);
      MemStateWrite((void *)&scsp.slot[i].rr, sizeof(s32), 1, stream);

      //arp
      //drp
      //srp
      //rrp

      MemStateWrite((void *)&scsp.slot[i].krs, sizeof(u32), 1, stream);

      //lfofmw
      //lfoemw

      MemStateWrite((void *)&scsp.slot[i].lfofms, sizeof(u8), 1, stream);
      MemStateWrite((void *)&scsp.slot[i].lfoems, sizeof(u8), 1, stream);
      MemStateWrite((void *)&scsp.slot[i].fsft, sizeof(u8), 1, stream);

      MemStateWrite((void *)&scsp.slot[i].mdl, sizeof(u8), 1, stream);
      MemStateWrite((void *)&scsp.slot[i].mdx, sizeof(u8), 1, stream);
      MemStateWrite((void *)&scsp.slot[i].mdy, sizeof(u8), 1, stream);

      MemStateWrite((void *)&scsp.slot[i].imxl, sizeof(u8), 1, stream);
      MemStateWrite((void *)&scsp.slot[i].disll, sizeof(u8), 1, stream);
      MemStateWrite((void *)&scsp.slot[i].dislr, sizeof(u8), 1, stream);
      MemStateWrite((void *)&scsp.slot[i].efsll, sizeof(u8), 1, stream);
      MemStateWrite((void *)&scsp.slot[i].efslr, sizeof(u8), 1, stream);

      MemStateWrite((void *)&scsp.slot[i].eghold, sizeof(u8), 1, stream);
      MemStateWrite((void *)&scsp.slot[i].lslnk, sizeof(u8), 1, stream);
#endif
    }

  // Write main internal variables
  MemStateWrite((void *)&scsp.mem4b, 4, 1, stream);
  MemStateWrite((void *)&scsp.mvol, 4, 1, stream);

  MemStateWrite((void *)&scsp.rbl, 4, 1, stream);
  MemStateWrite((void *)&scsp.rbp, 4, 1, stream);

  MemStateWrite((void *)&scsp.mslc, 4, 1, stream);
  MemStateWrite((void *)&scsp.dmea, 4, 1, stream);
  MemStateWrite((void *)&scsp.drga, 4, 1, stream);
  MemStateWrite((void *)&scsp.dmfl, 4, 1, stream);
  MemStateWrite((void *)&scsp.dmlen, 4, 1, stream);

  MemStateWrite((void *)scsp.midinbuf, 1, 4, stream);
  MemStateWrite((void *)scsp.midoutbuf, 1, 4, stream);
  MemStateWrite((void *)&scsp.midincnt, 1, 1, stream);
  MemStateWrite((void *)&scsp.midoutcnt, 1, 1, stream);
  MemStateWrite((void *)&scsp.midflag, 1, 1, stream);

  MemStateWrite((void *)&scsp.timacnt, 4, 1, stream);
  MemStateWrite((void *)&scsp.timasd, 4, 1, stream);
  MemStateWrite((void *)&scsp.timbcnt, 4, 1, stream);
  MemStateWrite((void *)&scsp.timbsd, 4, 1, stream);
  MemStateWrite((void *)&scsp.timccnt, 4, 1, stream);
  MemStateWrite((void *)&scsp.timcsd, 4, 1, stream);

  MemStateWrite((void *)&scsp.scieb, 4, 1, stream);
  MemStateWrite((void *)&scsp.scipd, 4, 1, stream);
  MemStateWrite((void *)&scsp.scilv0, 4, 1, stream);
  MemStateWrite((void *)&scsp.scilv1, 4, 1, stream);
  MemStateWrite((void *)&scsp.scilv2, 4, 1, stream);
  MemStateWrite((void *)&scsp.mcieb, 4, 1, stream);
  MemStateWrite((void *)&scsp.mcipd, 4, 1, stream);

  MemStateWrite((void *)scsp.stack, 4, 32 * 2, stream);

  MemStateWrite((void *)scsp_dsp.coef, sizeof(u16), 64, stream);
  MemStateWrite((void *)scsp_dsp.madrs, sizeof(u16), 32, stream);
  MemStateWrite((void *)scsp_dsp.mpro, sizeof(u64), 128, stream);
  MemStateWrite((void *)scsp_dsp.temp, sizeof(s32), 128, stream);
  MemStateWrite((void *)scsp_dsp.mems, sizeof(s32), 32, stream);
  MemStateWrite((void *)scsp_dsp.mixs, sizeof(s32), 16, stream);
  MemStateWrite((void *)scsp_dsp.efreg, sizeof(s16), 16, stream);
  MemStateWrite((void *)scsp_dsp.exts, sizeof(s16), 2, stream);
  MemStateWrite((void *)&scsp_dsp.mdec_ct, sizeof(u32), 1, stream);
  MemStateWrite((void *)&scsp_dsp.inputs, sizeof(s32), 1, stream);
  MemStateWrite((void *)&scsp_dsp.b, sizeof(s32), 1, stream);
  MemStateWrite((void *)&scsp_dsp.x, sizeof(s32), 1, stream);
  MemStateWrite((void *)&scsp_dsp.y, sizeof(s16), 1, stream);
  MemStateWrite((void *)&scsp_dsp.acc, sizeof(s32), 1, stream);
  MemStateWrite((void *)&scsp_dsp.shifted, sizeof(s32), 1, stream);
  MemStateWrite((void *)&scsp_dsp.y_reg, sizeof(s32), 1, stream);
  MemStateWrite((void *)&scsp_dsp.frc_reg, sizeof(u16), 1, stream);
  MemStateWrite((void *)&scsp_dsp.adrs_reg, sizeof(u16), 1, stream);
  MemStateWrite((void *)&scsp_dsp.mul_out, sizeof(s32), 1, stream);
  MemStateWrite((void *)&scsp_dsp.mrd_value, sizeof(u32), 1, stream);
  MemStateWrite((void *)&scsp_dsp.rbl, sizeof(int), 1, stream);
  MemStateWrite((void *)&scsp_dsp.rbp, sizeof(int), 1, stream);
  MemStateWrite((void *)&scsp_dsp.need_read, sizeof(int), 1, stream);
  MemStateWrite((void *)&scsp_dsp.io_addr, sizeof(u32), 1, stream);
  MemStateWrite((void *)&scsp_dsp.need_write, sizeof(int), 1, stream);
  MemStateWrite((void *)&scsp_dsp.write_data, sizeof(u16), 1, stream);
  MemStateWrite((void *)&scsp_dsp.updated, sizeof(int), 1, stream);
  MemStateWrite((void *)&scsp_dsp.last_step, sizeof(int), 1, stream);

  MemStateWrite((void *)&scsp_dsp.shift_reg, sizeof(u32), 1, stream);
  MemStateWrite((void *)&scsp_dsp.read_pending, sizeof(int), 1, stream);
  MemStateWrite((void *)&scsp_dsp.read_value, sizeof(u32), 1, stream);
  MemStateWrite((void *)&scsp_dsp.write_pending, sizeof(int), 1, stream);
  MemStateWrite((void *)&scsp_dsp.write_value, sizeof(u32), 1, stream);

  MemStateWrite((void *)&ScspInternalVars->scsptiming1, sizeof(u32), 1, stream);
  MemStateWrite((void *)&ScspInternalVars->scsptiming2, sizeof(u32), 1, stream);

  MemStateWrite((void *)&cdda_next_in, sizeof(u32), 1, stream);
  MemStateWrite((void *)&cdda_out_left, sizeof(u32), 1, stream);
  MemStateWrite((void *)&scsp_mute_flags, sizeof(u32), 1, stream);
  MemStateWrite((void *)&scspsoundlen, sizeof(u32), 1, stream);
  MemStateWrite((void *)&scsplines, sizeof(u32), 1, stream);

  /* version 5 */
  MemStateWrite((void *)&scsp_noise_lfsr, sizeof(u32), 1, stream);

  g_scsp_lock = 0;

  return MemStateFinishHeader (stream, offset);
}

//////////////////////////////////////////////////////////////////////////////

int SoundLoadState (const void * stream, int version, int size)
{
  int i, i2;
  u32 temp;
  u8 nextphase;
  IOCheck_struct check = { 0, 0 };

  u8 newM68state;
  // Read 68k registers first
  MemStateRead((void *)&newM68state, 1, 1, stream);
  MemStateRead((void *)&savedcycles, sizeof(s32), 1, stream);
if (IsM68KRunning != newM68state) {
  if (newM68state) M68KStart();
  else M68KStop();
}
#ifdef IMPROVED_SAVESTATES
  if (version >= 4){
    M68K->LoadState(stream);
  }
#else
  for (i = 0; i < 8; i++)
    {
      MemStateRead((void *)&temp, 4, 1, stream);
      M68K->SetDReg (i, temp);
    }

  for (i = 0; i < 8; i++)
    {
      MemStateRead((void *)&temp, 4, 1, stream);
      M68K->SetAReg (i, temp);
    }

  MemStateRead((void *)&temp, 4, 1, stream);
  M68K->SetSR (temp);
  MemStateRead((void *)&temp, 4, 1, stream);
  M68K->SetPC (temp);
#endif
  if (version >= 4){
    MemStateRead((void *)&new_scsp_outbuf_pos, sizeof(int), 1, stream );
    MemStateRead((void *)&new_scsp_outbuf_l, 900*sizeof(s32), 1, stream );
    MemStateRead((void *)&new_scsp_outbuf_r, 900*sizeof(s32), 1, stream );
  }

  MemStateRead((void *)&new_scsp_cycles, 1, sizeof(u32), stream);
  MemStateRead((void *)new_scsp.sound_stack, 64, sizeof(u16), stream);
  if (version >= 5)
    {
      MemStateRead((void *)&new_scsp.sound_stack_pos, sizeof(u32), 1, stream);
      new_scsp.sound_stack_pos &= 0x3f;
    }
  else
    /* position de l'anneau SOUS non sauvegardee avant la version 5 : repart
       alignee sur le pas 0 */
    new_scsp.sound_stack_pos = 0;
  for (i = 0; i < 32; i++) {
    MemStateRead((void *)&new_scsp.slots[i].regs.kx, sizeof(u8), 1, stream);
    MemStateRead((void *)&new_scsp.slots[i].regs.kb, sizeof(u8),  1,stream);
    MemStateRead((void *)&new_scsp.slots[i].regs.sbctl, sizeof(u8), 1, stream);
    MemStateRead((void *)&new_scsp.slots[i].regs.ssctl, sizeof(u8), 1, stream);
    MemStateRead((void *)&new_scsp.slots[i].regs.lpctl, sizeof(u8), 1, stream);
    MemStateRead((void *)&new_scsp.slots[i].regs.pcm8b, sizeof(u8), 1, stream);
    MemStateRead((void *)&new_scsp.slots[i].regs.sa, sizeof(u32), 1, stream);
    MemStateRead((void *)&new_scsp.slots[i].regs.lsa, sizeof(u16), 1, stream);
    MemStateRead((void *)&new_scsp.slots[i].regs.lea, sizeof(u16), 1, stream);
    MemStateRead((void *)&new_scsp.slots[i].regs.d2r, sizeof(u8), 1, stream);
    MemStateRead((void *)&new_scsp.slots[i].regs.d1r, sizeof(u8), 1, stream);
    MemStateRead((void *)&new_scsp.slots[i].regs.hold, sizeof(u8), 1, stream);
    MemStateRead((void *)&new_scsp.slots[i].regs.ar, sizeof(u8),  1,stream);
    MemStateRead((void *)&new_scsp.slots[i].regs.unknown1, sizeof(u8), 1, stream);
    MemStateRead((void *)&new_scsp.slots[i].regs.ls, sizeof(u8),  1,stream);
    MemStateRead((void *)&new_scsp.slots[i].regs.krs, sizeof(u8), 1, stream);
    MemStateRead((void *)&new_scsp.slots[i].regs.dl, sizeof(u8), 1, stream);
    MemStateRead((void *)&new_scsp.slots[i].regs.rr, sizeof(u8), 1, stream);
    MemStateRead((void *)&new_scsp.slots[i].regs.unknown2, sizeof(u8), 1, stream);
    MemStateRead((void *)&new_scsp.slots[i].regs.si, sizeof(u8), 1, stream);
    MemStateRead((void *)&new_scsp.slots[i].regs.sd, sizeof(u8), 1, stream);
    MemStateRead((void *)&new_scsp.slots[i].regs.tl, sizeof(u16), 1, stream);
    MemStateRead((void *)&new_scsp.slots[i].regs.mdl, sizeof(u8), 1, stream);
    MemStateRead((void *)&new_scsp.slots[i].regs.mdxsl, sizeof(u8), 1, stream);
    MemStateRead((void *)&new_scsp.slots[i].regs.mdysl, sizeof(u8), 1, stream);
    MemStateRead((void *)&new_scsp.slots[i].regs.unknown3, sizeof(u8), 1, stream);
    MemStateRead((void *)&new_scsp.slots[i].regs.oct, sizeof(u8), 1, stream);
    MemStateRead((void *)&new_scsp.slots[i].regs.unknown4, sizeof(u8), 1, stream);
    MemStateRead((void *)&new_scsp.slots[i].regs.fns, sizeof(u16), 1, stream);
    MemStateRead((void *)&new_scsp.slots[i].regs.re, sizeof(u8), 1, stream);
    MemStateRead((void *)&new_scsp.slots[i].regs.lfof, sizeof(u8), 1, stream);
    MemStateRead((void *)&new_scsp.slots[i].regs.plfows, sizeof(u8), 1, stream);
    MemStateRead((void *)&new_scsp.slots[i].regs.plfos, sizeof(u8), 1, stream);
    MemStateRead((void *)&new_scsp.slots[i].regs.alfows, sizeof(u8), 1, stream);
    MemStateRead((void *)&new_scsp.slots[i].regs.alfos, sizeof(u8), 1, stream);
    MemStateRead((void *)&new_scsp.slots[i].regs.unknown5, sizeof(u8), 1, stream);
    MemStateRead((void *)&new_scsp.slots[i].regs.isel,  sizeof(u8), 1, stream);
    MemStateRead((void *)&new_scsp.slots[i].regs.imxl, sizeof(u8), 1, stream);
    MemStateRead((void *)&new_scsp.slots[i].regs.disdl, sizeof(u8), 1, stream);
    MemStateRead((void *)&new_scsp.slots[i].regs.dipan, sizeof(u8), 1, stream);
    MemStateRead((void *)&new_scsp.slots[i].regs.efsdl, sizeof(u8), 1, stream);
    MemStateRead((void *)&new_scsp.slots[i].regs.efpan, sizeof(u8), 1, stream);

    MemStateRead((void *)&new_scsp.slots[i].state.wave, sizeof(u16), 1, stream);
    MemStateRead((void *)&new_scsp.slots[i].state.backwards, sizeof(int), 1, stream);
    MemStateRead((void *)&new_scsp.slots[i].state.envelope, sizeof(int), 1, stream);
    MemStateRead((void *)&new_scsp.slots[i].state.output, sizeof(s16), 1, stream);
    MemStateRead((void *)&new_scsp.slots[i].state.attenuation, sizeof(u16), 1, stream);
    MemStateRead((void *)&new_scsp.slots[i].state.step_count, sizeof(int), 1, stream);
    MemStateRead((void *)&new_scsp.slots[i].state.sample_counter, sizeof(u32), 1, stream);
    MemStateRead((void *)&new_scsp.slots[i].state.envelope_steps_taken, sizeof(u32), 1, stream);
    MemStateRead((void *)&new_scsp.slots[i].state.waveform_phase_value, sizeof(s32), 1, stream);
    MemStateRead((void *)&new_scsp.slots[i].state.sample_offset, sizeof(s32), 1, stream);
    MemStateRead((void *)&new_scsp.slots[i].state.address_pointer, sizeof(u32), 1, stream);
    MemStateRead((void *)&new_scsp.slots[i].state.lfo_counter, sizeof(u32), 1, stream);
    MemStateRead((void *)&new_scsp.slots[i].state.lfo_pos, sizeof(u32), 1, stream);
    MemStateRead((void *)&new_scsp.slots[i].state.num, sizeof(u32), 1, stream);
    MemStateRead((void *)&new_scsp.slots[i].state.is_muted, sizeof(u32), 1, stream);
    if (version >= 5)
      {
        MemStateRead((void *)&new_scsp.slots[i].state.keyed, sizeof(int), 1, stream);
        MemStateRead((void *)&new_scsp.slots[i].state.lfo_phase, sizeof(u32), 1, stream);
        new_scsp.slots[i].state.lfo_phase &= 0xff;
      }
    else
      {
        /* not in states before version 5: a slot that is still sounding is
           keyed on (a finished one-shot whose KYONB is still 1 is not: the
           next KYONEX restarts it) */
        new_scsp.slots[i].state.keyed = (new_scsp.slots[i].state.envelope != RELEASE);
        new_scsp.slots[i].state.lfo_phase = new_scsp.slots[i].state.lfo_pos & 0xff;
      }

  }


  // Now for the SCSP registers
  MemStateRead((void *)scsp_reg, 0x1000, 1, stream);

  if (version >= 4) {
    //Plfo
    MemStateRead((void *)plfo.saw_table, 256, 1, stream);
    MemStateRead((void *)plfo.square_table, 256, 1, stream);
    MemStateRead((void *)plfo.tri_table, 256, 1, stream);
    MemStateRead((void *)plfo.saw_table, 256, 1, stream);
    //Alfo
    MemStateRead((void *)alfo.saw_table, 256, 1, stream);
    MemStateRead((void *)alfo.square_table, 256, 1, stream);
    MemStateRead((void *)alfo.tri_table, 256, 1, stream);
    MemStateRead((void *)alfo.saw_table, 256, 1, stream);
  }

  // Lastly, sound ram
  MemStateRead((void *)SoundRam, 0x80000, 1, stream);

  MemStateRead((void *)cddabuf.data, CDDA_NUM_BUFFERS*2352, 1, stream);

  if (version > 1)
    {
      // Internal variables need to be regenerated
      for(i = 0; i < 32; i++)
        {
          for (i2 = 0; i2 < 0x20; i2 += 2){
            //scsp_slot_set_w (i, 0x1E - i2, scsp_slot_get_w (i, 0x1E - i2));
            u32 addr = (i << 5) + 0x1E - i2;
            u16 val = *(u16 *)&scsp_isr[addr ^ 2];
            /* KYONEX (word 0 bit 12) is an action, not a setting: the
               shadow keeps it as last written, and replaying it ran a
               KEY_ON/OFF of all 32 slots at load time (finished one-shots
               with KYONB = 1 played again). */
            if ((addr & 0x1F) == 0)
              val &= ~0x1000;
            scsp_w_w(NULL, NULL, addr, val);
          }
        }

      scsp_set_w (0x402, scsp_get_w (0x402));

      // Read slot internal variables
      for (i = 0; i < 32; i++)
        {
          s32 einc;
#ifdef IMPROVED_SAVESTATES
          MemStateRead((void *)&scsp.slot[i].swe, sizeof(u8), 1, stream);
          MemStateRead((void *)&scsp.slot[i].sdir, sizeof(u8), 1, stream);
          MemStateRead((void *)&scsp.slot[i].pcm8b, sizeof(u8), 1, stream);

          MemStateRead((void *)&scsp.slot[i].sbctl, sizeof(u8), 1, stream);
          MemStateRead((void *)&scsp.slot[i].ssctl, sizeof(u8), 1, stream);
          MemStateRead((void *)&scsp.slot[i].lpctl, sizeof(u8), 1, stream);
#endif
          MemStateRead((void *)&scsp.slot[i].key, 1, 1, stream);
#ifdef IMPROVED_SAVESTATES
          MemStateRead((void *)&scsp.slot[i].keyx, sizeof(u8), 1, stream);
#endif
          //buf8,16 regenerated at end

          MemStateRead((void *)&scsp.slot[i].fcnt, 4, 1, stream);
#ifdef IMPROVED_SAVESTATES
          MemStateRead((void *)&scsp.slot[i].finc, sizeof(u32), 1, stream);
          MemStateRead((void *)&scsp.slot[i].finct, sizeof(u32), 1, stream);
#endif
          MemStateRead((void *)&scsp.slot[i].ecnt, 4, 1, stream);

          MemStateRead((void *)&einc, 4, 1, stream);
          switch (einc)
            {
            case 0:
              scsp.slot[i].einc = &scsp.slot[i].einca;
              break;
            case 1:
              scsp.slot[i].einc = &scsp.slot[i].eincd;
              break;
            case 2:
              scsp.slot[i].einc = &scsp.slot[i].eincs;
              break;
            case 3:
              scsp.slot[i].einc = &scsp.slot[i].eincr;
              break;
            default:
              scsp.slot[i].einc = NULL;
              break;
            }

          //einca,eincd,eincs,eincr

          MemStateRead((void *)&scsp.slot[i].ecmp, 4, 1, stream);
          MemStateRead((void *)&scsp.slot[i].ecurp, 4, 1, stream);
#ifdef IMPROVED_SAVESTATES
          MemStateRead((void *)&scsp.slot[i].env, sizeof(s32), 1, stream);
#endif
          MemStateRead((void *)&nextphase, 1, 1, stream);
          switch (nextphase)
            {
            case 0:
              scsp.slot[i].enxt = scsp_env_null_next;
              break;
            case 1:
              scsp.slot[i].enxt = scsp_release_next;
              break;
            case 2:
              scsp.slot[i].enxt = scsp_sustain_next;
              break;
            case 3:
              scsp.slot[i].enxt = scsp_decay_next;
              break;
            case 4:
              scsp.slot[i].enxt = scsp_attack_next;
              break;
            default: break;
            }

          MemStateRead((void *)&scsp.slot[i].lfocnt, 4, 1, stream);
          MemStateRead((void *)&scsp.slot[i].lfoinc, 4, 1, stream);

#ifdef IMPROVED_SAVESTATES
          MemStateRead((void *)&scsp.slot[i].sa, sizeof(u32), 1, stream);
          MemStateRead((void *)&scsp.slot[i].lsa, sizeof(u32), 1, stream);
          MemStateRead((void *)&scsp.slot[i].lea, sizeof(u32), 1, stream);

          MemStateRead((void *)&scsp.slot[i].tl, sizeof(s32), 1, stream);
          MemStateRead((void *)&scsp.slot[i].sl, sizeof(s32), 1, stream);

          MemStateRead((void *)&scsp.slot[i].ar, sizeof(s32), 1, stream);
          MemStateRead((void *)&scsp.slot[i].dr, sizeof(s32), 1, stream);
          MemStateRead((void *)&scsp.slot[i].sr, sizeof(s32), 1, stream);
          MemStateRead((void *)&scsp.slot[i].rr, sizeof(s32), 1, stream);

          //arp
          //drp
          //srp
          //rrp

          MemStateRead((void *)&scsp.slot[i].krs, sizeof(u32), 1, stream);

          //lfofmw
          //lfoemw

          MemStateRead((void *)&scsp.slot[i].lfofms, sizeof(u8), 1, stream);
          MemStateRead((void *)&scsp.slot[i].lfoems, sizeof(u8), 1, stream);
          MemStateRead((void *)&scsp.slot[i].fsft, sizeof(u8), 1, stream);

          MemStateRead((void *)&scsp.slot[i].mdl, sizeof(u8), 1, stream);
          MemStateRead((void *)&scsp.slot[i].mdx, sizeof(u8), 1, stream);
          MemStateRead((void *)&scsp.slot[i].mdy, sizeof(u8), 1, stream);

          MemStateRead((void *)&scsp.slot[i].imxl, sizeof(u8), 1, stream);
          MemStateRead((void *)&scsp.slot[i].disll, sizeof(u8), 1, stream);
          MemStateRead((void *)&scsp.slot[i].dislr, sizeof(u8), 1, stream);
          MemStateRead((void *)&scsp.slot[i].efsll, sizeof(u8), 1, stream);
          MemStateRead((void *)&scsp.slot[i].efslr, sizeof(u8), 1, stream);

          MemStateRead((void *)&scsp.slot[i].eghold, sizeof(u8), 1, stream);
          MemStateRead((void *)&scsp.slot[i].lslnk, sizeof(u8), 1, stream);
#endif

          // depends on pcm8b, sa, lea being loaded first
          // Rebuild the buf8/buf16 variables
          if (scsp.slot[i].pcm8b)
            {
              scsp.slot[i].buf8 = (s8*)&(scsp.scsp_ram[scsp.slot[i].sa]);
              if ((scsp.slot[i].sa + (scsp.slot[i].lea >> SCSP_FREQ_LB)) >
                  SCSP_RAM_MASK)
                scsp.slot[i].lea = (SCSP_RAM_MASK - scsp.slot[i].sa) <<
                                   SCSP_FREQ_LB;
            }
          else
            {
              scsp.slot[i].buf16 = (s16*)&(scsp.scsp_ram[scsp.slot[i].sa & ~1]);
              if ((scsp.slot[i].sa + (scsp.slot[i].lea >> (SCSP_FREQ_LB - 1))) >
                  SCSP_RAM_MASK)
                scsp.slot[i].lea = (SCSP_RAM_MASK - scsp.slot[i].sa) <<
                                   (SCSP_FREQ_LB - 1);
            }
        }

      // Read main internal variables
      MemStateRead((void *)&scsp.mem4b, 4, 1, stream);
      MemStateRead((void *)&scsp.mvol, 4, 1, stream);

      MemStateRead((void *)&scsp.rbl, 4, 1, stream);
      MemStateRead((void *)&scsp.rbp, 4, 1, stream);

      MemStateRead((void *)&scsp.mslc, 4, 1, stream);

      MemStateRead((void *)&scsp.dmea, 4, 1, stream);
      MemStateRead((void *)&scsp.drga, 4, 1, stream);
      MemStateRead((void *)&scsp.dmfl, 4, 1, stream);
      MemStateRead((void *)&scsp.dmlen, 4, 1, stream);

      MemStateRead((void *)scsp.midinbuf, 1, 4, stream);
      MemStateRead((void *)scsp.midoutbuf, 1, 4, stream);
      MemStateRead((void *)&scsp.midincnt, 1, 1, stream);
      MemStateRead((void *)&scsp.midoutcnt, 1, 1, stream);
      MemStateRead((void *)&scsp.midflag, 1, 1, stream);

      MemStateRead((void *)&scsp.timacnt, 4, 1, stream);
      MemStateRead((void *)&scsp.timasd, 4, 1, stream);
      MemStateRead((void *)&scsp.timbcnt, 4, 1, stream);
      MemStateRead((void *)&scsp.timbsd, 4, 1, stream);
      MemStateRead((void *)&scsp.timccnt, 4, 1, stream);
      MemStateRead((void *)&scsp.timcsd, 4, 1, stream);

      MemStateRead((void *)&scsp.scieb, 4, 1, stream);
      MemStateRead((void *)&scsp.scipd, 4, 1, stream);
      MemStateRead((void *)&scsp.scilv0, 4, 1, stream);
      MemStateRead((void *)&scsp.scilv1, 4, 1, stream);
      MemStateRead((void *)&scsp.scilv2, 4, 1, stream);
      MemStateRead((void *)&scsp.mcieb, 4, 1, stream);
      MemStateRead((void *)&scsp.mcipd, 4, 1, stream);

      MemStateRead((void *)scsp.stack, 4, 32 * 2, stream);

    }

    MemStateRead((void *)scsp_dsp.coef, sizeof(u16), 64, stream);
    MemStateRead((void *)scsp_dsp.madrs, sizeof(u16), 32, stream);
    MemStateRead((void *)scsp_dsp.mpro, sizeof(u64), 128, stream);
    MemStateRead((void *)scsp_dsp.temp, sizeof(s32), 128, stream);
    MemStateRead((void *)scsp_dsp.mems, sizeof(s32), 32, stream);
    MemStateRead((void *)scsp_dsp.mixs, sizeof(s32), 16, stream);
    MemStateRead((void *)scsp_dsp.efreg, sizeof(s16), 16, stream);
    MemStateRead((void *)scsp_dsp.exts, sizeof(s16), 2, stream);
    MemStateRead((void *)&scsp_dsp.mdec_ct, sizeof(u32), 1, stream);
    MemStateRead((void *)&scsp_dsp.inputs, sizeof(s32), 1, stream);
    MemStateRead((void *)&scsp_dsp.b, sizeof(s32), 1, stream);
    MemStateRead((void *)&scsp_dsp.x, sizeof(s32), 1, stream);
    MemStateRead((void *)&scsp_dsp.y, sizeof(s16), 1, stream);
    MemStateRead((void *)&scsp_dsp.acc, sizeof(s32), 1, stream);
    MemStateRead((void *)&scsp_dsp.shifted, sizeof(s32), 1, stream);
    MemStateRead((void *)&scsp_dsp.y_reg, sizeof(s32), 1, stream);
    MemStateRead((void *)&scsp_dsp.frc_reg, sizeof(u16), 1, stream);
    MemStateRead((void *)&scsp_dsp.adrs_reg, sizeof(u16), 1, stream);
    MemStateRead((void *)&scsp_dsp.mul_out, sizeof(s32), 1, stream);
    MemStateRead((void *)&scsp_dsp.mrd_value, sizeof(u32), 1, stream);
    MemStateRead((void *)&scsp_dsp.rbl, sizeof(int), 1, stream);
    MemStateRead((void *)&scsp_dsp.rbp, sizeof(int), 1, stream);
    MemStateRead((void *)&scsp_dsp.need_read, sizeof(int), 1, stream);
    MemStateRead((void *)&scsp_dsp.io_addr, sizeof(u32), 1, stream);
    MemStateRead((void *)&scsp_dsp.need_write, sizeof(int), 1, stream);
    MemStateRead((void *)&scsp_dsp.write_data, sizeof(u16), 1, stream);
    MemStateRead((void *)&scsp_dsp.updated, sizeof(int), 1, stream);
    MemStateRead((void *)&scsp_dsp.last_step, sizeof(int), 1, stream);

    if (version >= 4) {
      MemStateRead((void *)&scsp_dsp.shift_reg, sizeof(u32), 1, stream);
      MemStateRead((void *)&scsp_dsp.read_pending, sizeof(int), 1, stream);
      MemStateRead((void *)&scsp_dsp.read_value, sizeof(u32), 1, stream);
      MemStateRead((void *)&scsp_dsp.write_pending, sizeof(int), 1, stream);
      MemStateRead((void *)&scsp_dsp.write_value, sizeof(u32), 1, stream);
    }

    MemStateRead((void *)&ScspInternalVars->scsptiming1, sizeof(u32), 1, stream);
    MemStateRead((void *)&ScspInternalVars->scsptiming2, sizeof(u32), 1, stream);

    if (version >= 3) {
      MemStateRead((void *)&cdda_next_in, sizeof(u32), 1, stream);
      MemStateRead((void *)&cdda_out_left, sizeof(u32), 1, stream);
      /* the read position is not saved (state format unchanged): it is
         where the unplayed audio starts, cdda_out_left bytes before the
         write position */
      if (cdda_next_in >= sizeof(cddabuf.data))
         cdda_next_in = 0;
      if (cdda_out_left > sizeof(cddabuf.data))
         cdda_out_left = sizeof(cddabuf.data);
      cdda_out_left &= ~3u;
      cdda_rd_pos = (cdda_next_in + sizeof(cddabuf.data) - cdda_out_left) % sizeof(cddabuf.data);
      /* The mute flags belong to the running session (pause, mute button,
         focus), not to the saved machine: read to keep the state format,
         then ignored. */
      {
        u32 saved_mute_flags;
        MemStateRead((void *)&saved_mute_flags, sizeof(u32), 1, stream);
      }
      MemStateRead((void *)&scspsoundlen, sizeof(u32), 1, stream);
      MemStateRead((void *)&scsplines, sizeof(u32), 1, stream);
    }

  if (version >= 5)
    MemStateRead((void *)&scsp_noise_lfsr, sizeof(u32), 1, stream);
  else
    scsp_ccr_shadow_rebuild();   /* shadow saved at the wrong index before */

  return size;
}

//////////////////////////////////////////////////////////////////////////////

static char *
AddSoundLFO (char *outstring, const char *string, u16 level, u16 waveform)
{
  if (level > 0)
    {
      switch (waveform)
        {
        case 0:
          AddString(outstring, "%s Sawtooth\r\n", string);
          break;
        case 1:
          AddString(outstring, "%s Square\r\n", string);
          break;
        case 2:
          AddString(outstring, "%s Triangle\r\n", string);
          break;
        case 3:
          AddString(outstring, "%s Noise\r\n", string);
          break;
        }
    }

  return outstring;
}

//////////////////////////////////////////////////////////////////////////////

static char *
AddSoundPan (char *outstring, u16 pan)
{
  if (pan == 0x0F)
    {
      AddString(outstring, "Left = -MAX dB, Right = -0 dB\r\n");
    }
  else if (pan == 0x1F)
    {
      AddString(outstring, "Left = -0 dB, Right = -MAX dB\r\n");
    }
  else if (pan & 0x10)
    {
      // Same decoding as get_panning(): bit 4 picks the attenuated side and
      // bits 0-3 the amount (3 dB per step). The right side used to be shown
      // as (pan >> 4) * 3, i.e. 0 or 3 dB whatever the real value.
      AddString(outstring, "Left = -0 dB, Right = -%d dB\r\n", (pan & 0xF) * 3);
    }
  else
    {
      AddString(outstring, "Left = -%d dB, Right = -0 dB\r\n", (pan & 0xF) * 3);
    }

  return outstring;
}

//////////////////////////////////////////////////////////////////////////////

static char *
AddSoundLevel (char *outstring, u16 level)
{
  if (level == 0)
    {
      AddString(outstring, "-MAX dB\r\n");
    }
  else
    {
      AddString(outstring, "-%d dB\r\n", (7-level) *  6);
    }

  return outstring;
}

//////////////////////////////////////////////////////////////////////////////

// The slot registers are decoded into new_scsp only: scsp_w_b/scsp_w_w no
// longer call scsp_slot_set_b/w, so the legacy scsp.slot[] copy that the debug
// functions below read (stats, slot preview, WAV export) was never updated and
// showed zeros or stale values. Rebuild it here from the raw register image,
// which is always current, replaying the registers in the same order as the
// savestate loader so derived values (rates, increments...) come out right.
static void
ScspSlotDebugSync (u8 slotnum)
{
  slot_t *slot = &(scsp.slot[slotnum]);
  u32 base = (u32)slotnum << 5;
  int off;

  for (off = 0x1E; off >= 0; off -= 2)
    {
      u16 d = *(u16 *)&scsp_isr[(base + off) ^ 2];

      // KYONEX would run key on/off for every legacy slot, which is not wanted
      if (off == 0)
        d &= ~0x1000;

      scsp_slot_set_w (slotnum, base + off, d);
    }

  // Point the slot at its samples (what scsp_slot_keyon() does, without the
  // phase update that scsp_slot_update_keyon() also performs)
  if (slot->pcm8b)
    {
      slot->buf8 = (s8*)&(scsp.scsp_ram[slot->sa]);
      if ((slot->sa + (slot->lea >> SCSP_FREQ_LB)) > SCSP_RAM_MASK)
        slot->lea = (SCSP_RAM_MASK - slot->sa) << SCSP_FREQ_LB;
    }
  else
    {
      slot->buf16 = (s16*)&(scsp.scsp_ram[slot->sa & ~1]);
      if ((slot->sa + (slot->lea >> (SCSP_FREQ_LB - 1))) > SCSP_RAM_MASK)
        slot->lea = (SCSP_RAM_MASK - slot->sa) << (SCSP_FREQ_LB - 1);
    }
}

//////////////////////////////////////////////////////////////////////////////

void
ScspSlotDebugStats (u8 slotnum, char *outstring)
{
  u32 slotoffset = slotnum * 0x20;

  ScspSlotDebugSync (slotnum);

  AddString (outstring, "Sound Source = ");
  switch (scsp.slot[slotnum].ssctl)
    {
    case 0:
      AddString (outstring, "External DRAM data\r\n");
      break;
    case 1:
      AddString (outstring, "Internal(Noise)\r\n");
      break;
    case 2:
      AddString (outstring, "Internal(0's)\r\n");
      break;
    default:
      AddString (outstring, "Invalid setting\r\n");
      break;
    }

  AddString (outstring, "Source bit = ");
  switch(scsp.slot[slotnum].sbctl)
    {
    case 0:
      AddString (outstring, "No bit reversal\r\n");
      break;
    case 1:
      AddString (outstring, "Reverse other bits\r\n");
      break;
    case 2:
      AddString (outstring, "Reverse sign bit\r\n");
      break;
    case 3:
      AddString (outstring, "Reverse sign and other bits\r\n");
      break;
    }

  // Loop Control
  AddString (outstring, "Loop Mode = ");
  switch (scsp.slot[slotnum].lpctl)
    {
    case 0:
      AddString (outstring, "Off\r\n");
      break;
    case 1:
      AddString (outstring, "Normal\r\n");
      break;
    case 2:
      AddString (outstring, "Reverse\r\n");
      break;
    case 3:
      AddString (outstring, "Alternating\r\n");
      break;
    }

  // PCM8B
  // NOTE: Need curly braces here, as AddString is a macro.
  if (scsp.slot[slotnum].pcm8b)
    {
      AddString (outstring, "8-bit samples\r\n");
    }
  else
    {
      AddString (outstring, "16-bit samples\r\n");
    }

  AddString (outstring, "Start Address = %05lX\r\n", (unsigned long)scsp.slot[slotnum].sa);
  AddString (outstring, "Loop Start Address = %04lX\r\n", (unsigned long)scsp.slot[slotnum].lsa >> SCSP_FREQ_LB);
  AddString (outstring, "Loop End Address = %04lX\r\n", (unsigned long)scsp.slot[slotnum].lea >> SCSP_FREQ_LB);
  AddString (outstring, "Decay 1 Rate = %ld\r\n", (unsigned long)scsp.slot[slotnum].dr);
  AddString (outstring, "Decay 2 Rate = %ld\r\n", (unsigned long)scsp.slot[slotnum].sr);
  if (scsp.slot[slotnum].eghold)
    AddString (outstring, "EG Hold Enabled\r\n");
  AddString (outstring, "Attack Rate = %ld\r\n", (unsigned long)scsp.slot[slotnum].ar);

  if (scsp.slot[slotnum].lslnk)
    AddString (outstring, "Loop Start Link Enabled\r\n");

  if (scsp.slot[slotnum].krs != 0)
    AddString (outstring, "Key rate scaling = %ld\r\n", (unsigned long)scsp.slot[slotnum].krs);

  AddString (outstring, "Decay Level = %d\r\n", (scsp_r_w(NULL, NULL, slotoffset + 0xA) >> 5) & 0x1F);
  AddString (outstring, "Release Rate = %ld\r\n", (unsigned long)scsp.slot[slotnum].rr);

  if (scsp.slot[slotnum].swe)
    AddString (outstring, "Stack Write Inhibited\r\n");

  if (scsp.slot[slotnum].sdir)
    AddString (outstring, "Sound Direct Enabled\r\n");

  {
    // slot.tl holds the linear gain (1024 = 0 dB), not the register value
    int tl = scsp_r_w(NULL, NULL, slotoffset + 0xC) & 0xFF;
    AddString (outstring, "Total Level = %d (-%.2f dB)\r\n", tl, tl * 0.375);
  }

  AddString (outstring, "Modulation Level = %d\r\n", scsp.slot[slotnum].mdl);
  AddString (outstring, "Modulation Input X = %d\r\n", scsp.slot[slotnum].mdx);
  AddString (outstring, "Modulation Input Y = %d\r\n", scsp.slot[slotnum].mdy);

  AddString (outstring, "Octave = %d\r\n", (scsp_r_w(NULL, NULL, slotoffset + 0x10) >> 11) & 0xF);
  AddString (outstring, "Frequency Number Switch = %d\r\n", scsp_r_w(NULL, NULL, slotoffset + 0x10) & 0x3FF);

  AddString (outstring, "LFO Reset = %s\r\n", ((scsp_r_w(NULL, NULL, slotoffset + 0x12) >> 15) & 0x1) ? "TRUE" : "FALSE");
  AddString (outstring, "LFO Frequency = %d\r\n", (scsp_r_w(NULL, NULL, slotoffset + 0x12) >> 10) & 0x1F);
  outstring = AddSoundLFO (outstring, "LFO Frequency modulation waveform = ",
                           (scsp_r_w(NULL, NULL, slotoffset + 0x12) >> 5) & 0x7,
                           (scsp_r_w(NULL, NULL, slotoffset + 0x12) >> 8) & 0x3);
  AddString (outstring, "LFO Frequency modulation level = %d\r\n", (scsp_r_w(NULL, NULL, slotoffset + 0x12) >> 5) & 0x7);
  outstring = AddSoundLFO (outstring, "LFO Amplitude modulation waveform = ",
                           scsp_r_w(NULL, NULL, slotoffset + 0x12) & 0x7,
                           (scsp_r_w(NULL, NULL, slotoffset + 0x12) >> 3) & 0x3);
  AddString (outstring, "LFO Amplitude modulation level = %d\r\n", scsp_r_w(NULL, NULL, slotoffset + 0x12) & 0x7);

  AddString (outstring, "Input mix level = ");
  outstring = AddSoundLevel (outstring, scsp_r_w(NULL, NULL, slotoffset + 0x14) & 0x7);
  AddString (outstring, "Input Select = %d\r\n", (scsp_r_w(NULL, NULL, slotoffset + 0x14) >> 3) & 0x1F);

  AddString (outstring, "Direct data send level = ");
  outstring = AddSoundLevel (outstring, (scsp_r_w(NULL, NULL, slotoffset + 0x16) >> 13) & 0x7);
  AddString (outstring, "Direct data panpot = ");
  outstring = AddSoundPan (outstring, (scsp_r_w(NULL, NULL, slotoffset + 0x16) >> 8) & 0x1F);

  AddString (outstring, "Effect data send level = ");
  outstring = AddSoundLevel (outstring, (scsp_r_w(NULL, NULL, slotoffset + 0x16) >> 5) & 0x7);
  AddString (outstring, "Effect data panpot = ");
  outstring = AddSoundPan (outstring, scsp_r_w(NULL, NULL, slotoffset + 0x16) & 0x1F);
}

//////////////////////////////////////////////////////////////////////////////

void
ScspCommonControlRegisterDebugStats (char *outstring)
{
   AddString (outstring, "Memory: %s\r\n", scsp.mem4b ? "4 Mbit" : "2 Mbit");
   AddString (outstring, "Master volume: %ld\r\n", (unsigned long)scsp.mvol);
   AddString (outstring, "Ring buffer length: %ld\r\n", (unsigned long)scsp.rbl);
   AddString (outstring, "Ring buffer address: %08lX\r\n", (unsigned long)scsp.rbp);
   AddString (outstring, "\r\n");

   AddString (outstring, "Slot Status Registers\r\n");
   AddString (outstring, "-----------------\r\n");
   AddString (outstring, "Monitor slot: %ld\r\n", (unsigned long)scsp.mslc);
   AddString (outstring, "Call address: %ld\r\n", (unsigned long)scsp.ca);
   AddString (outstring, "\r\n");

   AddString (outstring, "DMA Registers\r\n");
   AddString (outstring, "-----------------\r\n");
   AddString (outstring, "DMA memory address start: %08lX\r\n", (unsigned long)scsp.dmea);
   AddString (outstring, "DMA register address start: %08lX\r\n", (unsigned long)scsp.drga);
   AddString (outstring, "DMA Flags: %lX\r\n", (unsigned long)scsp.dmlen);
   AddString (outstring, "\r\n");

   AddString (outstring, "Timer Registers\r\n");
   AddString (outstring, "-----------------\r\n");
   AddString (outstring, "Timer A counter: %02lX\r\n", (unsigned long)scsp.timacnt >> 8);
   AddString (outstring, "Timer A increment: Every %d sample(s)\r\n", (int)pow(2, (double)scsp.timasd));
   AddString (outstring, "Timer B counter: %02lX\r\n", (unsigned long)scsp.timbcnt >> 8);
   AddString (outstring, "Timer B increment: Every %d sample(s)\r\n", (int)pow(2, (double)scsp.timbsd));
   AddString (outstring, "Timer C counter: %02lX\r\n", (unsigned long)scsp.timccnt >> 8);
   AddString (outstring, "Timer C increment: Every %d sample(s)\r\n", (int)pow(2, (double)scsp.timcsd));
   AddString (outstring, "\r\n");

   AddString (outstring, "Interrupt Registers\r\n");
   AddString (outstring, "-----------------\r\n");
   AddString (outstring, "Sound cpu interrupt pending: %04lX\r\n", (unsigned long)scsp.scipd);
   AddString (outstring, "Sound cpu interrupt enable: %04lX\r\n", (unsigned long)scsp.scieb);
   AddString (outstring, "Sound cpu interrupt level 0: %04lX\r\n", (unsigned long)scsp.scilv0);
   AddString (outstring, "Sound cpu interrupt level 1: %04lX\r\n", (unsigned long)scsp.scilv1);
   AddString (outstring, "Sound cpu interrupt level 2: %04lX\r\n", (unsigned long)scsp.scilv2);
   AddString (outstring, "Main cpu interrupt pending: %04lX\r\n", (unsigned long)scsp.mcipd);
   AddString (outstring, "Main cpu interrupt enable: %04lX\r\n", (unsigned long)scsp.mcieb);
   AddString (outstring, "\r\n");
}

//////////////////////////////////////////////////////////////////////////////

int
ScspSlotDebugSaveRegisters (u8 slotnum, const char *filename)
{
  FILE *fp;
  int i;
  IOCheck_struct check = { 0, 0 };

  if ((fp = fopen (filename, "wb")) == NULL)
    return -1;

  for (i = (slotnum * 0x20); i < ((slotnum+1) * 0x20); i += 2)
    {
#ifdef WORDS_BIGENDIAN
      ywrite (&check, (void *)&scsp_isr[i ^ 2], 1, 2, fp);
#else
      ywrite (&check, (void *)&scsp_isr[(i + 1) ^ 2], 1, 1, fp);
      ywrite (&check, (void *)&scsp_isr[i ^ 2], 1, 1, fp);
#endif
    }

  fclose (fp);
  return 0;
}

//////////////////////////////////////////////////////////////////////////////

// Slot preview of the debugger (Play Slot, Save as WAV).
//
// It used to replay the slot with the old sound generator (scsp.slot[],
// scsp_slot_update_*), which the emulation no longer uses and which does not
// sound like it: no SBCTL, no reverse or alternating loop, LEA = 0 (a 64K
// sample buffer) gave silence, the noise generator was not supported, and the
// old envelope and pitch tables differ. The preview now runs the very same
// operations as generate_sample() (op1-op7) on a private copy of the slot, so
// what is heard is what the game plays, minus the other slots.
//
// Nothing of the running sound chip is modified: the slot, the sound stack and
// the noise generator are copies. Modulation (MDL) reads the sound stack as it
// was when the preview started, since the other slots do not run here.
static struct Slot debug_preview_slot;
static struct Scsp debug_preview_scsp;   // only its sound_stack is used
static u32 debug_preview_lfsr = 1;

u32
ScspSlotDebugAudio (u32 *workbuf, s16 *buf, u32 len)
{
  struct Slot *slot = &debug_preview_slot;
  int shift, pan, pan_l = 0, pan_r = 0;
  u32 i, k;

  (void)workbuf;   // kept for the API, the new generator does not need it

  if (slot_is_stopped(slot) || slot->regs.ssctl >= 2)
    {
      // envelope over, or SSCTL = 2/3 (the slot reads zeros: nothing to hear)
      memset (buf, 0, sizeof(s16) * 2 * len);
      return 0;
    }

  // Output level: the direct send (DISDL/DIPAN) as generate_sample() mixes it.
  // A slot that only feeds the DSP (DISDL = 0) is played at its effect send
  // level (EFSDL/EFPAN) instead, and at full level when both are 0, so that
  // there is something to hear: the DSP program is not run here.
  if (slot->regs.disdl)
    {
      shift = get_sdl_shift(slot->regs.disdl);
      pan = slot->regs.dipan;
    }
  else if (slot->regs.efsdl)
    {
      shift = get_sdl_shift(slot->regs.efsdl);
      pan = slot->regs.efpan;
    }
  else
    {
      shift = 0;
      pan = 0;
    }
  get_panning(pan, &pan_l, &pan_r);

  for (i = 0; i < len; i++)
    {
      s16 out;

      if (slot_is_stopped(slot))
        {
          // Ended within this chunk: the rest is silence, the next call returns 0
          memset (&buf[i * 2], 0, sizeof(s16) * 2 * (len - i));
          break;
        }

      // Positions de l'anneau SOUS que verrait ce slot dans generate_sample()
      // (32 t + slot + 1 pour op2, + 6 pour op7), t = parite de l'echantillon
      debug_preview_scsp.sound_stack_pos = (32 * (i & 1) + slot->state.num + 1) & 0x3f;
      op1(slot);
      op2(slot, &debug_preview_scsp);
      op3_lfsr(slot, &debug_preview_lfsr);
      op4(slot);
      op5(slot);
      op6(slot);
      debug_preview_scsp.sound_stack_pos = (32 * (i & 1) + slot->state.num + 6) & 0x3f;
      op7(slot, &debug_preview_scsp);

      // The noise generator steps once per slot, 32 times per sample: a slot
      // only sees every 32nd value of the sequence
      for (k = 1; k < 32; k++)
        debug_preview_lfsr = (debug_preview_lfsr >> 1) |
                             ((((debug_preview_lfsr >> 5) ^ debug_preview_lfsr) & 1) << 16);

      out = (s16)(slot->state.output >> shift);
      buf[i * 2]     = (s16)scsp_pan_apply(out, pan_l);
      buf[i * 2 + 1] = (s16)scsp_pan_apply(out, pan_r);
    }

  return len;
}

//////////////////////////////////////////////////////////////////////////////

typedef struct
{
  char id[4];
  u32 size;
} chunk_struct;

typedef struct
{
  chunk_struct riff;
  char rifftype[4];
} waveheader_struct;

typedef struct
{
  chunk_struct chunk;
  u16 compress;
  u16 numchan;
  u32 rate;
  u32 bytespersec;
  u16 blockalign;
  u16 bitspersample;
} fmt_struct;

//////////////////////////////////////////////////////////////////////////////

void
ScspSlotResetDebug(u8 slotnum)
{
  struct Slot *slot = &debug_preview_slot;

  slotnum &= 0x1F;

  // Registers of the slot as the game set them, internal state of a fresh key on
  memcpy (slot, &new_scsp.slots[slotnum], sizeof(struct Slot));
  memset (&slot->state, 0, sizeof(slot->state));
  slot->state.num = slotnum;
  slot->state.envelope = RELEASE;   // so that change_envelope_state() resets step_count
  slot_keyon_state(slot);

  memcpy (debug_preview_scsp.sound_stack, new_scsp.sound_stack, sizeof(debug_preview_scsp.sound_stack));
  debug_preview_lfsr = 1;
}

// Key off of the slot preview: the envelope goes to its release phase
static void
ScspSlotDebugKeyOff(void)
{
  debug_preview_slot.state.keyed = 0;
  change_envelope_state(&debug_preview_slot, RELEASE);
}

//////////////////////////////////////////////////////////////////////////////

int
ScspSlotDebugAudioSaveWav (u8 slotnum, const char *filename)
{
  u32 workbuf[512*2*2];
  s16 buf[512*2];
  FILE *fp;
  u32 counter = 0;
  waveheader_struct waveheader;
  fmt_struct fmt;
  chunk_struct data;
  long length;
  IOCheck_struct check = { 0, 0 };

  int released = 0;

  // Nothing to save: report it instead of returning 0, which made callers
  // believe a file had been written when none was created.
  // (LEA = 0 is not "no sample": it is a 64K sample buffer, see slot_loop_end.)
  ScspSlotResetDebug(slotnum);
  if (ScspSlotDebugAudio (workbuf, buf, 1) == 0)
    return -2;

  if ((fp = fopen (filename, "wb")) == NULL)
    return -1;

  // Do wave header
  memcpy (waveheader.riff.id, "RIFF", 4);
  waveheader.riff.size = 0; // we'll fix this after the file is closed
  memcpy (waveheader.rifftype, "WAVE", 4);
  ywrite (&check, (void *)&waveheader, 1, sizeof(waveheader_struct), fp);

  // fmt chunk
  memcpy (fmt.chunk.id, "fmt ", 4);
  fmt.chunk.size = 16; // we'll fix this at the end
  fmt.compress = 1; // PCM
  fmt.numchan = 2; // Stereo
  fmt.rate = 44100;
  fmt.bitspersample = 16;
  fmt.blockalign = fmt.bitspersample / 8 * fmt.numchan;
  fmt.bytespersec = fmt.rate * fmt.blockalign;
  ywrite (&check, (void *)&fmt, 1, sizeof(fmt_struct), fp);

  // data chunk
  memcpy (data.id, "data", 4);
  data.size = 0; // we'll fix this at the end
  ywrite (&check, (void *)&data, 1, sizeof(chunk_struct), fp);

  ScspSlotResetDebug(slotnum);

  // Mix the audio, and then write it to the file.
  // A looped sample, or one whose envelope never decays, would play forever:
  // after 10 seconds the slot is keyed off and its release is recorded, for 2
  // seconds at most (a release rate of 0 never ends either).
  for (;;)
    {
      if (ScspSlotDebugAudio (workbuf, buf, 512) == 0)
        break;

      counter += 512;
      ywrite (&check, (void *)buf, 2, 512 * 2, fp);

      if (!released && counter >= 44100 * 10)
        {
          ScspSlotDebugKeyOff();
          released = 1;
        }
      if (counter >= 44100 * 12)
        break;
    }

  length = ftell (fp);

  // Let's fix the riff chunk size and the data chunk size.
  // RIFF size = file size - 8 (the "RIFF" id and the size field itself) and
  // data size = file size - (RIFF header + fmt chunk + data chunk header).
  // Both used to be 4 bytes too large, so players saw a truncated file.
  {
    u32 riffsize = (u32)length - 0x8;
    u32 datasize = (u32)length - (u32)(sizeof(waveheader_struct) + sizeof(fmt_struct) + sizeof(chunk_struct));

    fseek (fp, sizeof(waveheader_struct)-0x8, SEEK_SET);
    ywrite (&check, (void *)&riffsize, 1, 4, fp);

    fseek (fp, sizeof(waveheader_struct) + sizeof(fmt_struct) + 0x4, SEEK_SET);
    ywrite (&check, (void *)&datasize, 1, 4, fp);
  }
  fclose (fp);

  return 0;
}

//////////////////////////////////////////////////////////////////////////////

void
M68KStep (void)
{
  M68K->Exec(1);
}

//////////////////////////////////////////////////////////////////////////////
