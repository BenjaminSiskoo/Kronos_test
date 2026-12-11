/*  Copyright 2003-2006 Guillaume Duhamel
    Copyright 2005-2006 Theo Berkau
    Copyright 2015 Shinya Miyamoto(devmiyax)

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

/*! \file scu.c
    \brief SCU emulation functions.
*/

#include <stdlib.h>
#include "scu.h"
#include "debug.h"
#include "memory.h"
#include "sh2core.h"
#include "vdp1.h"
#include "yabause.h"
#include <inttypes.h>

/* Ecritures d'une DMA SCU dans la zone des registres VDP1 (25D00000-25D7FFFF).
 *
 * Quand une DMA sequentielle entre dans cette zone, seule sa premiere
 * ecriture de registre est prise en compte ; les suivantes sont ignorees.
 * C'est le comportement de Mednafen (ss/scu.inc, SCU_DMA_VDP1WriteIgnoreKludge,
 * remis a 0 par StartDMATransfer() et par toute ecriture DMA dans la VRAM ou
 * le frame buffer VDP1) : une ecriture est ignoree si elle vise 25D00004 ou
 * au-dela alors qu'une ecriture de registre a deja eu lieu, ou si son rang
 * est impair.
 *
 * GunBlaze-S (T-19710G) : un fichier de sprites sans donnees (en-tete MAD,
 * compteurs nuls, FAD 0DFF) fait lancer au jeu une DMA niveau 0 de
 * 06095728 vers 25C20620 avec D0C = 0, soit 100000H octets (TECH#39). Elle
 * traverse la VRAM et le frame buffer VDP1 puis la zone des registres.
 * Kronos appliquait toutes ces ecritures (et, avec addr &= 0xFF dans
 * Vdp1WriteWord, repetees tous les 256 octets) : PTMR finissait a 0, le VDP1
 * ne tracait plus, EDSR.CEF ne remontait jamais et la synchronisation de
 * changement de frame du jeu (V-Blank OUT 0605CC54, attente 0605CB1E)
 * bouclait sur un ecran noir. Avec cette regle, seul TVMR est ecrit par la
 * DMA et PTMR garde la valeur 2 posee par le jeu. */
static u32 ScuDmaVdp1RegWriteCount = 0;

static INLINE void ScuDmaVdp1RegReset(void) {
  ScuDmaVdp1RegWriteCount = 0;
}

static INLINE int ScuDmaVdp1RegWriteIgnored(u32 addr) {
  u32 a = addr & 0x07FFFFFF;
  int ignore;
  if ((a < 0x05C00000) || (a > 0x05D7FFFF))
    return 0;
  if (a < 0x05D00000) {
    /* VRAM ou frame buffer VDP1 */
    ScuDmaVdp1RegWriteCount = 0;
    return 0;
  }
  ignore = ((a >= 0x05D00004) && (ScuDmaVdp1RegWriteCount > 0))
        || (ScuDmaVdp1RegWriteCount & 1);
  ScuDmaVdp1RegWriteCount++;
  return ignore;
}

static void ScuDmaWriteByte(u32 addr, u8 val) {
  if (ScuDmaVdp1RegWriteIgnored(addr)) return;
  DMAMappedMemoryWriteByte(addr, val);
}

static void ScuDmaWriteWord(u32 addr, u16 val) {
  if (ScuDmaVdp1RegWriteIgnored(addr)) return;
  DMAMappedMemoryWriteWord(addr, val);
}

static void ScuDmaWriteLong(u32 addr, u32 val) {
  u32 a = addr & 0x07FFFFFF;
  if ((a >= 0x05D00000) && (a <= 0x05D7FFFF)) {
    /* registres VDP1 : bus 16 bits, deux ecritures */
    ScuDmaWriteWord(addr, (u16)(val >> 16));
    ScuDmaWriteWord(addr + 2, (u16)val);
    return;
  }
  (void)ScuDmaVdp1RegWriteIgnored(addr);
  DMAMappedMemoryWriteLong(addr, val);
}

/* Toutes les ecritures DMA de ce fichier passent par les fonctions
   ci-dessus. */
#define DMAMappedMemoryWriteByte ScuDmaWriteByte
#define DMAMappedMemoryWriteWord ScuDmaWriteWord
#define DMAMappedMemoryWriteLong ScuDmaWriteLong

Scu * ScuRegs;
scudspregs_struct * ScuDsp;

/* Port de donnees du DSP (25FE008C) : l'adresse ecrite dans 25FE0088 tient
 * sur 8 bits (bits 7-6 = page de la Data RAM, bits 5-0 = mot) et avance
 * d'un mot apres chaque lecture ou ecriture du port. Apres le mot 63 elle
 * passe au mot 0 de la page suivante, et apres le mot 63 de la page 3 elle
 * revient au mot 0 de la page 0 : on charge ainsi les 256 mots de la Data
 * RAM d'un seul trait.
 *
 * C'etait le comportement de Kronos avant be4d0be5 (indice non masque dans
 * MD[4][64], contigu), sauf le retour a 0 apres 255 : l'indice sortait
 * alors de MD. be4d0be5 avait fait reboucler l'adresse dans la page, ce
 * qu'aucun document du workspace n'indique (le SCU User's Manual ST-097
 * n'y est pas) : X-Men vs. Street Fighter ecrit 256 mots d'affilee depuis
 * la page 0 avant d'afficher ses ecrans, les pages 1 a 3 restaient vides,
 * le DSP calculait une palette nulle et l'ecran restait noir apres Start.
 * Instrumentation : 4 passages de page par chargement (trames 814, 1533),
 * image correcte une fois le passage retabli. */
static void ScuDspDataPortNext(void) {
  u32 a = ((u32)(ScuDsp->DataRamPage & 3) << 6) | (ScuDsp->DataRamReadAddress & 0x3F);
  a = (a + 1) & 0xFF;
  ScuDsp->DataRamPage = (u8)(a >> 6);
  ScuDsp->DataRamReadAddress = (u8)(a & 0x3F);
}
scubp_struct * ScuBP;
static int incFlg[4] = { 0 };
static void ScuTestInterruptMask(u8 id);
static void ScuTestAllInterrupt();
static void ScuWithdrawInterrupt(void);

static u8 accessCPUBus;
static u8 accessVdp1Ram;

static u8 currentInterrupt = 0xFF;
static u8 needEvaluate = 0;

void step_dsp_dma(scudspregs_struct *sc);

//#define DSPLOG

#ifdef DSPLOG
static FILE * slogp = NULL;
#endif

//////////////////////////////////////////////////////////////////////////////

int ScuInit(void) {

   if ((ScuRegs = (Scu *) calloc(1, sizeof(Scu))) == NULL)
      return -1;

   memset(&ScuRegs->dma0, 0, sizeof(ScuRegs->dma0));
   memset(&ScuRegs->dma1, 0, sizeof(ScuRegs->dma1));
   memset(&ScuRegs->dma2, 0, sizeof(ScuRegs->dma2));
   ScuRegs->dma0.id = 1;
   ScuRegs->dma1.id = 2;
   ScuRegs->dma2.id = 3;

   accessCPUBus = 0;
   accessVdp1Ram = 0;

   if ((ScuDsp = (scudspregs_struct *) calloc(1, sizeof(scudspregs_struct))) == NULL)
      return -1;

   if ((ScuBP = (scubp_struct *) calloc(1, sizeof(scubp_struct))) == NULL)
      return -1;

   ScuDsp->jmpaddr = 0xFFFFFFFF;

   for (int i = 0; i < MAX_BREAKPOINTS; i++)
      ScuBP->codebreakpoint[i].addr = 0xFFFFFFFF;
   ScuBP->numcodebreakpoints = 0;
   ScuBP->BreakpointCallBack=NULL;
   ScuBP->inbreakpoint=0;

   return 0;
}

//////////////////////////////////////////////////////////////////////////////

void ScuDeInit(void) {
   if (ScuRegs)
      free(ScuRegs);
   ScuRegs = NULL;

   if (ScuDsp)
      free(ScuDsp);
   ScuDsp = NULL;

   if (ScuBP)
      free(ScuBP);
   ScuBP = NULL;
}

//////////////////////////////////////////////////////////////////////////////

static void ScuDmaEndReset(void);

void ScuReset(u8 powering_up) {
   if (ScuRegs == NULL) return;

   ScuRegs->IMS = 0xBFFF;
   ScuRegs->IST = 0x0;
   ScuRegs->AIACK = 0x0;
   ScuRegs->ASR0 = ScuRegs->ASR1 = 0x0;
   ScuRegs->AREF = 0x0;
   ScuRegs->RSEL = 0x0;
   ScuRegs->VER = 0x04; // Looks like all consumer saturn's used at least version 4


   ScuRegs->D0AD = ScuRegs->D1AD = ScuRegs->D2AD = 0x101;
   ScuRegs->D0EN = ScuRegs->D1EN = ScuRegs->D2EN = 0x0;
   ScuRegs->D0MD = ScuRegs->D1MD = ScuRegs->D2MD = 0x7;
   ScuRegs->DSTP = 0x0;
   ScuRegs->DSTA = 0x0;

   ScuDsp->ProgControlPort.all = 0;
   ScuRegs->PDA = 0x0;

   if (powering_up != 0) {
     ScuRegs->T1MD = 0x0;
     ScuRegs->timer0 = 0;
     ScuRegs->timer1 = 0;
   }

   ScuRegs->dma0_time = 0;
   ScuRegs->dma1_time = 0;
   ScuRegs->dma2_time = 0;

   memset((void *)ScuRegs->interrupts, 0, sizeof(scuinterrupt_struct) * 30);
   ScuRegs->NumberOfInterrupts = 0;

   memset(&ScuRegs->dma0, 0, sizeof(ScuRegs->dma0));
   memset(&ScuRegs->dma1, 0, sizeof(ScuRegs->dma1));
   memset(&ScuRegs->dma2, 0, sizeof(ScuRegs->dma2));

   ScuRegs->dma0.id = 1;
   ScuRegs->dma1.id = 2;
   ScuRegs->dma2.id = 3;
   ScuDmaEndReset();

   currentInterrupt = 0xFF;

   // ScuTestInterruptMask();

}

//////////////////////////////////////////////////////////////////////////////

//////////////////////////////////////////////////////////////////////////////

static void DoDMA(u32 ReadAddress, unsigned int ReadAdd,
                  u32 WriteAddress, unsigned int WriteAdd,
                  u32 TransferSize)
{
  //LOG("DoDMA src=%08X,dst=%08X,size=%d\n", ReadAddress, WriteAddress, TransferSize);
   if (ReadAdd == 0) {
      // DMA fill
      // Is it a constant source or a register whose value can change from
      // read to read?
      /* "Source constante" = remplissage : la branche correspondante lit UN
       * seul long word et le reecrit jusqu'a la fin du transfert. Ce n'est
       * legitime que lorsque la valeur d'incrementation de lecture est nulle,
       * cas ou l'adresse source ne bouge pas et ou le materiel relit le meme
       * mot. SucDmaExec() garde d'ailleurs deja la sienne sous ReadAdd == 0.
       *
       * Le test portait sur la REGION de l'adresse source -- Work RAM haute
       * et basse, Sound RAM, VRAM VDP1 -- ce qui n'a aucun rapport. Toute
       * copie normale depuis la Work RAM vers le B-Bus etait donc convertie
       * en remplissage et perdait ses donnees.
       *
       * La branche de copie traite correctement ReadAdd == 0 : elle ajoute 0
       * a chaque tour et relit la meme adresse. La branche "constante" n'est
       * qu'une optimisation, aucun cas n'est perdu. */
      int constant_source = (ReadAdd == 0);

      if ((WriteAddress & 0x1FFFFFFF) >= 0x5A00000
            && (WriteAddress & 0x1FFFFFFF) < 0x5FF0000) {
         // Fill a 32-bit value in 16-bit units.  We have to be careful to
         // avoid misaligned 32-bit accesses, because some hardware (e.g.
         // PSP) crashes on such accesses.
         if (constant_source) {
            u32 counter = 0;
            u32 val;
            if (ReadAddress & 2) {  // Avoid misaligned access
               val = DMAMappedMemoryReadWord(ReadAddress) << 16
                   | DMAMappedMemoryReadWord(ReadAddress+2);
            } else {
               val = DMAMappedMemoryReadLong(ReadAddress);
            }
            while (counter < TransferSize) {
               DMAMappedMemoryWriteWord(WriteAddress, (u16)(val >> 16));
               WriteAddress += WriteAdd;
               DMAMappedMemoryWriteWord( WriteAddress, (u16)val);
               WriteAddress += WriteAdd;
               counter += 4;
            }
         } else {
            u32 counter = 0;
            while (counter < TransferSize) {
               /* Meme precaution d'alignement que dans la branche
                * constant_source ci-dessus : depuis que constant_source ne
                * capture plus toutes les sources en Work RAM, ce chemin est
                * atteint avec des adresses source impaires en mots. */
               u32 tmp;
               if (ReadAddress & 2) {
                  tmp = DMAMappedMemoryReadWord(ReadAddress) << 16
                      | DMAMappedMemoryReadWord(ReadAddress + 2);
               } else {
                  tmp = DMAMappedMemoryReadLong(ReadAddress);
               }
               DMAMappedMemoryWriteWord(WriteAddress, (u16)(tmp >> 16));
               WriteAddress += WriteAdd;
               DMAMappedMemoryWriteWord(WriteAddress, (u16)tmp);
               WriteAddress += WriteAdd;
               ReadAddress += ReadAdd;
               counter += 4;
            }
         }
      }
      else {
         // Fill in 32-bit units (always aligned).
         u32 start = WriteAddress;
         if (constant_source) {
            u32 val = DMAMappedMemoryReadLong(ReadAddress);
            u32 counter = 0;
            while (counter < TransferSize) {
               DMAMappedMemoryWriteLong(WriteAddress, val);
               ReadAddress += ReadAdd;
               WriteAddress += WriteAdd;
               counter += 4;
            }
         } else {
            u32 counter = 0;
            while (counter < TransferSize) {
               DMAMappedMemoryWriteLong(WriteAddress,
                                     DMAMappedMemoryReadLong(ReadAddress));
               ReadAddress += ReadAdd;
               WriteAddress += WriteAdd;
               counter += 4;
            }
         }
         // Inform the SH-2 core in case it was a write to main RAM.
         SH2WriteNotify(MSH2, start, WriteAddress - start);
         SH2WriteNotify(SSH2, start, WriteAddress - start);
      }

   }

   else {
      // DMA copy
      // Access to B-BUS?
      if ( ((WriteAddress & 0x1FFFFFFF) >= 0x5A00000  && (WriteAddress & 0x1FFFFFFF) < 0x5FF0000) ) {
         // Copy in 16-bit units, avoiding misaligned accesses.
         u32 counter = 0;
         if (ReadAddress & 2) {  // Avoid misaligned access
            u16 tmp = DMAMappedMemoryReadWord(ReadAddress);
            DMAMappedMemoryWriteWord(WriteAddress, tmp);
            WriteAddress += WriteAdd;
            ReadAddress += 2;
            counter += 2;
         }
         if (TransferSize >= 3)
         {
            while (counter < TransferSize-2) {
               u32 tmp = DMAMappedMemoryReadLong(ReadAddress);
               DMAMappedMemoryWriteWord(WriteAddress, (u16)(tmp >> 16));
               WriteAddress += WriteAdd;
               DMAMappedMemoryWriteWord(WriteAddress, (u16)tmp);
               WriteAddress += WriteAdd;
               ReadAddress += 4;
               counter += 4;
            }
         }
         if (counter < TransferSize) {
            u16 tmp = DMAMappedMemoryReadWord(ReadAddress);
            DMAMappedMemoryWriteWord(WriteAddress, tmp);
            WriteAddress += WriteAdd;
            ReadAddress += 2;
            counter += 2;
         }
      }
      else if (((ReadAddress & 0x1FFFFFFF) >= 0x5A00000 && (ReadAddress & 0x1FFFFFFF) < 0x5FF0000)) {
        u32 counter = 0;
        while (counter < TransferSize) {
          u16 tmp = DMAMappedMemoryReadWord(ReadAddress);
          DMAMappedMemoryWriteWord(WriteAddress, tmp);
          WriteAddress += (WriteAdd>>1);
          ReadAddress += 2;
          counter += 2;
        }
      }
      else {
         u32 counter = 0;
         u32 start = WriteAddress;
         while (counter < TransferSize) {
            DMAMappedMemoryWriteLong(WriteAddress, DMAMappedMemoryReadLong(ReadAddress));
            ReadAddress += 4;
            WriteAddress += WriteAdd;
            counter += 4;
         }
         /* Inform the SH-2 core in case it was a write to main RAM */
         SH2WriteNotify(MSH2, start, WriteAddress - start);
         SH2WriteNotify(SSH2, start, WriteAddress - start);
      }
   }  // Fill / copy
}

//////////////////////////////////////////////////////////////////////////////

static u32 readgensrc(u8 num)
{
   if( num <= 7  ){
     incFlg[(num & 0x3)] |= ((num >> 2) & 0x01);
     // Finish Previous DMA operation
     if (ScuDsp->dsp_dma_wait > 0) {
       ScuDsp->dsp_dma_wait = 0;
       step_dsp_dma(ScuDsp);
     }
     //LOG("readgensrc from [%d][%d]= %08X", (num & 0x3), ScuDsp->CT[(num & 0x3)] & 0x3F, ScuDsp->MD[(num & 0x3)][ScuDsp->CT[(num & 0x3)] & 0x3F]);
     return ScuDsp->MD[(num & 0x3)][ScuDsp->CT[(num & 0x3)]&0x3F];
   }else{
     if (num == 0x9)  // ALL
       return (u32)ScuDsp->ALU.part.L;
     else if (num == 0xA) // ALH
       return (u32)(ScuDsp->ALU.all >> 16); ////(u32)((ScuDsp->ALU.all & (u64)(0x0000ffffffff0000))  >> 16);
   }
#if 0
   switch(num) {
      case 0x0: // M0
         return ScuDsp->MD[0][ScuDsp->CT[0]];
      case 0x1: // M1
         return ScuDsp->MD[1][ScuDsp->CT[1]];
      case 0x2: // M2
         return ScuDsp->MD[2][ScuDsp->CT[2]];
      case 0x3: // M3
         return ScuDsp->MD[3][ScuDsp->CT[3]];
      case 0x4: // MC0
         val = ScuDsp->MD[0][ScuDsp->CT[0]];
         incFlg[0] = 1;
         return val;
      case 0x5: // MC1
         val = ScuDsp->MD[1][ScuDsp->CT[1]];
         incFlg[1] = 1;
         return val;
      case 0x6: // MC2
         val = ScuDsp->MD[2][ScuDsp->CT[2]];
         incFlg[2] = 1;
         return val;
      case 0x7: // MC3
         val = ScuDsp->MD[3][ScuDsp->CT[3]];
         incFlg[3] = 1;
         return val;
      case 0x9: // ALL
         return (u32)ScuDsp->ALU.part.L;
      case 0xA: // ALH
         return (u32)((ScuDsp->ALU.all & (u64)(0x0000ffffffff0000))  >> 16);
      default: break;
   }
#endif
   return 0xFFFFFFFF;
}

//////////////////////////////////////////////////////////////////////////////

static void writed1busdest(u8 num, u32 val)
{
  //LOG("writed1busdest [%d][%d] = %08X",num, ScuDsp->CT[0] & 0x3F, val);

  // Finish Previous DMA operation
  if (ScuDsp->dsp_dma_wait > 0) {
    ScuDsp->dsp_dma_wait = 0;
    step_dsp_dma(ScuDsp);
  }

   switch(num) {
      case 0x0:
          ScuDsp->MD[0][ScuDsp->CT[0]&0x3F] = val;
          incFlg[0] = 1;
          return;
      case 0x1:
        ScuDsp->MD[1][ScuDsp->CT[1] & 0x3F] = val;
          incFlg[1] = 1;
          return;
      case 0x2:
        ScuDsp->MD[2][ScuDsp->CT[2] & 0x3F] = val;
          incFlg[2] = 1;
          return;
      case 0x3:
        ScuDsp->MD[3][ScuDsp->CT[3] & 0x3F] = val;
          incFlg[3] = 1;
          return;
      case 0x4:
          ScuDsp->RX = val;
          return;
      case 0x5:
          ScuDsp->P.all = (signed)val;
          return;
      case 0x6:
          ScuDsp->RA0 = val;
          return;
      case 0x7:
          ScuDsp->WA0 = val;
          return;
      case 0xA:
          ScuDsp->LOP = (u16)val;
          return;
      case 0xB:
          ScuDsp->TOP = (u8)val;
          return;
      case 0xC:
          ScuDsp->CT[0] = (u8)val;
          incFlg[0] = 0;
          return;
      case 0xD:
          ScuDsp->CT[1] = (u8)val;
          incFlg[1] = 0;
          return;
      case 0xE:
          ScuDsp->CT[2] = (u8)val;
          incFlg[2] = 0;
          return;
      case 0xF:
          ScuDsp->CT[3] = (u8)val;
          incFlg[3] = 0;
          return;
      default: break;
   }
}

//////////////////////////////////////////////////////////////////////////////

static void writeloadimdest(u8 num, u32 val)
{
  // Finish Previous DMA operation
  if (ScuDsp->dsp_dma_wait > 0) {
    ScuDsp->dsp_dma_wait = 0;
    step_dsp_dma(ScuDsp);
  }

   switch(num) {
      case 0x0: // MC0
        ScuDsp->MD[0][ScuDsp->CT[0] & 0x3F] = val;
          incFlg[0] = 1;
          return;
      case 0x1: // MC1
        ScuDsp->MD[1][ScuDsp->CT[1] & 0x3F] = val;
        incFlg[1] = 1;
        return;
      case 0x2: // MC2
        ScuDsp->MD[2][ScuDsp->CT[2] & 0x3F] = val;
          incFlg[2] = 1;
          return;
      case 0x3: // MC3
        ScuDsp->MD[3][ScuDsp->CT[3] & 0x3F] = val;
          incFlg[3] = 1;
          return;
      case 0x4: // RX
          ScuDsp->RX = val;
          return;
      case 0x5: // PL
          ScuDsp->P.all = (s32)val;
          return;
      case 0x6: // RA0
          val = (val & 0x1FFFFFF);
          ScuDsp->RA0 = val;
          return;
      case 0x7: // WA0
          val = (val & 0x1FFFFFF);
          ScuDsp->WA0 = val;
          return;
      case 0xA: // LOP
          ScuDsp->LOP = (u16)(val & 0x0FFF);
          return;
      case 0xC: // PC->TOP, PC
          ScuDsp->TOP = ScuDsp->PC+1;
          ScuDsp->jmpaddr = val;
          ScuDsp->delayed = 0;
          return;
      default:
        LOG("writeloadimdest BAD NUM %d,%d",num,val);
        break;
   }
}


