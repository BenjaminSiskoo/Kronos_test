/*  Copyright 2003-2005 Guillaume Duhamel
    Copyright 2004-2006 Theo Berkau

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

/*! \file smpc.c
    \brief SMPC emulation functions.
*/

#include <stdlib.h>
#include <time.h>
#include "smpc.h"
#include "cs2.h"
#include "debug.h"
#include "peripheral.h"
#include "scsp.h"
#include "scu.h"
#include "sh2core.h"
#include "vdp1.h"
#include "vdp2.h"
#include "yabause.h"
#include "movie.h"
#include "eeprom.h"
#include "stv.h"

#ifdef _arch_dreamcast
# include "dreamcast/localtime.h"
#endif
#ifdef PSP
# include "psp/localtime.h"
#endif

extern YabSem * g_cpu_ready;

Smpc * SmpcRegs;
SmpcInternal * SmpcInternalVars;

static u8 * SmpcRegsT;
static int intback_wait_for_vblankout = 0;
static u32 vblankout_wait_frame = 0;   /* trame du dernier decompte de intback_wait_for_vblankout */
static int ckchg_reset_done = 0;       /* CKCHG : VDP1/VDP2/SCU deja remis a zero au debut de la commande */
static int ckchg_start_pending = 0;    /* CKCHG ecrit dans COMREG : remise a zero a faire au prochain SmpcExec */
static int intback_sf_clear_pending = 0; /* INTBACK abandonne au V-Blank IN : SF retombe une ligne plus tard */
static int intback_sf_clear_line = 0;
/* Lecture des manettes demandee dans la V-Blank mais avant que Kronos n'ait
   leve le V-Blank IN : SmpcINTBACKEnd() ne doit pas l'abandonner (voir
   SmpcIntbackInVBlank). */
static int intback_deferred_before_vbin = 0;

/* La V-Blank commence a la premiere raster apres l'affichage (VCNT = 224,
   240 ou 256) : c'est la ligne Kronos VBlankLineCount - 1. Kronos ne leve le
   V-Blank IN qu'une ligne plus loin (Vdp2VBlankLine() = lignes affichees + 1).
   Un INTBACK ecrit entre les deux est deja dans la V-Blank : la lecture des
   manettes attend le V-Blank OUT (ST-169-R1 p.17).

   Mr. Bones : le jeu lit les manettes apres son interruption Timer 0
   (T0C = 223) et ecrit l'INTBACK sur cette ligne-la. Il etait pris pour une
   demande faite pendant l'affichage, puis abandonne une ligne plus loin, sans
   interruption : sur l'ecran "Press Start", plus aucun rapport n'arrivait et
   la bibliotheque declarait la manette absente. */
static int SmpcIntbackInVBlank(void) {
   return yabsys.LineCount >= yabsys.VBlankLineCount - 1;
}

static void SmpcIntbackWaitVBlankOUT(void) {
   SmpcInternalVars->timing = 0;
   intback_wait_for_vblankout = 1;
   if (yabsys.LineCount <= yabsys.VBlankLineCount)
      intback_deferred_before_vbin = 1;
   SmpcRegs->SF = 1;
}
/* Acquisition du statut d'un INTBACK en cours (~300 us, ST-169-R1 p.17) :
   elle ne fait pas partie de la lecture des manettes et n'est pas
   abandonnee au V-Blank IN (SmpcINTBACKEnd). */
static int intback_status_pending = 0;
#define SMPC_INTBACK_STATUS_TIME 300   /* us, ST-169-R1 p.17 */
static u8 bustmp = 0;
/* Port modes of the current INTBACK, IREG1 bits 7-4 (P2MD1 P2MD0 P1MD1
   P1MD0), returned in SR bits 3-0 (ST-169-R1 Figure 3.13). */
static u16 m_pmode = 0;
static u8 m_pdr2_readback = 0;   /* derniere valeur ecrite dans PDR2 (lignes en sortie) */
static u8 m_pdr1_readback = 0;   /* derniere valeur ecrite dans PDR1 (EEPROM ST-V) */
/* Value of the CONT bit (IREG0 bit 7) at the last "continue" request taken
   into account, or when the INTBACK was issued. ST-169-R1 p.50 and Figure
   3.7: "CONTINUE is requested by changing the value of this bit". */
static u8 intback_cont_bit = 0;
/* V-Blank IN left while the reset button counts as held (SmpcResetButton).
   Host side only: not saved in states, the button is momentary. */
#define SMPC_RESET_PRESS_VBLANKS 6
static int smpc_reset_hold = 0;
/* Derniere valeur ECRITE par le SH-2 dans PDR1/PDR2 (lignes en sortie).
   SmpcRegsT[] garde, lui, la valeur calculee pour la relecture. */
static u8 m_pdr_out[2] = { 0x7F, 0x7F };
static const char *smpcfilename = NULL;
/* Language chosen in the frontend settings (SmpcInit). Host side only: not
   saved in states. */
static u8 smpc_frontend_language = 0;
/* The settings file does not record the current frontend language yet. */
static int smpc_bios_settings_stale = 0;
/* Frame of the last host input poll made by a TH/TR direct mode access
   (SmpcPollDirectInput). Host side only: not saved in states. */
static u32 smpc_direct_poll_frame = 0xFFFFFFFF;
/* 3-line handshake in SH-2 direct mode (ST-169-R1 3.4), one per port:
   the nibbles of the sequence in progress (nibble[0] = the one given at
   TH = 0, TR = 1), the current one and the last TR written. */
#define SMPC_HS_MAX 264
typedef struct {
   u8 nibble[SMPC_HS_MAX];
   u16 len;
   u16 pos;
   u8 tr;
   u8 active;
} SmpcHandshake;
static SmpcHandshake smpc_hs[2];

// #define SMPCLOG printf

/* RTC set by SETTIME. The emulated clock is SmpcInternalVars->basetime plus
   the emulated time; SETTIME moves basetime (saved in the states). The
   difference with the host clock is kept in a file, see SmpcSetRtcPath(). */
static char smpc_rtc_path[4096];
static int smpc_time_forced = 0;  /* the frontend imposed this basetime */
static s64 smpc_rtc_offset = 0;   /* seconds, RTC - host clock */
static u8 smpc_wday_offset = 0;   /* the day of week is set independently */

static u32 SmpcElapsedSeconds(void) {
   if (yabsys.IsPal)
      return (u32)((u64)yabsys.frame_count * 1000 / 50000);
   return (u32)((u64)yabsys.frame_count * 1001 / 60000);
}

void SmpcSetRtcPath(const char *path) {
   snprintf(smpc_rtc_path, sizeof(smpc_rtc_path), "%s", path ? path : "");
}

//////////////////////////////////////////////////////////////////////////////

static void SmpcLoadRtc(void);

int SmpcInit(u8 regionid, u32 basetime, const char *smpcpath, u8 languageid) {
   if ((SmpcRegsT = (u8 *) calloc(1, sizeof(Smpc))) == NULL)
      return -1;

   SmpcRegs = (Smpc *) SmpcRegsT;

   if ((SmpcInternalVars = (SmpcInternal *) calloc(1, sizeof(SmpcInternal))) == NULL)
      return -1;

   SmpcInternalVars->regionsetting = regionid;
   SmpcInternalVars->regionid = regionid;
   /* The console region also chooses among the area symbols of a
      multi-region disc (Cs2GetRegionID), so that the SMPC area code and the
      video standard (YabauseSetVideoFormat) describe the same console. */
   Cs2SetPreferredRegion(regionid);
   SmpcInternalVars->basetime = basetime ? basetime : time(NULL);
   smpc_time_forced = (basetime != 0);
   smpc_rtc_offset = 0;
   smpc_wday_offset = 0;
   smpcfilename = smpcpath; /* SmpcLoadRtc() may derive its name from it */
   /* Read once per session: a console reset must not move the running clock.
      A basetime imposed by the frontend wins over the stored one. */
   SmpcLoadRtc();
   if (!smpc_time_forced)
      SmpcInternalVars->basetime = (u32)((s64)SmpcInternalVars->basetime + smpc_rtc_offset);
   SmpcInternalVars->languageid = languageid;
   smpc_frontend_language = languageid & 0xF;

   return 0;
}

//////////////////////////////////////////////////////////////////////////////

void SmpcDeInit(void) {
   if (SmpcRegsT)
      free(SmpcRegsT);
   SmpcRegsT = NULL;

   if (SmpcInternalVars)
      free(SmpcInternalVars);
   SmpcInternalVars = NULL;
}

//////////////////////////////////////////////////////////////////////////////

void SmpcRecheckRegion(void) {
   if (SmpcInternalVars == NULL)
      return;

   /* ST-V with a CD-UNIT (Sport Fishing 2): the area code is the board's
      region (game + favorite region), not the console region setting nor the
      region of the disc. The BIOS of the game compares it with the cartridge
      ("operation of this cartridge is disallowed in this country"). */
   if (STVHasCdUnit())
   {
      u8 area = (u8)STVGetAreaCode();
      if (area != 0)
      {
         SmpcInternalVars->regionid = area;
         return;
      }
   }

   if (SmpcInternalVars->regionsetting == REGION_AUTODETECT)
   {
      // Time to autodetect the region using the cd block
      SmpcInternalVars->regionid = Cs2GetRegionID();

      // Since we couldn't detect the region from the CD, let's assume
      // it's japanese
      if (SmpcInternalVars->regionid == 0)
         SmpcInternalVars->regionid = 1;
   }
   else
   {
      /* Console region chosen by the user. Cs2GetRegionID() returns it when
         the disc lists it among its area symbols, otherwise the disc's first
         symbol; the video standard is taken from the same value
         (YabauseSetVideoFormat callers), so the SMPC must report it too.
         Before, the SMPC kept the setting while the video standard followed
         the disc: a Europe setting with a Japan-only disc gave a PAL area
         code on an NTSC machine. */
      SmpcInternalVars->regionid = Cs2GetRegionID();
      if (SmpcInternalVars->regionid == 0)
         SmpcInternalVars->regionid = SmpcInternalVars->regionsetting;
   }
}

//////////////////////////////////////////////////////////////////////////////

/* Settings file: the 4 SMEM bytes, then the language of the frontend settings
   at the time of writing. That 5th byte tells a change made in the frontend
   from one made by the BIOS or a game (SETSMEM): the latest one wins. */
static int SmpcSaveBiosSettings(void) {
   FILE *fp;
   if (smpcfilename == NULL)
      return -1;
   if ((fp = fopen(smpcfilename, "wb")) == NULL)
      return -1;
   fwrite(SmpcInternalVars->SMEM, 1, sizeof(SmpcInternalVars->SMEM), fp);
   fputc(smpc_frontend_language, fp);
   fclose(fp);
   smpc_bios_settings_stale = 0;
   return 0;
}

//////////////////////////////////////////////////////////////////////////////

static int SmpcLoadBiosSettings(void) {
   FILE *fp;
   size_t nbRead = 0;
   u8 data[sizeof(SmpcInternalVars->SMEM) + 1];
   smpc_bios_settings_stale = 0;
   if (smpcfilename == NULL)
      return -1;
   if ((fp = fopen(smpcfilename, "rb")) == NULL)
      return -1;
   nbRead = fread(data, 1, sizeof(data), fp);
   fclose(fp);
   /* a truncated file is ignored: the frontend language stays in force */
   if (nbRead < sizeof(SmpcInternalVars->SMEM))
      return -1;
   memcpy(SmpcInternalVars->SMEM, data, sizeof(SmpcInternalVars->SMEM));

   /* 4 byte file (older versions): keep the stored language. */
   if (nbRead == sizeof(data) && data[4] != smpc_frontend_language)
      SmpcInternalVars->languageid = smpc_frontend_language;
   else
      SmpcInternalVars->languageid = SmpcInternalVars->SMEM[3] & 0xF;
   smpc_bios_settings_stale = (nbRead != sizeof(data) || data[4] != smpc_frontend_language);
   return 0;
}

//////////////////////////////////////////////////////////////////////////////

/* RTC file: "RTC1", offset in seconds (8 bytes, little endian), day of week
   offset (1 byte). */
static int SmpcRtcFileName(char *name, size_t size) {
   if (smpc_rtc_path[0] != '\0')
      snprintf(name, size, "%s", smpc_rtc_path);
   else if (smpcfilename != NULL && smpcfilename[0] != '\0')
      snprintf(name, size, "%s.rtc", smpcfilename);
   else
      return -1;
   return 0;
}

static void SmpcSaveRtc(void) {
   char name[4096 + 8];
   u8 data[13] = { 'R', 'T', 'C', '1' };
   FILE *fp;
   int i;
   if (SmpcRtcFileName(name, sizeof(name)) != 0 || (fp = fopen(name, "wb")) == NULL)
      return;
   for (i = 0; i < 8; i++)
      data[4 + i] = (u8)((u64)smpc_rtc_offset >> (8 * i));
   data[12] = smpc_wday_offset;
   fwrite(data, 1, sizeof(data), fp);
   fclose(fp);
}

