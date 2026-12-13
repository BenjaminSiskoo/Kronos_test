/*  Copyright 2007-2008 Theo Berkau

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

/*! \file cheat.c
    \brief Cheat engine to apply codes to SH2 addresses
*/

#include <stdlib.h>
#include <string.h>
#include <ctype.h>
#include "cheat.h"
#include "memory.h"
#include "sh2core.h"
#include "debug.h"
#include "threads.h"

cheatlist_struct *cheatlist=NULL;
int numcheats=0;
int cheatsize;

/* The list is edited by the user interface (cheat list, cheat search with its
   "Freeze", loading a file) while the emulation thread walks it once per
   frame in CheatDoPatches(): a realloc() or a shift of the entries under
   its feet read freed memory. Every function that changes the layout of the
   list, and CheatDoPatches(), take this mutex. The enable flag and the
   descriptions are not covered: the emulation never reads the descriptions,
   and the flag is a single int. */
static YabMutex *cheat_mtx = NULL;
#define CHEAT_LOCK()   do { if (cheat_mtx) YabThreadLock(cheat_mtx); } while (0)
#define CHEAT_UNLOCK() do { if (cheat_mtx) YabThreadUnLock(cheat_mtx); } while (0)

#define DoubleWordSwap(x) x = (((x & 0xFF000000) >> 24) + \
                              ((x & 0x00FF0000) >> 8) + \
                              ((x & 0x0000FF00) << 8) + \
                              ((x & 0x000000FF) << 24));

//////////////////////////////////////////////////////////////////////////////

int CheatInit(void)
{
   // A second CheatInit() without CheatDeInit() leaked the previous list.
   if (cheatlist)
      CheatDeInit();

   if (cheat_mtx == NULL)
      cheat_mtx = YabThreadCreateMutex();

   numcheats = 0;
   cheatsize = 10;
   if ((cheatlist = (cheatlist_struct *)calloc(cheatsize, sizeof(cheatlist_struct))) == NULL)
      return -1;
   cheatlist[0].type = CHEATTYPE_NONE;

   return 0;
}

//////////////////////////////////////////////////////////////////////////////

void CheatDeInit(void)
{
   int i;

   if (cheatlist)
   {
      // Free the descriptions too, they were leaked before.
      for (i = 0; i < numcheats; i++)
      {
         if (cheatlist[i].desc)
            free(cheatlist[i].desc);
      }
      free(cheatlist);
   }
   cheatlist = NULL;

   // YabauseDeInit() followed by YabauseInit() (stopping a game and starting
   // another one) calls CheatInit() again with a 10-entry list: a stale
   // numcheats made the next CheatAddCode() or CheatClearCodes() access the
   // list past its end.
   numcheats = 0;
   cheatsize = 0;

   if (cheat_mtx)
   {
      YabThreadFreeMutex(cheat_mtx);
      cheat_mtx = NULL;
   }
}

//////////////////////////////////////////////////////////////////////////////

int CheatAddCode(int type, u32 addr, u32 val)
{
   if (cheatlist == NULL)
      return -1;

   // An unknown type would never be applied, and CHEATTYPE_NONE would end
   // the list early in CheatDoPatches().
   if (type <= CHEATTYPE_NONE || type > CHEATTYPE_LONGWRITE)
      return -1;

   // The list must hold the new entry plus the CHEATTYPE_NONE terminator.
   // Grow it before writing anything, so that a failed realloc leaves the
   // list exactly as it was (the old pointer stays valid on failure).
   CHEAT_LOCK();
   if (numcheats + 1 >= cheatsize)
   {
      int newsize = cheatsize * 2;
      cheatlist_struct *newlist = (cheatlist_struct *)realloc(cheatlist, sizeof(cheatlist_struct) * newsize);

      if (newlist == NULL)
      {
         CHEAT_UNLOCK();
         return -1;
      }

      memset(&newlist[cheatsize], 0, sizeof(cheatlist_struct) * (newsize - cheatsize));
      cheatlist = newlist;
      cheatsize = newsize;
   }

   cheatlist[numcheats].type = type;
   cheatlist[numcheats].addr = addr;
   cheatlist[numcheats].val = val;
   cheatlist[numcheats].desc = NULL;
   cheatlist[numcheats].enable = 1;
   numcheats++;

   cheatlist[numcheats].type = CHEATTYPE_NONE;
   CHEAT_UNLOCK();

   return 0;
}