void dsp_dma01(scudspregs_struct *sc, u32 inst)
{
    u32 imm = ((inst & 0xFF));
    u8  sel = ((inst >> 8) & 0x03);
    u8  addr = sc->CT[sel];
    u32 i;

    const u32 mode = (inst >> 15) & 0x7;
    const u32 add = (1 << (mode & 0x2)) &~1;

  //LOG("DSP DMA01 read addr=%08X cnt= %d add = %d\n", (sc->RA0M << 2), imm, add );

  // is A-Bus?
  u32 abus_check = ((sc->RA0M << 2) & 0x0FF00000);
  if (abus_check >= 0x02000000 && abus_check < 0x05900000){
    for (i = 0; i < imm; i++)
    {
      sc->MD[sel][sc->CT[sel] & 0x3F] = DMAMappedMemoryReadLong((sc->RA0M << 2));
      //LOG("read from %08X to [%d][%d] val %08X", (sc->RA0M << 2), sel, sc->CT[sel] & 0x3F, sc->MD[sel][sc->CT[sel] & 0x3F] );
      sc->CT[sel]++;
      sc->CT[sel] &= 0x3F;
      sc->RA0M += (add >> 2);
    }
  }
  else{
    for (i = 0; i < imm ; i++)
    {
      sc->MD[sel][sc->CT[sel] & 0x3F] = DMAMappedMemoryReadLong((sc->RA0M << 2));
      //LOG("read from %08X to [%d][%d] val %08X", (sc->RA0M << 2), sel, sc->CT[sel] & 0x3F, sc->MD[sel][sc->CT[sel] & 0x3F]);
      sc->CT[sel]++;
      sc->CT[sel] &= 0x3F;
      sc->RA0M += (add >> 2);
    }
  }

    sc->ProgControlPort.part.T0 = 0;
    sc->RA0 = sc->RA0M;
}

extern u8 * HighWram;

void dsp_dma_write_d0bus(scudspregs_struct *sc, int sel, int add, int count){

  int i;
  u32 Adr = (sc->WA0M << 2) & 0x0FFFFFFF;

  // A-BUS?
  if (Adr >= 0x02000000 && Adr < 0x05A00000){

    if (add > 1) add = 1;

    for (i = 0; i < count; i++)
    {
      u32 Val = sc->MD[sel][sc->CT[sel] & 0x3F];
      Adr = (sc->WA0M << 2);
      DMAMappedMemoryWriteLong(Adr, Val);
      sc->CT[sel]++;
      sc->WA0M += add;
      sc->CT[sel] &= 0x3F;
    }
  }
  else
    // B-BUS?
    if (Adr >= 0x05A00000 && Adr < 0x06000000){

      if (add == 0) add = 1;

      for (i = 0; i < count; i++)
      {
        u32 Val = sc->MD[sel][sc->CT[sel] & 0x3F];
        DMAMappedMemoryWriteWord(Adr, (Val>>16));
        DMAMappedMemoryWriteWord(Adr+2, Val);
        sc->CT[sel]++;
        sc->CT[sel] &= 0x3F;
        Adr += (add << 2);
      }
      sc->WA0M = sc->WA0M + ((add*count));
    }
  // CPU-BUS
    else{

      if (add == 0) add = 1;

      if (add == 1){
        for (i = 0; i < count; i++)
        {
          u32 Val = sc->MD[sel][sc->CT[sel] & 0x3F];
          Adr = (sc->WA0M << 2);
          DMAMappedMemoryWriteLong(0x46000000|Adr, Val);
          sc->CT[sel]++;
          sc->CT[sel] &= 0x3F;
          sc->WA0M += 1;
        }
      }
      else
      {
        for (i = 0; i < count; i++)
        {
          u32 Val = sc->MD[sel][sc->CT[sel] & 0x3F];
          Adr = (sc->WA0M << 2);
          DMAMappedMemoryWriteLong(0x46000000|Adr, Val);
          sc->CT[sel]++;
          sc->CT[sel] &= 0x3F;
          sc->WA0M += (add >> 1);
        }
      }

    }

    sc->WA0 = sc->WA0M;
    sc->ProgControlPort.part.T0 = 0;

}

void dsp_dma02(scudspregs_struct *sc, u32 inst)
{
    u32 imm = ((inst & 0xFF));
    u8  sel = ((inst >> 8) & 0x03);
    u8  add;

    switch (((inst >> 15) & 0x07))
    {
    case 0: add = 0; break;
    case 1: add = 1; break;
    case 2: add = 2; break;
    case 3: add = 4; break;
    case 4: add = 8; break;
    case 5: add = 16; break;
    case 6: add = 32; break;
    case 7: add = 64; break;
    }

  //LOG("DSP DMA02 write addr=%08X cnt= %d add = %d\n", (sc->WA0M << 2), imm, add);
  dsp_dma_write_d0bus(sc, sel, add, imm);
}

void dsp_dma03(scudspregs_struct *sc, u32 inst)
{
  u32 Counter = sc->dsp_dma_size;
  u32 i;
  int sel;

  sel = (inst >> 8) & 0x7;
  int index = 0;

  const u32 mode = (inst >> 15) & 0x7;
  const u32 add = (1 << (mode & 0x2)) &~1;

  //LOG("DSP DMA03 read addr=%08X cnt= %d add = %d\n", (sc->RA0M << 2), Counter, add);

  u32 abus_check = ((sc->RA0M << 2) & 0x0FF00000);
  if (abus_check >= 0x02000000 && abus_check < 0x05900000){
    for (i = 0; i < Counter; i++)
    {
      if (sel == 0x04){
        sc->ProgramRam[index] = DMAMappedMemoryReadLong((sc->RA0M << 2));
        //LOG("read from %08X to P[%d] val %08X", (sc->RA0 << 2), index, sc->ProgramRam[index]);
        index++;
      }
      else{
        sc->MD[sel][sc->CT[sel]&0x3F] = DMAMappedMemoryReadLong((sc->RA0M << 2));
        //LOG("read from %08X to [%d][%d] val %08X", (sc->RA0 << 2), sel, sc->CT[sel] & 0x3F, sc->MD[sel][sc->CT[sel] & 0x3F]);
        sc->CT[sel]++;
        sc->CT[sel] &= 0x3F;
      }
      sc->RA0M += (add >> 2);

    }
  }
  else{
    for (i = 0; i < Counter; i++)
    {

      if (sel == 0x04){
        sc->ProgramRam[index] = DMAMappedMemoryReadLong((sc->RA0M << 2));
        //LOG("read from %08X to P[%d] val %08X", (sc->RA0 << 2), index, sc->ProgramRam[index]);
        index++;
      }else{
        sc->MD[sel][sc->CT[sel]&0x3F] = DMAMappedMemoryReadLong((sc->RA0M << 2));
        //LOG("read from %08X to [%d][%d] val %08X", (sc->RA0 << 2), sel, sc->CT[sel] & 0x3F, sc->MD[sel][sc->CT[sel] & 0x3F]);
        sc->CT[sel]++;
        sc->CT[sel] &= 0x3F;
      }
      sc->RA0M += (add >> 2);
    }

    sc->RA0 = sc->RA0M;
  }


#if 0
    DestinationId = (inst >> 8) & 0x7;

    if (DestinationId > 3)
    {
        int incl = 1; //((sc->inst >> 15) & 0x01);
        for (i = 0; i < Counter; i++)
        {
            u32 Adr = (sc->RA0 << 2);
            sc->ProgramRam[i] = DMAMappedMemoryReadLong(Adr);
            sc->RA0 += incl;
        }
    }
    else{

        int incl = 1; //((sc->inst >> 15) & 0x01);
        for (i = 0; i < Counter; i++)
        {
            u32 Adr = (sc->RA0 << 2);

            sc->MD[DestinationId][sc->CT[DestinationId]] = DMAMappedMemoryReadLong(Adr);
            sc->CT[DestinationId]++;
            sc->CT[DestinationId] &= 0x3F;
            sc->RA0 += incl;
        }
    }
#endif
    sc->ProgControlPort.part.T0 = 0;
}

void dsp_dma04(scudspregs_struct *sc, u32 inst)
{
    u32 Counter = sc->dsp_dma_size;
    u32 add = 0;
    u32 sel = ((inst >> 8) & 0x03);


    switch (((inst >> 15) & 0x07))
    {
    case 0: add = 0; break;
    case 1: add = 1; break;
    case 2: add = 2; break;
    case 3: add = 4; break;
    case 4: add = 8; break;
    case 5: add = 16; break;
    case 6: add = 32; break;
    case 7: add = 64; break;
    }

  //LOG("DSP DMA04 write addr=%08X cnt= %d add = %d sel=%d\n", (sc->WA0 << 2), Counter, add,sel );
  dsp_dma_write_d0bus(sc, sel, add, Counter);


}

void dsp_dma05(scudspregs_struct *sc, u32 inst)
{
    u32 saveRa0 = sc->RA0M;
    dsp_dma01(sc, inst);
    sc->RA0 = saveRa0;
}

void dsp_dma06(scudspregs_struct *sc, u32 inst)
{
    u32 saveWa0 = sc->WA0M;
    dsp_dma02(sc, inst);
    sc->WA0 = saveWa0;
}

void dsp_dma07(scudspregs_struct *sc, u32 inst)
{
    u32 saveRa0 = sc->RA0M;
    dsp_dma03(sc, inst);
    sc->RA0 = saveRa0;

}

void dsp_dma08(scudspregs_struct *sc, u32 inst)
{
    u32 saveWa0 = sc->WA0M;
    dsp_dma04(sc, inst);
    sc->WA0 = saveWa0;
}


void step_dsp_dma(scudspregs_struct *sc) {

  if (sc->ProgControlPort.part.T0 == 0) return;

  sc->dsp_dma_wait--;
  if (sc->dsp_dma_wait > 0) return;

  if (((sc->dsp_dma_instruction >> 10) & 0x1F) == 0x00)
  {
    dsp_dma01(ScuDsp, sc->dsp_dma_instruction);
  }
  else if (((sc->dsp_dma_instruction >> 10) & 0x1F) == 0x04)
  {
    dsp_dma02(ScuDsp, sc->dsp_dma_instruction);
  }
  else if (((sc->dsp_dma_instruction >> 11) & 0x0F) == 0x04)
  {
    dsp_dma03(ScuDsp, sc->dsp_dma_instruction);
  }
  else if (((sc->dsp_dma_instruction >> 10) & 0x1F) == 0x0C)
  {
    dsp_dma04(ScuDsp, sc->dsp_dma_instruction);
  }
  else if (((sc->dsp_dma_instruction >> 11) & 0x0F) == 0x08)
  {
    dsp_dma05(ScuDsp, sc->dsp_dma_instruction);
  }
  else if (((sc->dsp_dma_instruction >> 10) & 0x1F) == 0x14)
  {
    dsp_dma06(ScuDsp, sc->dsp_dma_instruction);
  }
  else if (((sc->dsp_dma_instruction >> 11) & 0x0F) == 0x0C)
  {
    dsp_dma07(ScuDsp, sc->dsp_dma_instruction);
  }
  else if (((sc->dsp_dma_instruction >> 10) & 0x1F) == 0x1C)
  {
    dsp_dma08(ScuDsp, sc->dsp_dma_instruction);
  }

  sc->ProgControlPort.part.T0 = 0;
  sc->dsp_dma_instruction = 0;
  sc->dsp_dma_wait = 0;

}


INLINE void ScuTimer1Exec( u32 timing ) {
  if ((ScuRegs->timer1_counter>>2) > 0) {
    ScuRegs->timer1_counter = (ScuRegs->timer1_counter - timing);
    if ((ScuRegs->timer1_counter>>2) <= 0) {
      // ScuRegs->timer1_set = 1;
      if (((ScuRegs->T1MD & 0x100) == 0) ||  (ScuRegs->timer0_set == 1)){
        ScuSendTimer1();
      }
    }
  }
}

/* STTECH39 "Supplemental Information on the SCU-DMA Transfer Byte Count" :
 * en mode indirect, les niveaux 0, 1 et 2 acceptent tous un compte sur
 * 20 bits (100000H octets au maximum), et la valeur 0 signifie le
 * transfert maximal. Cette borne s'applique aussi bien au chargement
 * initial de la table qu'a chaque rechargement d'entree. */
static void ScuClampIndirectTransferNumber(scudmainfo_struct * dmainfo) {
  dmainfo->TransferNumber &= 0xFFFFF;
  if (dmainfo->TransferNumber == 0)
    dmainfo->TransferNumber = 0x100000;
}

void ScuSetAddValue(scudmainfo_struct * dmainfo) {

  /* nouveau transfert (Mednafen : StartDMATransfer) */
  ScuDmaVdp1RegReset();

  if (dmainfo->AddValue & 0x100)
    dmainfo->ReadAdd = 4;
  else
    dmainfo->ReadAdd = 0;

  switch (dmainfo->AddValue & 0x7) {
  case 0x0:
    dmainfo->WriteAdd = 0;
    break;
  case 0x1:
    dmainfo->WriteAdd = 2;
    break;
  case 0x2:
    dmainfo->WriteAdd = 4;
    break;
  case 0x3:
    dmainfo->WriteAdd = 8;
    break;
  case 0x4:
    dmainfo->WriteAdd = 16;
    break;
  case 0x5:
    dmainfo->WriteAdd = 32;
    break;
  case 0x6:
    dmainfo->WriteAdd = 64;
    break;
  case 0x7:
    dmainfo->WriteAdd = 128;
    break;
  default:
    dmainfo->WriteAdd = 0;
    break;
  }
  if (dmainfo->ModeAddressUpdate & 0x1000000) {
    dmainfo->InDirectAdress = dmainfo->WriteAddress;
    dmainfo->TransferNumber = DMAMappedMemoryReadLong(dmainfo->InDirectAdress);
    dmainfo->WriteAddress = DMAMappedMemoryReadLong(dmainfo->InDirectAdress + 4);
    dmainfo->ReadAddress = DMAMappedMemoryReadLong(dmainfo->InDirectAdress + 8);
    dmainfo->InDirectAdress += 0xC;
    /* STTECH39 fig.1 : en mode indirect le compte occupe 20 bits pour les
     * trois niveaux (0FFFFFH au maximum, et 0 vaut 100000H). Les bits
     * au-dessus ne font pas partie du compte ; sans masque, une entree de
     * table dont les bits hauts ne sont pas nuls donne un compte aberrant
     * et le transfert deborde largement la zone visee. */
    ScuClampIndirectTransferNumber(dmainfo);
  }
  else {

    if (dmainfo->mode > 0) {
      dmainfo->TransferNumber &= 0xFFF;
      if (dmainfo->TransferNumber == 0)
        dmainfo->TransferNumber = 0x1000;
    }
    else {
      /* Manuel fig.3.3 : D0C occupe les bits 19-0, soit 1 Mo au maximum.
       * Le masque manquait au niveau 0 alors qu'il est applique aux niveaux
       * 1 et 2 juste au-dessus (& 0xFFF, 12 bits, 4 Ko). */
      dmainfo->TransferNumber &= 0xFFFFF;
      if (dmainfo->TransferNumber == 0)
        dmainfo->TransferNumber = 0x100000;
    }
  }

  LOG("DoDMA src=%08X,dst=%08X,size=%d, ra:%d/wa:%d flame=%d:%d\n",
    dmainfo->ReadAddress, dmainfo->WriteAddress, dmainfo->TransferNumber,
    dmainfo->ReadAdd, dmainfo->WriteAdd, yabsys.frame_count, yabsys.LineCount);

}

/* Lecture de la source d'un transfert SCU-DMA a une adresse quelconque.
 *
 * Le SCU lit sa source par long words alignes et en extrait les octets a
 * partir de la position reelle de l'adresse : une adresse source qui n'est
 * pas multiple de 4 (voire impaire) donne donc le flux d'octets qui commence
 * exactement a cette adresse. Rien dans ST-097 / STTECH10 n'impose
 * d'alignement a l'adresse de lecture (seules les valeurs d'increment sont
 * restreintes, STTECH10 No.16 a No.19).
 *
 * DMAMappedMemoryReadLong() / ReadWord() descendent sur T2ReadLong() /
 * T2ReadWord(), qui masquent l'adresse avec ~3 / ~1 : une source impaire
 * rendait le long word aligne PRECEDENT, soit le flux decale d'un octet.
 * Chaque mot de 16 bits ecrit sur le B-Bus recevait alors l'octet bas du
 * mot precedent suivi de l'octet haut du mot voulu.
 *
 * Cas reel (Thunder Storm, ecran titre) : la palette 256 couleurs de la
 * video est copiee en CRAM depuis une adresse impaire de la Work RAM-H ;
 * la CRAM recevait 0x0080 0x0080 0x1082 ... au lieu de 0x8000 0x8010
 * 0x8200 ..., d'ou des couleurs aleatoires (bruit) et un logo rouge au lieu
 * de bleu. La texture 8 bpp copiee en VRAM VDP1 subissait le meme decalage
 * d'un pixel. */
static u32 ScuDmaReadSourceLong(u32 addr)
{
  const u32 shift = addr & 3;
  if (shift == 0)
    return DMAMappedMemoryReadLong(addr);
  if (shift == 2)
    return ((u32)DMAMappedMemoryReadWord(addr) << 16)
         | (u32)DMAMappedMemoryReadWord(addr + 2);
  {
    const u32 base = addr & ~3u;
    const u32 first = DMAMappedMemoryReadLong(base);
    const u32 second = DMAMappedMemoryReadLong(base + 4);
    return (first << (shift * 8)) | (second >> (32 - shift * 8));
  }
}

static u16 ScuDmaReadSourceWord(u32 addr)
{
  if (!(addr & 1))
    return DMAMappedMemoryReadWord(addr);
  return (u16)(((u16)DMAMappedMemoryReadByte(addr) << 8)
             | (u16)DMAMappedMemoryReadByte(addr + 1));
}

