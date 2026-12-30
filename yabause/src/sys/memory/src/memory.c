/*  Copyright 2005 Guillaume Duhamel
    Copyright 2005-2006 Theo Berkau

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

/*! \file memory.c
    \brief Memory access functions.
*/

#ifdef PSP  // see FIXME in T1MemoryInit()
# include <stdint.h>
#endif
#include <stdio.h>
#include <stdlib.h>
#include <sys/stat.h>
#include <ctype.h>
#include <string.h>
#include <time.h>

#include "memory.h"
#include "cs0.h"
#include "cs1.h"
#include "cs2.h"
#include "debug.h"
#include "error.h"
#include "sh2core.h"
#include "scsp.h"
#include "scu.h"
#include "smpc.h"
#include "vdp1.h"
#include "vdp2.h"
#include "yabause.h"
#include "yui.h"
#include "movie.h"
#include "bios.h"
#include "peripheral.h"
#include "pclub.h"
#include "stv.h"
#include "sci.h"

//#ifdef HAVE_LIBGL
//#define USE_OPENGL
//#endif

#ifdef USE_OPENGL
#include "ygl.h"
#endif


//////////////////////////////////////////////////////////////////////////////

u8** MemoryBuffer[0x1000];

writebytefunc WriteByteList[0x1000];
writewordfunc WriteWordList[0x1000];
writelongfunc WriteLongList[0x1000];

readbytefunc ReadByteList[0x1000];
readwordfunc ReadWordList[0x1000];
readlongfunc ReadLongList[0x1000];

readbytefunc CacheReadByteList[0x1000];
readwordfunc CacheReadWordList[0x1000];
readlongfunc CacheReadLongList[0x1000];
writebytefunc CacheWriteByteList[0x1000];
writewordfunc CacheWriteWordList[0x1000];
writelongfunc CacheWriteLongList[0x1000];

/* Raccourcis en ligne des deux fonctions de sh2core.c appelees a chaque
 * acces SH-2 (fetch compris) :
 *   - SH2UpdateABusAccess() ne fait rien si l'etat d'acces au bus CPU ne
 *     change pas, ce qui est le cas de presque tous les acces ;
 *   - SH2DMABusPenalty() ne fait rien hors du SH-2 maitre ou quand le DMAC
 *     est arrete (DMAOR : DME = 1, NMIF = AE = 0 requis).
 * Le test est fait ici, avant l'appel : meme resultat, sans l'appel de
 * fonction hors module dans le cas courant. */
static INLINE void SH2ABusAccessFast(SH2_struct *context, int on) {
  if (context->isAccessingCPUBUS != on) SH2UpdateABusAccess(context, on);
}

static INLINE void SH2DMABusPenaltyFast(SH2_struct *context) {
  if ((context == MSH2) && ((context->onchip.DMAOR & 0x07) == 0x01))
    SH2DMABusPenalty(context);
}

#define EXTENDED_BACKUP_SIZE 0x00800000
#define EXTENDED_BACKUP_ADDR 0x08000000

u32 backup_file_addr = EXTENDED_BACKUP_ADDR;
u32 backup_file_size = EXTENDED_BACKUP_SIZE;
/* Copie du chemin (strdup) : on gardait le pointeur de l'appelant. */
static char *bupfilename = NULL;
/* 1 : le fichier existe mais n'a pas pu etre lu. On ne le remplace jamais
 * par une memoire formatee (voir BackupLoadFile()). */
static int bupSaveDisabled = 0;
/* Trames restant avant l'ecriture differee (BackupAutoFlush()). */
static int bupFlushDelay = 0;
/* Contenu different du fichier (memoire recuperee du .bak ou formatee au
 * demarrage, ecriture pas encore enregistree). */
static int bupDirty = 0;

/* Mis a 1 par les fonctions BUP de haut niveau (bios.c) pendant qu'elles
 * ecrivent dans la RAM de sauvegarde avec un contexte SH-2. */
u8 BupHleAccess = 0;

/* Mode "extended backup" : SRAM de 32 Ko presentee en 00180000H, voir
 * BupShadowMemoryReadByte(). NULL en mode standard. */
static u8 *BupShadowRam = NULL;
#define BUP_SHADOW_SIZE 0x8000

u8 *HighWram;
u8 *LowWram;
u8 *BiosRom;
u8 *BupRam;

u8* VoidMem = NULL;

/* This flag is set to 1 on every write to backup RAM.  Ports can freely
 * check or clear this flag to determine when backup RAM has been written,
 * e.g. for implementing autosave of backup RAM. */
u8 BupRamWritten;

#if defined(_WINDOWS)

#include <windows.h>
HANDLE hFMWrite = INVALID_HANDLE_VALUE;
HANDLE hFile = INVALID_HANDLE_VALUE;
void * YabMemMap(char * filename, u32 size ) {

  struct stat sb;
  off_t len;
  char *p;
  int fd;

  hFile = CreateFileA(
    filename,
    GENERIC_READ|GENERIC_WRITE,
    0,
    0,
    OPEN_EXISTING,
    FILE_ATTRIBUTE_NORMAL,
    0);
  if (INVALID_HANDLE_VALUE == hFile) {
    DWORD errorMessageID = GetLastError();
    LPSTR messageBuffer = NULL;
    size_t size = FormatMessageA(FORMAT_MESSAGE_ALLOCATE_BUFFER | FORMAT_MESSAGE_FROM_SYSTEM | FORMAT_MESSAGE_IGNORE_INSERTS,
      NULL, errorMessageID, MAKELANGID(LANG_NEUTRAL, SUBLANG_DEFAULT), (LPSTR)&messageBuffer, 0, NULL);
    LOG(messageBuffer);
    return NULL;
  }

  hFMWrite = CreateFileMapping(
    hFile,
    NULL,
    PAGE_READWRITE,
    0,
    size,
    "BACKUP");
  if (hFMWrite == INVALID_HANDLE_VALUE)
    return NULL;

  return MapViewOfFile(hFMWrite, FILE_MAP_ALL_ACCESS, 0, 0, size);
}

void YabFreeMap(void * p) {
  UnmapViewOfFile(p);
  CloseHandle(hFMWrite);
  CloseHandle(hFile);
  hFMWrite = NULL;
}

#elif defined(__GNUC__)

#include <stdio.h>
#include <sys/types.h>
#include <sys/stat.h>
#include <fcntl.h>
#include <unistd.h>
#include <sys/mman.h>

static u32 mmapsize = 0;

void * YabMemMap(char * filename, u32 size ) {

  struct stat sb;
  off_t len;
  char *p;
  int fd;

  fd = open(filename, O_RDONLY);
  if (fd ==-1) {
    perror("open");
    return NULL;
   }

  if (fstat(fd, &sb) ==-1) {
    perror("fstat");
    return NULL;
  }

  if (!S_ISREG(sb.st_mode)) {
    fprintf(stderr, "%s is not a file\n", filename);
    return NULL;
  }

  p = (char*)mmap(0, sb.st_size, PROT_READ| PROT_WRITE, MAP_SHARED, fd, 0);
  if (p == MAP_FAILED) {
    perror("mmap");
    return NULL;
  }

  if (close(fd) == -1) {
    perror("close");
    return NULL;
  }

  mmapsize = sb.st_size;
  return p;
}

void YabFreeMap(void * p) {
  munmap(p, mmapsize);
}


#else
void * YabMemMap(char * filename) {
  return NULL;
}
#endif


//////////////////////////////////////////////////////////////////////////////

u8 * T1MemoryInit(u32 size)
{
#ifdef PSP  // FIXME: could be ported to all arches, but requires stdint.h
            //        for uintptr_t
   u8 * base;
   u8 * mem;

   if ((base = calloc((size * sizeof(u8)) + sizeof(u8 *) + 64, 1)) == NULL)
      return NULL;

   mem = base + sizeof(u8 *);
   mem = mem + (64 - ((uintptr_t) mem & 63));
   *(u8 **)(mem - sizeof(u8 *)) = base; // Save base pointer below memory block

   return mem;
#else
   return (u8*)calloc(size, sizeof(u8));
#endif
}

//////////////////////////////////////////////////////////////////////////////

void T1MemoryDeInit(u8 * mem)
{
#ifdef PSP
   if (mem)
      free(*(u8 **)(mem - sizeof(u8 *)));
#else
   free(mem);
#endif
}

//////////////////////////////////////////////////////////////////////////////

T3Memory * T3MemoryInit(u32 size)
{
   T3Memory * mem;

   if ((mem = (T3Memory *) calloc(1, sizeof(T3Memory))) == NULL)
      return NULL;

   if ((mem->base_mem = (u8 *) calloc(size, sizeof(u8))) == NULL)
   {
      free(mem);
      return NULL;
   }

   mem->mem = mem->base_mem + size;

   return mem;
}

//////////////////////////////////////////////////////////////////////////////

void T3MemoryDeInit(T3Memory * mem)
{
   free(mem->base_mem);
   free(mem);
}

//////////////////////////////////////////////////////////////////////////////

static u8 FASTCALL UnhandledMemoryReadByte(SH2_struct *context, UNUSED u8* memory, USED_IF_DEBUG u32 addr)
{
   LOG("Unhandled byte read %08X\n", (unsigned int)addr);
   return 0;
}

//////////////////////////////////////////////////////////////////////////////

static u16 FASTCALL UnhandledMemoryReadWord(SH2_struct *context, UNUSED u8* memory, USED_IF_DEBUG u32 addr)
{
   LOG("Unhandled word read %08X\n", (unsigned int)addr);
   return 0;
}

//////////////////////////////////////////////////////////////////////////////

static u32 FASTCALL UnhandledMemoryReadLong(SH2_struct *context, UNUSED u8* memory, USED_IF_DEBUG u32 addr)
{
   LOG("Unhandled long read %08X\n", (unsigned int)addr);
   return 0;
}

//////////////////////////////////////////////////////////////////////////////

static void FASTCALL UnhandledMemoryWriteByte(SH2_struct *context, UNUSED u8* memory, USED_IF_DEBUG u32 addr, UNUSED u8 val)
{
   LOG("Unhandled byte write %08X\n", (unsigned int)addr);
}

//////////////////////////////////////////////////////////////////////////////

static void FASTCALL UnhandledMemoryWriteWord(SH2_struct *context, UNUSED u8* memory, USED_IF_DEBUG u32 addr, UNUSED u16 val)
{
   LOG("Unhandled word write %08X\n", (unsigned int)addr);
}

//////////////////////////////////////////////////////////////////////////////

static void FASTCALL UnhandledMemoryWriteLong(SH2_struct *context, UNUSED u8* memory, USED_IF_DEBUG u32 addr, UNUSED u32 val)
{
   LOG("Unhandled long write %08X\n", (unsigned int)addr);
}

//////////////////////////////////////////////////////////////////////////////

/* Modele de temps des acces du SH-2 (voir SH2ExtBusCost() plus bas).
   KRONOS_NO_BUS_COST retablit l'ancien comportement sans recompiler. */
static int sh2BusCostOn = -1;
/* Jeux de SH2LegacyFetchDBList (utils/src/db.c) : ancien temps d'acces
   complet, fetch ET acces au bus (SH2SetLegacyFetchTiming()). Ces jeux
   avaient ete ramenes a l'ancien cout du fetch parce que leur course entre
   maitre et esclave suppose que l'esclave n'est pas freine par rapport au
   maitre ; le modele des acces (ecritures Work RAM-H a 2 cycles + 2 cycles
   d'occupation, registres SCU, B-Bus), ajoute ensuite pour Photo Genic,
   freinait a nouveau l'esclave et les recassait.

   Ishin no Arashi (T-7645G) et Yuukyuu Gensoukyoku Ensemble (T-27808G) :
   la commande d'initialisation 08H de l'esclave ecrit ses tables (3072
   ecritures d'un octet, 060EF138-060EFD37) par-dessus la file de travaux
   qui commence en 060EF538. Avec le cout des ecritures, l'esclave arrivait
   en 060EF550 deux lignes apres que le maitre y a mis la fin de trame
   (2CH) et l'ecrasait : la file etait relue comme une nouvelle commande
   08H, la liste VDP1 n'etait plus construite, ecran noir (BIOS emule et
   BIOS reel). Le jeu marchait avec Kronos 2.8.0 et marche avec
   KRONOS_NO_BUS_COST=1. */
static int SH2LegacyBusTiming = 0;
static INLINE int SH2BusCostEnabled(void)
{
   if (sh2BusCostOn < 0) sh2BusCostOn = (getenv("KRONOS_NO_BUS_COST") == NULL);
   return sh2BusCostOn && !SH2LegacyBusTiming;
}

/* Ecriture du SH-2 en Work RAM-H (SDRAM, CS3, bus de 32 bits).
 *
 * Le cache du SH-2 est en ecriture immediate (SH7604 Hardware Manual 8.4.2) :
 * chaque ecriture, en zone cache ou non, part sur le bus externe. Kronos ne
 * facturait que +2 a chaque changement de rangee de 1 Ko, donc presque rien
 * pour les empilements d'un gestionnaire d'interruption ou d'un prologue de
 * fonction (le chemin du maitre de Photo Genic entre V-Blank OUT et sa
 * lecture de VCNT compte 143 ecritures pour 1008 instructions).
 *
 * Les manuels disponibles ne donnent pas le nombre d'attentes de la SDRAM
 * du Saturn. Modele de Mednafen (ss/sh7095.inc) :
 *  - BSC_BusWrite, CS3 : l'ecriture occupe le bus 2 cycles a partir du
 *    moment ou la SDRAM est libre, et la SDRAM reste occupee 2 cycles de
 *    plus (sdram_finish_time) ;
 *  - MemWrite (MA_until = write_finish_timestamp + 1) : le CPU ne s'arrete
 *    pas pour sa propre ecriture ; il n'attend que si un nouvel acces
 *    d'ecriture arrive avant la fin de la precedente.
 * Ecritures en rafale (empilements) : environ 4 cycles chacune, comme
 * avant ; ecriture isolee : aucun arret du CPU.
 *
 * Avant, les 2 cycles de chaque ecriture etaient factures au CPU, meme
 * isolee. Photo Genic (T-1524G) : la commande 08H de l'esclave vide 2 Ko
 * (06013A48 : 2 mov.l, dt, bf/s, add) avant d'ecrire ses tables par-dessus
 * la file maitre->esclave (060EF440). Ses deux ecritures coutaient 7 cycles
 * par tour (environ 11 par tour de boucle, 8 avec ce modele) : l'esclave
 * arrivait en 060EF458 environ 500 cycles apres que le maitre y a mis la
 * fin de trame (2CH), la file etait
 * ecrasee et l'esclave attendait un signal qui ne venait plus (ecran noir
 * apres le logo du BIOS, BIOS reel et BIOS emule). Avec KRONOS_NO_BUS_COST=1
 * l'esclave gagnait de ~600 cycles.
 *
 * Suivi par CPU, comme le BSC de chaque SH-2 dans Mednafen. Les lectures
 * ne sont pas retardees par une ecriture en cours (non modelise). */
static u32 SH2HwramWriteDone[2];   /* fin de la derniere ecriture sur le bus */
static u32 SH2HwramSdramFree[2];   /* fin d'occupation de la SDRAM */

static INLINE void SH2HwramWriteCost(SH2_struct *context, u32 rowChanged)
{
   if (!SH2BusCostEnabled()) {
      if (rowChanged) context->cycles += 2;   /* ancien modele */
      return;
   }
   {
      const int i = (context == SSH2) ? 1 : 0;
      u32 start;
      s32 wait;
      /* le compteur repart de 0 a chaque trame : une echeance plus
         lointaine que la plus longue attente possible vient de la trame
         precedente et est ignoree */
      wait = (s32)(SH2HwramWriteDone[i] + 1 - context->cycles);
      if ((wait > 0) && (wait <= 4))
         context->cycles += (u32)wait;            /* MA_until */
      start = context->cycles;
      wait = (s32)(SH2HwramSdramFree[i] - start);
      if ((wait > 0) && (wait <= 4))
         start += (u32)wait;                      /* SDRAM encore occupee */
      SH2HwramWriteDone[i] = start + 2;
      SH2HwramSdramFree[i] = start + 4;
   }
}

static u32 lastHWRamBankCol = 0;

/* Compteurs d'acces aux Work RAM : voir memory.h. */
static volatile int memAccEnabled = 0;
static u32 memAccCount[2][3][2][256];

static INLINE void MemAccNote(int ram, SH2_struct *context, int rw, u32 addr)
{
   if (memAccEnabled)
   {
      const int src = (context == NULL) ? 2 : (context->isslave ? 1 : 0);
      memAccCount[ram][src][rw][(addr >> 12) & 0xFF]++;
   }
}

void MemDebugAccessEnable(int enable) { memAccEnabled = enable ? 1 : 0; }
int  MemDebugAccessEnabled(void) { return memAccEnabled; }
void MemDebugAccessReset(void) { memset(memAccCount, 0, sizeof(memAccCount)); }
int  MemDebugAccessGet(int ram, u32 *out)
{
   int s, r, b;
   if (out == NULL || ram < 0 || ram > 1) return 0;
   for (s = 0; s < 3; s++)
      for (r = 0; r < 2; r++)
         for (b = 0; b < 256; b++)
            out[(s * 2 + r) * 256 + b] = memAccCount[ram][s][r][b];
   return 3 * 2 * 256;
}

static u8 FASTCALL HighWramMemoryReadByte(SH2_struct *context, u8* mem, u32 addr)
{
  MemAccNote(0, context, 0, addr);
  int rowBank = ((addr>>10)&0x3FF);
  if (rowBank != lastHWRamBankCol) {
   lastHWRamBankCol = rowBank;
   if ((context) && (!context->cacheOn)) context->cycles += 2;
  }
  return T2ReadByte(mem, addr & 0xFFFFF);
}

//////////////////////////////////////////////////////////////////////////////

static u16 FASTCALL HighWramMemoryReadWord(SH2_struct *context, u8* mem, u32 addr)
{
  MemAccNote(0, context, 0, addr);
    int rowBank = ((addr>>10)&0x3FF);
    if (rowBank != lastHWRamBankCol) {
     lastHWRamBankCol = rowBank;
     if ((context) && (!context->cacheOn)) context->cycles += 2;
    }
   return T2ReadWord(mem, addr & 0xFFFFF);
}

//////////////////////////////////////////////////////////////////////////////

static u32 FASTCALL HighWramMemoryReadLong(SH2_struct *context, u8* mem, u32 addr)
{
  MemAccNote(0, context, 0, addr);
  int rowBank = ((addr>>10)&0x3FF);
  if (rowBank != lastHWRamBankCol) {
   lastHWRamBankCol = rowBank;
   if ((context) && (!context->cacheOn)) context->cycles += 2;
  }
   return T2ReadLong(mem, addr & 0xFFFFF);
}

//////////////////////////////////////////////////////////////////////////////

static void FASTCALL HighWramMemoryWriteByte(SH2_struct *context, u8* mem, u32 addr, u8 val)
{
  MemAccNote(0, context, 1, addr);
  const int rowBank = ((addr>>10)&0x3FF);
  const u32 rowChanged = (rowBank != (int)lastHWRamBankCol);
  lastHWRamBankCol = rowBank;
  if (context) SH2HwramWriteCost(context, rowChanged);
   T2WriteByte(mem, addr & 0xFFFFF, val);
}

//////////////////////////////////////////////////////////////////////////////

static void FASTCALL HighWramMemoryWriteWord(SH2_struct *context, u8* mem, u32 addr, u16 val)
{
  MemAccNote(0, context, 1, addr);
  const int rowBank = ((addr>>10)&0x3FF);
  const u32 rowChanged = (rowBank != (int)lastHWRamBankCol);
  lastHWRamBankCol = rowBank;
  if (context) SH2HwramWriteCost(context, rowChanged);
   T2WriteWord(mem, addr & 0xFFFFF, val);
}

//////////////////////////////////////////////////////////////////////////////

static void FASTCALL HighWramMemoryWriteLong(SH2_struct *context, u8* mem, u32 addr, u32 val)
{
  MemAccNote(0, context, 1, addr);
  const int rowBank = ((addr>>10)&0x3FF);
  const u32 rowChanged = (rowBank != (int)lastHWRamBankCol);
  lastHWRamBankCol = rowBank;
  if (context) SH2HwramWriteCost(context, rowChanged);
   T2WriteLong(mem, addr & 0xFFFFF, val);
}

//////////////////////////////////////////////////////////////////////////////

static u32 lastLWRamBankCol = 0;

