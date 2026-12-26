/*  Copyright 2003-2005 Guillaume Duhamel
    Copyright 2004-2007, 2013 Theo Berkau
    Copyright 2005 Fabien Coulon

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


/*! \file sh2int.c
    \brief SH2 interpreter interface
*/

#include <stdlib.h>
#include "sh2core.h"
#include "cs0.h"
#include "debug.h"
#include "error.h"
#include "memory.h"
#include "bios.h"
#include "yabause.h"
#include "sh2int_kronos.h"
#ifdef HAVE_SH2TRACE
#include "trace/trace.h"
#endif

#include "cs2.h"

#include <yui.h>

#define LOCK(A)
#define UNLOCK(A)

extern void SH2undecoded(SH2_struct * sh);
extern void SH2InfiniteLoop(SH2_struct * sh);

static void SH2KronosNotifyInterrupt(SH2_struct *context);
static void insertInterruptReturnHandling(SH2_struct *context);
static int isCodeHook(opcode_func f);

static void BUPDetectInit(SH2_struct *context);

extern void BiosBUPSelectPartition(SH2_struct * context);
extern void BiosBUPFormat(SH2_struct * context);
extern void BiosBUPStatus(SH2_struct * context);
extern void BiosBUPWrite(SH2_struct * context);
extern void BiosBUPRead(SH2_struct * context);
extern void BiosBUPDelete(SH2_struct * context);
extern void BiosBUPDirectory(SH2_struct * context);
extern void BiosBUPVerify(SH2_struct * context);
extern void BiosBUPGetDate(SH2_struct * context);
extern void BiosBUPSetDate(SH2_struct * context);

//SH2 hardware manual says that interrupt takes 13 cycles at least before execution due to decoding process
#define INTERRUPT_HANDLING_DELAY 13

/* SH7604 Hardware Manual, tableau 5.8 : 5 + m1 + m2 + m3, m = 1 */
#define SH2_INT_EXCEPTION_CYCLES 8

void decode(SH2_struct *context);

//////////////////////////////////////////////////////////////////////////////

void SH2ExecCb(SH2_struct *context) {
  if (SH2Core->id == SH2CORE_KRONOS_DEBUG_INTERPRETER) {
    SH2HandleBreakpoints(context);
    SH2HandleBackTrace(context);
    SH2HandleStepOverOut(context);
    SH2HandleTrackInfLoop(context);
  }
}

static void showCPUState(SH2_struct *context)
{
  int i;

  YuiMsg("=================== %s ===================\n", (context == MSH2)?"MSH2":"SSH2");
  YuiMsg("PC = 0x%x\n", context->regs.PC);
  YuiMsg("PR = 0x%x\n", context->regs.PR);
  YuiMsg("SR = 0x%x\n", context->regs.SR);
  YuiMsg("GBR = 0x%x\n", context->regs.GBR);
  YuiMsg("VBR = 0x%x\n", context->regs.VBR);
  YuiMsg("MACH = 0x%x\n", context->regs.MACH);
  YuiMsg("MACL = 0x%x\n", context->regs.MACL);
  for (int i = 0; i<16; i++)
    YuiMsg("R[%d] = 0x%x\n", i, context->regs.R[i]);
}

void SH2KronosIOnFrame(SH2_struct *context) {
}

//////////////////////////////////////////////////////////////////////////////

void SH2HandleInterrupts(SH2_struct *context)
{
  LOCK(context);
  /* SH2EvaluateInterrupt latches intPriority and intVector when a source
   * asserts, checking the mask at that moment; delivery happens later, and
   * software may have raised SR.I in between. The hardware re-evaluates the
   * mask at every instruction boundary and holds the request instead.
   *
   * Put the request back exactly where it was - the external line re-asserted,
   * the latch cleared - so nothing is lost and nothing spins: SH2EvaluateInterrupt
   * will not latch it again while the mask blocks it, and LDC Rm,SR, LDC.L
   * @Rm+,SR and RTE all call it once the mask drops. NMI (vector 0x0B) is
   * always accepted, as on hardware.
   *
   * Only an IRL request goes back to intc.irl. An on-chip source (DIVU, DMAC,
   * WDT, SCI, FRT) was rebuilt there too, as if it were an IRL line: it was
   * then taken again through the IRL branch of SH2EvaluateInterrupt, with
   * vector 40H + level/2 on the slave (auto-vector mode, ICR.VECMD = 0)
   * instead of its own VCR vector, and on the master as a pending SCU
   * request (SH2ScuAckPending), acknowledged to the SCU when taken. Its request is still held by the
   * module's own flag (FTCSR, CHCR TE, DVCR OVF, WTCSR OVF, SSR), which
   * SH2EvaluateInterrupt checks again once the mask drops, so dropping the
   * reservation loses nothing (SH7604 Hardware Manual, chapter 5: on-chip
   * module interrupts are held until the flag is cleared). */
  if ((context->intPriority != 0x0) && (context->intVector != 0xB)
      && (context->intPriority <= context->regs.SR.part.I))
  {
    if (context->intFromIrl && (context->intc.irl == 0)) {
      context->intc.irl = context->intPriority;
      context->intc.d = context->intVector;
    }
    context->intPriority = 0;
    context->intFromIrl = 0;
    SH2InterruptDeferred(context);   /* le SCU garde sa demande */
    UNLOCK(context);
    return;
  }
  if (context->intPriority != 0x0)
  {
    /* Interruption acceptee pendant SLEEP : on reprend a l'instruction qui
     * suit SLEEP (voir SH2sleep()). */
    if (context->isSleeping) {
      context->regs.PC += 2;
      context->isSleeping = 0;
    }
    u32 oldpc = context->regs.PC;
    u32 persr = context->regs.SR.part.I;
    /* Traitement d'exception de l'interruption (SH7604 Hardware Manual,
     * 5.5, tableau 5.8) : 5 etats plus m1 (sauvegarde de SR), m2
     * (sauvegarde de PC) et m3 (lecture du vecteur) avant le premier fetch
     * du gestionnaire, soit 8 au minimum avec m = 1. Rien n'etait facture :
     * le gestionnaire demarrait au cycle ou la demande etait prise. Le delai
     * de prise (comparaison du niveau, fin de l'instruction en cours) reste
     * modelise par INTERRUPT_HANDLING_DELAY ; les acces de la sauvegarde
     * ajoutent leur propre cout memoire au-dela du minimum. */
    context->cycles += SH2_INT_EXCEPTION_CYCLES;
    context->loadDest = -1;   /* pipeline vide par l'exception */
    context->regs.R[15] -= 4;
    SH2MappedMemoryWriteLong(context, context->regs.R[15], context->regs.SR.all);
    context->regs.R[15] -= 4;
    SH2MappedMemoryWriteLong(context, context->regs.R[15], context->regs.PC);
    context->regs.SR.part.I = context->intPriority;

    SH2InterruptTaken(context);   /* acquitte le SCU maintenant que l'interruption est prise */
    context->intPriority = 0; //Flag for next IT
    context->branchDepth = 0;
    insertInterruptReturnHandling(context); //Insert a new interrupt handling once this one will have been executed
    // force the next PC (or PC+2?) to be decodeWithInterrupt so that next interrupt is evaluated when back from IT
    context->regs.PC = SH2MappedMemoryReadLong(context,context->regs.VBR + (context->intVector << 2));
    if (SH2Core->id == SH2CORE_KRONOS_DEBUG_INTERPRETER) {
      //Show the interrupt as a JSR, located where the interrupted code was.
      //regs.PC already holds the handler address here, so it used to be the
      //handler that got pushed (twice with the current PC) while the
      //interrupted address, oldpc, was computed and never used.
      u32 handlerpc = context->regs.PC;
      context->regs.PC = oldpc;
      context->instruction = 0x400B;
      SH2HandleBackTrace(context);
      context->regs.PC = handlerpc;
      //RTE leaves the handler like RTS leaves a call: count it as one more
      //level for Step Out, or the RTE ends the step one level too early
      if (context->stepOverOut.enabled && context->stepOverOut.type == SH2ST_STEPOUT)
        context->stepOverOut.levels++;
    }
  }
  UNLOCK(context);
}
fetchfunc krfetchlist[0x1000];
static u8 cacheId[0x1000];
//static opcode_func kropcodes[0x10000];