static void SucDmaExecRaw(scudmainfo_struct * dma, int * time ) {
  //LOG("DoDMA src=%08X,dst=%08X,size=%d, ra:%d/wa:%d flame=%d:%d\n",
  //  dma->ReadAddress, dma->WriteAddress, dma->TransferNumber, dma->ReadAdd, dma->WriteAdd, yabsys.frame_count, yabsys.LineCount);
  u32 cycle = 0;
  if (dma->ReadAdd == 0) {
    // DMA fill
    // Is it a constant source or a register whose value can change from
    // read to read?
    int constant_source = ((dma->ReadAddress & 0x1FF00000) == 0x00200000)
      || ((dma->ReadAddress & 0x1E000000) == 0x06000000)
      || ((dma->ReadAddress & 0x1FF00000) == 0x05A00000)
      || ((dma->ReadAddress & 0x1DF00000) == 0x05C00000);

    if ((dma->WriteAddress & 0x1FFFFFFF) >= 0x5A00000
      && (dma->WriteAddress & 0x1FFFFFFF) < 0x5FF0000) {
      // Fill a 32-bit value in 16-bit units.  We have to be careful to
      // avoid misaligned 32-bit accesses, because some hardware (e.g.
      // PSP) crashes on such accesses.
      if (constant_source) {
        u32 val;
        if (dma->ReadAddress & 2) {  // Avoid misaligned access
          val = DMAMappedMemoryReadWord((dma->ReadAddress)) << 16
            | DMAMappedMemoryReadWord((dma->ReadAddress) + 2);
        }
        else {
          val = DMAMappedMemoryReadLong((dma->ReadAddress));
        }

        u32 start = dma->WriteAddress;
        while ( *time > 0 ) {
          /* SCU Manual ST-097-R5 p.43-44 (Fig 3.6/3.7) : le lien SCU<->B-Bus
           * est 32 bits, mais le lien B-Bus<->processeur (VDP1/VDP2/SCSP) est
           * 16 bits ; un long word coute donc DEUX cycles B-Bus, pas un.
           * (ST-210 No.19 : la valeur d'increment d'ecriture B-Bus est figee
           * a 001B = 2 octets.) */
          *time -= 2;
          /* Le compte est en OCTETS et rien n'impose un multiple de 4 :
           * il doit etre verifie apres CHAQUE mot de 16 bits, sinon le
           * dernier tour ecrit deux octets au-dela de la zone visee. */
          DMAMappedMemoryWriteWord(dma->WriteAddress, (u16)(val >> 16));
          dma->WriteAddress += dma->WriteAdd;
          dma->TransferNumber -= 2;
          if (dma->TransferNumber <= 0 ) {
            SH2WriteNotify(MSH2, start, dma->WriteAddress - start);
            SH2WriteNotify(SSH2, start, dma->WriteAddress - start);
            return;
          }
          DMAMappedMemoryWriteWord(dma->WriteAddress, (u16)val);
          dma->WriteAddress += dma->WriteAdd;
          dma->TransferNumber -= 2;
          if (dma->TransferNumber <= 0 ) {
            SH2WriteNotify(MSH2, start, dma->WriteAddress - start);
            SH2WriteNotify(SSH2, start, dma->WriteAddress - start);
            return;
          }
        }
        SH2WriteNotify(MSH2, start, dma->WriteAddress - start);
        SH2WriteNotify(SSH2, start, dma->WriteAddress - start);
      }
      else {
        u32 start = dma->WriteAddress;
        while ( *time > 0) {
          /* SCU Manual ST-097-R5 p.43-44 (Fig 3.6/3.7) : le lien SCU<->B-Bus
           * est 32 bits, mais le lien B-Bus<->processeur (VDP1/VDP2/SCSP) est
           * 16 bits ; un long word coute donc DEUX cycles B-Bus, pas un.
           * (ST-210 No.19 : la valeur d'increment d'ecriture B-Bus est figee
           * a 001B = 2 octets.) */
          *time -= 2;
          u32 tmp = DMAMappedMemoryReadLong((dma->ReadAddress));
          /* Le compte est en OCTETS et rien n'impose un multiple de 4 :
           * il doit etre verifie apres CHAQUE mot de 16 bits, sinon le
           * dernier tour ecrit deux octets au-dela de la zone visee. */
          DMAMappedMemoryWriteWord(dma->WriteAddress, (u16)(tmp >> 16));
          dma->WriteAddress += dma->WriteAdd;
          dma->TransferNumber -= 2;
          if (dma->TransferNumber <= 0) {
            SH2WriteNotify(SSH2, start, dma->WriteAddress - start);
            SH2WriteNotify(MSH2, start, dma->WriteAddress - start);
            return;
          }
          DMAMappedMemoryWriteWord(dma->WriteAddress, (u16)tmp);
          dma->WriteAddress += dma->WriteAdd;
          dma->ReadAddress += dma->ReadAdd;
          dma->TransferNumber -= 2;
          if (dma->TransferNumber <= 0) {
            SH2WriteNotify(SSH2, start, dma->WriteAddress - start);
            SH2WriteNotify(MSH2, start, dma->WriteAddress - start);
            return;
          }
        }
        SH2WriteNotify(MSH2, start, dma->WriteAddress - start);
        SH2WriteNotify(SSH2, start, dma->WriteAddress - start);
      }
    }
    else {
      // Fill in 32-bit units (always aligned).
      u32 start = dma->WriteAddress;
      if (constant_source) {
        u32 val = DMAMappedMemoryReadLong((dma->ReadAddress));
        while ( *time > 0) {
          *time -= 1;
          DMAMappedMemoryWriteLong(dma->WriteAddress, val);
          dma->ReadAddress += dma->ReadAdd;
          dma->WriteAddress += dma->WriteAdd;
          dma->TransferNumber -= 4;
          if (dma->TransferNumber <= 0) {
            SH2WriteNotify(MSH2, start, dma->WriteAddress - start);
            SH2WriteNotify(SSH2, start, dma->WriteAddress - start);
            return;
          }
        }
      }
      else {
        while (*time > 0) {
          *time -= 1;
          u32 val = DMAMappedMemoryReadLong((dma->ReadAddress));
          DMAMappedMemoryWriteLong(dma->WriteAddress, val);
          dma->ReadAddress += dma->ReadAdd;
          dma->WriteAddress += dma->WriteAdd;
          dma->TransferNumber -= 4;
          if (dma->TransferNumber <= 0) {
            SH2WriteNotify(MSH2, start, dma->WriteAddress - start);
            SH2WriteNotify(SSH2, start, dma->WriteAddress - start);
            return;
          }
        }
      }
      // Inform the SH-2 core in case it was a write to main RAM.
      SH2WriteNotify(MSH2, start, dma->WriteAddress - start);
      SH2WriteNotify(SSH2, start, dma->WriteAddress - start);
    }

  }

  else {
    // DMA copy
    // Access to B-BUS?
    if (((dma->WriteAddress & 0x1FFFFFFF) >= 0x5A00000 && (dma->WriteAddress & 0x1FFFFFFF) < 0x5FF0000)) {
      // B-Bus targets (VDP1/VDP2/SCSP registers & RAM) are only reachable in
      // 16-bit units. The SCU always reads its source as successive 32-bit
      // longwords here (copy mode => dma->ReadAdd == 4) and splits each one
      // into an upper/lower 16-bit write, with BOTH writes advancing the
      // destination by the same configured WriteAdd stride (see DoDMA() for
      // the reference/legacy implementation of this exact pairing).
      //
      // The previous code instead read one 16-bit word at a time and always
      // advanced ReadAddress by a fixed +2, independently of WriteAdd. That
      // is only equivalent to the correct pairing when WriteAdd == 2. As
      // soon as a game uses any other Add Value (4, 8, ...) to batch-write
      // non-contiguous B-Bus registers, source and destination desync: the
      // wrong halfword ends up written to a given register. This is how an
      // unrelated value can land in, e.g., VDP2's SPCTL (Sprite Type)
      // register, corrupting sprite rendering (Kronos issue #1503).
      //
      // La lecture 32 bits ci-dessous doit tolerer une source non alignee
      // sur 4, comme le font deja les trois autres branches de ce fichier
      // et DoDMA(). DMAMappedMemoryReadLong() descend sur T2ReadLong() pour
      // la Work RAM, qui masque l'adresse avec ~0x3 : une lecture a une
      // adresse impaire en mots rend le long word PRECEDENT, donc le mot
      // d'avant suivi du mot voulu. Tout le flux glisse alors d'un mot et
      // chaque registre recoit la valeur destinee au precedent.
      //
      // Cas reel (J.League Victory Goal '97) : bloc de 98 octets depuis
      // 0x0602B2C6 vers 0x25F8000E, soit les registres VDP2 a partir de
      // RAMCTL. Decale d'un mot, BGON recevait le 0xFFFF destine a CYCB1U
      // au lieu de son 0x001F, ce qui mettait R0ON et R1ON a 1 ; d'apres
      // ST-058-R2 ch.4.1 p.68 les quatre couches NBG cessent alors d'etre
      // affichees, d'ou la disparition du fond.
      u32 start = dma->WriteAddress;
      while (*time > 0) {
        /* Meme regle que dans le chemin de remplissage : un long word
         * represente deux cycles B-Bus. */
        *time -= 2;
        /* Source a une adresse quelconque (alignee sur 4, sur 2 ou impaire),
         * cf. ScuDmaReadSourceLong(). */
        u32 tmp = ScuDmaReadSourceLong(dma->ReadAddress);
        /* Le compte de transfert s'exprime en OCTETS et rien n'oblige un
         * jeu a le prendre multiple de 4 : le bloc de 98 octets de
         * J.League en est un contre-exemple. Le decompte doit donc etre
         * verifie apres CHAQUE mot, sinon le dernier tour ecrit deux
         * octets au-dela de la zone visee -- dans le registre VDP2
         * suivant, lorsque la destination est la zone des registres. */
        DMAMappedMemoryWriteWord(dma->WriteAddress, (u16)(tmp >> 16));
        dma->WriteAddress += dma->WriteAdd;
        dma->TransferNumber -= 2;
        if (dma->TransferNumber <= 0) {
          /* Transfert termine sur le mot haut (compte = 4n + 2 octets) :
           * seuls 2 octets de ce long word ont ete consommes. L'adresse de
           * lecture doit refleter exactement la fin des donnees lues, car
           * avec DxRUP = 1 elle devient l'adresse de depart du prochain
           * declenchement (voir ScuDmaUpdateStartAddresses()). */
          dma->ReadAddress += 2;
          SH2WriteNotify(MSH2, start, dma->WriteAddress - start);
          SH2WriteNotify(SSH2, start, dma->WriteAddress - start);
          return;
        }
        DMAMappedMemoryWriteWord(dma->WriteAddress, (u16)tmp);
        dma->WriteAddress += dma->WriteAdd;
        dma->ReadAddress += dma->ReadAdd;
        dma->TransferNumber -= 2;
        if (dma->TransferNumber <= 0) {
          SH2WriteNotify(MSH2, start, dma->WriteAddress - start);
          SH2WriteNotify(SSH2, start, dma->WriteAddress - start);
          return;
        }
      }
      SH2WriteNotify(MSH2, start, dma->WriteAddress - start);
      SH2WriteNotify(SSH2, start, dma->WriteAddress - start);
    }
    else if (((dma->ReadAddress & 0x1FFFFFFF) >= 0x5A00000 && (dma->ReadAddress & 0x1FFFFFFF) < 0x5FF0000)) {
      u32 start = dma->WriteAddress;
      while ( *time > 0) {
        *time -= 1;
        u16 tmp = ScuDmaReadSourceWord(dma->ReadAddress);
        DMAMappedMemoryWriteWord(dma->WriteAddress, tmp);
        dma->WriteAddress += (dma->WriteAdd >> 1);
        dma->ReadAddress += 2;
        dma->TransferNumber -= 2;
        if (dma->TransferNumber <= 0) {
          SH2WriteNotify(MSH2, start, dma->WriteAddress - start);
          SH2WriteNotify(SSH2, start, dma->WriteAddress - start);
          return;
        }
      }
      SH2WriteNotify(MSH2, start, dma->WriteAddress - start);
      SH2WriteNotify(SSH2, start, dma->WriteAddress - start);
    }
    else {
      u32 counter = 0;
      u32 start = dma->WriteAddress;
      while (*time > 0) {
        *time -= 1;
        u32 val = ScuDmaReadSourceLong(dma->ReadAddress);
        if (dma->TransferNumber < 4) {
          /* Compte non multiple de 4 : seuls les octets restants sont
           * ecrits. L'ecriture d'un long complet ecrasait 1 a 3 octets
           * apres la fin de la zone (le chemin B-Bus s'arrete deja au mot
           * pres). */
          int b;
          for (b = 0; b < dma->TransferNumber; b++)
            DMAMappedMemoryWriteByte(dma->WriteAddress + b, (u8)(val >> (24 - 8 * b)));
        }
        else
          DMAMappedMemoryWriteLong(dma->WriteAddress, val );
        dma->ReadAddress += 4;
        dma->WriteAddress += dma->WriteAdd;
        dma->TransferNumber -= 4;
        if (dma->TransferNumber <= 0) {
          SH2WriteNotify(MSH2, start, dma->WriteAddress - start);
          SH2WriteNotify(SSH2, start, dma->WriteAddress - start);
          return;
        }
      }
      /* Inform the SH-2 core in case it was a write to main RAM */
      SH2WriteNotify(MSH2, start, dma->WriteAddress - start);
      SH2WriteNotify(SSH2, start, dma->WriteAddress - start);
    }

  }  // Fill / copy


}


/* Bits de mise a jour d'adresse du registre DxMD (25FE0014H / 34H / 54H) :
 *   bit 16 = DxRUP (read address update)
 *   bit  8 = DxWUP (write address update)
 * ST-TECH-10 / ST-210 No. 17 et No. 19 fixent les valeurs d'increment
 * imposees quand ces bits sont a 1 (lecture : +4 ; ecriture B-Bus : 001B).
 *
 * Quand DxRUP = 1, a la fin du transfert l'adresse de lecture atteinte est
 * reecrite dans DxR : le declenchement suivant reprend la ou le precedent
 * s'est arrete au lieu de relire le debut de la table. DxWUP fait de meme
 * pour DxW -- en mode indirect DxW est l'adresse de la table, qui avance
 * alors apres la derniere entree (et DxRUP n'a pas d'effet).
 *
 * Kronos ignorait ces deux bits : chaque declenchement par facteur
 * (ScuChekIntrruptDMA) rechargeait DxR/DxW d'origine. Un DMA H-blank arme
 * une fois pour parcourir une table ligne par ligne recopiait donc la
 * PREMIERE entree a toutes les lignes. Cas reel (Shinobi-X) : table de
 * scroll horizontal NBG2 (2 octets/ligne vers SCXN2) et de color offset A
 * (6 octets/ligne vers COAR/COAG/COAB) ; SCXN2 restait a sa valeur de la
 * ligne 0 sur tout l'ecran et le bas du decor NBG2 etait decale. */
static void ScuDmaUpdateStartAddresses(scudmainfo_struct * dma, int indirect) {
  u32 *dxr, *dxw;
  switch (dma->mode) {
    case 0:  dxr = &ScuRegs->D0R; dxw = &ScuRegs->D0W; break;
    case 1:  dxr = &ScuRegs->D1R; dxw = &ScuRegs->D1W; break;
    case 2:  dxr = &ScuRegs->D2R; dxw = &ScuRegs->D2W; break;
    default: return;
  }
  if (!indirect && (dma->ModeAddressUpdate & 0x10000))
    *dxr = dma->ReadAddress;
  if (dma->ModeAddressUpdate & 0x100) {
    if (indirect)
      *dxw = dma->InDirectAdress & ~0x3;   /* table : bits 1-0 a 0 */
    else
      *dxw = dma->WriteAddress;
  }
}

/* Fin des transferts SCU-DMA lances par une ecriture DxEN (facteur 111B).
 *
 * Pendant qu'un transfert touche le bus CPU (Work RAM), Kronos arrete le
 * SH-2 pour toute sa duree (setupBusConcurrency(), A_BUS_ACCESS). Sur le
 * materiel, le SCU ne prend le bus CPU que pour ses propres acces a la Work
 * RAM ; un transfert vers le B-Bus (VDP1, VDP2, SCSP) est limite par ce
 * B-Bus, et le CPU continue d'avancer pendant ce temps. Ici, le CPU restait
 * donc fige juste apres l'ecriture DxEN, et l'interruption de fin etait
 * prise avant meme les instructions suivantes.
 *
 * Or plusieurs jeux initialisent leur drapeau "DMA en cours" APRES avoir
 * lance le transfert. Fully Cowled Mini Yonku : D2EN en 06014C9C, puis 8
 * dans le drapeau 060FFCBD en 06014CA0 ; le gestionnaire de fin de DMA
 * niveau 2 (06014690) y ajoute le bit 2. Relevé kronos_dma2.log : DMA de
 * 400H octets vers la RAM son lance en 06014C9C, fin 493 cycles plus tard,
 * interruption prise avec PC interrompu = 06014CA0, puis le 8 ecrase le
 * bit 2 ; le gestionnaire V-Blank IN attend ensuite ce bit indefiniment en
 * 06014740 (gel sur l'ecran PRESS START).
 *
 * Ymir (hw/scu/scu.cpp, SCU::Advance() et RunDMA()) decrit le meme probleme
 * (jeux DeJig, Advanced V.G.) et retarde l'interruption de fin des seuls
 * transferts immediats : 1 cycle vers 05C00000-05FBFFFF (VDP1/VDP2, Gunbird),
 * 33 ailleurs, plus min(compte >> 4, 32). On reprend ces valeurs. Le delai
 * est decompte dans ScuExec(), apres la fin du transfert, donc sur du temps
 * ou le CPU tourne de nouveau (le bus CPU est libere a la fin). L'etat du
 * DMA (DSTA, TransferNumber) est deja "termine" pendant le delai, comme dans
 * Ymir. Hors de l'etat sauvegarde (quelques dizaines de cycles au plus). */
static u8  ScuDmaImmediate[4];       /* indice : dma->id (1-3) */
static s32 ScuDmaImmediateDelay[4];  /* delai calcule au lancement */
static s32 ScuDmaEndPending[4];      /* >0 : fin a signaler dans N cycles */
int ScuDmaEndPendingAny = 0;         /* OU des ScuDmaEndPending (voir scu.h) */

static void ScuDmaEndPendingUpdate(void) {
  ScuDmaEndPendingAny = (ScuDmaEndPending[1] > 0) || (ScuDmaEndPending[2] > 0) ||
                        (ScuDmaEndPending[3] > 0);
}

static void ScuDmaEndReset(void) {
  memset(ScuDmaImmediate, 0, sizeof(ScuDmaImmediate));
  memset(ScuDmaImmediateDelay, 0, sizeof(ScuDmaImmediateDelay));
  memset(ScuDmaEndPending, 0, sizeof(ScuDmaEndPending));
  ScuDmaEndPendingUpdate();
}

static void ScuDmaSendEnd(int mode) {
  switch (mode) {
  case 0:
    //LOG("DMA0 Finished!");
    ScuSendLevel0DMAEnd();
    break;
  case 1:
    //LOG("DMA1 Finished!");
    ScuSendLevel1DMAEnd();
    break;
  case 2:
    //LOG("DMA2 Finished!");
    ScuSendLevel2DMAEnd();
    break;
  }
}

/* Appele au lancement par DxEN, apres ScuSetAddValue() : WriteAddress et
 * TransferNumber sont ceux du premier transfert (entree de table comprise). */
static void ScuDmaMarkImmediate(scudmainfo_struct * dma) {
  u32 dst = dma->WriteAddress & 0x7FFFFFF;
  s32 delay = ((dst >= 0x5C00000) && (dst <= 0x5FBFFFF)) ? 1 : 33;
  s32 count = dma->TransferNumber;
  if (dma->id >= 4) return;
  if (ScuDmaEndPending[dma->id] > 0) {
    /* Fin precedente pas encore signalee : ne pas la perdre. */
    ScuDmaEndPending[dma->id] = 0;
    ScuDmaEndPendingUpdate();
    ScuDmaSendEnd(dma->mode);
  }
  if (count > 0) delay += ((count >> 4) < 32) ? (count >> 4) : 32;
  ScuDmaImmediate[dma->id] = 1;
  ScuDmaImmediateDelay[dma->id] = delay;
}

static void ScuDmaSignalEnd(scudmainfo_struct * dma) {
  if ((dma->id < 4) && ScuDmaImmediate[dma->id]) {
    ScuDmaImmediate[dma->id] = 0;
    ScuDmaEndPending[dma->id] = ScuDmaImmediateDelay[dma->id];
    ScuDmaEndPendingUpdate();
    return;
  }
  ScuDmaSendEnd(dma->mode);
}

static void ScuDmaEndDelayTick(scudmainfo_struct * dma, u32 timing) {
  if ((dma->id >= 4) || (ScuDmaEndPending[dma->id] <= 0)) return;
  ScuDmaEndPending[dma->id] -= (s32)timing;
  if (ScuDmaEndPending[dma->id] <= 0) {
    ScuDmaEndPending[dma->id] = 0;
    ScuDmaEndPendingUpdate();
    ScuDmaSendEnd(dma->mode);
  }
}

/* ---- Statistiques d'occupation des bus et des DMA (voir ScuBusFrame) ---- */
static ScuBusFrame scuBusCur;
static ScuBusFrame scuBusHist[SCU_BUS_HISTORY];
static int scuBusCount = 0;
static int scuBusPos = 0;

/* 0 bus CPU (Work RAM), 1 A-Bus, 2 B-Bus, -1 autre. */
static int ScuBusOf(u32 a) {
  a &= 0x1FFFFFFF;
  if (((a >= 0x06000000) && (a < 0x08000000)) || ((a >= 0x00200000) && (a < 0x00300000))) return 0;
  if ((a >= 0x02000000) && (a <= 0x058FFFFF)) return 1;
  if ((a >= 0x05A00000) && (a <= 0x05FBFFFF)) return 2;
  return -1;
}

static void SucDmaExec(scudmainfo_struct * dma, int * time) {
  const int t0 = *time;
  const s32 n0 = dma->TransferNumber;
  const int rb = ScuBusOf(dma->ReadAddress);
  const int wb = ScuBusOf(dma->WriteAddress);
  SucDmaExecRaw(dma, time);
  if ((dma->id >= 1) && (dma->id <= 3)) {
    const int lv = dma->id - 1;
    if (t0 > *time) scuBusCur.dmaBusy[lv] += (u32)(t0 - *time);
    if (n0 > dma->TransferNumber) {
      const u32 moved = (u32)(n0 - dma->TransferNumber);
      scuBusCur.dmaBytes[lv] += moved;
      if (rb >= 0) scuBusCur.busBytes[rb] += moved;
      if (wb >= 0) scuBusCur.busBytes[wb] += moved;
    }
  }
}

int ScuDebugGetBusHistory(ScuBusFrame *out, int maxCount) {
  int n = scuBusCount, i;
  if (out == NULL || maxCount <= 0) return 0;
  if (n > maxCount) n = maxCount;
  for (i = 0; i < n; i++) {
    const int idx = (scuBusPos - n + i + SCU_BUS_HISTORY * 2) % SCU_BUS_HISTORY;
    out[i] = scuBusHist[idx];
  }
  return n;
}

/* Compteurs de l'image en cours (depuis le dernier VBlank-IN), pour voir
 * l'activite des bus et des DMA entre deux pas du debogueur. Meme contenu
 * qu'une entree de l'historique ; cycles = temps ecoule depuis le VBlank-IN. */
void ScuDebugGetBusCurrent(ScuBusFrame *out) {
  if (out == NULL) return;
  *out = scuBusCur;
  memcpy(out->shDmaBytes, Sh2DmacBytes, sizeof(Sh2DmacBytes));
  memcpy(out->shDmaBusy, Sh2DmacBusy, sizeof(Sh2DmacBusy));
}

static void ScuBusFramePush(void) {
  memcpy(scuBusCur.shDmaBytes, Sh2DmacBytes, sizeof(Sh2DmacBytes));
  memcpy(scuBusCur.shDmaBusy, Sh2DmacBusy, sizeof(Sh2DmacBusy));
  memset(Sh2DmacBytes, 0, sizeof(Sh2DmacBytes));
  memset(Sh2DmacBusy, 0, sizeof(Sh2DmacBusy));
  if (scuBusCur.cycles != 0) {
    scuBusHist[scuBusPos] = scuBusCur;
    scuBusPos = (scuBusPos + 1) % SCU_BUS_HISTORY;
    if (scuBusCount < SCU_BUS_HISTORY) scuBusCount++;
  }
  memset(&scuBusCur, 0, sizeof(scuBusCur));
}

void ScuDmaCheck(scudmainfo_struct * dma, int time) {
  int atime = time;
  if (dma->TransferNumber > 0) {
    if (dma->ModeAddressUpdate & 0x1000000) {
      while (atime > 0) {
        SucDmaExec(dma, &atime);
        if (dma->TransferNumber <= 0) {
          if (dma->ReadAddress & 0x80000000) {
            /* Fin de table : DxWUP fait avancer DxW apres la derniere
             * entree (DxRUP est sans effet en mode indirect). */
            ScuDmaUpdateStartAddresses(dma, 1);
            ScuDmaSignalEnd(dma);
            dma->TransferNumber = 0;
            return;
          }
          else {
            dma->TransferNumber = DMAMappedMemoryReadLong(dma->InDirectAdress);
            dma->WriteAddress = DMAMappedMemoryReadLong(dma->InDirectAdress + 4);
            dma->ReadAddress = DMAMappedMemoryReadLong(dma->InDirectAdress + 8);
            dma->InDirectAdress += 0xC;
            /* entree suivante de la table : nouveau transfert (Mednafen :
               NextIndirect -> StartDMATransfer) */
            ScuDmaVdp1RegReset();
            /* Meme borne qu'au chargement initial de la table : chaque
             * entree rechargee est un compte sur 20 bits (STTECH39). */
            ScuClampIndirectTransferNumber(dma);
          }
        }
      }

    }
    else {
      SucDmaExec(dma, &atime);
      if (dma->TransferNumber <= 0) {
        /* Mode direct : DxRUP / DxWUP reportent les adresses atteintes
         * dans DxR / DxW pour le prochain declenchement. */
        ScuDmaUpdateStartAddresses(dma, 0);
        ScuDmaSignalEnd(dma);
      }
    }
  }
  return;
}

static int isOnCPUBUS(u32 addr) {
  addr &= 0x1FFFFFFF;
  if ((addr >= 0x6000000) && (addr < 0x8000000)) return 1; //HWRAM
  if ((addr >= 0x0200000) && (addr < 0x0300000)) return 1; //LWRAM
  return 0;
}