/* Ecriture SH-2 en Work RAM-L (DRAM 1 Mo, ST-210 No.05).
 *
 * La Work RAM-L est sur l'aire CS0 du SH-2, bus de 16 bits (la taille de
 * bus de l'aire 0 est fixee par les broches de mode, SH7604 Hardware
 * Manual 7.2.2, note de BCR2) : un mot long y fait deux acces de bus, un
 * octet ou un mot un seul (7.3.1, figure 7.3). Un acces a l'espace
 * ordinaire dure 2 cycles sans attente (7.4.1, p.151) ; avec WCR = 5555H
 * (valeur du BIOS, reprise par YabauseStartSlave() en BIOS emule), W01/W00
 * = 01 ajoutent une attente et autorisent l'entree WAIT externe (7.2.3,
 * p.140) : 3 cycles au minimum par acces, plus les attentes que le materiel
 * Saturn insere pour cette DRAM, non documentees. Valeur retenue, celle de
 * Mednafen (ss/ss.cpp, BusRW_DB_CS0, aire 00200000-003FFFFF : 7 cycles par
 * acces, en lecture comme en ecriture).
 * Le BSC a un tampon d'ecriture d'un niveau (7.11.2, p.211) : le CPU
 * continue sans attendre la fin de l'ecriture externe, mais l'ecriture
 * suivante attend que le bus soit libre.
 *
 * Kronos ne facturait que +4 cycles a chaque changement de rangee de 2 Ko,
 * soit presque rien pour une suite d'ecritures. Die Hard Trilogy efface la
 * Work RAM-L au demarrage (06046CCC-06046CD4 : MOV.L R2,@R3 ; ADD #4,R3 ;
 * ADD #1,R1 ; CMP/GT R7,R1 ; BF, 3F800H mots longs) : 7 cycles par tour
 * dans Kronos, 1070 lignes en PAL, au lieu d'environ 14 (deux acces de 7
 * cycles, le bus limite la boucle). Le programme principal enchaine
 * aussitot son INTBACK de statut puis la routine SSHOFF - temporisation -
 * SSHON (06054526-06054558). Trop tot, celle-ci chevauchait en PAL le
 * debut du dessin VDP1 de la ligne 0, dont le gestionnaire de fin de
 * dessin confie une tache a l'esclave pas encore relance : le maitre
 * attendait indefiniment (ecran de licence SEGA, version europeenne).
 *
 * Les lectures ne changent pas : elles passent par le modele du cache non
 * emule (SH2UnemulatedCacheDataRead) ou par le changement de rangee
 * ci-dessous. */
#define SH2_LWRAM_ACCESS_CYCLES 7
static u32 SH2LwramBusFree[2];
static INLINE void SH2LwramWriteCost(SH2_struct *context, int units)
{
  const int i = (context == SSH2) ? 1 : 0;
  u32 start = context->cycles;
  const s32 wait = (s32)(SH2LwramBusFree[i] - start);
  /* Le compteur de cycles repart de 0 a chaque trame : une fin d'ecriture
     plus lointaine que deux acces appartient a la trame precedente. */
  if ((wait > 0) && (wait <= 2 * SH2_LWRAM_ACCESS_CYCLES))
    start += (u32)wait;
  context->cycles = start;
  SH2LwramBusFree[i] = start + (u32)(units * SH2_LWRAM_ACCESS_CYCLES);
}

static u8 FASTCALL LowWramMemoryReadByte(SH2_struct *context, UNUSED u8* memory, u32 addr)
{
  MemAccNote(1, context, 0, addr);
    int rowBank = ((addr>>11)&0x1FF);
    if (rowBank != lastLWRamBankCol) {
     lastLWRamBankCol = rowBank;
     if ((context) && (!context->cacheOn)) context->cycles += 4;
    }
   return T2ReadByte(memory, addr & 0xFFFFF);
}

//////////////////////////////////////////////////////////////////////////////

static u16 FASTCALL LowWramMemoryReadWord(SH2_struct *context, UNUSED u8* memory, u32 addr)
{
  MemAccNote(1, context, 0, addr);
  int rowBank = ((addr>>11)&0x1FF);
  if (rowBank != lastLWRamBankCol) {
   lastLWRamBankCol = rowBank;
   if ((context) && (!context->cacheOn)) context->cycles += 4;
  }
   return T2ReadWord(memory, addr & 0xFFFFF);
}

//////////////////////////////////////////////////////////////////////////////

static u32 FASTCALL LowWramMemoryReadLong(SH2_struct *context, UNUSED u8* memory, u32 addr)
{
  MemAccNote(1, context, 0, addr);
  int rowBank = ((addr>>11)&0x1FF);
  if (rowBank != lastLWRamBankCol) {
   lastLWRamBankCol = rowBank;
   if ((context) && (!context->cacheOn)) context->cycles += 4;
  }
   return T2ReadLong(memory, addr & 0xFFFFF);
}

//////////////////////////////////////////////////////////////////////////////

static void FASTCALL LowWramMemoryWriteByte(SH2_struct *context, UNUSED u8* memory, u32 addr, u8 val)
{
  MemAccNote(1, context, 1, addr);
  lastLWRamBankCol = ((addr>>11)&0x1FF);
  if (context) SH2LwramWriteCost(context, 1);
   T2WriteByte(memory, addr & 0xFFFFF, val);
}

//////////////////////////////////////////////////////////////////////////////

static void FASTCALL LowWramMemoryWriteWord(SH2_struct *context, UNUSED u8* memory, u32 addr, u16 val)
{
  MemAccNote(1, context, 1, addr);
  lastLWRamBankCol = ((addr>>11)&0x1FF);
  if (context) SH2LwramWriteCost(context, 1);
   T2WriteWord(memory, addr & 0xFFFFF, val);
}

//////////////////////////////////////////////////////////////////////////////

static void FASTCALL LowWramMemoryWriteLong(SH2_struct *context, UNUSED u8* memory, u32 addr, u32 val)
{
  MemAccNote(1, context, 1, addr);
  lastLWRamBankCol = ((addr>>11)&0x1FF);
  if (context) SH2LwramWriteCost(context, 2);
   T2WriteLong(memory, addr & 0xFFFFF, val);
}

//////////////////////////////////////////////////////////////////////////////

static u8 FASTCALL BiosRomMemoryReadByte(SH2_struct *context, UNUSED u8* memory,  u32 addr)
{
   return T2ReadByte(memory, addr & 0x7FFFF);
}

//////////////////////////////////////////////////////////////////////////////

static u16 FASTCALL BiosRomMemoryReadWord(SH2_struct *context, u8* memory, u32 addr)
{
   return T2ReadWord(memory, addr & 0x7FFFF);
}

//////////////////////////////////////////////////////////////////////////////

static u32 FASTCALL BiosRomMemoryReadLong(SH2_struct *context, u8* memory, u32 addr)
{
   return T2ReadLong(memory, addr & 0x7FFFF);
}

//////////////////////////////////////////////////////////////////////////////

static void FASTCALL BiosRomMemoryWriteByte(SH2_struct *context, UNUSED u8* memory,UNUSED u32 addr, UNUSED u8 val)
{
   // read-only
}

//////////////////////////////////////////////////////////////////////////////

static void FASTCALL BiosRomMemoryWriteWord(SH2_struct *context, UNUSED u8* memory,UNUSED u32 addr, UNUSED u16 val)
{
   // read-only
}

//////////////////////////////////////////////////////////////////////////////

static void FASTCALL BiosRomMemoryWriteLong(SH2_struct *context, UNUSED u8* memory,UNUSED u32 addr, UNUSED u32 val)
{
   // read-only
}

//////////////////////////////////////////////////////////////////////////////

static u8 FASTCALL BupRamMemoryReadByte(SH2_struct *context, UNUSED u8* memory, u32 addr)
{
#if 0
  // maped memory is better
  if (BupRam == NULL) {
    if ((addr&0x0FFFFFFF) >= tweak_backup_file_addr) {
      addr = (addr & 0x0FFFFFFF) - tweak_backup_file_addr;
      if (addr >= tweak_backup_file_size) {
        return 0;
      }
    }
    else {
      addr = (addr & 0xFFFF);
    }
    fseek(pbackup, addr, 0);
    return fgetc(pbackup);
  }
#endif
  addr = addr & ((backup_file_size<<1) - 1);
  if (addr & 0x1) {
    return T1ReadByte(memory, addr>>1);
  }
  return 0xFF;
}

//////////////////////////////////////////////////////////////////////////////

/* RAM de sauvegarde interne (ST-097 SCU User's Manual, 1.2 Fig. 1.3 :
 * "Backup-RAM Region 64 Kbyte", 00180000H-0018FFFFH, sur le CPU-Bus).
 *
 * Cablage (Sega Service Manual Saturn PAL 01301, schema Main C.B 4/6) :
 * IC8 = SRAM uPD43257B 32K x 8 ; ses broches A0-A14 vont sur ECA1-ECA15 et
 * I/O1-I/O8 sur ECD0-ECD7. Les tampons 74LS245 IC30/IC29 relient CA1-CA16 a
 * ECA1-ECA16 et IC27 CD0-CD7 a ECD0-ECD7, sans permutation. Donc :
 *  - l'octet de RAM n = (adresse >> 1) & 0x7FFF (A0 du CPU non decode) :
 *    32 Ko de SRAM occupent les 64 Ko de la region ;
 *  - la donnee est sur D7-D0 du bus, c'est-a-dire l'octet d'adresse IMPAIRE
 *    (SH-2 big-endian : sur un acces 16 bits a l'adresse paire A, D15-D8 est
 *    l'octet A et D7-D0 l'octet A+1) ;
 *  - D15-D8 (ECD8-ECD15) n'est relie a rien et est tire a VCC par le reseau
 *    de resistances RA2 (10 k x 8) : il se lit 0xFF ; ECD0-ECD7 ont aussi
 *    leurs resistances de rappel (RA1). Un octet pair se lit donc 0xFF.
 *
 * Le code placait la donnee sur D15-D8 en lecture 16/32 bits et ecrivait
 * l'octet fort de la valeur, soit l'inverse. Un acces 32 bits est fait de
 * deux cycles 16 bits : l'octet de A+1 sur D23-D16, celui de A+3 sur D7-D0. */
static u16 FASTCALL BupRamMemoryReadWord(SH2_struct *context, UNUSED u8* memory, USED_IF_DEBUG u32 addr)
{
   // LOG("bup\t: BackupRam read word - %08X\n", addr);
   return (u16)(0xFF00 | BupRamMemoryReadByte(context, memory, (addr & ~0x1) | 0x1));
}

//////////////////////////////////////////////////////////////////////////////

static u32 FASTCALL BupRamMemoryReadLong(SH2_struct *context, UNUSED u8* memory, USED_IF_DEBUG u32 addr)
{
   // LOG("bup\t: BackupRam read long - %08X\n", addr);
   addr &= ~0x3;
   return 0xFF00FF00 |
          ((u32)BupRamMemoryReadByte(context, memory, addr | 0x1) << 16) |
           (u32)BupRamMemoryReadByte(context, memory, addr | 0x3);
}

//////////////////////////////////////////////////////////////////////////////
static void FASTCALL BupRamMemoryWriteByte(SH2_struct *context, UNUSED u8* memory, u32 addr, u8 val)
{
#if 0
  // maped memory is better
  if (BupRam == NULL) {
    if ((addr & 0x0FFFFFFF) >= tweak_backup_file_addr) {
      addr = ((addr & 0x0FFFFFFF) - tweak_backup_file_addr)|0x01;
    }else {
      addr = (addr & 0xFFFF) | 0x1;
    }
    fseek(pbackup, addr, 0);
    fputc(val, pbackup);
    fflush(pbackup);
  }
  else {
    T1WriteByte(BupRam, (addr & 0xFFFF) | 0x1, val);
    BupRamWritten = 1;
  }
#endif
  /* Mode "extended backup" : la RAM de sauvegarde est placee en 08000000H,
   * une zone qui n'existe pas sur Saturn (ST-097 Fig. 1.3 : rien entre
   * 07FFFFFFH, fin des miroirs de la Work RAM-H, et la zone suivante). Aucun
   * programme Saturn n'y ecrit volontairement : seules les fonctions BUP de
   * haut niveau (bios.c, BupHleAccess = 1) et les acces sans contexte CPU
   * (DMAMappedMemory*, utilises par ces memes fonctions) y ont acces.
   * Une ecriture CPU ou DMA SH-2 egaree d'un jeu (pointeur hors de la
   * Work RAM-H, adresse 08xxxxxx/18xxxxxx/28xxxxxx qui tombent toutes sur
   * cette page) se perdait dans le vide sur la console mais ecrasait ici la
   * memoire de sauvegarde, puis le fichier a l'ecriture suivante : en-tete
   * detruit, memoire "non formatee", sauvegardes perdues. Ces ecritures
   * sont maintenant ignorees et signalees. */
  if ((context != NULL) && (BupHleAccess == 0) && (backup_file_addr == EXTENDED_BACKUP_ADDR)) {
    static int reported = 0;
    if (reported < 16) {
      reported++;
      YuiMsg("Backup RAM: stray %s write %08X = %02X at PC %08X ignored (extended backup area)\n",
             (context->isslave ? "SSH2" : "MSH2"), (unsigned int)addr, val, (unsigned int)context->regs.PC);
    }
    return;
  }
  addr = addr & ((backup_file_size<<1) - 1);
  if (addr & 0x1) {
    T1WriteByte(memory, addr>>1, val);
    /* Le drapeau documente plus haut n'etait plus jamais leve (l'affectation
     * etait restee dans le bloc #if 0) : un portage qui s'en sert pour la
     * sauvegarde automatique ne voyait aucune ecriture. */
    BupRamWritten = 1;
  }
}

//////////////////////////////////////////////////////////////////////////////

static void FASTCALL BupRamMemoryWriteWord(SH2_struct *context, UNUSED u8* memory, USED_IF_DEBUG u32 addr, UNUSED u16 val)
{
   // LOG("bup\t: BackupRam write word - %08X %x\n", addr, val);
   BupRamMemoryWriteByte(context, memory, (addr & ~0x1) | 0x1, val & 0xFF);
}

//////////////////////////////////////////////////////////////////////////////

static void FASTCALL BupRamMemoryWriteLong(SH2_struct *context, UNUSED u8* memory, USED_IF_DEBUG u32 addr, UNUSED u32 val)
{
   // LOG("bup\t: BackupRam write long - %08X %x\n", addr, val);
   addr &= ~0x3;
   BupRamMemoryWriteByte(context, memory, addr | 0x1, (val>>16) & 0xFF);
   BupRamMemoryWriteByte(context, memory, addr | 0x3, val & 0xFF);
}

//////////////////////////////////////////////////////////////////////////////
/* RAM de sauvegarde interne en 00180000H quand le mode "extended backup" est
 * actif.
 *
 * En mode etendu, la memoire de sauvegarde est placee en 08000000H et seules
 * les fonctions BUP de haut niveau (bios.c) y accedent. 00180000H-0018FFFFH
 * n'etait alors plus cable du tout (UnhandledMemoryRead* : 0) alors que c'est
 * l'emplacement materiel de la SRAM (ST-097 Fig. 1.3, IC8 du schema Main
 * C.B 4/6). Tout acces direct, en particulier celui du BIOS reel qui verifie
 * la memoire interne, y lisait des 0 : en-tete "BackUpRam Format" absent,
 * memoire vue comme non formatee.
 *
 * On y presente une SRAM de 32 Ko a part, cablee comme la vraie (octets
 * impairs, 0xFF sur les octets pairs, voir BupRamMemoryReadByte), initialisee
 * formatee et vide. Elle n'est PAS la memoire etendue : un logiciel qui
 * l'ecrit directement ne peut pas corrompre les sauvegardes etendues (dont
 * les listes de blocs depassent 32 Ko). Son contenu n'est pas enregistre ; le
 * premier acces en ecriture est signale pour indiquer de repasser en mode
 * standard si un jeu sauvegarde de cette facon. */
static u8 FASTCALL BupShadowMemoryReadByte(SH2_struct *context, UNUSED u8* memory, u32 addr)
{
  addr &= (BUP_SHADOW_SIZE << 1) - 1;
  if ((addr & 0x1) && (memory != NULL))
    return T1ReadByte(memory, addr >> 1);
  return 0xFF;
}

static u16 FASTCALL BupShadowMemoryReadWord(SH2_struct *context, UNUSED u8* memory, u32 addr)
{
  return (u16)(0xFF00 | BupShadowMemoryReadByte(context, memory, (addr & ~0x1) | 0x1));
}

static u32 FASTCALL BupShadowMemoryReadLong(SH2_struct *context, UNUSED u8* memory, u32 addr)
{
  addr &= ~0x3;
  return 0xFF00FF00 |
         ((u32)BupShadowMemoryReadByte(context, memory, addr | 0x1) << 16) |
          (u32)BupShadowMemoryReadByte(context, memory, addr | 0x3);
}

static void FASTCALL BupShadowMemoryWriteByte(SH2_struct *context, UNUSED u8* memory, u32 addr, u8 val)
{
  static int reported = 0;
  addr &= (BUP_SHADOW_SIZE << 1) - 1;
  if (!(addr & 0x1) || (memory == NULL))
    return;
  T1WriteByte(memory, addr >> 1, val);
  if (!reported) {
    reported = 1;
    YuiMsg("Backup RAM: direct write to the internal backup RAM (00180000H) at PC %08X while the extended backup is enabled: "
           "this area is not saved, disable the extended backup if a game saves this way\n",
           (context != NULL) ? (unsigned int)context->regs.PC : 0u);
  }
}

static void FASTCALL BupShadowMemoryWriteWord(SH2_struct *context, UNUSED u8* memory, u32 addr, u16 val)
{
  BupShadowMemoryWriteByte(context, memory, (addr & ~0x1) | 0x1, val & 0xFF);
}

static void FASTCALL BupShadowMemoryWriteLong(SH2_struct *context, UNUSED u8* memory, u32 addr, u32 val)
{
  addr &= ~0x3;
  BupShadowMemoryWriteByte(context, memory, addr | 0x1, (val >> 16) & 0xFF);
  BupShadowMemoryWriteByte(context, memory, addr | 0x3, val & 0xFF);
}

//////////////////////////////////////////////////////////////////////////////

static void FillMemoryArea(unsigned short start, unsigned short end,
                           readbytefunc r8func, readwordfunc r16func,
                           readlongfunc r32func, writebytefunc w8func,
                           writewordfunc w16func, writelongfunc w32func, u8** memory)
{
   int i;

   for (i=start; i < (end+1); i++)
   {
      MemoryBuffer[i] = memory;
      ReadByteList[i] = r8func;
      ReadWordList[i] = r16func;
      ReadLongList[i] = r32func;
      WriteByteList[i] = w8func;
      WriteWordList[i] = w16func;
      WriteLongList[i] = w32func;

      CacheReadByteList[i] = r8func;
      CacheReadWordList[i] = r16func;
      CacheReadLongList[i] = r32func;
      CacheWriteByteList[i] = w8func;
      CacheWriteWordList[i] = w16func;
      CacheWriteLongList[i] = w32func;
   }
}

//////////////////////////////////////////////////////////////////////////////