//////////////////////////////////////////////////////////////////////////////

// Action Replay codes
//
// A code is an 8-digit address followed by a 4-digit value. The type is
// the top digit of the address:
//   1xxxxxxx yyyy  word write
//   3xxxxxxx 00yy  byte write
//   Dxxxxxxx yyyy  apply the next code only if the word at xxxxxxx == yyyy
//   Fxxxxxxx yyyy  master code (hooks the cartridge on a real Saturn)
//   Bxxxxxxx yyyy  master code (second line)
//   0xxxxxxx yyyy  write once: not supported
//
// Accepted text forms, several codes in one string:
//   "1605C942 270F"                     the Qt dialog
//   "1605C942+270F"                     the libretro database, where '+'
//   "F6000914+C305+B6002800+0000"       separates every field
//   "1605C942270F"                      12 digits without separator
//   "D60B374E 0000\n160B374E 0005"      one code per line
// The separators are blanks, '+', ',' and ';'. Any other character makes
// the whole string invalid, so "00??" (a value the user has to fill in)
// and a 7 or 9-digit address are rejected rather than read as a wrong
// value. The old sscanf("%08lX %04hX") read the sign of "+270F" as part of
// the value and stored 0x0270, and only the first code of the string was
// used.

#define CHEAT_AR_MAX 256

typedef struct
{
   u32 addr;
   u16 val;
} arcode_struct;

static int IsArSeparator(char c)
{
   return c == ' ' || c == '\t' || c == '\r' || c == '\n' ||
          c == '+' || c == ',' || c == ';';
}

static u32 HexToU32(const char *p, int len)
{
   u32 v = 0;
   int i;

   for (i = 0; i < len; i++)
   {
      char c = p[i];
      v <<= 4;
      if (c >= '0' && c <= '9')
         v |= (u32)(c - '0');
      else
         v |= (u32)(toupper((unsigned char)c) - 'A' + 10);
   }

   return v;
}

// Splits the string into codes. Returns the number of codes, or -1 when the
// string is not a list of valid codes.
static int ParseARCodes(const char *code, arcode_struct *out, int max)
{
   const char *p = code;
   const char *tok[2 * CHEAT_AR_MAX];
   int toklen[2 * CHEAT_AR_MAX];
   int ntok = 0;
   int count = 0;
   int i;

   if (code == NULL)
      return -1;

   // Hexadecimal tokens between separators
   while (*p)
   {
      const char *start;

      if (IsArSeparator(*p))
      {
         p++;
         continue;
      }

      start = p;
      while (*p && isxdigit((unsigned char)*p))
         p++;

      if (p == start || (*p && !IsArSeparator(*p)))
         return -1;
      if (ntok >= 2 * CHEAT_AR_MAX)
         return -1;

      tok[ntok] = start;
      toklen[ntok] = (int)(p - start);
      ntok++;
   }

   for (i = 0; i < ntok; )
   {
      if (count >= max)
         return -1;

      if (toklen[i] == 12)
      {
         out[count].addr = HexToU32(tok[i], 8);
         out[count].val = (u16)HexToU32(tok[i] + 8, 4);
         i++;
      }
      else if (toklen[i] == 8 && i + 1 < ntok &&
               toklen[i + 1] >= 1 && toklen[i + 1] <= 4)
      {
         out[count].addr = HexToU32(tok[i], 8);
         out[count].val = (u16)HexToU32(tok[i + 1], toklen[i + 1]);
         i += 2;
      }
      else
         return -1;

      count++;
   }

   return count;
}

