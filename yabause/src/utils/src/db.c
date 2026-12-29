#include <sys/stat.h>
#include <stdio.h>
#include <string.h>

#include "cs0.h"
#include "cs2.h"
#include "db.h"

#define NB_GAMES_DB 36

static GameDB GameDBList[NB_GAMES_DB] = {
   // note : SNK games were developped for 1MB cart,
   // several of them are known for having issues with 4MB,
   // let's play it safe by only using 1MB on those
   { "T-3105G", 0, CART_DRAM8MBIT, NULL }, // Real Bout Garou Densetsu
   { "T-3119G", 0, CART_DRAM8MBIT, NULL }, // Real Bout Garou Densetsu Special
   { "T-3116G", 0, CART_DRAM8MBIT, NULL }, // Samurai Spirits - Amakusa Kourin
   { "T-3104G", 0, CART_DRAM8MBIT, NULL }, // Samurai Spirits - Zankurou Musouken
   { "T-3108G", 0, CART_DRAM8MBIT, NULL }, // The King of Fighters '96
   { "T-3121G", 0, CART_DRAM8MBIT, NULL }, // The King of Fighters '97
   { "T-1515G", 0, CART_DRAM8MBIT, NULL }, // Waku Waku 7
   { "T-3111G", 0, CART_DRAM8MBIT, NULL }, // Metal Slug
   { "GS-9107", 0, CART_DRAM8MBIT, NULL }, // Fighter's History Dynamite
   // Die Hard Trilogy : cartouche 1 Mo. Verifie dans Kronos : la version
   // Europe ne demarre pas sans elle (Mednafen, ss/db.cpp cartdb, indique
   // au contraire un plantage avec une cartouche RAM).
   // L'Europe a le meme code produit que les USA dans l'IP.BIN : T-16103H,
   // zone "EAL" (verifie dans Kronos sur Die Hard Trilogy (Europe)
   // (En,Fr,De,Es,It,Sv), redump ; Mednafen : "Europe/USA"). L'ancienne
   // entree "T-16103H-09" (11 caracteres) ne pouvait jamais correspondre au
   // champ de 10 caracteres de l'IP.BIN.
   { "GS-9123", 0, CART_DRAM8MBIT, NULL }, // Die Hard Trilogy (Japan)
   { "T-16103H", 0, CART_DRAM8MBIT, NULL }, // Die Hard Trilogy (Europe/USA)
   { "T-81", 0, CART_DRAM8MBIT, NULL }, // Destruction Derby Prototype
   { "T-14423G", 0, CART_DRAM8MBIT, NULL }, // Sol Divide (Japan)  
   // other games should be fine with 4MB cart
   { "T-1521G", 0, CART_DRAM32MBIT, NULL }, // Astra Superstars
   { "T-9904G", 0, CART_DRAM32MBIT, NULL }, // Magical Night Dreams - Cotton 2
   { "T-1217G", 0, CART_DRAM32MBIT, NULL }, // Cyberbots - Fullmetal Madness
   { "T-1245G", 0, CART_DRAM32MBIT, NULL }, // Dungeons & Dragons Collection - Shadow over Mystara
   { "T-1248G", 0, CART_DRAM32MBIT, NULL }, // Final Fight Revenge
   { "T-20109G", 0, CART_DRAM32MBIT, NULL }, // Friends: Seishun no Kagayaki
   { "T-14411G", 0, CART_DRAM32MBIT, NULL }, // Groove On Fight: Gouketsuji Ichizoku 3
   { "T-7032H-50", 0, CART_DRAM32MBIT, NULL }, // Marvel Super Heroes (Europe)
   { "T-1214H", 0, CART_DRAM32MBIT, NULL }, // Marvel Super Heroes
   { "T-1215G", 0, CART_DRAM32MBIT, NULL }, // Marvel Super Heroes (Japan)
   { "T-1238G", 0, CART_DRAM32MBIT, NULL }, // Marvel Super Heroes vs. Street Fighter
   { "T-22205G", 0, CART_DRAM32MBIT, NULL }, // Noël 3
   { "T-20114G", 0, CART_DRAM32MBIT, NULL }, // Pia Carrot e Youkoso!! 2
   { "T-1230G", 0, CART_DRAM32MBIT, NULL }, // Pocket Fighter
   { "T-1246G", 0, CART_DRAM32MBIT, NULL }, // Street Fighter Alpha 3
   { "T-16510G", 0, CART_DRAM32MBIT, NULL }, // Super Real Mahjong P7
   { "T-1229G", 0, CART_DRAM32MBIT, NULL }, // Vampire Savior
   { "T-1226G", 0, CART_DRAM32MBIT, NULL }, // X-Men vs. Street Fighter
   // the following rom filenames are based on MAME, themselves based on stickers/labels on the cart's chip
   { "MK-81088", 0, CART_ROM16MBIT, "mpr-18811-mx.ic1" }, // The King of Fighters '95
   { "T-3101G", 0, CART_ROM16MBIT, "mpr-18811-mx.ic1" }, // The King of Fighters '95
   { "T-13308G", 0, CART_ROM16MBIT, "mpr-19367-mx.ic1" }, // Ultraman: Hikari no Kyojin Densetsu
   // this game is a prototype without game_code
   { NULL, 0x3939393939393939, CART_DRAM128MBIT, NULL } // Heart of Darkness
};