static void SmpcLoadRtc(void) {
   char name[4096 + 8];
   u8 data[13];
   FILE *fp;
   u64 v = 0;
   int i;
   if (SmpcRtcFileName(name, sizeof(name)) != 0 || (fp = fopen(name, "rb")) == NULL)
      return;
   if (fread(data, 1, sizeof(data), fp) == sizeof(data) && memcmp(data, "RTC1", 4) == 0) {
      for (i = 0; i < 8; i++)
         v |= (u64)data[4 + i] << (8 * i);
      smpc_rtc_offset = (s64)v;
      smpc_wday_offset = data[12] % 7;
   }
   fclose(fp);
}

//////////////////////////////////////////////////////////////////////////////

static void SmpcSetLanguage(void) {
   SmpcInternalVars->SMEM[3] = (SmpcInternalVars->SMEM[3] & 0xF0) | SmpcInternalVars->languageid;
}

//////////////////////////////////////////////////////////////////////////////

int SmpcGetLanguage(void) {
   // TODO : use this in standalone to store currently set language into config
   return SmpcInternalVars->languageid;
}

//////////////////////////////////////////////////////////////////////////////

void SmpcReset(void) {
   memset((void *)SmpcRegs, 0, sizeof(Smpc));
   memset((void *)SmpcInternalVars->SMEM, 0, 4);
   m_pdr_out[0] = m_pdr_out[1] = 0x7F;
   smpc_direct_poll_frame = 0xFFFFFFFF;
   memset(smpc_hs, 0, sizeof(smpc_hs));

   SmpcRecheckRegion();
   SmpcLoadBiosSettings();
   SmpcSetLanguage(); // to (re)apply currently stored languageid
   if (smpc_bios_settings_stale)
      SmpcSaveBiosSettings();

   SmpcInternalVars->dotsel = 0;
   SmpcInternalVars->mshnmi = 0;
   SmpcInternalVars->sysres = 0;
   /* ST-169-R1 Table 1.1 (p.3): at power on the sound CPU is held in reset
      (SNDON starts it) and the CD block is on. */
   SmpcInternalVars->sndres = 1;
   SmpcInternalVars->cdres = 0;
   SmpcInternalVars->resd = 1;
   SmpcInternalVars->ste = 0;
   SmpcInternalVars->resb = 0;

   SmpcInternalVars->firstPeri=0;

   SmpcInternalVars->timing=0;

   /* Etat interne de smpc.c, hors de SmpcRegs/SmpcInternalVars : il doit
      repartir de zero lui aussi. SmpcReset() n'est appele que par
      YabauseResetNoLoad(), au demarrage et a chaque changement de jeu.
      Avant, un INTBACK ou un CKCHG en cours dans le jeu precedent restait
      en attente (intback_wait_for_vblankout, intback_sf_clear_pending,
      ckchg_start_pending) et se terminait pendant le BIOS ou le demarrage
      du jeu suivant : SF, OREG et une interruption SMPC arrivaient sans
      commande. Lancer Batman Forever (Saturn) apres Space Jam sans fermer
      Kronos affichait "NO PAD IN PORT 1". */
   intback_wait_for_vblankout = 0;
   vblankout_wait_frame = 0;
   ckchg_reset_done = 0;
   ckchg_start_pending = 0;
   intback_sf_clear_pending = 0;
   intback_sf_clear_line = 0;
   intback_deferred_before_vbin = 0;
   intback_status_pending = 0;
   bustmp = 0;
   m_pmode = 0;
   m_pdr1_readback = 0;
   intback_cont_bit = 0;
   m_pdr2_readback = 0;
   smpc_reset_hold = 0;

   memset((void *)&SmpcInternalVars->port1, 0, sizeof(PortData_struct));
   memset((void *)&SmpcInternalVars->port2, 0, sizeof(PortData_struct));
   SmpcRegs->OREG[31] = 0xD;
}

//////////////////////////////////////////////////////////////////////////////

static void SmpcSSHON(void) {
   YabauseStartSlave();
}

//////////////////////////////////////////////////////////////////////////////

static void SmpcSSHOFF(void) {
   YabauseStopSlave();
}

//////////////////////////////////////////////////////////////////////////////

static void SmpcSNDON(void) {
   if (!yabsys.isSTV) M68KStart(); //C68k wire is controlled by pdr2 on STV
   SmpcInternalVars->sndres = 0;
   SmpcRegs->OREG[31] = 0x6;
}

//////////////////////////////////////////////////////////////////////////////

static void SmpcSNDOFF(void) {
   if (!yabsys.isSTV) M68KStop(); //C68k wire is controlled by pdr2 on STV
   SmpcInternalVars->sndres = 1;
   SmpcRegs->OREG[31] = 0x7;
}

//////////////////////////////////////////////////////////////////////////////

/* SYSRES (0Dh): the program asks for a reset of the whole machine. SMPC
   User's Manual ST-169-R1 p.29: "Resets the entire SATURN system", the SH-2
   runs the power on vector and the boot ROM starts; only the backup RAM is
   kept. The ST-V BIOS writes 0Dh then loops on itself (00000234h) and Fantasy
   Zone medal (fanzonem) needs it after formatting its backup RAM. The reset
   cannot be done here (we are in SmpcExec, in the middle of an SH-2 slice):
   it is asked for and done at the start of the next frame by
   YabauseEmulate() (SmpcTakeSysres). Before, only the ST-V was reset. */
static int smpcSysresPending = 0;

int SmpcTakeSysres(void) {
  const int r = smpcSysresPending;
  smpcSysresPending = 0;
  return r;
}

static void SmpcSYSRES(void) {
  // SYSRES n'est plus groupe avec CKCHG dans SmpcSetTiming, donc plus de
  // ScspHalt() a equilibrer ici : le SCSP n'est pas touche.
  SmpcRegs->OREG[31] = 0xD;
  smpcSysresPending = 1;
}

//////////////////////////////////////////////////////////////////////////////

/* Debut d'un CKCHG352/320 : remise a zero de VDP1, VDP2 et du SCU et arret de
   l'esclave, AU DEBUT de la commande. Le NMI n'est envoye que plusieurs trames
   plus tard (SmpcSetTiming / SmpcExec).

   Mednafen (ss/smpc.c, CMD_CKCHG352/320) fait exactement cet ordre : resets,
   puis attente de plusieurs V-Blank, puis NMI au debut du vsync. Pendant
   l'attente, le SCU vient d'etre remis a zero (IMS = BFFF, tout masque) : les
   V-Blank IN / OUT et H-Blank IN qui surviennent restent donc memorises dans
   IST sans etre servis. Le programme retrouve ces bits a 1 quand il reprend.

   Kronos remettait le SCU a zero juste APRES le V-Blank OUT, au moment du NMI :
   IST repartait a 0 et le bit V-Blank OUT ne remontait qu'une trame plus tard.
   Discworld masque V-Blank OUT juste apres son CKCHG320 et lit deux fois IST
   en attendant ce bit (06013F20 / 06013F28) ; sa boucle ne relit pas IST
   ensuite, donc le maitre tournait indefiniment (ecran noir). */
static void SmpcCKCHGStart(void) {
   Vdp1Reset();
   Vdp2Reset();
   ScuReset(0);
   YabauseStopSlave();
   ckchg_reset_done = 1;
}

//////////////////////////////////////////////////////////////////////////////

void SmpcCKCHG352(void) {
   // Set DOTSEL
   SmpcInternalVars->dotsel = 1;

   // Reset VDP1, VDP2, SCU
   // [FIX] NE PAS faire ScspReset() ici : la puce son a son propre quartz
   // (22.5792 MHz), independant de l'horloge video commutee par CKCHG. Un
   // changement de resolution ne doit pas effacer l'etat du SCSP (scieb, slots,
   // timers) -- sinon le son est tue a chaque changement de mode video.
   // Plus de ScspHalt/ScspUnLockThread non plus : on ne halte plus le thread
   // audio pendant le CKCHG (voir SmpcSetTiming case 0xE/0xF, test mednafen).
   // Deja fait au debut de la commande (SmpcCKCHGStart) quand la commande
   // passe par le SMPC ; le BIOS HLE (BiosChangeSystemClock) appelle cette
   // fonction directement et garde l'ancien comportement.
   if (!ckchg_reset_done) {
     Vdp1Reset();
     Vdp2Reset();
     ScuReset(0);

     // Clear VDP1/VDP2 ram

     YabauseStopSlave();
   }
   ckchg_reset_done = 0;

   // change clock
   YabauseChangeTiming(CLKTYPE_28MHZ);
   // Send NMI
   SH2NMI(MSH2);

   YabSemPost(g_cpu_ready);
}

//////////////////////////////////////////////////////////////////////////////

void SmpcCKCHG320(void) {

   // Set DOTSEL
   SmpcInternalVars->dotsel = 0;


   // Reset VDP1, VDP2, SCU
   // [FIX] idem CKCHG352 : pas de ScspReset() (quartz son independant) et plus
   // de halt/unlock du thread audio (voir SmpcSetTiming case 0xE/0xF).
   // Voir SmpcCKCHG352.
   if (!ckchg_reset_done) {
     Vdp1Reset();
     Vdp2Reset();
     ScuReset(0);

     // Clear VDP1/VDP2 ram

     YabauseStopSlave();
   }
   ckchg_reset_done = 0;

   // change clock
   YabauseChangeTiming(CLKTYPE_26MHZ);
   // Send NMI
   SH2NMI(MSH2);

   YabSemPost(g_cpu_ready);
}

/* Horloge d'un film d'entrees (movie.c) : fixe, et independante du fuseau
   horaire de l'hote, pour que le testeur et le developpeur donnent la meme
   heure au jeu. Elle part du jeudi 1er janvier 1998, 12:00:00 et avance au
   rythme de l'emulation (trames depuis le debut du film, 50 Hz en PAL,
   60000/1001 Hz en NTSC).

   L'ancienne version comptait framecounter / 60 secondes meme en PAL (une
   seconde emulee y durait 1,2 s), ne passait jamais au jour suivant (heure
   ramenee modulo 24, jour et jour de la semaine figes) et utilisait des
   globales non statiques (totalseconds, noon). */
#define SMPC_MOVIE_BASETIME 883656000ULL /* 1998-01-01 12:00:00 UTC */

static void SmpcMovieTime(struct tm *t)
{
   u64 secs, days;
   u32 sod;
   s64 z, era, doe, yoe, y, doy, mp, d, m;

   if (yabsys.IsPal)
      secs = (u64)(u32)framecounter / 50;
   else
      secs = (u64)(u32)framecounter * 1001 / 60000;
   secs += SMPC_MOVIE_BASETIME;

   days = secs / 86400;
   sod = (u32)(secs % 86400);

   /* jours depuis le 1er janvier 1970 -> date civile (calendrier
      gregorien proleptique, algorithme "days_from_civil" inverse) */
   z = (s64)days + 719468;
   era = z / 146097;
   doe = z - era * 146097;
   yoe = (doe - doe / 1460 + doe / 36524 - doe / 146096) / 365;
   y = yoe + era * 400;
   doy = doe - (365 * yoe + yoe / 4 - yoe / 100);
   mp = (5 * doy + 2) / 153;
   d = doy - (153 * mp + 2) / 5 + 1;
   m = mp < 10 ? mp + 3 : mp - 9;
   if (m <= 2)
      y++;

   memset(t, 0, sizeof(*t));
   t->tm_year = (int)(y - 1900);
   t->tm_mon = (int)(m - 1);
   t->tm_mday = (int)d;
   t->tm_wday = (int)((days + 4) % 7);   /* 1er janvier 1970 = jeudi */
   t->tm_hour = (int)(sod / 3600);
   t->tm_min = (int)((sod / 60) % 60);
   t->tm_sec = (int)(sod % 60);
}

//////////////////////////////////////////////////////////////////////////////