void MappedMemoryInit()
{
   // Initialize everyting to unhandled to begin with
   FillMemoryArea(0x000, 0xFFF, &UnhandledMemoryReadByte,
                                &UnhandledMemoryReadWord,
                                &UnhandledMemoryReadLong,
                                &UnhandledMemoryWriteByte,
                                &UnhandledMemoryWriteWord,
                                &UnhandledMemoryWriteLong,
                                &VoidMem);

   // Fill the rest
   FillMemoryArea(0x000, 0x00F, &BiosRomMemoryReadByte,
                                &BiosRomMemoryReadWord,
                                &BiosRomMemoryReadLong,
                                &BiosRomMemoryWriteByte,
                                &BiosRomMemoryWriteWord,
                                &BiosRomMemoryWriteLong,
                                &BiosRom);
   FillMemoryArea(0x010, 0x017, &SmpcReadByte,
                                &SmpcReadWord,
                                &SmpcReadLong,
                                &SmpcWriteByte,
                                &SmpcWriteWord,
                                &SmpcWriteLong,
                                &VoidMem);
   FillMemoryArea(0x020, 0x02F, &LowWramMemoryReadByte,
                                &LowWramMemoryReadWord,
                                &LowWramMemoryReadLong,
                                &LowWramMemoryWriteByte,
                                &LowWramMemoryWriteWord,
                                &LowWramMemoryWriteLong,
                                &LowWram);
   /* ST-V IOGA: 8-bit chip on the odd byte lanes of the 32-bit bus
      (MAME stv_mem: umask32(0x00ff00ff)). Word and long accesses reach it
      too; they used to go to UnhandledMemory* (write lost, long read 0). */
   FillMemoryArea(0x040, 0x041, &IOPortReadByte,
                                &IOPortReadWord,
                                &IOPortReadLong,
                                &IOPortWriteByte,
                                &IOPortWriteWord,
                                &IOPortWriteLong,
                                &VoidMem);
   /* ST-V Print Club: video board 837-12936 on the expansion connectors,
      registers at 0x00500000, capture port at 0x00540000, UART #2 at
      0x00580000 and print VRAM at 0x00600000-0x007FFFFF (see pclub.h).
      stv.c turns the board on for the Print Club romsets before this map
      is built; for the other games the range stays unmapped. */
   if (yabsys.isSTV && PClubIsEnabled())
      FillMemoryArea(0x050, 0x07F, &PClubReadByte,
                                   &PClubReadWord,
                                   &PClubReadLong,
                                   &PClubWriteByte,
                                   &PClubWriteWord,
                                   &PClubWriteLong,
                                   &VoidMem);
   /* MINIT / SINIT : l'input capture du FRT de l'autre CPU est declenchee par
      n'importe quelle ecriture dans la fenetre, quelle que soit sa taille.
      Seul le handler "word" etait cable ; une ecriture octet ou long partait
      dans UnhandledMemoryWrite* et etait perdue, laissant l'autre CPU sur son
      attente de FTCSR.ICF. */
   FillMemoryArea(0x100, 0x17F, &UnhandledMemoryReadByte,
                                &UnhandledMemoryReadWord,
                                &UnhandledMemoryReadLong,
                                &SSH2InputCaptureWriteByte,
                                &SSH2InputCaptureWriteWord,
                                &SSH2InputCaptureWriteLong,
                                &VoidMem);
   FillMemoryArea(0x180, 0x1FF, &UnhandledMemoryReadByte,
                                &UnhandledMemoryReadWord,
                                &UnhandledMemoryReadLong,
                                &MSH2InputCaptureWriteByte,
                                &MSH2InputCaptureWriteWord,
                                &MSH2InputCaptureWriteLong,
                                &VoidMem);
   FillMemoryArea(0x200, 0x3FF, CartridgeArea->Cs0ReadByte,
                                CartridgeArea->Cs0ReadWord,
                                CartridgeArea->Cs0ReadLong,
                                CartridgeArea->Cs0WriteByte,
                                CartridgeArea->Cs0WriteWord,
                                CartridgeArea->Cs0WriteLong,
                                &CartridgeArea->rom); //A voir ici
   FillMemoryArea(0x400, 0x4FF, &Cs1ReadByte,
                                &Cs1ReadWord,
                                &Cs1ReadLong,
                                &Cs1WriteByte,
                                &Cs1WriteWord,
                                &Cs1WriteLong,
                                &VoidMem); //A voir ici
   /* A-bus CS2 : CD block de la Saturn (et NetLink/modem en 0x05890000).
      La ST-V n'a ni CD block ni cartouche CS2 : MAME stv_mem ne mappe rien
      entre 0x05000000 et 0x059FFFFF. Ces acces restaient routes vers le CD
      block emule ; en ST-V ils sont maintenant non mappes (lecture 0,
      ecriture perdue), comme le reste de l'A-bus deja libre (0x500-0x57F,
      0x590-0x59F). Le CD block emule ne peut donc plus etre programme par
      un jeu ST-V : HIRQMASK reste a 0 (Cs2Reset) et il ne leve plus
      d'interruption externe SCU 0 (Cs2SetIRQ).
      Exception : Sport Fishing 2 (sfish2, sfish2j) a un CD-UNIT, c'est-a-dire
      un CD block Saturn en CS2 (MAME stvcd_mem : 0x05800000-0x0589FFFF). Son
      BIOS propre le teste au demarrage ; sans lui : "le plateau du CD est
      ouvert ou le CD-UNIT ne fonctionne pas, appelez un employe". */
   if (!yabsys.isSTV || STVHasCdUnit())
      FillMemoryArea(0x580, 0x58F, &Cs2ReadByte,
                                   &Cs2ReadWord,
                                   &Cs2ReadLong,
                                   &Cs2WriteByte,
                                   &Cs2WriteWord,
                                   &Cs2WriteLong,
                                   &VoidMem);
   FillMemoryArea(0x5A0, 0x5AF, &SoundRamReadByte,
                                &SoundRamReadWord,
                                &SoundRamReadLong,
                                &SoundRamWriteByte,
                                &SoundRamWriteWord,
                                &SoundRamWriteLong,
                                &SoundRam);
   FillMemoryArea(0x5B0, 0x5BF, &scsp_r_b,
                                &scsp_r_w,
                                &scsp_r_d,
                                &scsp_w_b,
                                &scsp_w_w,
                                &scsp_w_d,
                                &VoidMem);
   FillMemoryArea(0x5C0, 0x5C7, &Vdp1RamReadByte,
                                &Vdp1RamReadWord,
                                &Vdp1RamReadLong,
                                &Vdp1RamWriteByte,
                                &Vdp1RamWriteWord,
                                &Vdp1RamWriteLong,
                                &Vdp1Ram);
   FillMemoryArea(0x5C8, 0x5CB, &Vdp1FrameBuffer16bReadByte,
                                &Vdp1FrameBuffer16bReadWord,
                                &Vdp1FrameBuffer16bReadLong,
                                &Vdp1FrameBuffer16bWriteByte,
                                &Vdp1FrameBuffer16bWriteWord,
                                &Vdp1FrameBuffer16bWriteLong,
                                &VoidMem);
   FillMemoryArea(0x5D0, 0x5D7, &Vdp1ReadByte,
                                &Vdp1ReadWord,
                                &Vdp1ReadLong,
                                &Vdp1WriteByte,
                                &Vdp1WriteWord,
                                &Vdp1WriteLong,
                                &VoidMem);
   FillMemoryArea(0x5E0, 0x5EF, &Vdp2RamReadByte,
                                &Vdp2RamReadWord,
                                &Vdp2RamReadLong,
                                &Vdp2RamWriteByte,
                                &Vdp2RamWriteWord,
                                &Vdp2RamWriteLong,
                                &Vdp2Ram);
   FillMemoryArea(0x5F0, 0x5F7, &Vdp2ColorRamReadByte,
                                &Vdp2ColorRamReadWord,
                                &Vdp2ColorRamReadLong,
                                &Vdp2ColorRamWriteByte,
                                &Vdp2ColorRamWriteWord,
                                &Vdp2ColorRamWriteLong,
                                &Vdp2ColorRam);
   FillMemoryArea(0x5F8, 0x5FB, &Vdp2ReadByte,
                                &Vdp2ReadWord,
                                &Vdp2ReadLong,
                                &Vdp2WriteByte,
                                &Vdp2WriteWord,
                                &Vdp2WriteLong,
                                &VoidMem);
   FillMemoryArea(0x5FE, 0x5FE, &ScuReadByte,
                                &ScuReadWord,
                                &ScuReadLong,
                                &ScuWriteByte,
                                &ScuWriteWord,
                                &ScuWriteLong,
                                &VoidMem);
   FillMemoryArea(0x600,  0x7FF, &HighWramMemoryReadByte,
                                &HighWramMemoryReadWord,
                                &HighWramMemoryReadLong,
                                &HighWramMemoryWriteByte,
                                &HighWramMemoryWriteWord,
                                &HighWramMemoryWriteLong,
                                &HighWram);

     FillMemoryArea( ((backup_file_addr >> 16) & 0xFFF) , (((backup_file_addr + (backup_file_size<<1)-1) >> 16) & 0xFFF), &BupRamMemoryReadByte,
     &BupRamMemoryReadWord,
     &BupRamMemoryReadLong,
     &BupRamMemoryWriteByte,
     &BupRamMemoryWriteWord,
     &BupRamMemoryWriteLong,
     &BupRam);

   /* Mode etendu : SRAM de 32 Ko a l'adresse materielle, voir
      BupShadowMemoryReadByte(). */
   if (BupShadowRam != NULL)
     FillMemoryArea(0x018, 0x018, &BupShadowMemoryReadByte,
                                  &BupShadowMemoryReadWord,
                                  &BupShadowMemoryReadLong,
                                  &BupShadowMemoryWriteByte,
                                  &BupShadowMemoryWriteWord,
                                  &BupShadowMemoryWriteLong,
                                  &BupShadowRam);
}

/* Recable la zone CS0 (cartouche) sans toucher au reste de la carte memoire.
 * MappedMemoryInit() memorise les fonctions Cs0* de la cartouche ET l'adresse
 * &CartridgeArea->rom : quand CartLoadState() remplace la cartouche
 * (CartDeInit() + CartInit()), ces entrees pointent sur la structure liberee
 * (utilisation apres liberation) et sur les accesseurs de l'ancienne
 * cartouche. CS1/CS2 passent par CartridgeArea a chaque acces et n'ont pas
 * ce probleme. */
void MappedMemoryRemapCs0(void)
{
   if (CartridgeArea == NULL)
      return;
   FillMemoryArea(0x200, 0x3FF, CartridgeArea->Cs0ReadByte,
                                CartridgeArea->Cs0ReadWord,
                                CartridgeArea->Cs0ReadLong,
                                CartridgeArea->Cs0WriteByte,
                                CartridgeArea->Cs0WriteWord,
                                CartridgeArea->Cs0WriteLong,
                                &CartridgeArea->rom);
}

void switchFB16bit()
{
  FillMemoryArea(0x5C8, 0x5CB,
    &Vdp1FrameBuffer16bReadByte,
    &Vdp1FrameBuffer16bReadWord,
    &Vdp1FrameBuffer16bReadLong,
    &Vdp1FrameBuffer16bWriteByte,
    &Vdp1FrameBuffer16bWriteWord,
    &Vdp1FrameBuffer16bWriteLong,
    &VoidMem);
}

void switchFB8bit()
{
  FillMemoryArea(0x5C8, 0x5CB,
    &Vdp1FrameBuffer8bReadByte,
    &Vdp1FrameBuffer8bReadWord,
    &Vdp1FrameBuffer8bReadLong,
    &Vdp1FrameBuffer8bWriteByte,
    &Vdp1FrameBuffer8bWriteWord,
    &Vdp1FrameBuffer8bWriteLong,
    &VoidMem);
}

/* Un acces SH-2 a l'A-bus ou au B-bus attend la fin d'un SCU-DMA en cours
 * (voir scu.h, ScuForceDMAFinish). Seuls les acces qui sortent reellement
 * sur le bus sont concernes : les ecritures (write-through) et les lectures
 * hors cache. Les acces DMA (context == NULL) ne passent pas par ici. */
/* Cout des acces du SH-2 aux registres et memoires hors Work RAM.
 *
 * Kronos ne facturait rien pour un acces du CPU aux registres du SCU, au
 * bus B (VDP1, VDP2, SCSP) ou a la fenetre MINIT/SINIT : une ecriture dans
 * un registre du SCU ou une lecture de TVSTAT coutait le cycle de
 * l'instruction. Seuls le CD-block (Cs2ABusCost), la Work RAM-L et les
 * changements de rangee DRAM etaient factures.
 *
 * Les manuels disponibles ne donnent pas ces durees (le SCU insere ses
 * propres attentes sur le bus du SH-2). Valeurs reprises de Mednafen
 * (ss/scu.inc, ABus/BBusRW_DB et registres SCU ; ss/ss.cpp, BusRW_DB_CS0
 * pour la fenetre FRT), acces du CPU seulement, pas des DMA :
 *   registres SCU (25FE0000-25FEFFFF) : lecture 8, ecriture 4 ;
 *   fenetre MINIT/SINIT (21000000-21FFFFFF) : 8 ;
 *   bus B, par demi-mot de 16 bits (un mot long en fait deux) :
 *     VDP1 (25C00000-25D7FFFF) : lecture 14,
 *     VDP2 (25E00000-25FBFFFF) : lecture 20,
 *     SCSP (25A00000-25BFFFFF) : lecture 24 ;
 *   ecritures sur le bus B : 2 cycles, puis le tampon d'ecriture du SCU
 *   reste occupe 9 (VDP1), 3 (VDP2) ou 17 (SCSP) cycles ; le demi-mot
 *   suivant d'un mot long n'ajoute que 0/1, 1 ou 13 cycles a cette
 *   occupation. Un acces suivant au bus B attend que le tampon soit libre.
 *
 * Photo Genic (ecran NOW LOADING) : entre le V-Blank OUT et la lecture de
 * VCNT qui decide si son interpreteur de script redessine (0603762C, seuil
 * VCNT > C7H), le maitre executait 1008 instructions en 1408 cycles, moins
 * d'une ligne (1705 cycles en NTSC 320) ; il lisait toujours 1FFH et
 * redessinait apres chaque instruction du script : une boucle de 2049
 * tours prenait plusieurs minutes au lieu de quelques trames.
 *
 * KRONOS_NO_BUS_COST retablit l'ancien comportement sans recompiler. */
static u32 SH2BBusWriteFree[2];

static INLINE void SH2BBusWait(SH2_struct *context, int i)
{
   const s32 wait = (s32)(SH2BBusWriteFree[i] - context->cycles);
   /* compteur de cycles remis a zero a chaque trame : une fin d'ecriture
      plus lointaine que le tampon le plus long appartient a la precedente */
   if ((wait > 0) && (wait <= 40))
      context->cycles += (u32)wait;
}

static void SH2ExtBusCostSlow(SH2_struct *context, u32 addr, int size, int write)
{
   const u32 a = addr & 0x0FFFFFFF;
   const int i = (context == SSH2) ? 1 : 0;
   int rd, wr, wr2, halves, h;

   if (a >= 0x05FE0000 && a <= 0x05FEFFFF) {          /* registres SCU */
      context->cycles += write ? 4 : 8;
      return;
   }
   if (a >= 0x01000000 && a <= 0x01FFFFFF) {          /* MINIT / SINIT */
      context->cycles += 8;
      return;
   }
   if (a >= 0x05C00000 && a <= 0x05D7FFFF) {          /* VDP1 */
      rd = 14; wr = 9; wr2 = (a & 0x100000) ? 0 : 1;
   } else if (a >= 0x05E00000 && a <= 0x05FBFFFF) {   /* VDP2 */
      rd = 20; wr = 3; wr2 = 1;
   } else if (a >= 0x05A00000 && a <= 0x05BFFFFF) {   /* SCSP */
      rd = 24; wr = 17; wr2 = 13;
   } else {
      return;
   }

   halves = (size == 4) ? 2 : 1;
   for (h = 0; h < halves; h++) {
      if (h == 0) {
         SH2BBusWait(context, i);
         if (write) {
            context->cycles += 2;
            SH2BBusWriteFree[i] = context->cycles;
         }
      }
      if (write)
         SH2BBusWriteFree[i] += (u32)((h == 0) ? wr : wr2);
      else
         context->cycles += rd;
   }
}

static INLINE void SH2ExtBusCost(SH2_struct *context, u32 addr, int size, int write)
{
   if ((context == NULL) || ((addr >> 29) > 1)) return;
   /* Work RAM, CD-block, cartouche : deja factures ailleurs, sortie rapide */
   if (((addr & 0x0F000000) != 0x05000000) && ((addr & 0x0F000000) != 0x01000000)) return;
   if (SH2BusCostEnabled()) SH2ExtBusCostSlow(context, addr, size, write);
}

static INLINE void SH2WaitScuDmaOnABBus(SH2_struct *context, u32 addr) {
  if ((context != NULL) && ScuDmaIsRunning() && ScuIsSH2ABBusAddress(addr))
    ScuForceDMAFinish();
}

u8 FASTCALL DMAMappedMemoryReadByte(u32 addr) {
   return ReadByteList[(addr >> 16) & 0xFFF](NULL, *(MemoryBuffer[(addr >> 16) & 0xFFF]), addr);
}

/* Lecture de donnees SH-2 en zone cache (adresses 0xxxxxxx) de la Work RAM
 * quand le cache n'est PAS emule (yabsys.usecache = 0) mais que le jeu l'a
 * active (CCR.CE = 1).
 *
 * Le cache du SH7604 est unifie (instructions et donnees, SH7604 Hardware
 * Manual, chapitre 8). Le modele a etiquettes de SH2FetchWord() ne suivait
 * que les instructions ; les lectures de donnees passaient par
 * HighWram/LowWramMemoryRead*(), qui facturent un changement de rangee
 * DRAM (+2 / +4) tant que context->cacheOn = 0, c'est-a-dire toujours sans
 * emulation, et qui ignorent les purges du cache.
 *
 * Les lectures de donnees passent maintenant par le meme modele
 * (SH2UnemulatedCacheDataRead(), plus bas) : un succes ne coute rien et ne
 * sort pas sur le bus ; un defaut remplit une ligne de 16 octets au meme
 * cout qu'un fetch (7 cycles en Work RAM-H, 56 en Work RAM-L) et l'alloue,
 * sauf si CCR.OD = 1 (remplacement des donnees interdit). Les ecritures ne
 * changent pas : cache en ecriture immediate, sans allocation.
 *
 * Fully Cowled Mini Yonku (ecran NOW LOADING) : juste apres avoir reveille
 * l'esclave par MINIT (06014F74), le maitre revient de sa routine de frame
 * et teste en 0604DA70 que l'esclave traite encore sa file (pointeur de
 * lecture 260FFC44 pas encore revenu au debut). Chaque commande de l'esclave
 * commence par purger son cache (CCR = 11H, 06014632) : sur le materiel,
 * toutes ses lectures de variables qui suivent sont des defauts, et il
 * finit bien apres le test du maitre, dont les donnees restent en cache.
 * Dans Kronos, ces lectures ne payaient au plus qu'un changement de rangee :
 * mesure, maitre au test 295 cycles apres le MINIT, esclave revenu au debut
 * de sa file des 225 cycles ; le maitre attendait indefiniment.
 *
 * Pas de raccourci quand des points d'arret memoire sont poses, ni pour les
 * jeux de SH2LegacyFetchDBList (ancien temps d'acces, voir db.c).
 * Retour : 1 = Work RAM-H, 2 = Work RAM-L, 0 = chemin normal. */
static int SH2UnemulatedCacheDataPath(SH2_struct *context, u32 addr);
static int SH2UnemulatedCacheDataRead(SH2_struct *context, u32 addr, int region);
static INLINE void SH2UnemulatedCacheWrite(SH2_struct *context, u32 addr);
static int SH2LegacyCacheHit(SH2_struct *context, u32 addr, u32 noReplaceBit);

#ifdef HAVE_SH2TRACE
#include "trace/trace.h"
u8 FASTCALL SH2MappedMemoryReadByteRaw(SH2_struct *context, u32 addr);
u16 FASTCALL SH2MappedMemoryReadWordRaw(SH2_struct *context, u32 addr);
u32 FASTCALL SH2MappedMemoryReadLongRaw(SH2_struct *context, u32 addr);
void FASTCALL SH2MappedMemoryWriteByteRaw(SH2_struct *context, u32 addr, u8 val);
void FASTCALL SH2MappedMemoryWriteWordRaw(SH2_struct *context, u32 addr, u16 val);
void FASTCALL SH2MappedMemoryWriteLongRaw(SH2_struct *context, u32 addr, u32 val);
#endif

#ifdef HAVE_SH2TRACE
u8 FASTCALL SH2MappedMemoryReadByteRaw(SH2_struct *context, u32 addr)
#else
u8 FASTCALL SH2MappedMemoryReadByte(SH2_struct *context, u32 addr)
#endif
{
   SH2ExtBusCost(context, addr, 1, 0);
CACHE_LOG("rb %x %x\n", addr, addr >> 29);
   int id = addr >> 29;
   if (context == NULL) id = 1;
#ifdef SH2_HANG_WATCH
   if ((context != NULL) && context->hangWatch.armed) SH2HangWatchLogRead(context, addr);
#endif
   switch (id)
   {
      case 0x1:
      {
        SH2DMABusPenaltyFast(context);   /* acces externe (cache-through) */
        SH2ABusAccessFast(context, 1); //When cpu access CPU-BUs at the same time as SCU, there might be a penalty
        SH2WaitScuDmaOnABBus(context, addr);
        return ReadByteList[(addr >> 16) & 0xFFF](context, *(MemoryBuffer[(addr >> 16) & 0xFFF]), addr);
      }
      case 0x0:
      {
         /* Cache emule mais desactive (CE = 0) : chaque lecture est un acces
            externe. Cache actif : seuls les defauts le sont (CacheFetch()).
            Sans emulation du cache, avec CCR.CE = 1 : la Work RAM passe par
            le modele a etiquettes (succes gratuit) ; les jeux de
            SH2LegacyFetchDBList qui gardent aussi l'ancien cout de bus
            paient toujours le changement de rangee DRAM. */
         {
           const int region = SH2UnemulatedCacheDataPath(context, addr);
           if ((region != 0) && SH2UnemulatedCacheDataRead(context, addr, region)) {
             const int hit = region;
             return T2ReadByte((hit == 1) ? HighWram : LowWram, addr & 0xFFFFF);
           }
         }
         if (SH2LegacyCacheHit(context, addr, 0x04)) {   /* CCR.OD */
           SH2ABusAccessFast(context, 0);
           return T2ReadByte((((addr >> 16) & 0xFFF) >= 0x600) ? HighWram : LowWram, addr & 0xFFFFF);
         }
         if (yabsys.usecache && !context->cacheOn) SH2DMABusPenaltyFast(context);
         if (context->cacheOn) SH2ABusAccessFast(context, 0);
         else SH2ABusAccessFast(context, 1);
         if (!context->cacheOn) SH2WaitScuDmaOnABBus(context, addr);
           return context->cacheOn
                   ? CacheReadByteList[(addr >> 16) & 0xFFF](context, *(MemoryBuffer[(addr >> 16) & 0xFFF]), addr)
                   : ReadByteList[(addr >> 16) & 0xFFF](context, *(MemoryBuffer[(addr >> 16) & 0xFFF]), addr);
      }
      case 0x2:
         return 0xFF;
      case 0x4:
         /* A31-A29 = 100 (80000000-9FFFFFFF) : zone reservee (SH7604 Hardware
            Manual, Table 7.3), miroir non documente du tableau de donnees du
            cache (A30 n'est pas decode) comme pour Mednafen (ss/sh7095.inc,
            MemRead/MemWrite, case 4) et Ymir (sh2.cpp, MemRead/MemWrite,
            case 0b100). Elle etait traitee comme la zone cache (000), donc
            comme la Work RAM. Whizz (Europe/Japon) lit travail+MACL apres un
            appel au serveur STM qui laisse MACL = 7FFFF800 : 860503C8 doit
            tomber dans le tableau de donnees, pas en 060503C8 ("pal\0"),
            sinon sa boucle de prechargement PCM (06047E72) ne sort jamais. */
      case 0x6:
         // Data Array
       LOG("DAta Byte R %x\n", addr);
         return DataArrayReadByte(context, addr);
      case 0x7:
      {
         if (addr >= 0xFFFFFE00)
         {
            // Onchip modules
            addr &= 0x1FF;
            return OnchipReadByte(context, addr);
         }
         else if (addr >= 0xFFFF8000 && addr < 0xFFFFC000)
         {
            // SDRAM
         }
         else
         {
            // Garbage data
         }
         break;
      }
      default:
      {
LOG("Unhandled Byte R %x\n", addr);
         return UnhandledMemoryReadByte(context, *(MemoryBuffer[(addr >> 16) & 0xFFF]), addr);
      }
   }

   return 0;
}