/* Jeux qui ont besoin de l'emulation du cache SH-2 : elle est activee pour
   eux meme si l'option est desactivee (voir DBLookupForceSH2Cache()).

   Sur la console le cache des deux SH-2 existe toujours ; sans son
   emulation, Kronos applique un modele de temps simplifie (chaque lecture
   d'instruction en Work RAM se paie) et ne reproduit ni les donnees perimees
   en cache ni les durees relatives maitre/esclave dont certains jeux
   dependent.

   Sources :
   - verifie dans Kronos : les jeux de la premiere partie de la liste ;
   - Mednafen (ss/db.c, liste des modes de cache, CPUCACHE_EMUMODE_FULL,
     "Fixes graphical glitches") : Virtua Fighter et Virtua Fighter Remix,
     toutes regions.

   Virtua Fighter (Europe), MK_8100550, analyse dans Kronos : le maitre et
   l'esclave se servent tous deux des variables 0609EA40 / 0609EA44 (adresse
   cache) comme brouillon. L'esclave, dans la fonction du sol du ring
   (0601B380-0601B568), y ecrit 4.0 et 7.0, empile quatre registres, puis les
   relit pour calculer par division en virgule fixe (060069B8) l'echelle X/Z
   du sol, 1.75. Le maitre ecrit les memes variables (0603420A, 06034136).
   Sur la console, chaque SH-2 relit sa propre ligne de cache (ecriture
   immediate qui met a jour la ligne presente) et les durees relatives
   maitre/esclave sont celles du cache reel ; Mednafen n'affiche le jeu
   correctement qu'avec l'emulation complete du cache. Sans elle, dans
   Kronos, la relecture de l'esclave voit l'ecriture du maitre : le diviseur devient quelconque (12D2H, 2759H,
   B385H... au lieu de 40000H), l'echelle vaut -16.25, -20.5 ou 0.024,
   le sol est projete hors de l'ecran et ses polygones sont tous rejetes
   (table 060D0000 vide) : le ring disparait une a trois images pendant
   les coups.

   Dans la partie reprise de Mednafen, seul Virtua Fighter (Europe) a ete
   analyse dans Kronos. Un jeu de cette liste qui regresserait avec le cache
   emule doit en etre retire. */