static void SmpcINTBACKStatus(void) {
   // return time, cartidge, zone, etc. data
   int i;
   struct tm times;
   u8 year[4];
   time_t tmp;

   SmpcRegs->OREG[0] = 0x80 | (SmpcInternalVars->resd << 6);   // goto normal startup
   //SmpcRegs->OREG[0] = 0x0 | (SmpcInternalVars->resd << 6);  // goto setclock/setlanguage screen

   // write time data in OREG1-7
   if (Movie.Status == Recording || Movie.Status == Playback) {
      SmpcMovieTime(&times);
   } else {
      tmp = SmpcInternalVars->basetime + (u64)SmpcElapsedSeconds();

#ifdef WIN32
      memcpy(&times, localtime(&tmp), sizeof(times));
#elif defined(_arch_dreamcast) || defined(PSP)
      internal_localtime_r(&tmp, &times);
#else
      localtime_r(&tmp, &times);
#endif
   }
   year[0] = (1900 + times.tm_year) / 1000;
   year[1] = ((1900 + times.tm_year) % 1000) / 100;
   year[2] = (((1900 + times.tm_year) % 1000) % 100) / 10;
   year[3] = (((1900 + times.tm_year) % 1000) % 100) % 10;
   SmpcRegs->OREG[1] = (year[0] << 4) | year[1];
   SmpcRegs->OREG[2] = (year[2] << 4) | year[3];
   if (Movie.Status != Recording && Movie.Status != Playback)
      times.tm_wday = (times.tm_wday + smpc_wday_offset) % 7;
   SmpcRegs->OREG[3] = (times.tm_wday << 4) | (times.tm_mon + 1);
   SmpcRegs->OREG[4] = ((times.tm_mday / 10) << 4) | (times.tm_mday % 10);
   SmpcRegs->OREG[5] = ((times.tm_hour / 10) << 4) | (times.tm_hour % 10);
   SmpcRegs->OREG[6] = ((times.tm_min / 10) << 4) | (times.tm_min % 10);
   SmpcRegs->OREG[7] = ((times.tm_sec / 10) << 4) | (times.tm_sec % 10);

   // write cartidge data in OREG8
   /* Cartridge code: bits 1-0 = CTG1/CTG0, bits 7-2 = 0 (ST-169-R1 p.39,
      INTBACK result parameter). The manual gives only the format, not where
      CTG1/CTG0 come from, so 0 is kept. */
   SmpcRegs->OREG[8] = 0;

   // write zone data in OREG9 bits 0-7
   // 1 -> japan
   // 2 -> asia/ntsc
   // 4 -> north america
   // 5 -> central/south america/ntsc
   // 6 -> corea
   // A -> asia/pal
   // C -> europe + others/pal
   // D -> central/south america/pal
   SmpcRegs->OREG[9] = SmpcInternalVars->regionid;

   // system state, first part in OREG10, bits 0-7
   // bit | value  | comment
   // ---------------------------
   // 7   | 0      |
   // 6   | DOTSEL |
   // 5   | 1      |
   // 4   | 1      |
   // 3   | MSHNMI |
   // 2   | 1      |
   // 1   | SYSRES |
   // 0   | SNDRES |
   /* On ST-V the sound CPU reset is driven by PDR2, not by SNDON/SNDOFF. */
   SmpcRegs->OREG[10] = 0x34|(SmpcInternalVars->dotsel<<6)|(SmpcInternalVars->mshnmi<<3)|(SmpcInternalVars->sysres<<1)|(yabsys.isSTV ? 0 : SmpcInternalVars->sndres);

   // system state, second part in OREG11, bit 6
   // bit 6 -> CDRES
   SmpcRegs->OREG[11] = SmpcInternalVars->cdres << 6; /* CDRES, p.40 */

   // SMEM
   for(i = 0;i < 4;i++)
      SmpcRegs->OREG[12+i] = SmpcInternalVars->SMEM[i];

   SmpcRegs->OREG[31] = 0x10; // set to intback command
}

//////////////////////////////////////////////////////////////////////////////

/* Port mode 00 (15-byte mode) of IREG1. ST-169-R1 Figure 3.13: "Returns
   peripheral data up to a maximum of 15 bytes", and p.70-72 (Table 3.8,
   Table 3.9, Figures 3.16-3.18): the limit applies to each peripheral, on a
   direct connection as on each tap of a multitap, not to the whole port.
   A peripheral of 15 bytes or less (SATURN peripheral ID data size 1H-FH)
   is returned whole in both modes. A peripheral of 16 bytes or more has a
   data size 0H and an extension data size byte: in 255-byte mode all its
   data is returned (configuration 3), in 15-byte mode the extension data
   size becomes 0FH and only its first 15 bytes are returned
   (configuration 2). An empty tap is FFH (Figure 3.19), an UNKNOWN tap is
   FH + Mega Drive ID with no data (Figure 3.20).
   Port status (Figure 3.14, Table 3.5): connectors 1H = direct connection,
   2H-FH = multitap, 0H = nothing connected or UNKNOWN device.
   None of the peripherals emulated now is longer than 15 bytes, so this
   changes nothing for them; it is here for completeness. */
static void SmpcApply15ByteMode(PortData_struct * port)
{
  int count, i, off, end;

  if (port->size <= 1)
     return;
  count = port->data[0] & 0x0F;
  if (count == 0)
     return;
  off = 1;
  end = port->size;
  for (i = 0; i < count && off < end; i++)
  {
     const u8 id = port->data[off];
     int size;

     if (id == 0xFF || (id & 0xF0) == 0xF0)
     {
        off += 1;                 /* empty or UNKNOWN tap: ID only */
        continue;
     }
     size = id & 0x0F;
     if (size != 0)
     {
        off += 1 + size;
        continue;
     }
     if (off + 1 >= end)
        break;
     size = port->data[off + 1];  /* extension data size */
     if (size > 15)
     {
        const int cut = size - 15;
        const int from = off + 2 + size;
        if (from <= end)
           memmove(port->data + off + 2 + 15, port->data + from, end - from);
        end -= cut;
        port->data[off + 1] = 0x0F;
        size = 15;
     }
     off += 2 + size;
  }
  port->size = end;
}

/* Copies the rest of one port's data into the OREG, from OREG[oregoffset]
   and at most up to OREG[31]. The port data keeps its read position
   (offset): what doesn't fit is sent by the next "continue" request. The
   port is marked empty (size = 0) once all its bytes have been sent.
   Returns the new OREG position. */
static int SmpcINTBACKCopyPort(PortData_struct * port, int oregoffset)
{
  int left, n;

  if (port->size <= 0 || oregoffset >= 32)
     return oregoffset;

  left = port->size - port->offset;
  n = (left < (32 - oregoffset)) ? left : (32 - oregoffset);
  if (n > 0)
     memcpy(SmpcRegs->OREG + oregoffset, port->data + port->offset, n);
  port->offset += n;
  if (port->offset >= port->size)
  {
     port->size = 0;
     port->offset = 0;
  }
  return oregoffset + n;
}

static void SmpcINTBACKPeripheral(void) {
  int oregoffset;
  int firstData = 0;
  int remaining;
  PortData_struct *port1, *port2;
  if(PERCore)
       PERCore->HandleEvents();

  /* Port Status:
  0x04 - Sega-tap is connected
  0x16 - Multi-tap is connected
  0x21-0x2F - Clock serial peripheral is connected
  0xF0 - Not Connected or Unknown Device
  0xF1 - Peripheral is directly connected */

  /* PeripheralID:
  0x02 - Digital Device Standard Format
  0x13 - Racing Device Standard Format
  0x15 - Analog Device Standard Format
  0x23 - Pointing Device Standard Format
  0x23 - Shooting Device Standard Format
  0x34 - Keyboard Device Standard Format
  0xE1 - Mega Drive 3-Button Pad
  0xE2 - Mega Drive 6-Button Pad
  0xE3 - Saturn Mouse
  0xFF - Not Connected */

  /* Special Notes(for potential future uses):

  If a peripheral is disconnected from a port, you only return 1 byte for
  that port(which is the port status 0xF0), at the next OREG you then return
  the port status of the next port.

  e.g. If Port 1 has nothing connected, and Port 2 has a controller
       connected:

  OREG0 = 0xF0
  OREG1 = 0xF1
  OREG2 = 0x02
  etc.
  */

  oregoffset=0;

  if (SmpcInternalVars->port1.size == 0 && SmpcInternalVars->port2.size == 0)
  {
     /* No data left from the previous block: new peripheral read, its
        first block (SR.PDL = 1). */
     firstData = 1;
     // Request data from the Peripheral Interface
     port1 = &PORTDATA1;
     port2 = &PORTDATA2;
     /* Keyboards send one Make/Break code per read (STTECH45): put the
        next one in the port data before it is copied. */
     PerKeyboardUpdate(&PORTDATA1);
     PerKeyboardUpdate(&PORTDATA2);
     memcpy(&SmpcInternalVars->port1, port1, sizeof(PortData_struct));
     memcpy(&SmpcInternalVars->port2, port2, sizeof(PortData_struct));
     PerFlush(&PORTDATA1);
     PerFlush(&PORTDATA2);
     SmpcInternalVars->port1.offset = 0;
     SmpcInternalVars->port2.offset = 0;
     LagFrameFlag=0;

     /* Mode d'acquisition des ports, IREG1 de l'INTBACK : P1MD (bits 5-4)
        et P2MD (bits 7-6), 00 = 15 octets, 01 = 255 octets, 11 = 0 octet.
        En mode 0 octet, le port n'est pas lu du tout : aucun octet, pas
        meme le statut, n'est rendu pour lui dans les OREG. Le SMPC User's
        Manual ST-169-R1 p.63 : en mode 0 octet, les donnees du port sont
        omises. Le mode 10, reserve (p.37), est traite comme 11 (comme
        Mednafen).

        Kronos rendait toujours les deux ports. Virtua Cop met le port du
        pistolet en mode direct (IOSEL) et le demande en 0 octet
        (IREG1 = 38H) ; il recevait quand meme le statut A0H du pistolet,
        que sa bibliotheque de peripheriques convertissait en un
        peripherique d'ID FAH dans la table du port 1 (060FFA70). Juste
        apres, la conversion de la lecture directe (ID 25H) voyait l'ID
        changer, remettait la table a zero (boutons relaches, HCNT/VCNT a 0,
        0600AD5C -> 0600AAB4) et ignorait la lecture : ni la gachette ni
        Start n'etaient jamais vus. */
     if (m_pmode & 0x2) SmpcInternalVars->port1.size = 0;
     if (m_pmode & 0x8) SmpcInternalVars->port2.size = 0;
     /* 15-byte mode (00B), see SmpcApply15ByteMode. */
     if ((m_pmode & 0x3) == 0x0) SmpcApply15ByteMode(&SmpcInternalVars->port1);
     if ((m_pmode & 0xC) == 0x0) SmpcApply15ByteMode(&SmpcInternalVars->port2);
  }

  /* The two ports are sent one after the other as a single byte stream,
     32 bytes (OREG0-OREG31) per block. When the stream is longer (two
     6Player multitaps with 6 pads: 2 x 19 = 38 bytes, or 6 3D pads on one
     multitap: 1 + 6 x 7 = 43 bytes), SR.NPE (bit 5) tells the game that
     data remains, the game sends a "continue" request (IREG0 bit 7) and
     the next block starts where this one stopped, PDL = 0.
     SR: bit 7 = 1, bit 6 = PDL (first block), bit 5 = NPE (data remains),
     bits 3-0 = port modes. SMPC User's Manual ST-169-R1 p.49 and p.66
     (OREG full -> SR NPE, wait for continue; PDL only on the first block).

     Before: SR was 0xC0 on the first block and NPE never set, so the game
     never asked for the rest and what didn't fit in 32 bytes was lost
     (pads 5 and 6 of port 2 with two multitaps). The data of a port
     longer than 32 bytes was also copied again from its start (port->data
     without + offset) in the next block. */
  oregoffset = SmpcINTBACKCopyPort(&SmpcInternalVars->port1, oregoffset);
  oregoffset = SmpcINTBACKCopyPort(&SmpcInternalVars->port2, oregoffset);

  remaining = (SmpcInternalVars->port1.size > 0) || (SmpcInternalVars->port2.size > 0);
  SmpcRegs->SR = 0x80 | (firstData << 6) | (remaining << 5) | (SmpcInternalVars->resb << 4) | m_pmode;
  /* 1 = a "continue" request is awaited (SmpcINTBACK, SmpcSetTiming and
     SmpcINTBACKEnd test this value). */
  SmpcInternalVars->firstPeri = remaining ? 1 : 0;

/*
  Use this as a reference for implementing other peripherals
  // Port 1
  SmpcRegs->OREG[0] = 0xF1; //Port Status(Directly Connected)
  SmpcRegs->OREG[1] = 0xE3; //PeripheralID(Shuttle Mouse)
  SmpcRegs->OREG[2] = 0x00; //First Data
  SmpcRegs->OREG[3] = 0x00; //Second Data
  SmpcRegs->OREG[4] = 0x00; //Third Data

  // Port 2
  SmpcRegs->OREG[5] = 0xF0; //Port Status(Not Connected)
*/
}

//////////////////////////////////////////////////////////////////////////////