u16 FASTCALL DMAMappedMemoryReadWord(u32 addr) {
  return ReadWordList[(addr >> 16) & 0xFFF](NULL, *(MemoryBuffer[(addr >> 16) & 0xFFF]), addr);
}


/* The instruction fetch and ordinary data reads both used to land straight in
   here, so nothing could tell them apart. They are split now: SH2FetchWord is
   what krfetchlist points at, which keeps instrumentation on the data path
   from seeing every instruction fetch. */
/* isFetch : fetch d'instruction (soumis a CCR.ID dans le cache emule,
   voir CacheFetchWord()) plutot que lecture de donnee (CCR.OD). */
static u16 SH2ReadWordRaw(SH2_struct *context, u32 addr, int isFetch)
{
    int id = addr >> 29;
    if (context == NULL) id =1;
    switch (id)
   {
      case 0x1:
      {
        SH2DMABusPenaltyFast(context);   /* acces externe (cache-through) */
        SH2ABusAccessFast(context, 1); //When cpu access CPU-BUs at the same time as SCU, there might be a penalty
        SH2WaitScuDmaOnABBus(context, addr);
        return ReadWordList[(addr >> 16) & 0xFFF](context, *(MemoryBuffer[(addr >> 16) & 0xFFF]), addr);
      }
      case 0x0: //0x0 cache
      /* Cache emule mais desactive (CE = 0) : chaque lecture est un acces
         externe. Cache actif : seuls les defauts le sont (CacheFetch()).
         Sans emulation du cache : voir SH2MappedMemoryReadByte(). */
      /* CCR.ID pour un fetch, CCR.OD pour une donnee */
      if (SH2LegacyCacheHit(context, addr, isFetch ? 0x02 : 0x04)) {
         SH2ABusAccessFast(context, 0);
         return T2ReadWord((((addr >> 16) & 0xFFF) >= 0x600) ? HighWram : LowWram, addr & 0xFFFFF);
      }
      if (yabsys.usecache && !context->cacheOn) SH2DMABusPenaltyFast(context);
      if (context->cacheOn) SH2ABusAccessFast(context, 0);
      else SH2ABusAccessFast(context, 1);
      if (!context->cacheOn) SH2WaitScuDmaOnABBus(context, addr);
#ifdef USE_CACHE
      if (isFetch && context->cacheOn &&
          (CacheReadWordList[(addr >> 16) & 0xFFF] == CacheReadWord))
         return CacheFetchWord(context, *(MemoryBuffer[(addr >> 16) & 0xFFF]), addr);
#endif
           return context->cacheOn
                   ? CacheReadWordList[(addr >> 16) & 0xFFF](context, *(MemoryBuffer[(addr >> 16) & 0xFFF]), addr)
                   : ReadWordList[(addr >> 16) & 0xFFF](context, *(MemoryBuffer[(addr >> 16) & 0xFFF]), addr);
      case 0x2:
      case 0x5:
         return 0xFFFF;
      case 0x4:
         /* 80000000-9FFFFFFF : miroir du tableau de donnees, voir
            SH2MappedMemoryReadByte(). */
      case 0x6:
         // Data Array
       CACHE_LOG("DAta Word R %x\n", addr);
         return DataArrayReadWord(context, addr);
      case 0x7:
      {
         if ((addr >= 0xFFFFFE00) && (context != NULL))
         {
            // Onchip modules
            addr &= 0x1FF;
            return OnchipReadWord(context, addr);
         }
         else if (addr >= 0xFFFF8000 && addr < 0xFFFFC000)
         {
            // SDRAM
         }
         else
         {
            // Garbage data
         }
         break;
      }
      default:
      {
LOG("Unhandled Word R %x\n", addr);
         return UnhandledMemoryReadWord(context, *(MemoryBuffer[(addr >> 16) & 0xFFF]), addr);
      }
   }

   return 0;
}

#ifdef HAVE_SH2TRACE
u16 FASTCALL SH2MappedMemoryReadWordRaw(SH2_struct *context, u32 addr)
#else
u16 FASTCALL SH2MappedMemoryReadWord(SH2_struct *context, u32 addr)
#endif
{
   SH2ExtBusCost(context, addr, 2, 0);
#ifdef SH2_TRAP_ADDRESS_ERROR
   if ((addr & 1) && (context != NULL)) SH2AddressError(context, addr, 16, 0);
#endif
#ifdef SH2_HANG_WATCH
   if ((context != NULL) && context->hangWatch.armed) SH2HangWatchLogRead(context, addr);
#endif
   /* Lecture de donnees (les fetchs passent par SH2FetchWord()) : voir
      SH2UnemulatedCacheDataPath(). */
   {
     const int region = SH2UnemulatedCacheDataPath(context, addr);
     if ((region != 0) && SH2UnemulatedCacheDataRead(context, addr, region)) {
       const int hit = region;
       return T2ReadWord((hit == 1) ? HighWram : LowWram, addr & 0xFFFFF);
     }
   }
   return SH2ReadWordRaw(context, addr, 0);
}

/* Modele de temps du cache d'instructions du SH-2 quand le jeu active le
 * cache (CCR.CE = 1, CCR.ID = 0) et que son emulation est coupee
 * (yabsys.usecache = 0, reglage par defaut).
 *
 * Il ne suit que les etiquettes : l'instruction est toujours lue en Work
 * RAM, il ne peut donc y avoir aucune donnee perimee. 64 lignes de
 * 16 octets par CPU, 4 voies, remplacement LRU ; 2 voies (voies 2 et 3)
 * quand CCR.TW = 1 (cache 2 Ko + 2 Ko de RAM). SH7604 Hardware Manual,
 * chapitre 8. Les lectures de donnees ne sont pas suivies.
 *
 * Cout d'un defaut (remplissage de ligne) :
 *   - Work RAM-H, SDRAM (CS3) : lecture en rafale de 16 octets (SH7604
 *     manuel 7.5.3, Tr + Tc + Td1..Td4 + Tap), 7 cycles, valeur de Mednafen
 *     (ss/sh7095.inc, lecture en rafale : seul le premier mot long est
 *     facture) ;
 *   - Work RAM-L (CS0, 16 bits) : 8 acces de 7 cycles (Mednafen, ss/ss.c).
 * Un succes ne coute rien et ne sort pas sur le bus.
 *
 * Avant, sans emulation du cache, chaque fetch payait 2 / 4 cycles a chaque
 * changement de rangee DRAM (HighWram/LowWramMemoryReadWord()), rangee
 * partagee avec les donnees : une boucle dont les donnees sont dans une
 * autre rangee que son code payait sur presque chaque instruction (Robo Pit,
 * trainees des arbres). 549ffef avait rendu tous ces fetchs gratuits, ce qui
 * cassait 3D Mission Shooting (ecran noir apres le logo GAGA). Ce modele
 * garde les boucles gratuites et fait payer le code qui n'est pas en cache.
 *
 * SH2LegacyFetchTiming (liste SH2LegacyFetchDBList de utils/src/db.c)
 * rend l'ancien cout au jeu en cours : voir db.c pour Space Jam. */
#define SH2_FETCH_MISS_HWRAM 7
#define SH2_FETCH_MISS_LWRAM 56
static u32 SH2FetchCacheTag[2][64][4];
static u8  SH2FetchCacheAge[2][64][4];
/* Voie la plus recemment utilisee (age 0) de chaque ligne. Voir
 * SH2FetchCacheAccess(). */
static u8  SH2FetchCacheMRU[2][64];
static int SH2FetchCacheReady = 0;
static int SH2LegacyFetchTiming = 0;

/* Timing SH-2 rapide (reglage utilisateur, desactive par defaut) : ni fetch
   facture par instruction (sh2int.c) ni modele de cache, comme la 2.7.5.
   yabause.c le refuse quand le cache est emule ou pour les jeux de
   DBLookupNeedsAccurateSH2TimingForCode() (utils/src/db.c). */
int SH2FastTiming = 0;

void SH2SetFastTiming(int on)
{
   SH2FastTiming = on;
}

static void SH2FetchCacheClear(int cpu)
{
   int l, w;
   for (l = 0; l < 64; l++) {
      for (w = 0; w < 4; w++) {
         SH2FetchCacheTag[cpu][l][w] = 0xFFFFFFFF;
         SH2FetchCacheAge[cpu][l][w] = (u8)w;
      }
      SH2FetchCacheMRU[cpu][l] = 0;   /* voie 0 : age 0 */
   }
}

/* Purge complete (CCR.CP, sh2core.c), ou des deux CPU si context == NULL. */
void SH2FetchCachePurge(SH2_struct *context)
{
   if ((context == NULL) || (context == MSH2)) SH2FetchCacheClear(0);
   if ((context == NULL) || (context == SSH2)) SH2FetchCacheClear(1);
   SH2FetchCacheReady = 1;
}

/* Purge d'une ligne : ecriture en zone 4xxxxxxx (SH7604 manuel 8.4.7). */
static void SH2FetchCachePurgeLine(SH2_struct *context, u32 addr)
{
   int w, cpu;
   u32 tag = (addr >> 10) & 0x7FFFF;
   if ((context == NULL) || !SH2FetchCacheReady) return;
   cpu = (context == SSH2) ? 1 : 0;
   for (w = 0; w < 4; w++)
      if (SH2FetchCacheTag[cpu][(addr >> 4) & 0x3F][w] == tag)
         SH2FetchCacheTag[cpu][(addr >> 4) & 0x3F][w] = 0xFFFFFFFF;
}

/* Jeu de la liste SH2LegacyFetchDBList : ancien cout du fetch et ancien
   cout des acces au bus (voir SH2BusCostEnabled()). */
void SH2SetLegacyFetchTiming(int on)
{
   SH2LegacyFetchTiming = on;
   SH2LegacyBusTiming = on;
}

/* A appeler apres SH2SetLegacyFetchTiming() : ancien cout des acces au bus
   seul. Les jeux de SH2LegacyFetchOnlyDBList (utils/src/db.c, Zero Divide)
   gardent l'ancien cout du fetch avec le cout actuel du bus (on = 0). */
void SH2SetLegacyBusTiming(int on)
{
   SH2LegacyBusTiming = on;
}

/* Acces au modele : 1 = succes (LRU mis a jour), 0 = defaut. Sur un
 * defaut, la ligne est chargee (voie la plus ancienne) sauf si noReplace.
 *
 * Regles du SH7604 Hardware Manual, section 8 :
 *   - les 4 voies sont comparees, meme en mode deux voies (8.4.5) ; seul
 *     le remplacement est limite aux voies 2 et 3 quand CCR.TW = 1. Avant,
 *     la recherche elle-meme etait limitee a [first, 4) ;
 *   - LRU mis a jour sur un succes en lecture ou en ecriture et sur un
 *     remplacement (8.4.5). Les ages forment un vrai LRU : les 6 bits du
 *     materiel (Figure 8.8) codent l'ordre de chaque paire de voies, donc
 *     l'ordre complet ; ages remis a 0,1,2,3 par CCR.CP = ordre de
 *     remplacement voie 3, 2, 1, 0 (8.4.5). Verifie contre les Tables 8.3
 *     et 8.4 sur 8 millions d'acces aleatoires (4 voies et 2 voies) :
 *     memes voies remplacees ;
 *   - CCR.OD / CCR.ID : pas de remplacement sur un defaut de donnee /
 *     d'instruction (noReplace), les succes restent servis (8.2).
 *
 * Raccourci MRU : un acces a la voie la plus recemment utilisee de la
 * ligne (age 0) est un succes qui ne change aucun age (seuls les ages
 * inferieurs a 0 seraient incrementes). La voie MRU garde l'age 0 tant
 * qu'aucun autre acces n'a lieu sur la ligne (chacun re-enregistre la MRU,
 * une purge la remet a la voie 0, d'age 0). Une etiquette n'est jamais
 * presente dans deux voies (une ligne n'est chargee que si aucune des 4
 * voies ne la porte) : si la voie MRU porte l'etiquette, c'est la seule
 * correspondance. */
#ifdef _MSC_VER
#define SH2_NOINLINE __declspec(noinline)
#else
#define SH2_NOINLINE __attribute__((noinline))
#endif
static SH2_NOINLINE int SH2FetchCacheAccessSlow(SH2_struct *context, u32 addr, int noReplace)
{
   const int cpu = (context == SSH2) ? 1 : 0;
   const int line = (addr >> 4) & 0x3F;
   const u32 tag = (addr >> 10) & 0x7FFFF;
   const int first = (context->onchip.CCR & 0x08) ? 2 : 0;   /* CCR.TW */
   u32 *tags;
   u8 *age;
   int w, k, victim;
   u8 old;
   if (!SH2FetchCacheReady) SH2FetchCachePurge(NULL);
   tags = SH2FetchCacheTag[cpu][line];
   age = SH2FetchCacheAge[cpu][line];
   if (tags[SH2FetchCacheMRU[cpu][line]] == tag)
      return 1;
   for (w = 0; w < 4; w++) {
      if (tags[w] == tag) {
         old = age[w];
         for (k = first; k < 4; k++)
            if (age[k] < old) age[k]++;
         age[w] = 0;
         SH2FetchCacheMRU[cpu][line] = (u8)w;
         return 1;
      }
   }
   if (noReplace) return 0;
   victim = first;
   for (w = first + 1; w < 4; w++)
      if (age[w] > age[victim]) victim = w;
   old = age[victim];
   for (k = first; k < 4; k++)
      if (age[k] < old) age[k]++;
   age[victim] = 0;
   tags[victim] = tag;
   SH2FetchCacheMRU[cpu][line] = (u8)victim;
   return 0;
}

/* Cas le plus frequent traite sur place (un appel par instruction et par
 * lecture de donnee) : succes sur la voie la plus recente, qui ne change
 * aucun age (raccourci MRU decrit plus haut). Le reste passe par
 * SH2FetchCacheAccessSlow(), qui refait le test. */
static INLINE int SH2FetchCacheAccess(SH2_struct *context, u32 addr, int noReplace)
{
   const int cpu = (context == SSH2) ? 1 : 0;
   const int line = (addr >> 4) & 0x3F;
   if (SH2FetchCacheReady &&
       (SH2FetchCacheTag[cpu][line][SH2FetchCacheMRU[cpu][line]] == ((addr >> 10) & 0x7FFFF)))
      return 1;
   return SH2FetchCacheAccessSlow(context, addr, noReplace);
}

/* Jeux de SH2LegacyFetchOnlyDBList (ancien fetch + cout de bus actuel), cache
 * active par le jeu (CCR.CE = 1) mais non emule : un succes de cache ne sort
 * pas sur le bus (SH7604 Hardware Manual, section 8). 1 = succes du modele a
 * etiquettes, l'appelant lit la Work RAM sans cout. 0 = tout le reste, dont
 * le defaut : chemin normal, cout inchange.
 *
 * Zero Divide : sans cela, chaque fetch et chaque lecture payait le
 * changement de rangee DRAM. Le fetch representait environ un quart du temps
 * des gros travaux de l'esclave, qui finissait moins d'une ligne apres
 * l'entree du maitre dans son attente (060050C0) : liste VDP1 courte,
 * combattants figes pendant le travelling de debut de match. */
static int SH2LegacyCacheHit(SH2_struct *context, u32 addr, u32 noReplaceBit)
{
   u32 page;
   if ((context == NULL) || yabsys.usecache || SH2FastTiming) return 0;
   if (!SH2LegacyFetchTiming || SH2LegacyBusTiming) return 0;
   if ((addr >> 29) || !(context->onchip.CCR & 0x01)) return 0;   /* CCR.CE */
   if (context->bp.nummemorybreakpoints != 0) return 0;
   page = (addr >> 16) & 0xFFF;
   if (!((page >= 0x600 && page <= 0x7FF) || (page >= 0x020 && page <= 0x02F))) return 0;
   return SH2FetchCacheAccess(context, addr,
                              (context->onchip.CCR & noReplaceBit) != 0);
}

/* Fetch dans la ROM du BIOS en zone cache quand le cache n'est pas emule mais
 * que le programme l'a active (CCR.CE = 1). Appele par FetchBios() (sh2int.c).
 * 1 = servi par le modele (succes gratuit, ou remplissage de ligne compte
 * ici) ; 0 = acces externe, a compter par l'appelant. Avant, ce cas etait
 * facture comme un cache coupe : le boot ROM, qui active son cache, payait
 * 7 cycles par instruction (sa boucle de 3600000 tours durait 2,4 s au lieu
 * d'environ 0,5 s, ecran noir).
 * Defaut : 16 octets sur l'aire 0 (bus 16 bits), 8 acces de 8 cycles
 * (Mednafen, ss/ss.c, "BIOS ROM"). */
#define SH2_FETCH_MISS_BIOSROM 64
int SH2BiosFetchCached(SH2_struct *context, u32 addr)
{
   const int noReplace = (context->onchip.CCR & 0x02) != 0;   /* CCR.ID */
   if (SH2LegacyFetchTiming || !(context->onchip.CCR & 0x01)) return 0;
   if (SH2FetchCacheAccess(context, addr, noReplace)) return 1;
   if (noReplace) return 0;
   context->cycles += SH2_FETCH_MISS_BIOSROM;
   return 1;
}

/* Lecture de donnees dans le meme modele (cache unifie) : voir le
 * commentaire avant SH2MappedMemoryReadByte(). */
static int SH2UnemulatedCacheDataPath(SH2_struct *context, u32 addr)
{
   u32 page;
   if ((context == NULL) || yabsys.usecache || SH2LegacyFetchTiming || SH2FastTiming) return 0;
   if ((addr >> 29) != 0) return 0;
   if ((context->onchip.CCR & 0x01) == 0) return 0;
   if (context->bp.nummemorybreakpoints != 0) return 0;
   page = (addr >> 16) & 0xFFF;
   if ((page >= 0x600) && (page <= 0x7FF)) return 1;
   if ((page >= 0x020) && (page <= 0x02F)) return 2;
   return 0;
}

/* Cout d'un remplissage de ligne apres un defaut. */
static INLINE void SH2UnemulatedCacheMiss(SH2_struct *context, u32 addr, int region)
{
   if (region == 1) {
      context->cycles += SH2_FETCH_MISS_HWRAM;
      lastHWRamBankCol = (addr >> 10) & 0x3FF;
   } else {
      context->cycles += SH2_FETCH_MISS_LWRAM;
      lastLWRamBankCol = (addr >> 11) & 0x1FF;
   }
   SH2ABusAccessFast(context, 1);
}

/* 1 = lecture traitee par le modele (succes, ou defaut avec remplissage de
 * ligne) : l'appelant lit la Work RAM sans autre cout. 0 = defaut sans
 * remplacement (CCR.OD = 1) : "the missed address data is read and
 * directly transferred to the CPU" (8.4.5), un seul acces externe ;
 * l'appelant reprend le chemin normal, qui en compte le cout. Avant, ce
 * cas etait facture comme un remplissage de ligne (7 / 56 cycles). */
static int SH2UnemulatedCacheDataRead(SH2_struct *context, u32 addr, int region)
{
   const int noReplace = (context->onchip.CCR & 0x04) != 0;   /* CCR.OD */
   if (SH2FetchCacheAccess(context, addr, noReplace)) {
      SH2ABusAccessFast(context, 0);
      return 1;
   }
   if (noReplace) return 0;
   SH2UnemulatedCacheMiss(context, addr, region);
   return 1;
}

/* Ecriture en zone cache : un succes met a jour le LRU (8.4.5) ; un defaut
 * d'ecriture n'alloue pas de ligne (8.4.2). Le cout de l'ecriture
 * immediate est compte par le chemin normal. Avant, les ecritures ne
 * touchaient pas le modele. */
static INLINE void SH2UnemulatedCacheWrite(SH2_struct *context, u32 addr)
{
   if (SH2UnemulatedCacheDataPath(context, addr) != 0)
      (void)SH2FetchCacheAccess(context, addr, 1);
}