// Converts an Action Replay code. Returns 1 and sets type/addr/val for a
// code to add, 0 for a master code (nothing to do in an emulator), -1 for
// an unsupported code.
static int ARCodeToCheat(const arcode_struct *ar, int *type, u32 *addr, u32 *val)
{
   *addr = ar->addr & 0x0FFFFFFF;
   *val = ar->val;

   switch (ar->addr >> 28)
   {
      case 0x1:
         *type = CHEATTYPE_WORDWRITE;
         return 1;
      case 0x3:
         *type = CHEATTYPE_BYTEWRITE;
         return 1;
      case 0xD:
         *type = CHEATTYPE_ENABLE;
         return 1;
      case 0xB:
      case 0xF:
         return 0;
      case 0x0:
         // One time word write (fix me)
      default:
         return -1;
   }
}

int CheatAddARCode(const char *code)
{
   arcode_struct ar[CHEAT_AR_MAX];
   int type[CHEAT_AR_MAX];
   u32 addr[CHEAT_AR_MAX];
   u32 val[CHEAT_AR_MAX];
   int n, i, added = 0, first;

   if (cheatlist == NULL)
      return -1;

   if ((n = ParseARCodes(code, ar, CHEAT_AR_MAX)) <= 0)
      return -1;

   // Check every code before adding any: a cheat is added completely or
   // not at all. Adding only part of it could apply a write without the
   // condition that goes with it.
   for (i = 0; i < n; i++)
   {
      int t, r = ARCodeToCheat(&ar[i], &t, &addr[added], &val[added]);

      if (r < 0)
         return -1;
      if (r == 0)
         continue;
      type[added++] = t;
   }

   // A condition at the end of the string has no code to control: drop it
   // (some database entries end with one) and keep the codes before it.
   while (added > 0 && type[added - 1] == CHEATTYPE_ENABLE)
      added--;

   // Nothing to add (master codes only). The callers set the description
   // of the last code of the list after a success, so do not report one.
   if (added == 0)
      return -1;

   first = numcheats;
   for (i = 0; i < added; i++)
   {
      if (CheatAddCode(type[i], addr[i], val[i]) != 0)
      {
         while (numcheats > first)
            CheatRemoveCodeByIndex(numcheats - 1);
         return -1;
      }
   }

   return 0;
}

//////////////////////////////////////////////////////////////////////////////

static int FindCheat(int type, u32 addr, u32 val)
{
   int i;

   for (i = 0; i < numcheats; i++)
   {
      if (cheatlist[i].type == type &&
          cheatlist[i].addr == addr &&
          cheatlist[i].val == val)
         return i;
   }

   return -1;
}

//////////////////////////////////////////////////////////////////////////////

int CheatChangeDescription(int type, u32 addr, u32 val, char *desc)
{
   int i;

   if ((i = FindCheat(type, addr, val)) == -1)
      // There is no matches, so let's bail
      return -1;

   return CheatChangeDescriptionByIndex(i, desc);
}

//////////////////////////////////////////////////////////////////////////////

int CheatChangeDescriptionByIndex(int i, char *desc)
{
   char *newdesc;

   // The callers pass "count - 1" after adding a code: check the index
   // rather than writing outside the list when nothing was added.
   if (cheatlist == NULL || i < 0 || i >= numcheats)
      return -1;

   if ((newdesc = strdup(desc ? desc : "")) == NULL)
      return -1;

   // Free old description(if existing)
   if (cheatlist[i].desc)
      free(cheatlist[i].desc);

   cheatlist[i].desc = newdesc;
   return 0;
}

//////////////////////////////////////////////////////////////////////////////

int CheatRemoveCode(int type, u32 addr, u32 val)
{
   int i;

   if ((i = FindCheat(type, addr, val)) == -1)
      // There is no matches, so let's bail
      return -1;

   return CheatRemoveCodeByIndex(i);
}

//////////////////////////////////////////////////////////////////////////////