static void SmpcINTBACK(void) {
  intback_status_pending = 0;   /* l'acquisition du statut se termine ici */
  if (SmpcInternalVars->firstPeri == 1) {
     //in a continous mode.
      SMPCLOG("Continue on command SF %d\n", SmpcRegs->SF);
      SmpcINTBACKPeripheral();
      SmpcRegs->SF = (SmpcRegs->SR & 0x20)!=0;
      SMPCLOG("Continue on command now SF is %d\n", SmpcRegs->SF);
      ScuSendSystemManager();
      return;
  }
  /* Statut demande seulement si le quartet bas d'IREG0 est non nul (bit 0 :
     acquisition du statut). Les bits 7 et 6 d'IREG0 sont les demandes
     "continuer" et "interrompre" : un jeu peut deja ecrire IREG0 = 80 pendant
     que la commande attend son execution. L'ancien test (IREG0 != 0) prenait
     alors un INTBACK "peripheriques seuls" (IREG0 = 00, IREG1 = 08) pour une
     demande de statut, et renvoyait le statut au lieu des manettes
     (Finalist / 3D Mission Shooting : "Please insert a controller in control
     port 1"). Mednafen (ss/smpc.c, CMD_INTBACK) teste IREG[0] & 0xF, Ymir
     (smpc.cpp, INTBACK) IREG[0] == 0x01. */
  if (SmpcRegs->IREG[0] & 0x0F) {
      // Return non-peripheral data
      SMPCLOG("non peripheral require controlers %d\n", (SmpcRegs->IREG[1]&0x8)!=0);
      SmpcInternalVars->firstPeri = ((SmpcRegs->IREG[1] & 0x8) >> 3);
      for(int i=0;i<31;i++) SmpcRegs->OREG[i] = 0xff;
      /* SR bits 3-0 = P2MD/P1MD (IREG1 bits 7-4), cf. SmpcINTBACKPeripheral.
         L'ancien code y mettait IREG0 >> 4 (bits continuer/interrompre). */
      m_pmode = (SmpcRegs->IREG[1] >> 4) & 0x0F;
      SmpcINTBACKStatus();
      /* ST-169-R1 p.39: 0 1 PDE RESB, low nibble undefined. */
      SmpcRegs->SR = 0x40 | (SmpcInternalVars->firstPeri << 5) | (SmpcInternalVars->resb << 4);
      SmpcRegs->SF = (SmpcRegs->IREG[1]&0x8)!=0;
      ScuSendSystemManager();
      return;
  }
  if (SmpcRegs->IREG[1] & 0x8) {
      SMPCLOG("controlers only\n");
      m_pmode = (SmpcRegs->IREG[1] >> 4) & 0x0F;
      SmpcInternalVars->firstPeri = ((SmpcRegs->IREG[1] & 0x8) >> 3);
      SmpcINTBACKPeripheral();
      ScuSendSystemManager();
      SmpcRegs->SF = (SmpcRegs->SR & 0x20)!=0;
  }
  else {
    SMPCLOG("Nothing to do\n");
    SmpcRegs->SF = 0;
  }
}

//////////////////////////////////////////////////////////////////////////////

static void SmpcSETSMEM(void) {
   int i;

   for(i = 0;i < 4;i++)
      SmpcInternalVars->SMEM[i] = SmpcRegs->IREG[i];

   // language might have changed, let's store the new id
   SmpcInternalVars->languageid = SmpcInternalVars->SMEM[3] & 0xF;
   SmpcSaveBiosSettings();

   SmpcRegs->OREG[31] = 0x17;
}

//////////////////////////////////////////////////////////////////////////////

/* SETTIME (16h), ST-169-R1: IREG0-1 year (BCD), IREG2 day of week (bits 7-4,
   0 = Sunday) and month (bits 3-0, hexadecimal 1-Ch), IREG3 day, IREG4 hour,
   IREG5 minute, IREG6 second (BCD). The result of out of range values is
   undefined; they are ignored here. */
static int SmpcBcd(u8 v) {
   return (v >> 4) * 10 + (v & 0x0F);
}

static void SmpcSETTIME(void) {
   struct tm t;
   time_t target;
   const int wday = SmpcRegs->IREG[2] >> 4;

   SmpcRegs->OREG[31] = 0x16;
   /* During a movie the clock comes from the movie frame (SmpcMovieTime). */
   if (Movie.Status == Recording || Movie.Status == Playback)
      return;

   memset(&t, 0, sizeof(t));
   t.tm_year = SmpcBcd(SmpcRegs->IREG[0]) * 100 + SmpcBcd(SmpcRegs->IREG[1]) - 1900;
   t.tm_mon = (SmpcRegs->IREG[2] & 0x0F) - 1;
   t.tm_mday = SmpcBcd(SmpcRegs->IREG[3]);
   t.tm_hour = SmpcBcd(SmpcRegs->IREG[4]);
   t.tm_min = SmpcBcd(SmpcRegs->IREG[5]);
   t.tm_sec = SmpcBcd(SmpcRegs->IREG[6]);
   t.tm_isdst = -1;
   if (t.tm_year < 70 || t.tm_year > 200 || t.tm_mon < 0 || t.tm_mon > 11 ||
       t.tm_mday < 1 || t.tm_mday > 31 || t.tm_hour > 23 || t.tm_min > 59 ||
       t.tm_sec > 59 || wday > 6)
      return;

   target = mktime(&t); /* normalizes 30 February and computes tm_wday */
   if (target == (time_t)-1 || (s64)target < (s64)SmpcElapsedSeconds() ||
       (s64)target > (s64)0xFFFFFFFFu)
      return;

   SmpcInternalVars->basetime = (u32)((s64)target - SmpcElapsedSeconds());
   smpc_rtc_offset = (s64)target - (s64)time(NULL);
   smpc_wday_offset = (u8)((wday - t.tm_wday + 7) % 7);
   SmpcInternalVars->ste = 1;
   SmpcSaveRtc();
}

//////////////////////////////////////////////////////////////////////////////

static void SmpcNMIREQ(void) {
   SH2IntcSetNmi(MSH2);
   SmpcRegs->OREG[31] = 0x18;
}

//////////////////////////////////////////////////////////////////////////////

void SmpcResetButton(void) {
   smpc_reset_hold = SMPC_RESET_PRESS_VBLANKS;
}

/* Reset button, sampled at each V-Blank IN. ST-169-R1: SR bit 4 (RESB) shows
   the button "for each V-BLANK-IN" and can be read at any time (p.39, p.66).
   The NMI is only sent when reset is enabled (RESENAB) and, against contact
   bounce, once the button has been held for 3 V-Blank IN (p.33). With reset
   disabled RESB is the only sign of the press (p.34). Before, RESB was never
   set and the NMI was sent at once. */
static void SmpcResetButtonVBlankIN(void) {
   SmpcInternalVars->resb = (smpc_reset_hold > 0);
   if (smpc_reset_hold > 0) {
      if (smpc_reset_hold == SMPC_RESET_PRESS_VBLANKS - 2 && !SmpcInternalVars->resd)
         SH2IntcSetNmi(MSH2);
      smpc_reset_hold--;
   }
   SmpcRegs->SR = (u8)((SmpcRegs->SR & ~0x10) | (SmpcInternalVars->resb << 4));
}

//////////////////////////////////////////////////////////////////////////////

static void SmpcRESENAB(void) {
  SmpcInternalVars->resd = 0;
  SmpcRegs->OREG[31] = 0x19;
}

//////////////////////////////////////////////////////////////////////////////

static void SmpcRESDISA(void) {
  SmpcInternalVars->resd = 1;
  SmpcRegs->OREG[31] = 0x1A;
}

//////////////////////////////////////////////////////////////////////////////

/* Une commande SMPC passe par DEUX etapes, d'ou deux switch distincts (ce ne
   sont pas des doublons) :
     1. SmpcSetTiming()  -- a l'ecriture de COMREG : OREG31 = code de la
        commande, et delai (timing, en us) avant la fin ;
     2. processCommand() -- quand le delai est ecoule (SmpcExec) : effet de la
        commande, puis SF = 0.
   MSHON (00H) n'a aucun effet autre que l'acquittement. CDON/CDOFF ne font
   que suivre le signal CDRES rendu par INTBACK (ST-169-R1 p.40). */
static void processCommand(void) {
  switch(SmpcRegs->COMREG) {
     case 0x0:
        SMPCLOG("smpc\t: MSHON (acknowledge only)\n");
        SmpcRegs->OREG[31]=0x0;
        SmpcRegs->SF = 0;
        break;
     case 0x2:
        SMPCLOG("smpc\t: SSHON\n");
        SmpcSSHON();
        SmpcRegs->SF = 0;
        break;
     case 0x3:
        SMPCLOG("smpc\t: SSHOFF\n");
        SmpcSSHOFF();
        SmpcRegs->SF = 0;
        break;
     case 0x6:
        SMPCLOG("smpc\t: SNDON\n");
        SmpcSNDON();
        SmpcRegs->SF = 0;
        break;
     case 0x7:
        SMPCLOG("smpc\t: SNDOFF\n");
        SmpcSNDOFF();
        SmpcRegs->SF = 0;
        break;
     case 0x8:
        SMPCLOG("smpc\t: CDON\n");
        SmpcInternalVars->cdres = 0;
        SmpcRegs->SF = 0;
        break;
     case 0x9:
        SMPCLOG("smpc\t: CDOFF\n");
        SmpcInternalVars->cdres = 1;
        SmpcRegs->SF = 0;
        break;
     case 0xD:
        SMPCLOG("smpc\t: SYSRES (machine reset at next frame)\n");
        SmpcSYSRES();
        SmpcRegs->SF = 0;
        break;
     case 0xE:
        SMPCLOG("smpc\t: CKCHG352\n");
        SmpcCKCHG352();
        SmpcRegs->SF = 0;
        break;
     case 0xF:
        SMPCLOG("smpc\t: CKCHG320\n");
        SmpcCKCHG320();
        SmpcRegs->SF = 0;
        break;
     case 0x10:
        SMPCLOG("smpc\t: INTBACK\n");
        SmpcINTBACK();
        break;
     case 0x16:
        SMPCLOG("smpc\t: SETTIME\n");
        SmpcSETTIME();
        SmpcRegs->SF = 0;
        break;
     case 0x17:
        SMPCLOG("smpc\t: SETSMEM\n");
        SmpcSETSMEM();
        SmpcRegs->SF = 0;
        break;
     case 0x18:
        SMPCLOG("smpc\t: NMIREQ\n");
        SmpcNMIREQ();
        SmpcRegs->SF = 0;
        break;
     case 0x19:
        SMPCLOG("smpc\t: RESENAB\n");
        SmpcRESENAB();
        SmpcRegs->SF = 0;
        break;
     case 0x1A:
        SMPCLOG("smpc\t: RESDISA\n");
        SmpcRESDISA();
        SmpcRegs->SF = 0;
        break;
     default:
        printf("smpc\t: Command %02X not implemented\n", SmpcRegs->COMREG);
        break;
  }
}

/* Time the SMPC needs to read the control ports for an INTBACK, in
 * microseconds (the unit of SmpcInternalVars->timing, see the SMPC column of
 * cycles[] in yabause.c: about 64 per 64 us line).
 *
 * Mednafen (ss/smpc.c, CMD_INTBACK job routine), in SMPC clocks (4 MHz):
 * JR_EAT(120) once, then per port JR_EAT(380) plus the ID read (TH/TR set
 * twice, JR_EAT(50) each); a Saturn digital pad then reads 2 more nibbles
 * (2 x 50), JR_EAT(30) and writes 8 nibbles (8 x 21); an empty port only
 * writes its "no peripheral" nibbles. One pad + one empty port is about
 * 1420 clocks, ~355 us, during which SF stays at 1. Other peripherals take
 * longer; the pad figure is used for them, which is enough for SF.
 *
 * Kronos ended the command at the first SMPC step of the line after V-Blank
 * OUT, ~60 us after it. Batman Forever: The Arcade Game (Saturn) issues the
 * INTBACK at V-Blank IN, copies every SMPC report into a ring of 32-byte
 * slots and resets the ring index in its V-Blank OUT handler (0602E670)
 * only when SF = 0, i.e. when no report is still coming. The pad report
 * must then land in slot 1, the one its parser (0602E1C8) reads; with SF
 * already 0, the index was reset and the pad report went to slot 0: the
 * parser kept reading a stale slot and no button ever registered.
 *
 * SMPC User's Manual (ST-169-R1) : "The INTBACK command begins collecting
 * peripheral data at V-BLANK-OUT" (p.17) et "The INTBACK command terminates
 * at the time peripheral data collection is finished" (p.56) ; la duree
 * "varies depending on the type and number of peripherals" (p.56) et n'est
 * pas chiffree (INTBACK : "minimum TBD to maximum TBD", p.42-43). SF (OREG31)
 * vaut 1 tant que la commande s'execute (p.35). Le manuel confirme donc que
 * SF reste a 1 apres le V-Blank OUT ; la duree de ~355 us vient de Mednafen.
 * Un port vide est reconnu a son octet d'etat F0H : multitap ID FH ("not
 * connected at all") et 0 connecteur ("Not connected"), Tables 3.5 et 3.6.
 *
 * Exception : les jeux de SmpcLegacyIntbackDBList (utils/src/db.c) gardent
 * l'ancienne fin (premiere etape SMPC de la ligne qui suit le V-Blank OUT).
 * Voir SmpcSetLegacyIntbackTiming(). */
static int SmpcLegacyIntbackTiming = 0;

/* Appele au chargement de chaque jeu (yabause.c) avec le resultat de
 * DBLookupLegacySmpcIntbackTiming(). */
void SmpcSetLegacyIntbackTiming(int on)
{
   SmpcLegacyIntbackTiming = on;
}