u16 FASTCALL SH2FetchWord(SH2_struct *context, u32 addr)
{
#ifdef SH2_TRAP_ADDRESS_ERROR
   /* Instruction fetch at an odd PC. On hardware this is a CPU address error
      too; here the exec loop just did (PC >> 1) and quietly fetched the wrong
      instruction, which is one of the ways a game ends up wandering with
      nothing reported. */
   if ((addr & 1) && (context != NULL)) SH2AddressError(context, addr, 16, 0);
#endif
   /* Cache SH-2 active par le jeu (CCR.CE = 1) mais non emule
    * (yabsys.usecache = 0) : le fetch passe par le modele a etiquettes
    * (SH2FetchCacheAccess()). Succes : pas d'acces externe, aucun cycle.
    * Defaut : remplissage d'une ligne de 16 octets, sauf si CCR.ID = 1
    * (8.2 : les succes restent servis par le cache, un defaut est un
    * seul acces externe, compte par le chemin hors cache plus bas). Avant,
    * CCR.ID = 1 coupait tout le modele et chaque fetch, meme present en
    * cache, etait facture comme un acces externe. Les autres cas (cache
    * emule, CE = 0, zone cache-through, BIOS, cartouche) et les jeux de la
    * liste SH2LegacyFetchDBList restent sur le chemin normal. */
   if ((context != NULL) && !SH2LegacyFetchTiming && !SH2FastTiming && (yabsys.usecache == 0) &&
       ((addr >> 29) == 0) && (context->onchip.CCR & 0x01)) {
      const u32 page = (addr >> 16) & 0xFFF;
      const int region = ((page >= 0x600) && (page <= 0x7FF)) ? 1 :
                         ((page >= 0x020) && (page <= 0x02F)) ? 2 : 0;
      if (region != 0) {
         const int noReplace = (context->onchip.CCR & 0x02) != 0;   /* CCR.ID */
         if (SH2FetchCacheAccess(context, addr, noReplace)) {
            SH2ABusAccessFast(context, 0);
            return T2ReadWord((region == 1) ? HighWram : LowWram, addr & 0xFFFFF);
         }
         if (!noReplace) {
            SH2UnemulatedCacheMiss(context, addr, region);
            return T2ReadWord((region == 1) ? HighWram : LowWram, addr & 0xFFFFF);
         }
      }
   }
   if (SH2LegacyCacheHit(context, addr, 0x02)) {   /* CCR.ID */
      SH2ABusAccessFast(context, 0);
      return T2ReadWord((((addr >> 16) & 0xFFF) >= 0x600) ? HighWram : LowWram, addr & 0xFFFFF);
   }
   /* Fetch en Work RAM hors cache : cache-through (2xxxxxxx), ou zone cache
    * avec un cache inactif pour ce CPU (cacheOn = 0 : cache non emule, ou
    * emule mais CCR.CE = 0). C'est le chemin de chaque instruction quand le
    * jeu n'active pas le cache.
    *
    * Meme travail que SH2ReadWordRaw(), dans le meme ordre, sans le switch
    * ni les deux appels indirects : penalite DMAC (zone cache : seulement
    * avec le cache emule, comme SH2ReadWordRaw()), acces au bus CPU, puis
    * le gestionnaire Work RAM appele directement (suivi de rangee DRAM et
    * cycles inchanges). SH2WaitScuDmaOnABBus() n'est pas appele : la Work
    * RAM n'est ni sur l'A-bus ni sur le B-bus (ScuIsSH2ABBusAddress() vaut
    * 0). Le gestionnaire installe est compare au gestionnaire Work RAM :
    * un point d'arret memoire (qui le remplace) reprend le chemin normal. */
   if (context != NULL) {
      const u32 id = addr >> 29;
      if ((id == 0x1) || ((id == 0x0) && !context->cacheOn)) {
         const u32 page = (addr >> 16) & 0xFFF;
         if (ReadWordList[page] == HighWramMemoryReadWord) {
            if ((id == 0x1) || yabsys.usecache) SH2DMABusPenaltyFast(context);
            SH2ABusAccessFast(context, 1);
            /* Cache emule : un fetch en Work RAM-H hors cache (cache-through,
               ou CCR.CE = 0) est un acces externe a la SDRAM. Mednafen
               (ss/sh7095.inc, SH7095_BSC_BusRead, CS3) le compte 7 cycles ;
               Kronos n'en comptait qu'un (plus 2 a un changement de rangee
               DRAM, HighWramMemoryReadWord()). On ajoute les 6 manquants.

               Virtua Fighter (Europe, MK_8100550, emulation du cache forcee
               par SH2CacheDBList, db.c) : chaque travail de l'esclave
               (0601B124) commence par vider son cache (0607AD70 : CCR.CE = 0,
               puis 256 ecritures du tableau d'adresses en environ 800
               instructions, lues hors cache). Il ecrit ensuite 4.0 et 7.0
               dans les variables 0609EA40 / 0609EA44, partagees avec le
               maitre, et les relit 6 instructions plus loin pour calculer
               l'echelle du sol du ring (0601B388-0601B396, division
               060069B8). La purge durait ~800 cycles au lieu de ~5600 :
               l'esclave arrivait a cette sequence au moment ou le maitre
               ecrit 0609EA40 (06028234). Sa relecture, qui manque le cache
               vide, lisait la valeur du maitre (C0H, C55H, CE0H... au lieu
               de 40000H) : echelle aberrante, sol projete hors de l'ecran,
               ring absent 1 a 4 images pendant les coups.

               Limite au cache emule (yabsys.usecache) : sans emulation, le
               modele a etiquettes et les temps actuels sont gardes (Space
               Jam et Zero Divide dependent de ces temps, SH2LegacyFetchDBList
               dans db.c). */
            if (yabsys.usecache) context->cycles += 6;
            return HighWramMemoryReadWord(context, *(MemoryBuffer[page]), addr);
         }
         if (ReadWordList[page] == LowWramMemoryReadWord) {
            if ((id == 0x1) || yabsys.usecache) SH2DMABusPenaltyFast(context);
            SH2ABusAccessFast(context, 1);
            return LowWramMemoryReadWord(context, *(MemoryBuffer[page]), addr);
         }
      }
   }
   return SH2ReadWordRaw(context, addr, 1);
}

u32 FASTCALL DMAMappedMemoryReadLong(u32 addr)
{
  return ReadLongList[(addr >> 16) & 0xFFF](NULL, *(MemoryBuffer[(addr >> 16) & 0xFFF]), addr);
}

#ifdef HAVE_SH2TRACE
u32 FASTCALL SH2MappedMemoryReadLongRaw(SH2_struct *context, u32 addr)
#else
u32 FASTCALL SH2MappedMemoryReadLong(SH2_struct *context, u32 addr)
#endif
{
  SH2ExtBusCost(context, addr, 4, 0);
  int id = addr >> 29;
  if (context == NULL) id =1;
#ifdef SH2_TRAP_ADDRESS_ERROR
   if ((addr & 3) && (context != NULL)) SH2AddressError(context, addr, 32, 0);
#endif
#ifdef SH2_HANG_WATCH
   if ((context != NULL) && context->hangWatch.armed) SH2HangWatchLogRead(context, addr);
#endif
  switch (id)
   {
      case 0x1: //0x0 no cache
      {
        SH2DMABusPenaltyFast(context);   /* acces externe (cache-through) */
        SH2ABusAccessFast(context, 1); //When cpu access CPU-BUs at the same time as SCU, there might be a penalty
        SH2WaitScuDmaOnABBus(context, addr);
        return ReadLongList[(addr >> 16) & 0xFFF](context, *(MemoryBuffer[(addr >> 16) & 0xFFF]), addr);
      }
      case 0x0:
      {
         /* Cache emule mais desactive (CE = 0) : chaque lecture est un acces
            externe. Cache actif : seuls les defauts le sont (CacheFetch()).
            Sans emulation du cache, avec CCR.CE = 1 : la Work RAM passe par
            le modele a etiquettes (succes gratuit) ; les jeux de
            SH2LegacyFetchDBList qui gardent aussi l'ancien cout de bus
            paient toujours le changement de rangee DRAM. */
         {
           const int region = SH2UnemulatedCacheDataPath(context, addr);
           if ((region != 0) && SH2UnemulatedCacheDataRead(context, addr, region)) {
             const int hit = region;
             return T2ReadLong((hit == 1) ? HighWram : LowWram, addr & 0xFFFFF);
           }
         }
         if (SH2LegacyCacheHit(context, addr, 0x04)) {   /* CCR.OD */
           SH2ABusAccessFast(context, 0);
           return T2ReadLong((((addr >> 16) & 0xFFF) >= 0x600) ? HighWram : LowWram, addr & 0xFFFFF);
         }
         if (yabsys.usecache && !context->cacheOn) SH2DMABusPenaltyFast(context);
        if (context->cacheOn) SH2ABusAccessFast(context, 0);
        else SH2ABusAccessFast(context, 1);
        if (!context->cacheOn) SH2WaitScuDmaOnABBus(context, addr);
           return context->cacheOn
                   ? CacheReadLongList[(addr >> 16) & 0xFFF](context, *(MemoryBuffer[(addr >> 16) & 0xFFF]), addr)
                   : ReadLongList[(addr >> 16) & 0xFFF](context, *(MemoryBuffer[(addr >> 16) & 0xFFF]), addr);
      }
      case 0x2:
      case 0x5:
         return 0xFFFFFFFF;
      case 0x3:
      {
         // Address Array
         return AddressArrayReadLong(context, addr);
      }
      case 0x4:
         /* 80000000-9FFFFFFF : miroir du tableau de donnees, voir
            SH2MappedMemoryReadByte(). */
      case 0x6:
         // Data Array
       CACHE_LOG("Data Long R %x\n", addr);
         return DataArrayReadLong(context, addr);
      case 0x7:
      {
         if (addr >= 0xFFFFFE00)
         {
            // Onchip modules
            addr &= 0x1FF;
            return OnchipReadLong(context, addr);
         }
         else if (addr >= 0xFFFF8000 && addr < 0xFFFFC000)
         {
            // SDRAM
         }
         else
         {
            // Garbage data
         }
         break;
      }
      default:
      {
LOG("Unhandled SH2 Long R %x %d\n", addr,(addr >> 29));
         return UnhandledMemoryReadLong(context, *(MemoryBuffer[(addr >> 16) & 0xFFF]), addr);
      }
   }
   return 0;
}

void FASTCALL DMAMappedMemoryWriteByte(u32 addr, u8 val)
{
  /* SH2WriteNotify() notifie deja les deux CPU : un seul appel. */
  SH2WriteNotify(MSH2, addr, 1);
    WriteByteList[(addr >> 16) & 0xFFF](NULL, *(MemoryBuffer[(addr >> 16) & 0xFFF]), addr, val);
}

#ifdef HAVE_SH2TRACE
void FASTCALL SH2MappedMemoryWriteByteRaw(SH2_struct *context, u32 addr, u8 val)
#else
void FASTCALL SH2MappedMemoryWriteByte(SH2_struct *context, u32 addr, u8 val)
#endif
{
   SH2ExtBusCost(context, addr, 1, 1);
   int id = addr >> 29;
   if (context == NULL) id =1;
   SH2WriteNotify(context, addr, 1);
   /* Ecriture en zone cache (write-through) ou cache-through : acces au bus
      externe (vol de cycles DMAC, voir SH2DMABusPenalty()). */
   if ((id == 0x0) || (id == 0x1)) {
     SH2DMABusPenaltyFast(context);
     SH2WaitScuDmaOnABBus(context, addr);
   }
   switch (id)
   {
      case 0x1:
      {
        SH2ABusAccessFast(context, 1); //When cpu access CPU-BUs at the same time as SCU, there might be a penalty
        WriteByteList[(addr >> 16) & 0xFFF](context, *(MemoryBuffer[(addr >> 16) & 0xFFF]), addr, val);
        return;
      }
      case 0x0:
      {
        CACHE_LOG("wb %x %x\n", addr, addr >> 29);
        SH2UnemulatedCacheWrite(context, addr);   /* LRU sur succes (8.4.5) */
        if (context->cacheOn) SH2ABusAccessFast(context, 0);
        else SH2ABusAccessFast(context, 1);
         if (context->cacheOn)
            CacheWriteByteList[(addr >> 16) & 0xFFF](context, *(MemoryBuffer[(addr >> 16) & 0xFFF]), addr, val);
         else
            WriteByteList[(addr >> 16) & 0xFFF](context, *(MemoryBuffer[(addr >> 16) & 0xFFF]), addr, val);
         return;
      }

      case 0x2:
      {
         // Purge Area
         SH2FetchCachePurgeLine(context, addr);
         CacheInvalidate(context, addr);
         return;
      }

      case 0x4:
         /* 80000000-9FFFFFFF : miroir du tableau de donnees, voir
            SH2MappedMemoryReadByte(). */
      case 0x6:
         // Data Array
         DataArrayWriteByte(context, addr, val);
         return;
      case 0x7:
      {
         if (addr >= 0xFFFFFE00)
         {
            // Onchip modules
            addr &= 0x1FF;
            OnchipWriteByte(context, addr, val);
            return;
         }
         else if (addr >= 0xFFFF8000 && addr < 0xFFFFC000)
         {
            // SDRAM
         }
         else
         {
            // Garbage data
         }
         return;
      }
      default:
      {
LOG("Unhandled Byte W %x\n", addr);
         UnhandledMemoryWriteByte(context, *(MemoryBuffer[(addr >> 16) & 0xFFF]), addr, val);
         return;
      }
   }
}

void FASTCALL DMAMappedMemoryWriteWord(u32 addr, u16 val)
{
  /* SH2WriteNotify() notifie deja les deux CPU : un seul appel. */
  SH2WriteNotify(MSH2, addr, 2);
  WriteWordList[(addr >> 16) & 0xFFF](NULL, *(MemoryBuffer[(addr >> 16) & 0xFFF]), addr, val);
}

#ifdef HAVE_SH2TRACE
void FASTCALL SH2MappedMemoryWriteWordRaw(SH2_struct *context, u32 addr, u16 val)
#else
void FASTCALL SH2MappedMemoryWriteWord(SH2_struct *context, u32 addr, u16 val)
#endif
{
   SH2ExtBusCost(context, addr, 2, 1);
   int id = addr >> 29;
   if (context == NULL) id =1;
#ifdef SH2_TRAP_ADDRESS_ERROR
   if ((addr & 1) && (context != NULL)) SH2AddressError(context, addr, 16, 1);
#endif
   SH2WriteNotify(context, addr, 2);
   /* Ecriture en zone cache (write-through) ou cache-through : acces au bus
      externe (vol de cycles DMAC, voir SH2DMABusPenalty()). */
   if ((id == 0x0) || (id == 0x1)) {
     SH2DMABusPenaltyFast(context);
     SH2WaitScuDmaOnABBus(context, addr);
   }
   switch (id)
   {
      case 0x1:
      {
        SH2ABusAccessFast(context, 1); //When cpu access CPU-BUs at the same time as SCU, there might be a penalty
        WriteWordList[(addr >> 16) & 0xFFF](context, *(MemoryBuffer[(addr >> 16) & 0xFFF]), addr, val);
        return;
      }
      case 0x0:
      {
CACHE_LOG("ww %x %x\n", addr, addr >> 29);
         // Cache/Non-Cached
         SH2UnemulatedCacheWrite(context, addr);   /* LRU sur succes (8.4.5) */
         if (context->cacheOn) SH2ABusAccessFast(context, 0);
         else SH2ABusAccessFast(context, 1);
         if (context->cacheOn)
            CacheWriteWordList[(addr >> 16) & 0xFFF](context, *(MemoryBuffer[(addr >> 16) & 0xFFF]), addr, val);
         else
            WriteWordList[(addr >> 16) & 0xFFF](context, *(MemoryBuffer[(addr >> 16) & 0xFFF]), addr, val);
         return;
      }

      case 0x2:
      {
         // Purge Area
         SH2FetchCachePurgeLine(context, addr);
         CacheInvalidate(context, addr);
         return;
      }

      case 0x4:
         /* 80000000-9FFFFFFF : miroir du tableau de donnees, voir
            SH2MappedMemoryReadByte(). */
      case 0x6:
         // Data Array

         DataArrayWriteWord(context, addr, val);
         return;
      case 0x7:
      {
         if ((addr >= 0xFFFFFE00) && (context != NULL))
         {
            // Onchip modules
            addr &= 0x1FF;
            OnchipWriteWord(context, addr, val);
            return;
         }
         else if (addr >= 0xFFFF8000 && addr < 0xFFFFC000)
         {
            // SDRAM setup
         }
         else
         {
            // Garbage data
         }
         return;
      }
      default:
      {
LOG("Unhandled Word W %x\n", addr);
         UnhandledMemoryWriteWord(context, *(MemoryBuffer[(addr >> 16) & 0xFFF]), addr, val);
         return;
      }
   }
}

void FASTCALL DMAMappedMemoryWriteLong(u32 addr, u32 val)
{
  /* SH2WriteNotify() notifie deja les deux CPU : un seul appel. */
  SH2WriteNotify(MSH2, addr, 4);
  WriteLongList[(addr >> 16) & 0xFFF](NULL, *(MemoryBuffer[(addr >> 16) & 0xFFF]), addr, val);
}

#ifdef HAVE_SH2TRACE
void FASTCALL SH2MappedMemoryWriteLongRaw(SH2_struct *context, u32 addr, u32 val)
#else
void FASTCALL SH2MappedMemoryWriteLong(SH2_struct *context, u32 addr, u32 val)
#endif
{
   SH2ExtBusCost(context, addr, 4, 1);
   int id = addr >> 29;
   if (context == NULL) id =1;
#ifdef SH2_TRAP_ADDRESS_ERROR
   if ((addr & 3) && (context != NULL)) SH2AddressError(context, addr, 32, 1);
#endif
   SH2WriteNotify(context, addr, 4);
   /* Ecriture en zone cache (write-through) ou cache-through : acces au bus
      externe (vol de cycles DMAC, voir SH2DMABusPenalty()). */
   if ((id == 0x0) || (id == 0x1)) {
     SH2DMABusPenaltyFast(context);
     SH2WaitScuDmaOnABBus(context, addr);
   }
   switch (id)
   {
      case 0x1:
      {
        SH2ABusAccessFast(context, 1); //When cpu access CPU-BUs at the same time as SCU, there might be a penalty
        WriteLongList[(addr >> 16) & 0xFFF](context, *(MemoryBuffer[(addr >> 16) & 0xFFF]), addr, val);
        return;
      }
      case 0x0:
      {
CACHE_LOG("wl %x %x\n", addr, addr >> 29);
         // Cache/Non-Cached
         SH2UnemulatedCacheWrite(context, addr);   /* LRU sur succes (8.4.5) */
         if (context->cacheOn) SH2ABusAccessFast(context, 0);
         else SH2ABusAccessFast(context, 1);
         if (context->cacheOn)
            CacheWriteLongList[(addr >> 16) & 0xFFF](context, *(MemoryBuffer[(addr >> 16) & 0xFFF]), addr, val);
         else
            WriteLongList[(addr >> 16) & 0xFFF](context, *(MemoryBuffer[(addr >> 16) & 0xFFF]), addr, val);
         return;
      }
      case 0x2:
      {
         // Purge Area
         SH2FetchCachePurgeLine(context, addr);
         CacheInvalidate(context, addr);
         return;
      }
      case 0x3:
      {
         // Address Array
         AddressArrayWriteLong(context, addr, val);
         return;
      }
      case 0x4:
         /* 80000000-9FFFFFFF : miroir du tableau de donnees, voir
            SH2MappedMemoryReadByte(). */
      case 0x6:

         // Data Array
         DataArrayWriteLong(context, addr, val);
         return;
      case 0x7:
      {
         if (addr >= 0xFFFFFE00)
         {
            // Onchip modules
            addr &= 0x1FF;
            OnchipWriteLong(context, addr, val);
            return;
         }
         else if (addr >= 0xFFFF8000 && addr < 0xFFFFC000)
         {
            // SDRAM
         }
         else
         {
            // Garbage data
         }
         return;
      }
      default:
      {
LOG("Unhandled Long W %x\n", addr);
         UnhandledMemoryWriteLong(context, *(MemoryBuffer[(addr >> 16) & 0xFFF]), addr, val);
         return;
      }
   }
}

//////////////////////////////////////////////////////////////////////////////

int MemDebugBlockUsage(int kind, u32 blockSize, u8 *out, int maxBlocks, u32 *totalBytes)
{
   const u8 *mem = NULL;
   u32 size = 0, b, nb;

   if (totalBytes) *totalBytes = 0;
   switch (kind) {
      case 0: mem = HighWram; size = 0x100000; break;
      case 1: mem = LowWram; size = 0x100000; break;
      case 2: mem = SoundRam; size = 0x80000; break;
      case 4: mem = Vdp2Ram; size = 0x80000; break;
      case 3:
         if (CartridgeArea != NULL && CartridgeArea->dram != NULL) {
            if (CartridgeArea->carttype == CART_DRAM8MBIT) { mem = CartridgeArea->dram; size = 0x100000; }
            else if (CartridgeArea->carttype == CART_DRAM32MBIT) { mem = CartridgeArea->dram; size = 0x400000; }
         }
         break;
      default: break;
   }
   if (mem == NULL || out == NULL || blockSize < 4 || (blockSize & (blockSize - 1)) != 0)
      return 0;
   if (totalBytes) *totalBytes = size;
   nb = size / blockSize;
   if ((int)nb > maxBlocks) nb = (u32)maxBlocks;
   for (b = 0; b < nb; b++) {
      const u32 *p = (const u32 *)(mem + (size_t)b * blockSize);
      const u32 words = blockSize / 4;
      u32 i, nz = 0;
      for (i = 0; i < words; i++)
         if (p[i] != 0) nz++;
      out[b] = (u8)((nz * 100 + words / 2) / words);
   }
   return (int)nb;
}

int MappedMemoryLoad(SH2_struct *sh, const char *filename, u32 addr)
{
   FILE *fp;
   long filesize;
   u8 *buffer;
   u32 i;
   size_t num_read = 0;

   if (!filename)
      return -1;

   if ((fp = fopen(filename, "rb")) == NULL)
      return -1;

   // Calculate file size
   fseek(fp, 0, SEEK_END);
   filesize = ftell(fp);

   if (filesize <= 0)
   {
      YabSetError(YAB_ERR_FILEREAD, filename);
      fclose(fp);
      return -1;//error
   }

   fseek(fp, 0, SEEK_SET);

   if ((buffer = (u8 *)malloc(filesize)) == NULL)
   {
      fclose(fp);
      return -2;
   }

   num_read = fread((void *)buffer, 1, filesize, fp);
   fclose(fp);

   /* Seuls les octets reellement lus sont ecrits : une lecture incomplete
      ecrivait la fin du tampon malloc() non initialisee en memoire. */
   if (num_read != (size_t)filesize)
   {
      YabSetError(YAB_ERR_FILEREAD, filename);
      free(buffer);
      return -1;
   }

   for (i = 0; i < (u32)num_read; i++)
      SH2MappedMemoryWriteByte(sh, addr+i, buffer[i]);
   SH2WriteNotify(sh, addr, (u32)num_read);

   free(buffer);

   return 0;
}

