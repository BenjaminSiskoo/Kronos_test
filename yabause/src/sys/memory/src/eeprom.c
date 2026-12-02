#include <string.h>
#include "eeprom.h"
#include "memory.h"

//AK93C45/L 1024 bits 64registers*16bits
//Address length: 6 bits
//Data length: 16 bits
//Start pattern: 2 bits
//opcode: 2 bits
//Total: 26 bits/command(Read/write)

static u8 cs = 0;
static u8 clk = 0;
static u8 di = 0;
static u8 d_o = 0;

static u8 reg[64*2*2];
static u32 input;
/* Bit position of the next DI bit in the 26-bit frame (25..0), -1 once the
   frame is complete. It was a u8: the "di_index >= 0" test below was always
   true, the index wrapped to 255 after bit 0 and "1<<di_index" shifted by
   255 (undefined behaviour) on every extra clock while CS stayed high. */
static int di_index = 0;

static u8 EW = 0;
static u8 cmd = -1;
static u16 ext_data;

static char eeprom_filename[4096];

/* Journal desactive. Etait "#define EEPROM_LOG" (vide) : chaque appel devenait
   une expression a virgules evaluee pour rien (avertissements), et la boucle
   de vidage des 128 octets tournait a chaque ecriture. Pour reactiver :
   #define EEPROM_LOG(...) printf(__VA_ARGS__) */
#define EEPROM_LOG(...) ((void)0)
#define EEPROM_CMD_LOG(...) ((void)0)

static void executeCmd(void) {
  d_o = 1;
  EEPROM_LOG("Cmd = %d\n", cmd);
  if (di_index == 22) {
    //Assume start_bit will be ok...
    u8 new_cmd = (input>>22)&0x3;
    cmd = -1;
    EEPROM_LOG("Reset Cmd = %x\n", cmd);
    switch (new_cmd) {
      case 0:
        /* Opcode 00 : EWEN / EWDS / ERAL / WRAL. La sous-commande est
           dans les deux bits A5-A4 de l'adresse, qui n'arrivent qu'apres
           (voir di_index == 20 ci-dessous). Avant, EW etait simplement
           inverse a chaque commande 00 : un EWEN redondant verrouillait
           les ecritures. */
        cmd = 0;
        EEPROM_LOG("Cmd = %x\n", cmd);
        break;
      default:
        cmd = (new_cmd == 2 ? 2 : (EW == 0)?-1:new_cmd);
        break;
    }
    EEPROM_LOG("NEw Cmd = %x\n", cmd);
  }
  if ((di_index == 20) && (cmd == 0)) {
    switch ((input>>20)&0x3) {
      case 3: /* EWEN : ecriture autorisee */
        EW = 1;
        break;
      case 0: /* EWDS : ecriture interdite */
        EW = 0;
        break;
      case 2: /* ERAL : efface toute la memoire (mots a FFFF), si EW */
        if (EW) memset(reg, 0xFF, 0x80);
        cmd = -1;
        break;
      default: /* 1 = WRAL : les 16 bits de donnees suivent */
        cmd = (EW == 0) ? -1 : 4;
        break;
    }
  }
  if ((di_index == 0) && (cmd == 4)) {
    /* WRAL : meme mot dans les 64 registres */
    u16 data = (input & 0xFFFF);
    int w;
    for (w = 0; w < 64; w++) {
      reg[w*2] = (data>>8)&0xFF;
      reg[w*2+1] = (data & 0xFF);
    }
  }
  if ((di_index == 0) && (cmd == 1)) {
    u8 addr = ((input>>16)&0x3F);
    u16 data = (input & 0xFFFF);
    //WRITE
    reg[addr*2+1] = (data & 0xFF);
    reg[addr*2] = (data>>8)&0xFF;
    EEPROM_CMD_LOG("WRITE 0x%02x@%d 0x%02x@%d\n", reg[addr*2], addr*2, reg[addr*2+1], addr*2+1);
  }
  if ((di_index == 16) && (cmd == 2)) {
    u8 addr = ((input>>16)&0x3F);
    //READ
    ext_data = reg[addr*2+1] | (reg[addr*2]<<8);
    EEPROM_CMD_LOG("READ ext_data=0x%04x@%d\n", ext_data, addr*2);
  }
  if ((di_index < 16) && (cmd == 2)) {
    //READ
    d_o = (ext_data >> di_index) & 0x1;
    EEPROM_LOG("READ do = ext_data[%d] = %x\n", di_index, d_o);
  }
  if ((di_index == 16) && (cmd == 3)) {
    u8 addr = ((input>>16)&0x3F);
    //ERASE
    /* Un mot efface d'une 93C46 vaut FFFF (pas 0000) */
    reg[addr*2] = 0xFF;
    reg[addr*2+1] = 0xFF;
    EEPROM_CMD_LOG("ERASE @%d @%d\n", addr*2, addr*2+1);
  }
}