/* SMPC clocks to read one port. Direct connection: the pad figure, as
   before. Multitap (port status connectors 2H-FH, ST-169-R1 Table 3.5):
   each tap is read in turn, so each connected tap costs the pad figure and
   each empty tap (ID FFH) the "no peripheral" figure. Before, a multitap
   was counted as one pad: with 6 pads on each port, SF fell to 0 about 4
   times too early. The per-tap cost is the Mednafen pad figure; the
   multitap handshake itself is not counted (no figure in the manual, which
   only says that the time "varies depending on the type and number of
   peripherals", p.56). */
static s32 SmpcPortAcquireClocks(const PortData_struct * port)
{
   const s32 port_base = 380 + 2 * 50;           /* port start + ID read */
   const s32 pad_data = 2 * 50 + 30 + 8 * 21;    /* digital pad data */
   const s32 empty_data = 2 * 21;                /* "no peripheral" */
   const u8 status = port->data[0];
   int count, i, off;
   s32 clocks = port_base;

   if (status == 0xF0)
      return clocks + empty_data;
   count = status & 0x0F;
   if ((status & 0xF0) == 0xF0 || count < 2)
      return clocks + pad_data;                  /* direct connection */

   off = 1;
   for (i = 0; i < count && off < port->size; i++)
   {
      const u8 id = port->data[off];
      if (id == 0xFF || (id & 0xF0) == 0xF0)
      {
         clocks += empty_data;
         off += 1;
      }
      else if ((id & 0x0F) == 0)
      {
         clocks += pad_data;
         off += 2 + port->data[off + 1];
      }
      else
      {
         clocks += pad_data;
         off += 1 + (id & 0x0F);
      }
   }
   return clocks;
}

static s32 SmpcPeripheralAcquireTime(void)
{
   s32 clocks = 120;
   if (SmpcLegacyIntbackTiming)
      return 1;   /* SmpcLegacyIntbackDBList : fin a la ligne suivante */
   /* Port en mode 0 octet : il n'est pas lu (ST-169-R1 Figure 3.13). */
   if ((m_pmode & 0x3) != 0x3) clocks += SmpcPortAcquireClocks(&PORTDATA1);
   if ((m_pmode & 0xC) != 0xC) clocks += SmpcPortAcquireClocks(&PORTDATA2);
   return (clocks + 3) / 4;                      /* 4 SMPC clocks per us */
}

void SmpcExec(s32 t) {
  /* Remise a zero du debut de CKCHG faite ici, hors de l'ecriture de COMREG
     par le SH-2 (on ne remet pas le SCU et les VDP a zero au milieu d'une
     instruction), au pas de ligne suivant. */
  if (ckchg_start_pending) {
    ckchg_start_pending = 0;
    SmpcCKCHGStart();
  }
  /* Fin differee de l'INTBACK abandonne au V-Blank IN (voir SmpcINTBACKEnd). */
  if (intback_sf_clear_pending && (yabsys.LineCount != intback_sf_clear_line)) {
    intback_sf_clear_pending = 0;
    SmpcRegs->SF = 0;
  }
  if (intback_wait_for_vblankout != 0)
  {
    /* Un decompte par trame (SmpcExec peut etre appele plusieurs fois sur
       la meme ligne). 1 = jusqu'au prochain V-Blank OUT ; CKCHG demande 2
       sans decompter la trame en cours, soit 2 a 3 trames comme Mednafen,
       avec toujours au moins un V-Blank OUT apres la remise a zero. */
    if ((yabsys.LineCount == yabsys.MaxLineCount - 1) &&
        (vblankout_wait_frame != yabsys.frame_count))
    {
      vblankout_wait_frame = yabsys.frame_count;
      intback_wait_for_vblankout--;
      if (intback_wait_for_vblankout <= 0) {
        intback_wait_for_vblankout = 0;
        intback_deferred_before_vbin = 0;
        /* INTBACK: the peripheral data are read only now, after the
           V-Blank, and reading the ports takes time: SF stays at 1 until
           it is done (see SmpcPeripheralAcquireTime). CKCHG ends here. */
        SmpcInternalVars->timing = (SmpcRegs->COMREG == 0x10) ? SmpcPeripheralAcquireTime() : 1;
        SMPCLOG("Intback after vblank out\n");
      }
    }
  }
  if (SmpcInternalVars->timing > 0) {
    SmpcInternalVars->timing -= t;
    if (SmpcInternalVars->timing <= 0) {
        SMPCLOG("Command due to timing %d (%d)\n", SmpcInternalVars->timing, yabsys.LineCount);
        processCommand();
    }
  }
}

//////////////////////////////////////////////////////////////////////////////



/* Appele au V-Blank IN : fin de la fenetre d'un INTBACK.
   ST-162 (System Library User's Guide, 4.2.3) : les donnees qui n'ont pas pu
   etre acquises au V-Blank IN qui suit l'INTBACK "ne peuvent plus etre
   acquises ensuite". Un INTBACK dont le rapport de statut a ete rendu mais
   qui attend encore une demande "continuer" (firstPeri != 0) est donc abandonne
   lui aussi, pas seulement une commande en cours d'execution. Sans ca, le
   prochain INTBACK du jeu etait pris pour la suite de l'ancien et renvoyait les
   manettes au lieu du statut (Discworld). Meme comportement que Mednafen
   (ss/smpc.c, PendingVB -> AbortJR) et Ymir (SMPC::TriggerVBlankIN). */
void SmpcINTBACKEnd(void) {
  SmpcResetButtonVBlankIN();
  if (SmpcRegs->COMREG != 0x10) return;
  /* Acquisition du statut en cours : elle se termine normalement. Seule la
     lecture des manettes est abandonnee au V-Blank IN (ci-dessous). Avec
     l'ancienne duree de 18 us, un statut ne pouvait presque jamais etre en
     cours au V-Blank IN ; avec les ~300 us du manuel, un INTBACK ecrit dans
     les 5 dernieres lignes avant le V-Blank IN aurait ete abandonne sans
     resultat ni interruption. */
  if (intback_status_pending) return;
  /* INTBACK ecrit dans la V-Blank, juste avant cet appel : il attend le
     V-Blank OUT suivant, il n'est pas en retard. */
  if (intback_deferred_before_vbin) {
    intback_deferred_before_vbin = 0;
    return;
  }
  if ((SmpcRegs->SF != 0) || (SmpcInternalVars->timing>0) || (intback_wait_for_vblankout != 0)) {
      SMPCLOG("Intback Abort %d\n", SmpcInternalVars->timing);
      /* End command without interrupt - not enough time.
         SF ne retombe pas a l'instant du V-Blank IN : le SMPC doit d'abord
         voir le front et abandonner la lecture (Mednafen, ss/smpc.c :
         PendingVB -> AbortJR, SMPC_EAT_CLOCKS(87) avant SF = false, soit
         ~22 us). Le gestionnaire V-Blank IN du jeu, pris au meme moment,
         lit donc encore SF = 1.
         Discworld en depend : son gestionnaire V-Blank IN ne lance un
         nouvel INTBACK que si SF = 0, et son gestionnaire V-Blank OUT ne
         remet son compteur de rapports a zero que si SF = 0. Avec un SF
         efface avant le gestionnaire V-Blank IN, un nouvel INTBACK
         repartait aussitot, SF valait 1 a chaque V-Blank OUT, le compteur
         restait bloque a 4 et plus aucune demande "continuer" n'etait
         envoyee : SF restait a 1 et le programme principal, qui attend
         SF = 0 en 06015A84, ne repartait jamais (ecran noir).
         SF est donc efface une ligne plus tard (SmpcExec), sauf si une
         nouvelle commande est ecrite entre-temps. */
      intback_sf_clear_pending = 1;
      intback_sf_clear_line = yabsys.LineCount;
      SmpcInternalVars->timing = -1;
      intback_wait_for_vblankout = 0; // ne pas executer l'INTBACK abandonne au V-Blank OUT
  }
  if (SmpcInternalVars->firstPeri != 0) {
      SMPCLOG("Intback timeout: pending continue dropped\n");
      SmpcInternalVars->firstPeri = 0;
      SmpcInternalVars->port1.size = 0;
      SmpcInternalVars->port2.size = 0;
  }
}

//////////////////////////////////////////////////////////////////////////////


u8 FASTCALL SmpcReadByte(SH2_struct *context, u8* mem, u32 addr) {
   addr &= 0x7F;
   if (addr == 0x063) {
     /* SF : seul le bit 0 est defini en lecture. ST-169-R1 (SMPC User's
      * Manual) p.6 : "During read, all bits except bit0 are undefined."
      * Les bits 7-1 sont ceux du bus, soit la derniere valeur ecrite dans un
      * registre du SMPC (bustmp, mis a jour par SmpcWriteByte uniquement),
      * comme dans Ymir (smpc.cpp, ReadSF : SF | (m_busValue & 0xFE),
      * m_busValue n'etant mis a jour qu'en ecriture).
      *
      * L'ancien code prenait les bits 7-1 dans la derniere valeur ecrite dans
      * SF lui-meme (toujours 01H), si bien qu'une lecture de SF valait 00H ou
      * 01H, et en ecrasant bustmp il modifiait aussi le bus vu par les
      * lectures suivantes.
      *
      * Pro Yakyuu Greatest Nine '97 Make Miracle : sa fonction d'envoi de
      * commande (060050C8) compare l'octet entier a 01H, le relit une fois,
      * puis boucle sur un "bt" vers lui-meme sans plus relire SF. Appelee
      * pendant l'INTBACK lance au V-Blank IN (dernier ecrit : COMREG = 10H),
      * elle lisait 01H deux fois et ne sortait plus de la boucle (ecran noir
      * apres le second "Now Loading"). Avec le bus, la lecture vaut 11H et le
      * jeu poursuit. */
     u8 val = (u8)((bustmp & 0xFE) | (SmpcRegs->SF & 0x01));
     SMPCLOG("Read SMPC[0x63] 0x%x %d\n", val, yabsys.LineCount);
     return val;
   }
   /* Stunner / Virtua Gun en mode direct (STTECH41 section 3) : lecture
    * de PDR avec l'etat COURANT des lignes, quel que soit DDR.
    *
    * Chaque ligne du port lit ce que le SH-2 y ecrit si elle est en sortie
    * (bit de DDR a 1), sinon ce que le pistolet presente (bit de DDR a 0) :
    *  - bit 6 : latch externe (lumiere) ; en sortie, c'est TH ;
    *  - bit 5 : Start, bit 4 : Trigger (STTECH41 "Reading Buttons") ;
    *  - bits 3-0 : identifiant. STTECH41 ("Reading the Stunner ID in SH2
    *    Direct Mode", DDR = 40H) donne ID3 = BIT3|BIT2 avec TH=1,
    *    ID2 = BIT1|BIT0 avec TH=1, ID1 = BIT3|BIT2 avec TH=0 ; l'ID AH
    *    impose BIT3|BIT2 = 1 et BIT1|BIT0 = 0 pour les deux valeurs de TH :
    *    le pistolet presente toujours 1100B (port->data[2] bits 3-0 = CH).
    * Le bit 7 n'est pas une ligne du port : c'est celui qui a ete ecrit.
    *
    * Ancien code :
    *  - DDR = 00H : rendait la valeur memorisee lors de la derniere
    *    ECRITURE de 7FH dans PDR. Crime Patrol ecrit 7FH une fois puis ne
    *    fait que lire : gachette jamais vue.
    *  - DDR = 40H : rendait la valeur calculee par do_th_mode() lors de la
    *    derniere ecriture de PDR, avec Trigger/Start figes et le bit 6 (TH,
    *    en sortie) a 0 s'il venait d'une ecriture faite en mode 00H. Virtua
    *    Cop ecrit PDR1 = 7FH une seule fois (0600A8C8), puis bascule chaque
    *    trame DDR1 entre 40H et 00H (0600A876) et lit PDR1 dans les deux
    *    modes (0600A8EC) : il ne voyait ni la gachette ni Start. */
   if (addr == 0x75 || addr == 0x77) {
     const int p = (addr == 0x77);
     PortData_struct *port = p ? &PORTDATA2 : &PORTDATA1;
     if ((port->data[0] == 0xA0) && (port->data[1] == PERGUN)) {
       const u8 ddr = SmpcRegs->DDR[p] & 0x7F;
       const u8 lines = (u8)((port->data[2] & 0x70) | 0x0C);
       u8 val = (u8)((m_pdr_out[p] & 0x80) | (m_pdr_out[p] & ddr) | (lines & ~ddr & 0x7F));
       SMPCLOG("Read SMPC[0x%x] gun = 0x%x (DDR %02x)\n", addr, val, ddr);
       return val;
     }
   }
   if (addr == 0x77){
     //PDR2
    if((SmpcRegs->DDR[1] & 0x7F) == 0x18) {
     u8 val = (((0x67 & ~0x19) | 0x18 | (eeprom_do_read()<<0)) & ~SmpcRegs->DDR[1]) | m_pdr2_readback;
     return val; //Shall use eeprom normally look at mame stv driver
   } else {
     return SmpcRegsT[addr >> 1];
   }
   }
   if (addr == 0x75){
     //PDR1
     if ((SmpcRegs->DDR[0] & 0x7F) == 0x3f) {
       u8 val = (((0x40 & 0x40) | 0x3f) & ~SmpcRegs->DDR[0]) | m_pdr1_readback;
       return val;
     } else {
       return SmpcRegsT[addr >> 1];
     }
   }

   SMPCLOG("Read SMPC[0x%x] = 0x%x (%d %d)\n",addr, SmpcRegsT[addr >> 1], yabsys.LineCount, yabsys.DecilineCount);
   return SmpcRegsT[addr >> 1];
}