// The caller holds the mutex.
static int RemoveCodeLocked(int i)
{
   if (cheatlist == NULL || i < 0 || i >= numcheats)
      return -1;

   // If there's a description, free the memory.
   if (cheatlist[i].desc)
   {
      free(cheatlist[i].desc);
      cheatlist[i].desc = NULL;
   }

   // Move all entries one forward
   for (; i < numcheats-1; i++)
      memcpy(&cheatlist[i], &cheatlist[i+1], sizeof(cheatlist_struct));

   numcheats--;

   // Set the last one to type none
   cheatlist[numcheats].type = CHEATTYPE_NONE;

   return 0;
}

int CheatRemoveCodeByIndex(int i)
{
   int ret;

   CHEAT_LOCK();
   ret = RemoveCodeLocked(i);
   CHEAT_UNLOCK();
   return ret;
}

//////////////////////////////////////////////////////////////////////////////

int CheatRemoveARCode(const char *code)
{
   arcode_struct ar[CHEAT_AR_MAX];
   int n, i, ret = 0, removed = 0;

   if (cheatlist == NULL)
      return -1;

   if ((n = ParseARCodes(code, ar, CHEAT_AR_MAX)) <= 0)
      return -1;

   // Same parsing as CheatAddARCode(); master codes were never added.
   for (i = 0; i < n; i++)
   {
      int type;
      u32 addr, val;
      int r = ARCodeToCheat(&ar[i], &type, &addr, &val);

      if (r < 0)
         return -1;
      if (r == 0)
         continue;
      if (CheatRemoveCode(type, addr, val) != 0)
         ret = -1;
      else
         removed++;
   }

   return removed ? ret : -1;
}

//////////////////////////////////////////////////////////////////////////////

void CheatClearCodes(void)
{
   CHEAT_LOCK();
   while (numcheats > 0)
      RemoveCodeLocked(numcheats-1);
   CHEAT_UNLOCK();
}

//////////////////////////////////////////////////////////////////////////////

void CheatEnableCode(int index)
{
   if (cheatlist == NULL || index < 0 || index >= numcheats)
      return;
   cheatlist[index].enable = 1;
}

//////////////////////////////////////////////////////////////////////////////

void CheatDisableCode(int index)
{
   if (cheatlist == NULL || index < 0 || index >= numcheats)
      return;
   cheatlist[index].enable = 0;
}

//////////////////////////////////////////////////////////////////////////////

static void CheatApply(SH2_struct *sh)
{
   int i;

   if (cheatlist == NULL)
      return;

   // SH2MappedMemoryWrite*() already calls SH2WriteNotify() for both CPUs:
   // the extra call that followed every write here is removed.
   for (i = 0; ; i++)
   {
      switch (cheatlist[i].type)
      {
         case CHEATTYPE_NONE:
            return;
         case CHEATTYPE_ENABLE:
            // Conditional code (Action Replay "D" code): the word at addr is
            // compared with val and only the NEXT code depends on it. When the
            // test fails, skip that one code and keep going; the codes after
            // it are independent and must still be applied. The old "return"
            // aborted every remaining code of the list.
            if (cheatlist[i].enable == 0)
               continue;
            LOG("CheatDoPatches %08X", cheatlist[i].addr);
            if (SH2MappedMemoryReadWord(sh, cheatlist[i].addr) != (u16)cheatlist[i].val)
            {
               // A conditional code at the end of the list has nothing to
               // skip: stop here rather than stepping over the terminator.
               if (cheatlist[i + 1].type == CHEATTYPE_NONE)
                  return;
               i++;
            }
            break;
         case CHEATTYPE_BYTEWRITE:
            if (cheatlist[i].enable == 0)
               continue;
            LOG("CheatDoPatches %08X", cheatlist[i].addr);
            SH2MappedMemoryWriteByte(sh, cheatlist[i].addr, (u8)cheatlist[i].val);
            break;
         case CHEATTYPE_WORDWRITE:
            if (cheatlist[i].enable == 0)
               continue;
            LOG("CheatDoPatches %08X", cheatlist[i].addr);
            SH2MappedMemoryWriteWord(sh, cheatlist[i].addr, (u16)cheatlist[i].val);
            break;
         case CHEATTYPE_LONGWRITE:
            if (cheatlist[i].enable == 0)
               continue;
            LOG("CheatDoPatches %08X", cheatlist[i].addr);
            SH2MappedMemoryWriteLong(sh, cheatlist[i].addr, cheatlist[i].val);
            break;
      }
   }
}