static const char * const SH2CacheDBList[] = {
   // verifie dans Kronos
   "T-38001G", // Another Memories (Japan)
   "191x76", // Astal (Brazil)
   "MK-81019", // Astal (USA)
   "GS-9172", // Chisato Moritaka Watarasebashi / Lala Sunshine
   "T-27810G", // Device Reign (Japan)
   "T-26408G", // Fully Cowled Mini Yonku - Super Factory (Japan)
   "T-22303G", // Ginga Eiyuu Densetsu Plus (Japan)
   "T-7645G", // Ishin no Arashi (Japan)
   "T-14101G", // Kamen Rider - Sakusen File 1 (Japan)
   "GS-9019", // Kisuishou Densetsu Astal (Japan)
   "T-9115G", // Murakoshi Seikai no Bakuchou Nihon Rettou
   "T-1524G", // Photo Genic (Japan)
   "T-30002G", // Real Sound - Kaze no Regret (Japan) (disques 1 a 4, meme code produit)
   "T-30812G", // Shutsudou! Miniskirt Police (Japan)
   "T-14423G", // Sol Divide (Japan)
   "T-17703G", // Tennis Arena (Japan)
   "T-32508G", // Tilk ~Aoi Umi kara Kita Shoujo (Japan)
   "T-27804G", // Yuukyuu Gensoukyoku (Japan)
   "T-27807G", //Yuukyuu Gensoukyoku 2nd Album (Japan)
   "6106842", // Yuukyuu Gensoukyoku 2nd Album (Japan) (Demo) -- en-tete SEGA TP T-278
   "T-27808G", // Yuukyuu Gensoukyoku ensemble (Japan)
   "T-27809G", // Yuukyuu Gensoukyoku ensemble 2 (Japan)
   "T-27806G", //Yuukyuu no Kobako Official Collection (Japan)
   "T-21401G", // Zero4 Champ DooZy-J Type-R (Japan)
   // Mednafen CPUCACHE_EMUMODE_FULL
   "GS-9001",    // Virtua Fighter (Japan)
   "MK-81005",   // Virtua Fighter (USA)
   "MK_8100550", // Virtua Fighter (Europe) -- sol du ring qui disparait
   "GS-9039",    // Virtua Fighter Remix (Japan)
   "MK-81023",   // Virtua Fighter Remix (USA)
   "MK-8102350", // Virtua Fighter Remix (Europe)
   "SG-7103",    // Virtua Fighter Remix (SegaNet)
   NULL
};

/* Jeux qui gardent l'ancien cout du fetch d'instruction sans emulation du
   cache (voir SH2FetchWord() dans memory.c) : chaque fetch en Work RAM paie
   un changement de rangee DRAM, rangee partagee avec les donnees. Ils
   gardent aussi l'ancien cout des acces au bus (SH2BusCostEnabled() dans
   memory.c : ecritures Work RAM-H, registres SCU, B-Bus), ajoute apres
   cette liste et qui recassait Ishin no Arashi et Yuukyuu Gensoukyoku
   Ensemble (voir memory.c).

   Space Jam : l'ordonnanceur de taches du jeu (06020242) lit EXTEN puis
   VCNT au debut de chaque trame et en deduit le temps deja ecoule
   (VCNT x 229 ticks du FRT par ligne, 06020258) ; une tache de chargement
   (06013674) ne travaille que si ce temps reste sous un budget d'environ
   196 lignes (06013712). Le maitre y arrive depuis le V-Blank OUT par un
   chemin d'environ 700 instructions (trois interruptions, lecture des
   manettes au SMPC). Sur la console ce chemin depasse une ligne et VCNT est
   lu a 0. Dans Kronos, ou les acces aux registres SCU/VDP/SMPC, l'entree en
   interruption et les ecritures ne coutent presque rien, il ne tient plus
   qu'avec l'ancien cout du fetch : sinon VCNT est lu a 312, le budget est
   depasse, les taches ne finissent jamais, la reserve de 40 blocs se remplit
   et le jeu s'arrete (lecture volontaire en 00000001, 0602054C) juste avant
   d'entrer en jeu.

   Zero Divide - The Final Conflict : en combat, le maitre construit la
   table indirecte du SCU-DMA niveau 1 (260F8000 / 260FC000) qui recopie la
   liste VDP1 en V-Blank (0604174A). Le prefixe fixe se termine par une
   entree portant le bit de fin ; le maitre ne l'enleve et n'ajoute les
   modeles 3D des combattants que si l'esclave (transformations MAC.L,
   0602Cxxx) a fini avant que lui-meme se mette en attente du V-Blank
   (060050C2, compteur 0606022C). Avec le cout actuel du fetch, l'esclave
   finit dans les memes lignes que le maitre (vers la ligne 115) et arrive
   trop tard une trame sur deux a sept : seule l'en-tete part, les
   combattants restent sur leur pose precedente et les animations sautent
   (saut sans sa descente). Le cout du fetch seul suffit a le provoquer
   (ancien cout des lectures de donnees garde : meme defaut) ; avec l'ancien
   cout du fetch, la liste complete part a chaque trame. Meme cause probable
   que Space Jam : le maitre ne paie presque rien pour ses acces aux
   registres et ses ecritures, l'esclave paie ses defauts de cache.

   Zero Divide est maintenant dans SH2LegacyFetchOnlyDBList (plus bas).

   A retirer quand le cout des acces aux registres (Mednafen : SCU 8 cycles,
   B-Bus 5 a 10 cycles) sera modelise. */