//////////////////////////////////////////////////////////////////////////////

u16 FASTCALL SmpcReadWord(SH2_struct *context, u8* mem, USED_IF_SMPC_DEBUG u32 addr) {
   /* SMPC registers sit on the odd bytes of the bus (SMPC User's Manual
      ST-169-R1: 8-bit registers at odd addresses), so a word read at an even
      address reaches the odd byte addr|1. Decathlete reads PDR2 with
      "mov.w @0x20100076" (09B354): this handler returned 0, so PDR2 bits 1-2
      read 0 and SERVICE/TEST were never seen in the game's own test menu.
      Same principle as IOPortReadWord() in peripheral.c. */
   SMPCLOG("smpc\t: SMPC register read word - %08X\n", addr);
   return SmpcReadByte(context, mem, addr | 1);
}

//////////////////////////////////////////////////////////////////////////////

u32 FASTCALL SmpcReadLong(SH2_struct *context, u8* mem, USED_IF_SMPC_DEBUG u32 addr) {
   /* Two word accesses, each reaching its odd byte. */
   SMPCLOG("smpc\t: SMPC register read long - %08X\n", addr);
   {
      u32 hi = SmpcReadByte(context, mem, (addr & ~3u) | 1);
      u32 lo = SmpcReadByte(context, mem, (addr & ~3u) | 3);
      return (hi << 16) | lo;
   }
}

//////////////////////////////////////////////////////////////////////////////

static void SmpcSetTiming(void) {
   /* SMPC User's Manual (ST-169-R1) p.21 : "Result parameter OREG31 is set
      when the SMPC begins command processing. The command code is output to
      OREG31." Chaque fiche de commande (chapitre 2) donne OREG31 = code de la
      commande, y compris pour les commandes de type A et B qui ne rendent
      aucun autre resultat (Table 2.4 : "except for OREG31"). SSHON (02H),
      SSHOFF (03H), CDON (08H), CDOFF (09H), CKCHG352 (0EH) et CKCHG320 (0FH)
      laissaient OREG31 a la valeur de la commande precedente. L'INTBACK
      (10H) garde son traitement propre ci-dessous : il passe aussi par ici
      pour une demande "continuer", et les donnees peripheriques peuvent
      ecraser OREG31. */
   if (SmpcRegs->COMREG != 0x10)
      SmpcRegs->OREG[31] = SmpcRegs->COMREG;
   switch(SmpcRegs->COMREG) {
      /* Execution times of ST-169-R1 Tables 2.1 to 2.3 (p.12), in us. */
      case 0x0:
         SmpcInternalVars->timing = 30;
         return;
      case 0x8:
      case 0x9:
         SmpcInternalVars->timing = 40;
         return;
      case 0xD:
        // [FIX] SYSRES n'est PAS un changement d'horloge : il ne doit ni stopper
        // le thread audio (SmpcPreCKCHG/ScspHalt) ni prendre les 100 ms du CKCHG.
        // Avant, il etait groupe avec 0xE/0xF -> le son etait gele ~100 ms a
        // chaque SYSRES (qui n'est qu'un no-op acquittant via OREG[31]).
         SmpcInternalVars->timing = 1;
         return;
      case 0xE:
      case 0xF:
        // [TEST mednafen] CKCHG : synchroniser la FIN de la commande (et donc le
        // NMI au SH-2 maitre, envoye dans SmpcCKCHG352/320) sur le vblank-out,
        // comme Mednafen : "Synchronize end of SMPC clock change commands to
        // beginning of vsync instead of beginning of vblank, per tests on a SS".
        // Sur le vrai materiel le SH-2 maitre recoit le NMI a une frontiere de
        // frame ; l'envoyer ~0.37 ms apres la commande (ancien timing=400, non
        // aligne) peut faire tourner le handler NMI (qui recharge le driver son)
        // a un mauvais moment -> le M68K reste coince dans sa boucle d'attente
        // (= le hang de la version USA d'Independence Day, corrige cote Mednafen
        //  dans le meme lot que ce fix de timing CKCHG).
        // On NE halte PAS le thread audio (pas de SmpcPreCKCHG) : le SCSP est sur
        // un quartz independant et n'est pas reinitialise ici, donc rien a
        // proteger, et on evite un trou de son pendant l'attente du vblank.
         // Remise a zero de VDP1/VDP2/SCU au debut de la commande, NMI apres
         // deux trames completes (voir SmpcCKCHGStart, ordre de Mednafen).
         ckchg_start_pending = 1;
         intback_wait_for_vblankout = 2;
         vblankout_wait_frame = yabsys.frame_count;
         SmpcInternalVars->timing = 0;
         SmpcRegs->SF = 1;
         return;
      case 0x10:
          if (SmpcInternalVars->firstPeri == 1) {
            //Continue
            /* Next block of peripheral data already read (SR.NPE was set,
               see SmpcINTBACKPeripheral): only the OREG are refilled, there
               is no new port read to wait for, even during the V-Blank. The
               wait for V-Blank OUT below is for the continue that follows
               the status report (the peripheral read starts at V-Blank OUT). */
            if ((SmpcInternalVars->port1.size > 0) || (SmpcInternalVars->port2.size > 0)) {
              SmpcInternalVars->timing = 15;
            }
            else if (SmpcIntbackInVBlank()) {
              SMPCLOG("Continue on read for peri 1 - wait for vblankout\n");
              SmpcIntbackWaitVBlankOUT();
            }
            else {
              SmpcInternalVars->timing = 15;
            }
          } else {
            // Calculate timing based on what data is being retrieved

            /* Acquisition du statut. SMPC User's Manual (ST-169-R1) p.17 :
               "SMPC status acquisition ends approximately 300 us after
               INTBACK command issue, and a SMPC interrupt request is sent".
               timing est en microsecondes (colonne SMPC de cycles[],
               yabause.c : ~64 par ligne de 64 us). L'ancienne valeur, 18
               ("4.5ms => 18" dans le commentaire), valait donc 18 us, environ
               16 fois trop peu. La lecture des manettes qui suit le statut
               (IREG1.PEN = 1) commence plus tard, au V-Blank OUT, apres la
               demande "continuer" du SH-2 (p.17 et p.56).
               Le statut n'est pas abandonne au V-Blank IN : voir
               intback_status_pending et SmpcINTBACKEnd(). */
            /* Same test as SmpcINTBACK(): IREG0 bits 3-0 ask for the status.
               Before, only 01H had the status time here, so the Print Club
               (IREG0 = FFH) status took 10 us and could be dropped at
               V-Blank IN. */
            if (SmpcRegs->IREG[0] & 0x0F)
            {
               SmpcInternalVars->timing = SMPC_INTBACK_STATUS_TIME;
               intback_status_pending = 1;
            }
            else if (SmpcRegs->IREG[1] & 0x8)
            {
               //peripheral only
               //In case of Vblank - wait for Vblankout
               if (SmpcIntbackInVBlank()) {
                 SMPCLOG("Peripheral only - wait for vblankout\n");
                 SmpcIntbackWaitVBlankOUT();
               }
               else {
                 SmpcInternalVars->timing = 272;
               }
            }
            else SmpcInternalVars->timing = 10;
         }
         SmpcRegs->OREG[31] = 0x10;
         return;
      case 0x16:
         SmpcInternalVars->timing = 70; /* SETTIME: 70 us, ST-169-R1 */
         return;
      case 0x17:
         SmpcInternalVars->timing = 40;
         return;
      case 0x2:
      case 0x3:
         /* SSHON / SSHOFF : 30 us minimum (ST-169-R1 Table 2.1 et fiches
            NO. 2 et 3 ; le maximum n'est pas donne). timing est en us
            (colonne SMPC de cycles[], yabause.c). Kronos les terminait en
            1 us. */
         SmpcInternalVars->timing = 30;
         return;
      case 0x6:
      case 0x7:
      case 0x18:
      case 0x19:
      case 0x1A:
         SmpcInternalVars->timing = 30;
         return;
      default:
         SMPCLOG("smpc\t: unimplemented command: %02X\n", SmpcRegs->COMREG);
         SmpcRegs->SF = 0;
         break;
   }
}

//////////////////////////////////////////////////////////////////////////////

/* Mega Drive peripheral ID of the peripheral on a port, read in SH-2
   direct mode with TH as output (DDR 40H). ST-169-R1 3.4 (p.86-89):
     ID3 = R # L (TH=1), ID2 = D # U (TH=1),
     ID1 = R # L (TH=0), ID0 = D # U (TH=0),
   Table 3.24: SATURN Standard PAD = BH, SEGA Mouse = 3H, SATURN Analog
   Joystick = 5H, SATURN Keyboard = 5H, SATURN Multitap = 5H. The 5H
   peripherals answer D,U = 0,1 for both TH values (p.89, 3-line handshake
   method). Stunner = AH (STTECH41 section 3: BIT3|BIT2 = 1, BIT1|BIT0 = 0
   for both TH values).
   Returned here: bits 7-4 = R L D U with TH = 1, bits 3-0 = R L D U with
   TH = 0. World Heroes Perfect looks for a SATURN pad (BH).
   Before, do_th_mode() returned the pad (BH) for everything but the gun,
   while the DDR write returned 5H (71H) for the 3D pad and the keyboard,
   3H (70H) for the mouse, and for a wheel, Mission Stick or Twin Sticks
   left PDR1 unchanged on port 1 but returned A0H (bit 7 set, not a port
   value) on port 2. The 3D Control Pad is in analog mode here (ID 16H), so
   5H like the analog joystick. */
static u8 SmpcDirectModeId(const PortData_struct * port)
{
  const u8 status = port->data[0];
  u8 md;

  if (status == 0xA0 && port->data[1] == PERGUN)
     md = 0xA;
  else if (status == 0xF1)
  {
     switch (port->data[1]) {
        case PERPAD:   md = 0xB; break;
        case PERMOUSE: md = 0x3; break;
        default:       md = 0x5; break;   /* analog devices, keyboard */
     }
  }
  else
     md = 0x5;   /* multitap (16H), unknown device (as before: 71H) */

  if (md == 0x5)
     return 0x11;                         /* D,U = 0,1 for TH = 1 and 0 */
  return (u8)((((md & 0x8) ? 0xC : 0) | ((md & 0x4) ? 0x3 : 0)) << 4 |
              (((md & 0x2) ? 0xC : 0) | ((md & 0x1) ? 0x3 : 0)));
}

u8 do_th_mode(u8 val, PortData_struct* port)
{
   const u8 id = SmpcDirectModeId(port);

   /* TR and TL read 1 (bits 5-4), TH reads back what was written. */
   if (val & 0x40)
      return 0x70 | (id >> 4);
   return 0x30 | (id & 0xF);
}

//////////////////////////////////////////////////////////////////////////////

/* Direct mode (PDR/DDR) read-back of a port with NOTHING plugged in.
 *
 * The port lines are pulled up, so every line the SMPC does not drive
 * (DDR bit = 0) reads as 1; the lines it drives read back what was written.
 * Mednafen (ss/smpc.c, UpdateIOBus + IODevice_base_UpdateBus): the bus of an
 * empty port is (DataOut | ~DataDir) & 0x7F. PERCore marks an empty port with
 * port status F0h (direct connection, no peripheral, PerPortReset()).
 *
 * The TH (DDR 40h) and TH/TR (DDR 60h) paths below answered for an empty
 * port as if a pad were there: do_th_mode() returns the pad ID CFh for any
 * port, and the TH/TR nibbles came from the port's data bytes, left at 0 -
 * all buttons "pressed", pad data being active low.
 *
 * Heisei Tensai Bakabon (T-17001G) reads both pads in direct mode (06006A..,
 * loop 060051F4) and soft-resets when a pad holds A+B+C and presses Start
 * (06006C16-06006C38, jsr 06004000). With port 2 empty it saw 1FFFh, every
 * button, and jumped back to its entry point every time: the disc access
 * sequence restarted forever and the screen stayed black. */
static INLINE int SmpcPortIsEmpty(PortData_struct *port)
{
   return port->data[0] == 0xF0;
}
static INLINE u8 SmpcEmptyPortRead(u8 val, u8 ddr)
{
   ddr &= 0x7F;
   return (u8)((val & 0x80) | (val & ddr) | (~ddr & 0x7F));
}