static void setupBusConcurrency(scudmainfo_struct * dma) {
  u8 oldaccessCPUBus = accessCPUBus;
  accessCPUBus &= ~(1<<dma->id);
  if (dma->TransferNumber > 0) {
    if (isOnCPUBUS(dma->WriteAddress) || isOnCPUBUS(dma->ReadAddress)) {
       accessCPUBus |= (1<<dma->id);
     }
  }
  if (accessCPUBus != oldaccessCPUBus) {
    if (accessCPUBus != 0) {
      SH2SetCPUConcurrency(MSH2,A_BUS_ACCESS);
      SH2SetCPUConcurrency(SSH2,A_BUS_ACCESS);
    } else {
      SH2ClearCPUConcurrency(MSH2,A_BUS_ACCESS);
      SH2ClearCPUConcurrency(SSH2,A_BUS_ACCESS);
    }
  }
}
static int isOnVDp1Ram(u32 addr) {
  addr &= 0x1FFFFFFF;
  if ((addr >= 0x5C00000) && (addr < 0x5C80000)) return 1; //VDP1 VRAM (4-Mbit = 0x80000)
  /* VDP1 Manual ST-013-R3 p.20 : le frame buffer de dessin est partage entre
   * le VDP1 (trace) et le controleur systeme, et "when access from the system
   * controller is performed during drawing, drawing is interrupted and must
   * wait". Un SCU-DMA qui touche le frame buffer doit donc bloquer le trace
   * exactement comme un acces a la VRAM. Le plan de dessin fait 2 Mbit =
   * 0x40000 octets et commence a 0x5C80000 (p.16). */
  if ((addr >= 0x5C80000) && (addr < 0x5CC0000)) return 1; //VDP1 frame buffer (un plan)
  return 0;
}

static void setupVdp1Concurrency(scudmainfo_struct * dma) {
  u8 oldaccessVdp1Ram = accessVdp1Ram;
  accessVdp1Ram &= ~(1<<dma->id);
  if (dma->TransferNumber > 0) {
    if (isOnVDp1Ram(dma->WriteAddress) || isOnVDp1Ram(dma->ReadAddress)) {
       accessVdp1Ram |= (1<<dma->id);
     }
  }
  if (accessVdp1Ram != oldaccessVdp1Ram) {
    if (accessVdp1Ram != 0) {
      Vdp1SetDMAConcurrency();
    } else {
      Vdp1ClearDMAConcurrency();
    }
  }
}


/* ST-210 / TECH#10 enumerent ce que le SCU-DMA sait atteindre : la seule Work
 * RAM utilisable est la Work RAM-H (No. 04 : "The only WORKRAM that the
 * SCU-DMA can use is WORKRAM-H"), l'ecriture vers l'A-Bus est interdite
 * (No. 01), la lecture de la zone VDP2 aussi (No. 02), et les acces aux zones
 * inutilisees sont prohibes avec un resultat non garanti (No. 06). La Boot ROM
 * (0000000H-00FFFFFH) n'y figure jamais comme source valide : elle pend sur le
 * bus du SH2, pas sur un bus que le SCU sache adresser.
 *
 * Ici la source etait resolue vers l'image du BIOS et recopiee fidelement. Un
 * jeu qui arme par erreur un transfert depuis l'adresse 0 detruisait donc sa
 * cible alors que la console ne lui transfere rien. Deep Fear tombe exactement
 * la-dedans : 8 octets depuis 00000000H vers 25C00000H ecrasaient CMDCTRL de
 * la premiere table de commandes VDP1 avec les deux premiers vecteurs du BIOS,
 * le VDP1 sautait par-dessus toute la liste et la video n'etait pas dessinee.
 *
 * -DSCU_DMA_BLOCK_BIOS_SOURCE=0 retablit l'ancien comportement. */
#ifndef SCU_DMA_BLOCK_BIOS_SOURCE
# define SCU_DMA_BLOCK_BIOS_SOURCE 1
#endif

static int ScuDmaSourceUnreachable(scudmainfo_struct *dma)
{
#if SCU_DMA_BLOCK_BIOS_SOURCE
   return ((dma->ReadAddress & 0x0FFFFFFF) < 0x00100000);
#else
   (void)dma;
   return 0;
#endif
}

static void ScuDmaProc(scudmainfo_struct * dma, int time) {
  if (ScuDmaSourceUnreachable(dma)) {
    /* Transfert abandonne sans rien ecrire, comme si le SCU n'avait rien
       ramene du bus. */
    dma->TransferNumber = 0;
    /* The bus / VDP1 holds taken for this level when the transfer started
       must be released here too. Returning without it left accessVdp1Ram
       set: the VDP1 stayed blocked (0 drawing cycles per line) until this
       level was restarted. Zero Divide's title menu: its level-1 indirect
       DMA reaches a table entry whose source is 00000004 (Boot ROM, refused
       here) while the VDP1 hold is on, and the menu sprites were never
       drawn for hundreds of frames. */
    setupBusConcurrency(dma);
    setupVdp1Concurrency(dma);
    return;
  }
  ScuDmaCheck(dma, time);
  setupBusConcurrency(dma);
  setupVdp1Concurrency(dma);
}

/* Voir scu.h. (ForceDMAFinish) : du niveau 2 au niveau 0.
 * ScuDmaProc() avec un budget illimite est deja utilise pour achever un
 * transfert en cours quand un niveau est relance (ecriture DxEN). */
void ScuForceDMAFinish(void) {
  if (ScuRegs == NULL) return;
  if (ScuRegs->dma2.TransferNumber > 0) ScuDmaProc(&ScuRegs->dma2, 0x7FFFFFFF);
  if (ScuRegs->dma1.TransferNumber > 0) ScuDmaProc(&ScuRegs->dma1, 0x7FFFFFFF);
  if (ScuRegs->dma0.TransferNumber > 0) ScuDmaProc(&ScuRegs->dma0, 0x7FFFFFFF);
  /* Le CPU est bloque jusqu'a la fin du transfert (acces A-bus/B-bus) : le
   * delai d'interruption de fin des DMA immediats (ScuDmaMarkImmediate) ne
   * doit pas s'y ajouter, sinon le code qui teste son drapeau "DMA en cours"
   * juste apres l'acces voit encore le DMA actif. Yatterman Plus : lecture de
   * VCNT (25F8000A) puis test du drapeau [GBR+187] bit 4 avant de relancer un
   * bloc de 800H octets vers la RAM son. */
  {
    int i;
    for (i = 1; i <= 3; i++) {
      if (ScuDmaEndPending[i] > 0) {
        ScuDmaEndPending[i] = 0;
        ScuDmaEndPendingUpdate();
        ScuDmaSendEnd(i - 1);
      }
    }
  }
}

static void ScuDspExec(u32 timing) {

#ifdef DSPLOG
     if (slogp == NULL){
#if defined(ANDROID)
       slogp = fopen("/mnt/sdcard/slog.txt", "w");
#else
       slogp = fopen("slog.txt", "w");
#endif
     }
     if (slogp){
       fprintf(slogp, "*********************************************\n");
     }
#endif
     s32 dsp_counter = (s32)timing;
      while (dsp_counter > 0) {
         u32 instruction;

         // Make sure it isn't one of our breakpoints
         for (int i=0; i < ScuBP->numcodebreakpoints; i++) {
            if ((ScuDsp->PC == ScuBP->codebreakpoint[i].addr) && ScuBP->inbreakpoint == 0) {
               ScuBP->inbreakpoint = 1;
               if (ScuBP->BreakpointCallBack) ScuBP->BreakpointCallBack(ScuBP->codebreakpoint[i].addr);
                 ScuBP->inbreakpoint = 0;
            }
         }

         if (ScuDsp->ProgControlPort.part.T0 != 0) {
           step_dsp_dma(ScuDsp);
         }

         instruction = ScuDsp->ProgramRam[ScuDsp->PC];
         //LOG("scu: dsp %08X @ %08X", instruction, ScuDsp->PC);
         incFlg[0] = 0;
         incFlg[1] = 0;
         incFlg[2] = 0;
         incFlg[3] = 0;

         ScuDsp->ALU.all = ScuDsp->AC.all;
#ifdef DSPLOG
         if (slogp){
           char buf[128];
           ScuDspDisasm(ScuDsp->PC, buf);
           fprintf(slogp, "%s ALU=%" PRId64 "P = %" PRId64 "\n", buf, ScuDsp->ALU.all, ScuDsp->P.all);
         }
#endif

         // ALU commands
         switch (instruction >> 26)
         {
            case 0x0: // NOP
               //AC is moved as-is to the ALU
              //ScuDsp->ALU.all = ScuDsp->AC.all;
               break;
            case 0x1: // AND
               //the upper 16 bits of AC are not modified for and, or, add, sub, rr and rl8
              ScuDsp->ALU.part.L = (s64)((u32)ScuDsp->AC.part.L & (u32)ScuDsp->P.part.L);

               if (ScuDsp->ALU.part.L == 0)
                  ScuDsp->ProgControlPort.part.Z = 1;
               else
                  ScuDsp->ProgControlPort.part.Z = 0;

               if ((s64)ScuDsp->ALU.part.L < 0)
                  ScuDsp->ProgControlPort.part.S = 1;
               else
                  ScuDsp->ProgControlPort.part.S = 0;

               ScuDsp->ProgControlPort.part.C = 0;
               break;
            case 0x2: // OR
              ScuDsp->ALU.part.L = (u64)((u32)ScuDsp->AC.part.L | (u32)ScuDsp->P.part.L);

               if (ScuDsp->ALU.part.L == 0)
                  ScuDsp->ProgControlPort.part.Z = 1;
               else
                  ScuDsp->ProgControlPort.part.Z = 0;

               if ((s64)ScuDsp->ALU.part.L < 0)
                  ScuDsp->ProgControlPort.part.S = 1;
               else
                  ScuDsp->ProgControlPort.part.S = 0;

               ScuDsp->ProgControlPort.part.C = 0;
               break;
            case 0x3: // XOR
              ScuDsp->ALU.part.L = (u64)((u32)ScuDsp->AC.part.L ^ (u32)ScuDsp->P.part.L);

               if (ScuDsp->ALU.part.L == 0)
                  ScuDsp->ProgControlPort.part.Z = 1;
               else
                  ScuDsp->ProgControlPort.part.Z = 0;

               if ((s64)ScuDsp->ALU.part.L < 0)
                  ScuDsp->ProgControlPort.part.S = 1;
               else
                  ScuDsp->ProgControlPort.part.S = 0;

               ScuDsp->ProgControlPort.part.C = 0;
               break;
            case 0x4: // ADD
               ScuDsp->ALU.part.L = (s32)ScuDsp->AC.part.L + (s32)ScuDsp->P.part.L;
#ifdef DSPLOG
               if (slogp){
                 fprintf(slogp, "%02X: %d + %d = %d\n", ScuDsp->PC, (s32)ScuDsp->AC.part.L, (s32)ScuDsp->P.part.L, (s32)ScuDsp->ALU.part.L);
               }
#endif
               if (ScuDsp->ALU.part.L == 0)
                  ScuDsp->ProgControlPort.part.Z = 1;
               else
                  ScuDsp->ProgControlPort.part.Z = 0;

               if ((s32)ScuDsp->ALU.part.L < 0)
                  ScuDsp->ProgControlPort.part.S = 1;
               else
                  ScuDsp->ProgControlPort.part.S = 0;

               //0x00000001 + 0xFFFFFFFF will set the carry bit, needs to be unsigned math
               if (((u64)(u32)ScuDsp->P.part.L + (u64)(u32)ScuDsp->AC.part.L) & 0x100000000){
                 ScuDsp->ProgControlPort.part.C = 1;
               }
               else{
                 ScuDsp->ProgControlPort.part.C = 0;
               }


               /* V : debordement signe (ST-240-B-SP1 "Bugs" : sur le DSP
                * reel, V est mis a 1 par un debordement signe de ADD, SUB
                * ou AD2 et remis a 0 sinon ; SOA9 : ADD/SUB/AD2 modifient V).
                * V n'etait jamais positionne. */
               ScuDsp->ProgControlPort.part.V =
                 ((~((u32)ScuDsp->AC.part.L ^ (u32)ScuDsp->P.part.L) &
                   ((u32)ScuDsp->AC.part.L ^ (u32)ScuDsp->ALU.part.L)) >> 31) & 1;
               break;
            case 0x5: // SUB
            {
              ScuDsp->ALU.part.L = (s32)ScuDsp->AC.part.L - (s32)ScuDsp->P.part.L;

              if (ScuDsp->ALU.part.L == 0)
                ScuDsp->ProgControlPort.part.Z = 1;
              else
                ScuDsp->ProgControlPort.part.Z = 0;

              if ((s64)ScuDsp->ALU.part.L < 0)
                ScuDsp->ProgControlPort.part.S = 1;
              else
                ScuDsp->ProgControlPort.part.S = 0;

	      //0x00000001 - 0xFFFFFFFF will set the carry bit, needs to be unsigned math
              if ((((u64)(u32)ScuDsp->AC.part.L - (u64)(u32)ScuDsp->P.part.L)) & 0x100000000)
                ScuDsp->ProgControlPort.part.C = 1;
              else
                ScuDsp->ProgControlPort.part.C = 0;


              /* V : debordement signe de AC - P (voir ADD). */
              ScuDsp->ProgControlPort.part.V =
                ((((u32)ScuDsp->AC.part.L ^ (u32)ScuDsp->P.part.L) &
                  ((u32)ScuDsp->AC.part.L ^ (u32)ScuDsp->ALU.part.L)) >> 31) & 1;
		}
               break;
            case 0x6: // AD2
              ScuDsp->ALU.all = (s64)ScuDsp->AC.all +(s64)ScuDsp->P.all;
#ifdef DSPLOG
              if (slogp){
                fprintf(slogp, "%02X: %" PRId64 "+ %" PRId64 "= %" PRId64 "\n", ScuDsp->PC, ScuDsp->AC.all, ScuDsp->P.all, ScuDsp->ALU.all);
              }
#endif
               if (ScuDsp->ALU.all == 0)
                  ScuDsp->ProgControlPort.part.Z = 1;
               else
                  ScuDsp->ProgControlPort.part.Z = 0;

               //0x500000000000 + 0xd00000000000 will set the sign bit
               if (ScuDsp->ALU.all & 0x800000000000)
                  ScuDsp->ProgControlPort.part.S = 1;
               else
                  ScuDsp->ProgControlPort.part.S = 0;

               //AC.all and P.all are sign-extended so we need to mask it off and check for a carry
               if (((ScuDsp->AC.all & 0xffffffffffff) + (ScuDsp->P.all & 0xffffffffffff)) & (0x1000000000000))
                  ScuDsp->ProgControlPort.part.C = 1;
               else
                  ScuDsp->ProgControlPort.part.C = 0;

               /* V : debordement signe sur 48 bits (bit 47), voir ADD. */
               ScuDsp->ProgControlPort.part.V =
                 (((~((u64)ScuDsp->AC.all ^ (u64)ScuDsp->P.all)) &
                   ((u64)ScuDsp->AC.all ^ (u64)ScuDsp->ALU.all)) >> 47) & 1;

               break;
            case 0x8: // SR
              ScuDsp->ProgControlPort.part.C = ScuDsp->AC.part.L & 0x1;
               ScuDsp->ALU.part.L = (ScuDsp->AC.part.L & 0x80000000) | (ScuDsp->AC.part.L >> 1);

               if (ScuDsp->ALU.part.L == 0)
                  ScuDsp->ProgControlPort.part.Z = 1;
               else
                  ScuDsp->ProgControlPort.part.Z = 0;

               if (ScuDsp->ALU.part.L & 0x80000000)
                  ScuDsp->ProgControlPort.part.S = 1;
               else
                  ScuDsp->ProgControlPort.part.S = 0;

               //0x00000001 >> 1 will set the carry bit
               //ScuDsp->ProgControlPort.part.C = ScuDsp->ALU.part.L >> 31; would not handle this case
               break;
            case 0x9: // RR
              ScuDsp->ProgControlPort.part.C = ScuDsp->AC.part.L & 0x1;
               ScuDsp->ALU.part.L = ((u32)(ScuDsp->ProgControlPort.part.C) << 31) | ((u32)(ScuDsp->AC.part.L) >> 1) ;

               if (ScuDsp->ALU.part.L == 0)
                  ScuDsp->ProgControlPort.part.Z = 1;
               else
                  ScuDsp->ProgControlPort.part.Z = 0;

               //rotating 0x00000001 right will produce 0x80000000 and set
               //the sign bit.
               if (ScuDsp->ALU.part.L & 0x80000000)
                  ScuDsp->ProgControlPort.part.S = 1;
               else
                  ScuDsp->ProgControlPort.part.S = 0;
               break;
            case 0xA: // SL
              ScuDsp->ProgControlPort.part.C = (ScuDsp->AC.part.L >> 31) & 0x01;

               ScuDsp->ALU.part.L = (u32)(ScuDsp->AC.part.L << 1);

               if (ScuDsp->ALU.part.L == 0)
                  ScuDsp->ProgControlPort.part.Z = 1;
               else
                  ScuDsp->ProgControlPort.part.Z = 0;

               if (ScuDsp->ALU.part.L & 0x80000000)
                  ScuDsp->ProgControlPort.part.S = 1;
               else
                  ScuDsp->ProgControlPort.part.S = 0;
               break;
            case 0xB: // RL

              ScuDsp->ProgControlPort.part.C = (ScuDsp->AC.part.L >> 31) & 0x01;

               ScuDsp->ALU.part.L = (((u32)ScuDsp->AC.part.L << 1) | ScuDsp->ProgControlPort.part.C);

               if (ScuDsp->ALU.part.L == 0)
                  ScuDsp->ProgControlPort.part.Z = 1;
               else
                  ScuDsp->ProgControlPort.part.Z = 0;

               if (ScuDsp->ALU.part.L & 0x80000000)
                  ScuDsp->ProgControlPort.part.S = 1;
               else
                  ScuDsp->ProgControlPort.part.S = 0;

               //ScuDsp->AC.part.L = ScuDsp->ALU.part.L;
               break;
            case 0xF: // RL8

              ScuDsp->ProgControlPort.part.C = (ScuDsp->AC.part.L >> 24) & 0x01;
              ScuDsp->ALU.part.L  = ((u32)(ScuDsp->AC.part.L << 8) | ((ScuDsp->AC.part.L >> 24) & 0xFF)) ;

              if (ScuDsp->ALU.part.L == 0)
                  ScuDsp->ProgControlPort.part.Z = 1;
               else
                  ScuDsp->ProgControlPort.part.Z = 0;

               //rotating 0x00ffffff left 8 will produce 0xffffff00 and
               //set the sign bit
               if ( ScuDsp->ALU.part.L & 0x80000000 )
                  ScuDsp->ProgControlPort.part.S = 1;
               else
                  ScuDsp->ProgControlPort.part.S = 0;

               //rotating 0xff000000 left 8 will produce 0x000000ff and set the
               //carry bit
               //ScuDsp->ProgControlPort.part.C = (ScuDsp->AC.part.L >> 24) & 0x01;
               break;
            default: break;
         }


         switch (instruction >> 30) {
         case 0x00: // Operation Commands
               switch ((instruction >> 23) & 0x3)
               {
                  case 2: // MOV MUL, P
                    ScuDsp->P.all = (s64)ScuDsp->RX * (s32)ScuDsp->RY; // ScuDsp->MUL.all;
                     break;
                  case 3: // MOV [s], P
                     //s32 cast to sign extend
                    ScuDsp->P.all = (s64)(s32)readgensrc((instruction >> 20) & 0x7);
                     break;
                  default: break;
               }
               // X-bus
               if ((instruction >> 23) & 0x4)
               {
                 // MOV [s], X
                 ScuDsp->RX = readgensrc((instruction >> 20) & 0x7);
               }

               // Y-bus
               if ((instruction >> 17) & 0x4)
               {
                  // MOV [s], Y
                  ScuDsp->RY = readgensrc((instruction >> 14) & 0x7);
               }
               switch ((instruction >> 17) & 0x3)
               {
                  case 1: // CLR A
                     ScuDsp->AC.all = 0;
                     break;
                  case 2: // MOV ALU,A
                     ScuDsp->AC.all = ScuDsp->ALU.all;
                     break;
                  case 3: // MOV [s],A
                     //s32 cast to sign extend
                     ScuDsp->AC.all = (s64)(s32)readgensrc((instruction >> 14) & 0x7);
                     break;
                  default: break;
               }


               // D1-bus
               switch ((instruction >> 12) & 0x3)
               {
                  case 1: // MOV SImm,[d]
                    if (incFlg[0] != 0){ ScuDsp->CT[0]++; ScuDsp->CT[0] &= 0x3f; incFlg[0] = 0; };
                    if (incFlg[1] != 0){ ScuDsp->CT[1]++; ScuDsp->CT[1] &= 0x3f; incFlg[1] = 0; };
                    if (incFlg[2] != 0){ ScuDsp->CT[2]++; ScuDsp->CT[2] &= 0x3f; incFlg[2] = 0; };
                    if (incFlg[3] != 0){ ScuDsp->CT[3]++; ScuDsp->CT[3] &= 0x3f; incFlg[3] = 0; };
                     writed1busdest((instruction >> 8) & 0xF, (u32)(signed char)(instruction & 0xFF));
                     break;
                  case 3: // MOV [s],[d]
                     writed1busdest((instruction >> 8) & 0xF, readgensrc(instruction & 0xF));
                     break;
                  default: break;
               }

               break;
            case 0x02: // Load Immediate Commands
               if ((instruction >> 25) & 1)
               {
                  switch ((instruction >> 19) & 0x3F) {
                     case 0x01: // MVI Imm,[d]NZ
                        if (!ScuDsp->ProgControlPort.part.Z)
                           writeloadimdest((instruction >> 26) & 0xF, (instruction & 0x7FFFF) | ((instruction & 0x40000) ? 0xFFF80000 : 0x00000000));
                        break;
                     case 0x02: // MVI Imm,[d]NS
                        if (!ScuDsp->ProgControlPort.part.S)
                           writeloadimdest((instruction >> 26) & 0xF, (instruction & 0x7FFFF) | ((instruction & 0x40000) ? 0xFFF80000 : 0x00000000));
                        break;
                     case 0x03: // MVI Imm,[d]NZS
                        if ( ScuDsp->ProgControlPort.part.Z == 0 && ScuDsp->ProgControlPort.part.S == 0)
                           writeloadimdest((instruction >> 26) & 0xF, (instruction & 0x7FFFF) | ((instruction & 0x40000) ? 0xFFF80000 : 0x00000000));
                        break;
                     case 0x04: // MVI Imm,[d]NC
                        if (!ScuDsp->ProgControlPort.part.C)
                           writeloadimdest((instruction >> 26) & 0xF, (instruction & 0x7FFFF) | ((instruction & 0x40000) ? 0xFFF80000 : 0x00000000));
                        break;
                     case 0x08: // MVI Imm,[d]NT0
                        if (!ScuDsp->ProgControlPort.part.T0)
                           writeloadimdest((instruction >> 26) & 0xF, (instruction & 0x7FFFF) | ((instruction & 0x40000) ? 0xFFF80000 : 0x00000000));
                        break;
                     case 0x21: // MVI Imm,[d]Z
                        if (ScuDsp->ProgControlPort.part.Z)
                           writeloadimdest((instruction >> 26) & 0xF, (instruction & 0x7FFFF) | ((instruction & 0x40000) ? 0xFFF80000 : 0x00000000));
                        break;
                     case 0x22: // MVI Imm,[d]S
                        if (ScuDsp->ProgControlPort.part.S)
                           writeloadimdest((instruction >> 26) & 0xF, (instruction & 0x7FFFF) | ((instruction & 0x40000) ? 0xFFF80000 : 0x00000000));
                        break;
                     case 0x23: // MVI Imm,[d]ZS
                        if (ScuDsp->ProgControlPort.part.Z || ScuDsp->ProgControlPort.part.S)
                           writeloadimdest((instruction >> 26) & 0xF, (instruction & 0x7FFFF) | ((instruction & 0x40000) ? 0xFFF80000 : 0x00000000));
                        break;
                     case 0x24: // MVI Imm,[d]C
                        if (ScuDsp->ProgControlPort.part.C)
                           writeloadimdest((instruction >> 26) & 0xF, (instruction & 0x7FFFF) | ((instruction & 0x40000) ? 0xFFF80000 : 0x00000000));
                        break;
                     case 0x28: // MVI Imm,[d]T0
                        if (ScuDsp->ProgControlPort.part.T0)
                           writeloadimdest((instruction >> 26) & 0xF, (instruction & 0x7FFFF) | ((instruction & 0x40000) ? 0xFFF80000 : 0x00000000));
                        break;
                     default: break;
                  }
               }
               else
               {
                  // MVI Imm,[d]
                  int value = (instruction & 0x1FFFFFF);
                  if (value & 0x1000000) value |= 0xfe000000;
                  writeloadimdest((instruction >> 26) & 0xF, value);
                }
               break;
            case 0x03: // Other
            {
               switch((instruction >> 28) & 0xF) {
                 case 0x0C: // DMA Commands
                 {
                   // Finish Previous DMA operation
                   if (ScuDsp->dsp_dma_wait > 0) {
                     ScuDsp->dsp_dma_wait = 0;
                     step_dsp_dma(ScuDsp);
                   }

                   ScuDsp->dsp_dma_instruction = instruction;
                   ScuDsp->ProgControlPort.part.T0 = 1;

                   int Counter = 0;
                   if ( ((instruction >> 10) & 0x1F) == 0x00 ||
                        ((instruction >> 10) & 0x1F) == 0x04  ||
                        ((instruction >> 11) & 0x0F) == 0x08 ||
                        ((instruction >> 10) & 0x1F) == 0x14 )
                   {
                      Counter = instruction & 0xFF;
                   }
                   else if (
                     ((instruction >> 11) & 0x0F) == 0x04 ||
                     ((instruction >> 10) & 0x1F) == 0x0C ||
                     ((instruction >> 11) & 0x0F) == 0x0C ||
                     ((instruction >> 10) & 0x1F) == 0x1C)
                   {
                     switch ((instruction & 0x7))
                     {
                     case 0x00: Counter = ScuDsp->MD[0][ScuDsp->CT[0] & 0x3F]; break;
                     case 0x01: Counter = ScuDsp->MD[1][ScuDsp->CT[1] & 0x3F]; break;
                     case 0x02: Counter = ScuDsp->MD[2][ScuDsp->CT[2] & 0x3F]; break;
                     case 0x03: Counter = ScuDsp->MD[3][ScuDsp->CT[3] & 0x3F]; break;
                     case 0x04: Counter = ScuDsp->MD[0][ScuDsp->CT[0] & 0x3F]; ScuDsp->CT[0]++; ScuDsp->CT[0] &= 0x3F; break;
                     case 0x05: Counter = ScuDsp->MD[1][ScuDsp->CT[1] & 0x3F]; ScuDsp->CT[1]++; ScuDsp->CT[1] &= 0x3F; break;
                     case 0x06: Counter = ScuDsp->MD[2][ScuDsp->CT[2] & 0x3F]; ScuDsp->CT[2]++; ScuDsp->CT[2] &= 0x3F; break;
                     case 0x07: Counter = ScuDsp->MD[3][ScuDsp->CT[3] & 0x3F]; ScuDsp->CT[3]++; ScuDsp->CT[3] &= 0x3F; break;
                     }

                   }

                   ScuDsp->dsp_dma_size = Counter;
                   ScuDsp->dsp_dma_wait = 2; // DMA operation will be start when this count is zero
                   ScuDsp->WA0M = ScuDsp->WA0;
                   ScuDsp->RA0M = ScuDsp->RA0;
                   //LOG("Start DSP DMA RA=%08X WA=%08X inst=%08X count=%d wait = %d", ScuDsp->RA0M, ScuDsp->WA0M, ScuDsp->dsp_dma_instruction, Counter, ScuDsp->dsp_dma_wait );
                   break;
                  }
                  case 0x0D: // Jump Commands
                    if (ScuDsp->jmpaddr != 0xffffffff) {
                      break;
                    }
                     switch ((instruction >> 19) & 0x7F) {
                        case 0x00: // JMP Imm
                           ScuDsp->jmpaddr = instruction & 0xFF;
                           ScuDsp->delayed = 0;
                           break;
                        case 0x41: // JMP NZ, Imm
                           if (!ScuDsp->ProgControlPort.part.Z)
                           {
                              ScuDsp->jmpaddr = instruction & 0xFF;
                              ScuDsp->delayed = 0;
                           }
                           break;
                        case 0x42: // JMP NS, Imm
                           if (!ScuDsp->ProgControlPort.part.S)
                           {
                              ScuDsp->jmpaddr = instruction & 0xFF;
                              ScuDsp->delayed = 0;
                           }

                           //LOG("scu\t: JMP NS: S = %d, jmpaddr = %08X\n", (unsigned int)ScuDsp->ProgControlPort.part.S, (unsigned int)ScuDsp->jmpaddr);
                           break;
                        case 0x43: // JMP NZS, Imm
                           if ( ScuDsp->ProgControlPort.part.Z==0 && ScuDsp->ProgControlPort.part.S == 0)
                           {
                              ScuDsp->jmpaddr = instruction & 0xFF;
                              ScuDsp->delayed = 0;
                           }

                           //LOG("scu\t: JMP NZS: Z = %d, S = %d, jmpaddr = %08X\n", (unsigned int)ScuDsp->ProgControlPort.part.Z, (unsigned int)ScuDsp->ProgControlPort.part.S, (unsigned int)ScuDsp->jmpaddr);
                           break;
                        case 0x44: // JMP NC, Imm
                           if (!ScuDsp->ProgControlPort.part.C)
                           {
                              ScuDsp->jmpaddr = instruction & 0xFF;
                              ScuDsp->delayed = 0;
                           }
                           break;
                        case 0x48: // JMP NT0, Imm
                           if (!ScuDsp->ProgControlPort.part.T0)
                           {
                              ScuDsp->jmpaddr = instruction & 0xFF;
                              ScuDsp->delayed = 0;
                           }

                           //LOG("scu\t: JMP NT0: T0 = %d, jmpaddr = %08X\n", (unsigned int)ScuDsp->ProgControlPort.part.T0, (unsigned int)ScuDsp->jmpaddr);
                           break;
                        case 0x61: // JMP Z,Imm
                           if (ScuDsp->ProgControlPort.part.Z)
                           {
                              ScuDsp->jmpaddr = instruction & 0xFF;
                              ScuDsp->delayed = 0;
                           }
                           break;
                        case 0x62: // JMP S, Imm
                           if (ScuDsp->ProgControlPort.part.S)
                           {
                              ScuDsp->jmpaddr = instruction & 0xFF;
                              ScuDsp->delayed = 0;
                           }

                           //LOG("scu\t: JMP S: S = %d, jmpaddr = %08X\n", (unsigned int)ScuDsp->ProgControlPort.part.S, (unsigned int)ScuDsp->jmpaddr);
                           break;
                        case 0x63: // JMP ZS, Imm
                           if (ScuDsp->ProgControlPort.part.Z || ScuDsp->ProgControlPort.part.S)
                           {
                              ScuDsp->jmpaddr = instruction & 0xFF;
                              ScuDsp->delayed = 0;
                           }

                           //LOG("scu\t: JMP ZS: Z = %d, S = %d, jmpaddr = %08X\n", ScuDsp->ProgControlPort.part.Z, (unsigned int)ScuDsp->ProgControlPort.part.S, (unsigned int)ScuDsp->jmpaddr);
                           break;
                        case 0x64: // JMP C, Imm
                           if (ScuDsp->ProgControlPort.part.C)
                           {
                              ScuDsp->jmpaddr = instruction & 0xFF;
                              ScuDsp->delayed = 0;
                           }
                           break;
                        case 0x68: // JMP T0,Imm
                           if (ScuDsp->ProgControlPort.part.T0)
                           {
                              ScuDsp->jmpaddr = instruction & 0xFF;
                              ScuDsp->delayed = 0;
                           }
                           break;
                        default:
                           LOG("scu\t: Unknown JMP instruction not implemented\n");
                           break;
                     }
                     break;
                  case 0x0E: // Loop bottom Commands
                     if (instruction & 0x8000000)
                     {
                        // LPS
                        if (ScuDsp->LOP != 0)
                        {
                           ScuDsp->jmpaddr = ScuDsp->PC;
                           ScuDsp->delayed = 0;
                           ScuDsp->LOP--;
                        }
                     }
                     else
                     {
                        // BTM
                        if (ScuDsp->LOP != 0)
                        {
                           ScuDsp->jmpaddr = ScuDsp->TOP;
                           ScuDsp->delayed = 0;
                           ScuDsp->LOP--;
                        }
                     }

                     break;
                  case 0x0F: // End Commands
                     ScuDsp->ProgControlPort.part.EX = 0;
                     while (ScuDsp->dsp_dma_wait > 0) step_dsp_dma(ScuDsp);
                     if (instruction & 0x8000000) {
                        // End with Interrupt
                        ScuDsp->ProgControlPort.part.E = 1;
                        ScuSendDSPEnd();
                     }

                     LOG("dsp has ended\n");
                     ScuDsp->ProgControlPort.part.P = ScuDsp->PC+1;
                     dsp_counter = 1;
                     break;
                  default: break;
               }
               break;
            }
            default:
               LOG("scu\t: Invalid DSP opcode %08X at offset %02X\n", instruction, ScuDsp->PC);
               break;
         }

         //ScuDsp->MUL.all = (s64)ScuDsp->RX * (s32)ScuDsp->RY;

         if (incFlg[0] != 0){ ScuDsp->CT[0]++; ScuDsp->CT[0] &= 0x3f; incFlg[0] = 0; };
         if (incFlg[1] != 0){ ScuDsp->CT[1]++; ScuDsp->CT[1] &= 0x3f; incFlg[1] = 0; };
         if (incFlg[2] != 0){ ScuDsp->CT[2]++; ScuDsp->CT[2] &= 0x3f; incFlg[2] = 0; };
         if (incFlg[3] != 0){ ScuDsp->CT[3]++; ScuDsp->CT[3] &= 0x3f; incFlg[3] = 0; };

         ScuDsp->PC++;

         // Handle delayed jumps
         if (ScuDsp->jmpaddr != 0xFFFFFFFF)
         {
            if (ScuDsp->delayed)
            {
               ScuDsp->PC = (unsigned char)ScuDsp->jmpaddr;
               ScuDsp->jmpaddr = 0xFFFFFFFF;
               dsp_counter += 1; // hold clock
            }
            else
               ScuDsp->delayed = 1;
         }
         dsp_counter--;
      }
   }