/* ---------------------------------------------------------------------------
 * Executables CPE (SN Systems / Cross Products, "PsyQ" pour SH-2)
 *
 * Aucune documentation Sega du workspace ne decrit ce format : c'est celui de
 * l'editeur de liens SN (PSYLINK) et du debogueur SN pour les kits Saturn,
 * le meme que sur PlayStation. Structure verifiee sur un fichier reel
 * (TEST.CPE, 202062 octets, 1020 blocs de chargement) :
 *
 *   "CPE" 01                      signature + version
 *   puis une suite de blocs, 1 octet de type :
 *     00                          fin du fichier
 *     01 addr(4) len(4) data(len) chargement de len octets a addr
 *     02 addr(4)                  adresse d'execution (PsyQ)
 *     03 reg(2) val(4)            initialisation d'un registre
 *     04 reg(2) val(2)            idem, valeur sur 2 octets   (PsyQ)
 *     05 reg(2) val(1)            idem, valeur sur 1 octet    (PsyQ)
 *     06 reg(2) val(3)            idem, valeur sur 3 octets   (PsyQ)
 *     07 val(4)                   espace de travail, ignore   (PsyQ)
 *     08 unit(1)                  choix du processeur cible
 *
 * Les champs d'en-tete (adresses, tailles, registres, valeurs) sont en
 * PETIT-boutiste (format de l'outil PC) ; les donnees chargees sont l'image
 * memoire SH-2, donc grand-boutiste, et sont copiees telles quelles.
 *
 * Registre 0058H = PC : dans TEST.CPE, 03 0058 0600FF18 designe un bloc de
 * code qui commence par mov.l @(2C,PC),R15 (R15 = 060FFC00), ldc R0,SR
 * (SR = F0H) puis jmp @R3 vers main : c'est le point d'entree du crt0.
 * Les autres numeros de registre SN ne sont pas documentes ici : ils sont
 * signales dans le journal et ignores. Les types 02 et 04 a 07 viennent de
 * la variante PlayStation du format et n'apparaissent pas dans TEST.CPE.
 * ------------------------------------------------------------------------- */

#define CPE_REG_SH2_PC 0x0058

static u32 CpeLe(const u8 *p, int n)
{
   u32 v = 0;
   int i;
   for (i = n - 1; i >= 0; i--)
      v = (v << 8) | p[i];
   return v;
}

/* sh == NULL : verification seule, rien n'est ecrit en memoire.
   Renvoie 0 si le fichier est complet et bien forme, -3 sinon. */
static int CpeWalk(SH2_struct *sh, const u8 *buf, size_t size, u32 *pc, int *havepc)
{
   size_t p = 4;

   if (size < 4 || memcmp(buf, "CPE\x01", 4) != 0)
      return -3;

   for (;;)
   {
      u8 type;

      if (p >= size)
         return -3; /* pas de bloc de fin : fichier tronque */
      type = buf[p++];

      switch (type)
      {
         case 0x00:
            return 0;

         case 0x01:
         {
            u32 addr, len, i;
            if (size - p < 8)
               return -3;
            addr = CpeLe(buf + p, 4);
            len = CpeLe(buf + p + 4, 4);
            p += 8;
            if ((size - p) < (size_t)len)
               return -3;
            if (sh != NULL && len != 0)
            {
               for (i = 0; i < len; i++)
                  SH2MappedMemoryWriteByte(sh, addr + i, buf[p + i]);
               SH2WriteNotify(sh, addr, len);
            }
            p += len;
            break;
         }

         case 0x02:
            if (size - p < 4)
               return -3;
            *pc = CpeLe(buf + p, 4);
            *havepc = 1;
            p += 4;
            break;

         case 0x03:
         case 0x04:
         case 0x05:
         case 0x06:
         {
            const int n = (type == 0x03) ? 4 : (type == 0x04) ? 2 : (type == 0x05) ? 1 : 3;
            u32 reg, val;
            if (size - p < (size_t)(2 + n))
               return -3;
            reg = CpeLe(buf + p, 2);
            val = CpeLe(buf + p + 2, n);
            p += 2 + n;
            if (reg == CPE_REG_SH2_PC)
            {
               *pc = val;
               *havepc = 1;
            }
            else if (sh != NULL)
               LOG("CPE: registre %04X = %08X ignore\n", reg, val);
            break;
         }

         case 0x07:
            if (size - p < 4)
               return -3;
            p += 4;
            break;

         case 0x08:
            if (size - p < 1)
               return -3;
            if (sh != NULL && buf[p] != 0)
               LOG("CPE: unite %d (charge sur le SH-2 maitre)\n", buf[p]);
            p += 1;
            break;

         default:
            LOG("CPE: bloc de type %02X inconnu a l'offset %X\n", type, (unsigned)(p - 1));
            return -3;
      }
   }
}

static int CpeReadFile(const char *filename, u8 **out, size_t *outsize)
{
   FILE *fp;
   long filesize;
   u8 *buffer;

   *out = NULL;
   *outsize = 0;

   if (!filename || (fp = fopen(filename, "rb")) == NULL)
      return -1;

   fseek(fp, 0, SEEK_END);
   filesize = ftell(fp);
   fseek(fp, 0, SEEK_SET);

   if (filesize <= 0)
   {
      fclose(fp);
      return -1;
   }

   if ((buffer = (u8 *)malloc(filesize)) == NULL)
   {
      fclose(fp);
      return -2;
   }

   if (fread(buffer, 1, filesize, fp) != (size_t)filesize)
   {
      fclose(fp);
      free(buffer);
      return -1;
   }
   fclose(fp);

   *out = buffer;
   *outsize = (size_t)filesize;
   return 0;
}

int MappedMemoryIsCpe(const char *filename)
{
   FILE *fp;
   u8 magic[4];
   int ret = 0;

   if (!filename || (fp = fopen(filename, "rb")) == NULL)
      return 0;
   if (fread(magic, 1, 4, fp) == 4 && memcmp(magic, "CPE\x01", 4) == 0)
      ret = 1;
   fclose(fp);
   return ret;
}

int MappedMemoryLoadCpe(SH2_struct *sh, const char *filename, u32 *pc, int *havepc)
{
   u8 *buffer;
   size_t size;
   u32 entry = 0;
   int found = 0;
   int ret;

   if ((ret = CpeReadFile(filename, &buffer, &size)) != 0)
      return ret;

   /* Verification complete avant toute ecriture : un fichier tronque ou
      inconnu ne laisse pas la memoire a moitie chargee. */
   ret = CpeWalk(NULL, buffer, size, &entry, &found);
   if (ret == 0)
   {
      entry = 0;
      found = 0;
      ret = CpeWalk(sh, buffer, size, &entry, &found);
   }
   free(buffer);

   if (ret != 0)
      return ret;
   if (pc)
      *pc = entry;
   if (havepc)
      *havepc = found;
   return 0;
}

/* Chargement d'un programme, avec ou sans lancement.

   run = 0 : simple copie en memoire (binaire brut a addr, ou blocs du CPE a
             leurs adresses), la machine continue la ou elle en etait.
   run = 1 : comme MappedMemoryLoadExec() de Yabause : reset sans disque
             (YabauseResetNoLoad), mise en place de l'etat laisse par le BIOS
             (YabauseSpeedySetup : table des vecteurs et fonctions systeme en
             06000000H, SCU/SMPC/VDP dans leur etat de sortie du BIOS), copie
             du programme puis PC du SH-2 maitre = point d'entree (celui du
             CPE, sinon addr). Le SH-2 esclave reste arrete.

   Le format est reconnu a sa signature, pas a l'extension.
   Retour : 0, -1 lecture, -2 memoire, -3 CPE mal forme, -4 CPE sans point
   d'entree (run = 1 seulement). En cas d'erreur la machine n'est pas
   reinitialisee. */
int MappedMemoryLoadExec(SH2_struct *sh, const char *filename, u32 addr, int run, u32 *entry)
{
   u32 pc = addr;
   int ret;

   if (sh == NULL)
      return -1;

   if (MappedMemoryIsCpe(filename))
   {
      u8 *buffer;
      size_t size;
      u32 cpepc = 0;
      int havepc = 0;

      if ((ret = CpeReadFile(filename, &buffer, &size)) != 0)
         return ret;
      ret = CpeWalk(NULL, buffer, size, &cpepc, &havepc);
      if (ret == 0 && run && !havepc)
         ret = -4;
      if (ret != 0)
      {
         free(buffer);
         return ret;
      }

      if (run)
      {
         YabauseResetNoLoad();
         YabauseSpeedySetup();
      }
      cpepc = 0;
      havepc = 0;
      ret = CpeWalk(sh, buffer, size, &cpepc, &havepc);
      free(buffer);
      if (ret != 0)
         return ret;
      pc = cpepc;
   }
   else
   {
      FILE *fp;
      if (!filename || (fp = fopen(filename, "rb")) == NULL)
         return -1;
      fclose(fp);

      if (run)
      {
         YabauseResetNoLoad();
         YabauseSpeedySetup();
      }
      if ((ret = MappedMemoryLoad(sh, filename, addr)) != 0)
         return ret;
   }

   if (run)
   {
      SH2GetRegisters(sh, &sh->regs);
      sh->regs.PC = pc;
      SH2SetRegisters(sh, &sh->regs);
   }

   if (entry)
      *entry = pc;
   return 0;
}

//////////////////////////////////////////////////////////////////////////////

int MappedMemorySave(SH2_struct *sh, const char *filename, u32 addr, u32 size)
{
   FILE *fp;
   u8 *buffer;
   u32 i;

   if (!filename)
      return -1;

   if ((fp = fopen(filename, "wb")) == NULL)
      return -1;

   if ((buffer = (u8 *)malloc(size)) == NULL)
   {
      fclose(fp);
      return -2;
   }

   for (i = 0; i < size; i++)
      buffer[i] = SH2MappedMemoryReadByte(sh, addr+i);

   fwrite((void *)buffer, 1, size, fp);
   fclose(fp);
   free(buffer);

   return 0;
}

/* Les points d'accroche de la bibliotheque de sauvegarde sont des adresses de
   la ROM BIOS : 00000000H-000FFFFFH, ou son miroir sans cache
   20000000H-200FFFFFH (les 3 bits de poids fort de l'adresse SH-2 ne
   choisissent que le mode de cache). Le test ne portait que sur les 20 bits
   faibles : appelee depuis SH2undecoded() pour toute instruction invalide,
   cette fonction prenait par exemple une instruction invalide en 0607D600H
   pour BUP_Init, ou en 06000390H pour BUP_Write, meme avec le vrai BIOS. */
static int BackupIsBiosArea(u32 addr) {
   return (addr & 0x1FF00000) == 0;
}

int BackupHandled(SH2_struct * sh, u32 addr) {
   if (!BackupIsBiosArea(addr))
     return 0;
   if ((addr & 0xFFFFF) == 0x7d600) {
     if (sh == NULL) return 1;
     BiosBUPInit(sh);
     return 1;
   }
   if (((addr & 0xFFFFF) >= 0x0384 && (addr & 0xFFFFF) <= 0x03A8) || ((addr & 0xFFFFF) == 0x358) ) {
     if (sh == NULL) return 1;
     return BiosHandleFunc(sh); //replace by NOP
   }
   return 0;
}

int isBackupHandled(u32 addr) {
   return BackupIsBiosArea(addr) && ( ((addr & 0xFFFFF) == 0x7d600) || (((addr & 0xFFFFF) >= 0x0384 && (addr & 0xFFFFF) <= 0x03A8) || ((addr & 0xFFFFF) == 0x358) ));
}

/* ---------------------------------------------------------------------------
 * Fichiers de sauvegarde (RAM interne et cartouche de sauvegarde).
 *
 * Deux defauts faisaient perdre toutes les sauvegardes :
 *
 * 1. Ecriture non atomique. T123Save() ouvre le fichier en "wb+", ce qui le
 *    vide, puis ecrit tout (8 Mo en mode "extended") ; elle est appelee apres
 *    chaque BUP_Write. Un arret pendant l'ecriture (fermeture, plantage,
 *    disque plein, antivirus ou synchronisation cloud qui bloque le fichier)
 *    laissait un fichier tronque. Au lancement suivant, BackupInit() voyait
 *    une taille ni standard ni etendue et FORMATAIT la memoire, puis
 *    l'ecrivait par-dessus : tout etait perdu.
 *    Correction : ecriture dans "<fichier>.tmp", puis la version precedente
 *    devient "<fichier>.bak" et le .tmp prend la place du fichier.
 *
 * 2. Echec de lecture = formatage. Si le fichier existait mais ne se lisait
 *    pas (verrouille, taille fausse, lecture incomplete), la memoire etait
 *    formatee et ce contenu vide remplacait le fichier a la premiere
 *    ecriture. Correction : on essaie "<fichier>.bak" ; sinon le fichier
 *    illisible est mis de cote ("<fichier>.bad-<date>") avant de repartir
 *    d'une memoire formatee, et un fichier present mais impossible a ouvrir
 *    n'est jamais remplace pendant la session.
 * ------------------------------------------------------------------------- */

static int BackupFileExists(const char *filename)
{
   struct stat sb;
   if ((filename == NULL) || (filename[0] == 0))
      return 0;
   return (stat(filename, &sb) == 0);
}

static char *BackupFileName(const char *filename, const char *suffix)
{
   size_t len = strlen(filename) + strlen(suffix) + 1;
   char *name = (char *)malloc(len);
   if (name != NULL)
      snprintf(name, len, "%s%s", filename, suffix);
   return name;
}

static char *BackupStampedName(const char *filename, const char *tag)
{
   char stamp[64];
   time_t now = time(NULL);
   struct tm *t = localtime(&now);
   if (t != NULL)
      strftime(stamp, sizeof(stamp), "%Y%m%d-%H%M%S", t);
   else
      snprintf(stamp, sizeof(stamp), "%lu", (unsigned long)now);
   {
      char suffix[96];
      snprintf(suffix, sizeof(suffix), ".%s-%s", tag, stamp);
      return BackupFileName(filename, suffix);
   }
}

/* Ecrit 'size' octets de 'mem' (memoire T1, octet par octet) dans 'name'.
 * Rend 0 si tout a ete ecrit et le fichier ferme sans erreur. */
static int BackupWriteRaw(const u8 *mem, u32 size, const char *name)
{
   FILE *fp;
   u8 *buffer;
   u32 i;
   int ok;

   if ((buffer = (u8 *)malloc(size)) == NULL)
      return -1;
   for (i = 0; i < size; i++)
      buffer[i] = T1ReadByte((u8 *)mem, i);

   if ((fp = fopen(name, "wb")) == NULL) {
      free(buffer);
      return -1;
   }
   ok = (fwrite(buffer, 1, size, fp) == size);
   ok = (fflush(fp) == 0) && ok;
   ok = (fclose(fp) == 0) && ok;
   free(buffer);
   return ok ? 0 : -1;
}

/* Sauvegarde atomique. Rend 0 si rien n'est a ecrire (pas de fichier) ou
 * si l'ecriture a reussi. */
int BackupSaveFile(const u8 *mem, u32 size, const char *filename)
{
   char *tmp, *bak;
   int ret = -1;

   if ((mem == NULL) || (filename == NULL) || (filename[0] == 0))
      return 0;

   tmp = BackupFileName(filename, ".tmp");
   bak = BackupFileName(filename, ".bak");
   if ((tmp == NULL) || (bak == NULL))
      goto end;

   if (BackupWriteRaw(mem, size, tmp) != 0) {
      remove(tmp);
      YuiMsg("Backup RAM: can not write %s, %s left untouched\n", tmp, filename);
      goto end;
   }

   /* La version precedente devient le .bak (seulement si elle existe : un
    * fichier mis de cote par BackupLoadFile() ne doit pas faire perdre un
    * .bak valide). rename() ne remplace pas une destination existante sous
    * Windows, d'ou le remove() prealable. */
   if (BackupFileExists(filename)) {
      remove(bak);
      if (rename(filename, bak) != 0) {
         /* Impossible de deplacer l'ancien fichier (verrouille ?) : on ne
          * le detruit pas, la sauvegarde sera retentee plus tard. */
         YuiMsg("Backup RAM: can not rename %s, save postponed\n", filename);
         remove(tmp);
         goto end;
      }
   }
   if (rename(tmp, filename) != 0) {
      YuiMsg("Backup RAM: can not rename %s to %s\n", tmp, filename);
      /* On remet l'ancienne version en place. */
      rename(bak, filename);
      goto end;
   }
   ret = 0;

end:
   free(tmp);
   free(bak);
   return ret;
}

/* Copie de securite horodatee du contenu en memoire ("<fichier>.<tag>-<date>"). */
void BackupDumpCopy(const u8 *mem, u32 size, const char *filename, const char *tag)
{
   char *name;
   if ((mem == NULL) || (filename == NULL) || (filename[0] == 0))
      return;
   if ((name = BackupStampedName(filename, tag)) == NULL)
      return;
   if (BackupWriteRaw(mem, size, name) == 0)
      YuiMsg("Backup RAM: copy of the previous content kept in %s\n", name);
   else
      remove(name);
   free(name);
}

static int BackupLoadExact(u8 *mem, u32 size, const char *name, int exact)
{
   int fsize = TSize(name);
   if (fsize < 0)
      return -1;
   if (exact && ((u32)fsize != size))
      return -1;
   return T123Load(mem, size, 1, name);
}

/* Charge la memoire de sauvegarde.
 *   0  : chargee depuis le fichier ;
 *   1  : chargee depuis "<fichier>.bak" (le fichier est a reecrire) ;
 *  -1  : aucun fichier valide, l'appelant formate ; un fichier illisible a
 *        ete mis de cote ;
 *  -2  : le fichier existe mais ne peut pas etre ouvert (verrouille) : NE
 *        PAS l'ecraser pendant cette session.
 * exact : la taille du fichier doit etre exactement 'size'. */
int BackupLoadFile(u8 *mem, u32 size, const char *filename, int exact)
{
   char *bak, *bad;
   int ret;

   if ((filename == NULL) || (filename[0] == 0))
      return -1;

   if (!BackupFileExists(filename)) {
      /* Plus de fichier principal mais un .bak (arret entre les deux
       * rename() de BackupSaveFile()) : on le reprend. */
      bak = BackupFileName(filename, ".bak");
      ret = -1;
      if ((bak != NULL) && (BackupLoadExact(mem, size, bak, exact) == 0)) {
         YuiMsg("Backup RAM: %s missing, restored from %s\n", filename, bak);
         ret = 1;
      }
      free(bak);
      return ret;
   }

   if (BackupLoadExact(mem, size, filename, exact) == 0)
      return 0;

   if (TSize(filename) < 0) {
      YuiMsg("Backup RAM: %s exists but can not be opened, it will NOT be overwritten during this session\n", filename);
      return -2;
   }

   bak = BackupFileName(filename, ".bak");
   if ((bak != NULL) && (BackupLoadExact(mem, size, bak, exact) == 0)) {
      YuiMsg("Backup RAM: %s is damaged (size %d, %u expected), restored from %s\n",
             filename, TSize(filename), (unsigned int)size, bak);
      ret = 1;
   } else {
      ret = -1;
   }
   free(bak);

   /* Le fichier endommage est garde pour analyse ou recuperation manuelle. */
   if ((bad = BackupStampedName(filename, "bad")) != NULL) {
      if (rename(filename, bad) == 0)
         YuiMsg("Backup RAM: damaged %s moved to %s\n", filename, bad);
      free(bad);
   }
   return ret;
}

int BackupInit(const char* path, int extended) {
  int currentSaveSize = TSize(path);
  int status;

  bupSaveDisabled = 0;
  bupFlushDelay = 0;
  bupDirty = 0;

  if (currentSaveSize != -1) {
    int isNormalSize = (currentSaveSize == 0x8000);
    int isExtendedSize = (currentSaveSize == EXTENDED_BACKUP_SIZE);
    if (extended && isNormalSize) {
      extended = 0; //Force to use small save format
      YuiMsg("Internal backup file format is detected as standard save format - Force to use standard save format\n");
    }
    if (!extended && isExtendedSize) {
      extended = 1; //Force to use large save format
      YuiMsg("Internal backup file format is detected as extended save format - Force to use extended save format\n");
    }
    if (!((!extended && isNormalSize)||(extended && isExtendedSize))) {
      /* Plus de formatage direct ici : BackupLoadFile() essaie le .bak et
       * met le fichier de cote. */
      YuiMsg("Internal backup file %s has a bad size (%d bytes)\n", path, currentSaveSize);
    }
  }
  if (!extended) {
    backup_file_addr = 0x00180000;
    backup_file_size = 0x8000;
  } else {
    backup_file_addr = EXTENDED_BACKUP_ADDR;
    backup_file_size = EXTENDED_BACKUP_SIZE;
  }

  if ((BupRam = T1MemoryInit(backup_file_size)) == NULL)
       return -1;

  if (BupShadowRam != NULL) {
    T1MemoryDeInit(BupShadowRam);
    BupShadowRam = NULL;
  }
  if (extended) {
    if ((BupShadowRam = T1MemoryInit(BUP_SHADOW_SIZE)) != NULL)
      FormatBackupRam(BupShadowRam, BUP_SHADOW_SIZE);
  }

  if ((path == NULL) || (path[0] == 0))
    YuiMsg("Backup RAM: no file name, the internal backup RAM will NOT be saved\n");

  status = BackupLoadFile(BupRam, backup_file_size, path, 1);
  if (status < 0) {
    FormatBackupRam(BupRam, backup_file_size);
    if (status == -2)
      bupSaveDisabled = 1;
  }
  bupDirty = (status != 0);

  free(bupfilename);
  bupfilename = ((path != NULL) && (path[0] != 0)) ? strdup(path) : NULL;

  BupRamWritten = 0;
  return 0;
}

