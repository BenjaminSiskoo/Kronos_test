#ifndef __STV_INCLUDE_H__
#define __STV_INCLUDE_H__

#include "core.h"

#ifdef __cplusplus
extern "C" {
#endif
int STVGetRomList(const char *dir, int force);
char* getSTVGameName(int id);
int STVGetSingle(const char *pathfile, const char *biospath, char** romset);
int STVSingleInit(const char *gamepath, const char *biospath, const char *eepromdir, int stv_favorite_region);
int STVInit(const char* romset, const char *path, const char *eepromdir, int stv_favorite_region);
int STVDeInit();
/* romset of the ST-V game loaded, empty string if none */
const char* STVGetLoadedRomset(void);
/* Sport Fishing 2 (sfish2, sfish2j): a ST-V board with the CD-UNIT (Saturn CD block
   on the A-bus CS2). STVRomsetHasCdUnit() tells it from the romset name alone
   (usable before the game is loaded), STVHasCdUnit() for the game loaded. */
int STVRomsetHasCdUnit(const char *romset);
int STVHasCdUnit(void);
/* SMPC area code (OREG9: 1 J, 2 T, 4 U, C E) of the ST-V game loaded: the
   region of the board, from the game's regions and the favorite region. 0 if
   no game. Used instead of the disc region for the games with a CD-UNIT. */
int STVGetAreaCode(void);
#ifdef __cplusplus
}
#endif

#define MAX_GAME_FILES 40

#define MAX_LENGTH_FILENAME 128
#define MAX_LENGTH_FILEPATH 1024

// STV, STV6B, STVMP, VMAHJONG and MYFAIRLD are properly hooked at the
// moment (the last three via the Sega Mahjong Panel - see PERMAHJONG_A in
// peripheral.h). The others might require tweaks.
typedef enum{
  STV,
  STV6B,
  BATMANFR,
  CRITCRSH,
  STVMP,
  MICROMBC,
  MYFAIRLD,
  PATOCAR,
  VMAHJONG,
  // danchih (Danchi de Hanafuda): MAME runs it on the stvmp config, i.e.
  // the same row-scan mux as the Mahjong Panel (PerMahjongPanelEnabled()
  // covers it). Kept as its own type for a dedicated hanafuda key layout.
  // Hooked like MAME, not yet tested in game.
  STVHANAFUDA,
  // wwshin (Waku Waku Shinkansen): MAME "wwshin" port set, PORT-G bit 0
  // winch + pedals on PORT-AD channels 0 (accelerate) and 1 (brake).
  WWSHIN,
  // MAME port sets fanzonem (lever + hopper/door switches, PORT-A/B remapped),
  // wasafari (Winch on PORT-G bit 0) and aclub (most lines unused).
  FANZONEM,
  WASAFARI,
  ACLUB,
  // tsuribor: fishing rods on PORT-AD AN0 (P1) / AN1 (P2), driven by the cabinet
  // left/right keys (see peripheral.c).
  TSURIBOR,
  // yattrmnp (Yatterman Plus): medal game with RS-422 satellite stations
  // (commsatyatter.c). Jam sensors, door, CLEAN switch, lift and hopper
  // are inputs of the I/O gate array that idle low (see peripheral.c).
  YATTERMNP,
  // sfish2/sfish2j (Sport Fishing 2): fishing rod on PORT-AD AN0 (angle) and
  // PORT-G counter 1 (reel handle), see PerSfishExec() in peripheral.c.
  SFISH2
} inputType;

typedef enum{
  BIOS_BLOB,
  HEADER_BLOB,
  GAME_BYTE_BLOB,
  GAME_WORD_BLOB,
  EEPROM_BLOB,
  /* Sound ROM of the Acclaim RAX board (Batman Forever), loaded into its
     own 16 MB region at `offset` (MAME ROM_REGION "rax"). Optional: the
     game still boots without it, only the RAX audio is missing. */
  RAX_BLOB,
  /* ROM programme d'un CPU d'E/S externe (MAME region "io_cpu", yattrmnp):
     non emulee, jamais requise pour reconnaitre le jeu. */
  IO_CPU_BLOB,
  /* ROM de cartouche (meme chargement que GAME_WORD_BLOB) dont l'absence du
     zip n'empeche pas de reconnaitre le jeu : support de ROM non peuple ou
     blob "tout a 0xFF" qui n'est pas dumpe. Absent, sa zone est remplie de
     0xFF (MAME : ROMREGION_ERASEFF). */
  GAME_WORD_BLOB_OPT,
  GAME_END
} blobType;

typedef enum{
  STV_REGION_EU = 1,
  STV_REGION_US = 2,
  STV_REGION_JP = 4,
  STV_REGION_TW = 8,
  STV_DEBUG = 16, // Not used
  STV_DEV = 32 // Not used
} biosRegion;

typedef struct FileEntry_s{
  blobType type;
  char filename[MAX_LENGTH_FILENAME];
  u32 offset;
  u32 length;
  u32 crc32;
} FileEntry;

typedef struct Game_s{
  char* romset;
  char* parent;
  char* name;
  u32 regions;
  u32 key;
  u8 rotated;
  void (*init)(void);
  const u8* eeprom;
  FileEntry blobs[MAX_GAME_FILES];
  inputType input;
} Game;

typedef struct GameLink_s{
  const Game* entry;
  char path[MAX_LENGTH_FILEPATH];
} GameLink;

typedef struct BiosFileEntry_s{
  blobType type;
  biosRegion region;
  char filename[MAX_LENGTH_FILENAME];
  u32 offset;
  u32 length;
  u32 crc32;
} BiosFileEntry;

typedef struct Bios_s{
  char* romset;
  char* name;
  BiosFileEntry blobs[MAX_GAME_FILES];
} Bios;

typedef struct BiosLink_s{
  const Bios* entry;
  char path[MAX_LENGTH_FILEPATH];
} BiosLink;

extern char* getSTVGameName(int id);
extern char* getSTVRomset(int id);

#endif