//////////////////////////////////////////////////////////////////////////////
void ScuExec(u32 timing) {

  scuBusCur.cycles += timing;
  if (accessCPUBus) scuBusCur.cpuBusHeld += timing;
  if (accessVdp1Ram) scuBusCur.vdp1Held += timing;
  ScuTestAllInterrupt();
  ScuDmaEndDelayTick(&ScuRegs->dma0, timing);
  ScuDmaEndDelayTick(&ScuRegs->dma1, timing);
  ScuDmaEndDelayTick(&ScuRegs->dma2, timing);
  ScuDmaProc(&ScuRegs->dma0, (int)timing - ScuRegs->dma0.consumedCycles);
  ScuDmaProc(&ScuRegs->dma1, (int)timing - ScuRegs->dma1.consumedCycles);
  ScuDmaProc(&ScuRegs->dma2, (int)timing - ScuRegs->dma2.consumedCycles);

  ScuRegs->dma0.consumedCycles = 0;
  ScuRegs->dma1.consumedCycles = 0;
  ScuRegs->dma2.consumedCycles = 0;

   // is dsp executing?
   if (ScuDsp->ProgControlPort.part.EX) {
     scuBusCur.dspCycles += timing;
     ScuDspExec(timing>>1);
   }

   /* T1MD bit 8 ("seulement sur les lignes designees par le Timer 0") est
    * traite dans ScuTimer1Exec() (timer0_set). Le test ici lisait le bit 7,
    * qui n'existe pas (ST-097-R5 : T1MD = bits 8 et 0) : la branche
    * "LineCount == T0C || T0C > 500" n'etait atteinte qu'avec un bit 7
    * parasite et n'a pas de base documentee. */
   if ( ScuRegs->T1MD & 0x1 ){
     ScuTimer1Exec(timing);
   }
}

//////////////////////////////////////////////////////////////////////////////

static char *disd1bussrc(u8 num)
{
   switch(num) {
      case 0x0:
         return "M0";
      case 0x1:
         return "M1";
      case 0x2:
         return "M2";
      case 0x3:
         return "M3";
      case 0x4:
         return "MC0";
      case 0x5:
         return "MC1";
      case 0x6:
         return "MC2";
      case 0x7:
         return "MC3";
      case 0x9:
         return "ALL";
      case 0xA:
         return "ALH";
      default: break;
   }

   return "??";
}

//////////////////////////////////////////////////////////////////////////////

static char *disd1busdest(u8 num)
{
   switch(num) {
      case 0x0:
         return "MC0";
      case 0x1:
         return "MC1";
      case 0x2:
         return "MC2";
      case 0x3:
         return "MC3";
      case 0x4:
         return "RX";
      case 0x5:
         return "PL";
      case 0x6:
         return "RA0";
      case 0x7:
         return "WA0";
      case 0xA:
         return "LOP";
      case 0xB:
         return "TOP";
      case 0xC:
         return "CT0";
      case 0xD:
         return "CT1";
      case 0xE:
         return "CT2";
      case 0xF:
         return "CT3";
      default: break;
   }

   return "??";
}

//////////////////////////////////////////////////////////////////////////////

static char *disloadimdest(u8 num)
{
   switch(num) {
      case 0x0:
         return "MC0";
      case 0x1:
         return "MC1";
      case 0x2:
         return "MC2";
      case 0x3:
         return "MC3";
      case 0x4:
         return "RX";
      case 0x5:
         return "PL";
      case 0x6:
         return "RA0";
      case 0x7:
         return "WA0";
      case 0xA:
         return "LOP";
      case 0xC:
         return "PC";
      default: break;
   }

   return "??";
}

//////////////////////////////////////////////////////////////////////////////

static char *disdmaram(u8 num)
{
   switch(num)
   {
      case 0x0: // MC0
         return "MC0";
      case 0x1: // MC1
         return "MC1";
      case 0x2: // MC2
         return "MC2";
      case 0x3: // MC3
         return "MC3";
      case 0x4: // Program Ram
         return "PRG";
      default: break;
   }

   return "??";
}

//////////////////////////////////////////////////////////////////////////////

void ScuDspDisasm(u8 addr, char *outstring) {
   u32 instruction;
   u8 counter=0;
   u8 filllength=0;

   instruction = ScuDsp->ProgramRam[addr];

   sprintf(outstring, "%02X: ", addr);
   outstring+=strlen(outstring);

   if (instruction == 0)
   {
      sprintf(outstring, "NOP");
      return;
   }

   // Handle ALU commands
   switch (instruction >> 26)
   {
      case 0x0: // NOP
         break;
      case 0x1: // AND
         sprintf(outstring, "AND");
         counter = (u8)strlen(outstring);
         outstring+=(u8)strlen(outstring);
         break;
      case 0x2: // OR
         sprintf(outstring, "OR");
         counter = (u8)strlen(outstring);
         outstring+=(u8)strlen(outstring);
         break;
      case 0x3: // XOR
         sprintf(outstring, "XOR");
         counter = (u8)strlen(outstring);
         outstring+=(u8)strlen(outstring);
         break;
      case 0x4: // ADD
         sprintf(outstring, "ADD");
         counter = (u8)strlen(outstring);
         outstring+=(u8)strlen(outstring);
         break;
      case 0x5: // SUB
         sprintf(outstring, "SUB");
         counter = (u8)strlen(outstring);
         outstring+=(u8)strlen(outstring);
         break;
      case 0x6: // AD2
         sprintf(outstring, "AD2");
         counter = (u8)strlen(outstring);
         outstring+=(u8)strlen(outstring);
         break;
      case 0x8: // SR
         sprintf(outstring, "SR");
         counter = (u8)strlen(outstring);
         outstring+=(u8)strlen(outstring);
         break;
      case 0x9: // RR
         sprintf(outstring, "RR");
         counter = (u8)strlen(outstring);
         outstring+=(u8)strlen(outstring);
         break;
      case 0xA: // SL
         sprintf(outstring, "SL");
         counter = (u8)strlen(outstring);
         outstring+=(u8)strlen(outstring);
         break;
      case 0xB: // RL
         sprintf(outstring, "RL");
         counter = (u8)strlen(outstring);
         outstring+=(u8)strlen(outstring);
         break;
      case 0xF: // RL8
         sprintf(outstring, "RL8");
         counter = (u8)strlen(outstring);
         outstring+=(u8)strlen(outstring);
         break;
      default: break;
   }

   switch (instruction >> 30) {
      case 0x00: // Operation Commands
         filllength = 5 - counter;
         memset((void  *)outstring, 0x20, filllength);
         counter += filllength;
         outstring += filllength;

         if ((instruction >> 23) & 0x4)
         {
            sprintf(outstring, "MOV %s, X", disd1bussrc((instruction >> 20) & 0x7));
            counter+=(u8)strlen(outstring);
            outstring+=(u8)strlen(outstring);
         }

         filllength = 16 - counter;
         memset((void  *)outstring, 0x20, filllength);
         counter += filllength;
         outstring += filllength;

         switch ((instruction >> 23) & 0x3)
         {
            case 2:
               sprintf(outstring, "MOV MUL, P");
               counter+=(u8)strlen(outstring);
               outstring+=(u8)strlen(outstring);
               break;
            case 3:
               sprintf(outstring, "MOV %s, P", disd1bussrc((instruction >> 20) & 0x7));
               counter+=(u8)strlen(outstring);
               outstring+=(u8)strlen(outstring);
               break;
            default: break;
         }

         filllength = 27 - counter;
         memset((void  *)outstring, 0x20, filllength);
         counter += filllength;
         outstring += filllength;

         // Y-bus
         if ((instruction >> 17) & 0x4)
         {
            sprintf(outstring, "MOV %s, Y", disd1bussrc((instruction >> 14) & 0x7));
            counter+=(u8)strlen(outstring);
            outstring+=(u8)strlen(outstring);
         }

         filllength = 38 - counter;
         memset((void  *)outstring, 0x20, filllength);
         counter += filllength;
         outstring += filllength;

         switch ((instruction >> 17) & 0x3)
         {
            case 1:
               sprintf(outstring, "CLR A");
               counter+=(u8)strlen(outstring);
               outstring+=(u8)strlen(outstring);
               break;
            case 2:
               sprintf(outstring, "MOV ALU, A");
               counter+=(u8)strlen(outstring);
               outstring+=(u8)strlen(outstring);
               break;
            case 3:
               sprintf(outstring, "MOV %s, A", disd1bussrc((instruction >> 14) & 0x7));
               counter+=(u8)strlen(outstring);
               outstring+=(u8)strlen(outstring);
               break;
            default: break;
         }

         filllength = 50 - counter;
         memset((void  *)outstring, 0x20, filllength);
         counter += filllength;
         outstring += filllength;

         // D1-bus
         switch ((instruction >> 12) & 0x3)
         {
            case 1:
               sprintf(outstring, "MOV #$%02X, %s", (unsigned int)instruction & 0xFF, disd1busdest((instruction >> 8) & 0xF));
               outstring+=(u8)strlen(outstring);
               break;
            case 3:
               sprintf(outstring, "MOV %s, %s", disd1bussrc(instruction & 0xF), disd1busdest((instruction >> 8) & 0xF));
               outstring+=(u8)strlen(outstring);
               break;
            default:
               outstring[0] = 0x00;
               break;
         }

         break;
      case 0x02: // Load Immediate Commands
         if ((instruction >> 25) & 1)
         {
            switch ((instruction >> 19) & 0x3F) {
               case 0x01:
                  sprintf(outstring, "MVI #$%05X,%s,NZ", (unsigned int)instruction & 0x7FFFF, disloadimdest((instruction >> 26) & 0xF));
                  break;
               case 0x02:
                  sprintf(outstring, "MVI #$%05X,%s,NS", (unsigned int)instruction & 0x7FFFF, disloadimdest((instruction >> 26) & 0xF));
                  break;
               case 0x03:
                  sprintf(outstring, "MVI #$%05X,%s,NZS", (unsigned int)instruction & 0x7FFFF, disloadimdest((instruction >> 26) & 0xF));
                  break;
               case 0x04:
                  sprintf(outstring, "MVI #$%05X,%s,NC", (unsigned int)instruction & 0x7FFFF, disloadimdest((instruction >> 26) & 0xF));
                  break;
               case 0x08:
                  sprintf(outstring, "MVI #$%05X,%s,NT0", (unsigned int)instruction & 0x7FFFF, disloadimdest((instruction >> 26) & 0xF));
                  break;
               case 0x21:
                  sprintf(outstring, "MVI #$%05X,%s,Z", (unsigned int)instruction & 0x7FFFF, disloadimdest((instruction >> 26) & 0xF));
                  break;
               case 0x22:
                  sprintf(outstring, "MVI #$%05X,%s,S", (unsigned int)instruction & 0x7FFFF, disloadimdest((instruction >> 26) & 0xF));
                  break;
               case 0x23:
                  sprintf(outstring, "MVI #$%05X,%s,ZS", (unsigned int)instruction & 0x7FFFF, disloadimdest((instruction >> 26) & 0xF));
                  break;
               case 0x24:
                  sprintf(outstring, "MVI #$%05X,%s,C", (unsigned int)instruction & 0x7FFFF, disloadimdest((instruction >> 26) & 0xF));
                  break;
               case 0x28:
                  sprintf(outstring, "MVI #$%05X,%s,T0", (unsigned int)instruction & 0x7FFFF, disloadimdest((instruction >> 26) & 0xF));
                  break;
               default: break;
            }
         }
         else
         {
           //sprintf(outstring, "MVI #$%08X,%s", (instruction & 0xFFFFFF) | ((instruction & 0x1000000) ? 0xFF000000 : 0x00000000), disloadimdest((instruction >> 26) & 0xF));
           sprintf(outstring, "MVI #$%08X,%s", (instruction & 0x1FFFFFF) << 2,disloadimdest((instruction >> 26) & 0xF));
         }

         break;
      case 0x03: // Other
         switch((instruction >> 28) & 0x3) {
            case 0x00: // DMA Commands
            {
               int addressAdd;

               if (instruction & 0x1000)
                  addressAdd = (instruction >> 15) & 0x7;
               else
                  addressAdd = (instruction >> 15) & 0x1;

               switch(addressAdd)
               {
                  case 0: // Add 0
                     addressAdd = 0;
                     break;
                  case 1: // Add 1
                     addressAdd = 1;
                     break;
                  case 2: // Add 2
                     addressAdd = 2;
                     break;
                  case 3: // Add 4
                     addressAdd = 4;
                     break;
                  case 4: // Add 8
                     addressAdd = 8;
                     break;
                  case 5: // Add 16
                     addressAdd = 16;
                     break;
                  case 6: // Add 32
                     addressAdd = 32;
                     break;
                  case 7: // Add 64
                     addressAdd = 64;
                     break;
                  default:
                     addressAdd = 0;
                     break;
               }

               LOG("DMA Add = %X, addressAdd = %d", (instruction >> 15) & 0x7, addressAdd);

               // Write Command name
               sprintf(outstring, "DMA");
               outstring+=(u8)strlen(outstring);

               // Is h bit set?
               if (instruction & 0x4000)
               {
                  outstring[0] = 'H';
                  outstring++;
               }

               sprintf(outstring, "%d ", addressAdd);
               outstring+=(u8)strlen(outstring);

               if (instruction & 0x2000)
               {
                  // Command Format 2
                  if (instruction & 0x1000)
                     sprintf(outstring, "%s, D0, %s", disdmaram((instruction >> 8) & 0x7), disd1bussrc(instruction & 0x7));
                  else
                     sprintf(outstring, "D0, %s, %s", disdmaram((instruction >> 8) & 0x7), disd1bussrc(instruction & 0x7));
               }
               else
               {
                  // Command Format 1
                  if (instruction & 0x1000)
                     sprintf(outstring, "%s, D0, #$%02X", disdmaram((instruction >> 8) & 0x7), (int)(instruction & 0xFF));
                  else
                     sprintf(outstring, "D0, %s, #$%02X", disdmaram((instruction >> 8) & 0x7), (int)(instruction & 0xFF));
               }

               break;
            }
            case 0x01: // Jump Commands
               switch ((instruction >> 19) & 0x7F) {
                  case 0x00:
                     sprintf(outstring, "JMP $%02X", (unsigned int)instruction & 0xFF);
                     break;
                  case 0x41:
                     sprintf(outstring, "JMP NZ,$%02X", (unsigned int)instruction & 0xFF);
                     break;
                  case 0x42:
                     sprintf(outstring, "JMP NS,$%02X", (unsigned int)instruction & 0xFF);
                     break;
                  case 0x43:
                     sprintf(outstring, "JMP NZS,$%02X", (unsigned int)instruction & 0xFF);
                     break;
                  case 0x44:
                     sprintf(outstring, "JMP NC,$%02X", (unsigned int)instruction & 0xFF);
                     break;
                  case 0x48:
                     sprintf(outstring, "JMP NT0,$%02X", (unsigned int)instruction & 0xFF);
                     break;
                  case 0x61:
                     sprintf(outstring, "JMP Z,$%02X", (unsigned int)instruction & 0xFF);
                     break;
                  case 0x62:
                     sprintf(outstring, "JMP S,$%02X", (unsigned int)instruction & 0xFF);
                     break;
                  case 0x63:
                     sprintf(outstring, "JMP ZS,$%02X", (unsigned int)instruction & 0xFF);
                     break;
                  case 0x64:
                     sprintf(outstring, "JMP C,$%02X", (unsigned int)instruction & 0xFF);
                     break;
                  case 0x68:
                     sprintf(outstring, "JMP T0,$%02X", (unsigned int)instruction & 0xFF);
                     break;
                  default:
                     sprintf(outstring, "Unknown JMP");
                     break;
               }
               break;
            case 0x02: // Loop bottom Commands
               if (instruction & 0x8000000)
                  sprintf(outstring, "LPS");
               else
                  sprintf(outstring, "BTM");

               break;
            case 0x03: // End Commands
               if (instruction & 0x8000000)
                  sprintf(outstring, "ENDI");
               else
                  sprintf(outstring, "END");

               break;
            default: break;
         }
         break;
      default:
         sprintf(outstring, "Invalid opcode");
         break;
   }
}