const char *BackupGetFileName(void) {
  return bupfilename;
}

/* ST-V : les jeux ecrivent leurs donnees brutes (signature de ROM, compteurs,
 * reglages) dans la SRAM en 00180000H, sans le format BUP de la Saturn. Avec
 * un seul bkram.bin pour tous les jeux, un jeu ST-V ecrasait la memoire d'un
 * autre jeu ST-V et celle des jeux Saturn (Yatterman Plus reaffichait
 * "ROM HAS CHANGED"). STVInit()/STVSingleInit() appellent cette fonction
 * une fois le jeu identifie : le contenu courant est ecrit dans le fichier
 * d'origine s'il a change, puis la RAM de sauvegarde est rechargee depuis
 * le fichier propre au jeu (format standard, 32 Ko). Doit etre appelee avant
 * MappedMemoryInit() (le pointeur BupRam est capture par la table memoire). */
int BackupRetarget(const char *path) {
  if ((path == NULL) || (path[0] == 0))
    return 0;
  if ((bupfilename != NULL) && (strcmp(bupfilename, path) == 0))
    return 0;
  BackupDeinit();            /* ecrit l'ancien fichier s'il est modifie */
  return BackupInit(path, 0);
}

void BackupFlush() {
  /* Lecture d'un film (movie.c) : la RAM de sauvegarde est celle du
     testeur, elle ne doit pas remplacer le fichier de l'utilisateur. */
  if (MovieBackupLocked())
    return;
  if (BupRam)
  {
      BupRamWritten = 0;
      bupFlushDelay = 0;
      bupDirty = 0;
      if (bupSaveDisabled) {
        YuiMsg("Backup RAM: %s was not readable at start-up, not overwritten\n", bupfilename ? bupfilename : "");
        return;
      }
      if (BackupSaveFile(BupRam, backup_file_size, bupfilename) != 0) {
        bupDirty = 1;   /* nouvel essai a la fermeture */
        YabSetError(YAB_ERR_FILEWRITE, (void *)bupfilename);
      }
  }
}

/* Appele une fois par trame (YabauseEmulate()). Les ecritures qui ne
 * passent pas par les fonctions BUP de haut niveau (BIOS reel, jeux qui
 * ecrivent directement en 00180000H, gestionnaire de memoire du BIOS) n'etaient
 * enregistrees qu'a la sortie, et le portage Qt n'appelle jamais
 * YabauseDeInit() en quittant : elles etaient perdues. On ecrit le fichier
 * une seconde apres la derniere ecriture. */
void BackupAutoFlush(void) {
  if (BupRam == NULL)
    return;
  if (BupRamWritten) {
    BupRamWritten = 0;
    bupDirty = 1;
    bupFlushDelay = 60;
  } else if (bupFlushDelay > 0) {
    if (--bupFlushDelay == 0)
      BackupFlush();
  }
}

void BackupExtended() {
}

void BackupDeinit() {
   if (BupRam)
   {
       /* Seulement si le contenu a change depuis la derniere ecriture :
        * reecrire un contenu identique ferait du .bak une simple copie. */
       if (bupDirty || BupRamWritten || (bupFlushDelay > 0))
          BackupFlush();
       T1MemoryDeInit(BupRam);
   }
   BupRam = NULL;
   if (BupShadowRam != NULL)
       T1MemoryDeInit(BupShadowRam);
   BupShadowRam = NULL;
   free(bupfilename);
   bupfilename = NULL;
   bupSaveDisabled = 0;
   bupFlushDelay = 0;
   bupDirty = 0;
}


//////////////////////////////////////////////////////////////////////////////

int LoadBios(const char *filename)
{
  int ret = 0;
  if (yabsys.isSTV == 0) ret = T123Load(BiosRom, 0x80000, 2, filename); //Saturn
  if (yabsys.isSTV) YuiMsg("ST-V Emulation mode\n");
  else YuiMsg("Saturn Emulation mode\n");
  return ret;
}

//////////////////////////////////////////////////////////////////////////////

int LoadBackupRam(const char *filename)
{
   return T123Load(BupRam, backup_file_size, 1, filename);
}

static u8 header[16] = {
  'B', 'a', 'c', 'k',
  'U', 'p', 'R', 'a',
  'm', ' ', 'F', 'o',
  'r', 'm', 'a', 't'
};

int CheckBackupFile(FILE *fp) {
  int i, i2;
  u32 i3;

  // Fill in header
  for (i2 = 0; i2 < 4; i2++) {
    for (i = 0; i < 16; i++) {
      u8 val = fgetc(fp);
      if ( val != header[i]) {
        return -1;
      }
    }
  }
  return 0;
}

int ExtendBackupFile(FILE *fp, u32 size ) {
  u32 acsize;
  fseek(fp, 0, SEEK_END);
  acsize = ftell(fp);
  if (acsize < size) {
    // Clear the rest
    for ( u32 i = (acsize&0xFFFFFFFE) ; i < size; i++)
    {
      fputc(0x00, fp);
    }
    fflush(fp);
  }
  fseek(fp, 0, SEEK_SET);

  return 0;
}


//////////////////////////////////////////////////////////////////////////////
/* Block size of a backup memory, from its size in bytes: 64 for the internal
   memory (32 KB, or the 8 MB "extended" one), 512 for the 4, 8 and 16 Mbit
   backup cartridges, 1024 for the 32 Mbit one. Same values as
   GetDeviceStats() in bios.c. */
static u32 BackupRamBlockSize(u32 size)
{
   switch (size)
   {
      case CART_BUP4MBIT_SIZE:
      case CART_BUP8MBIT_SIZE:
      case CART_BUP16MBIT_SIZE:
         return 0x200;
      case CART_BUP32MBIT_SIZE:
         return 0x400;
      default:
         return 0x40;
   }
}

/* The "BackUpRam Format" string fills the whole first block, everything else
   is zeroed. No Sega document describes this layout; it follows Ymir
   (backup_ram.cpp, Format()/CheckHeader()), which also requires the second
   block to be zero. Before, only 64 bytes of string were written whatever the
   block size (other tools then guessed a wrong block size for cartridge
   files), and bytes 40H-7FH were never cleared. */
void FormatBackupRam(u8 *mem, u32 size)
{
   const u32 blocksize = BackupRamBlockSize(size);
   u32 i;

   // Fill in header
   for (i = 0; i < blocksize; i++)
      T1WriteByte(mem, i, header[i & 0xF]);

   // Clear the rest
   for (i = blocksize; i < size; i++)
      T1WriteByte(mem, i, 0x00);
}

//////////////////////////////////////////////////////////////////////////////

static int MemStateCurrentOffset = 0;

void MemStateWrite(void * ptr, size_t size, size_t nmemb, void ** stream)
{
   if (stream != NULL)
      memcpy((char *)(*stream) + MemStateCurrentOffset, ptr, size*nmemb);
   MemStateCurrentOffset += size*nmemb;
}

void MemStateWriteOffset(void * ptr, size_t size, size_t nmemb, void ** stream, int offset)
{
   if (stream != NULL)
      memcpy((char *)(*stream) + offset, ptr, size*nmemb);
}

int MemStateWriteHeader(void ** stream, const char *name, int version)
{
   MemStateWrite((void *)name, 1, 4, stream); // lengths are fixed for this, no need to guess
   MemStateWrite((void *)&version, sizeof(version), 1, stream);
   MemStateWrite((void *)&version, sizeof(version), 1, stream); // place holder for size
   return MemStateCurrentOffset;
}

int MemStateFinishHeader(void ** stream, int offset)
{
   int size = 0;
   size = MemStateCurrentOffset - offset;
   MemStateWriteOffset((void *)&size, sizeof(size), 1, stream, offset - 4);
   return (size + 12);
}

void MemStateRead(void * ptr, size_t size, size_t nmemb, const void * stream)
{
   memcpy(ptr, (const char *)stream + MemStateCurrentOffset, size*nmemb);
   MemStateCurrentOffset += size*nmemb;
}

void MemStateReadOffset(void * ptr, size_t size, size_t nmemb, const void * stream, int offset)
{
   memcpy(ptr, (const char *)stream + offset, size*nmemb);
}

int MemStateCheckRetrieveHeader(const void * stream, const char *name, int *version, int *size) {
   char id[4];

   MemStateRead((void *)id, 1, 4, stream);

   if (strncmp(name, id, 4) != 0)
      return -2;

   MemStateRead((void *)version, 1, 4, stream);
   MemStateRead((void *)size, 1, 4, stream);

   return 0;
}

void MemStateSetOffset(int offset) {
   MemStateCurrentOffset = offset;
}

int MemStateGetOffset() {
   return MemStateCurrentOffset;
}

//////////////////////////////////////////////////////////////////////////////

int YabSaveStateBuffer(void ** buffer, size_t * size)
{
   int status;

   if ((buffer == NULL) || (size == NULL))
      return -1;

   // Reset buffer & size if needed
   *buffer = NULL;
   *size = 0;

   // Get size
   status = YabSaveStateStream(NULL);
   if (status != 0) {
      return status;
   }
   *size = MemStateGetOffset();

   // Allocate buffer
   /* FIX : le test portait sur 'buffer' (le pointeur de pointeur, jamais
    * NULL ici) au lieu de '*buffer' : un echec de malloc n'etait pas vu et
    * YabSaveStateStream() ecrivait ensuite a l'adresse NULL. */
   *buffer = (void *)malloc(*size);
   if (*buffer == NULL) {
      *size = 0;
      return -1;
   }

   // Fill buffer
   status = YabSaveStateStream(buffer);
   if (status != 0) {
      free(*buffer);
      *buffer = NULL;
      *size = 0;
      return status;
   }

   /* Les deux passes doivent produire exactement la meme taille : la
    * premiere sert a dimensionner le tampon que la seconde remplit. */
   if ((size_t)MemStateGetOffset() != *size) {
      YuiMsg("Save state size changed between passes (%d / %d)\n", MemStateGetOffset(), (int)*size);
      free(*buffer);
      *buffer = NULL;
      *size = 0;
      return -1;
   }

   if (!MovieStateIsLight())
      OSDPushMessage(OSDMSG_STATUS, 150, "STATE SAVED");
   return 0;
}

//////////////////////////////////////////////////////////////////////////////

int YabSaveState(const char *filename)
{
   FILE *fp;
   int status;
   void *buffer = NULL;
   size_t size = 0;
   char *tmpname;

   // use a second set of savestates for movies
   filename = MakeMovieStateName(filename);
   if (!filename)
      return -1;

   /* Le tampon est construit AVANT d'ouvrir le fichier : en cas d'echec,
    * l'ancien fichier n'est plus tronque a 0 octet. */
   status = YabSaveStateBuffer(&buffer, &size);
   if (status != 0) {
      if (buffer)
         free(buffer);
      return status;
   }

   /* Written aside, then renamed: a crash or a full disk while writing leaves
    * the previous state of the slot untouched. */
   if ((tmpname = (char *)malloc(strlen(filename) + 5)) == NULL) {
      free(buffer);
      return -1;
   }
   sprintf(tmpname, "%s.tmp", filename);

   // stop if we can't open file
   if ((fp = fopen(tmpname, "wb")) == NULL) {
      free(tmpname);
      free(buffer);
      return -1;
   }

   // if writing fails (out of space ?), cleanup and stop
   status = (fwrite(buffer, 1, size, fp) == size) ? 0 : -1;
   if (fclose(fp) != 0)
      status = -1;
   free(buffer);

   if (status != 0) {
      remove(tmpname);
   } else if (rename(tmpname, filename) != 0) {
      /* Windows: rename() does not replace an existing file. The new state is
       * complete on disk, the old one can go; if the second rename fails too,
       * the new state stays in the .tmp file. */
      remove(filename);
      if (rename(tmpname, filename) != 0)
         status = -1;
   }
   free(tmpname);

   return status;
}

//////////////////////////////////////////////////////////////////////////////

// FIXME: Here's a (possibly incomplete) list of data that should be added
// to the next version of the save state file:
//    yabsys.DecilineStop (new format)
//    yabsys.SH2CycleFrac (new field)
//    yabsys.DecilineUSed (new field)
//    [scsp2.c] It would be nice to redo the format entirely because so
//              many fields have changed format/size from the old scsp.c
//    [scsp2.c] scsp_clock, scsp_clock_frac, ScspState.sample_timer (timing)
//    [scsp2.c] cdda_buf, cdda_next_in, cdda_next_out (CDDA buffer)
//    [sh2core.c] frc.div changed to frc.shift
//    [sh2core.c] wdt probably needs to be written as well

int YabSaveStateStream(void ** stream)
{
   u32 i;
   int offset;
   u8 *buf;
   int totalsize;
   int outputwidth;
   int outputheight;
   int movieposition;
   int temp;
   u32 temp32;
   u8 endian;
   char header[4] = "YSS";

   // Set buffer position to 0
   MemStateSetOffset(0);

   // Write signature
   MemStateWrite((void*)header, 1, 3, stream);

   // Write endianness byte
#ifdef WORDS_BIGENDIAN
   endian = 0x00;
#else
   endian = 0x01;
#endif
   MemStateWrite((void *)&endian, 1, 1, stream);

   // Write version(fix me)
   i = 3;
   MemStateWrite((void *)&i, sizeof(i), 1, stream);

   // Skip the next 4 bytes for now
   i = 0;
   MemStateWrite((void *)&i, sizeof(i), 1, stream);

   //write frame number
   MemStateWrite((void *)&framecounter, 4, 1, stream);

   //this will be updated with the movie position later
   MemStateWrite((void *)&framecounter, 4, 1, stream);

   // Go through each area and write each state
   i += CartSaveState(stream);
   i += Cs2SaveState(stream);
   i += SH2SaveState(MSH2, stream);
   i += SH2SaveState(SSH2, stream);
   i += SoundSaveState(stream);
   i += ScuSaveState(stream);
   i += SmpcSaveState(stream);
   i += Vdp1SaveState(stream);
   i += Vdp2SaveState(stream);

   offset = MemStateWriteHeader(stream, "OTHR", 1);

   // Other data
   //MemStateWrite((void *)BupRam, 0x8000, 1, stream); // do we really want to save this?
   MemStateWrite((void *)HighWram, 0x100000, 1, stream);
   MemStateWrite((void *)LowWram, 0x100000, 1, stream);

   MemStateWrite((void *)&yabsys.DecilineCount, sizeof(int), 1, stream);
   MemStateWrite((void *)&yabsys.LineCount, sizeof(int), 1, stream);
   MemStateWrite((void *)&yabsys.VBlankLineCount, sizeof(int), 1, stream);
   MemStateWrite((void *)&yabsys.MaxLineCount, sizeof(int), 1, stream);
   temp = yabsys.DecilineStop >> YABSYS_TIMING_BITS;;
   MemStateWrite((void *)&temp, sizeof(int), 1, stream);
   temp = (yabsys.CurSH2FreqType == CLKTYPE_26MHZ) ? 268 : 286;
   MemStateWrite((void *)&temp, sizeof(int), 1, stream);
   temp32 = 0;
   MemStateWrite((void *)&temp32, sizeof(u32), 1, stream);
   MemStateWrite((void *)&yabsys.CurSH2FreqType, sizeof(int), 1, stream);
   MemStateWrite((void *)&yabsys.IsPal, sizeof(int), 1, stream);

   VIDCore->GetGlSize(&outputwidth, &outputheight);
   if ((outputwidth < 0) || (outputheight < 0)) {
      outputwidth = 0;
      outputheight = 0;
   }
   /* Snapshots taken by the movie code to seek backwards (input editor):
      no picture of the screen, which is most of the size of a state (4
      bytes per pixel of the window) and costs a glReadPixels per snapshot. */
   if (MovieStateIsLight()) {
      outputwidth = 0;
      outputheight = 0;
   }

   totalsize=outputwidth * outputheight * sizeof(u32);

   MemStateWrite((void *)&outputwidth, sizeof(outputwidth), 1, stream);
   MemStateWrite((void *)&outputheight, sizeof(outputheight), 1, stream);

   if (stream == NULL) {
      /* Passe de dimensionnement : seule la taille compte. On ne lit plus
       * le frame buffer OpenGL ni n'alloue l'image pour rien. */
      MemStateWrite(NULL, totalsize, 1, NULL);
   }
   else {
      if ((buf = (u8 *)calloc(1, (totalsize > 0) ? totalsize : 1)) == NULL)
      {
         return -2;
      }

      //YuiSwapBuffers();
#ifdef USE_OPENGL
      if (totalsize > 0) {
         glPixelZoom(1,1);
         glReadBuffer(GL_BACK);
         glReadPixels(0, 0, outputwidth, outputheight, GL_RGBA, GL_UNSIGNED_BYTE, buf);
      }
#else
      //memcpy(buf, dispbuffer, totalsize);
#endif
      //YuiSwapBuffers();

      MemStateWrite((void *)buf, totalsize, 1, stream);
      free(buf);
   }

   movieposition=MemStateGetOffset();

   //write the movie to the end of the savestate
   SaveMovieInState(stream);

   i += MemStateFinishHeader(stream, offset);

   /* Serial port: transfers in progress and plugged device. After OTHR,
    * outside the list checked by YabLoadStateCheckChunks(): states of older
    * versions load without it, and older versions ignore it. */
   i += SCISaveState(stream);

   // Go back and update size
   MemStateWriteOffset((void *)&i, sizeof(i), 1, stream, 8);
   MemStateWriteOffset((void *)&movieposition, sizeof(movieposition), 1, stream, 16);

   return 0;
}

//////////////////////////////////////////////////////////////////////////////

int YabLoadStateBuffer(const void * buffer, size_t size)
{
   int status;

   if (buffer == NULL)
      return -1;

   status = YabLoadStateStream(buffer, size);

   return status;
}

//////////////////////////////////////////////////////////////////////////////

int YabLoadState(const char *filename)
{
   FILE *fp;
   int status;
   long fsize;
   size_t size;
   void *buffer;

   filename = MakeMovieStateName(filename);
   if (!filename)
      return -1;

   if ((fp = fopen(filename, "rb")) == NULL)
      return -1;

   // retrieve filesize
   /* FIX : ftell() peut renvoyer -1 et fread() lire moins que demande
    * (fichier tronque) : aucun des deux n'etait verifie. */
   if (fseek(fp, 0, SEEK_END) != 0) {
      fclose(fp);
      return -1;
   }
   fsize = ftell(fp);
   if (fsize <= 0) {
      fclose(fp);
      return -1;
   }
   size = (size_t)fsize;
   fseek(fp, 0L, SEEK_SET);

   // prepare buffer
   buffer = (void *)malloc(size);
   if (buffer == NULL) {
      fclose(fp);
      return -1;
   }
   if (fread(buffer, 1, size, fp) != size) {
      fclose(fp);
      free(buffer);
      return -1;
   }

   fclose(fp);

   status = YabLoadStateBuffer(buffer, size);

   free(buffer);

   return status;
}

//////////////////////////////////////////////////////////////////////////////

/* Ordre des blocs ecrits par YabSaveStateStream(). */
static const char * const YabStateChunkNames[] = {
   "CART", "CS2 ", "MSH2", "SSH2", "SCSP", "SCU ", "SMPC", "VDP1", "VDP2", "OTHR"
};
#define YAB_STATE_CHUNK_COUNT ((int)(sizeof(YabStateChunkNames) / sizeof(YabStateChunkNames[0])))

/* Verifie TOUTE la structure du fichier avant d'en appliquer quoi que ce
 * soit. Avant, un bloc absent, de taille fausse ou mal relu (version
 * differente) etait detecte au milieu du chargement, apres que CART, CS2,
 * les SH2... avaient deja ete ecrases : l'emulation repartait sur un etat
 * moitie ancien moitie nouveau. Les tailles des blocs sont aussi bornees par
 * la taille du tampon pour qu'aucune lecture ne sorte du fichier. */
static int YabLoadStateCheckChunks(const u8 * stream, size_t size_stream, int start)
{
   size_t offset = (size_t)start;
   int i;

   for (i = 0; i < YAB_STATE_CHUNK_COUNT; i++)
   {
      int chunksize;

      if ((offset + 12) > size_stream) {
         YuiMsg("Save state truncated before %s\n", YabStateChunkNames[i]);
         return -2;
      }
      if (memcmp(stream + offset, YabStateChunkNames[i], 4) != 0) {
         YuiMsg("Save state: %s chunk not found\n", YabStateChunkNames[i]);
         return -3;
      }
      memcpy(&chunksize, stream + offset + 8, sizeof(int));
      if ((chunksize < 0) || ((offset + 12 + (size_t)chunksize) > size_stream)) {
         YuiMsg("Save state: bad size for %s chunk (%d)\n", YabStateChunkNames[i], chunksize);
         return -2;
      }
      offset += 12 + (size_t)chunksize;
   }
   return 0;
}