//////////////////////////////////////////////////////////////////////////////

/* Fetch dans la ROM du BIOS. BiosRomMemoryReadWord() ne coute rien : une
 * instruction lue en ROM ne payait que le cycle d'execution. La ROM est sur
 * l'aire 0, bus 16 bits (une instruction = un acces) ; le manuel SH7604 n'est
 * pas dans la documentation du projet et le reglage WCR de l'aire 0 n'est
 * documente nulle part : la valeur vient de Mednafen (ss/ss.c, BusRW_DB_CS0,
 * "BIOS ROM" : 8 cycles par acces 16 bits), soit 7 de plus que le cycle deja
 * compte. Seuls les acces qui sortent sur le bus paient : zone cache-through
 * (2xxxxxxx), ou zone cache avec le cache inactif (CCR.CE = 0). cacheOn reste
 * a 0 quand le cache n'est pas emule : CCR est alors consulte par
 * SH2BiosFetchCached() (memory.c).
 *
 * Marvel Super Heroes vs. Street Fighter (T-1238G), vrai BIOS : apres SSHON,
 * l'esclave execute plus de 600 instructions du boot ROM en 2000xxxx avant
 * de sauter a l'entree du jeu (0600C35CH). Gratuites, elles l'y amenaient
 * 2 a 3 lignes trop tot, pendant le H-Blank IN de la ligne 23 : l'IRL2 etait
 * prise entre le chargement de R15 = 60001000H et le masquage de SR, et le
 * RTE repartait en 0 ("Slave SH2 invalid opcode"). Avec l'IRL2 levee au vrai
 * debut du H-Blank (scu.c ScuSendSlaveHBlankIN), l'entree tombe aux
 * decilignes 3 a 9, loin de la deciligne 14 ; sans ce cout, elle tombait
 * aux decilignes 10 a 14 et le jeu plantait encore une fois sur deux. */
#define SH2_BIOSROM_FETCH_EXTRA_CYCLES 7

static u16 FASTCALL FetchBios(SH2_struct *context, u32 addr)
{
   if ((context != NULL) &&
       (((addr >> 29) == 1) ||
        (((addr >> 29) == 0) && !context->cacheOn &&
         !SH2BiosFetchCached(context, addr))))
      context->cycles += SH2_BIOSROM_FETCH_EXTRA_CYCLES;
   return SH2FetchWord(context, addr);
}

//////////////////////////////////////////////////////////////////////////////

static u16 FASTCALL FetchLWram(SH2_struct *context, u32 addr)
{
	return SH2FetchWord(context, addr);
}

//////////////////////////////////////////////////////////////////////////////

static u16 FASTCALL FetchHWram(SH2_struct *context, u32 addr)
{
	return SH2FetchWord(context, addr);
}

static u16 FASTCALL FetchVram(SH2_struct *context, u32 addr)
{
  return SH2FetchWord(context, addr);
}

static const int cacheMask[9] = {
  0x3FFFF, //Bios
  0x7FFFF, //LowWram
  0x1FFFFF, //CS0
  0x7FFFF, //SoundRam
  0x3FFFF, //VDP1Ram
  0x3FFFF, //VDP2Ram
  0x7FFFF, //HighWRam
  0x7FF, //Data Array
  0x7FFFF //Undecoded
};

static const int cacheSize[9] = {
  0x40000, //Bios
  0x80000, //LowWram
  0x200000, //CS0
  0x80000, //SoundRam
  0x40000, //VDP1Ram
  0x40000, //VDP2Ram
  0x80000, //HighWRam
  0x800, //Data Array
  0x80000 //Undecoded
};

static opcode_func cache_master_bios[0x40000];
static opcode_func cache_slave_bios[0x40000];
static opcode_func cache_master_lowram[0x80000];
static opcode_func cache_slave_lowram[0x80000];
static opcode_func cache_master_cs0[0x200000];
static opcode_func cache_slave_cs0[0x200000];
static opcode_func cache_master_sound[0x80000];
static opcode_func cache_slave_sound[0x80000];
static opcode_func cache_master_vdp1[0x40000];
static opcode_func cache_master_vdp2[0x40000];
static opcode_func cache_slave_vdp1[0x40000];
static opcode_func cache_slave_vdp2[0x40000];
static opcode_func cache_master_hiram[0x80000];
static opcode_func cache_slave_hiram[0x80000];
static opcode_func cache_master_array[0x800];
static opcode_func cache_slave_array[0x800];
static opcode_func cache_master_undecoded[0x80000];
static opcode_func cache_slave_undecoded[0x80000];

static opcode_func* cacheCode[2][9] = {
  {
    cache_master_bios,
    cache_master_lowram,
    cache_master_cs0,
    cache_master_sound,
    cache_master_vdp1,
    cache_master_vdp2,
    cache_master_hiram,
    cache_master_array,
    cache_master_undecoded
  },
  {
    cache_slave_bios,
    cache_slave_lowram,
    cache_slave_cs0,
    cache_slave_sound,
    cache_slave_vdp1,
    cache_slave_vdp2,
    cache_slave_hiram,
    cache_slave_array,
    cache_slave_undecoded
  }
};

/* Peripheriques de sauvegarde et bibliotheque BIOS reelle.
 *
 * Au retour de BUP_Init, BUPInstallHooks() remplace les 10 points d'entree
 * de la table de la bibliotheque (BUP_SelPart ... BUP_SetDate, ST-162) par
 * l'emulation HLE de bios.c. Cette emulation ne connait que les
 * peripheriques 0 (memoire interne) et 1 (cartouche). Le peripherique 2
 * (port serie : lecteur de disquette HSS-0128, voir commfdd.c) n'existe que
 * dans la vraie bibliotheque, qui le detecte pendant BUP_Init par le SCI.
 * Toutes les operations sur ce peripherique etaient donc traitees par la
 * HLE, qui l'ignore : la copie vers "External Device 1" depuis le
 * gestionnaire de memoire / FDD Operator echouait ("No room for item"),
 * sans aucun echange sur le port serie apres BUP_Init.
 *
 * Les fonctions qui recoivent un numero de peripherique (R4, toutes sauf
 * BUP_GetDate / BUP_SetDate) sont maintenant transmises a la vraie
 * bibliotheque en Work RAM quand ce numero est >= 2 : l'instruction du point
 * d'entree est executee normalement et le crochet reste en place. La
 * bibliotheque s'appelle elle-meme par ces points d'entree (BUP_Stat depuis
 * BUP_Format / BUP_Write / BUP_Read, BUP_Dir depuis BUP_Write) avec le
 * numero de peripherique en R4 : ces appels internes restent dans la vraie
 * bibliotheque. Avec le BIOS HLE (points d'entree dans la zone BIOS) il n'y
 * a pas de bibliotheque reelle : rien n'est transmis. */
static int BUPForwardToLibrary(SH2_struct *context)
{
  int id;
  u16 opcode;

  if (context->regs.R[4] < 2) return 0;
  if ((context->regs.PC & 0x1FF00000) == 0) return 0;

  LOG_BUP("BUP device %d @0x%08X -> bibliotheque BIOS (PR=0x%08X)\n",
          context->regs.R[4], context->regs.PC, context->regs.PR);

  id = (context->regs.PC >> 20) & 0xFFF;
  opcode = krfetchlist[id](context, context->regs.PC);
  context->instruction = opcode;
  if (SH2Core->id == SH2CORE_KRONOS_DEBUG_INTERPRETER) {
    SH2HandleBackTrace(context);
    SH2HandleStepOverOut(context);
    SH2HandleTrackInfLoop(context);
  }
  opcodeTable[opcode](context);
  return 1;
}