static const char * const SH2LegacyFetchDBList[] = {
   "T-38001G", // Another Memories (Japan)
   "T-10310G", // DX Jinsei Game II
   "T-27810G", // Device Reign (Japan)
   "T-22303G", // Ginga Eiyuu Densetsu Plus
   "T-7645G", // Ishin no Arashi
   "T-14101G", // Kamen Rider - Sakusen File 1
   "T-340", // Machi (Japan) (Demo) (1M)(2M)(4M)
   "6106777", // Machi (Japan)
   "T-9115G", // Murakoshi Seikai no Bakuchou Nihon Rettou
   "T-9109G", // Moon Cradle (Japan)
   "T-30002G", // Real Sound - Kaze no Regret (Japan)
   "T-30812G", // Shutsudou! Miniskirt Police (Japan)
   "T-32508G", // Tilk ~Aoi Umi kara Kita Shoujo
   "T-27804G", // Yuukyuu Gensoukyoku (Japan)
   "T-27807G", //Yuukyuu Gensoukyoku 2nd Album (Japan)
   "T-27808G", // Yuukyuu Gensoukyoku ensemble
   "T-27809G", // Yuukyuu Gensoukyoku ensemble 2
   "T-27806G", //Yuukyuu no Kobako Official Collection (Japan)
   "T-31501G", // Vatlva
   "T-9103G", // Wangan Dead Heat + Real Arrange
   "T-21401G", // Zero4 Champ DooZy-J Type-R (Japan)
   NULL
};