//////////////////////////////////////////////////////////////////////////////

void CheatDoPatches(SH2_struct *sh)
{
   /* The cheats go through the SH-2 memory handlers outside its execution
      loop: a memory breakpoint on an address they use would be armed there,
      never reported, and would not fire any more. */
   const int armed = sh->bp.inbreakpoint;

   sh->bp.inbreakpoint = 1;
   CHEAT_LOCK();
   CheatApply(sh);
   CHEAT_UNLOCK();
   sh->bp.inbreakpoint = armed;
}

//////////////////////////////////////////////////////////////////////////////

cheatlist_struct *CheatGetList(int *cheatnum)
{
   if (cheatnum == NULL)
      return NULL;

   *cheatnum = numcheats;
   return cheatlist;
}

//////////////////////////////////////////////////////////////////////////////

// 1 when the entry is left out of the file by CheatSaveExcept().
static int SkippedBySave(const cheatlist_struct *c, const char *skipprefix)
{
   return skipprefix && skipprefix[0] && c->desc &&
          strncmp(c->desc, skipprefix, strlen(skipprefix)) == 0;
}

int CheatSave(const char *filename)
{
   return CheatSaveExcept(filename, NULL);
}

// Writes the list without the entries whose description starts with
// skipprefix (the "Freeze" codes of the cheat search, which must not stay in
// the file of the game). The live list is not touched: it used to be emptied
// and rebuilt around the save, which the emulation thread could see.
int CheatSaveExcept(const char *filename, const char *skipprefix)
{
   FILE *fp;
   int i;
   int num = 0;
   IOCheck_struct check = { 0, 0 };
   const char zero = '\0';

   if (!filename)
      return -1;

   if ((fp = fopen(filename, "wb")) == NULL)
      return -1;

   CHEAT_LOCK();

   for (i = 0; i < numcheats; i++)
      if (!SkippedBySave(&cheatlist[i], skipprefix))
         num++;

   // Through ywrite() so that a write error is reported too.
   ywrite(&check, (void *)"YCHT", 1, 4, fp);
#ifndef WORDS_BIGENDIAN
   DoubleWordSwap(num);
#endif
   ywrite(&check, (void *)&num, sizeof(int), 1, fp);

   for(i = 0; i < numcheats; i++)
   {
      u8 descsize;
      size_t desclen;

      if (SkippedBySave(&cheatlist[i], skipprefix))
         continue;
      // Codes added with CheatAddARCode() or CheatAddCode() have no
      // description until one is set: save them with an empty one.
      const char *desc = cheatlist[i].desc ? cheatlist[i].desc : "";
      cheatlist_struct cheat;

      memcpy(&cheat, &cheatlist[i], sizeof(cheatlist_struct));
#ifndef WORDS_BIGENDIAN
      DoubleWordSwap(cheat.type);
      DoubleWordSwap(cheat.addr);
      DoubleWordSwap(cheat.val);
      DoubleWordSwap(cheat.enable);
#endif
      ywrite(&check, (void *)&cheat.type, sizeof(int), 1, fp);
      ywrite(&check, (void *)&cheat.addr, sizeof(u32), 1, fp);
      ywrite(&check, (void *)&cheat.val, sizeof(u32), 1, fp);

      // The size is stored on one byte and includes the final '\0': a
      // description is cut to 254 characters and always terminated, so
      // CheatLoad() reads back a valid string.
      desclen = strlen(desc);
      if (desclen > 254)
         desclen = 254;
      descsize = (u8)(desclen + 1);
      ywrite(&check, (void *)&descsize, sizeof(u8), 1, fp);
      if (desclen > 0)
         ywrite(&check, (void *)desc, sizeof(char), desclen, fp);
      ywrite(&check, (void *)&zero, sizeof(char), 1, fp);

      ywrite(&check, (void *)&cheat.enable, sizeof(int), 1, fp);
   }

   CHEAT_UNLOCK();

   if (fclose(fp) != 0 || check.done != check.size)
      return -1;

   return 0;
}