#define BUP_DEVICE_HOOK(name, hle) \
  static void name(SH2_struct *context) { \
    if (BUPForwardToLibrary(context)) return; \
    hle(context); \
  }

BUP_DEVICE_HOOK(BUPHookSelectPartition, BiosBUPSelectPartition)
BUP_DEVICE_HOOK(BUPHookFormat, BiosBUPFormat)
BUP_DEVICE_HOOK(BUPHookStatus, BiosBUPStatus)
BUP_DEVICE_HOOK(BUPHookWrite, BiosBUPWrite)
BUP_DEVICE_HOOK(BUPHookRead, BiosBUPRead)
BUP_DEVICE_HOOK(BUPHookDelete, BiosBUPDelete)
BUP_DEVICE_HOOK(BUPHookDirectory, BiosBUPDirectory)
BUP_DEVICE_HOOK(BUPHookVerify, BiosBUPVerify)

opcode_func BUPEntries[10] = {
  BUPHookSelectPartition,
  BUPHookFormat,
  BUPHookStatus,
  BUPHookWrite,
  BUPHookRead,
  BUPHookDelete,
  BUPHookDirectory,
  BUPHookVerify,
  BiosBUPGetDate,
  BiosBUPSetDate
};
//////////////////////////////////////////////////////////////////////////////

static u16 FASTCALL FetchInvalid(SH2_struct *context, UNUSED u32 addr)
{
   return 0xFFFF;
}

static void BUPInstallHooks(SH2_struct *context) {

  LOG_BUP("BUPInstallHooks\n");
  u32 startTableAdress = context->BUPTableAddr+0x4;
  for (int i =0; i<10; i++) {
    u32 addr = startTableAdress+i*0x4;
    u32 vector = DMAMappedMemoryReadLong(addr);
    LOG_BUP("BUPInstallHooks replace vector @0x%x pointed @0x%x\n", vector, addr);
    int id = (vector >> 20) & 0xFFF;
    cacheCode[context->isslave][cacheId[id]][(vector>>1) & cacheMask[cacheId[id]]] = BUPEntries[i];
  }

  //Free the hook
  int id = (context->regs.PC >> 20) & 0xFFF;
  u16 opcode = krfetchlist[id](context, context->regs.PC);
  cacheCode[context->isslave][cacheId[id]][(context->regs.PC >> 1) & cacheMask[cacheId[id]]] = opcodeTable[opcode];

  //And finally execute the code
  context->instruction = opcode;
  if (SH2Core->id == SH2CORE_KRONOS_DEBUG_INTERPRETER) {
    SH2HandleBackTrace(context);
    SH2HandleStepOverOut(context);
    SH2HandleTrackInfLoop(context);
  }
  opcodeTable[opcode](context);
}

static void BUPDetectInit(SH2_struct *context)
{
  //Execute a dedicated task on BackupMemory Init

   LOG_BUP("BiosBUPInit. arg1 = %08X, arg2 = %08X, arg3 = %08X PR=0x%x\n", context->regs.R[4], context->regs.R[5], context->regs.R[6], context->regs.PR);
   //Store the Backup function adress table
   context->BUPTableAddr = context->regs.R[5];

   //Wait for the function to return to setup all the hooks
   int id = (context->regs.PR >> 20) & 0xFFF;
   int addr = context->regs.PR >> 1;
   cacheCode[context->isslave][cacheId[id]][addr & cacheMask[cacheId[id]]] = BUPInstallHooks;

   //And finally execute the code
   context->instruction = krfetchlist[id](context, context->regs.PC);
   if (SH2Core->id == SH2CORE_KRONOS_DEBUG_INTERPRETER) {
     SH2HandleBackTrace(context);
     SH2HandleStepOverOut(context);
     SH2HandleTrackInfLoop(context);
   }
   opcodeTable[context->instruction](context);
}

//////////////////////////////////////////////////////////////////////////////
void decode(SH2_struct *context) {
  int id = (context->regs.PC >> 20) & 0xFFF;
  u16 opcode = krfetchlist[id](context, context->regs.PC);

  /* Executing from 0xC0000000-0xC0000FFF (cache data array read/write area)
   * is legal on the SH7604 (Hardware Manual 8.4.8): with CCR.TW=1 the area
   * 0xC0000000-0xC00007FF is 2 KB of on-chip RAM, with the cache disabled the
   * whole 4 KB is. The manual itself runs code there (3.7, frequency
   * modification sample: copy to H'C0000000 then JMP @R0). Mr. Bones executes
   * at 0xC0000064. Fetches go through SH2FetchWord -> DataArrayReadWord and
   * writes are invalidated by SH2KronosWriteNotify (id 0x6), so this is not
   * an error and must not pop a blocking dialog. */
  cacheCode[context->isslave][cacheId[id]][(context->regs.PC >> 1) & cacheMask[cacheId[id]]] = opcodeTable[opcode];
  context->instruction = opcode;
  if (SH2Core->id == SH2CORE_KRONOS_DEBUG_INTERPRETER) {
    SH2HandleBackTrace(context);
    SH2HandleStepOverOut(context);
    SH2HandleTrackInfLoop(context);
  }
  opcodeTable[opcode](context);
}

/* Execute l'instruction du PC courant a la place d'un crochet (decodeInt,
 * outOfInt) et remet son decodage dans le cache.
 *
 * L'ancienne version relisait PC apres le fetch et, s'il avait change,
 * redecodait a la nouvelle adresse ("There was an interrupt to execute").
 * Rien ne s'execute entre la sauvegarde de oldPC et ce test : le fetch ne
 * modifie pas regs.PC. Ce code mort est retire. */
static void executeLastPC(SH2_struct *context) {
  int id = (context->regs.PC >> 20) & 0xFFF;
  u16 opcode = krfetchlist[id](context, context->regs.PC);
  cacheCode[context->isslave][cacheId[id]][(context->regs.PC >> 1) & cacheMask[cacheId[id]]] = opcodeTable[opcode];
  context->instruction = opcode;
  if (SH2Core->id == SH2CORE_KRONOS_DEBUG_INTERPRETER) {
    SH2HandleBackTrace(context);
    SH2HandleStepOverOut(context);
    SH2HandleTrackInfLoop(context);
  }
  opcodeTable[opcode](context);
}

/* Prise d'une interruption en cours de tranche (crochet pose par
 * SH2KronosNotifyInterrupt()).
 *
 * LDC, LDC.L, LDS, LDS.L, STC, STC.L, STS et STS.L sont des instructions qui
 * interdisent les interruptions : une interruption n'est pas acceptee entre
 * elles et l'instruction suivante (SH7095/SH7604, section 4.6, table 4.10).
 * Ces instructions levent doNotInterrupt (SH2next()), et les boucles
 * d'execution ne terminent jamais une tranche dessus ; decodeInt l'ignorait et
 * pouvait prendre l'interruption juste apres, par exemple entre
 * "LDS.L @R15+,PR" et le RTS qui suit. Dans ce cas le crochet est repose sur
 * l'instruction suivante, qui s'execute avant la prise de l'interruption. */
static void decodeInt(SH2_struct *context) {
  executeLastPC(context);
  if (context->doNotInterrupt != 0) {
    if (context->interruptReturnAddress == 0) {
      const int addr = context->regs.PC >> 1;
      const int id = (addr >> 19) & 0xFFF;
      opcode_func *entry = &cacheCode[context->isslave][cacheId[id]][addr & cacheMask[cacheId[id]]];
      /* Pas sur un crochet BUP : il serait perdu (voir isCodeHook()).
       * L'interruption reste en attente et sera prise au debut de la
       * tranche suivante (SH2HandleInterrupts). */
      if (!isCodeHook(*entry)) *entry = decodeInt;
    }
    return;
  }
  if (context->itTriggerCycles >= context->cycles) SH2KronosNotifyInterrupt(context);
  else SH2HandleInterrupts(context);
}