/* Jeux qui gardent l'ancien cout du fetch d'instruction (comme
   SH2LegacyFetchDBList) mais paient le cout actuel des acces au bus
   (SH2BusCostEnabled() dans memory.c).

   Zero Divide - The Final Conflict (mecanisme decrit plus haut), mesures du
   16/11/2026 (chronologie maitre / esclave par tranche de 32 cycles, table
   indirecte du DMA niveau 1 lue au V-Blank IN) : le maitre reveille
   l'esclave (MINIT) vers la ligne 8 et les deux travaillent en parallele ;
   la liste complete (350 a 480 entrees, sinon 5 a 13) part a la trame
   suivante si et seulement si l'esclave revient dans son attente
   (0602C20C) avant que le maitre entre dans la sienne (060050C0).
   - Ancien fetch + ancien cout du bus : esclave 242 000 cycles ; maitre
     260 000 a 281 000 en combat mais 237 000 a 241 000 pendant le travelling
     de camera du debut de match, ou il a moins de travail. L'esclave y
     arrivait 2 000 a 6 000 cycles trop tard (1 a 2,5 %) pendant environ
     120 trames : les combattants restaient figes 6 a 8 trames puis
     sautaient, alors que le sol (VDP2) suivait la camera.
   - Ancien fetch + cout actuel du bus : esclave 232 000 a 243 000, maitre
     256 000 pendant le travelling et 265 000 en combat. Liste complete a
     chaque trame apres les 13 premieres du travelling (1640 trames sur
     1642 ensuite).
   - Cout actuel du fetch, cache emule ou non, et ecritures Work RAM-H
     d'avant 511ad7d51 : esclave en retard ou plantage des deux CPU avant le
     premier combat (esclave appele a une adresse nulle depuis 0602C22A,
     sorti de sa boucle d'attente de FTCSR.ICF, puis exceptions
     d'instruction illegale en 00000002 jusqu'a ecraser sa table de vecteurs
     06000400 ; c'etait le blocage aleatoire apres le retrait du jeu de
     SH2LegacyFetchDBList par 9381b434e).
   L'emulation du cache ne corrige pas ce jeu. Mednafen ne le classe pas en
   CPUCACHE_EMUMODE_FULL : son ChangeLog (1.26.0) le met dans la liste du
   contournement du cache de donnees en lecture, pour les portraits des
   personnages. */
static const char * const SH2LegacyFetchOnlyDBList[] = {
   "T-31601G", // Zero Divide - The Final Conflict (Japan)
   NULL
};

/* Jeux Saturn qui utilisent la carte Video CD (carte MPEG). En dehors des
   Video CD, la carte n'est presentee qu'a ces jeux (voir
   Cs2IsMpegCardPresent() dans cs2.c) ; les autres disques la voient absente.
   La comparaison porte sur le code produit : tous les disques d'un jeu qui
   partagent ce code voient la carte.

   Sources :
   - [MV] : catalogue officiel Sega (sega.jp/fb/segahard/ss/soft*.html),
     marque "Movie Card compatible", avec le code produit ;
   - autres : FAQ GameFAQs "JVC Twin Operator MPEG Card" (liste de John
     Hokanson Jr.) et mdnomad.com/game/ss/environ/mpegcard pour les titres ;
     codes produit pris dans des catalogues (satakore.com, chromagi.com,
     collection.rcgs.jp), non relus sur les disques. */
static const char * const MpegCardDBList[] = {
   // carte obligatoire
   "T-27904G", // Lunar Silver Star Story MPEG-ban (Japan)
   // [MV] au catalogue Sega
   "T-4502G",  // Gungriffon - The Eurasian Conflict (Japan)
   "T-9103G",  // Wangan Dead Heat + Real Arrange (Japan)
   "T-27806G", // Yuukyuu no Kobako Official Collection (Japan)
   "T-27811G", // Yuukyuu Gensoukyoku Hozonban - Perpetual Collection (Japan)
   "T-31501G", // Vatlva (Japan)
   // autres listes
   "GS-9134",  // Sakura Taisen Hanagumi Tsuushin (Japan)
   "GS-9160",  // Sakura Taisen Jouki Radio Show (Japan)
   "GS-9172",  // Moritaka Chisato Watarasebashi / Lala Sunshine (Japan)
   "T-9109G",  // Moon Cradle (Japan)
   "T-20106G", // Sentimental Graffiti (Japan), pour le disque Second Window
   "T-20205G", // Making of Nightruth II - Voice Selection (Japan)
   "T-20207G", // Nightruth Voice Selection - Radio Drama-hen (Japan)
   "T-25501G", // Ultraman Zukan (Japan)
   "T-31503G", // Falcom Classics, edition limitee (Japan), pour le disque 2
   NULL
};