//////////////////////////////////////////////////////////////////////////////

void ScuDspStep(void) {
   if (ScuDsp)
      ScuExec(1);
}

//////////////////////////////////////////////////////////////////////////////

int ScuDspSaveProgram(const char *filename) {
   FILE *fp;
   u32 i;
   u8 *buffer;

   if (!filename)
      return -1;

   if ((fp = fopen(filename, "wb")) == NULL)
      return -1;

   if ((buffer = (u8 *)malloc(sizeof(ScuDsp->ProgramRam))) == NULL)
   {
      fclose(fp);
      return -2;
   }

   for (i = 0; i < 256; i++)
   {
      buffer[i * 4] = (u8)(ScuDsp->ProgramRam[i] >> 24);
      buffer[(i * 4)+1] = (u8)(ScuDsp->ProgramRam[i] >> 16);
      buffer[(i * 4)+2] = (u8)(ScuDsp->ProgramRam[i] >> 8);
      buffer[(i * 4)+3] = (u8)ScuDsp->ProgramRam[i];
   }

   fwrite((void *)buffer, 1, sizeof(ScuDsp->ProgramRam), fp);
   fclose(fp);
   free(buffer);

   return 0;
}

//////////////////////////////////////////////////////////////////////////////

int ScuDspSaveMD(const char *filename, int num) {
   FILE *fp;
   u32 i;
   u8 *buffer;

   if (!filename)
      return -1;

   if ((fp = fopen(filename, "wb")) == NULL)
      return -1;

   if ((buffer = (u8 *)malloc(sizeof(ScuDsp->MD[num]))) == NULL)
   {
      fclose(fp);
      return -2;
   }

   for (i = 0; i < 64; i++)
   {
      buffer[i * 4] = (u8)(ScuDsp->MD[num][i] >> 24);
      buffer[(i * 4)+1] = (u8)(ScuDsp->MD[num][i] >> 16);
      buffer[(i * 4)+2] = (u8)(ScuDsp->MD[num][i] >> 8);
      buffer[(i * 4)+3] = (u8)ScuDsp->MD[num][i];
   }

   fwrite((void *)buffer, 1, sizeof(ScuDsp->MD[num]), fp);
   fclose(fp);
   free(buffer);

   return 0;
}

//////////////////////////////////////////////////////////////////////////////

void ScuDspGetRegisters(scudspregs_struct *regs) {
   if (regs != NULL) {
      memcpy(regs->ProgramRam, ScuDsp->ProgramRam, sizeof(u32) * 256);
      memcpy(regs->MD, ScuDsp->MD, sizeof(u32) * 64 * 4);

      regs->ProgControlPort.all = ScuDsp->ProgControlPort.all;
      regs->ProgControlPort.part.P = regs->PC = ScuDsp->PC;
      regs->TOP = ScuDsp->TOP;
      regs->LOP = ScuDsp->LOP;
      regs->jmpaddr = ScuDsp->jmpaddr;
      regs->delayed = ScuDsp->delayed;
      regs->DataRamPage = ScuDsp->DataRamPage;
      regs->DataRamReadAddress = ScuDsp->DataRamReadAddress;
      memcpy(regs->CT, ScuDsp->CT, sizeof(u8) * 4);
      regs->RX = ScuDsp->RX;
      regs->RY = ScuDsp->RY;
      regs->RA0 = ScuDsp->RA0;
      regs->WA0 = ScuDsp->WA0;

      regs->AC.all = ScuDsp->AC.all;
      regs->P.all = ScuDsp->P.all;
      regs->ALU.all = ScuDsp->ALU.all;
      regs->MUL.all = ScuDsp->MUL.all;
   }
}

//////////////////////////////////////////////////////////////////////////////

void ScuDspSetRegisters(scudspregs_struct *regs) {
   if (regs != NULL) {
      memcpy(ScuDsp->ProgramRam, regs->ProgramRam, sizeof(u32) * 256);
      memcpy(ScuDsp->MD, regs->MD, sizeof(u32) * 64 * 4);

      ScuDsp->ProgControlPort.all = regs->ProgControlPort.all;
      ScuDsp->PC = regs->ProgControlPort.part.P;
      ScuDsp->TOP = regs->TOP;
      ScuDsp->LOP = regs->LOP;
      ScuDsp->jmpaddr = regs->jmpaddr;
      ScuDsp->delayed = regs->delayed;
      ScuDsp->DataRamPage = regs->DataRamPage;
      ScuDsp->DataRamReadAddress = regs->DataRamReadAddress;
      memcpy(ScuDsp->CT, regs->CT, sizeof(u8) * 4);
      ScuDsp->RX = regs->RX;
      ScuDsp->RY = regs->RY;
      ScuDsp->RA0 = regs->RA0;
      ScuDsp->WA0 = regs->WA0;

      ScuDsp->AC.all = regs->AC.all;
      ScuDsp->P.all = regs->P.all;
      ScuDsp->ALU.all = regs->ALU.all;
      ScuDsp->MUL.all = regs->MUL.all;
   }
}

//////////////////////////////////////////////////////////////////////////////

void ScuDspSetBreakpointCallBack(void (*func)(u32)) {
   ScuBP->BreakpointCallBack = func;
}

//////////////////////////////////////////////////////////////////////////////

int ScuDspAddCodeBreakpoint(u32 addr) {
   int i;

   if (ScuBP->numcodebreakpoints < MAX_BREAKPOINTS) {
      // Make sure it isn't already on the list
      for (i = 0; i < ScuBP->numcodebreakpoints; i++)
      {
         if (addr == ScuBP->codebreakpoint[i].addr)
            return -1;
      }

      ScuBP->codebreakpoint[ScuBP->numcodebreakpoints].addr = addr;
      ScuBP->numcodebreakpoints++;

      return 0;
   }

   return -1;
}

//////////////////////////////////////////////////////////////////////////////

static void ScuDspSortCodeBreakpoints(void) {
   int i, i2;
   u32 tmp;

   for (i = 0; i < (MAX_BREAKPOINTS-1); i++)
   {
      for (i2 = i+1; i2 < MAX_BREAKPOINTS; i2++)
      {
         if (ScuBP->codebreakpoint[i].addr == 0xFFFFFFFF &&
            ScuBP->codebreakpoint[i2].addr != 0xFFFFFFFF)
         {
            tmp = ScuBP->codebreakpoint[i].addr;
            ScuBP->codebreakpoint[i].addr = ScuBP->codebreakpoint[i2].addr;
            ScuBP->codebreakpoint[i2].addr = tmp;
         }
      }
   }
}

//////////////////////////////////////////////////////////////////////////////

int ScuDspDelCodeBreakpoint(u32 addr) {
   int i;

   if (ScuBP->numcodebreakpoints > 0) {
      for (i = 0; i < ScuBP->numcodebreakpoints; i++) {
         if (ScuBP->codebreakpoint[i].addr == addr)
         {
            ScuBP->codebreakpoint[i].addr = 0xFFFFFFFF;
            ScuDspSortCodeBreakpoints();
            ScuBP->numcodebreakpoints--;
            return 0;
         }
      }
   }

   return -1;
}

//////////////////////////////////////////////////////////////////////////////

scucodebreakpoint_struct *ScuDspGetBreakpointList(void) {
   return ScuBP->codebreakpoint;
}

//////////////////////////////////////////////////////////////////////////////

void ScuDspClearCodeBreakpoints(void) {
   int i;
   for (i = 0; i < MAX_BREAKPOINTS; i++)
      ScuBP->codebreakpoint[i].addr = 0xFFFFFFFF;

   ScuBP->numcodebreakpoints = 0;
}

//////////////////////////////////////////////////////////////////////////////

u8 FASTCALL ScuReadByte(SH2_struct *sh, u8* mem, u32 addr) {
   addr &= 0xFF;

   switch(addr) {
      case 0xA7:
         return (ScuRegs->IST & 0xFF);
      case 0xAB: // AIACK, bits 7-0 (le registre est en lecture/ecriture)
         return (u8)(ScuRegs->AIACK & 0x1);
      case 0xA8:
      case 0xA9:
      case 0xAA:
         return 0;
      default:
         LOG("Unhandled SCU Register byte read %08X\n", addr);
         return 0;
   }

   return 0;
}

//////////////////////////////////////////////////////////////////////////////

u16 FASTCALL ScuReadWord(SH2_struct *sh, u8* mem, u32 addr) {
   addr &= 0xFF;
   switch(addr) {
      case 0xAA: // AIACK, bits 15-0
         return (u16)(ScuRegs->AIACK & 0x1);
      case 0xA8:
         return 0;
      default:
         break;
   }
   LOG("Unhandled SCU Register word read %08X\n", addr);

   return 0;
}

//////////////////////////////////////////////////////////////////////////////

u32 FASTCALL ScuReadLong(SH2_struct *sh, u8* mem, u32 addr) {
   addr &= 0xFF;
   //LOG("scu: read  %08X @ %08X", addr, CurrentSH2->regs.PC);
   switch(addr) {
      case 0:
         return ScuRegs->D0R;
      case 4:
         return ScuRegs->D0W;
      case 8:
         return ScuRegs->D0C;
      case 0x20:
         return ScuRegs->D1R;
      case 0x24:
         return ScuRegs->D1W;
      case 0x28:
         return ScuRegs->D1C;
      case 0x40:
         return ScuRegs->D2R;
      case 0x44:
         return ScuRegs->D2W;
      case 0x48:
         return ScuRegs->D2C;
      case 0x7C: {
        if (ScuRegs->dma0.TransferNumber > 0) { ScuRegs->DSTA |= 0x10; }else{ ScuRegs->DSTA &= ~0x10;  }
        if (ScuRegs->dma1.TransferNumber > 0) { ScuRegs->DSTA |= 0x100; }else{ ScuRegs->DSTA &= ~0x100;  }
        if (ScuRegs->dma2.TransferNumber > 0) { ScuRegs->DSTA |= 0x1000; }else{ ScuRegs->DSTA &= ~0x1000; }
        return ScuRegs->DSTA;
      }
      case 0x80: // DSP Program Control Port
      {
         /* ST-097-R5 3.3 (PPAF) : les drapeaux V (bit 19, debordement) et
          * E (bit 18, fin de programme) sont remis a 0 par la lecture.
          * E restait a 1 apres le premier ENDI : un programme qui teste
          * PPAF bit 18 voyait toujours "termine". */
         u32 ppaf = ScuDsp->ProgControlPort.all & 0x00FD00FF;
         ScuDsp->ProgControlPort.part.V = 0;
         ScuDsp->ProgControlPort.part.E = 0;
         return ppaf;
      }
      case 0x8C: // DSP Data Ram Data Port
         /* L'adresse du port avance apres chaque acces et passe a la page
          * suivante apres le mot 63, voir ScuDspDataPortNext(). */
         if (!ScuDsp->ProgControlPort.part.EX) {
            u32 v = ScuDsp->MD[ScuDsp->DataRamPage & 3][ScuDsp->DataRamReadAddress & 0x3F];
            ScuDspDataPortNext();
            return v;
         }
         else
            return 0;
      case 0xA4:
         return ScuRegs->IST;
      case 0xA8:
         return ScuRegs->AIACK & 0x1;
      case 0xC4:
         return ScuRegs->RSEL;
      case 0xC8:
         return ScuRegs->VER;
      default:
         LOG("Unhandled SCU Register long read %08X\n", addr);
         return 0;
   }
}

//////////////////////////////////////////////////////////////////////////////
struct intCtrl {
  unsigned int vector;
  unsigned int mask;
  unsigned int status;
  unsigned int level;
};

enum {
  VBLANK_IN = 0,
  VBLANK_OUT,
  HBLANK_IN,
  TIMER_0,
  TIMER_1,
  DSP_END,
  SOUND_REQ,
  SYS_MANAGER,
  PAD_INT,
  EXT_00,
  EXT_01,
  EXT_02,
  EXT_03,
  LVL2_DMA,
  LVL1_DMA,
  LVL0_DMA,
  EXT_04,
  EXT_05,
  EXT_06,
  EXT_07,
  DMA_ILL,
  SPRITE_END,
  EXT_08,
  EXT_09,
  EXT_10,
  EXT_11,
  EXT_12,
  EXT_13,
  EXT_14,
  EXT_15
};

//SCU ST-97-R5-072694 p27
struct intCtrl ScuInterrupt[30] = {
  {0x40, 0x0001, 0x00000001, 0xF}, //VBlankIn
  {0x41, 0x0002, 0x00000002, 0xE}, //VBlankOut
  {0x42, 0x0004, 0x00000004, 0xD}, //HBlankin
  {0x43, 0x0008, 0x00000008, 0xC}, //Timer0
  {0x44, 0x0010, 0x00000010, 0xB}, //Timer1
  {0x45, 0x0020, 0x00000020, 0xA}, //DSP end
  {0x46, 0x0040, 0x00000040, 0x9}, //SoundRequest
  {0x47, 0x0080, 0x00000080, 0x8}, //System Manager
  {0x48, 0x0100, 0x00000100, 0x8}, //PAD Interrupt
  {0x50, 0x8000, 0x00010000, 0x7}, //External 00
  {0x51, 0x8000, 0x00020000, 0x7}, //External 01
  {0x52, 0x8000, 0x00040000, 0x7}, //External 02
  {0x53, 0x8000, 0x00080000, 0x7}, //External 03
  {0x49, 0x0200, 0x00000200, 0x6}, //Level-2 DMA End
  {0x4A, 0x0400, 0x00000400, 0x6}, //Level-1 DMA End
  {0x4B, 0x0800, 0x00000800, 0x5}, //Level-0 DMA End
  {0x54, 0x8000, 0x00100000, 0x4}, //External 04
  {0x55, 0x8000, 0x00200000, 0x4}, //External 05
  {0x56, 0x8000, 0x00400000, 0x4}, //External 06
  {0x57, 0x8000, 0x00800000, 0x4}, //External 07
  {0x4C, 0x1000, 0x00001000, 0x3}, //DMA-illegal
  {0x4D, 0x2000, 0x00002000, 0x2}, //Sprite Draw End
  {0x58, 0x8000, 0x01000000, 0x1}, //External 08
  {0x59, 0x8000, 0x02000000, 0x1}, //External 09
  {0x5A, 0x8000, 0x04000000, 0x1}, //External 10
  {0x5B, 0x8000, 0x08000000, 0x1}, //External 11
  {0x5C, 0x8000, 0x10000000, 0x1}, //External 12
  {0x5D, 0x8000, 0x20000000, 0x1}, //External 13
  {0x5E, 0x8000, 0x40000000, 0x1}, //External 14
  {0x5F, 0x8000, 0x80000000, 0x1}, //External 15

};

/* Ecriture partielle (octet ou mot) du registre d'etat des interruptions
 * IST (25FE00A4H-25FE00A7H). Le registre fait 32 bits ; une ecriture
 * octet ou mot ne concerne que les bits de sa voie (le SH-2 est gros-boutiste :
 * A4 = bits 31-24, A5 = 23-16, A6 = 15-8, A7 = 7-0). Comme pour l'ecriture
 * mot long, un 0 efface le bit et un 1 le laisse tel quel.
 *
 * L'ancien code faisait "IST &= val" avec val sur 8 bits en A7 : les bits
 * 31-8 etaient tous effaces (interruptions A-Bus, fins de DMA, fin de trace
 * sprite...) et les ecritures en A4/A5/A6 etaient ignorees. Mednafen
 * (ss/scu.inc, case 0xA4 : IPending &= DB | ~mask) applique le masque de voie.
 *
 * TECH#10 / ST-210 No. 07 interdit aux applications d'ecrire dans IST ; le
 * boot ROM le fait (SYS_SETSCUIM / SYS_CHGSCUIM, ST-162 2.1/2.2) en mot long.
 * Ce chemin ne sert donc qu'a un logiciel qui ne respecte pas cette regle. */
static void ScuWriteISTPartial(u32 val, u32 lanemask)
{
   u32 keep = val | ~lanemask;
   ScuRegs->IST &= keep;
   ScuRegs->ITEdge &= keep;
   /* une demande deja presentee n'est pas retiree (voir ScuWriteLong, IST) */
   needEvaluate = 1;
}

/* Ecriture de AIACK (25FE00A8H). Seul le bit 0 existe (ST-097-R5,
 * figure 3.23) : 1 autorise de nouveau les interruptions A-Bus, 0 les rend
 * sans effet et retire une demande A-Bus presentee mais pas encore prise. */
static void ScuWriteAIACK(u32 val)
{
   ScuRegs->AIACK = val & 0x1;
   ScuWithdrawInterrupt();
   needEvaluate = 1;
}