void eeprom_set_clk(u8 state) {
  state &= 1;
  if (state == clk)
    return;
  if (cs == 1) {
    if (state == 1) {
      //Rising edge
      if (di_index >= 0) {
        u32 mask = ~(1u<<di_index);
        input &= mask;
        input |= ((u32)di<<di_index);
        EEPROM_LOG("Exec data[%d] = %d, addr=%x\n", di_index, di, input);
        executeCmd();
        di_index -= 1;
      } else {
        /* Clocks past the end of the frame: no command bit any more. DO
           stays high (ready), which is what executeCmd() gave them before
           with the wrapped index. */
        d_o = 1;
      }
    }
  }
  clk = state;
}

void eeprom_set_di(u8 state) {
  di = state & 1;
}

void eeprom_set_cs(u8 state) {
  state &= 1;
  if (state == cs)
    return;
  EEPROM_LOG("Cs to %x\n", state & 1);
  if (state == 1) {
    //Rising edge
    input = 0;
    di_index = 25;
    EEPROM_LOG("Clear cmd %d %d\n", state, cs);
    cmd = -1;
  } else {
    d_o = 1;
  }
  cs = state;
}

int eeprom_do_read(void) {
  EEPROM_LOG("Read d_o = %x\n", d_o);
  return d_o;
}

/* Un .nv enregistre avant la correction de la permutation d'octets de
   tsuribor.nv / pclubsc5.nv (stv.c, copyFile) contient l'EEPROM avec les
   octets de chaque mot inverses : en-tete "ESAG" (45 53 41 47) au lieu de
   "SEGA" (53 45 47 41). Le jeu le prenait pour invalide. On le remet dans
   l'ordre. Ne couvre pas un .nv que le jeu a deja reecrit lui-meme apres
   avoir juge l'EEPROM invalide : celui-la porte un en-tete "SEGA" correct. */
static void eeprom_fix_swapped_header(void) {
  if (reg[0] == 0x45 && reg[1] == 0x53 && reg[2] == 0x41 && reg[3] == 0x47) {
    int i;
    for (i = 0; i < 0x80; i += 2) {
      u8 t = reg[i];
      reg[i] = reg[i + 1];
      reg[i + 1] = t;
    }
  }
}

void eeprom_init(const char* filename) {
  /* Etait memcpy(eeprom_filename, filename, sizeof(eeprom_filename)) : copie
     de 4096 octets depuis une chaine bien plus courte, donc lecture hors du
     tampon de l'appelant (plantage possible si le tampon n'a pas 4096
     octets). */
  if (filename == NULL) {
    eeprom_filename[0] = '\0';
    return;
  }
  strncpy(eeprom_filename, filename, sizeof(eeprom_filename) - 1);
  eeprom_filename[sizeof(eeprom_filename) - 1] = '\0';
  T123Load((u8*)reg, 0x80, 1, eeprom_filename);
  eeprom_fix_swapped_header();
}