/* Retourne 1 si game_code figure dans MpegCardDBList. */
int DBLookupMpegCard(const char *game_code)
{
   int i;
   if (game_code == NULL || game_code[0] == '\0') return 0;
   for (i = 0; MpegCardDBList[i] != NULL; i++) {
      if (strcmp(MpegCardDBList[i], game_code) == 0) return 1;
   }
   return 0;
}

/* Jeux qui gardent l'ancienne fin de l'INTBACK (smpc.c,
   SmpcPeripheralAcquireTime()) : SF retombe a la premiere etape SMPC de la
   ligne qui suit le V-Blank OUT, au lieu de rester a 1 le temps de lire les
   ports (~355 us pour une manette et un port vide, valeur de Mednafen,
   0ccf380). Le comportement general suit le SMPC User's Manual (ST-169-R1,
   p.17 et p.56 : la lecture des ports commence au V-Blank OUT et l'INTBACK
   ne se termine qu'a sa fin) ; c'est ce jeu qui fait exception.

   Space Jam : avec SF a 1 environ 5 lignes de plus apres le V-Blank OUT, le
   maitre s'arrete en entrant en jeu (erreur d'adresse, lecture longue en
   00000001 a 0602054E, pointeur encore nul dans une structure que l'esclave
   remplit). Verifie dans Kronos : le jeu fonctionne au commit d0f7e33 avec
   seulement 0ccf380 annule. C'est la meme fragilite que celle de
   SH2LegacyFetchDBList : son ordonnanceur calcule le temps de chaque image
   a partir de VCNT lu juste apres le V-Blank OUT, et la course entre le
   maitre et l'esclave depend des durees que Kronos ne facture pas encore
   (acces aux registres SCU, B-Bus, SMPC ; entree en interruption).

   A retirer avec SH2LegacyFetchDBList, quand ces couts seront modelises. */
static const char * const SmpcLegacyIntbackDBList[] = {
   "T-8119G",    // Space Jam (Japan)
   "T-8125H",    // Space Jam (USA)
   "T-8125H-50", // Space Jam (Europe)
   NULL
};

/* Jeux multi-regions (symboles de zone "JTUBKAEL") ecrits pour le PAL.
   Avec "Console region" sur Auto, Cs2GetIP() prend le premier symbole de
   zone du disque, donc le Japon, donc le NTSC. Pour ces jeux, Auto prefere
   une region PAL parmi les symboles du disque (E, puis A, puis L).
   Un reglage explicite de la region de la console reste prioritaire.
   - T-81 : prototype de Destruction Derby 2. VRESO = 10b (256 lignes, PAL
     seulement) ; l'ecran de chargement est dessine dans les lignes 224-255,
     invisibles en NTSC. */
static const char * const PalPreferredDBList[] = {
   "T-81",       // Destruction Derby 2 (prototype)
   NULL
};

/* Jeux qui ont besoin du timing SH-2 precis mais d'aucun des autres reglages
   ci-dessus : l'option "timing SH-2 rapide" est ignoree pour eux (voir
   SH2SetFastTiming() dans yabause.c). Avec le timing precis, rien ne change.

   X-Men vs. Street Fighter : verifie dans Kronos, le jeu fonctionne avec le
   timing precis. */
static const char * const SH2AccurateTimingDBList[] = {
   "T-1226G", // X-Men vs. Street Fighter (Japan)
   NULL
};

/* Retourne 1 si 'game_code' figure dans la liste 'list' (terminee par NULL). */
static int DBListHasCode(const char * const *list, const char *game_code)
{
   int i;
   if (game_code == NULL) return 0;
   for (i = 0; list[i] != NULL; i++) {
      if (strcmp(list[i], game_code) == 0) return 1;
   }
   return 0;
}

/* Retourne 1 si 'game_code' figure dans PalPreferredDBList. */
int DBLookupPalPreferredForCode(const char *game_code)
{
   return DBListHasCode(PalPreferredDBList, game_code);
}