//////////////////////////////////////////////////////////////////////////////

// Upper bound on the code count read from a file, so that a corrupted
// header cannot ask for a huge allocation.
#define CHEAT_LOAD_MAX 65536

static void FreeCheatArray(cheatlist_struct *list, int count)
{
   int i;

   for (i = 0; i < count; i++)
   {
      if (list[i].desc)
         free(list[i].desc);
   }
   free(list);
}

int CheatLoad(const char *filename)
{
   FILE *fp;
   int i;
   int num = 0;
   int newsize;
   char id[4];
   char desc[256];
   cheatlist_struct *newlist;
   IOCheck_struct check = { 0, 0 };

   if (!filename || cheatlist == NULL)
      return -1;

   if ((fp = fopen(filename, "rb")) == NULL)
      return -1;

   yread(&check, (void *)id, 1, 4, fp);
   if (check.done != check.size || strncmp(id, "YCHT", 4) != 0)
   {
      fclose(fp);
      return -2;
   }

   yread(&check, (void *)&num, sizeof(int), 1, fp);
#ifndef WORDS_BIGENDIAN
   DoubleWordSwap(num);
#endif
   if (check.done != check.size || num < 0 || num > CHEAT_LOAD_MAX)
   {
      fclose(fp);
      return -3;
   }

   // The file is read into a separate list: if it turns out to be truncated
   // or corrupted, the codes currently loaded are left untouched. The list
   // is sized for every code plus the CHEATTYPE_NONE terminator, and calloc
   // leaves the terminator (type 0) and every desc pointer (NULL) set.
   newsize = cheatsize;
   while (num + 1 > newsize)
      newsize *= 2;

   if ((newlist = (cheatlist_struct *)calloc(newsize, sizeof(cheatlist_struct))) == NULL)
   {
      fclose(fp);
      return -1;
   }

   for(i = 0; i < num; i++)
   {
      u8 descsize = 0;

      yread(&check, (void *)&newlist[i].type, sizeof(int), 1, fp);
      yread(&check, (void *)&newlist[i].addr, sizeof(u32), 1, fp);
      yread(&check, (void *)&newlist[i].val, sizeof(u32), 1, fp);
      yread(&check, (void *)&descsize, sizeof(u8), 1, fp);
      if (descsize > 0)
         yread(&check, (void *)desc, sizeof(char), descsize, fp);
      // descsize is at most 255, so desc[descsize] is always inside the
      // buffer; files written by older versions may lack the final '\0'.
      desc[descsize] = '\0';
      yread(&check, (void *)&newlist[i].enable, sizeof(int), 1, fp);
#ifndef WORDS_BIGENDIAN
      DoubleWordSwap(newlist[i].type);
      DoubleWordSwap(newlist[i].addr);
      DoubleWordSwap(newlist[i].val);
      DoubleWordSwap(newlist[i].enable);
#endif

      if (check.done != check.size ||
          newlist[i].type <= CHEATTYPE_NONE || newlist[i].type > CHEATTYPE_LONGWRITE)
      {
         // A CHEATTYPE_NONE entry would end the list early in
         // CheatDoPatches(); an unknown type would never be applied.
         FreeCheatArray(newlist, i + 1);
         fclose(fp);
         return -3;
      }

      newlist[i].desc = strdup(desc);
   }

   fclose(fp);

   CHEAT_LOCK();
   while (numcheats > 0)
      RemoveCodeLocked(numcheats - 1);
   free(cheatlist);
   cheatlist = newlist;
   cheatsize = newsize;
   numcheats = num;
   cheatlist[numcheats].type = CHEATTYPE_NONE;
   CHEAT_UNLOCK();

   return 0;
}

//////////////////////////////////////////////////////////////////////////////