void eeprom_deinit() {
  /* eeprom_init() jamais appele (ou nom NULL) : rien a enregistrer, et
     T123Save() ne doit pas recevoir un nom vide. */
  if (eeprom_filename[0] == '\0')
    return;
  T123Save((u8*)reg, 0x80, 1, eeprom_filename);
}

void eeprom_start(const u8* table) {
  u8 init[128] = {
    0x53,0x45,0x47,0x41,0xff,0xff,0xff,0xff,0xdf,0xf9,0xff,0xff,0x00,0x00,0x00,0x04,
    0x01,0x00,0x01,0x01,0x00,0x00,0x00,0x00,0x00,0x08,0x08,0xfd,0x01,0x01,0x01,0x02,
    0x02,0x02,0x02,0x01,0x02,0x02,0xff,0xff,0xff,0xff,0xff,0xff,0xff,0xff,0xff,0xff,
    0xff,0xff,0xff,0xff,0xff,0xff,0xff,0xff,0xff,0xff,0xff,0xff,0xff,0xff,0xff,0xff,
    0xff,0xff,0xff,0xff,0xdf,0xf9,0xff,0xff,0x00,0x00,0x00,0x04,0x01,0x00,0x01,0x01,
    0x00,0x00,0x00,0x00,0x00,0x08,0x08,0xfd,0x01,0x01,0x01,0x02,0x02,0x02,0x02,0x01,
    0x02,0x02,0xff,0xff,0xff,0xff,0xff,0xff,0xff,0xff,0xff,0xff,0xff,0xff,0xff,0xff,
    0xff,0xff,0xff,0xff,0xff,0xff,0xff,0xff,0xff,0xff,0xff,0xff,0xff,0xff,0xff,0xff};

  if (table == NULL) {
    memcpy((u8*)reg, init, 0x80);
  } else {
    memcpy((u8*)reg, table, 0x80);
  }
}

/* Save states ("EEPR" block of the CART chunk, see cs0.c): serial
   interface state and the EEPROM contents, like MAME's eeprom device
   (the contents are part of the machine state; they reach the .nv file
   at the next eeprom_deinit). */
#define EEPROM_STATE_VERSION 1
#define EEPROM_STATE_SIZE (4 + 4 + sizeof(reg) + 4 + 4 + 2 + 2)

void eeprom_save_state(void ** stream) {
  u32 version = EEPROM_STATE_VERSION;
  s32 index = di_index;
  u8 pins[4];
  u8 c[2];
  pins[0] = cs; pins[1] = clk; pins[2] = di; pins[3] = d_o;
  c[0] = EW; c[1] = cmd;
  MemStateWrite(&version, 4, 1, stream);
  MemStateWrite(pins, 1, 4, stream);
  MemStateWrite(reg, 1, sizeof(reg), stream);
  MemStateWrite(&input, 4, 1, stream);
  MemStateWrite(&index, 4, 1, stream);
  MemStateWrite(c, 1, 2, stream);
  MemStateWrite(&ext_data, 2, 1, stream);
}

int eeprom_load_state(const void * stream, int size) {
  u32 version;
  s32 index;
  u8 pins[4];
  u8 c[2];
  if (size < (int)EEPROM_STATE_SIZE)
    return -1;
  MemStateRead(&version, 4, 1, stream);
  if (version != EEPROM_STATE_VERSION)
    return -1;
  MemStateRead(pins, 1, 4, stream);
  MemStateRead(reg, 1, sizeof(reg), stream);
  MemStateRead(&input, 4, 1, stream);
  MemStateRead(&index, 4, 1, stream);
  MemStateRead(c, 1, 2, stream);
  MemStateRead(&ext_data, 2, 1, stream);
  cs = pins[0] & 1; clk = pins[1] & 1; di = pins[2] & 1; d_o = pins[3] & 1;
  di_index = (index >= -1 && index <= 25) ? index : -1;
  EW = c[0] ? 1 : 0;
  cmd = c[1];
  return 0;
}