static void outOfInt(SH2_struct *context) {
  context->interruptReturnAddress = 0;
  executeLastPC(context);
}

/* Entrees du cache de decodage qui ne sont pas une instruction decodee mais
 * un crochet a usage unique : detection de BUP_Init (BUPDetectInit), pose
 * des crochets au retour de BUP_Init (BUPInstallHooks), fonctions de la
 * bibliotheque de sauvegarde emulees (BUPEntries[]) et retour
 * d'interruption (outOfInt).
 *
 * decodeInt est pose en ecrasant l'entree de l'adresse visee, puis
 * executeLastPC() y remet opcodeTable[opcode]. Pose sur un de ces crochets,
 * il le faisait disparaitre pour toute la session : un BUP_xxx dont le point
 * d'entree suivait un LDC/LDS/STC/STS (branche doNotInterrupt de decodeInt)
 * ou se trouvait en PC+2 au moment d'une interruption executait alors la
 * vraie bibliotheque en Work RAM au lieu de l'emulation. */
static int isCodeHook(opcode_func f)
{
  int i;
  if ((f == BUPDetectInit) || (f == BUPInstallHooks) || (f == outOfInt) || (f == decodeInt))
    return 1;
  for (i = 0; i < 10; i++)
    if (f == BUPEntries[i]) return 1;
  return 0;
}

/* Fonction d'origine de 0xAFFE (bra $), relevee au premier Init.
 *
 * opcodeTable[] est commune aux deux coeurs Kronos. L'Init du coeur
 * Performance y installait SH2InfiniteLoop et rien ne la remettait : apres un
 * passage de "SH2 Performance" a "SH2 Debug" sans relancer Kronos, le coeur
 * Debug gardait le raccourci. Chaque Init pose maintenant la valeur propre a
 * son coeur. */
static opcode_func braSelfOpcode = NULL;

int SH2KronosInterpreterInit(void)
{

   int i,j;
   SH2SetExecSet(0);
   if (braSelfOpcode == NULL) braSelfOpcode = opcodeTable[0xAFFE];
   if (SH2Core->id == SH2CORE_KRONOS_INTERPRETER) {
     //Optimize while(1) loop
     opcodeTable[0xAFFE] = SH2InfiniteLoop;
   } else {
     opcodeTable[0xAFFE] = braSelfOpcode;
   }

   for (i = 0; i < 8; i++) {
       for (j = 0; j < cacheSize[i]; j++) {
           cacheCode[0][i][j] = decode;
           cacheCode[1][i][j] = decode;
       }
   }

   for (j = 0; j < cacheSize[8]; j++) {
       cacheCode[0][8][j] = SH2undecoded;
       cacheCode[1][8][j] = SH2undecoded;
   }

   for (i = 0; i < 0x1000; i++)
   {
      krfetchlist[i] = FetchInvalid;
      cacheId[i] = 8;
      if (((i>>8) == 0x0) || ((i>>8) == 0x2)) {
        switch (i&0xFF)
        {
          case 0x000: // Bios
            krfetchlist[i] = FetchBios;
            cacheId[i] = 0;
            break;
          case 0x002: // Low Work Ram
            krfetchlist[i] = SH2FetchWord;
            cacheId[i] = 1;
            break;
          case 0x020: // CS0
          /* CS0, 4 premiers Mo : c'est la taille du cache de decodage CS0
           * (cacheMask[2] = 0x1FFFFF demi-mots), donc aucun repliement. Seul
           * le premier Mo etait executable : un saut plus loin tombait dans
           * FetchInvalid (exception "instruction invalide"). Batman Forever
           * (ST-V) execute du code directement depuis sa ROM de programme en
           * 0x223AD8B4 et 0x223AD2D0 (sortie de l'ecran PRESS START) ; son
           * gestionnaire d'exception relancait alors le programme, qui
           * remettait sa RAM a zero en pleine DMA : ecran noir. */
          case 0x021:
          case 0x022:
          case 0x023:
            krfetchlist[i] = SH2FetchWord;
            cacheId[i] = 2;
            break;
          case 0x05a: // SoundRam
            krfetchlist[i] = SH2FetchWord;
            cacheId[i] = 3;
            break;
          case 0x05c: // Fighting Viper
            krfetchlist[i] = SH2FetchWord;
            cacheId[i] = 4;
            break;
          case 0x05e: // PGA Tour 97
            krfetchlist[i] = SH2FetchWord;
            cacheId[i] = 5;
            break;
          case 0x060: // High Work Ram
          case 0x061:
          case 0x062:
          case 0x063:
          case 0x064:
          case 0x065:
          case 0x066:
          case 0x067:
          case 0x068:
          case 0x069:
          case 0x06A:
          case 0x06B:
          case 0x06C:
          case 0x06D:
          case 0x06E:
          case 0x06F:
            krfetchlist[i] = SH2FetchWord;
            cacheId[i] = 6;
            break;
          default:
            krfetchlist[i] = FetchInvalid;
            cacheId[i] = 8;
            break;
        }
     }
     if ((i>>8) == 0xC) {
       krfetchlist[i] = SH2FetchWord;
       cacheId[i] = 7;
     }
   }
   cacheCode[0][0][0x7d600>>1] = BUPDetectInit;
   cacheCode[1][0][0x7d600>>1] = BUPDetectInit;
   SH2ClearCodeBreakpoints(MSH2);
   SH2ClearCodeBreakpoints(SSH2);
   SH2ClearMemoryBreakpoints(MSH2);
   SH2ClearMemoryBreakpoints(SSH2);
   MSH2->breakpointEnabled = 0;
   SSH2->breakpointEnabled = 0;
   MSH2->backtraceEnabled = 0;
   SSH2->backtraceEnabled = 0;
   MSH2->stepOverOut.enabled = 0;
   SSH2->stepOverOut.enabled = 0;
   MSH2->isDelayed = SSH2->isDelayed = 0;

   return 0;
}

/* Remise en coherence du cache de decodage apres le chargement d'un etat.
 *
 * cacheCode[] memorise, par adresse, la fonction de l'instruction deja
 * decodee : le coeur "Performance" l'execute ensuite SANS relire la memoire.
 * YabLoadStateStream() remplace d'un bloc les Work RAM, la RAM son, les VRAM
 * et le tableau de donnees du cache par memcpy, sans SH2WriteNotify() : les
 * entrees decodees avant le chargement continuaient d'executer l'ancien
 * code (plantage des que l'etat charge contient un autre code au meme
 * endroit, par exemple un autre overlay).
 *
 * Les crochets poses dans ce cache ne sont pas non plus dans l'etat :
 *  - outOfInt / decodeInt et interruptReturnAddress (retour d'interruption).
 *    Un interruptReturnAddress != 0 herite de la session precedente empeche
 *    SH2KronosNotifyInterrupt() de poser decodeInt : plus aucune
 *    interruption n'etait servie tant que le PC ne repassait pas par
 *    l'ancienne adresse (gel apres chargement d'un etat) ;
 *  - les crochets BUP (BUPEntries) poses par BUPInstallHooks() aux adresses
 *    de la table de la bibliotheque de sauvegarde. Si l'etat est charge
 *    avant que le jeu ait appele BUP_Init dans la session courante, ils
 *    manquaient : la vraie bibliotheque copiee en Work RAM s'executait et
 *    accedait directement a 0x00180000, zone non cablee en mode "extended
 *    backup" (sauvegardes impossibles), et sans YabFlushBackups() en mode
 *    standard. BUPTableAddr est maintenant serialise (SH2 v4) et les
 *    crochets sont reposes ici a partir de la table en Work RAM. */
