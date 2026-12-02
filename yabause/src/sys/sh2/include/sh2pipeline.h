/*  Modele optionnel des conflits de pipeline du SH-2.

    Source : SH-1/SH-2 Programming Manual (Hitachi ADE-602-063B, 3e ed. 1995)
    chapitre 7 ; le SH7095 Hardware Manual (2.4.1, notes de la table des
    cycles) renvoie a ce document pour ces regles. Resume dans le doc projet
    claude/sh2-pipeline-contention-sources.md.

    Les tables d'instructions donnent des MINIMUMS. Ce modele ajoute deux
    surcouts que le manuel decrit et que le coeur ne comptait pas :

    bit 0 (valeur 1) - attente du multiplicateur
      Apres MULS.W / MULU.W le multiplicateur reste occupe ; apres MUL.L /
      DMULS.L / DMULU.L plus longtemps. Une instruction qui accede alors au
      multiplicateur (MULS.W, MULU.W, STS/STS.L/LDS/LDS.L sur MACH/MACL,
      CLRMAC) voit son MA prolonge jusqu'a la fin de "mm" (7.7.2). Une
      instruction intercalee supprime l'attente. Les valeurs du tableau des
      instructions (MULS.W 1 a 3, MUL.L / DMULS.L / DMULU.L 2 a 4) sont les
      durees maximales en cas de conflit : le multiplicateur est donc libre
      K cycles apres le debut de l'instruction (K = 3 ou 4), et l'instruction
      suivante attend le reste.
      Non modelise : MAC.W / MAC.L (le manuel les donne "3/(2)" et
      "3/(2 a 4)" sans cas chiffre exploitable) ; le second MA d'un MAC.W,
      MAC.L ou DMULS.L ne subit pas de conflit avec un "mm" en cours.

    bit 1 (valeur 2) - chargement puis utilisation (7.5)
      Si l'instruction qui suit un chargement memoire (MOV @Rm,Rn et
      variantes, MOV @(disp,PC), MOV @(disp,GBR),R0) lit le registre
      charge, le creneau se scinde : sa duree vaut les cycles MA + IF. Avec
      un acces de 1 cycle et une lecture d'instruction de 1 cycle, cela fait
      +1. Pas de scission si l'instruction suivante est elle-meme un
      chargement vers le meme registre, ni si c'est un MAC.W/MAC.L. Le
      cas "LDC.L vers SR puis ADDC" n'est pas modelise.

    Hors modele : le surcout memoire de la lecture d'instruction (deja
    facture par le coeur) et les conflits IF/MA sur memoire externe.

    Active par SH2PipelineModel (voir sh2core.h) : 0 = comportement
    historique. Fichier sans dependance, utilisable par un test hote. */

#ifndef SH2PIPELINE_H
#define SH2PIPELINE_H

#include <stdint.h>

#if defined(_MSC_VER) && !defined(__cplusplus)
#define SH2PIPE_INLINE static __inline
#else
#define SH2PIPE_INLINE static inline
#endif

#define SH2PIPE_MUL   1
#define SH2PIPE_LOAD  2

#define SH2PIPE_BIT(r) (1u << (r))

/* Registre destination (0-15) si 'op' charge un registre general depuis la
 * memoire ; -1 sinon. */
SH2PIPE_INLINE int Sh2PipeLoadDest(uint16_t op)
{
   const unsigned l = op & 0xF;
   const unsigned s = (op >> 8) & 0xF;
   switch (op >> 12) {
   case 0x0: return (l == 0xC || l == 0xD || l == 0xE) ? (int)s : -1; /* MOV.x @(R0,Rm),Rn */
   case 0x5: return (int)s;                                          /* MOV.L @(disp,Rm),Rn */
   case 0x6: return (l <= 2 || (l >= 4 && l <= 6)) ? (int)s : -1;    /* MOV.x @Rm,Rn / @Rm+,Rn */
   case 0x8: return (s == 4 || s == 5) ? 0 : -1;                     /* MOV.x @(disp,Rm),R0 */
   case 0x9:                                                          /* MOV.W @(disp,PC),Rn */
   case 0xD: return (int)s;                                          /* MOV.L @(disp,PC),Rn */
   case 0xC: return (s >= 4 && s <= 6) ? 0 : -1;                     /* MOV.x @(disp,GBR),R0 */
   default:  return -1;
   }
}