/* Lit l'en-tete du bloc attendu et renvoie la position de fin du bloc.
 * Apres l'appel du chargeur du module, YabLoadStateNextChunk() replace le
 * curseur sur cette fin : un chargeur qui lit trop ou pas assez (ancien
 * format, champ ajoute...) ne decale plus tous les blocs suivants. */
static int YabLoadStateOpenChunk(const void * stream, const char * name, int * version, int * chunksize, int * chunkend)
{
   if (MemStateCheckRetrieveHeader(stream, name, version, chunksize) != 0)
   {
      YuiMsg("Can not load %s (Ver %d)\n", name, *version);
      return -3;
   }
   *chunkend = MemStateGetOffset() + *chunksize;
   return 0;
}

static void YabLoadStateNextChunk(const char * name, int chunkend)
{
   if (MemStateGetOffset() != chunkend) {
      YuiMsg("Save state: %s chunk loader stopped at offset %d instead of %d, resynchronised\n",
             name, MemStateGetOffset(), chunkend);
      MemStateSetOffset(chunkend);
   }
}

int YabLoadStateStream(const void * stream, size_t size_stream)
{
   char id[3];
   u8 endian;
   int headerversion, version, size, chunksize, headersize, chunkend;
   u8* buf;
   int totalsize;
   int outputwidth;
   int outputheight;
   int curroutputwidth;
   int curroutputheight;
   int movieposition = 0;
   int temp;
   u32 temp32;
   int test_endian;
   int status;

   headersize = 0xC;

   if ((stream == NULL) || (size_stream < 0xC))
      return -2;

   // Set buffer position to 0
   MemStateSetOffset(0);

   // Read signature
   MemStateRead(&id, 1, 3, stream);

   if (strncmp(id, "YSS", 3) != 0)
   {
      YuiMsg("Save file is not a YSS\n");
      return -2;
   }

   // Read header
   MemStateRead((void *)&endian, 1, 1, stream);
   MemStateRead((void *)&headerversion, 4, 1, stream);
   MemStateRead((void *)&size, 4, 1, stream);

   switch(headerversion)
   {
      case 1:
         /* This is the "original" version of the format */
         break;
      case 2:
      case 3:
         /* version 2 adds video recording */
         if (size_stream < 0x14)
            return -2;
         MemStateRead((void *)&framecounter, 4, 1, stream);
         MemStateRead((void *)&movieposition, 4, 1, stream);
         headersize = 0x14;
         break;
      default:
         /* we're trying to open a save state using a future version
          * of the YSS format, that won't work, sorry :) */
         YuiMsg("Save file is not supported. Might be a future version (%d).\n", headerversion);
         return -3;
         break;
   }

#ifdef WORDS_BIGENDIAN
   test_endian = endian == 1;
#else
   test_endian = endian == 0;
#endif
   if (test_endian)
   {
      // should setup reading so it's byte-swapped
      YabSetError(YAB_ERR_OTHER, (void *)"Load State byteswapping not supported");
      return -3;
   }

   // Make sure size variable matches actual size minus header
   /* Des octets en trop a la fin sont toleres : libretro remplit de zeros
    * la fin du tampon quand l'etat est plus petit que retro_serialize_size()
    * (la taille depend de la capture d'ecran). On ne travaille que sur la
    * partie annoncee par l'en-tete. */
   if ((size < 0) || ((size_t)size > (size_stream - headersize)))
      return -2;
   size_stream = (size_t)headersize + (size_t)size;

   // Verify the whole structure before touching the emulated machine
   status = YabLoadStateCheckChunks((const u8 *)stream, size_stream, headersize);
   if (status != 0)
      return status;

   if (YabLoadStateOpenChunk(stream, "CART", &version, &chunksize, &chunkend) != 0) return -3;
   CartLoadState(stream, version, chunksize);
   YabLoadStateNextChunk("CART", chunkend);

   if (YabLoadStateOpenChunk(stream, "CS2 ", &version, &chunksize, &chunkend) != 0) return -3;
   Cs2LoadState(stream, version, chunksize);
   YabLoadStateNextChunk("CS2", chunkend);

   if (YabLoadStateOpenChunk(stream, "MSH2", &version, &chunksize, &chunkend) != 0) return -3;
   SH2LoadState(MSH2, stream, version, chunksize);
   YabLoadStateNextChunk("MSH2", chunkend);

   if (YabLoadStateOpenChunk(stream, "SSH2", &version, &chunksize, &chunkend) != 0) return -3;
   SH2LoadState(SSH2, stream, version, chunksize);
   YabLoadStateNextChunk("SSH2", chunkend);

   if (YabLoadStateOpenChunk(stream, "SCSP", &version, &chunksize, &chunkend) != 0) return -3;
   SoundLoadState(stream, version, chunksize);
   YabLoadStateNextChunk("SCSP", chunkend);

   if (YabLoadStateOpenChunk(stream, "SCU ", &version, &chunksize, &chunkend) != 0) return -3;
   ScuLoadState(stream, version, chunksize);
   YabLoadStateNextChunk("SCU", chunkend);

   if (YabLoadStateOpenChunk(stream, "SMPC", &version, &chunksize, &chunkend) != 0) return -3;
   SmpcLoadState(stream, version, chunksize);
   YabLoadStateNextChunk("SMPC", chunkend);

   if (YabLoadStateOpenChunk(stream, "VDP1", &version, &chunksize, &chunkend) != 0) return -3;
   Vdp1LoadState(stream, version, chunksize);
   YabLoadStateNextChunk("VDP1", chunkend);

   if (YabLoadStateOpenChunk(stream, "VDP2", &version, &chunksize, &chunkend) != 0) return -3;
   Vdp2LoadState(stream, version, chunksize);
   YabLoadStateNextChunk("VDP2", chunkend);

   if (YabLoadStateOpenChunk(stream, "OTHR", &version, &chunksize, &chunkend) != 0) return -3;
   // Other data
   //MemStateRead((void *)BupRam, 0x8000, 1, stream);
   MemStateRead((void *)HighWram, 0x100000, 1, stream);
   MemStateRead((void *)LowWram, 0x100000, 1, stream);

   MemStateRead((void *)&yabsys.DecilineCount, sizeof(int), 1, stream);
   MemStateRead((void *)&yabsys.LineCount, sizeof(int), 1, stream);
   MemStateRead((void *)&yabsys.VBlankLineCount, sizeof(int), 1, stream);
   MemStateRead((void *)&yabsys.MaxLineCount, sizeof(int), 1, stream);
   MemStateRead((void *)&temp, sizeof(int), 1, stream);
   MemStateRead((void *)&temp, sizeof(int), 1, stream);
   MemStateRead((void *)&temp32, sizeof(u32), 1, stream);
   MemStateRead((void *)&yabsys.CurSH2FreqType, sizeof(int), 1, stream);
   MemStateRead((void *)&yabsys.IsPal, sizeof(int), 1, stream);
   /* Re-apply the video standard of the state, not just the flag. IsPal and
    * MaxLineCount are read above, but the frame period (OneFrameTime, 50 Hz
    * vs 59.94 Hz), the SCSP video format and the TVSTAT PAL bit are only
    * derived in YabauseSetVideoFormat(). Without this, loading a PAL state
    * into an NTSC session (or the reverse) kept the previous standard's
    * frame pacing and sound timing. It also does what YabauseChangeTiming()
    * did here before (it is called at the end). */
   YabauseSetVideoFormat(yabsys.IsPal ? VIDEOFORMATTYPE_PAL : VIDEOFORMATTYPE_NTSC);
   yabsys.UsecFrac = 0;

   if (headerversion > 1) {

      MemStateRead((void *)&outputwidth, sizeof(outputwidth), 1, stream);
      MemStateRead((void *)&outputheight, sizeof(outputheight), 1, stream);

      /* Dimensions lues dans le fichier : bornees par la fin du bloc avant
       * toute allocation (un fichier corrompu demandait un malloc geant ou
       * faisait lire hors du tampon). */
      if ((outputwidth > 0) && (outputheight > 0) &&
          ((s64)outputwidth * (s64)outputheight * 4 <= (s64)(chunkend - MemStateGetOffset())))
      {
         totalsize=outputwidth * outputheight * sizeof(u32);

         if ((buf = (u8 *)malloc(totalsize)) != NULL)
         {
            MemStateRead((void *)buf, totalsize, 1, stream);

            YuiTimedSwapBuffers();

            VIDCore->GetGlSize(&curroutputwidth, &curroutputheight);
#ifdef USE_OPENGL
            glPixelZoom((float)curroutputwidth / (float)outputwidth, ((float)curroutputheight / (float)outputheight));
            glDrawPixels(outputwidth, outputheight, GL_RGBA, GL_UNSIGNED_BYTE, buf);
#endif
            YuiTimedSwapBuffers();
            free(buf);
         }
      }

      if ((movieposition > 0) && (movieposition <= chunkend)) {
         MemStateSetOffset(movieposition);
         /* borne : un etat sans film n'a rien apres movieposition */
         MovieReadState(stream, chunkend - movieposition);
      }
   }

   /* Chunk "SCI " facultatif apres OTHR (transferts du port serie en cours
    * et peripherique branche). Absent d'un etat plus ancien : aucun transfert
    * en cours. */
   {
      int sciversion = 0, scisize = 0;
      int scistart = chunkend;
      if (scistart >= 0 && ((size_t)scistart + 12) <= size_stream &&
          memcmp((const u8 *)stream + scistart, "SCI ", 4) == 0)
      {
         MemStateSetOffset(scistart);
         if (MemStateCheckRetrieveHeader(stream, "SCI ", &sciversion, &scisize) == 0 &&
             scisize >= 0 && ((size_t)MemStateGetOffset() + (size_t)scisize) <= size_stream)
            SCILoadState(stream, sciversion, scisize);
         else
            SCIClearState();
      }
      else
         SCIClearState();
   }

   /* Etat interne non serialise, a remettre en coherence avec la memoire et
    * les registres qui viennent d'etre charges (cache de decodage SH-2,
    * crochets BUP, latch d'interruption du SCU, etc.). */
   SH2PostLoadState(MSH2);
   SH2PostLoadState(SSH2);
   ScuPostLoadState();

   if (!MovieStateIsLight())
      OSDPushMessage(OSDMSG_STATUS, 150, "STATE LOADED");
   return 0;
}

//////////////////////////////////////////////////////////////////////////////

/* Name of the save state slot files. A ST-V board without CD-UNIT has no
   product number: every ST-V game used to share "_000.yss". */
const char * YabStateId(void)
{
   if (cdip == NULL)
      return NULL;
   if ((cdip->itemnum[0] == '\0') && yabsys.isSTV && (STVGetLoadedRomset()[0] != '\0'))
      return STVGetLoadedRomset();
   return cdip->itemnum;
}

//////////////////////////////////////////////////////////////////////////////

int YabSaveStateSlot(const char *dirpath, u8 slot)
{
  int rtn;
   char filename[512];
   int n;

   if ((YabStateId() == NULL) || (dirpath == NULL))
      return -1;

   /* snprintf : un chemin long debordait le tampon de 512 octets. */
#ifdef WIN32
   n = snprintf(filename, sizeof(filename), "%s\\%s_%03d.yss", dirpath, YabStateId(), slot);
#else
   n = snprintf(filename, sizeof(filename), "%s/%s_%03d.yss", dirpath, YabStateId(), slot);
#endif
   if ((n < 0) || ((size_t)n >= sizeof(filename)))
      return -1;

   rtn = YabSaveState(filename);

   return rtn;
}

//////////////////////////////////////////////////////////////////////////////

int YabLoadStateSlot(const char *dirpath, u8 slot)
{
   int rtn;
   char filename[512];
   int n;

   if ((YabStateId() == NULL) || (dirpath == NULL))
      return -1;

#ifdef WIN32
   n = snprintf(filename, sizeof(filename), "%s\\%s_%03d.yss", dirpath, YabStateId(), slot);
#else
   n = snprintf(filename, sizeof(filename), "%s/%s_%03d.yss", dirpath, YabStateId(), slot);
#endif
   if ((n < 0) || ((size_t)n >= sizeof(filename)))
      return -1;

   rtn = YabLoadState(filename);

   return rtn;
}

//////////////////////////////////////////////////////////////////////////////

static int MappedMemoryAddMatch(u32 addr, u32 val, int searchtype, result_struct *result, u32 *numresults)
{
   result[numresults[0]].addr = addr;
   result[numresults[0]].val = val;
   numresults[0]++;
   return 0;
}

//////////////////////////////////////////////////////////////////////////////

static INLINE int SearchIncrementAndCheckBounds(result_struct *prevresults,
                                                u32 *maxresults,
                                                u32 numresults, u32 *i,
                                                u32 inc, u32 *newaddr,
                                                u32 endaddr)
{
   if (prevresults)
   {
      if (i[0] >= maxresults[0])
      {
         maxresults[0] = numresults;
         return 1;
      }
      newaddr[0] = prevresults[i[0]].addr;
      i[0]++;
   }
   else
   {
      newaddr[0] = inc;

      if (newaddr[0] > endaddr || numresults >= maxresults[0])
      {
         maxresults[0] = numresults;
         return 1;
      }
   }

   return 0;
}

//////////////////////////////////////////////////////////////////////////////

static int SearchString(u32 startaddr, u32 endaddr, int searchtype,
                        const char *searchstr, result_struct *results,
                        u32 *maxresults)
{
   u8 *buf=NULL;
   u32 *buf32=NULL;
   u32 buflen=0;
   u32 counter;
   u32 addr;
   u32 numresults=0;

   buflen=(u32)strlen(searchstr);

   if ((buf32=(u32 *)malloc(buflen*sizeof(u32))) == NULL)
      return 0;

   buf = (u8 *)buf32;

   // Copy string to buffer
   switch (searchtype & 0x70)
   {
      case SEARCHSTRING:
         strcpy((char *)buf, searchstr);
         break;
      case SEARCHREL8BIT:
      case SEARCHREL16BIT:
      {
         char *text;
         char *searchtext=strdup(searchstr);

         // Calculate buffer length and read values into table
         buflen = 0;
         for (text=strtok((char *)searchtext, " ,"); text != NULL; text=strtok(NULL, " ,"))
         {
            buf32[buflen] = strtoul(text, NULL, 0);
            buflen++;
         }
         free(searchtext);

         break;
      }
   }

   addr = startaddr;
   counter = 0;

   for (;;)
   {
      // Fetch byte/word/etc.
      switch (searchtype & 0x70)
      {
         case SEARCHSTRING:
         {
            u8 val = DMAMappedMemoryReadByte(addr);
            addr++;

            if (val == buf[counter])
            {
               counter++;
               if (counter == buflen)
                  MappedMemoryAddMatch(addr-buflen, val, searchtype, results, &numresults);
            }
            else
               counter = 0;
            break;
         }
         case SEARCHREL8BIT:
         {
            int diff;
            u32 j;
            u8 val2;
            u8 val = DMAMappedMemoryReadByte(addr);

            for (j = 1; j < buflen; j++)
            {
               // grab the next value
               val2 = DMAMappedMemoryReadByte(addr+j);

               // figure out the diff
               diff = (int)val2 - (int)val;

               // see if there's a match
               if (((int)buf32[j] - (int)buf32[j-1]) != diff)
                  break;

               if (j == (buflen - 1))
                  MappedMemoryAddMatch(addr, val, searchtype, results, &numresults);

               val = val2;
            }

            addr++;

            break;
         }
         case SEARCHREL16BIT:
         {
            int diff;
            u32 j;
            u16 val2;
            u16 val = DMAMappedMemoryReadWord(addr);

            for (j = 1; j < buflen; j++)
            {
               // grab the next value
               val2 = DMAMappedMemoryReadWord(addr+(j*2));

               // figure out the diff
               diff = (int)val2 - (int)val;

               // see if there's a match
               if (((int)buf32[j] - (int)buf32[j-1]) != diff)
                  break;

               if (j == (buflen - 1))
                  MappedMemoryAddMatch(addr, val, searchtype, results, &numresults);

               val = val2;
            }

            addr+=2;
            break;
         }
      }

      if (addr > endaddr || numresults >= maxresults[0])
         break;
   }

   free(buf);
   maxresults[0] = numresults;
   return 1;
}

//////////////////////////////////////////////////////////////////////////////

result_struct *MappedMemorySearch(u32 startaddr, u32 endaddr, int searchtype,
                                  const char *searchstr,
                                  result_struct *prevresults, u32 *maxresults)
{
   u32 i=0;
   result_struct *results;
   u32 numresults=0;
   unsigned long searchval = 0;
   int issigned=0;
   u32 addr;

   if ((results = (result_struct *)malloc(sizeof(result_struct) * maxresults[0])) == NULL)
      return NULL;

   switch (searchtype & 0x70)
   {
      case SEARCHSTRING:
      case SEARCHREL8BIT:
      case SEARCHREL16BIT:
      {
         // String/8-bit relative/16-bit relative search(not supported, yet)
         if (SearchString(startaddr, endaddr,  searchtype, searchstr,
                          results, maxresults) == 0)
         {
            maxresults[0] = 0;
            free(results);
            return NULL;
         }

         return results;
      }
      case SEARCHHEX:
         sscanf(searchstr, "%08lx", &searchval);
         break;
      case SEARCHUNSIGNED:
         searchval = (unsigned long)strtoul(searchstr, NULL, 10);
         issigned = 0;
         break;
      case SEARCHSIGNED:
         searchval = (unsigned long)strtol(searchstr, NULL, 10);
         issigned = 1;
         break;
   }

   if (prevresults)
   {
      addr = prevresults[i].addr;
      i++;
   }
   else
      addr = startaddr;

   // Regular value search
   for (;;)
   {
       u32 val=0;
       u32 newaddr;

       // Fetch byte/word/etc.
       switch (searchtype & 0x3)
       {
          case SEARCHBYTE:
             val = DMAMappedMemoryReadByte(addr);
             // sign extend if neccessary
             if (issigned)
                val = (s8)val;

             if (SearchIncrementAndCheckBounds(prevresults, maxresults, numresults, &i, addr+1, &newaddr, endaddr))
                return results;
             break;
          case SEARCHWORD:
             val = DMAMappedMemoryReadWord(addr);
             // sign extend if neccessary
             if (issigned)
                val = (s16)val;

             if (SearchIncrementAndCheckBounds(prevresults, maxresults, numresults, &i, addr+2, &newaddr, endaddr))
                return results;
             break;
          case SEARCHLONG:
             val = DMAMappedMemoryReadLong(addr);

             if (SearchIncrementAndCheckBounds(prevresults, maxresults, numresults, &i, addr+4, &newaddr, endaddr))
                return results;
             break;
          default:
             maxresults[0] = 0;
             if (results)
                free(results);
             return NULL;
       }

       // Do a comparison
       switch (searchtype & 0xC)
       {
          case SEARCHEXACT:
             if (val == searchval)
                MappedMemoryAddMatch(addr, val, searchtype, results, &numresults);
             break;
          case SEARCHLESSTHAN:
             if ((!issigned && val < searchval) || (issigned && (signed)val < (signed)searchval))
                MappedMemoryAddMatch(addr, val, searchtype, results, &numresults);
             break;
          case SEARCHGREATERTHAN:
             if ((!issigned && val > searchval) || (issigned && (signed)val > (signed)searchval))
                MappedMemoryAddMatch(addr, val, searchtype, results, &numresults);
             break;
          default:
             maxresults[0] = 0;
             if (results)
                free(results);
             return NULL;
       }

       addr = newaddr;
   }

   maxresults[0] = numresults;
   return results;
}

#ifdef HAVE_SH2TRACE
/* Wrappers du traceur de bus (trace/trace.h) : un seul test par acces quand
   le traceur est inactif. */
u8 FASTCALL SH2MappedMemoryReadByte(SH2_struct *context, u32 addr)
{
   const u8 v = SH2MappedMemoryReadByteRaw(context, addr);
   if (SH2TraceBusActive) TraceBus(context, 0, 1, addr, v);
   return v;
}

u16 FASTCALL SH2MappedMemoryReadWord(SH2_struct *context, u32 addr)
{
   const u16 v = SH2MappedMemoryReadWordRaw(context, addr);
   if (SH2TraceBusActive) TraceBus(context, 0, 2, addr, v);
   return v;
}

u32 FASTCALL SH2MappedMemoryReadLong(SH2_struct *context, u32 addr)
{
   const u32 v = SH2MappedMemoryReadLongRaw(context, addr);
   if (SH2TraceBusActive) TraceBus(context, 0, 4, addr, v);
   return v;
}

void FASTCALL SH2MappedMemoryWriteByte(SH2_struct *context, u32 addr, u8 val)
{
   if (SH2TraceBusActive) TraceBus(context, 1, 1, addr, val);
   SH2MappedMemoryWriteByteRaw(context, addr, val);
}

void FASTCALL SH2MappedMemoryWriteWord(SH2_struct *context, u32 addr, u16 val)
{
   if (SH2TraceBusActive) TraceBus(context, 1, 2, addr, val);
   SH2MappedMemoryWriteWordRaw(context, addr, val);
}

void FASTCALL SH2MappedMemoryWriteLong(SH2_struct *context, u32 addr, u32 val)
{
   if (SH2TraceBusActive) TraceBus(context, 1, 4, addr, val);
   SH2MappedMemoryWriteLongRaw(context, addr, val);
}

#endif