/* Reads the host controllers for a game that polls its pads itself in the
   TH/TR direct mode (DDR 60h). Such a game may never send an INTBACK, and
   the INTBACK, the TH mode (DDR 40h) and the gun were the only places that
   called PERCore->HandleEvents(). With a host controller core that has to be
   polled (SDL, DirectInput, Linux and Mac joystick), the buttons were then
   never read: the controls did nothing. The keyboard of the Qt port was not
   affected (PerKeyDown() is called from the window events).
   Once per frame, at the first access: the four reads of a pad then see the
   same state, and the host is not polled at every PDR write. */
static void SmpcPollDirectInput(void)
{
   if (smpc_direct_poll_frame == yabsys.frame_count)
      return;
   smpc_direct_poll_frame = yabsys.frame_count;
   if (PERCore)
      PERCore->HandleEvents();
}

/* Peripherals that are read with the 3-line handshake (ST-169-R1 p.87):
   everything directly connected but the standard pad (Saturn mouse, analog
   devices, keyboard) and the 6P multitap. The standard pad uses the TH/TR
   method; the gun and an empty port are handled elsewhere. */
static int SmpcPortUsesHandshake(const PortData_struct * port)
{
   const u8 status = port->data[0];

   if (status == 0xF1)
      return port->data[1] != PERPAD;
   return (status & 0xF0) == 0x10;   /* multitap */
}

static void SmpcHandshakePut(SmpcHandshake * hs, u8 nibble)
{
   if (hs->len < SMPC_HS_MAX)
      hs->nibble[hs->len++] = nibble & 0xF;
}

static void SmpcHandshakePutByte(SmpcHandshake * hs, u8 val)
{
   SmpcHandshakePut(hs, val >> 4);
   SmpcHandshakePut(hs, val);
}

/* Start of a data request (TH goes to 0): takes a copy of the port data, so
   that the whole sequence describes one state of the peripheral.
   - Saturn mouse, Table 3.29 (p.93): BH, FH, FH, then flags, buttons, X, Y.
   - Analog joystick and keyboard, Tables 3.37 and 3.38 (p.98, p.100): 1H,
     then the SATURN peripheral ID and its data, then 0H, 1H.
   - 6P multitap, Table 3.39 (p.103): 1H, 0H, the port status (16H), 0H, then
     the ID and data of each connector (FFH when empty), then 0H, 1H. */
static void SmpcHandshakeStart(SmpcHandshake * hs, PortData_struct * port)
{
   int i;
   const int size = (port->size < sizeof(port->data)) ? (int)port->size : (int)sizeof(port->data);

   /* As for an INTBACK read: next keyboard code, then mouse counters. */
   PerKeyboardUpdate(port);

   hs->len = 0;
   hs->pos = 0;
   hs->tr = 0x20;
   hs->active = 1;

   if (port->data[0] == 0xF1 && port->data[1] == PERMOUSE) {
      SmpcHandshakePut(hs, 0xB);
      SmpcHandshakePut(hs, 0xF);
      SmpcHandshakePut(hs, 0xF);
      for (i = 2; i < size; i++)
         SmpcHandshakePutByte(hs, port->data[i]);
   } else {
      SmpcHandshakePut(hs, 0x1);
      if (port->data[0] != 0xF1) {
         SmpcHandshakePut(hs, 0x0);
         SmpcHandshakePutByte(hs, port->data[0]);
         SmpcHandshakePut(hs, 0x0);
      }
      for (i = 1; i < size; i++)
         SmpcHandshakePutByte(hs, port->data[i]);
      SmpcHandshakePut(hs, 0x0);
      SmpcHandshakePut(hs, 0x1);
   }

   PerFlush(port);
}

/* Value read in PDR after the SH-2 has written val (DDR 60H: TH = bit 6,
   TR = bit 5, both outputs). TH = 1: idle, D3-D0 give the first half of the
   Mega Drive ID (0H mouse, 1H for the 5H peripherals); the mouse reset
   request is acknowledged by TL following TR (Table 3.28). TH = 0: each
   change of TR gives the next nibble, and TL takes the value of TR as the
   acknowledge. */
static u8 SmpcHandshakeWrite(int p, PortData_struct * port, u8 val)
{
   SmpcHandshake * hs = &smpc_hs[p];
   const u8 tr = val & 0x20;
   u8 tl, data;

   if (val & 0x40) {
      const int mouse = (port->data[0] == 0xF1 && port->data[1] == PERMOUSE);
      hs->active = 0;
      data = mouse ? 0x0 : 0x1;
      tl = mouse ? (u8)(tr >> 1) : 0x10;
   } else {
      if (!hs->active)
         SmpcHandshakeStart(hs, port);
      if (tr != hs->tr) {
         hs->tr = tr;
         if (hs->pos + 1 < hs->len)
            hs->pos++;
      }
      data = hs->nibble[hs->pos];
      tl = (u8)(tr >> 1);
   }
   return (u8)((val & 0xE0) | tl | data);
}

void FASTCALL SmpcWriteByte(SH2_struct *context, u8* mem, u32 addr, u8 val) {
   if(!(addr & 0x1)) return;
   addr &= 0x7F;
   bustmp = val;
   if (addr == 0x1F) {
      //COMREG
      SmpcRegsT[0xF] = val&0x1F;
   } else
     SmpcRegsT[addr >> 1] = val;
      SMPCLOG("Write SMPC[0x%x] = 0x%x SF = 0x%x (%d %d) %d \n",addr, SmpcRegsT[addr >> 1], SmpcRegs->SF, yabsys.LineCount, yabsys.DecilineCount, yabsys.VBlankLineCount);

   switch(addr) {
      case 0x01: // Maybe an INTBACK continue/break request
         if (SmpcRegs->SF ==0) SMPCLOG("Request a continue/break but no intback on going\n");
         if ((SmpcInternalVars->firstPeri != 0) && (SmpcInternalVars->timing <= 0))
         {
            if (SmpcRegs->IREG[0] & 0x40) {
               // Break
               SMPCLOG("INTBACK Break\n");
               SmpcInternalVars->firstPeri = 0;
               /* Drop the blocks not sent yet: the next INTBACK must read the
                  ports again, not return the rest of this one (it only
                  re-reads them when both ports are empty). */
               SmpcInternalVars->port1.size = 0;
               SmpcInternalVars->port1.offset = 0;
               SmpcInternalVars->port2.size = 0;
               SmpcInternalVars->port2.offset = 0;
               SmpcRegs->SR &= 0x1F; /* RESB stays valid, p.66 */
               SmpcRegs->SF = 0;
               break;
            }
            /* Continue: the CONT bit (IREG0 bit 7) CHANGES value. ST-169-R1
               p.50 ("A continue request ... is done by reversing the IREG
               bit 7") and Figure 3.7 ("CONTINUE is requested by changing
               the value of this bit"). Before, only CONT = 1 was taken as a
               request: the 2nd continue of an INTBACK (CONT back to 0) was
               never seen. It was harmless while the peripheral data was
               never sent in more than one block, but with two multitaps
               (38 bytes, SR.NPE) the second block got lost. The first
               continue after the INTBACK is issued (IREG0 = 00H/01H, CONT =
               0) is still the write of 80H. */
            else if ((SmpcRegs->IREG[0] ^ intback_cont_bit) & 0x80) {
               // Continue
               intback_cont_bit = SmpcRegs->IREG[0] & 0x80;
               SMPCLOG("INTBACK Continue\n");
               SmpcSetTiming();
               SmpcRegs->SF = 1;
            }
         }
         return;
      case 0x1F:
         /* New INTBACK: the first continue request is CONT = 1. ST-169-R1
            Figure 3.6 (p.58): IREG0 is 00H or 01H when the command is issued,
            so CONT starts at 0; p.50 and Figure 3.7: "continue" is a change of
            this bit. The ST-V version of the SEGA peripheral library (Print
            Club Love Love 6) issues the command with IREG0 = FFH, a value the
            manual does not give, then asks to continue with 80H: taking the
            reference from IREG0, that request was never seen, the peripheral
            interrupt never came and the game read an empty pad table as
            "every button pressed". For this case the manual says nothing:
            same first value as Mednafen (ss/smpc.cpp, INTBACK job,
            NextContBit). */
         if ((SmpcRegs->COMREG == 0x10) && (SmpcInternalVars->firstPeri == 0))
            intback_cont_bit = 0;
         intback_status_pending = 0;     /* remis a 1 par SmpcSetTiming() si c'est un statut */
         intback_sf_clear_pending = 0;   /* nouvelle commande : ne pas effacer son SF */
         intback_deferred_before_vbin = 0;
         SmpcSetTiming();
         return;
      case 0x63:
         /* ST-169-R1 p.6, SF: "Flag set is performed by the SH-2 before
            command issue and the flag is reset by the SMPC when the command
            is ended. When from the SH-2, only set is possible, and when
            setting, write to 01H." Also p.13 and STTECH28 7.1: wait for
            SF = 0, write 1 to SF, then write COMREG, then wait for SF = 0.
            Before: SF &= val. Writing 01H left SF at 0, so for every command
            but INTBACK and CKCHG the game's wait ended at once and a 2nd
            command could overwrite the 1st one before it ran; writing 00H
            cleared SF, which the SH-2 can't do. That "&= val" came from a
            Greatest Nine '97 fix; that game's hang is now handled by the SF
            read (bus bits 7-1, see SmpcReadByte). */
         if (val & 0x01)
            SmpcRegs->SF = 1;
         SMPCLOG("Write SF = 0%x (0%x)\n", SmpcRegs->SF, val);
         return;
      case 0x75: // PDR1
         m_pdr_out[0] = val;
         // FIX ME (should support other peripherals)
         switch (SmpcRegs->DDR[0] & 0x7F) { // Which Control Method do we use?
            case 0x00:
               if (PORTDATA1.data[1] == PERGUN && (val & 0x7F) == 0x7F){
                 SmpcRegs->PDR[0] = PORTDATA1.data[2];
               }
               break;
            //th control mode (acquire id)
            case 0x40:
               /* The game polls the pad itself (direct mode): this is not
                  a lag frame (movie.c). Only the INTBACK cleared the
                  flag, so every frame of a direct mode game counted as
                  lag. */
               LagFrameFlag = 0;
              if(PERCore)
                   PERCore->HandleEvents();
               SmpcRegs->PDR[0] = do_th_mode(val, &PORTDATA1);
               SMPCLOG("PDR 0 %x %x %x => %x\n", val, PORTDATA1.data[2], PORTDATA1.data[3], SmpcRegs->PDR[0]);
               break;
            //th tr control mode
            /* ST-169-R1 Table 3.36 (p.97): TH and TR are outputs, TL = 1, R L D U
               are the data. p.7: "for ports set to output, the value written in
               to the PDR1 is read out", so bits 6-5 read back what was written
               (they were read as 0). Same for port 2. */
            case 0x60:
               LagFrameFlag = 0; /* pad polled in direct mode: not a lag frame */
               SmpcPollDirectInput();
               if (SmpcPortUsesHandshake(&PORTDATA1)) {
                  SmpcRegs->PDR[0] = SmpcHandshakeWrite(0, &PORTDATA1, val);
                  break;
               }
               switch (val & 0x60) {
                  case 0x60: // 1st Data
                     val = (val & 0xE0) | 0x14 | (PORTDATA1.data[3] & 0x8);
                     break;
                  case 0x20: // 2nd Data
                     val = (val & 0xE0) | 0x10 | ((PORTDATA1.data[2] >> 4) & 0xF);
                     break;
                  case 0x40: // 3rd Data
                     val = (val & 0xE0) | 0x10 | (PORTDATA1.data[2] & 0xF);
                     break;
                  case 0x00: // 4th Data
                     val = (val & 0xE0) | 0x10 | ((PORTDATA1.data[3] >> 4) & 0xF);
                     break;
                  default: break;
               }

               SmpcRegs->PDR[0] = val;
               break;
            case 0x3f:
               m_pdr1_readback = (val & SmpcRegs->DDR[0]) & 0x7f;
	       eeprom_set_clk((val & 0x08) ? 1 : 0);
	       eeprom_set_di((val >> 4) & 1);
	       eeprom_set_cs((val & 0x04) ? 1 : 0);
               SmpcRegs->PDR[0] = m_pdr1_readback;
               m_pdr1_readback |= (val & 0x80);
               break;
            default:
               SMPCLOG("smpc\t: PDR1 Peripheral Unknown Control Method not implemented 0x%x\n", SmpcRegs->DDR[0] & 0x7F);
               break;
         }
         /* Nothing plugged in: pulled-up lines (see SmpcEmptyPortRead). The
            3Fh method (ST-V EEPROM on port 1) is not a pad port. */
         if (SmpcPortIsEmpty(&PORTDATA1) && (SmpcRegs->DDR[0] & 0x7F) != 0x3F)
            SmpcRegs->PDR[0] = SmpcEmptyPortRead(m_pdr_out[0], SmpcRegs->DDR[0]);
	break;
	  case 0x77: // PDR2
		  m_pdr_out[1] = val;
		  /* ST-V : le bit 4 de PDR2 commande le reset du 68000 son (1 = maintenu en reset, 0 = demarre,
		     cf. SBL : 06026240 met le bit a 1 avant le chargement du pilote, 06026228 le remet a 0 apres).
		     Il doit etre pris en compte des que la ligne est en sortie (DDR2 bit 4), quelle que soit la
		     methode de controle selectionnee par DDR2 : avant, seul DDR2 & 0x7F == 0x18 agissait. */
		  if (yabsys.isSTV && (SmpcRegs->DDR[1] & 0x10)) {
		    if (val & 0x10) M68KStop(); else M68KStart();
		  }
		  // FIX ME (should support other peripherals)
		  switch (SmpcRegs->DDR[1] & 0x7F) { // Which Control Method do we use?
		  case 0x00:
			  if (PORTDATA2.data[1] == PERGUN && (val & 0x7F) == 0x7F)
				  SmpcRegs->PDR[1] = PORTDATA2.data[2];
			  break;
        //th control mode (acquire id)
      case 0x40:
        LagFrameFlag = 0; /* pad polled in direct mode: not a lag frame */
        if(PERCore)
             PERCore->HandleEvents();
         SmpcRegs->PDR[1] = do_th_mode(val, &PORTDATA2);
         SMPCLOG("PDR 1 %x %x %x => %x\n", val, PORTDATA2.data[2], PORTDATA2.data[3], SmpcRegs->PDR[1]);
         break;
		  case 0x60:
			  LagFrameFlag = 0; /* pad polled in direct mode: not a lag frame */
			  SmpcPollDirectInput();
			  if (SmpcPortUsesHandshake(&PORTDATA2)) {
			     SmpcRegs->PDR[1] = SmpcHandshakeWrite(1, &PORTDATA2, val);
			     break;
			  }
			  switch (val & 0x60) {
			  case 0x60: // 1st Data
				  val = (val & 0xE0) | 0x14 | (PORTDATA2.data[3] & 0x8);
				  break;
			  case 0x20: // 2nd Data
				  val = (val & 0xE0) | 0x10 | ((PORTDATA2.data[2] >> 4) & 0xF);
				  break;
			  case 0x40: // 3rd Data
				  val = (val & 0xE0) | 0x10 | (PORTDATA2.data[2] & 0xF);
				  break;
			  case 0x00: // 4th Data
				  val = (val & 0xE0) | 0x10 | ((PORTDATA2.data[3] >> 4) & 0xF);
				  break;
			  default: break;
			  }

			  SmpcRegs->PDR[1] = val;
			  break;
                  case 0x18:
                          m_pdr2_readback = ((val & SmpcRegs->DDR[1] ) & 0x7F);
                          /* reset 68000 : traite avant le switch (bit 4 de DDR2) */
                          SmpcRegs->PDR[1] = m_pdr2_readback;
	                  m_pdr2_readback |= val & 0x80;
                          break;
		  default:
			  SMPCLOG("smpc\t: PDR2 Peripheral Unknown Control Method not implemented 0x%x\n", SmpcRegs->DDR[1] & 0x7F);
			  break;
		  }
		  /* Nothing plugged in: pulled-up lines (see SmpcEmptyPortRead). The
		     18h method on port 2 drives the sound CPU reset, not a pad. */
		  if (SmpcPortIsEmpty(&PORTDATA2) && (SmpcRegs->DDR[1] & 0x7F) != 0x18)
		     SmpcRegs->PDR[1] = SmpcEmptyPortRead(m_pdr_out[1], SmpcRegs->DDR[1]);
		  break;
	  case 0x79: // DDR1
         switch (SmpcRegs->DDR[0] & 0x7F) { // Which Control Method do we use?
            case 0x00: // Low Nibble of Peripheral ID
            case 0x40: // High Nibble of Peripheral ID
               /* TH = 1 read of the Mega Drive peripheral ID (SmpcDirectModeId),
                  same value for both ports; empty port: pulled-up lines. */
               if (PORTDATA1.data[0] == 0xF0)
                  SmpcRegs->PDR[0] = 0x7F;
               else
                  SmpcRegs->PDR[0] = 0x70 | (SmpcDirectModeId(&PORTDATA1) >> 4);
               break;
            default: break;
         }
         SmpcRegs->DDR[0] = (val & 0x7F);
         break;
         case 0x7B: // DDR2
         switch (SmpcRegs->DDR[1] & 0x7F) { // Which Control Method do we use?
            case 0x00: // Low Nibble of Peripheral ID
            case 0x40: // High Nibble of Peripheral ID
               /* Same as DDR1 (SmpcDirectModeId). */
               if (PORTDATA2.data[0] == 0xF0)
                  SmpcRegs->PDR[1] = 0x7F;
               else
                  SmpcRegs->PDR[1] = 0x70 | (SmpcDirectModeId(&PORTDATA2) >> 4);
               break;
            default: break;
         }
        SmpcRegs->DDR[1] = (val & 0x7F);
         break;
	  case 0x7D: // IOSEL
		  SmpcRegs->IOSEL = val;
		  break;
	  case 0x7F: // EXLE
		  SmpcRegs->EXLE = val;
		  break;
      default:
         return;
   }
}