/* Retourne 1 si 'game_code' figure dans SmpcLegacyIntbackDBList. */
int DBLookupLegacySmpcIntbackTimingForCode(const char *game_code)
{
   return DBListHasCode(SmpcLegacyIntbackDBList, game_code);
}

/* Retourne 1 si le jeu en cours figure dans SmpcLegacyIntbackDBList. */
int DBLookupLegacySmpcIntbackTiming(void)
{
   Cs2GetIP(0);
   return DBLookupLegacySmpcIntbackTimingForCode(Cs2GetCurrentGmaecode());
}

/* Retourne 1 si 'game_code' garde l'ancien cout du fetch SH-2 :
   SH2LegacyFetchDBList ou SH2LegacyFetchOnlyDBList. */
int DBLookupLegacySH2FetchTimingForCode(const char *game_code)
{
   return DBListHasCode(SH2LegacyFetchDBList, game_code)
       || DBListHasCode(SH2LegacyFetchOnlyDBList, game_code);
}

/* Retourne 1 si 'game_code' garde aussi l'ancien cout des acces au bus :
   SH2LegacyFetchDBList seulement. */
int DBLookupLegacySH2BusTimingForCode(const char *game_code)
{
   return DBListHasCode(SH2LegacyFetchDBList, game_code);
}

/* Retourne 1 si le jeu en cours garde l'ancien cout du fetch SH-2. */
int DBLookupLegacySH2FetchTiming(void)
{
   Cs2GetIP(0);
   return DBLookupLegacySH2FetchTimingForCode(Cs2GetCurrentGmaecode());
}

/* Retourne 1 si le timing SH-2 rapide est refuse pour 'game_code' : jeux de
   SH2AccurateTimingDBList et jeux qui ont deja un reglage de temps ou de cache
   dans les listes ci-dessus. */
int DBLookupNeedsAccurateSH2TimingForCode(const char *game_code)
{
   return DBLookupLegacySH2FetchTimingForCode(game_code)
       || DBLookupLegacySmpcIntbackTimingForCode(game_code)
       || DBListHasCode(SH2CacheDBList, game_code)
       || DBListHasCode(SH2AccurateTimingDBList, game_code);
}

/* Retourne 1 si 'game_code' figure dans SH2CacheDBList. */
int DBLookupForceSH2CacheForCode(const char *game_code)
{
   return DBListHasCode(SH2CacheDBList, game_code);
}

/* Retourne 1 si le jeu en cours figure dans SH2CacheDBList. */
int DBLookupForceSH2Cache(void)
{
   Cs2GetIP(0);
   return DBLookupForceSH2CacheForCode(Cs2GetCurrentGmaecode());
}

static int does_file_exist(const char *filename)
{
   struct stat st;
   int result = stat(filename, &st);
   return result == 0;
}

void DBLookup(int* const cart_type, const char** cart_path, const char * support_dir)
{
#ifdef _WIN32
   char slash = '\\';
#else
   char slash = '/';
#endif
   Cs2GetIP(1);
   const char* game_code = Cs2GetCurrentGmaecode();
   const u64 game_id = Cs2GetGameId();
   for (int i=0; i<NB_GAMES_DB; i++) {
      // Heart of Darkness has no game_code, but i lack information on game_id's uniqueness, so a false positive is not impossible
      if ((GameDBList[i].game_code != NULL && game_code != NULL && strcmp(GameDBList[i].game_code, game_code) == 0)
      || (GameDBList[i].game_id != 0 && game_id != 0 && GameDBList[i].game_id == game_id)) {
         if (GameDBList[i].filename != NULL && support_dir != NULL) {
            char rompath[512];
            snprintf(rompath, sizeof(rompath), "%s%c%s", support_dir, slash, GameDBList[i].filename);
            if (does_file_exist(rompath)) *cart_path = strdup(rompath);
         }
         *cart_type = GameDBList[i].cart_type;
         return;
      }
   }
}