void FASTCALL ScuWriteByte(SH2_struct *sh, u8* mem, u32 addr, u8 val) {
   addr &= 0xFF;
   switch(addr) {
      case 0xAB: // AIACK, bits 7-0 (porte le bit 0)
         ScuWriteAIACK(val);
         return;
      case 0xA8:
      case 0xA9:
      case 0xAA: // bits 31-8 de AIACK : inexistants
         return;
      case 0xA4:
      case 0xA5:
      case 0xA6:
      case 0xA7:
      {
         u32 shift = (3 - (addr & 3)) * 8;
         ScuWriteISTPartial((u32)val << shift, 0xFFu << shift);
         return;
      }
      default:
         LOG("Unhandled SCU Register byte write %08X\n", addr);
         return;
   }
}

//////////////////////////////////////////////////////////////////////////////

void FASTCALL ScuWriteWord(SH2_struct *sh, u8* mem, u32 addr, u16 val) {
   addr &= 0xFF;
   switch(addr) {
      case 0xA4:
      case 0xA6:
      {
         u32 shift = (addr & 2) ? 0 : 16;
         ScuWriteISTPartial((u32)val << shift, 0xFFFFu << shift);
         return;
      }
      case 0xAA: // AIACK, bits 15-0 (porte le bit 0)
         ScuWriteAIACK(val);
         return;
      case 0xA8: // bits 31-16 de AIACK : inexistants
         return;
      default:
         LOG("Unhandled SCU Register word write %08X\n", addr);
         return;
   }
}

//////////////////////////////////////////////////////////////////////////////

void FASTCALL ScuWriteLong(SH2_struct *sh, u8* mem, u32 addr, u32 val) {
   addr &= 0xFF;
  LOG("scu: write %08X:%08X\n", addr, val);
   switch(addr) {
      case 0:
         ScuRegs->D0R = val;
         break;
      case 4:
         ScuRegs->D0W = val;
         break;
      case 8:
         ScuRegs->D0C = val;
         break;
      case 0xC:
         ScuRegs->D0AD = val;
         break;
      case 0x10:
      /* SCU User's Manual 3e ed., fig.3.9 et tableau 3.4 :
       *   DxEN (bit 8) = bit d'autorisation, DxGO (bit 0) = bit de demarrage,
       * et le facteur de declenchement 111B est decrit comme
       *   「許可ビットのセット and DMA起動ビットのセット」
       * soit les DEUX bits, pas seulement celui de demarrage.
       *
       * DxEN est REMANENT : il reste arme dans le registre entre deux
       * transferts, alors que DxGO est une impulsion. Le declenchement
       * est donc DxGO pose par CETTE ecriture, avec DxEN arme soit par
       * la meme ecriture soit par une precedente ; exiger les deux bits
       * dans le meme mot rendait muet tout jeu qui arme DxEN a l'init et
       * se contente ensuite de pulser DxGO.
       *
       * Le test d'origine ne regardait que le bit 0. Une ecriture posant DxGO sans
       * DxEN lancait donc un transfert que le materiel ignore, avec les
       * valeurs presentes dans DxR/DxW/DxC. Or un compteur a zero vaut le
       * transfert MAXIMAL (manuel, 転送バイト数の'0'設定時の動作 : 1 Mo au
       * niveau 0), d'ou un transfert d'1 Mo depuis l'adresse 0 qui deborde
       * la VRAM VDP2 de 512 Ko. */
      if ((val & 0x1) && (((val | ScuRegs->D0EN) & 0x100) != 0) && ((ScuRegs->D0MD&0x7)==0x7) )
         {
            if (ScuRegs->dma0.TransferNumber != 0) {
              ScuDmaProc(&ScuRegs->dma0, 0x7FFFFFFF);
            }
            ScuRegs->dma0.mode = 0;
            ScuRegs->dma0.ReadAddress = ScuRegs->D0R;
            ScuRegs->dma0.WriteAddress = ScuRegs->D0W;
            ScuRegs->dma0.TransferNumber = ScuRegs->D0C;
            ScuRegs->dma0.AddValue = ScuRegs->D0AD;
            ScuRegs->dma0.ModeAddressUpdate = ScuRegs->D0MD;
            /* Le store DxEN qui lance le DMA ne doit pas etre rejoue si le
               CPU se retrouve bloque par ce DMA (voir
               SH2CommitCurrentInstruction(), sh2core.c). */
            SH2CommitCurrentInstruction(sh);
            ScuSetAddValue(&ScuRegs->dma0);
            ScuDmaMarkImmediate(&ScuRegs->dma0);
            ScuRegs->dma0.consumedCycles = (sh->target_cycles - sh->cycles)/2;
            ScuDmaProc(&ScuRegs->dma0, ScuRegs->dma0.consumedCycles);
         }
         ScuRegs->D0EN = val;
         break;
      case 0x14:
         ScuRegs->D0MD = val;
         break;
      case 0x20:
         ScuRegs->D1R = val;
         break;
      case 0x24:
         ScuRegs->D1W = val;
         break;
      case 0x28:
         ScuRegs->D1C = val;
         break;
      case 0x2C:
         ScuRegs->D1AD = val;
         break;
      case 0x30:
      /* Meme regle qu'au niveau 0 : DxEN (bit 8) ET DxGO (bit 0). */
      if ((val & 0x1) && (((val | ScuRegs->D1EN) & 0x100) != 0) && ((ScuRegs->D1MD&0x07) == 0x7))
         {
            if (ScuRegs->dma1.TransferNumber != 0) {
              ScuDmaProc(&ScuRegs->dma1, 0x7FFFFFFF);
            }

            ScuRegs->dma1.mode = 1;
            ScuRegs->dma1.ReadAddress = ScuRegs->D1R;
            ScuRegs->dma1.WriteAddress = ScuRegs->D1W;
            ScuRegs->dma1.TransferNumber = ScuRegs->D1C;
            ScuRegs->dma1.AddValue = ScuRegs->D1AD;
            ScuRegs->dma1.ModeAddressUpdate = ScuRegs->D1MD;
            /* Le store DxEN qui lance le DMA ne doit pas etre rejoue si le
               CPU se retrouve bloque par ce DMA (voir
               SH2CommitCurrentInstruction(), sh2core.c). */
            SH2CommitCurrentInstruction(sh);
            ScuSetAddValue(&ScuRegs->dma1);
            ScuDmaMarkImmediate(&ScuRegs->dma1);
            ScuRegs->dma1.consumedCycles = (sh->target_cycles - sh->cycles)/2;
            ScuDmaProc(&ScuRegs->dma1, ScuRegs->dma1.consumedCycles);
         }
         ScuRegs->D1EN = val;
         break;
      case 0x34:
         ScuRegs->D1MD = val;
         break;
      case 0x40:
         ScuRegs->D2R = val;
         break;
      case 0x44:
         ScuRegs->D2W = val;
         break;
      case 0x48:
         ScuRegs->D2C = val;
         break;
      case 0x4C:
         ScuRegs->D2AD = val;
         break;
      case 0x50:
      /* Meme regle qu'au niveau 0 : DxEN (bit 8) ET DxGO (bit 0). */
      if ((val & 0x1) && (((val | ScuRegs->D2EN) & 0x100) != 0) && ((ScuRegs->D2MD & 0x7) == 0x7))
         {

            if (ScuRegs->dma2.TransferNumber != 0) {
              ScuDmaProc(&ScuRegs->dma2, 0x7FFFFFFF);
            }

            ScuRegs->dma2.mode = 2;
            ScuRegs->dma2.ReadAddress = ScuRegs->D2R;
            ScuRegs->dma2.WriteAddress = ScuRegs->D2W;
            ScuRegs->dma2.TransferNumber = ScuRegs->D2C;
            ScuRegs->dma2.AddValue = ScuRegs->D2AD;
            ScuRegs->dma2.ModeAddressUpdate = ScuRegs->D2MD;
            /* Le store DxEN qui lance le DMA ne doit pas etre rejoue si le
               CPU se retrouve bloque par ce DMA (voir
               SH2CommitCurrentInstruction(), sh2core.c). */
            SH2CommitCurrentInstruction(sh);
            ScuSetAddValue(&ScuRegs->dma2);
            ScuDmaMarkImmediate(&ScuRegs->dma2);
            ScuRegs->dma2.consumedCycles = (sh->target_cycles - sh->cycles)/2;
            ScuDmaProc(&ScuRegs->dma2, ScuRegs->dma2.consumedCycles);
         }
         ScuRegs->D2EN = val;
         break;
      case 0x54:
         ScuRegs->D2MD = val;
         break;
      case 0x60:
         ScuRegs->DSTP = val;
         break;
      case 0x7C:
        /* DSTA est en lecture seule (ST-097-R5 fig. 3.13, "(R)"). Stocker la
         * valeur ecrite laissait des bits colles a 1 : seuls D0MV/D1MV/D2MV
         * sont recalcules a la lecture (voir ScuReadLong). */
        break;
      case 0x80: // DSP Program Control Port
         LOG("scu: wrote %08X to DSP Program Control Port", val);
         ScuDsp->ProgControlPort.all = (ScuDsp->ProgControlPort.all & 0x00FC0000) | (val & 0x060380FF);

         if (ScuDsp->ProgControlPort.part.LE) {
            // set pc
            ScuDsp->PC = (u8)ScuDsp->ProgControlPort.part.P;
            LOG("scu: DSP set pc = %02X", ScuDsp->PC);
         }

         // Execution is rquested
         if (val & 0x10000) {
           // clear internal values
           ScuDsp->jmpaddr = 0xffffffff;
           /* ST-210 n.26 / STTECH10 : le drapeau de fin de programme (E)
            * est remis a 0 au demarrage du DSP. */
           ScuDsp->ProgControlPort.part.E = 0;
         }

#ifdef DEBUG
         if (ScuDsp->ProgControlPort.part.EX)
            LOG("scu: DSP executing: PC = %02X", ScuDsp->PC);
#endif
         break;
      case 0x84: // DSP Program Ram Data Port
         //LOG("scu: wrote %08X to DSP Program ram offset %02X", val, ScuDsp->PC);
         ScuDsp->ProgramRam[ScuDsp->PC] = val;
         ScuDsp->PC++;
         ScuDsp->ProgControlPort.part.P = ScuDsp->PC;
         break;
      case 0x88: // DSP Data Ram Address Port
         //LOG("scu: wrote %08X to DSP Data Ram ", val);
         ScuDsp->DataRamPage = (val >> 6) & 3;
         ScuDsp->DataRamReadAddress = val & 0x3F;
         break;
      case 0x8C: // DSP Data Ram Data Port
         //LOG("scu: wrote %08X to DSP Data Ram Data Port Page %d offset %02X", val, ScuDsp->DataRamPage, ScuDsp->DataRamReadAddress);
         /* Voir la lecture de 0x8C et ScuDspDataPortNext(). */
         if (!ScuDsp->ProgControlPort.part.EX) {
            ScuDsp->MD[ScuDsp->DataRamPage & 3][ScuDsp->DataRamReadAddress & 0x3F] = val;
            ScuDspDataPortNext();
         }
         break;
      /* ST-097-R5 : T0C sur 10 bits, T1S sur 9 bits, T1MD bits 8 et 0.
       * Les bits hauts n'etaient pas masques : un T0C ecrit avec des bits
       * parasites au-dela du bit 9 n'etait jamais egale par le compteur. */
      case 0x90:
         ScuRegs->T0C = val & 0x3FF;
         break;
      case 0x94:
         ScuRegs->T1S = val & 0x1FF;
         // ScuRegs->timer1_set = 1;
         ScuRegs->timer1_preset = val & 0x1FF;
         break;
      case 0x98:
         ScuRegs->T1MD = val & 0x101;
         break;
      /* IMS : une demande masquee est retiree (ScuWithdrawInterrupt()),
         puis le SCU presente tout de suite la source la plus prioritaire
         que le nouveau masque autorise.
         IST : l'ecriture efface les bits a 0 (ST-097-R5, tableau 3.8) mais
         ne retire pas une demande deja presentee au maitre ; elle reste
         jusqu'a ce que le CPU la prenne.

         ST-097 ne decrit pas la sortie d'interruption vers le SH-2. Modele
         de Ymir (hw/scu/scu.cpp, UpdateMasterInterruptLevel) : appele a
         l'ecriture de IMS, il leve la demande et efface aussitot son bit
         IST ; la demande reste jusqu'a l'acquittement, une ecriture de IST
         ne la retire pas.

         Photo Genic (T-1524G) : le second programme masque le V-Blank OUT
         (SYS_CHGSCUIM(FFFFFFFFH, 6)) pendant un chargement. Le gestionnaire
         du V-Blank IN appelle a chaque trame SYS_CHGSCUIM(00000080H, 0)
         (PR=06034388) : IMS = 80H demasque le V-Blank OUT en attente depuis
         la ligne 0, puis IST = 00000080H l'efface. Seul le gestionnaire du
         V-Blank OUT fait avancer slSynch (060FFC13) : avec le retrait de la
         demande, l'attente en 0603386C ne finissait jamais (ecran noir).

         26abc26 retirait aussi la demande a l'ecriture de IST pour Sol
         Divide (fin de DMA0 en attente au moment de GFS_Init). Ymir, qui ne
         la retire pas, ne fait demarrer Sol Divide qu'avec l'emulation bas
         niveau du bloc CD (Ymir CHANGELOG 0.2.0, #470) : la fin de DMA0 en
         attente y est une question de temps du bloc CD, pas du SCU. */
      case 0xA0:
         ScuRegs->IMS = val;
         ScuWithdrawInterrupt();
         needEvaluate = 1;
         ScuTestAllInterrupt();
         break;
      case 0xA4:
         ScuRegs->IST &= val;
         ScuRegs->ITEdge &= val;
         needEvaluate = 1;
         break;
      case 0xA8:
         /* Seul le bit 0 existe : le reste de la valeur ecrite etait stocke
            tel quel et relu ensuite. Voir ScuWriteAIACK(). */
         ScuWriteAIACK(val);
         break;
      case 0xB0:
         ScuRegs->ASR0 = val;
         break;
      case 0xB4:
         ScuRegs->ASR1 = val;
         break;
      case 0xB8:
         ScuRegs->AREF = val;
         break;
      case 0xC4:
         ScuRegs->RSEL = val;
         break;
      default:
         LOG("Unhandled SCU Register long write %08X\n", addr);
         break;
   }
}

/* Cycle d'acquittement A-Bus (SCU User's Manual ST-097-R5, 3.6 et table
 * 3.9, registre AIACK 25FE00A8H, valeur initiale 0) : quand le maitre prend
 * une interruption externe (vecteurs 50H-5FH, table 2.1), le SCU va chercher
 * le mot de classification sur l'A-Bus et le bit AIACK retombe a 0. Les
 * interruptions A-Bus restent alors sans effet tant que le programme
 * n'ecrit pas de nouveau 1 dans AIACK (le boot ROM le fait dans SYS_SETSCUIM
 * et SYS_CHGSCUIM quand le masque autorise l'A-Bus, ST-162 2.1/2.2).
 *
 * Kronos ne remettait jamais AIACK a 0 : apres la premiere, toute nouvelle
 * demande A-Bus (bloc CD sur l'externe 0, NetLink sur l'externe 12) etait
 * presentee pendant que le gestionnaire de la precedente tournait encore.
 *
 * Le manuel decrit UN bit commun a toutes les interruptions A-Bus ; c'est
 * ce qui est emule. Une demande qui arrive pendant que AIACK vaut 0 n'est
 * pas perdue : son bit IST/ITEdge reste pose et elle est presentee des que
 * le programme reecrit 1 (ScuWriteLong, needEvaluate). */
static INLINE void ScuABusAcknowledgeCycle(SH2_struct *sh, u8 i)
{
  if ((sh == MSH2) && (ScuInterrupt[i].mask == 0x8000))
    ScuRegs->AIACK = 0;
}

void ScuAcceptInterrupt(SH2_struct *sh) {
  /* currentInterrupt is 0xFF when nothing is latched and ScuInterrupt only
     has 30 entries, so the indexing below read 225 entries past the end of
     the array and ANDed whatever it found out of ITEdge, silently dropping
     unrelated pending interrupt edges.

     Only the master calls it now: the slave's IRL lines come from the VDP2
     (ScuSendVBlankIN() / ScuSendHBlankIN()), not from the SCU latch. */
  if (currentInterrupt >= (sizeof(ScuInterrupt) / sizeof(ScuInterrupt[0])))
    return;

  /* Le bit du registre d'etat des interruptions (IST, 25FE00A4H) retombe
   * quand le SCU livre l'interruption au SH2 maitre. Kronos ne l'effacait
   * que sur ecriture logicielle de IST : un facteur deja servi restait donc
   * affiche a 1 pour toujours.
   *
   * ST-210 No. 07 / STTECH10 : ecrire dans IST est interdit aux applications
   * (seuls SYS_SETSCUIM / SYS_CHGSCUIM du boot ROM le font, ST-162 2.1/2.2).
   * Un programme ne peut donc voir un bit IST repasser a 0 que par ce
   * mecanisme materiel. Mednafen (ss/scu.inc, CheckDoMasterInt) et Ymir
   * (hw/scu/scu.cpp, UpdateMasterInterruptLevel) effacent le bit au moment
   * ou l'interruption est presentee au maitre.
   *
   * Densetsu no Ogre Battle (T-5305G) attend, juste apres avoir demarre le
   * slave, que son gestionnaire V-Blank OUT ait tourne : boucle a 060046A0
   * sur (IST & 2) != 0. Avec un bit colle a 1, le maitre y restait
   * indefiniment, ecran noir, sans erreur (IST lu 00002887 a chaque trame).
   *
   * Seul le maitre est concerne : les V-Blank IN / H-Blank IN du slave
   * viennent directement du VDP2 et non du SCU (STTECH28 2.3), ils ne
   * doivent pas effacer l'etat vu par le maitre. */
  if (sh == MSH2)
    ScuRegs->IST &= ~ScuInterrupt[currentInterrupt].status;

  ScuABusAcknowledgeCycle(sh, currentInterrupt);

  ScuRegs->ITEdge &= ~ScuInterrupt[currentInterrupt].status;
  currentInterrupt = 0xFF;
  needEvaluate = 1;
}

/* Le maitre prend l'interruption de vecteur 'vector' (mode vecteur externe) :
 * acquitte CETTE source. Entre la reservation par le SH-2 et la prise, le SCU
 * a pu presenter une source plus prioritaire (currentInterrupt a change) :
 * ScuAcceptInterrupt(), qui acquitte currentInterrupt, effacerait alors la
 * mauvaise source, et la plus prioritaire serait perdue. Le verrou n'est
 * libere que s'il porte bien cette source ; sinon la source verrouillee reste
 * presentee au CPU. Vecteur hors SCU : rien a faire.
 *
 * Le bit IST n'est efface que si le verrou porte encore cette source, comme
 * le faisait ScuAcceptInterrupt(). Il ne l'est pas quand le slave a deja pris
 * la meme source (V-Blank IN, H-Blank IN, presentees aux deux CPU) et libere
 * le verrou partage : l'effacer dans ce cas faisait bloquer Space Jam juste
 * avant d'entrer en jeu. ITEdge (le front deja servi) est toujours efface. */
void ScuAcceptInterruptVector(SH2_struct *sh, u8 vector) {
  int i;
  for (i = 0; i < (int)(sizeof(ScuInterrupt) / sizeof(ScuInterrupt[0])); i++) {
    if (ScuInterrupt[i].vector != vector) continue;
    if ((sh == MSH2) && (currentInterrupt == i))
      ScuRegs->IST &= ~ScuInterrupt[i].status;
    /* Le vecteur d'une source A-Bus a ete lu sur le bus : cycle
       d'acquittement, AIACK retombe (voir ScuABusAcknowledgeCycle()). */
    ScuABusAcknowledgeCycle(sh, (u8)i);
    ScuRegs->ITEdge &= ~ScuInterrupt[i].status;
    if (currentInterrupt == i) currentInterrupt = 0xFF;
    needEvaluate = 1;
    return;
  }
}

static void ScuTestInterruptMask(u8 i)
{
   int mask = 0;
   u8 newInterrupt = 0xFF;
   // Handle SCU interrupts
   // for (int i = 0; i <= EXT_15; i++)
   // {
   if (currentInterrupt <= i) return;
   if ((ScuRegs->ITEdge & ScuInterrupt[i].status) != 0) {
     mask = ScuInterrupt[i].mask;
     // A-BUS?
     if (mask == 0x8000){
       if (ScuRegs->AIACK){
         if (!(ScuRegs->IMS & 0x8000)) {
           //Looks like the External Interrupt might be using D0-7 input pins of the Sh2
           newInterrupt = i;
           // break;
         }
       }
     }else if (!(ScuRegs->IMS & mask)) {
       newInterrupt = i;
       // break;
      }
    }
   // }
   if (newInterrupt != currentInterrupt) {
     if (newInterrupt != 0xFF) {
       currentInterrupt = newInterrupt;
       SH2IntcSetIrl(MSH2, ScuInterrupt[currentInterrupt].level, ScuInterrupt[currentInterrupt].vector);
       /* Les IRL de l'esclave ne sont plus posees ici : elles ne viennent pas
          du SCU mais du VDP2, par le DCC (voir ScuSendVBlankIN()). */
     }
   }
}

/* La source verrouillee (presentee au maitre, pas encore prise) est
 * masquee (IMS, A-Bus : AIACK et IMS bit 15). Le verrou est libere et la
 * ligne IRL du maitre retombe ; ScuTestAllInterrupt() presentera ensuite la
 * source suivante. Une source deja prise par le CPU n'est plus verrouillee
 * (ScuAcceptInterrupt()), elle n'est pas concernee.
 *
 * Une ecriture de IST n'appelle plus cette fonction et l'etat IST/ITEdge
 * n'est pas teste : une demande presentee reste meme si son bit IST a ete
 * efface depuis (voir ScuWriteLong, IMS / IST).
 *
 * L'esclave n'est pas touche : ses V-Blank IN / H-Blank IN viennent du VDP2
 * et non du SCU (STTECH28 2.3). */
static void ScuWithdrawInterrupt(void)
{
  u32 mask;
  int requested;
  if (currentInterrupt >= (sizeof(ScuInterrupt) / sizeof(ScuInterrupt[0])))
    return;
  mask = ScuInterrupt[currentInterrupt].mask;
  if (mask == 0x8000)
    requested = (ScuRegs->AIACK != 0) && !(ScuRegs->IMS & 0x8000);
  else
    requested = !(ScuRegs->IMS & mask);
  if (requested) return;
  currentInterrupt = 0xFF;
  SH2IntcWithdrawIrl(MSH2);
}