//////////////////////////////////////////////////////////////////////////////

void FASTCALL SmpcWriteWord(SH2_struct *context, UNUSED u8* mem, USED_IF_SMPC_DEBUG u32 addr, UNUSED u16 val) {
   // byte access only
   SMPCLOG("smpc\t: SMPC register write word - %08X\n", addr);
}

//////////////////////////////////////////////////////////////////////////////

void FASTCALL SmpcWriteLong(SH2_struct *context, UNUSED u8* mem, USED_IF_SMPC_DEBUG u32 addr, UNUSED u32 val) {
   // byte access only
   SMPCLOG("smpc\t: SMPC register write long - %08X\n", addr);
}

//////////////////////////////////////////////////////////////////////////////

/* Version 4 : etat interne tenu dans les statiques de ce fichier, ajoute en
 * fin de bloc. */
#define SMPC_STATE_EXT(X) \
   X(intback_wait_for_vblankout) X(vblankout_wait_frame) \
   X(ckchg_reset_done) X(ckchg_start_pending) \
   X(intback_sf_clear_pending) X(intback_sf_clear_line) \
   X(intback_status_pending) X(bustmp) X(m_pmode) \
   X(m_pdr1_readback) X(m_pdr2_readback) X(m_pdr_out) X(smpcSysresPending)

int SmpcSaveState(void ** stream)
{
   int offset;

   offset = MemStateWriteHeader(stream, "SMPC", 6);

   // Write registers
   MemStateWrite((void *)SmpcRegs->IREG, sizeof(u8), 7, stream);
   MemStateWrite((void *)&SmpcRegs->COMREG, sizeof(u8), 1, stream);
   MemStateWrite((void *)SmpcRegs->OREG, sizeof(u8), 32, stream);
   MemStateWrite((void *)&SmpcRegs->SR, sizeof(u8), 1, stream);
   MemStateWrite((void *)&SmpcRegs->SF, sizeof(u8), 1, stream);
   MemStateWrite((void *)SmpcRegs->PDR, sizeof(u8), 2, stream);
   MemStateWrite((void *)SmpcRegs->DDR, sizeof(u8), 2, stream);
   MemStateWrite((void *)&SmpcRegs->IOSEL, sizeof(u8), 1, stream);
   MemStateWrite((void *)&SmpcRegs->EXLE, sizeof(u8), 1, stream);

   // Write internal variables
   MemStateWrite((void *)SmpcInternalVars, sizeof(SmpcInternal), 1, stream);

   // Write ID's of currently emulated peripherals(fix me)

#define X(v) MemStateWrite((void *)&(v), sizeof(v), 1, stream);
   SMPC_STATE_EXT(X)
#undef X
   /* Version 5 */
   MemStateWrite((void *)&intback_cont_bit, sizeof(intback_cont_bit), 1, stream);
   /* Version 6 */
   MemStateWrite((void *)smpc_hs, sizeof(smpc_hs), 1, stream);

   return MemStateFinishHeader(stream, offset);
}

//////////////////////////////////////////////////////////////////////////////

int SmpcLoadState(const void * stream, int version, int size)
{
   int internalsizev2 = sizeof(SmpcInternal) - 8;

   // Read registers
   MemStateRead((void *)SmpcRegs->IREG, sizeof(u8), 7, stream);
   MemStateRead((void *)&SmpcRegs->COMREG, sizeof(u8), 1, stream);
   MemStateRead((void *)SmpcRegs->OREG, sizeof(u8), 32, stream);
   MemStateRead((void *)&SmpcRegs->SR, sizeof(u8), 1, stream);
   MemStateRead((void *)&SmpcRegs->SF, sizeof(u8), 1, stream);
   MemStateRead((void *)SmpcRegs->PDR, sizeof(u8), 2, stream);
   MemStateRead((void *)SmpcRegs->DDR, sizeof(u8), 2, stream);
   MemStateRead((void *)&SmpcRegs->IOSEL, sizeof(u8), 1, stream);
   MemStateRead((void *)&SmpcRegs->EXLE, sizeof(u8), 1, stream);

   // Read internal variables
   if (version == 1)
   {
      // This handles the problem caused by the version not being incremented
      // when SmpcInternal was changed
      if ((size - 48) == internalsizev2)
         MemStateRead((void *)SmpcInternalVars, internalsizev2, 1, stream);
      else if ((size - 48) == 24)
         MemStateRead((void *)SmpcInternalVars, 24, 1, stream);
      else
         /* FIX : saut RELATIF de la partie inconnue. L'ancien code faisait un
          * positionnement ABSOLU a (size - 48), c'est-a-dire quelque part
          * au debut du fichier, et toute la suite du chargement lisait des
          * donnees sans rapport. */
         MemStateSetOffset(MemStateGetOffset() + (size - 48));
   }
   else if (version == 2)
      MemStateRead((void *)SmpcInternalVars, internalsizev2, 1, stream);
   else
      MemStateRead((void *)SmpcInternalVars, sizeof(SmpcInternal), 1, stream);

   /* Older states: firstPeri = 2 meant "last block sent" and no
      "continue" is awaited any more (SmpcINTBACKPeripheral). */
   if (SmpcInternalVars->firstPeri > 1)
   {
      SmpcInternalVars->firstPeri = 0;
      SmpcInternalVars->port1.size = 0;
      SmpcInternalVars->port2.size = 0;
   }

   // Read ID's of currently emulated peripherals(fix me)

   /* Etat interne hors sauvegarde (statiques de ce fichier) : il venait de
    * la session precedente. Un CKCHG en attente (ckchg_start_pending)
    * aurait par exemple remis a zero VDP1/VDP2/SCU juste apres le
    * chargement. On repart sans operation differee. */
   intback_wait_for_vblankout = 0;
   vblankout_wait_frame = 0;
   ckchg_reset_done = 0;
   ckchg_start_pending = 0;
   intback_sf_clear_pending = 0;
   intback_sf_clear_line = 0;
   intback_deferred_before_vbin = 0;
   smpc_reset_hold = 0;
   /* Acquisition du statut INTBACK en cours dans l'etat charge : elle ne
    * doit pas etre abandonnee au V-Blank IN (voir SmpcINTBACKEnd()). On la
    * deduit des registres relus au lieu de garder la valeur de la session
    * precedente. */
   intback_status_pending = ((SmpcRegs->COMREG == 0x10) &&
                             (SmpcInternalVars->timing > 0) &&
                             ((SmpcRegs->IREG[0] & 0x0F) != 0)) ? 1 : 0;

   /* Version 4 : les valeurs sauvegardees remplacent les valeurs par defaut
    * ci-dessus. */
   if (version >= 4) {
#define X(v) MemStateRead((void *)&(v), sizeof(v), 1, stream);
      SMPC_STATE_EXT(X)
#undef X
   }
   /* Version 5: CONT reference of the continue request. Older states: the
      current IREG0 bit 7 (00H/01H after the INTBACK, 80H after a first
      continue), the value the SMPC compares the next write with. */
   if (version >= 5)
      MemStateRead((void *)&intback_cont_bit, sizeof(intback_cont_bit), 1, stream);
   else
      intback_cont_bit = SmpcRegs->IREG[0] & 0x80;
   /* Version 6: direct mode handshake in progress. */
   if (version >= 6)
   {
      int p;
      MemStateRead((void *)smpc_hs, sizeof(smpc_hs), 1, stream);
      /* a damaged state must not index nibble[] out of range */
      for (p = 0; p < 2; p++)
         if (smpc_hs[p].len > SMPC_HS_MAX || smpc_hs[p].pos >= SMPC_HS_MAX)
            memset(&smpc_hs[p], 0, sizeof(smpc_hs[p]));
   }
   else
      memset(smpc_hs, 0, sizeof(smpc_hs));

   return size;
}

//////////////////////////////////////////////////////////////////////////////