void SH2KronosInterpreterPostLoadState(SH2_struct *context)
{
  int i, j;
  const int s = (context->isslave != 0) ? 1 : 0;

  for (i = 0; i < 8; i++)
    for (j = 0; j < cacheSize[i]; j++)
      cacheCode[s][i][j] = decode;
  for (j = 0; j < cacheSize[8]; j++)
    cacheCode[s][8][j] = SH2undecoded;

  /* Crochet d'origine de BUP_Init dans le BIOS (cf. SH2KronosInterpreterInit) */
  cacheCode[s][0][0x7d600>>1] = BUPDetectInit;

  context->interruptReturnAddress = 0;
  context->branchDepth = 0;
  context->isDelayed = 0;

  /* isSleeping n'est pas dans l'etat : un CPU sauve pendant SLEEP a son PC
   * sur l'instruction (SH2sleep() ne l'avance pas). Lecture hors execution,
   * sans effet sur le bus ; le tableau de donnees (C0000000) n'est pas
   * adressable par ce chemin. */
  context->isSleeping = 0;
  if (((context->regs.PC >> 29) != 0x6) && ((context->regs.PC >> 29) != 0x4))
    context->isSleeping = (DMAMappedMemoryReadWord(context->regs.PC) == 0x001B);

  if (context->BUPTableAddr != 0) {
    const u32 startTableAdress = context->BUPTableAddr + 0x4;
    for (i = 0; i < 10; i++) {
      const u32 vector = DMAMappedMemoryReadLong(startTableAdress + i * 0x4);
      const int id = (vector >> 20) & 0xFFF;
      /* Table illisible ou corrompue : on ne pose rien hors des zones
       * executables (cacheId 8 = zone non decodee). */
      if (cacheId[id] == 8) continue;
      LOG_BUP("SH2KronosInterpreterPostLoadState: BUP vector %d @0x%x\n", i, vector);
      cacheCode[s][cacheId[id]][(vector >> 1) & cacheMask[cacheId[id]]] = BUPEntries[i];
    }
  }

  /* Le point d'entree decodeInt d'une interruption en attente est repose
   * par SH2EvaluateInterrupt(), appele juste apres par SH2PostLoadState(). */
}

int SH2KronosInterpreterDebugInit(void)
{
  int ret = SH2KronosInterpreterInit();
  SH2SetExecSet(1);
  return ret;
}
//////////////////////////////////////////////////////////////////////////////

void SH2KronosInterpreterDeInit(void)
{
}

//////////////////////////////////////////////////////////////////////////////

/* Appele par SH2Reset() : demarrage, mais aussi SSHON/SSHOFF pour l'esclave.
 *
 * interruptReturnAddress n'etait remis a zero qu'a l'initialisation. Un
 * esclave remis a zero pendant qu'il executait un gestionnaire d'interruption
 * gardait donc un interruptReturnAddress != 0 : SH2KronosNotifyInterrupt() ne
 * posait plus decodeInt et ses interruptions n'etaient prises qu'en debut de
 * tranche, tant que le PC ne repassait pas par l'ancienne adresse de retour,
 * ou le crochet outOfInt restait pose. */
void SH2KronosInterpreterReset(SH2_struct *context)
{
  if (context->interruptReturnAddress != 0) {
    const int addr = context->interruptReturnAddress >> 1;
    const int id = (addr >> 19) & 0xFFF;
    opcode_func *entry = &cacheCode[context->isslave][cacheId[id]][addr & cacheMask[cacheId[id]]];
    if (*entry == outOfInt) *entry = decode;
  }
  context->interruptReturnAddress = 0;
  context->branchDepth = 0;
  context->isDelayed = 0;
  context->isSleeping = 0;
}

//////////////////////////////////////////////////////////////////////////////

static INLINE void SH2UBCInterrupt(SH2_struct *context, u32 flag)
{
   if (15 > context->regs.SR.part.I) // Since UBC's interrupt are always level 15
   {
      context->regs.R[15] -= 4;
      SH2MappedMemoryWriteLong(context, context->regs.R[15], context->regs.SR.all);
      context->regs.R[15] -= 4;
      SH2MappedMemoryWriteLong(context, context->regs.R[15], context->regs.PC);
      context->regs.SR.part.I = 15;
      context->regs.PC = SH2MappedMemoryReadLong(context, context->regs.VBR + (12 << 2));
      LOG("interrupt successfully handled\n");
   }
   context->onchip.BRCR |= flag;
}

static int chargeFetch = -1;

void SH2KronosSetFetchCost(void) {
  if (chargeFetch < 0) chargeFetch = (getenv("KRONOS_NO_FETCH_COST") == NULL);
}

FASTCALL void SH2KronosInterpreterExec(SH2_struct *context, u32 cycles)
{
  if (chargeFetch < 0) SH2KronosSetFetchCost();
  context->target_cycles = context->cycles + cycles;
    SH2HandleInterrupts(context);
  while ((context->cycles < context->target_cycles) || (context->doNotInterrupt != 0)) {
    context->doNotInterrupt = 0;
    //NOTE: it can happen that next cachecode is generating a SH2HandleInterrupts which is normally forbidden when context->doNotInterrupt is not 0
    //Not sure it has a functionnal effect anyway
    // if (context == SSH2) YuiMsg("%x\n", context->regs.PC);
    /* Perform the instruction fetch for its side effects, then dispatch
     * through the decoded-handler cache.
     *
     * The fetch is not free in emulated time. HighWramMemoryReadWord() adds 2
     * cycles on a DRAM row change and LowWramMemoryReadWord() adds 4, and
     * SH2ReadWordRaw() calls SH2UpdateABusAccess(), which drives isBlocked.
     * This loop dispatched straight from the cache without fetching, so the
     * performance core charged nothing for any instruction fetch and its
     * emulated clock ran ahead of the debug core's on the same code.
     *
     * That matters because the two SH2s are interleaved in blocks of
     * MIN_STEP_RUN cycles rather than instruction by instruction: a cycle
     * count that is systematically short moves where the block boundaries
     * fall, and games whose master and slave share an unguarded structure
     * lose the race. Kamen Rider and Space Jam both run on the debug core,
     * which refetches every instruction and so pays the cost.
     *
     * The cache still saves the decode; only the fetch is paid back. */
    u32 page = (context->regs.PC >> 20) & 0xFFF;
    u32 id = cacheId[page];
    /* KRONOS_NO_FETCH_COST restores the old behaviour at runtime, so a
       regression can be pinned on this change without rebuilding. */
    if (SH2PipelineModel) {
      /* Le modele de pipeline a besoin de l'instruction : lecture meme si
         KRONOS_NO_FETCH_COST est positionne. */
      SH2PipelineBefore(context, krfetchlist[page](context, context->regs.PC));
    } else if (chargeFetch && !SH2FastTiming) (void)krfetchlist[page](context, context->regs.PC);
    cacheCode[context->isslave][id][(context->regs.PC >> 1) & cacheMask[id]](context);
  }
  context->target_cycles = 0;
}

FASTCALL void SH2KronosInterpreterExecSave(SH2_struct *context, u32 cycles, sh2regs_struct *oldRegs)
{
  context->target_cycles = context->cycles + cycles;
  SH2HandleInterrupts(context);
  while ((context->cycles < context->target_cycles) || (context->doNotInterrupt != 0)) {
    context->doNotInterrupt = 0;
    //NOTE: it can happen that next cachecode is generating a SH2HandleInterrupts which is normally forbidden when context->doNotInterrupt is not 0
    //Not sure it has a functionnal effect anyway
    memcpy(oldRegs, &context->regs, sizeof(sh2regs_struct));
    int id = (context->regs.PC >> 20) & 0xFFF;
    // if (context == SSH2) YuiMsg("%x\n", context->regs.PC);
    u16 opcode = krfetchlist[id](context, context->regs.PC);
    if (SH2PipelineModel) SH2PipelineBefore(context, opcode);
    (void)SH2TakeInstructionCommit(context);
    if(context->isBlocked == 0) opcodeTable[opcode](context);
    if(context->isBlocked != 0) {
      context->cycles = context->target_cycles;
      /* Instruction dont l'effet ne doit pas etre refait (lancement d'un
         SCU-DMA par DxEN, voir SH2CommitCurrentInstruction()) : elle reste
         executee, seul le reste de la tranche est perdu. */
      if (!SH2TakeInstructionCommit(context))
        memcpy(&context->regs, oldRegs, sizeof(sh2regs_struct));
      context->target_cycles = 0;
      return;
    }
  }
  context->target_cycles = 0;
}