static void ScuTestAllInterrupt()
{
  if (needEvaluate != 0) {
    for (int i = 0; i <= EXT_15; i++)
    {
      ScuTestInterruptMask(i);
    }
    needEvaluate = 0;
  }
}

//////////////////////////////////////////////////////////////////////////////

static INLINE void SetInterrupt(u8 id) {
  int statusbit = ScuInterrupt[id].status;

  ScuRegs->IST |= statusbit;
  ScuRegs->ITEdge |= statusbit;

  ScuTestInterruptMask(id);
}

// 3.2 DMA control register
/* Demarrage d'un DMA par facteur (DxFT = 0..6).
 *
 * ST-TECH-10 No. 21 (= ST-210 No. 21) : la condition de demarrage est
 * "Enable bit = 1 AND <facteur>" (V-BLANK-IN, V-BLANK-OUT, H-BLANK-IN,
 * timer 0, timer 1, requete SCSP, fin de trace sprite). Rien n'indique que
 * le bit DxEN retombe apres un demarrage : il reste a 1 jusqu'a ce que le
 * logiciel l'ecrive a 0, et le transfert est relance a CHAQUE occurrence du
 * facteur. ST-TECH-10 No. 22 le confirme par son exemple : un DMA demarre
 * sur H-BLANK est relance a chaque ligne, d'ou l'avertissement sur la
 * taille de bloc transferable en une ligne.
 *
 * Le code remettait DxEN a 0 apres le premier declenchement, ce qui
 * transformait un transfert periodique en transfert unique. Un jeu qui arme
 * une fois pour toutes la copie de sa liste de commandes VDP1 sur V-BLANK
 * ne voyait donc sa table recopiee qu'une seule fois : la VRAM VDP1 gardait
 * l'en-tete (clipping systeme/utilisateur, coordonnees locales) suivi de
 * zeros, et aucun sprite n'etait plus affiche (World Heroes Perfect : decor
 * et HUD VDP2 presents, combattants absents). */
static INLINE void ScuChekIntrruptDMA(int id){

  if ((ScuRegs->D0EN & 0x100) && (ScuRegs->D0MD & 0x07) == id){
    if (ScuRegs->dma0.TransferNumber > 0) {
      ScuDmaProc(&ScuRegs->dma0, 0x7FFFFFFF);
    }
    ScuRegs->dma0.mode = 0;
    ScuRegs->dma0.ReadAddress = ScuRegs->D0R;
    ScuRegs->dma0.WriteAddress = ScuRegs->D0W;
    ScuRegs->dma0.TransferNumber = ScuRegs->D0C;
    ScuRegs->dma0.AddValue = ScuRegs->D0AD;
    ScuRegs->dma0.ModeAddressUpdate = ScuRegs->D0MD;
    ScuSetAddValue(&ScuRegs->dma0);
    /* DxEN n'est PAS remis a 0 : voir l'en-tete de la fonction. */
  }
  if ((ScuRegs->D1EN & 0x100) && (ScuRegs->D1MD & 0x07) == id){
    if (ScuRegs->dma1.TransferNumber > 0) {
      ScuDmaProc(&ScuRegs->dma1, 0x7FFFFFFF);
    }
    ScuRegs->dma1.mode = 1;
    ScuRegs->dma1.ReadAddress = ScuRegs->D1R;
    ScuRegs->dma1.WriteAddress = ScuRegs->D1W;
    ScuRegs->dma1.TransferNumber = ScuRegs->D1C;
    ScuRegs->dma1.AddValue = ScuRegs->D1AD;
    ScuRegs->dma1.ModeAddressUpdate = ScuRegs->D1MD;
    ScuSetAddValue(&ScuRegs->dma1);
    /* DxEN n'est PAS remis a 0 : voir l'en-tete de la fonction. */
  }
  if ((ScuRegs->D2EN & 0x100) && (ScuRegs->D2MD & 0x07) == id){
    if (ScuRegs->dma2.TransferNumber > 0) {
      ScuDmaProc(&ScuRegs->dma2, 0x7FFFFFFF);
    }
    ScuRegs->dma2.mode = 2;
    ScuRegs->dma2.ReadAddress = ScuRegs->D2R;
    ScuRegs->dma2.WriteAddress = ScuRegs->D2W;
    ScuRegs->dma2.TransferNumber = ScuRegs->D2C;
    ScuRegs->dma2.AddValue = ScuRegs->D2AD;
    ScuRegs->dma2.ModeAddressUpdate = ScuRegs->D2MD;
    ScuSetAddValue(&ScuRegs->dma2);
    /* DxEN n'est PAS remis a 0 : voir l'en-tete de la fonction. */
  }
}

//////////////////////////////////////////////////////////////////////////////

/* IRL de l'esclave (Using Dual CPUs on the Sega Saturn, STTECH28, 2.3) :
 * "slave CPU interrupts are not set from the SCU. Instead, the slave CPU
 * interrupts are connected from a peripheral module called DCC". V-Blank IN
 * est IRL6 (vecteur 43H), H-Blank IN est IRL2 (vecteur 41H), et ce sont des
 * signaux de NIVEAU, actifs pendant la periode de blanking.
 *
 * Kronos posait ces IRL quand le SCU PRESENTAIT V-Blank IN / H-Blank IN au
 * maitre (ScuTestInterruptMask()), donc selon le masque IMS du maitre et ses
 * autres demandes en attente, et la demande restait verrouillee jusqu'a sa
 * prise, meme apres un SSHOFF/SSHON. Marvel Super Heroes vs. Street Fighter
 * (T-1238G), vrai BIOS : la fonction d'entree de l'esclave (0600C35CH)
 * charge R15 puis masque SR ; entre les deux, une IRL6 hors V-Blank (trame
 * 1808, ligne 23) est prise, l'empilement part dans R15 = 60001000H et le
 * RTE repart en 0 : "Slave SH2 invalid opcode", blocage sur l'ecran de
 * licence. */
void ScuSendVBlankIN(void) {
   ScuBusFramePush();
   if (yabsys.IsSSH2Running) SH2IntcSetIrl(SSH2, 6, 0x43);
   SetInterrupt(VBLANK_IN);
   ScuChekIntrruptDMA(0);
}

//////////////////////////////////////////////////////////////////////////////

void ScuSendVBlankOUT(void) {
   /* Fin du V-Blank : le niveau IRL6 de l'esclave retombe (STTECH28 2.3).
      Une demande jamais prise (esclave masque pendant tout le V-Blank)
      disparait, comme sur la console. Une IRL2 en attente n'est pas touchee. */
   if (yabsys.IsSSH2Running && (SSH2->intc.irl == 6)) SH2IntcWithdrawIrl(SSH2);
   SetInterrupt(VBLANK_OUT);
   ScuRegs->timer0 = 0;
   if (ScuRegs->T1MD & 0x1)
   {
     if (ScuRegs->timer0 == ScuRegs->T0C) {
       ScuRegs->timer0_set = 1;
       ScuSendTimer0();
     }
     else {
       ScuRegs->timer0_set = 0;
     }
   }
   ScuChekIntrruptDMA(1);
}

//////////////////////////////////////////////////////////////////////////////


/* Timer 0 : compte les debuts de H-Blank IN depuis le V-Blank OUT, sur TOUTES

 * les lignes de la trame, V-Blank compris. ST-210 (SCU Final Specs:

 * Precautions, n. 30) et TECH#10 : en NTSC non entrelace, T0C = 225 a 263

 * declenche l'interruption pendant le V-Blank, seules les valeurs 264 a 1023

 * n'en declenchent pas. Mednafen (ss/scu.inc, SCU_SetHBVB) incremente

 * Timer0_Counter a chaque debut de H-Blank.

 * Kronos ne comptait que pendant les lignes affichees (ScuSendHBlankIN()

 * n'est appele que la) : un T0C au-dela de 224/240/256 n'etait jamais atteint.

 * Finalist programme T0C = F6h (ligne 246) pour interroger la manette, et

 * affichait "Please insert a controller in control port 1". */

static void ScuTimer0Count(void) {

   ScuRegs->timer0++;

   if (ScuRegs->T1MD & 0x1)

   {

      // if timer0 equals timer 0 compare register, do an interrupt

     if (ScuRegs->timer0 == ScuRegs->T0C) {

        ScuSendTimer0();

        ScuRegs->timer0_set = 1;

     }

     else {

       ScuRegs->timer0_set = 0;

     }

   }

}



/* H-Blank IN during the V-Blank. The H-Blank does not stop in the V-Blank:
   ST-210 (SCU Final Specs: Precautions) n. 30 has Timer 0 interrupts "at the
   start of H-Blank-IN" on lines 225 to 263, and n. 31 reloads Timer 1 at each
   H-Blank-IN. So the H-Blank IN interrupt, the DMA with start factor 2 and
   Timer 1 work on these lines too, as in Mednafen (ss/scu.inc, SCU_SetHBVB).
   Before, only Timer 0 advanced here: a H-Blank IN DMA ran 225 times a field
   instead of 263.
   Timer 0 is still not counted on the last two lines, which follow the
   V-Blank OUT of YabauseEmulate() (see Vdp2HBlankIN_It()). The Timer 1 mode
   tied to Timer 0 (T1MD bit 8) is not restarted there either, since
   timer0_set then still describes an earlier line. */
void ScuHBlankInVBlank(void) {
   const int count_timer0 = (yabsys.LineCount < yabsys.MaxLineCount - 2);

   SetInterrupt(HBLANK_IN);
   if (count_timer0)
      ScuTimer0Count();
   if ((ScuRegs->T1MD & 0x1) && (count_timer0 || !(ScuRegs->T1MD & 0x100)))
      ScuRegs->timer1_counter = ScuRegs->timer1_preset<<2;
   ScuChekIntrruptDMA(2);
}



/* Fin du H-Blank (debut de ligne, HBLANKOUT_STEP dans YabauseEmulate()) :
 * le niveau IRL2 de l'esclave retombe (STTECH28 2.3, signal de niveau actif
 * pendant la periode de blanking). Une IRL2 jamais prise disparait, comme sur
 * la console. Sans cela, un H-Blank IN arrive pendant que l'esclave execute le
 * boot ROM (SR.I = 15) restait verrouille et etait pris des que le boot ROM
 * abaissait SR.I : Marvel Super Heroes vs. Street Fighter (T-1238G), trame
 * 1808, interruption de niveau 2 entre le chargement de R15 et le masquage
 * de SR dans la fonction d'entree (0600C35CH). Une IRL6 n'est pas touchee. */
void ScuSendHBlankOUT(void) {
  if (yabsys.IsSSH2Running && (SSH2->intc.irl == 2)) SH2IntcWithdrawIrl(SSH2);
}

/* IRL2 de l'esclave (STTECH28 2.3), sans ecraser une IRL6 en attente.
   Appele par la boucle d'emulation au vrai debut du H-Blank (bord droit :
   HCNT 320 sur 427 en 320 points, 352 sur 455 en 352 points, voir yabause.c
   SLAVE_HBLANKIN_STEP_NTSC/PAL), et non plus au H-Blank IN Kronos de la
   deciligne 10, qui tombe a 64 % de la ligne, environ 200 cycles trop tot.
   Marvel Super Heroes vs. Street Fighter (vrai BIOS) : l'esclave arrive a
   l'entree du jeu avec SR = 0 et une pile en 60001000H ; une IRL2 prise
   avant le masquage de SR fait repartir le RTE en 0. */
void ScuSendSlaveHBlankIN(void) {
  if (yabsys.IsSSH2Running && (SSH2->intc.irl < 2)) SH2IntcSetIrl(SSH2, 2, 0x41);
}

void ScuSendHBlankIN(void) {
  SetInterrupt(HBLANK_IN);
   ScuTimer0Count();
   if (ScuRegs->T1MD & 0x1)
   {

     // if (ScuRegs->timer1_set == 1) {
        // ScuRegs->timer1_set = 0;
        ScuRegs->timer1_counter = ScuRegs->timer1_preset<<2;
      // }
   }
   ScuChekIntrruptDMA(2);
}

//////////////////////////////////////////////////////////////////////////////

void ScuSendTimer0(void) {
   SetInterrupt(TIMER_0);
   ScuChekIntrruptDMA(3);
}

//////////////////////////////////////////////////////////////////////////////

void ScuSendTimer1(void) {
   SetInterrupt(TIMER_1);
   ScuChekIntrruptDMA(4);
}

//////////////////////////////////////////////////////////////////////////////

void ScuSendDSPEnd(void) {
   SetInterrupt(DSP_END);
}

//////////////////////////////////////////////////////////////////////////////

void ScuSendSoundRequest(void) {
   SetInterrupt(SOUND_REQ);
   ScuChekIntrruptDMA(5);
}

//////////////////////////////////////////////////////////////////////////////

void ScuSendSystemManager(void) {
   SetInterrupt(SYS_MANAGER);
}

//////////////////////////////////////////////////////////////////////////////

void ScuSendPadInterrupt(void) {
   SetInterrupt(PAD_INT);
}

//////////////////////////////////////////////////////////////////////////////

void ScuSendLevel2DMAEnd(void) {
   SetInterrupt(LVL2_DMA);
}

//////////////////////////////////////////////////////////////////////////////

void ScuSendLevel1DMAEnd(void) {
   SetInterrupt(LVL1_DMA);
}

//////////////////////////////////////////////////////////////////////////////

void ScuSendLevel0DMAEnd(void) {
   SetInterrupt(LVL0_DMA);
}

//////////////////////////////////////////////////////////////////////////////

void ScuSendDMAIllegal(void) {
   SetInterrupt(DMA_ILL);
}

//////////////////////////////////////////////////////////////////////////////

void ScuSendDrawEnd(void) {
   SetInterrupt(SPRITE_END);
   ScuChekIntrruptDMA(6);
}

//////////////////////////////////////////////////////////////////////////////

void ScuSendExternalInterrupt00(void) {
   SetInterrupt(EXT_00);
}

//////////////////////////////////////////////////////////////////////////////

void ScuSendExternalInterrupt01(void) {
   SetInterrupt(EXT_01);
}

//////////////////////////////////////////////////////////////////////////////

void ScuSendExternalInterrupt02(void) {
   SetInterrupt(EXT_02);
}

//////////////////////////////////////////////////////////////////////////////

void ScuSendExternalInterrupt03(void) {
   SetInterrupt(EXT_03);
}

//////////////////////////////////////////////////////////////////////////////

void ScuSendExternalInterrupt04(void) {
   SetInterrupt(EXT_04);
}

//////////////////////////////////////////////////////////////////////////////

void ScuSendExternalInterrupt05(void) {
   SetInterrupt(EXT_05);
}

//////////////////////////////////////////////////////////////////////////////

void ScuSendExternalInterrupt06(void) {
   SetInterrupt(EXT_06);
}

//////////////////////////////////////////////////////////////////////////////

void ScuSendExternalInterrupt07(void) {
   SetInterrupt(EXT_07);
}

//////////////////////////////////////////////////////////////////////////////

void ScuSendExternalInterrupt08(void) {
   SetInterrupt(EXT_08);
}

//////////////////////////////////////////////////////////////////////////////

void ScuSendExternalInterrupt09(void) {
   SetInterrupt(EXT_09);
}

//////////////////////////////////////////////////////////////////////////////

void ScuSendExternalInterrupt10(void) {
   SetInterrupt(EXT_10);
}

//////////////////////////////////////////////////////////////////////////////

void ScuSendExternalInterrupt11(void) {
   SetInterrupt(EXT_11);
}

//////////////////////////////////////////////////////////////////////////////

void ScuSendExternalInterrupt12(void) {
   SetInterrupt(EXT_12);
}

//////////////////////////////////////////////////////////////////////////////

void ScuSendExternalInterrupt13(void) {
   SetInterrupt(EXT_13);
}

//////////////////////////////////////////////////////////////////////////////

void ScuSendExternalInterrupt14(void) {
   SetInterrupt(EXT_14);
}

//////////////////////////////////////////////////////////////////////////////

void ScuSendExternalInterrupt15(void) {
   SetInterrupt(EXT_15);
}

//////////////////////////////////////////////////////////////////////////////

int ScuSaveState(void ** stream)
{
   int offset;

   offset = MemStateWriteHeader(stream, "SCU ", 6);

   // Write registers and internal variables
   MemStateWrite((void *)ScuRegs, sizeof(Scu), 1, stream);

   // Write DSP area
   MemStateWrite((void *)ScuDsp, sizeof(scudspregs_struct), 1, stream);

   MemStateWrite(incFlg, sizeof(int), 4, stream);

   /* Version 6 : fin de DMA immediat deja realisee mais dont l'interruption
    * est encore differee (ScuDmaEndPending). Hors etat, un etat sauve dans
    * cette fenetre perdait l'interruption de fin de DMA : le jeu qui
    * l'attend (cas decrit au-dessus de ScuDmaImmediate) restait bloque. */
   MemStateWrite(ScuDmaImmediate, sizeof(u8), 4, stream);
   MemStateWrite(ScuDmaImmediateDelay, sizeof(s32), 4, stream);
   MemStateWrite(ScuDmaEndPending, sizeof(s32), 4, stream);


   return MemStateFinishHeader(stream, offset);
}

//////////////////////////////////////////////////////////////////////////////

int ScuLoadState(const void * stream, UNUSED int version, int size)
{
   // Read registers and internal variables
   ScuRegs->dma0.id = 1;
   ScuRegs->dma1.id = 2;
   ScuRegs->dma2.id = 3;
   ScuDmaEndReset();
   if (version == 4) {
      MemStateRead((void *)ScuRegs, sizeof(Scu)-sizeof(scudmainfo_struct)*3, 1, stream);
      MemStateRead((void *)(&ScuRegs->dma0), sizeof(scudmainfo_struct)-sizeof(u32), 1, stream);
      MemStateRead((void *)(&ScuRegs->dma1), sizeof(scudmainfo_struct)-sizeof(u32), 1, stream);
      MemStateRead((void *)(&ScuRegs->dma2), sizeof(scudmainfo_struct)-sizeof(u32), 1, stream);
      MemStateRead((void *)ScuDsp, sizeof(scudspregs_struct), 1, stream);
      MemStateRead(incFlg, sizeof(int), 4, stream);
      return size;
   }
   if (version < 3) {
     MemStateRead((void *)ScuRegs, sizeof(Scu)-sizeof(scudmainfo_struct)*3, 1, stream);
     ScuRegs->dma0.TransferNumber = 0;
     ScuRegs->dma1.TransferNumber = 0;
     ScuRegs->dma2.TransferNumber = 0;

     u32 ssize = sizeof(scudspregs_struct)
       - sizeof(ScuDsp->dsp_dma_instruction)
       - sizeof(ScuDsp->dsp_dma_wait)
       - sizeof(ScuDsp->dsp_dma_size)
       - sizeof(ScuDsp->WA0M)
       - sizeof(ScuDsp->RA0M)
       - sizeof(ScuDsp->dmy);

     MemStateRead((void *)ScuDsp, ssize, 1, stream);

     ScuDsp->dsp_dma_instruction = 0;
     ScuDsp->dsp_dma_wait = 0;
     ScuDsp->dsp_dma_size = 0;
     ScuDsp->WA0M = 0;
     ScuDsp->RA0M = 0;
   }
   else if (version == 3) {

     MemStateRead((void *)ScuRegs, sizeof(Scu), 1, stream);

     u32 ssize = sizeof(scudspregs_struct)
       - sizeof(ScuDsp->dsp_dma_instruction)
       - sizeof(ScuDsp->dsp_dma_wait)
       - sizeof(ScuDsp->dsp_dma_size)
       - sizeof(ScuDsp->WA0M)
       - sizeof(ScuDsp->RA0M)
       - sizeof(ScuDsp->dmy);

     MemStateRead((void *)ScuDsp, ssize, 1, stream);
     ScuDsp->dsp_dma_instruction = 0;
     ScuDsp->dsp_dma_wait = 0;
     ScuDsp->dsp_dma_size = 0;
     ScuDsp->WA0M = 0;
     ScuDsp->RA0M = 0;

   }
   else {
     MemStateRead((void *)ScuRegs, sizeof(Scu), 1, stream);
     MemStateRead((void *)ScuDsp, sizeof(scudspregs_struct), 1, stream);
   }


   if (version >= 2) {
     MemStateRead(incFlg, sizeof(int), 4, stream);
   }

   if (version >= 6) {
     MemStateRead(ScuDmaImmediate, sizeof(u8), 4, stream);
     MemStateRead(ScuDmaImmediateDelay, sizeof(s32), 4, stream);
     MemStateRead(ScuDmaEndPending, sizeof(s32), 4, stream);
     ScuDmaEndPendingUpdate();
   }
   return size;
}

//////////////////////////////////////////////////////////////////////////////

/* Appele par YabLoadStateStream() apres le chargement de TOUS les blocs.
 *
 * currentInterrupt (source verrouillee presentee au maitre), needEvaluate,
 * accessCPUBus et accessVdp1Ram sont des statiques hors de l'etat : ils
 * gardaient les valeurs de la session precedente. Un verrou residuel
 * masquait toutes les sources de priorite inferieure (ScuTestInterruptMask
 * sort sur "currentInterrupt <= i") et les demandes en attente dans
 * ITEdge n'etaient plus presentees au SH-2, dont l'etat d'interruption a ete
 * remis a zero par SH2LoadState(). Les blocages du CPU (A-Bus) et du VDP1
 * dus aux DMA SCU en cours sont recalcules a partir des DMA charges. */
void ScuPostLoadState(void)
{
   if (ScuRegs == NULL)
      return;

   currentInterrupt = 0xFF;
   needEvaluate = 1;

   /* Etats sauves avant la correction de AIACK : la valeur ecrite y etait
      stockee entiere. Seul le bit 0 existe (ST-097-R5, figure 3.23). */
   ScuRegs->AIACK &= 0x1;

   accessCPUBus = 0;
   accessVdp1Ram = 0;
   setupBusConcurrency(&ScuRegs->dma0);
   setupBusConcurrency(&ScuRegs->dma1);
   setupBusConcurrency(&ScuRegs->dma2);
   setupVdp1Concurrency(&ScuRegs->dma0);
   setupVdp1Concurrency(&ScuRegs->dma1);
   setupVdp1Concurrency(&ScuRegs->dma2);
   if (accessVdp1Ram == 0)
      Vdp1ClearDMAConcurrency();

   ScuTestAllInterrupt();
}

//////////////////////////////////////////////////////////////////////////////