/* Masque des registres generaux LUS par l'instruction (bit r = Rr). */
SH2PIPE_INLINE uint32_t Sh2PipeReadMask(uint16_t op)
{
   const unsigned l = op & 0xF;
   const unsigned n = (op >> 8) & 0xF;
   const unsigned m = (op >> 4) & 0xF;
   const unsigned s = (op >> 8) & 0xF;
   switch (op >> 12) {
   case 0x0:
      if (l >= 4 && l <= 6)   return SH2PIPE_BIT(m) | SH2PIPE_BIT(n) | SH2PIPE_BIT(0); /* MOV.x Rm,@(R0,Rn) */
      if (l == 7 || l == 0xF) return SH2PIPE_BIT(m) | SH2PIPE_BIT(n);                  /* MUL.L, MAC.L */
      if (l >= 0xC && l <= 0xE) return SH2PIPE_BIT(m) | SH2PIPE_BIT(0);               /* MOV.x @(R0,Rm),Rn */
      if (l == 3 && (m == 0 || m == 2)) return SH2PIPE_BIT(n);                         /* BSRF, BRAF */
      return 0;
   case 0x1: return SH2PIPE_BIT(m) | SH2PIPE_BIT(n);                                    /* MOV.L Rm,@(disp,Rn) */
   case 0x2:
   case 0x3: return SH2PIPE_BIT(m) | SH2PIPE_BIT(n);
   case 0x4: return (l == 0xF) ? (SH2PIPE_BIT(m) | SH2PIPE_BIT(n)) : SH2PIPE_BIT(n);   /* MAC.W ou famille Rn */
   case 0x5:
   case 0x6: return SH2PIPE_BIT(m);
   case 0x7: return SH2PIPE_BIT(n);
   case 0x8:
      if (s == 0 || s == 1) return SH2PIPE_BIT(0) | SH2PIPE_BIT(m);                    /* MOV.x R0,@(disp,Rn) */
      if (s == 4 || s == 5) return SH2PIPE_BIT(m);                                     /* MOV.x @(disp,Rm),R0 */
      if (s == 8) return SH2PIPE_BIT(0);                                               /* CMP/EQ #imm,R0 */
      return 0;
   case 0xC:
      if (s <= 2 || s >= 8) return SH2PIPE_BIT(0);                                     /* stores GBR, #imm,R0, @(R0,GBR) */
      return 0;
   default: return 0;
   }
}

SH2PIPE_INLINE int Sh2PipeIsMac(uint16_t op)
{
   return (op & 0xF00F) == 0x000F || (op & 0xF00F) == 0x400F;                          /* MAC.L, MAC.W */
}

/* Duree maximale K (cycles) d'une instruction qui occupe le multiplicateur,
 * 0 sinon. Table des cycles du SH7095 / SH-2. */
SH2PIPE_INLINE int Sh2PipeMulK(uint16_t op)
{
   switch (op & 0xF00F) {
   case 0x200F:                       /* MULS.W */
   case 0x200E: return 3;             /* MULU.W */
   case 0x0007:                       /* MUL.L */
   case 0x3005:                       /* DMULU.L */
   case 0x300D: return 4;             /* DMULS.L */
   default:     return 0;
   }
}

/* Instruction dont le MA accede au multiplicateur et peut donc etre prolonge. */
SH2PIPE_INLINE int Sh2PipeMulContender(uint16_t op)
{
   if (Sh2PipeMulK(op) == 3) return 1;                       /* MULS.W, MULU.W */
   if (op == 0x0028) return 1;                               /* CLRMAC */
   switch (op & 0xF0FF) {
   case 0x000A: case 0x001A:                                 /* STS MACH/MACL,Rn */
   case 0x4002: case 0x4012:                                 /* STS.L MACH/MACL,@-Rn */
   case 0x400A: case 0x401A:                                 /* LDS Rm,MACH/MACL */
   case 0x4006: case 0x4016: return 1;                       /* LDS.L @Rm+,MACH/MACL */
   default: return 0;
   }
}

/* A appeler juste avant d'executer l'instruction 'op' : ajoute au compteur de
 * cycles le surcout de pipeline. 'loadDest' (registre charge par
 * l'instruction precedente, -1 si aucun) et 'mulReadyAt' (cycle ou le
 * multiplicateur est libre) sont l'etat du CPU. */
SH2PIPE_INLINE void Sh2PipeStep(int model, uint32_t *cycles, int32_t *loadDest,
                               uint32_t *mulReadyAt, uint16_t op)
{
   if (model & SH2PIPE_LOAD) {
      const int dest = *loadDest;
      if (dest >= 0 &&
          (Sh2PipeReadMask(op) & SH2PIPE_BIT(dest)) &&
          Sh2PipeLoadDest(op) != dest &&
          !Sh2PipeIsMac(op))
         *cycles += 1;
      *loadDest = Sh2PipeLoadDest(op);
   }
   if (model & SH2PIPE_MUL) {
      int k;
      if (Sh2PipeMulContender(op)) {
         const int32_t wait = (int32_t)(*mulReadyAt - *cycles);
         if (wait > 0) *cycles += (uint32_t)wait;
      }
      k = Sh2PipeMulK(op);
      if (k) *mulReadyAt = *cycles + (uint32_t)k;
   }
}

#endif /* SH2PIPELINE_H */