static int enableTrace = 0;

FASTCALL void SH2KronosDebugInterpreterExecSave(SH2_struct *context, u32 cycles, sh2regs_struct *oldRegs) {
  context->target_cycles = context->cycles + cycles;

    SH2HandleInterrupts(context);

   while ((context->cycles < context->target_cycles) || (context->doNotInterrupt != 0))
   {
     context->doNotInterrupt = 0;
     //NOTE: it can happen that next cachecode is generating a SH2HandleInterrupts which is normally forbidden when context->doNotInterrupt is not 0
     //Not sure it has a functionnal effect anyway
#ifdef SH2_UBC
      int ubcinterrupt=0, ubcflag=0;
#endif

      if (SH2HandleBreakpoints(context)) {
        return;
      }

#ifdef SH2_UBC
      if (context->onchip.BBRA & (BBR_CPA_CPU | BBR_IDA_INST | BBR_RWA_READ)) // Break on cpu, instruction, read cycles
      {
         if (context->onchip.BARA.all == (context->regs.PC & (~context->onchip.BAMRA.all)))
         {
            LOG("Trigger UBC A interrupt: PC = %08X\n", context->regs.PC);
            if (!(context->onchip.BRCR & BRCR_PCBA))
            {
               // Break before instruction fetch
             SH2UBCInterrupt(context, BRCR_CMFCA);
            }
            else
            {
              // Break after instruction fetch
               ubcinterrupt=1;
               ubcflag = BRCR_CMFCA;
            }
         }
      }
      else if(context->onchip.BBRB & (BBR_CPA_CPU | BBR_IDA_INST | BBR_RWA_READ)) // Break on cpu, instruction, read cycles
      {
         if (context->onchip.BARB.all == (context->regs.PC & (~context->onchip.BAMRB.all)))
         {
            LOG("Trigger UBC B interrupt: PC = %08X\n", context->regs.PC);
            if (!(context->onchip.BRCR & BRCR_PCBB))
            {
               // Break before instruction fetch
               SH2UBCInterrupt(context, BRCR_CMFCB);
            }
            else
            {
               // Break after instruction fetch
               ubcinterrupt=1;
               ubcflag = BRCR_CMFCB;
            }
         }
      }
#endif

      memcpy(oldRegs, &context->regs, sizeof(sh2regs_struct));

      // Fetch Instruction
      int id = (context->regs.PC >> 20) & 0xFFF;
      uint8_t shallExecute = 1;
      if (cacheCode[context->isslave][cacheId[id]][(context->regs.PC >> 1) & cacheMask[cacheId[id]]] == BUPDetectInit) {
        shallExecute = 0;
        BUPDetectInit(context);
      }
      if (cacheCode[context->isslave][cacheId[id]][(context->regs.PC >> 1) & cacheMask[cacheId[id]]] == BUPInstallHooks) {
        shallExecute = 0;
        BUPInstallHooks(context);
      }
      for (int i = 0; i<10; i++) {
        if (cacheCode[context->isslave][cacheId[id]][(context->regs.PC >> 1) & cacheMask[cacheId[id]]] == BUPEntries[i]) {
          shallExecute = 0;
          BUPEntries[i](context);
          break;
        }
      }
      if (cacheCode[context->isslave][cacheId[id]][(context->regs.PC >> 1) & cacheMask[cacheId[id]]] == outOfInt) {
        //OutOfInt
        context->interruptReturnAddress = 0;
      }

#ifdef DMPHISTORY
    context->pchistory_index++;
    context->pchistory[context->pchistory_index & (MAX_DMPHISTORY - 1)] = context->regs.PC;
    context->regshistory[context->pchistory_index & (MAX_DMPHISTORY - 1)] = context->regs;
#endif


      // Execute it
      if (shallExecute != 0) {
        context->instruction = krfetchlist[id](context, context->regs.PC);
        if (SH2PipelineModel) SH2PipelineBefore(context, context->instruction);
#ifdef HAVE_SH2TRACE
        if (SH2TraceActive) TraceInstr(context);
#endif
        /* Comme SH2KronosInterpreterExecSave() (coeur Performance), qui ne
           touche pas cacheCode : un crochet decodeInt reste en place et
           l'interruption sera prise par la boucle normale. */
        if (cacheCode[context->isslave][cacheId[id]][(context->regs.PC >> 1) & cacheMask[cacheId[id]]] != decodeInt)
          cacheCode[context->isslave][cacheId[id]][(context->regs.PC >> 1) & cacheMask[cacheId[id]]] = opcodeTable[context->instruction];
        (void)SH2TakeInstructionCommit(context);
        if(context->isBlocked == 0) {
          if (SH2ProfileActive) SH2ProfileHook(context);
          SH2HandleBackTrace(context);
          SH2HandleStepOverOut(context);
          SH2HandleTrackInfLoop(context);
          opcodeTable[context->instruction](context);
        }
      }
      if(context->isBlocked != 0) {
        context->cycles = context->target_cycles;
        /* Voir SH2KronosInterpreterExecSave() et
           SH2CommitCurrentInstruction() (sh2core.c). */
        if (!SH2TakeInstructionCommit(context)) {
          memcpy(&context->regs, oldRegs, sizeof(sh2regs_struct));
#ifdef HAVE_SH2TRACE
          if (SH2TraceActive) TraceDiscard(context);   /* rejoue plus tard */
#endif
        }
        return;
      }
      if (context->bp.inbreakpoint) {
        return;
      }
#ifdef SH2_UBC
    if (ubcinterrupt)
       SH2UBCInterrupt(context, ubcflag);
#endif
   }
}


FASTCALL void SH2KronosDebugInterpreterExec(SH2_struct *context, u32 cycles)
{
  context->target_cycles = context->cycles + cycles;

    SH2HandleInterrupts(context);
   while ((context->cycles < context->target_cycles) || (context->doNotInterrupt != 0))

   {
     context->doNotInterrupt = 0;
     if (SH2HandleBreakpoints(context)) {
       return;
     }
#ifdef SH2_UBC
      int ubcinterrupt=0, ubcflag=0;
#endif

#ifdef SH2_UBC
      if (context->onchip.BBRA & (BBR_CPA_CPU | BBR_IDA_INST | BBR_RWA_READ)) // Break on cpu, instruction, read cycles
      {
         if (context->onchip.BARA.all == (context->regs.PC & (~context->onchip.BAMRA.all)))
         {
            LOG("Trigger UBC A interrupt: PC = %08X\n", context->regs.PC);
            if (!(context->onchip.BRCR & BRCR_PCBA))
            {
               // Break before instruction fetch
	           SH2UBCInterrupt(context, BRCR_CMFCA);
            }
            else
            {
            	// Break after instruction fetch
               ubcinterrupt=1;
               ubcflag = BRCR_CMFCA;
            }
         }
      }
      else if(context->onchip.BBRB & (BBR_CPA_CPU | BBR_IDA_INST | BBR_RWA_READ)) // Break on cpu, instruction, read cycles
      {
         if (context->onchip.BARB.all == (context->regs.PC & (~context->onchip.BAMRB.all)))
         {
            LOG("Trigger UBC B interrupt: PC = %08X\n", context->regs.PC);
            if (!(context->onchip.BRCR & BRCR_PCBB))
            {
          	   // Break before instruction fetch
       	       SH2UBCInterrupt(context, BRCR_CMFCB);
            }
            else
            {
               // Break after instruction fetch
               ubcinterrupt=1;
               ubcflag = BRCR_CMFCB;
            }
         }
      }
#endif

      // Fetch Instruction
      int id = (context->regs.PC >> 20) & 0xFFF;

#ifdef DMPHISTORY
	  context->pchistory_index++;
	  context->pchistory[context->pchistory_index & (MAX_DMPHISTORY - 1)] = context->regs.PC;
	  context->regshistory[context->pchistory_index & (MAX_DMPHISTORY - 1)] = context->regs;
#endif



      uint8_t shallExecute = 1;
      if (cacheCode[context->isslave][cacheId[id]][(context->regs.PC >> 1) & cacheMask[cacheId[id]]] == BUPDetectInit) {
        shallExecute = 0;
        BUPDetectInit(context);
      }
      if (cacheCode[context->isslave][cacheId[id]][(context->regs.PC >> 1) & cacheMask[cacheId[id]]] == BUPInstallHooks) {
        shallExecute = 0;
        BUPInstallHooks(context);
      }
      for (int i = 0; i<10; i++) {
        if (cacheCode[context->isslave][cacheId[id]][(context->regs.PC >> 1) & cacheMask[cacheId[id]]] == BUPEntries[i]) {
          shallExecute = 0;
          BUPEntries[i](context);
          break;
        }
      }
      if (cacheCode[context->isslave][cacheId[id]][(context->regs.PC >> 1) & cacheMask[cacheId[id]]] == outOfInt) {
        //OutOfInt
        context->interruptReturnAddress = 0;
      }
      /* Interruption en cours de tranche, comme le coeur Performance.
       *
       * SH2EvaluateInterrupt() -> SH2KronosNotifyInterrupt() pose decodeInt
       * sur la prochaine instruction ; le coeur Performance l'execute, puis
       * prend l'interruption des que INTERRUPT_HANDLING_DELAY cycles sont
       * ecoules. Cette boucle ecrasait le crochet sans l'appeler : le coeur
       * Debug ne prenait les interruptions qu'en debut de tranche
       * (SH2HandleInterrupts() en tete de fonction), jusqu'a MIN_STEP_RUN
       * cycles plus tard, et ne servait pas de reference pour la latence. */
      if ((shallExecute != 0) &&
          (cacheCode[context->isslave][cacheId[id]][(context->regs.PC >> 1) & cacheMask[cacheId[id]]] == decodeInt)) {
        shallExecute = 0;
        decodeInt(context);
        if (context->bp.inbreakpoint) {
          return;
        }
      }
      // Execute it
      if (shallExecute != 0) {
        context->instruction = krfetchlist[id](context, context->regs.PC);
        if (SH2PipelineModel) SH2PipelineBefore(context, context->instruction);
#ifdef HAVE_SH2TRACE
        if (SH2TraceActive) TraceInstr(context);
#endif
        if (SH2ProfileActive) SH2ProfileHook(context);
        SH2HandleBackTrace(context);
        SH2HandleStepOverOut(context);
        SH2HandleTrackInfLoop(context);
        cacheCode[context->isslave][cacheId[id]][(context->regs.PC >> 1) & cacheMask[cacheId[id]]] = opcodeTable[context->instruction];
        opcodeTable[context->instruction](context);
        if (context->bp.inbreakpoint) {
          return;
        }
      }

#ifdef SH2_UBC
	  if (ubcinterrupt)
	     SH2UBCInterrupt(context, ubcflag);
#endif
   }

}

FASTCALL void SH2KronosInterpreterTestExec(SH2_struct *context, u32 cycles)
{
  context->target_cycles = context->cycles + cycles;
  u32 id = cacheId[(context->regs.PC >> 20) & 0xFFF];
  cacheCode[context->isslave][id][(context->regs.PC >> 1) & cacheMask[id]](context);
  context->target_cycles = 0;
}


FASTCALL void SH2KronosInterpreterAddCycles(SH2_struct *context, u32 value)
{
  context->cycles += value;
}
//////////////////////////////////////////////////////////////////////////////

void SH2KronosInterpreterGetRegisters(SH2_struct *context, sh2regs_struct *regs)
{
   memcpy(regs, &context->regs, sizeof(sh2regs_struct));
}

//////////////////////////////////////////////////////////////////////////////

u32 SH2KronosInterpreterGetGPR(SH2_struct *context, int num)
{
    return context->regs.R[num];
}

//////////////////////////////////////////////////////////////////////////////

u32 SH2KronosInterpreterGetSR(SH2_struct *context)
{
    return context->regs.SR.all;
}

//////////////////////////////////////////////////////////////////////////////

u32 SH2KronosInterpreterGetGBR(SH2_struct *context)
{
    return context->regs.GBR;
}

//////////////////////////////////////////////////////////////////////////////

u32 SH2KronosInterpreterGetVBR(SH2_struct *context)
{
    return context->regs.VBR;
}

//////////////////////////////////////////////////////////////////////////////

u32 SH2KronosInterpreterGetMACH(SH2_struct *context)
{
    return context->regs.MACH;
}

//////////////////////////////////////////////////////////////////////////////

u32 SH2KronosInterpreterGetMACL(SH2_struct *context)
{
    return context->regs.MACL;
}

//////////////////////////////////////////////////////////////////////////////

u32 SH2KronosInterpreterGetPR(SH2_struct *context)
{
    return context->regs.PR;
}

//////////////////////////////////////////////////////////////////////////////

u32 SH2KronosInterpreterGetPC(SH2_struct *context)
{
    return context->regs.PC;
}

//////////////////////////////////////////////////////////////////////////////

void SH2KronosInterpreterSetRegisters(SH2_struct *context, const sh2regs_struct *regs)
{
   memcpy(&context->regs, regs, sizeof(sh2regs_struct));
   SH2HandleInterrupts(context);
}

//////////////////////////////////////////////////////////////////////////////

void SH2KronosInterpreterSetGPR(SH2_struct *context, int num, u32 value)
{
    context->regs.R[num] = value;
}

//////////////////////////////////////////////////////////////////////////////

void SH2KronosInterpreterSetSR(SH2_struct *context, u32 value)
{
    context->regs.SR.all = value;
}

//////////////////////////////////////////////////////////////////////////////

void SH2KronosInterpreterSetGBR(SH2_struct *context, u32 value)
{
    context->regs.GBR = value;
}

//////////////////////////////////////////////////////////////////////////////

void SH2KronosInterpreterSetVBR(SH2_struct *context, u32 value)
{
    context->regs.VBR = value;
}

//////////////////////////////////////////////////////////////////////////////

void SH2KronosInterpreterSetMACH(SH2_struct *context, u32 value)
{
    context->regs.MACH = value;
}

//////////////////////////////////////////////////////////////////////////////

void SH2KronosInterpreterSetMACL(SH2_struct *context, u32 value)
{
    context->regs.MACL = value;
}

//////////////////////////////////////////////////////////////////////////////

void SH2KronosInterpreterSetPR(SH2_struct *context, u32 value)
{
    context->regs.PR = value;
}

//////////////////////////////////////////////////////////////////////////////

void SH2KronosInterpreterSetPC(SH2_struct *context, u32 value)
{
    context->regs.PC = value;
}

void SH2KronosUpdateInterruptReturnHandling(SH2_struct *context) {
  //Clear previous hook
  int addr = context->interruptReturnAddress>>1;
  int id = (addr >> 19) & 0xFFF;
  cacheCode[context->isslave][cacheId[id]][addr & cacheMask[cacheId[id]]] = decode;
  //update hook reference to new PC
  context->interruptReturnAddress = context->regs.PC;
  addr = (context->regs.PC)>>1;
  id = (addr >> 19) & 0xFFF;
  cacheCode[context->isslave][cacheId[id]][addr & cacheMask[cacheId[id]]] = outOfInt;
}
void SH2KronosUpdateInterruptDebugReturnHandling(SH2_struct *context) {
  // while (context->branchDepth < 0) {
  //   //negative if coming from RTS
  //   //0 means we need to remove the trace of interrupt from RTS or RTE
  //   context->instruction = 0x000B; //Simulate rts to remove extra backtrace
  //   SH2HandleBackTrace(context);
  //   context->branchDepth++;
  // }
  SH2KronosUpdateInterruptReturnHandling(context);
}

//////////////////////////////////////////////////////////////////////////////

/* Pose le crochet decodeInt sur la prochaine instruction executee.
 *
 * L'ancienne version relisait le mot en PC par SH2MappedMemoryReadWord() pour
 * reconnaitre SLEEP (0x001B) et avancait alors le PC. Cette lecture est faite
 * hors de l'execution du CPU (souvent depuis le SCU ou l'autre CPU) et passe
 * par le chemin d'acces CPU : cycles factures, LRU du cache emule, drapeaux
 * d'acces au bus A, penalite DMAC. SH2sleep() leve maintenant isSleeping et
 * SH2HandleInterrupts() avance le PC au moment ou l'interruption est
 * acceptee, ce qui est aussi correct pour une interruption masquee (le CPU
 * ne doit pas sortir de veille). Pendant SLEEP, la prochaine instruction
 * executee est SLEEP elle-meme : le crochet est pose sur le PC. */
static void SH2KronosNotifyInterrupt(SH2_struct *context) {
  if (context->interruptReturnAddress == 0) {
    int addr = (context->regs.PC + 2)>>1;
    if ((context->target_cycles == 0) || context->isSleeping)
      addr = context->regs.PC>>1;

    int id = (addr >> 19) & 0xFFF;
    opcode_func *entry = &cacheCode[context->isslave][cacheId[id]][addr & cacheMask[cacheId[id]]];
    context->itTriggerCycles = context->cycles + INTERRUPT_HANDLING_DELAY;
    /* Voir isCodeHook() : on ne remplace pas un crochet BUP. L'interruption
     * latchee est alors prise au debut de la tranche suivante. */
    if (!isCodeHook(*entry)) *entry = decodeInt;
  }
}

static void insertInterruptReturnHandling(SH2_struct *context) {
  if (context->interruptReturnAddress == 0) {
    int addr = (context->regs.PC)>>1;
    int id = (addr >> 19) & 0xFFF;
    context->interruptReturnAddress = context->regs.PC;
    cacheCode[context->isslave][cacheId[id]][addr & cacheMask[cacheId[id]]] = outOfInt;
  }
}

static void notify(SH2_struct *context, u32 start, u32 length) {
  u32 i;
  opcode_func *const *codes = cacheCode[context->isslave];
  for (i=0; i<length; i+=2) {
    const u32 id = cacheId[((start + i) >> 20) & 0xFFF];
    opcode_func *entry = &codes[id][((start + i) >> 1) & cacheMask[id]];
    if (*entry != outOfInt)
      *entry = decode;
  }
}

/* Invalide le decodage des instructions ecrites, pour 'context' seulement.
 *
 * Le seul appelant, SH2WriteNotify() (sh2core.c), appelle deja cette
 * fonction pour les deux CPU. L'ancienne version notifiait en plus :
 *   - l'alias cache-through de l'adresse (| 0x20000000) : cacheId[] donne
 *     la meme table pour une page 0xxx et sa page 2xxx, et l'index
 *     (adresse >> 1) & cacheMask[] (au plus 0x1FFFFF) ne voit pas le bit
 *     29, donc la meme entree etait reecrite deux fois ;
 *   - l'autre CPU (deux alias) quand son cache etait coupe, alors que
 *     SH2WriteNotify() le notifie de toute facon juste apres.
 * Soit jusqu'a 8 passes de notify() par ecriture SH-2 (16 pour les
 * ecritures DMA qui appelaient SH2WriteNotify() pour chaque CPU) pour 2
 * utiles. Le resultat est identique : notify() ne fait que remettre
 * decode() (sauf sur outOfInt), une operation idempotente. */
void SH2KronosWriteNotify(SH2_struct *context, u32 start, u32 length){
  const u32 id = start >> 29;
  if ((id == 0x0) || (id == 0x1)) {
    notify(context, start & 0x1FFFFFFF, length);
  } else if (id == 0x6) {
    //Data Array access
    notify(context, start, length);
  } else if (id == 0x4) {
    /* 80000000-9FFFFFFF : miroir du tableau de donnees (memory.c). Le code
       qui y est decode l'est sous son adresse C0000000 (cacheId 7). */
    notify(context, (start & 0x1FFFFFFF) | 0xC0000000, length);
  }
}

//////////////////////////////////////////////////////////////////////////////
SH2Interface_struct SH2KronosInterpreter = {
   SH2CORE_KRONOS_INTERPRETER,
   "SH2 Performance",

   SH2KronosInterpreterInit,
   SH2KronosInterpreterDeInit,
   SH2KronosInterpreterReset,
   SH2KronosInterpreterExec,
   SH2KronosInterpreterExecSave,
   SH2KronosInterpreterTestExec,

   SH2KronosInterpreterGetRegisters,
   SH2KronosInterpreterGetGPR,
   SH2KronosInterpreterGetSR,
   SH2KronosInterpreterGetGBR,
   SH2KronosInterpreterGetVBR,
   SH2KronosInterpreterGetMACH,
   SH2KronosInterpreterGetMACL,
   SH2KronosInterpreterGetPR,
   SH2KronosInterpreterGetPC,

   SH2KronosInterpreterSetRegisters,
   SH2KronosInterpreterSetGPR,
   SH2KronosInterpreterSetSR,
   SH2KronosInterpreterSetGBR,
   SH2KronosInterpreterSetVBR,
   SH2KronosInterpreterSetMACH,
   SH2KronosInterpreterSetMACL,
   SH2KronosInterpreterSetPR,
   SH2KronosInterpreterSetPC,
   SH2KronosIOnFrame,

   SH2KronosNotifyInterrupt,

   SH2KronosWriteNotify,
   SH2KronosInterpreterAddCycles,
   SH2KronosUpdateInterruptReturnHandling
};

//////////////////////////////////////////////////////////////////////////////
SH2Interface_struct SH2KronosDebugInterpreter = {
   SH2CORE_KRONOS_DEBUG_INTERPRETER,
   "SH2 Debug",

   SH2KronosInterpreterDebugInit,
   SH2KronosInterpreterDeInit,
   SH2KronosInterpreterReset,
   SH2KronosDebugInterpreterExec,
   SH2KronosDebugInterpreterExecSave,
   SH2KronosInterpreterTestExec,

   SH2KronosInterpreterGetRegisters,
   SH2KronosInterpreterGetGPR,
   SH2KronosInterpreterGetSR,
   SH2KronosInterpreterGetGBR,
   SH2KronosInterpreterGetVBR,
   SH2KronosInterpreterGetMACH,
   SH2KronosInterpreterGetMACL,
   SH2KronosInterpreterGetPR,
   SH2KronosInterpreterGetPC,

   SH2KronosInterpreterSetRegisters,
   SH2KronosInterpreterSetGPR,
   SH2KronosInterpreterSetSR,
   SH2KronosInterpreterSetGBR,
   SH2KronosInterpreterSetVBR,
   SH2KronosInterpreterSetMACH,
   SH2KronosInterpreterSetMACL,
   SH2KronosInterpreterSetPR,
   SH2KronosInterpreterSetPC,
   SH2KronosIOnFrame,

   SH2KronosNotifyInterrupt,

   SH2KronosWriteNotify,
   SH2KronosInterpreterAddCycles,
   SH2KronosUpdateInterruptDebugReturnHandling
};
