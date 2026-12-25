/*  Copyright 2005 Guillaume Duhamel
    Copyright 2005-2006, 2013 Theo Berkau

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

/*! \file peripheral.c
    \brief Peripheral shared functions.
*/

#include "debug.h"
#include "peripheral.h"
#include "movie.h"
#include "ygl.h"
#include "pclub.h"
#include "commsatyatter.h"
#include <string.h>
#include <stdio.h>
#include <stdlib.h>

const char * PerPadNames[] =
{
"Up",
"Right",
"Down",
"Left",
"R",
"L",
"Start",
"A",
"B",
"C",
"X",
"Y",
"Z",
NULL
};

const char * PerMouseNames[] =
{
"A",
"B",
"C",
"Start",
NULL
};

PortData_struct PORTDATA1;
PortData_struct PORTDATA2;
static u8 IOPORT[ioPortMAX];

PerInterface_struct * PERCore = NULL;
extern PerInterface_struct * PERCoreList[];

typedef struct {
	u8 name;
	void (*Press)(void *);
	void (*Release)(void *);
   void (*SetAxisValue)(void *, u32);
   void (*MoveAxis)(void *, s32, s32);
} PerBaseConfig_struct;

typedef struct {
	u32 key;
	PerBaseConfig_struct * base;
	void * controller;
} PerConfig_struct;

typedef struct {
        u32 key;
        u8* port;
        u8 mask;
} PerIO_struct;

static PerIO_struct* IOkeys[256];

static PerIO_struct IOalloc[ioPortMAX][8];

#define PERCB(func) ((void (*) (void *)) func)
#define PERVALCB(func) ((void (*) (void *, u32)) func)
#define PERMOVECB(func) ((void (*) (void *, s32, s32)) func)

PerBaseConfig_struct perpadbaseconfig[] = {
	{ PERPAD_UP, PERCB(PerPadUpPressed), PERCB(PerPadUpReleased), NULL, NULL },
	{ PERPAD_RIGHT, PERCB(PerPadRightPressed), PERCB(PerPadRightReleased), NULL, NULL },
	{ PERPAD_DOWN, PERCB(PerPadDownPressed), PERCB(PerPadDownReleased), NULL, NULL },
	{ PERPAD_LEFT, PERCB(PerPadLeftPressed), PERCB(PerPadLeftReleased), NULL, NULL },
	{ PERPAD_RIGHT_TRIGGER, PERCB(PerPadRTriggerPressed), PERCB(PerPadRTriggerReleased), NULL, NULL },
	{ PERPAD_LEFT_TRIGGER, PERCB(PerPadLTriggerPressed), PERCB(PerPadLTriggerReleased), NULL, NULL },
	{ PERPAD_START, PERCB(PerPadStartPressed), PERCB(PerPadStartReleased), NULL, NULL },
	{ PERPAD_A, PERCB(PerPadAPressed), PERCB(PerPadAReleased), NULL, NULL },
	{ PERPAD_B, PERCB(PerPadBPressed), PERCB(PerPadBReleased), NULL, NULL },
	{ PERPAD_C, PERCB(PerPadCPressed), PERCB(PerPadCReleased), NULL, NULL },
	{ PERPAD_X, PERCB(PerPadXPressed), PERCB(PerPadXReleased), NULL, NULL },
	{ PERPAD_Y, PERCB(PerPadYPressed), PERCB(PerPadYReleased), NULL, NULL },
	{ PERPAD_Z, PERCB(PerPadZPressed), PERCB(PerPadZReleased), NULL, NULL },
};

PerBaseConfig_struct percabinetbaseconfig[] = {
	{ PERJAMMA_P3_UP, PERCB(PerCabP3UpPressed), PERCB(PerCabP3UpReleased), NULL, NULL },
	{ PERJAMMA_P3_RIGHT, PERCB(PerCabP3RightPressed), PERCB(PerCabP3RightReleased), NULL, NULL },
	{ PERJAMMA_P3_DOWN, PERCB(PerCabP3DownPressed), PERCB(PerCabP3DownReleased), NULL, NULL },
	{ PERJAMMA_P3_LEFT, PERCB(PerCabP3LeftPressed), PERCB(PerCabP3LeftReleased), NULL, NULL },
	{ PERJAMMA_P3_BUTTON1, PERCB(PerCabP3Button1Pressed), PERCB(PerCabP3Button1Released), NULL, NULL },
	{ PERJAMMA_P3_BUTTON2, PERCB(PerCabP3Button2Pressed), PERCB(PerCabP3Button2Released), NULL, NULL },
	{ PERJAMMA_P3_BUTTON3, PERCB(PerCabP3Button3Pressed), PERCB(PerCabP3Button3Released), NULL, NULL },
	{ PERJAMMA_P3_START, PERCB(PerCabP3StartPressed), PERCB(PerCabP3StartReleased), NULL, NULL },
	{ PERJAMMA_P4_UP, PERCB(PerCabP4UpPressed), PERCB(PerCabP4UpReleased), NULL, NULL },
	{ PERJAMMA_P4_RIGHT, PERCB(PerCabP4RightPressed), PERCB(PerCabP4RightReleased), NULL, NULL },
	{ PERJAMMA_P4_DOWN, PERCB(PerCabP4DownPressed), PERCB(PerCabP4DownReleased), NULL, NULL },
	{ PERJAMMA_P4_LEFT, PERCB(PerCabP4LeftPressed), PERCB(PerCabP4LeftReleased), NULL, NULL },
	{ PERJAMMA_P4_BUTTON1, PERCB(PerCabP4Button1Pressed), PERCB(PerCabP4Button1Released), NULL, NULL },
	{ PERJAMMA_P4_BUTTON2, PERCB(PerCabP4Button2Pressed), PERCB(PerCabP4Button2Released), NULL, NULL },
	{ PERJAMMA_P4_BUTTON3, PERCB(PerCabP4Button3Pressed), PERCB(PerCabP4Button3Released), NULL, NULL },
	{ PERJAMMA_P4_START, PERCB(PerCabP4StartPressed), PERCB(PerCabP4StartReleased), NULL, NULL },
	{ PERPAD_UP, PERCB(PerCabUpPressed), PERCB(PerCabUpReleased), NULL, NULL },
	{ PERPAD_RIGHT, PERCB(PerCabRightPressed), PERCB(PerCabRightReleased), NULL, NULL },
	{ PERPAD_DOWN, PERCB(PerCabDownPressed), PERCB(PerCabDownReleased), NULL, NULL },
	{ PERPAD_LEFT, PERCB(PerCabLeftPressed), PERCB(PerCabLeftReleased), NULL, NULL },
	{ PERJAMMA_TEST, PERCB(PerCabTestPressed), PERCB(PerCabTestReleased), NULL, NULL },
	{ PERJAMMA_SERVICE, PERCB(PerCabServicePressed), PERCB(PerCabServiceReleased), NULL, NULL },
	{ PERJAMMA_START1, PERCB(PerCabStart1Pressed), PERCB(PerCabStart1Released), NULL, NULL },
	{ PERJAMMA_START2, PERCB(PerCabStart2Pressed), PERCB(PerCabStart2Released), NULL, NULL },
	{ PERJAMMA_COIN1, PERCB(PerCabCoin1Pressed), PERCB(PerCabCoin1Released), NULL, NULL },
	{ PERJAMMA_COIN2, PERCB(PerCabCoin2Pressed), PERCB(PerCabCoin2Released), NULL, NULL },
	{ PERJAMMA_MULTICART, PERCB(PerCabMultiCartPressed), PERCB(PerCabMultiCartReleased), NULL, NULL },
	{ PERJAMMA_PAUSE, PERCB(PerCabPausePressed), PERCB(PerCabPauseReleased), NULL, NULL },
	{ PERPAD_A, PERCB(PerCabAPressed), PERCB(PerCabAReleased), NULL, NULL },
	{ PERPAD_B, PERCB(PerCabBPressed), PERCB(PerCabBReleased), NULL, NULL },
	{ PERPAD_C, PERCB(PerCabCPressed), PERCB(PerCabCReleased), NULL, NULL },
	{ PERPAD_X, PERCB(PerCabXPressed), PERCB(PerCabXReleased), NULL, NULL },
	{ PERPAD_Y, PERCB(PerCabYPressed), PERCB(PerCabYReleased), NULL, NULL },
	{ PERPAD_Z, PERCB(PerCabZPressed), PERCB(PerCabZReleased), NULL, NULL },
	{ PERJAMMA_P2_UP, PERCB(PerCabP2UpPressed), PERCB(PerCabP2UpReleased), NULL, NULL },
	{ PERJAMMA_P2_RIGHT, PERCB(PerCabP2RightPressed), PERCB(PerCabP2RightReleased), NULL, NULL },
	{ PERJAMMA_P2_DOWN, PERCB(PerCabP2DownPressed), PERCB(PerCabP2DownReleased), NULL, NULL },
	{ PERJAMMA_P2_LEFT, PERCB(PerCabP2LeftPressed), PERCB(PerCabP2LeftReleased), NULL, NULL },
	{ PERJAMMA_P2_BUTTON1, PERCB(PerCabP2Button1Pressed), PERCB(PerCabP2Button1Released), NULL, NULL },
	{ PERJAMMA_P2_BUTTON2, PERCB(PerCabP2Button2Pressed), PERCB(PerCabP2Button2Released), NULL, NULL },
	{ PERJAMMA_P2_BUTTON3, PERCB(PerCabP2Button3Pressed), PERCB(PerCabP2Button3Released), NULL, NULL },
	{ PERJAMMA_P2_BUTTON4, PERCB(PerCabP2Button4Pressed), PERCB(PerCabP2Button4Released), NULL, NULL },
	{ PERJAMMA_P2_BUTTON5, PERCB(PerCabP2Button5Pressed), PERCB(PerCabP2Button5Released), NULL, NULL },
	{ PERJAMMA_P2_BUTTON6, PERCB(PerCabP2Button6Pressed), PERCB(PerCabP2Button6Released), NULL, NULL },
	{ PERJAMMA_POWER_BUTTON, PERCB(PerCabPowerButtonPressed), PERCB(PerCabPowerButtonReleased), NULL, NULL },
	{ PERJAMMA_MEDAL, PERCB(PerCabMedalPressed), PERCB(PerCabMedalReleased), NULL, NULL },
	{ PERJAMMA_HOPPER_BTN2, PERCB(PerCabHopperBtn2Pressed), PERCB(PerCabHopperBtn2Released), NULL, NULL },
	{ PERJAMMA_DOOR_SWITCH, PERCB(PerCabDoorSwitchPressed), PERCB(PerCabDoorSwitchReleased), NULL, NULL },
	{ PERJAMMA_MAGNET_BTN5, PERCB(PerCabMagnetBtn5Pressed), PERCB(PerCabMagnetBtn5Released), NULL, NULL },
	{ PERJAMMA_HOPPER_TEST, PERCB(PerCabHopperTestPressed), PERCB(PerCabHopperTestReleased), NULL, NULL },
	{ PERJAMMA_TRACKBALL_UP, PERCB(PerCabTrackballUpPressed), PERCB(PerCabTrackballUpReleased), NULL, NULL },
	{ PERJAMMA_TRACKBALL_DOWN, PERCB(PerCabTrackballDownPressed), PERCB(PerCabTrackballDownReleased), NULL, NULL },
	{ PERJAMMA_TRACKBALL_LEFT, PERCB(PerCabTrackballLeftPressed), PERCB(PerCabTrackballLeftReleased), NULL, NULL },
	{ PERJAMMA_TRACKBALL_RIGHT, PERCB(PerCabTrackballRightPressed), PERCB(PerCabTrackballRightReleased), NULL, NULL },
	{ PERJAMMA_ROD_UP, PERCB(PerCabRodUpPressed), PERCB(PerCabRodUpReleased), NULL, NULL },
	{ PERJAMMA_ROD_DOWN, PERCB(PerCabRodDownPressed), PERCB(PerCabRodDownReleased), NULL, NULL },
	{ PERJAMMA_REEL_FORWARD, PERCB(PerCabReelForwardPressed), PERCB(PerCabReelForwardReleased), NULL, NULL },
	{ PERJAMMA_REEL_BACKWARD, PERCB(PerCabReelBackwardPressed), PERCB(PerCabReelBackwardReleased), NULL, NULL },
};

PerBaseConfig_struct permahjongbaseconfig[] = {
	{ PERMAHJONG_KAN, PERCB(PerMahjongP1KanPressed), PERCB(PerMahjongP1KanReleased), NULL, NULL },
	{ PERMAHJONG_START, PERCB(PerMahjongP1StartPressed), PERCB(PerMahjongP1StartReleased), NULL, NULL },
	{ PERMAHJONG_E, PERCB(PerMahjongP1EPressed), PERCB(PerMahjongP1EReleased), NULL, NULL },
	{ PERMAHJONG_A, PERCB(PerMahjongP1APressed), PERCB(PerMahjongP1AReleased), NULL, NULL },
	{ PERMAHJONG_M, PERCB(PerMahjongP1MPressed), PERCB(PerMahjongP1MReleased), NULL, NULL },
	{ PERMAHJONG_I, PERCB(PerMahjongP1IPressed), PERCB(PerMahjongP1IReleased), NULL, NULL },
	{ PERMAHJONG_REACH, PERCB(PerMahjongP1ReachPressed), PERCB(PerMahjongP1ReachReleased), NULL, NULL },
	{ PERMAHJONG_BET, PERCB(PerMahjongP1BetPressed), PERCB(PerMahjongP1BetReleased), NULL, NULL },
	{ PERMAHJONG_F, PERCB(PerMahjongP1FPressed), PERCB(PerMahjongP1FReleased), NULL, NULL },
	{ PERMAHJONG_B, PERCB(PerMahjongP1BPressed), PERCB(PerMahjongP1BReleased), NULL, NULL },
	{ PERMAHJONG_N, PERCB(PerMahjongP1NPressed), PERCB(PerMahjongP1NReleased), NULL, NULL },
	{ PERMAHJONG_J, PERCB(PerMahjongP1JPressed), PERCB(PerMahjongP1JReleased), NULL, NULL },
	{ PERMAHJONG_RON, PERCB(PerMahjongP1RonPressed), PERCB(PerMahjongP1RonReleased), NULL, NULL },
	{ PERMAHJONG_G, PERCB(PerMahjongP1GPressed), PERCB(PerMahjongP1GReleased), NULL, NULL },
	{ PERMAHJONG_C, PERCB(PerMahjongP1CPressed), PERCB(PerMahjongP1CReleased), NULL, NULL },
	{ PERMAHJONG_CHI, PERCB(PerMahjongP1ChiPressed), PERCB(PerMahjongP1ChiReleased), NULL, NULL },
	{ PERMAHJONG_K, PERCB(PerMahjongP1KPressed), PERCB(PerMahjongP1KReleased), NULL, NULL },
	{ PERMAHJONG_H, PERCB(PerMahjongP1HPressed), PERCB(PerMahjongP1HReleased), NULL, NULL },
	{ PERMAHJONG_D, PERCB(PerMahjongP1DPressed), PERCB(PerMahjongP1DReleased), NULL, NULL },
	{ PERMAHJONG_PON, PERCB(PerMahjongP1PonPressed), PERCB(PerMahjongP1PonReleased), NULL, NULL },
	{ PERMAHJONG_L, PERCB(PerMahjongP1LPressed), PERCB(PerMahjongP1LReleased), NULL, NULL },
	{ PERMAHJONG_FLIP_FLOP, PERCB(PerMahjongP1FlipFlopPressed), PERCB(PerMahjongP1FlipFlopReleased), NULL, NULL },
	{ PERMAHJONG_P2_KAN, PERCB(PerMahjongP2KanPressed), PERCB(PerMahjongP2KanReleased), NULL, NULL },
	{ PERMAHJONG_P2_START, PERCB(PerMahjongP2StartPressed), PERCB(PerMahjongP2StartReleased), NULL, NULL },
	{ PERMAHJONG_P2_E, PERCB(PerMahjongP2EPressed), PERCB(PerMahjongP2EReleased), NULL, NULL },
	{ PERMAHJONG_P2_A, PERCB(PerMahjongP2APressed), PERCB(PerMahjongP2AReleased), NULL, NULL },
	{ PERMAHJONG_P2_M, PERCB(PerMahjongP2MPressed), PERCB(PerMahjongP2MReleased), NULL, NULL },
	{ PERMAHJONG_P2_I, PERCB(PerMahjongP2IPressed), PERCB(PerMahjongP2IReleased), NULL, NULL },
	{ PERMAHJONG_P2_REACH, PERCB(PerMahjongP2ReachPressed), PERCB(PerMahjongP2ReachReleased), NULL, NULL },
	{ PERMAHJONG_P2_F, PERCB(PerMahjongP2FPressed), PERCB(PerMahjongP2FReleased), NULL, NULL },
	{ PERMAHJONG_P2_B, PERCB(PerMahjongP2BPressed), PERCB(PerMahjongP2BReleased), NULL, NULL },
	{ PERMAHJONG_P2_N, PERCB(PerMahjongP2NPressed), PERCB(PerMahjongP2NReleased), NULL, NULL },
	{ PERMAHJONG_P2_J, PERCB(PerMahjongP2JPressed), PERCB(PerMahjongP2JReleased), NULL, NULL },
	{ PERMAHJONG_P2_RON, PERCB(PerMahjongP2RonPressed), PERCB(PerMahjongP2RonReleased), NULL, NULL },
	{ PERMAHJONG_P2_G, PERCB(PerMahjongP2GPressed), PERCB(PerMahjongP2GReleased), NULL, NULL },
	{ PERMAHJONG_P2_C, PERCB(PerMahjongP2CPressed), PERCB(PerMahjongP2CReleased), NULL, NULL },
	{ PERMAHJONG_P2_CHI, PERCB(PerMahjongP2ChiPressed), PERCB(PerMahjongP2ChiReleased), NULL, NULL },
	{ PERMAHJONG_P2_K, PERCB(PerMahjongP2KPressed), PERCB(PerMahjongP2KReleased), NULL, NULL },
	{ PERMAHJONG_P2_H, PERCB(PerMahjongP2HPressed), PERCB(PerMahjongP2HReleased), NULL, NULL },
	{ PERMAHJONG_P2_D, PERCB(PerMahjongP2DPressed), PERCB(PerMahjongP2DReleased), NULL, NULL },
	{ PERMAHJONG_P2_PON, PERCB(PerMahjongP2PonPressed), PERCB(PerMahjongP2PonReleased), NULL, NULL },
	{ PERMAHJONG_P2_L, PERCB(PerMahjongP2LPressed), PERCB(PerMahjongP2LReleased), NULL, NULL },
	{ PERMAHJONG_P2_FLIP_FLOP, PERCB(PerMahjongP2FlipFlopPressed), PERCB(PerMahjongP2FlipFlopReleased), NULL, NULL },
};

PerBaseConfig_struct permousebaseconfig[] = {
	{ PERMOUSE_LEFT, PERCB(PerMouseLeftPressed), PERCB(PerMouseLeftReleased), NULL, NULL },
	{ PERMOUSE_MIDDLE, PERCB(PerMouseMiddlePressed), PERCB(PerMouseMiddleReleased), NULL, NULL },
	{ PERMOUSE_RIGHT, PERCB(PerMouseRightPressed), PERCB(PerMouseRightReleased), NULL, NULL },
	{ PERMOUSE_START, PERCB(PerMouseStartPressed), PERCB(PerMouseStartReleased), NULL, NULL },
	{ PERMOUSE_AXIS, NULL, NULL, NULL, PERMOVECB(PerMouseMove) },
};

PerBaseConfig_struct peranalogbaseconfig[] = {
	{ PERANALOG_AXIS1, NULL, NULL, PERVALCB(PerAxis1Value), NULL },
	{ PERANALOG_AXIS2, NULL, NULL, PERVALCB(PerAxis2Value), NULL },
	{ PERANALOG_AXIS3, NULL, NULL, PERVALCB(PerAxis3Value), NULL },
	{ PERANALOG_AXIS4, NULL, NULL, PERVALCB(PerAxis4Value), NULL },
	{ PERANALOG_AXIS5, NULL, NULL, PERVALCB(PerAxis5Value), NULL },
	{ PERANALOG_AXIS6, NULL, NULL, PERVALCB(PerAxis6Value), NULL },
	{ PERANALOG_AXIS7, NULL, NULL, PERVALCB(PerAxis7Value), NULL },
};

PerBaseConfig_struct pergunbaseconfig[] = {
	{ PERGUN_TRIGGER, PERCB(PerGunTriggerPressed), PERCB(PerGunTriggerReleased), NULL, NULL },
	{ PERGUN_START, PERCB(PerGunStartPressed), PERCB(PerGunStartReleased), NULL, NULL },
	{ PERGUN_AXIS, NULL, NULL, NULL, PERMOVECB(PerGunMove) },
};

static u32 perkeyconfigsize = 0;
static PerConfig_struct * perkeyconfig = NULL;

static void PerUpdateConfig(PerBaseConfig_struct * baseconfig, int nelems, void * controller);

u8 m_system_output = 0;
/* Parallel printer of Stress Busters on the IOGA (from the game's code):
   data on PORT-F (0x0B), strobe on PORT-E (0x09) bit 0 (3 -> 2 -> 3), status
   on PORT-G (0x0D): bit 1 = busy (the send routine 06008820 waits for 0),
   bit 2 = paper out, bit 3 = no fault, bit 4 = already selected (when 0 the
   init routine 06022014 resets the printer first). PORT-G == 0xFF means no
   printer ("ERROR CODE 2"), bits 3 and 2 = 0 give "ERROR CODE 1".
   A non-zero PerStvPrinterStatus is read on PORT-G instead of the pull-ups.
   The page is not rendered: the raw bytes sent to the printer are appended
   to stress_print.prn (PerStvPrinterStrobe()). */
u8 PerStvPrinterStatus = 0;
u8 m_ioga_mode = 0;
u8 m_ioga_portg = 0;
/* PORT-AD (0x1F): 8-channel analog mux. Write: bits 0-2 select the channel;
   read: data of the selected channel, then the channel auto-increments
   (MAME sega/315_5649.cpp, case 0x0f). Unconnected channels read 0xFF. */
static u8 m_adc_channel = 0;
static u8 m_adc_value[8];
static u8 m_adc_set[8]; /* 1 = value forced by PerIogaAnalogSet() */

void PerIogaAnalogSet(int channel, u8 value)
{
   if (channel < 0 || channel > 7)
      return;
   m_adc_value[channel] = value;
   m_adc_set[channel] = 1;
}

#define IOGA_ADC_STATE_VERSION 1
#define IOGA_ADC_STATE_SIZE (4 + 1 + 8 + 8)

void PerIogaAnalogSaveState(void ** stream)
{
   u32 version = IOGA_ADC_STATE_VERSION;
   MemStateWrite(&version, 4, 1, stream);
   MemStateWrite(&m_adc_channel, 1, 1, stream);
   MemStateWrite(m_adc_set, 1, 8, stream);
   MemStateWrite(m_adc_value, 1, 8, stream);
}

int PerIogaAnalogLoadState(const void * stream, int size)
{
   u32 version;
   int i;
   if (size < IOGA_ADC_STATE_SIZE)
      return -1;
   MemStateRead(&version, 4, 1, stream);
   if (version != IOGA_ADC_STATE_VERSION)
      return -1;
   MemStateRead(&m_adc_channel, 1, 1, stream);
   MemStateRead(m_adc_set, 1, 8, stream);
   MemStateRead(m_adc_value, 1, 8, stream);
   m_adc_channel &= 7;
   for (i = 0; i < 8; i++)
      m_adc_set[i] &= 1;
   return 0;
}

/* tsuribor (MAME: "needs input rod hookup (analog)"): the fishing rod is the
   PORT-AD channels AN0 (left/right) + AN1 (pull) for player 1 and AN2 + AN3 for
   player 2 (found by tracing the game's PORT-AD accesses and its calibration
   table). 0x00 = rod fully left, centre = game calibration (P1 0x87, P2 0x91),
   0xFF = rod fully right; the title screen cursor goes 1 player / 2 players
   versus / 2 players co-op over that range. There is no analog binding in the
   UI, so the rod follows the cabinet's left/right keys (P1: PORT-A bits 7/6,
   P2: PORT-B bits 7/6, active low): it moves towards the end stop while a key
   is held and returns to the centre when released, ROD_STEP counts per frame.
   The second axis (AN1 / AN3) is one-way: the game clamps it to its calibrated
   maximum, so 0xFF = rod at rest (no pull). Not bound to any key yet. */
#define ROD_STEP 8
/* repos = centre de calibration releve dans la table du jeu (P1 0x87, P2 0x91) */
static const u8 m_rod_center[2] = { 0x87, 0x91 };
static u8 m_rod_pos[2] = { 0x87, 0x91 };
static u32 m_rod_frame = 0xFFFFFFFF;

static void IogaRodUpdate(void)
{
   int i;
   if (m_rod_frame == yabsys.frame_count)
      return;
   m_rod_frame = yabsys.frame_count;
   for (i = 0; i < 2; i++) {
      u8 keys = IOPORT[i == 0 ? PORT_A : PORT_B];
      int target = m_rod_center[i], pos = m_rod_pos[i];
      if (!(keys & 0x80)) target = 0x00;      /* left  */
      else if (!(keys & 0x40)) target = 0xFF; /* right */
      if (pos < target) pos = (pos + ROD_STEP > target) ? target : pos + ROD_STEP;
      else if (pos > target) pos = (pos - ROD_STEP < target) ? target : pos - ROD_STEP;
      m_rod_pos[i] = (u8)pos;
   }
}

/* Sport Fishing 2 : angle de la canne (PORT-AD AN0). Le jeu (0601CF54 /
   060139A8 / 06013BF8) traite 0x8B..0x90 comme zone neutre, compare a 0x91 et
   exploite la variation d'une image a l'autre ; le centre est 0x8D. */
#define SFISH_ROD_CENTER 0x8D
#define SFISH_ROD_STEP   12
static u8 m_sfish_rod = SFISH_ROD_CENTER;

extern int STVHasCdUnit(void);
extern void Cs2StvRodPoke(void); /* cs2.c : contournement "canne presente" */
static u8 IogaAnalogRead(int channel)
{
   if (m_adc_set[channel])
      return m_adc_value[channel];
   /* wwshin (MAME INPUT_PORTS wwshin): AN0 = accelerator pedal, AN1 = brake
      pedal, both 0x00 at rest. No analog binding in the UI yet: P1 button A
      (PORT-A bit 0) = accelerator fully pressed, P1 button B (bit 1) = brake. */
   if (yabsys.stvInputType == WWSHIN && channel < 2)
      return (IOPORT[PORT_A] & (1 << channel)) ? 0x00 : 0xFF;
   if (yabsys.stvInputType == TSURIBOR) {
      if (channel == 0 || channel == 2) {
         IogaRodUpdate();
         return m_rod_pos[channel >> 1];
      }
   }
   /* Sport Fishing 2 : le jeu (06027EFE -> 0606A710) traite 0x8B..0x90 comme
      zone neutre sur la voie 0 ; 0xFF le faisait basculer en "actionne". */
   if (yabsys.stvInputType == SFISH2 && channel == 0)
      return m_sfish_rod;
   return 0xFF;
}
/* PORT_DIRECTION (0x11): bit n configures port n (A..G), 1 = input, 0 = output.
   Bit 4 is PORT-E: a mahjong/hanafuda cabinet drives its row-scan mux through
   PORT-E (output, bit clear) and its joystick lines come back as inputs (bit set),
   which is how MAME's stvmp_ioga_r() tells the two panels apart.
   The chip comes out of reset with every port as an input (MAME
   sega/315_5649.cpp, device_reset(): m_port_config = 0xff). This used to be
   0 (every port an output), so a mahjong cabinet saw its button panel
   selected before the game had programmed the register. */
static u8 m_port_direction = 0xFF;
#define PORT_DIR_E_INPUT 0x10

/* Output latch of PORT-A..G (0x01..0x0d, index addr >> 1): the last value
   the game wrote. A port configured as an output reads this latch back
   (MAME 315_5649.cpp read(): m_port_value[offset] when the PORT_DIRECTION
   bit is 0); it used to read the input lines (IOPORT[]) instead. PORT-D
   keeps its own copy, m_system_output. Initial value 0xff like MAME's
   m_port_value. */
#define IOGA_PORT_COUNT 7
static u8 m_ioga_port_latch[IOGA_PORT_COUNT] = { 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF };

/* RS-422 of the IOGA 315-5649, two channels (MAME sega/315_5649.cpp, byte
   offsets x2+1 on the ST-V bus, umask32(0x00ff00ff)):
     0x13 / 0x15  TXD1 / TXD2   write: byte sent on channel 1 / 2
     0x17 / 0x19  RXD1 / RXD2   read : last byte received on channel 1 / 2
     0x1b         FLAG          bit 0/1 TX1BF/TX2BF (1 = transmit buffer full)
                                bit 2/3 RX1BF/RX2BF (1 = receive buffer full)
                                bit 4/5 RX1FE/RX2FE, bit 6/7 RX1IE/RX2IE (errors)
     0x1d         MODE          bit 4 RS-422 loopback, bit 5 satellite mode
   The transmitted bytes used to be dropped and FLAG always read 0. Now
   each byte goes to the device plugged on the channel
   (PerIogaSerialSetPeer(), e.g. a future printer model), or back into the
   receive side of the same channel when MODE bit 4 (loopback) is set. The
   receive side is a FIFO filled by PerIogaSerialReceive(); RXnBF is set
   while it holds a byte, and reading RXDn takes the oldest one. With
   nothing plugged in, the line stays silent: TX never full, RX empty, as
   before for the games. MAME forces 0x0c (receive buffers always full) as
   a hack instead. */
#define IOGA_SERIAL_CHANNELS 2
#define IOGA_SERIAL_FIFO_SIZE 256
#define IOGA_MODE_LOOPBACK 0x10
typedef struct {
   u8  buf[IOGA_SERIAL_FIFO_SIZE];
   u16 head;
   u16 count;
   u8  last; /* RXDn register: last byte taken from the FIFO */
} IogaSerialRx_struct;
static IogaSerialRx_struct ioga_serial_rx[IOGA_SERIAL_CHANNELS];
static u8 rod_rxd2 = 0x00;
static u8 rod_flag = 0x00;
static u8 rod_txd2 = 0x00;
#define ROD_UP_SIZE 64
static u8 rod_up[ROD_UP_SIZE];
static int rod_up_n = 0;
static PerIogaSerialTxFunc ioga_serial_peer[IOGA_SERIAL_CHANNELS];
static u8 ioga_serial_warned[IOGA_SERIAL_CHANNELS];

static void (*ioga_serial_reset_hook)(void);

void PerIogaSerialSetResetHook(void (*hook)(void)) {
   ioga_serial_reset_hook = hook;
}

static void IogaSerialReset(void) {
   rod_rxd2 = 0; rod_flag = 0; rod_txd2 = 0; rod_up_n = 0;
   memset(ioga_serial_rx, 0, sizeof(ioga_serial_rx));
   memset(ioga_serial_warned, 0, sizeof(ioga_serial_warned));
   if (ioga_serial_reset_hook != NULL)
      ioga_serial_reset_hook(); /* the plugged device restarts with the board */
}

int PerIogaSerialReceive(int channel, u8 data) {
   IogaSerialRx_struct *rx;
   if (channel < 0 || channel >= IOGA_SERIAL_CHANNELS)
      return -1;
   rx = &ioga_serial_rx[channel];
   if (rx->count >= IOGA_SERIAL_FIFO_SIZE)
      return -1; /* overrun: byte lost */
   rx->buf[(rx->head + rx->count) % IOGA_SERIAL_FIFO_SIZE] = data;
   rx->count++;
   return 0;
}

void PerIogaSerialSetPeer(int channel, PerIogaSerialTxFunc tx) {
   if (channel < 0 || channel >= IOGA_SERIAL_CHANNELS)
      return;
   ioga_serial_peer[channel] = tx;
}

static u8 IogaSerialRead(int channel) {
   IogaSerialRx_struct *rx = &ioga_serial_rx[channel];
   if (rx->count) {
      rx->last = rx->buf[rx->head];
      rx->head = (u16)((rx->head + 1) % IOGA_SERIAL_FIFO_SIZE);
      rx->count--;
   }
   return rx->last;
}

static void IogaSerialWrite(int channel, u8 data) {
   if (m_ioga_mode & IOGA_MODE_LOOPBACK) {
      PerIogaSerialReceive(channel, data);
      return;
   }
   if (ioga_serial_peer[channel] != NULL) {
      ioga_serial_peer[channel](channel, data);
      return;
   }
   if (!ioga_serial_warned[channel]) {
      ioga_serial_warned[channel] = 1;
      YuiMsg("ST-V IOGA: RS-422 channel %d transmits (first byte %02X), nothing is plugged in\n",
             channel + 1, data);
   }
}

/* Sport Fishing 2 (sfish2, sfish2j) : esclave RS-422 "canne a peche" (Fish
   Mecha). Aucune documentation Sega ni MAME ; deduit du code du jeu
   (machine a etats 06010B40 de sfish2j, scene 06016AC8, trace du port serie) :
     - le jeu ecrit 0x80 dans TXD1 (0x13) = "sonde l'esclave" ; il attend alors
       FLAG bit 3 (RX2BF) a 1, sinon compteur de temps mort puis erreur ;
     - FLAG bit 3 a 1 : le jeu lit RXD2 (0x19) : bit 6 = l'esclave a une donnee
       (le jeu ecrit alors 0x81 dans TXD1 puis relit RXD2 = l'octet de donnee,
       passe a son decodeur 06010E60) ; bit 6 a 0 = rien a dire ;
     - octet emis par le jeu : TXD2 (0x15) = octet, puis TXD1 = 0x01 ; il
       sonde ensuite (0x80) et RXD2 bit 7 doit etre 0 (acquittement).
   Dialogue d'initialisation (scene 06016AC8, ecran "Warm-up") :
     jeu -> 0x80 (ping)          canne -> 0x92 (quartet bas 2 = canne prete)
     jeu -> 0xA1 (demarre)       canne -> 0xAF (quartet bas F = echauffee)
     jeu -> 0xA2 (etat 4 -> 6)   canne -> 0xA2 (06060DB7 = 2 : ok, 8 = erreur)
     jeu -> 10 <mot> B0 A3       canne -> 0xA3 (06060DB7 = 3)
   Le jeu attend 0x9n avec n > 0 (n = 2 pour continuer) puis 0xAF (variable
   06060DB7 = 0x0F) pendant ~960 images, sinon il abandonne (0xA8, erreur).
   Les autres octets emis par le jeu sont ignores. */
static void RodUpPush(u8 b) {
   if (rod_up_n < ROD_UP_SIZE)
      rod_up[rod_up_n++] = b;
}
static u8 RodUpPop(void) {
   u8 b = 0x00;
   if (rod_up_n > 0) {
      b = rod_up[0];
      memmove(rod_up, rod_up + 1, (size_t)(rod_up_n - 1));
      rod_up_n--;
   }
   return b;
}
static void SfishRodRx(u8 b) { /* octet emis par le jeu vers la canne */
   switch (b) {
   case 0x80: RodUpPush(0x92); break; /* ping -> prete */
   case 0xA1: RodUpPush(0xAF); break; /* demarrage -> echauffee */
   case 0xA2: RodUpPush(0xA2); break; /* (scene 06017110) quartet 2 = ok ; 8 = erreur */
   case 0xA3: RodUpPush(0xA3); break; /* apres "10 <mot 6000> B0" (060198DC : 06060DB7 doit valoir 3) */
   case 0xA4: case 0xA5: case 0xA6: case 0xA7:
      RodUpPush(b); break;            /* hypothese : acquittement par le meme code */
   default: break;                    /* le reste : ignore */
   }
}
static void SfishRodTxd1(u8 v) {
   if (v == 0x80) {        /* sonde : bit 6 = donnee disponible, bit 7 (erreur) = 0 */
      rod_rxd2 = rod_up_n > 0 ? 0x40 : 0x00;
      rod_flag |= 0x08;    /* RX2BF */
   } else if (v == 0x81) { /* lecture de la donnee */
      rod_rxd2 = RodUpPop();
      rod_flag |= 0x08;
   } else if (v == 0x01) { /* octet de TXD2 emis vers la canne */
      rod_rxd2 = 0x00;
      SfishRodRx(rod_txd2);
   }
}

static u8 IogaSerialFlag(void) {
   u8 flag = 0; /* TX1BF/TX2BF = 0: bytes leave at once */
   if (ioga_serial_rx[0].count) flag |= 0x04; /* RX1BF */
   if (ioga_serial_rx[1].count) flag |= 0x08; /* RX2BF */
   return flag;
}

/* PORT-D cabinet outputs: bit0/1 = coin counter 1/2 (counted on rising
   edge), bit2/3 = coin lockout 1/2 (active low), bit 7 = hopper motor.
   Exposed through PerGetCoinCounter()/PerGetCoinLockout(). */
static u32 per_coin_counter[2];
static u8  per_coin_lockout[2];
static u8  per_coin_down[2];  /* host coin key held (key repeat must not count again) */
static u8  per_coin_last;     /* coin (0/1) of the last press */
static u32 per_coin_frame;    /* frame of the last coin press (coin sensor simulation, Fantasy Zone) */
#define PER_COIN_SENSOR_FRAMES 8 /* coin sensor (PORT-A) active for this many frames after a coin */
/* The game (0600DBC4) wants the coin sensor event first (it is raised when the sensor
   is RELEASED, 06005B20 reads the release latch) and the serial coin pulse after it,
   within 300 ticks. The pulse used to arrive 4 frames after the sensor went on, i.e.
   while it was still active: the game counted it as a coin without sensor and ended on
   ERROR 310 NO COIN CHACKER IN after 10 of them (seen in the COIN IN TEST screen:
   CHACKER IN counts, COIN IN(R) stays 0). The pulse now follows the end of the sensor. */
#define PER_COIN_SHOT_FIRST    2 /* the trigger is "pulled" (sensors 1 + 2) from this frame after the coin ... */
#define PER_COIN_SHOT_END      5 /* ... up to (excluded) this one, while the coin sensor is still active */
#define PER_COIN_PULSE_DELAY   (PER_COIN_SENSOR_FRAMES + 4) /* serial coin pulse: this many frames after the sensor went on */
static u32 per_coin_press[2]; /* host coin presses not yet taken by PerTakeCoinPresses() (Fantasy Zone sub-board) */

/*
   Medal/ticket hopper simulation.

   patocar, skychal, supgoal, techbowl (PATOCAR layout) and micrombc
   (MICROMBC layout) drive a physical hopper: PORT-D bit 0x80 turns the
   hopper motor on/off, and a photo-sensor pulses PORT-A bit 0x02 once
   per dispensed medal/ball while the motor runs. On real hardware (and
   in MAME's ticket_dispenser/hopper device, which this mirrors) the
   sensor line idles low and toggles roughly every 100ms while the
   motor is energised, so the game's dispense loop sees a steady stream
   of pulses until it has counted enough medals and cuts the motor.
*/
/* NOTE: on real hopper cabinets PORT-A is wired entirely differently from
   the generic STV/STV6B control panel (see stv.h: "Only STV & STV6B are
   properly hooked at the moment, the others might require tweaks"), so
   bit 0x02 is hardwired to the sensor and nothing else. Kronos doesn't
   yet have a dedicated PATOCAR/MICROMBC control-panel mapping, so the
   generic pad "B" binding still targets the same PORT_A bit; avoid
   binding/pressing B while testing a hopper game until that mapping
   is added, or the two writers will fight over the bit. */
/* yattrmnp (Yatterman Plus): the hopper sensor is PORT-B bit 0x04 (idles low). */
#define HOPPER_SENSOR_PORT (yabsys.stvInputType == YATTERMNP ? PORT_B : PORT_A)
#define HOPPER_SENSOR_MASK (yabsys.stvInputType == YATTERMNP ? 0x04 : 0x02)
#define HOPPER_MOTOR_MASK  0x80
#define HOPPER_PULSE_MS    100

static u8 hopper_motor = 0;    /* current PORT-D bit 0x80 state */
static u8 hopper_status = 0;   /* current sensor line state (0 = idle, 1 = pulse) */
static u8 hopper_stopping = 0; /* motor released mid-pulse: finish the toggle, then stop */
static int hopper_frame_count = 0;
static u8 hopper_test_override = 0; /* PERJAMMA_HOPPER_TEST held: force the sensor line active */

/*
   PORT-G "counter mode" registers (patocar/skychal/supgoal/techbowl's
   trackball - PORTG.0 = X, PORTG.1 = Y in MAME; PORTG.2/.3 unused here).
   The SH2 reads these as a sequence of 8 byte-wide reads (auto-incrementing
   through 4 slots x high/low byte, via m_ioga_portg below); each slot is a
   genuine free-running 16-bit counter, unlike the rest of IOPORT[] which
   is 8 bits wide. micrombc explicitly has no trackball (see MAME) and
   never touches these.
*/
static u16 IOPORT_COUNTER[4];
static u16 IOPORT_COUNTER_BASE[4]; /* value latched when PORT-G bit 7 is written as 0 */

#define TRACKBALL_X 0
#define TRACKBALL_Y 1
/* MAME flags its own patocar trackball tuning as unconfirmed ("TODO:
   sense/delta values seems wrong" - PORT_SENSITIVITY(500)/KEYDELTA(100)).
   This digital nudge is a fallback for the same control (no host mouse/
   analog wiring here), so treat this step as an approximate starting
   point to taste rather than a verified hardware value. */
#define TRACKBALL_STEP 96
/* Maximum movement accumulated between two game latches (PORT-G bit 7
   written as 0). supgoal (PC 06011AC6..06011AE2) latches only every
   2 frames and treats the per-poll delta as a signed 8-bit value: with
   96/frame it got 0x00C0 = +192, i.e. -64 once sign-extended, so holding
   Right moved left (and Up moved down). Saturating the delta since the
   last latch at the signed 8-bit limit keeps the direction correct
   whatever the game's poll rate, and is harmless for games reading the
   full 16-bit word. */
#define TRACKBALL_MAX_DELTA 127

static u8 trackball_up = 0, trackball_down = 0, trackball_left = 0, trackball_right = 0;

static int PerTrackballEnabled(void) {
  /* Trackball is specific to the patocar-family control panel; micrombc
     shares the same PORTA/PORTB/PORTC layout but has no trackball. */
  return (yabsys.stvInputType == PATOCAR);
}

/* Move one counter by `step`, saturating its delta since the last latch
   (IOPORT_COUNTER_BASE) to +/-TRACKBALL_MAX_DELTA. */
static void PerTrackballNudge(int axis, s32 step) {
  s32 delta;
  if (step == 0)
    return;
  delta = (s32)(s16)(u16)(IOPORT_COUNTER[axis] - IOPORT_COUNTER_BASE[axis]) + step;
  if (delta > TRACKBALL_MAX_DELTA)
    delta = TRACKBALL_MAX_DELTA;
  else if (delta < -TRACKBALL_MAX_DELTA)
    delta = -TRACKBALL_MAX_DELTA;
  IOPORT_COUNTER[axis] = (u16)(IOPORT_COUNTER_BASE[axis] + delta);
}

void PerTrackballExec(void) {
  if (!PerTrackballEnabled())
    return;

  PerTrackballNudge(TRACKBALL_X, (trackball_right ? TRACKBALL_STEP : 0) - (trackball_left ? TRACKBALL_STEP : 0));
  PerTrackballNudge(TRACKBALL_Y, (trackball_down ? TRACKBALL_STEP : 0) - (trackball_up ? TRACKBALL_STEP : 0));
}

/* Sport Fishing 2 (sfish2/sfish2j) : canne a peche. Touches maintenues ->
   drapeaux ; le mouvement est applique une fois par image (PerSfishExec).
   - ROD_UP/ROD_DOWN : angle de la canne (PORT-AD AN0), centre 0x8D, retour au
     centre au relachement. Le sens haut/bas est une hypothese.
   - REEL_FORWARD/BACKWARD : manivelle du moulinet = compteur PORT-G 1 (Y), lu
     par le jeu en 06027FFC/06028040 (valeur depuis le dernier verrouillage). */
#define SFISH_REEL_STEP 24
static u8 sfish_rod_up = 0, sfish_rod_down = 0, sfish_reel_fwd = 0, sfish_reel_back = 0;

void PerSfishExec(void) {
  int pos, target;
  if (yabsys.stvInputType != SFISH2)
    return;

  target = SFISH_ROD_CENTER;
  if (sfish_rod_up && !sfish_rod_down)
    target = 0xFF;
  else if (sfish_rod_down && !sfish_rod_up)
    target = 0x00;
  pos = m_sfish_rod;
  if (pos < target)
    pos = (pos + SFISH_ROD_STEP > target) ? target : pos + SFISH_ROD_STEP;
  else if (pos > target)
    pos = (pos - SFISH_ROD_STEP < target) ? target : pos - SFISH_ROD_STEP;
  m_sfish_rod = (u8)pos;

  PerTrackballNudge(TRACKBALL_Y, (sfish_reel_fwd ? SFISH_REEL_STEP : 0) - (sfish_reel_back ? SFISH_REEL_STEP : 0));
}

void PerCabRodUpPressed(PerCab_struct * pad) { (void)pad; sfish_rod_up = 1; }
void PerCabRodUpReleased(PerCab_struct * pad) { (void)pad; sfish_rod_up = 0; }
void PerCabRodDownPressed(PerCab_struct * pad) { (void)pad; sfish_rod_down = 1; }
void PerCabRodDownReleased(PerCab_struct * pad) { (void)pad; sfish_rod_down = 0; }
void PerCabReelForwardPressed(PerCab_struct * pad) { (void)pad; sfish_reel_fwd = 1; }
void PerCabReelForwardReleased(PerCab_struct * pad) { (void)pad; sfish_reel_fwd = 0; }
void PerCabReelBackwardPressed(PerCab_struct * pad) { (void)pad; sfish_reel_back = 1; }
void PerCabReelBackwardReleased(PerCab_struct * pad) { (void)pad; sfish_reel_back = 0; }

/* Sega Mahjong Panel row-scan matrix: one global MJPORT[] byte per row,
   active-low like IOPORT[]. Rows 0-4 are P1's KEY0-KEY4, rows 5-9 are
   P2's KEY0-KEY4 (kiwames only - vmahjong/myfairld never select them).
   See PerMahjongAdd()/PerMahjongPanelRead() and
   PerMahjongPanelEnabled()/IOPortReadByte()/IOPortWriteByte() below. */
static u8 MJPORT[10];
static u8 mj_mux_data = 0; /* row-select bits, already normalized (1 = row selected) */

/* Each button is just "clear/set bit `bit` of mux row `row`", exactly
   like PerCab's PORT_x bit twiddling above - a macro avoids 86 near-
   identical hand-written functions for the panel's tile/action buttons. */
#define DEFINE_MAHJONG_BUTTON(func, row, bit) \
void func##Pressed(PerMahjongPanel_struct * mj) { \
   mj[row] &= ~(0x1 << (bit)); \
} \
void func##Released(PerMahjongPanel_struct * mj) { \
   mj[row] |= (0x1 << (bit)); \
}

DEFINE_MAHJONG_BUTTON(PerMahjongP1Kan, 0, 0)
DEFINE_MAHJONG_BUTTON(PerMahjongP1Start, 0, 1)
DEFINE_MAHJONG_BUTTON(PerMahjongP1E, 0, 4)
DEFINE_MAHJONG_BUTTON(PerMahjongP1A, 0, 5)
DEFINE_MAHJONG_BUTTON(PerMahjongP1M, 0, 6)
DEFINE_MAHJONG_BUTTON(PerMahjongP1I, 0, 7)
DEFINE_MAHJONG_BUTTON(PerMahjongP1Reach, 1, 0)
DEFINE_MAHJONG_BUTTON(PerMahjongP1Bet, 1, 1)
DEFINE_MAHJONG_BUTTON(PerMahjongP1F, 1, 4)
DEFINE_MAHJONG_BUTTON(PerMahjongP1B, 1, 5)
DEFINE_MAHJONG_BUTTON(PerMahjongP1N, 1, 6)
DEFINE_MAHJONG_BUTTON(PerMahjongP1J, 1, 7)
DEFINE_MAHJONG_BUTTON(PerMahjongP1Ron, 2, 0)
DEFINE_MAHJONG_BUTTON(PerMahjongP1G, 2, 4)
DEFINE_MAHJONG_BUTTON(PerMahjongP1C, 2, 5)
DEFINE_MAHJONG_BUTTON(PerMahjongP1Chi, 2, 6)
DEFINE_MAHJONG_BUTTON(PerMahjongP1K, 2, 7)
DEFINE_MAHJONG_BUTTON(PerMahjongP1H, 3, 4)
DEFINE_MAHJONG_BUTTON(PerMahjongP1D, 3, 5)
DEFINE_MAHJONG_BUTTON(PerMahjongP1Pon, 3, 6)
DEFINE_MAHJONG_BUTTON(PerMahjongP1L, 3, 7)
DEFINE_MAHJONG_BUTTON(PerMahjongP1FlipFlop, 4, 6)
DEFINE_MAHJONG_BUTTON(PerMahjongP2Kan, 5, 0)
DEFINE_MAHJONG_BUTTON(PerMahjongP2Start, 5, 1)
DEFINE_MAHJONG_BUTTON(PerMahjongP2E, 5, 4)
DEFINE_MAHJONG_BUTTON(PerMahjongP2A, 5, 5)
DEFINE_MAHJONG_BUTTON(PerMahjongP2M, 5, 6)
DEFINE_MAHJONG_BUTTON(PerMahjongP2I, 5, 7)
DEFINE_MAHJONG_BUTTON(PerMahjongP2Reach, 6, 0)
DEFINE_MAHJONG_BUTTON(PerMahjongP2F, 6, 4)
DEFINE_MAHJONG_BUTTON(PerMahjongP2B, 6, 5)
DEFINE_MAHJONG_BUTTON(PerMahjongP2N, 6, 6)
DEFINE_MAHJONG_BUTTON(PerMahjongP2J, 6, 7)
DEFINE_MAHJONG_BUTTON(PerMahjongP2Ron, 7, 0)
DEFINE_MAHJONG_BUTTON(PerMahjongP2G, 7, 4)
DEFINE_MAHJONG_BUTTON(PerMahjongP2C, 7, 5)
DEFINE_MAHJONG_BUTTON(PerMahjongP2Chi, 7, 6)
DEFINE_MAHJONG_BUTTON(PerMahjongP2K, 7, 7)
DEFINE_MAHJONG_BUTTON(PerMahjongP2H, 8, 4)
DEFINE_MAHJONG_BUTTON(PerMahjongP2D, 8, 5)
DEFINE_MAHJONG_BUTTON(PerMahjongP2Pon, 8, 6)
DEFINE_MAHJONG_BUTTON(PerMahjongP2L, 8, 7)
DEFINE_MAHJONG_BUTTON(PerMahjongP2FlipFlop, 9, 6)

#undef DEFINE_MAHJONG_BUTTON

static int PerMahjongPanelEnabled(void) {
  /* STVHANAFUDA (danchih): MAME drives it through the very same stvmp
     row-scan mux (stvmp_ioga_r/w), the "different mux scheme" remark on
     PORT_DIRECTION bit 0x08 is only a question there too. */
  return (yabsys.stvInputType == STVMP) || (yabsys.stvInputType == VMAHJONG) ||
         (yabsys.stvInputType == MYFAIRLD) || (yabsys.stvInputType == STVHANAFUDA);
}

PerMahjongPanel_struct * PerMahjongAdd(PortData_struct * port) {
  PerUpdateConfig(permahjongbaseconfig, sizeof(permahjongbaseconfig) / sizeof(PerBaseConfig_struct), MJPORT);
  return MJPORT;
}

static int PerHopperEnabled(void) {
  return (yabsys.stvInputType == PATOCAR) || (yabsys.stvInputType == MICROMBC) ||
         (yabsys.stvInputType == YATTERMNP);
}

/*
   Yatterman Plus (yattrmnp, YATTERMNP): inputs of the I/O gate array.
   The cabinet inputs below are active HIGH and idle LOW (the usual ST-V
   panel idles high), found in the code of the game (sensor detector
   06004E1C, door test 06004694, CLEAN-SW test 06013AFC / 0601397C, lift
   test 06014A4E) :
   - PORT-A bit 2 (S1, "RIGHT IN") and bit 0 (S2, "LEFT IN"): medal entry
     sensors (names of the COIN IN TEST screen, 0601A310). A short pulse after
     more than 22 low loops is one medal (counters [06050850] / [06050852],
     06004FA0..06005046). In 06017584 it feeds the payout pool of the lottery
     ([060748C0]+84h/+98h, from the PAYOUT setting); with an empty pool
     06017B1C always returns the losing rank. A level that stays high for more
     than 227 loops is a jam. 50 medals on one side without a chacker medal
     are S ERR 310 / 311. Hopper Cabinet dialog: "Button 2" = right,
     "Button 5" = left.
   - PORT-B bit 0 (S3, "CHACKER IN"): the start gate. A short high pulse that
     falls back is one medal (counter [06050854], 06005068..06005080), it
     gives a credit. MEDAL key (PERJAMMA_MEDAL).
   - PORT-B bit 1: CLEAN HOME SW. With the CLEAN MOTOR (PORT-D bit 4) on, the
     start-up test (06013BB0 / 06013AFC) wants raw 0 -> 1 -> 0 within 1800
     frames (else S ERR 306): the cleaner leaves its home and comes back.
   - PORT-B bit 2: hopper sensor (hopper simulation above).
   - PORT-C bit 6: DOOR SW, 0 = closed. DOOR SWITCH key: open while held.
   - PORT-C bit 5: CLEAN SW, player button (PERJAMMA_POWER_BUTTON or Start 2).
   - PORT-C bit 3: RESET SW (Service key). PORT-A bit 5: used as TEST by the
     game's own test menu.
   - PORT-A bit 4: lift cam sensor (active low), toggling while the lift
     motor (PORT-D bit 5) is on, else 1; without edges for 600 loops the
     game raises S ERR 307.
   The real timings are unknown: those below are what the game accepts.
*/
#define YATT_MEDAL_FRAMES 6
#define YATT_LIFT_FRAMES  60
#define YATT_CLEAN_PERIOD 240 /* frames of motor for one sweep */
#define YATT_CLEAN_START  60  /* the cleaner is away from home from this frame ... */
#define YATT_CLEAN_LEN    120 /* ... for this long */

static u32 yatt_chacker_until = 0; /* S3 reads 1 while the frame counter is before this */
static u32 yatt_right_until = 0;   /* same for the entry sensors S1 (right) */
static u32 yatt_left_until = 0;    /* and S2 (left) */
static u32 yatt_clean_pos = 0;     /* cleaner position, moves with its motor */
static u32 yatt_clean_fc = 0;
static u8  yatt_door_open = 0;

static u32 yatt_lift_t0 = 0;
static u8  yatt_lift_last = 0;

static u8 PerYattermnpInput(u8 port, u8 val, u8 system_output) {
  const u32 fc = (u32)yabsys.frame_count;
  if (fc != yatt_clean_fc) {
    yatt_clean_fc = fc;
    if (system_output & 0x10)
      yatt_clean_pos = (yatt_clean_pos + 1) % YATT_CLEAN_PERIOD;
  }
  switch (port) {
    case PORT_A: {
      u8 motor = (system_output & 0x20) ? 1 : 0;
      val &= (u8)~0x05;
      if ((s32)(yatt_right_until - fc) > 0)
        val |= 0x04;
      if ((s32)(yatt_left_until - fc) > 0)
        val |= 0x01;
      if (motor != yatt_lift_last) {
        yatt_lift_last = motor;
        yatt_lift_t0 = fc;
      }
      if (motor && (((fc - yatt_lift_t0) / YATT_LIFT_FRAMES) & 1))
        val &= (u8)~0x10;
      else
        val |= 0x10;
      break;
    }
    case PORT_B: {
      u32 ph = yatt_clean_pos;
      val &= (u8)~0x01;
      val = (u8)((val & ~0x04) | (hopper_status ? 0x04 : 0));
      val = (u8)((val & ~0x02) | ((ph >= YATT_CLEAN_START && ph < YATT_CLEAN_START + YATT_CLEAN_LEN) ? 0x02 : 0));
      if ((s32)(yatt_chacker_until - fc) > 0)
        val |= 0x01;
      break;
    }
    case PORT_C:
      val = (u8)((val & ~0x40) | (yatt_door_open ? 0x40 : 0));
      break;
    default:
      break;
  }
  return val;
}

static int PerHopperFramesPerPulse(void) {
  int fps = yabsys.IsPal ? 50 : 60;
  int frames = (HOPPER_PULSE_MS * fps + 500) / 1000; /* round to nearest frame */
  return (frames < 1) ? 1 : frames;
}

static void PerHopperSetSensor(u8 active) {
  hopper_status = active;
  if (active)
    IOPORT[HOPPER_SENSOR_PORT] |= HOPPER_SENSOR_MASK;
  else
    IOPORT[HOPPER_SENSOR_PORT] &= ~HOPPER_SENSOR_MASK;
}

static void PerHopperMotorWrite(u8 val) {
  u8 motor;

  if (!PerHopperEnabled())
    return;

  motor = (val & HOPPER_MOTOR_MASK) ? 1 : 0;

  if (motor && !hopper_motor) {
    /* Rising edge: power on, start pulsing from idle. */
    hopper_motor = 1;
    hopper_stopping = 0;
    hopper_frame_count = 0;
    PerHopperSetSensor(0);
  } else if (!motor && hopper_motor) {
    /* Falling edge: stop, but if we're mid-pulse let PerHopperExec()
       finish toggling the line back down before it goes quiet. */
    hopper_motor = 0;
    if (hopper_status)
      hopper_stopping = 1;
    else
      hopper_frame_count = 0;
  }
}

void PerHopperExec(void) {
  if (!PerHopperEnabled())
    return;

  if (!hopper_motor && !hopper_stopping)
    return;

  if (++hopper_frame_count < PerHopperFramesPerPulse())
    return;

  hopper_frame_count = 0;
  PerHopperSetSensor(hopper_status ^ 1);

  if (!hopper_motor && !hopper_status)
    hopper_stopping = 0; /* trailing toggle done, fully idle now */
}

int IOPortAdd(int key, ioPort port, u8 index) {
  if (index >= 8) return -1;
  IOalloc[port][index].key = key;
  IOalloc[port][index].port = &IOPORT[port];
  IOalloc[port][index].mask = (0x1 << index);
  IOkeys[key] = &(IOalloc[port][index]);
  return 0;
}

static void IOPortPressed(int key) {
  if (IOkeys[(key & 0xFF)] != NULL){
    (*IOkeys[(key & 0xFF)]->port) &= ~IOkeys[(key & 0xFF)]->mask;
  }
}
static void IOPortReleased(int key) {
  if (IOkeys[(key & 0xFF)] != NULL){
    (*IOkeys[(key & 0xFF)]->port) |= IOkeys[(key & 0xFF)]->mask;
  }
}


/* Critter Crusher / Tatacot (critcrsh, tatacot): hammer cabinet.

   No joystick on this cabinet. The I/O gate array returns the hammer
   position on PORT-A (X) and PORT-B (Y), 6 bits each, with the hit on bit 2
   of both bytes, and the hit itself on PORT-C bit 4 (active low). Reference:
   MAME src/mame/sega/stv.cpp, critcrsh_ioga_r() and INPUT_PORTS critcrsh:
     res = bitswap<8>(LIGHTX or LIGHTY, 2,3,0,1,6,7,5,4) & 0xf3;
     res |= (PORTC & 0x10) ? 0x0 : 0x4;   // x/y hit latch
   LIGHTX: 0x00-0x3f, LIGHTY: 0x02-0x2e, each spread linearly over the whole
   screen (PORT_CROSSHAIR scale 1.0, offset 0).

   Kronos had the CRITCRSH input type but no handler: PORT-A and PORT-B
   returned the joystick bytes, 0xff at rest, i.e. the hit bit always set
   and the hammer stuck in a corner, so the game never showed its blue
   cross-hair. The position now comes from the host mouse
   (PerCritcrshMove(), UIYabause::mouseMoveEvent()) and the hit from the left
   mouse button or the P1 Start key (PORT-C bit 4, like MAME's "Hammer Hit"). */
static u8 critcrsh_x = 0x20;
static u8 critcrsh_y = 0x18;
static u8 critcrsh_hammer = 0;

int PerCritcrshEnabled(void) {
  return (yabsys.isSTV != 0) && (yabsys.stvInputType == CRITCRSH);
}

void PerCritcrshMove(s32 x, s32 y) {
  s32 w = _Ygl->rwidth;
  s32 h = _Ygl->rheight;
  s32 v;
  if (w <= 0 || h <= 0) return;
  if (x < 0) x = 0;
  if (x >= w) x = w - 1;
  if (y < 0) y = 0;
  if (y >= h) y = h - 1;
  v = (x * 0x40) / w;                    /* 0x00-0x3f */
  critcrsh_x = (u8)((v > 0x3f) ? 0x3f : v);
  v = 0x02 + (y * (0x2e - 0x02 + 1)) / h; /* 0x02-0x2e */
  critcrsh_y = (u8)((v > 0x2e) ? 0x2e : v);
}

void PerCritcrshHammer(int pressed) {
  critcrsh_hammer = (pressed != 0);
}

/* PORT-C as seen by the game: the mouse button acts on the hammer bit too. */
static u8 PerCritcrshPortC(void) {
  u8 val = IOPORT[PORT_C];
  if (critcrsh_hammer) val &= ~0x10;
  return val;
}

static u8 PerCritcrshRead(int axis) {
  const u8 in = axis ? critcrsh_y : critcrsh_x;
  /* bitswap<8>(in, 2,3,0,1,6,7,5,4): output bit 7 = input bit 2, ... */
  u8 res = (u8)((((in >> 2) & 1) << 7) | (((in >> 3) & 1) << 6) |
                (((in >> 0) & 1) << 5) | (((in >> 1) & 1) << 4) |
                (((in >> 6) & 1) << 3) | (((in >> 7) & 1) << 2) |
                (((in >> 5) & 1) << 1) | (((in >> 4) & 1) << 0));
  res &= 0xf3;
  if (!(PerCritcrshPortC() & 0x10)) res |= 0x04;
  return res;
}

/* Mahjong Panel row-scan read: ANDs together every MJPORT[player*5+row] row
   currently selected by mj_mux_data (as written to PORT-E, offset 0x09,
   below), exactly like MAME's stvmp_ioga_r(). Active-low, so a deselected
   row (0xff) never masks out a selected one. */
static u8 PerMahjongPanelRead(int player) {
   u8 val = 0xff;
   int i;
   for (i = 0; i < 5; i++) {
      if (mj_mux_data & (0x1 << i))
         val &= MJPORT[player * 5 + i];
   }
   return val;
}

/* Fantasy Zone: 1 during the short trigger pull that goes with an inserted coin. */
static int PerCoinShotActive(void)
{
   u32 d;
   if (per_coin_frame == 0)
      return 0;
   d = (u32)yabsys.frame_count - per_coin_frame;
   return d >= PER_COIN_SHOT_FIRST && d < PER_COIN_SHOT_END;
}

/* Per-game wiring of the cabinet inputs, from MAME's INPUT_PORTS (stv.cpp).
   Lines MAME declares IPT_UNUSED read 1 (active low). Not user-bindable. */
static PerIogaInputFunc ioga_input_hook; /* lines driven by a plugged board */

void PerIogaSetInputHook(PerIogaInputFunc hook) {
   ioga_input_hook = hook;
}

static u8 IogaInputOverride(u8 addr, u8 val)
{
   switch (yabsys.stvInputType) {
   case FANZONEM:
      if (addr == 0x01) {
         /* control lever, nibble-swapped vs the stock layout (0x10 down,
            0x20 up, 0x40 right, 0x80 left); 0x30/0xC0 = trigger and coin
            sensors (active high, idle 0) */
         u8 lever = 0;
         if (!(val & 0x40)) lever |= 0x01; /* right */
         if (!(val & 0x80)) lever |= 0x02; /* left  */
         if (!(val & 0x20)) lever |= 0x04; /* up    */
         if (!(val & 0x10)) lever |= 0x08; /* down  */
         {
            /* coin checker sensors R (0x40) / L (0x80): active high, pulsed
               for a few frames when a coin is inserted (the coin pulse of the
               serial board then follows). Hypothesis from the game code
               (06005B20, test at 0600DBC4), not checked on a real cabinet. */
            u8 sensors = 0;
            if (per_coin_frame != 0 && (u32)yabsys.frame_count - per_coin_frame < PER_COIN_SENSOR_FRAMES)
               sensors = per_coin_last ? 0x80 : 0x40;
            /* Shot of the coin: the game (06005EC6) only arms its coin event
               (06054A32) when a trigger pull (sensor 1 and sensor 2 pressed in
               the same scan) happens WHILE the coin sensor is active; the
               release of the coin sensor then raises the COIN IN event
               (06005DE0), which the serial coin pulse must find (0600DBC4).
               Without the shot: BLANK SHOT, COIN IN(R/L) stuck at 0 and
               ERROR 310 NO COIN CHACKER IN. So a coin = coin sensor on, a
               short trigger pull, coin sensor off, then the serial pulse. */
            if (PerCoinShotActive())
               sensors |= per_coin_last ? 0x20 : 0x10;
            /* trigger sensors 1 R/L (0x10/0x20, active high): driven by the
               cabinet buttons A / B (stock PORT-A bits 0 / 1, active low) */
            if (!(val & 0x01)) sensors |= 0x10;
            if (!(val & 0x02)) sensors |= 0x20;
            /* A trigger sensor 2 can't be active without its sensor 1 (game
               code 06005F74: sensor 2 R/L alone raises ERROR 308/309
               TRIGGER SENSOR(R)/(L)): buttons C / X (sensors 2, PORT-B)
               also assert the matching sensor 1, like a pulled trigger. */
            if (!(val & 0x04)) sensors |= 0x10;
            if (!(val & 0x08)) sensors |= 0x20;
            return (u8)((~lever & 0x0F) | sensors);
         }
      }
      /* PORTB (MAME INPUT_PORTS fanzonem): 0x01 Test Switch (game), 0x02 Reset
         Switch (game), 0x04 upper door, 0x08 machine door: active low, but
         the game wants both at 0 (doors closed, tested: 0x8F gives DOOR
         OPEN, 0x83 starts the demo); 0x01 and 0x02 idle high; 0x10 hopper count idles high and pulses low while the
         hopper motor (PORT-D bit 4) runs, 0x60 trigger sensor 2 idle low;
         bit 7 unused. The game's "ROM HAS CHANGED" screen (backup RAM
         signature at 00180100h not yet written) is left by pressing the
         Reset Switch (game), so it is bound to the cabinet Service key
         (PORT-C bit 3, PERJAMMA_SERVICE). The Test Switch (game) is bound
         to the cabinet Start 2 key (PORT-C bit 5, PERJAMMA_START2): it is
         the "press" switch of the game's test menu. It can't use the Test
         key (PORT-C bit 2): that one is the system TEST button, which
         sends the game back to the BIOS service menu. */
      if (addr == 0x03) {
         /* The two door switches (bits 2 and 3, active low) must read 0
            (doors closed): with 0x8F the game shows DOOR OPEN. */
         u8 b = 0x83;
         if (!(IOPORT[PORT_C] & 0x08)) b &= (u8)~0x02; /* Service key = Reset Switch (game) */
         if (!(IOPORT[PORT_C] & 0x20)) b &= (u8)~0x01; /* Start 2 key = Test Switch (game): confirms in the test menu
                                                          ("SELECT WITH RESET SWITCH AND PRESS TEST SWITCH") */
         /* trigger sensors 2 R/L (PORT-B bits 5 / 6, active high): driven by
            the cabinet buttons C / X (stock PORT-A bits 2 / 3, active low) */
         if (!(IOPORT[PORT_A] & 0x04)) b |= 0x20;
         if (!(IOPORT[PORT_A] & 0x08)) b |= 0x40;
         /* Hopper medal-count sensor (PORT-B bit 4). From the game code
            (state machine at 06006134): once it sets the hopper motor
            (PORT-D bit 4) it waits, for 600 ticks, for a debounced press
            edge (raw 0, debounce over 3 scans) on this bit, otherwise it
            raises ERROR 304 S HOPPER EMPTY. So it idles high and is pulsed
            low while the motor runs (6 frames low / 6 frames high). */
         if (PerCoinShotActive())
            b |= per_coin_last ? 0x40 : 0x20; /* trigger sensor 2 R/L of the coin shot */
         b |= 0x10;
         if ((m_system_output & 0x10) && ((u32)yabsys.frame_count % 12) < 6)
            b &= (u8)~0x10;
         return b;
      }
      break;
   case WWSHIN:
   case WASAFARI:
      if (addr == 0x01) return val | 0xFC;
      if (addr == 0x03 || addr == 0x09 || addr == 0x0B) return 0xFF;
      if (addr == 0x05) return val | 0x30;
      /* Winch = PORT-G bit 0 (IPT_BUTTON3); no binding of its own yet: P1
         button C (PORT-A bit 2) */
      if (addr == 0x0D && !(m_ioga_mode & 0x80))
         return (u8)(0xFE | ((IOPORT[PORT_A] >> 2) & 1));
      break;
   case ACLUB:
      if (addr == 0x03 || addr == 0x09 || addr == 0x0B || addr == 0x0D) return 0xFF;
      if (addr == 0x05) return val | 0x20;
      break;
   default:
      break;
   }
   return val;
}

u8 FASTCALL IOPortReadByte(SH2_struct *context, UNUSED u8* memory,  u32 addr)
{
/*
    0x0001 PORT-A (P1)
    0x0003 PORT-B (P2)
    0x0005 PORT-C (SYSTEM)
    0x0007 PORT-D (OUTPUT)
    0x0009 PORT-E (P3)
    0x000b PORT-F (P4 / Extra 6B layout)
    0x000d PORT-G
    0x000f unused
    0x0011 PORT_DIRECTION (each bit configure above IO ports, 1 - input, 0 - output)
    ---x ---- joystick/mahjong panel select
    ---- x--- used in danchih (different mux scheme for the hanafuda panel?)
    0x0013 RS422 TXD1
    0x0015 RS422 TXD2 SERIAL COM Tx
    0x0017 RS422 RXD1
    0x0019 RS422 RXD2 SERIAL COM Rx
    0x001b RS422 FLAG
    0x001d MODE (bit 7 - set PORT-G to counter-mode, bits 0-5 - RS422 satellite mode and node#)  <Technical Bowling>
    0x001f PORT-AD (8ch, write: bits 0-2 - set channel, read: channel data with autoinc channel number)
*/
   addr = addr&0x1F;
   /* Default value for registers not handled below. The IOGA (315-5649)
      returns 0xFF for every unhandled register (MAME sega/315_5649.cpp,
      read(): "uint8_t data = 0xff"; unconnected analog channels of PORT-AD
      0x1F also read 0xFF), except the RS-422 receive registers 0x17/0x19
      whose callbacks default to 0. Even addresses fall outside the
      umask32(0x00ff00ff) byte lanes the chip is wired to (MAME stv_mem)
      and keep returning 0. */
   u8 val = (addr & 1) ? ((addr == 0x17 || addr == 0x19) ? 0x00 : 0xFF) : 0x00;
   if (PerCritcrshEnabled()) {
     if (addr == 0x01) return PerCritcrshRead(0); // hammer X
     if (addr == 0x03) return PerCritcrshRead(1); // hammer Y
     if (addr == 0x05) return PerCritcrshPortC(); // SYSTEM, bit 4 = hammer hit
   }
   /* A port programmed as an output reads back its latch. Exceptions:
      PORT-D (0x07) always reads m_system_output (same value), and PORT-G in
      counter mode (MODE bit 7) reads the counters whatever its direction,
      as in MAME. */
   if (addr >= 0x01 && addr <= 0x0d && (addr & 1) && addr != 0x07 &&
       !(m_port_direction & (1 << (addr >> 1))) &&
       !(addr == 0x0d && (m_ioga_mode & 0x80)) &&
       !(PerMahjongPanelEnabled() && (addr == 0x01 || addr == 0x03)))
     return m_ioga_port_latch[addr >> 1];

   switch(addr) {
     case 0x01: // P1
       if (PerMahjongPanelEnabled() && !(m_port_direction & PORT_DIR_E_INPUT)) {
         val = PerMahjongPanelRead(0);
         break;
       }
       val = IOPORT[PORT_A];
       if (hopper_test_override && PerHopperEnabled())
         val |= HOPPER_SENSOR_MASK; // force the sensor line active, like a held "Sensor Test" input
       if (yabsys.stvInputType == YATTERMNP)
         val = PerYattermnpInput(PORT_A, val, m_system_output);
       break;
     case 0x03: // P2
       val = (PerMahjongPanelEnabled() && !(m_port_direction & PORT_DIR_E_INPUT)) ? PerMahjongPanelRead(1) : IOPORT[PORT_B];
       if (yabsys.stvInputType == YATTERMNP)
         val = PerYattermnpInput(PORT_B, val, m_system_output);
       break;
     case 0x05: // SYSTEM //Return press status like declared in stv.cpp
       val = IOPORT[PORT_C];
       if (yabsys.stvInputType == YATTERMNP)
         val = PerYattermnpInput(PORT_C, val, m_system_output);
       break;
     case 0x07: val = m_system_output; break; // port D, read-backs value written
     case 0x09: val = IOPORT[PORT_E]; break; // P3
     case 0x0b: val = IOPORT[PORT_F]; break; // P4
     case 0x0d: //PORT-G
       if (m_ioga_mode & 0x80) // PORT-G in counter mode
       {
         int sel = (m_ioga_portg >> 1) & 3;
         u16 word = (u16)(IOPORT_COUNTER[sel] - IOPORT_COUNTER_BASE[sel]);
         val = (u8)(word >> (((m_ioga_portg & 1) ^ 1) * 8));
         m_ioga_portg = (m_ioga_portg & 0xf8) | ((m_ioga_portg + 1) & 7); // counter# is auto-incremented then read
       }
       else {
         val = IOPORT[PORT_G];
         if (PerStvPrinterStatus != 0)
           val = PerStvPrinterStatus;
         /* Print Club: the video printer drives bits 0 (0 = error), 2
            (1 = printer off) and 3 (1 = printing) of PORT-G (pclub.h). */
         if (PClubIsEnabled())
           val = (u8)((val & ~0x0D) | PClubPrinterPortG());
       }
       break;
     case 0x17: val = STVHasCdUnit() ? 0x00 : IogaSerialRead(0); break; // RS-422 RXD1
     case 0x19: val = STVHasCdUnit() ? rod_rxd2 : IogaSerialRead(1); break; // RS-422 RXD2
     case 0x1b: val = STVHasCdUnit() ? rod_flag : IogaSerialFlag(); break;  // RS-422 FLAG
     case 0x1d: val = m_ioga_mode; break;
     case 0x1f: // PORT-AD
       val = IogaAnalogRead(m_adc_channel);
       m_adc_channel = (m_adc_channel + 1) & 7;
       break;
   }
   val = IogaInputOverride(addr, val);
   if (ioga_input_hook != NULL)
      val = ioga_input_hook(addr, val);
   return val;
}

u16 FASTCALL IOPortReadWord(SH2_struct *context, UNUSED u8* memory, u32 addr)
{
   return IOPortReadByte(context, memory, addr|1);
}

/* Long read: two word accesses, each one reaching the odd byte of its
   word (umask32(0x00ff00ff) in MAME stv_mem). Used to return 0. */
u32 FASTCALL IOPortReadLong(SH2_struct *context, UNUSED u8* memory, u32 addr)
{
   u32 hi = IOPortReadByte(context, memory, (addr & ~3) | 1);
   u32 lo = IOPortReadByte(context, memory, (addr & ~3) | 3);
   return (hi << 16) | lo;
}

/* Raw printer stream, next to the .nv file (empty = not recorded). */
static char stv_printer_path[4096];

void PerStvPrinterSetOutputDir(const char *dir)
{
   if (dir == NULL)
      stv_printer_path[0] = '\0';
   else
      snprintf(stv_printer_path, sizeof(stv_printer_path), "%s/stress_print.prn", dir);
}

/* Falling edge of the strobe (PORT-E bit 0): the printer takes the byte on
   PORT-F. */
static void PerStvPrinterStrobe(u8 old_e, u8 new_e)
{
   FILE *f;
   if (PerStvPrinterStatus == 0 || stv_printer_path[0] == '\0')
      return;
   if (!(old_e & 0x01) || (new_e & 0x01))
      return;
   f = fopen(stv_printer_path, "ab");
   if (f == NULL)
      return;
   fputc(m_ioga_port_latch[0x0B >> 1], f);
   fclose(f);
}

void FASTCALL IOPortWriteByte(SH2_struct *context, UNUSED u8* memory,UNUSED u32 addr, UNUSED u8 val)
{
   addr = addr&0x1F;
   if (addr == 0x09)
     PerStvPrinterStrobe(m_ioga_port_latch[0x09 >> 1], val); /* before the latch changes */
   if (addr >= 0x01 && addr <= 0x0d && (addr & 1))
     m_ioga_port_latch[addr >> 1] = val; /* output latch, read back when the port is an output */
  switch(addr)
  {
    case 0x07:
      {
        int n;
        for (n = 0; n < 2; n++) {
          if ((val & (1 << n)) && !(m_system_output & (1 << n)))
            per_coin_counter[n]++;
          per_coin_lockout[n] = !(val & (4 << n));
        }
      }
      m_system_output = val;
      PerHopperMotorWrite(val);
      break;
    case 0x09: // PORT-E: Mahjong Panel row select, billboard otherwise
      if (PerMahjongPanelEnabled()) {
        mj_mux_data = val ^ 0xff; // active-low on the real mux register, like MAME's stvmp_ioga_w()
        break;
      }
      /* Otherwise an output (MAME ioga_w(): m_billboard->write(), not
         emulated here). This used to copy the value into IOPORT[PORT_F]
         and IOPORT[PORT_G], the input state of the extra 6-button keys
         (P1 X/Y/Z, P2 buttons 4-6) and of PORT-G: a game writing its
         billboard overwrote those inputs until the next key event. */
      break;
    case 0x0b:
      /* PORT-F: no input side effect in MAME (ioga_w() ignores it;
         critcrsh_ioga_w() drives the 2-digit 7-segment score display with
         it). This used to overwrite IOPORT[PORT_E], the P3 inputs read
         back at 0x09. */
      break;
    case 0x0d:
      //port-g
      if (!(val & 0x80)) { // bit 7 == 0 resets the counters (re-latch the baseline), like MAME
        int c;
        for (c = 0; c < 4; c++)
          IOPORT_COUNTER_BASE[c] = IOPORT_COUNTER[c];
      }
      m_ioga_portg = val;
      break;
    case 0x11:
      m_port_direction = val;
      /* Sport Fishing 2 : 0x47 = fin de l'init de la canne (voir cs2.c) */
      if (val == 0x47 && STVHasCdUnit())
         Cs2StvRodPoke();
      break;
    case 0x13: // RS-422 TXD1
      if (STVHasCdUnit()) { SfishRodTxd1(val); break; } /* Sport Fishing 2 : canne */
      IogaSerialWrite(0, val);
      break;
    case 0x15: // RS-422 TXD2
      if (STVHasCdUnit()) { rod_txd2 = val; break; }
      IogaSerialWrite(1, val);
      break;
    case 0x1d:
      m_ioga_mode = val;
      break;
    case 0x1f: // PORT-AD channel select
      m_adc_channel = val & 7;
      break;
  }
}

/* Word write: only the low byte (odd lane) reaches the IOGA. Used to be
   dropped by UnhandledMemoryWriteWord. */
void FASTCALL IOPortWriteWord(SH2_struct *context, UNUSED u8* memory, u32 addr, u16 val)
{
   IOPortWriteByte(context, memory, addr | 1, (u8)(val & 0xFF));
}

/* Long write: the low byte of each word, upper word first (big-endian). */
void FASTCALL IOPortWriteLong(SH2_struct *context, UNUSED u8* memory, u32 addr, u32 val)
{
   IOPortWriteByte(context, memory, (addr & ~3) | 1, (u8)((val >> 16) & 0xFF));
   IOPortWriteByte(context, memory, (addr & ~3) | 3, (u8)(val & 0xFF));
}

//////////////////////////////////////////////////////////////////////////////

int PerInit(int coreid) {
   int i;

   // So which core do we want?
   if (coreid == PERCORE_DEFAULT)
      coreid = 0; // Assume we want the first one

   // Go through core list and find the id
   for (i = 0; PERCoreList[i] != NULL; i++)
   {
      if (PERCoreList[i]->id == coreid)
      {
         // Set to current core
         PERCore = PERCoreList[i];
         break;
      }
   }

   if (PERCore == NULL)
      return -1;

   if (PERCore->Init() != 0)
      return -1;

   return 0;
}

//////////////////////////////////////////////////////////////////////////////

void PerDeInit(void) {
   if (PERCore)
      PERCore->DeInit();
   PERCore = NULL;
}

//////////////////////////////////////////////////////////////////////////////

void PerPadUpPressed(PerPad_struct * pad) {
   *pad->padbits &= 0xEF;
   SMPCLOG("Up\n");
}

//////////////////////////////////////////////////////////////////////////////

void PerPadUpReleased(PerPad_struct * pad) {
   *pad->padbits |= ~0xEF;
}

//////////////////////////////////////////////////////////////////////////////

void PerPadDownPressed(PerPad_struct * pad) {
   *pad->padbits &= 0xDF;
   SMPCLOG("Down\n");
}

//////////////////////////////////////////////////////////////////////////////

void PerPadDownReleased(PerPad_struct * pad) {
   *pad->padbits |= ~0xDF;
}

//////////////////////////////////////////////////////////////////////////////

void PerPadRightPressed(PerPad_struct * pad) {
   *pad->padbits &= 0x7F;
   SMPCLOG("Right\n");
}

//////////////////////////////////////////////////////////////////////////////

void PerPadRightReleased(PerPad_struct * pad) {
   *pad->padbits |= ~0x7F;
}

//////////////////////////////////////////////////////////////////////////////

void PerPadLeftPressed(PerPad_struct * pad) {
   *pad->padbits &= 0xBF;
   SMPCLOG("Left\n");
}

//////////////////////////////////////////////////////////////////////////////

void PerPadLeftReleased(PerPad_struct * pad) {
   *pad->padbits |= ~0xBF;
}

//////////////////////////////////////////////////////////////////////////////

void PerPadStartPressed(PerPad_struct * pad) {
   *pad->padbits &= 0xF7;
   SMPCLOG("Start\n");
}

//////////////////////////////////////////////////////////////////////////////

void PerPadStartReleased(PerPad_struct * pad) {
   *pad->padbits |= ~0xF7;
}

//////////////////////////////////////////////////////////////////////////////

void PerPadAPressed(PerPad_struct * pad) {
   *pad->padbits &= 0xFB;
   SMPCLOG("A\n");
}

//////////////////////////////////////////////////////////////////////////////

void PerPadAReleased(PerPad_struct * pad) {
   *pad->padbits |= ~0xFB;
}

//////////////////////////////////////////////////////////////////////////////

void PerPadBPressed(PerPad_struct * pad) {
   *pad->padbits &= 0xFE;
   SMPCLOG("B\n");
}

//////////////////////////////////////////////////////////////////////////////

void PerPadBReleased(PerPad_struct * pad) {
   *pad->padbits |= ~0xFE;
}

//////////////////////////////////////////////////////////////////////////////

void PerPadCPressed(PerPad_struct * pad) {
   *pad->padbits &= 0xFD;
   SMPCLOG("C\n");
}

//////////////////////////////////////////////////////////////////////////////

void PerPadCReleased(PerPad_struct * pad) {
   *pad->padbits |= ~0xFD;
}

//////////////////////////////////////////////////////////////////////////////

void PerPadXPressed(PerPad_struct * pad) {
   *(pad->padbits + 1) &= 0xBF;
   SMPCLOG("X\n");
}

//////////////////////////////////////////////////////////////////////////////

void PerPadXReleased(PerPad_struct * pad) {
   *(pad->padbits + 1) |= ~0xBF;
}

//////////////////////////////////////////////////////////////////////////////

void PerPadYPressed(PerPad_struct * pad) {
   *(pad->padbits + 1) &= 0xDF;
   SMPCLOG("Y\n");
}

//////////////////////////////////////////////////////////////////////////////

void PerPadYReleased(PerPad_struct * pad) {
   *(pad->padbits + 1) |= ~0xDF;
}

//////////////////////////////////////////////////////////////////////////////

void PerPadZPressed(PerPad_struct * pad) {
   *(pad->padbits + 1) &= 0xEF;
   SMPCLOG("Z\n");
}

//////////////////////////////////////////////////////////////////////////////

void PerPadZReleased(PerPad_struct * pad) {
   *(pad->padbits + 1) |= ~0xEF;
}

//////////////////////////////////////////////////////////////////////////////

void PerPadRTriggerPressed(PerPad_struct * pad) {
   *(pad->padbits + 1) &= 0x7F;
   SMPCLOG("Right Trigger\n");
}

//////////////////////////////////////////////////////////////////////////////

void PerPadRTriggerReleased(PerPad_struct * pad) {
   *(pad->padbits + 1) |= ~0x7F;
}

//////////////////////////////////////////////////////////////////////////////

void PerPadLTriggerPressed(PerPad_struct * pad) {
   *(pad->padbits + 1) &= 0xF7;
   SMPCLOG("Left Trigger\n");
}

//////////////////////////////////////////////////////////////////////////////

void PerPadLTriggerReleased(PerPad_struct * pad) {
   *(pad->padbits + 1) |= ~0xF7;
}

//////////////////////////////////////////////////////////////////////////////

/*
  IOPortAdd(KEYPAD(PERPAD_UP, 0), PORT_A, 0x5);
  IOPortAdd(KEYPAD(PERPAD_RIGHT, 0), PORT_A, 0x6);
  IOPortAdd(KEYPAD(PERPAD_DOWN, 0), PORT_A, 0x4);
  IOPortAdd(KEYPAD(PERPAD_LEFT, 0), PORT_A, 0x7);
  IOPortAdd(KEYPAD(PERPAD_A, 0), PORT_A, 0x0);
  IOPortAdd(KEYPAD(PERPAD_B, 0), PORT_A, 0x1);
  IOPortAdd(KEYPAD(PERPAD_C, 0), PORT_A, 0x2);
  IOPortAdd(KEYPAD(PERPAD_X, 0), PORT_A, 0x3);

  IOPortAdd(PERJAMMA_COIN1, PORT_C, 0x0 );
  IOPortAdd(PERJAMMA_COIN2, PORT_C, 0x1 );
  IOPortAdd(PERJAMMA_TEST, PORT_C, 0x2);
  IOPortAdd(PERJAMMA_SERVICE, PORT_C, 0x3);
  IOPortAdd(PERJAMMA_START1, PORT_C, 0x4);
  IOPortAdd(PERJAMMA_START2, PORT_C, 0x5);
  IOPortAdd(PERJAMMA_MULTICART, PORT_C, 0x6);
  IOPortAdd(PERJAMMA_PAUSE, PORT_C, 0x7);
*/

/* P1 inputs */

void PerCabUpPressed(PerCab_struct * pad) {
   pad[PORT_A] &= ~(0x1 << 0x5);
}

void PerCabUpReleased(PerCab_struct * pad) {
   pad[PORT_A] |= (0x1 << 0x5);
}

//////////////////////////////////////////////////////////////////////////////

void PerCabDownPressed(PerCab_struct * pad) {
   pad[PORT_A] &= ~(0x1 << 0x4);
}

//////////////////////////////////////////////////////////////////////////////

void PerCabDownReleased(PerCab_struct * pad) {
   pad[PORT_A] |= (0x1 << 0x4);
}

//////////////////////////////////////////////////////////////////////////////

void PerCabRightPressed(PerCab_struct * pad) {
   pad[PORT_A] &= ~(0x1 << 0x6);
}

//////////////////////////////////////////////////////////////////////////////

void PerCabRightReleased(PerCab_struct * pad) {
   pad[PORT_A] |= (0x1 << 0x6);
}

//////////////////////////////////////////////////////////////////////////////

void PerCabLeftPressed(PerCab_struct * pad) {
   pad[PORT_A] &= ~(0x1 << 0x7);
}

//////////////////////////////////////////////////////////////////////////////

void PerCabLeftReleased(PerCab_struct * pad) {
   pad[PORT_A] |= (0x1 << 0x7);
}

//////////////////////////////////////////////////////////////////////////////

/* patocar/skychal/supgoal/techbowl and micrombc: PORT-A bits 0 and 1 are not
   buttons but hopper lines, idle low (PerPortReset()): bit 1 is the hopper
   sensor, bit 0 the "Button 2 / hopper ?" input. Releasing the generic pad
   A or B left them high for good: Slot Battler reads that as a hopper fault. */
static int PerCabPortAIsHopper(void) {
   return (yabsys.stvInputType == PATOCAR) || (yabsys.stvInputType == MICROMBC);
}

void PerCabAPressed(PerCab_struct * pad) {
   if (PerCabPortAIsHopper()) return;
   pad[PORT_A] &= ~(0x1 << 0x0);
}

//////////////////////////////////////////////////////////////////////////////

void PerCabAReleased(PerCab_struct * pad) {
   if (PerCabPortAIsHopper()) return;
   pad[PORT_A] |= (0x1 << 0x0);
}

//////////////////////////////////////////////////////////////////////////////

void PerCabBPressed(PerCab_struct * pad) {
   if (PerCabPortAIsHopper()) return;
   pad[PORT_A] &= ~(0x1 << 0x1);
}

//////////////////////////////////////////////////////////////////////////////

void PerCabBReleased(PerCab_struct * pad) {
   if (PerCabPortAIsHopper()) return;
   pad[PORT_A] |= (0x1 << 0x1);
}

//////////////////////////////////////////////////////////////////////////////

void PerCabCPressed(PerCab_struct * pad) {
   pad[PORT_A] &= ~(0x1 << 0x2);
}

//////////////////////////////////////////////////////////////////////////////

void PerCabCReleased(PerCab_struct * pad) {
   pad[PORT_A] |= (0x1 << 0x2);
}

//////////////////////////////////////////////////////////////////////////////

void PerCabXPressed(PerCab_struct * pad) {
   switch (yabsys.stvInputType)
   {
      case STV6B:
         pad[PORT_F] &= ~(0x1 << 0x0); break;
      case STV:
      default:
         pad[PORT_A] &= ~(0x1 << 0x3); break;
   }
}

//////////////////////////////////////////////////////////////////////////////

void PerCabXReleased(PerCab_struct * pad) {
   switch (yabsys.stvInputType)
   {
      case STV6B:
         pad[PORT_F] |= (0x1 << 0x0); break;
      case STV:
      default:
         pad[PORT_A] |= (0x1 << 0x3); break;
   }
}

//////////////////////////////////////////////////////////////////////////////

void PerCabYPressed(PerCab_struct * pad) {
   pad[PORT_F] &= ~(0x1 << 0x1);
}

//////////////////////////////////////////////////////////////////////////////

void PerCabYReleased(PerCab_struct * pad) {
   pad[PORT_F] |= (0x1 << 0x1);
}

//////////////////////////////////////////////////////////////////////////////

void PerCabZPressed(PerCab_struct * pad) {
   pad[PORT_F] &= ~(0x1 << 0x2);
}

//////////////////////////////////////////////////////////////////////////////

void PerCabZReleased(PerCab_struct * pad) {
   pad[PORT_F] |= (0x1 << 0x2);
}

/* P2 Inputs */

void PerCabP2UpPressed(PerCab_struct * pad) {
   pad[PORT_B] &= ~(0x1 << 0x5);
}

void PerCabP2UpReleased(PerCab_struct * pad) {
   pad[PORT_B] |= (0x1 << 0x5);
}

//////////////////////////////////////////////////////////////////////////////

void PerCabP2DownPressed(PerCab_struct * pad) {
   pad[PORT_B] &= ~(0x1 << 0x4);
}

//////////////////////////////////////////////////////////////////////////////

void PerCabP2DownReleased(PerCab_struct * pad) {
   pad[PORT_B] |= (0x1 << 0x4);
}

//////////////////////////////////////////////////////////////////////////////

void PerCabP2RightPressed(PerCab_struct * pad) {
   pad[PORT_B] &= ~(0x1 << 0x6);
}

//////////////////////////////////////////////////////////////////////////////

void PerCabP2RightReleased(PerCab_struct * pad) {
   pad[PORT_B] |= (0x1 << 0x6);
}

//////////////////////////////////////////////////////////////////////////////

void PerCabP2LeftPressed(PerCab_struct * pad) {
   pad[PORT_B] &= ~(0x1 << 0x7);
}

//////////////////////////////////////////////////////////////////////////////

void PerCabP2LeftReleased(PerCab_struct * pad) {
   pad[PORT_B] |= (0x1 << 0x7);
}

//////////////////////////////////////////////////////////////////////////////

void PerCabP2Button1Pressed(PerCab_struct * pad) {
   pad[PORT_B] &= ~(0x1 << 0x0);
}

//////////////////////////////////////////////////////////////////////////////

void PerCabP2Button1Released(PerCab_struct * pad) {
   pad[PORT_B] |= (0x1 << 0x0);
}

//////////////////////////////////////////////////////////////////////////////

void PerCabP2Button2Pressed(PerCab_struct * pad) {
   pad[PORT_B] &= ~(0x1 << 0x1);
}

//////////////////////////////////////////////////////////////////////////////

void PerCabP2Button2Released(PerCab_struct * pad) {
   pad[PORT_B] |= (0x1 << 0x1);
}

//////////////////////////////////////////////////////////////////////////////

void PerCabP2Button3Pressed(PerCab_struct * pad) {
   pad[PORT_B] &= ~(0x1 << 0x2);
}

//////////////////////////////////////////////////////////////////////////////

void PerCabP2Button3Released(PerCab_struct * pad) {
   pad[PORT_B] |= (0x1 << 0x2);
}

//////////////////////////////////////////////////////////////////////////////

void PerCabP2Button4Pressed(PerCab_struct * pad) {
   switch (yabsys.stvInputType)
   {
      case STV6B:
         pad[PORT_F] &= ~(0x1 << 0x4); break;
      case STV:
      default:
         pad[PORT_B] &= ~(0x1 << 0x3); break;
   }
}

//////////////////////////////////////////////////////////////////////////////

void PerCabP2Button4Released(PerCab_struct * pad) {
   switch (yabsys.stvInputType)
   {
      case STV6B:
         pad[PORT_F] |= (0x1 << 0x4); break;
      case STV:
      default:
         pad[PORT_B] |= (0x1 << 0x3); break;
   }
}

//////////////////////////////////////////////////////////////////////////////

void PerCabP2Button5Pressed(PerCab_struct * pad) {
   pad[PORT_F] &= ~(0x1 << 0x5);
}

//////////////////////////////////////////////////////////////////////////////

void PerCabP2Button5Released(PerCab_struct * pad) {
   pad[PORT_F] |= (0x1 << 0x5);
}

//////////////////////////////////////////////////////////////////////////////

void PerCabP2Button6Pressed(PerCab_struct * pad) {
   pad[PORT_F] &= ~(0x1 << 0x6);
}

//////////////////////////////////////////////////////////////////////////////

void PerCabP2Button6Released(PerCab_struct * pad) {
   pad[PORT_F] |= (0x1 << 0x6);
}

/* P3 / P4 inputs (3 and 4 player cabinets), ST-V Service Manual p.5:
   3P on the CN32 extension connector = PORT-E, 4P on CN21 = PORT-F, both with
   bit 0..7 = SW1, SW2, SW3, START, DOWN, UP, RIGHT, LEFT (active low). On a
   6-button cabinet (STV6B) CN21 carries buttons 4-6 of players 1 and 2, so
   there is no player 4 there. */

void PerCabP3UpPressed(PerCab_struct * pad) {
   pad[PORT_E] &= ~(0x1 << 0x5);
}

void PerCabP3UpReleased(PerCab_struct * pad) {
   pad[PORT_E] |= (0x1 << 0x5);
}

void PerCabP3RightPressed(PerCab_struct * pad) {
   pad[PORT_E] &= ~(0x1 << 0x6);
}

void PerCabP3RightReleased(PerCab_struct * pad) {
   pad[PORT_E] |= (0x1 << 0x6);
}

void PerCabP3DownPressed(PerCab_struct * pad) {
   pad[PORT_E] &= ~(0x1 << 0x4);
}

void PerCabP3DownReleased(PerCab_struct * pad) {
   pad[PORT_E] |= (0x1 << 0x4);
}

void PerCabP3LeftPressed(PerCab_struct * pad) {
   pad[PORT_E] &= ~(0x1 << 0x7);
}

void PerCabP3LeftReleased(PerCab_struct * pad) {
   pad[PORT_E] |= (0x1 << 0x7);
}

void PerCabP3Button1Pressed(PerCab_struct * pad) {
   pad[PORT_E] &= ~(0x1 << 0x0);
}

void PerCabP3Button1Released(PerCab_struct * pad) {
   pad[PORT_E] |= (0x1 << 0x0);
}

void PerCabP3Button2Pressed(PerCab_struct * pad) {
   pad[PORT_E] &= ~(0x1 << 0x1);
}

void PerCabP3Button2Released(PerCab_struct * pad) {
   pad[PORT_E] |= (0x1 << 0x1);
}

void PerCabP3Button3Pressed(PerCab_struct * pad) {
   pad[PORT_E] &= ~(0x1 << 0x2);
}

void PerCabP3Button3Released(PerCab_struct * pad) {
   pad[PORT_E] |= (0x1 << 0x2);
}

void PerCabP3StartPressed(PerCab_struct * pad) {
   pad[PORT_E] &= ~(0x1 << 0x3);
}

void PerCabP3StartReleased(PerCab_struct * pad) {
   pad[PORT_E] |= (0x1 << 0x3);
}

void PerCabP4UpPressed(PerCab_struct * pad) {
   if (yabsys.stvInputType == STV6B) return;
   pad[PORT_F] &= ~(0x1 << 0x5);
}

void PerCabP4UpReleased(PerCab_struct * pad) {
   if (yabsys.stvInputType == STV6B) return;
   pad[PORT_F] |= (0x1 << 0x5);
}

void PerCabP4RightPressed(PerCab_struct * pad) {
   if (yabsys.stvInputType == STV6B) return;
   pad[PORT_F] &= ~(0x1 << 0x6);
}

void PerCabP4RightReleased(PerCab_struct * pad) {
   if (yabsys.stvInputType == STV6B) return;
   pad[PORT_F] |= (0x1 << 0x6);
}

void PerCabP4DownPressed(PerCab_struct * pad) {
   if (yabsys.stvInputType == STV6B) return;
   pad[PORT_F] &= ~(0x1 << 0x4);
}

void PerCabP4DownReleased(PerCab_struct * pad) {
   if (yabsys.stvInputType == STV6B) return;
   pad[PORT_F] |= (0x1 << 0x4);
}

void PerCabP4LeftPressed(PerCab_struct * pad) {
   if (yabsys.stvInputType == STV6B) return;
   pad[PORT_F] &= ~(0x1 << 0x7);
}

void PerCabP4LeftReleased(PerCab_struct * pad) {
   if (yabsys.stvInputType == STV6B) return;
   pad[PORT_F] |= (0x1 << 0x7);
}

void PerCabP4Button1Pressed(PerCab_struct * pad) {
   if (yabsys.stvInputType == STV6B) return;
   pad[PORT_F] &= ~(0x1 << 0x0);
}

void PerCabP4Button1Released(PerCab_struct * pad) {
   if (yabsys.stvInputType == STV6B) return;
   pad[PORT_F] |= (0x1 << 0x0);
}

void PerCabP4Button2Pressed(PerCab_struct * pad) {
   if (yabsys.stvInputType == STV6B) return;
   pad[PORT_F] &= ~(0x1 << 0x1);
}

void PerCabP4Button2Released(PerCab_struct * pad) {
   if (yabsys.stvInputType == STV6B) return;
   pad[PORT_F] |= (0x1 << 0x1);
}

void PerCabP4Button3Pressed(PerCab_struct * pad) {
   if (yabsys.stvInputType == STV6B) return;
   pad[PORT_F] &= ~(0x1 << 0x2);
}

void PerCabP4Button3Released(PerCab_struct * pad) {
   if (yabsys.stvInputType == STV6B) return;
   pad[PORT_F] |= (0x1 << 0x2);
}

void PerCabP4StartPressed(PerCab_struct * pad) {
   if (yabsys.stvInputType == STV6B) return;
   pad[PORT_F] &= ~(0x1 << 0x3);
}

void PerCabP4StartReleased(PerCab_struct * pad) {
   if (yabsys.stvInputType == STV6B) return;
   pad[PORT_F] |= (0x1 << 0x3);
}

/* PATOCAR/MICROMBC hopper cabinet inputs (patocar, skychal, supgoal,
   techbowl, micrombc). Layout taken from MAME's sega/stv.cpp "patocar"
   and "micrombc" input ports. */

//////////////////////////////////////////////////////////////////////////////

void PerCabPowerButtonPressed(PerCab_struct * pad) {
   switch (yabsys.stvInputType) {
      case MICROMBC:
         pad[PORT_A] &= ~(0x1 << 0x5); break; // micrombc moves it to PORT-A bit 0x20
      case PATOCAR:
      default:
         pad[PORT_C] &= ~(0x1 << 0x5); break; // PORT-C bit 0x20 on patocar/skychal/supgoal/techbowl
   }
}

void PerCabPowerButtonReleased(PerCab_struct * pad) {
   switch (yabsys.stvInputType) {
      case MICROMBC:
         pad[PORT_A] |= (0x1 << 0x5); break;
      case PATOCAR:
      default:
         pad[PORT_C] |= (0x1 << 0x5); break;
   }
}

//////////////////////////////////////////////////////////////////////////////

void PerCabMedalPressed(PerCab_struct * pad) {
   if (yabsys.stvInputType == YATTERMNP) { /* one medal in the chacker: pulse on sensor S3 (PORT-B bit 0) */
      yatt_chacker_until = (u32)yabsys.frame_count + YATT_MEDAL_FRAMES;
      return;
   }
   pad[PORT_B] &= ~(0x1 << 0x5); // Coin3 / medal insert, PORT-B bit 0x20
}

void PerCabMedalReleased(PerCab_struct * pad) {
   pad[PORT_B] |= (0x1 << 0x5);
}

//////////////////////////////////////////////////////////////////////////////

/* PORT-A bit 0 is wired active-high on these boards (idle = 0), unlike
   the rest of the panel which idles high. MAME itself isn't sure what
   this input does ("hopper ?" in its port list) but it shares the same
   input port as the hopper sensor, so it's exposed here for parity. */
void PerCabHopperBtn2Pressed(PerCab_struct * pad) {
   /* Fantasy Zone: PORT-A bit 0 is the cabinet button A (active low, idles
      high). Releasing this key (A by default, shared with COIN 1) cleared it
      for good, which left the trigger sensor 1 R active after the first coin. */
   if (yabsys.stvInputType == FANZONEM) return;
   if (yabsys.stvInputType == YATTERMNP) { /* one medal in the right entry (S1) */
      yatt_right_until = (u32)yabsys.frame_count + YATT_MEDAL_FRAMES;
      return;
   }
   pad[PORT_A] |= (0x1 << 0x0);
}

void PerCabHopperBtn2Released(PerCab_struct * pad) {
   if (yabsys.stvInputType == FANZONEM || yabsys.stvInputType == YATTERMNP) return;
   pad[PORT_A] &= ~(0x1 << 0x0);
}

//////////////////////////////////////////////////////////////////////////////

/* PORT-B bit 1 (door switch) is also active-high, idle = 0. */
void PerCabDoorSwitchPressed(PerCab_struct * pad) {
   if (yabsys.stvInputType == YATTERMNP) { yatt_door_open = 1; return; } /* PORT-C bit 6 */
   pad[PORT_B] |= (0x1 << 0x1);
}

void PerCabDoorSwitchReleased(PerCab_struct * pad) {
   if (yabsys.stvInputType == YATTERMNP) { yatt_door_open = 0; return; }
   pad[PORT_B] &= ~(0x1 << 0x1);
}

//////////////////////////////////////////////////////////////////////////////

/* PORT-B bits 0x0c move together as a single logical input: an unlabeled
   "Button 5" on patocar/skychal/supgoal/techbowl, the "Magnet Sensor" on
   micrombc. Same wiring, only the UI label differs (see libretro.c). */
void PerCabMagnetBtn5Pressed(PerCab_struct * pad) {
   if (yabsys.stvInputType == YATTERMNP) { /* one medal in the left entry (S2) */
      yatt_left_until = (u32)yabsys.frame_count + YATT_MEDAL_FRAMES;
      return;
   }
   pad[PORT_B] &= ~0x0c;
}

void PerCabMagnetBtn5Released(PerCab_struct * pad) {
   if (yabsys.stvInputType == YATTERMNP) return;
   pad[PORT_B] |= 0x0c;
}

//////////////////////////////////////////////////////////////////////////////

/* Not a real cabinet input. Mirrors the "Sensor Test" service switch on
   MAME's ticket_dispenser device: forces the hopper sensor line active
   while held, regardless of motor state, so the wiring/counter can be
   checked without having to actually run the hopper motor. */
void PerCabHopperTestPressed(PerCab_struct * pad) {
   (void)pad;
   hopper_test_override = 1;
}

void PerCabHopperTestReleased(PerCab_struct * pad) {
   (void)pad;
   hopper_test_override = 0;
}

//////////////////////////////////////////////////////////////////////////////

/* Digital trackball nudge (patocar/skychal/supgoal/techbowl only - see
   PerTrackballEnabled()). These just latch a held-direction flag; the
   actual counter movement happens once per frame in PerTrackballExec(),
   the same pattern used for the hopper motor/sensor above. */
void PerCabTrackballUpPressed(PerCab_struct * pad) {
   (void)pad;
   trackball_up = 1;
}

void PerCabTrackballUpReleased(PerCab_struct * pad) {
   (void)pad;
   trackball_up = 0;
}

void PerCabTrackballDownPressed(PerCab_struct * pad) {
   (void)pad;
   trackball_down = 1;
}

void PerCabTrackballDownReleased(PerCab_struct * pad) {
   (void)pad;
   trackball_down = 0;
}

void PerCabTrackballLeftPressed(PerCab_struct * pad) {
   (void)pad;
   trackball_left = 1;
}

void PerCabTrackballLeftReleased(PerCab_struct * pad) {
   (void)pad;
   trackball_left = 0;
}

void PerCabTrackballRightPressed(PerCab_struct * pad) {
   (void)pad;
   trackball_right = 1;
}

void PerCabTrackballRightReleased(PerCab_struct * pad) {
   (void)pad;
   trackball_right = 0;
}

/* System Inputs*/

void PerCabCoin1Released(PerCab_struct * pad) {
   per_coin_down[0] = 0;
   pad[PORT_C] |= (0x1 << 0x0);
}

//////////////////////////////////////////////////////////////////////////////

void PerCabCoin1Pressed(PerCab_struct * pad) {
   if (yabsys.stvInputType == YATTERMNP) { YatterSatCoin(); return; } /* coin goes to the satellite (RS-422) */
   if (!per_coin_down[0]) { per_coin_press[0]++; per_coin_last = 0; per_coin_frame = (u32)yabsys.frame_count; }
   per_coin_down[0] = 1; /* counted even when the game locks the coin mech: Fantasy Zone's coins go through the serial sub-board */
   if (per_coin_lockout[0]) return; /* coin mech blocked by the game */
   pad[PORT_C] &= ~(0x1 << 0x0);
}

//////////////////////////////////////////////////////////////////////////////

void PerCabCoin2Released(PerCab_struct * pad) {
   per_coin_down[1] = 0;
   pad[PORT_C] |= (0x1 << 0x1);
}

//////////////////////////////////////////////////////////////////////////////

void PerCabCoin2Pressed(PerCab_struct * pad) {
   if (yabsys.stvInputType == YATTERMNP) { YatterSatCoin(); return; }
   if (!per_coin_down[1]) { per_coin_press[1]++; per_coin_last = 1; per_coin_frame = (u32)yabsys.frame_count; }
   per_coin_down[1] = 1; /* counted even when the game locks the coin mech: Fantasy Zone's coins go through the serial sub-board */
   if (per_coin_lockout[1]) return; /* coin mech blocked by the game */
   pad[PORT_C] &= ~(0x1 << 0x1);
}

//////////////////////////////////////////////////////////////////////////////

void PerCabTestPressed(PerCab_struct * pad) {
   pad[PORT_C] &= ~(0x1 << 0x2);
}

//////////////////////////////////////////////////////////////////////////////

void PerCabTestReleased(PerCab_struct * pad) {
   pad[PORT_C] |= (0x1 << 0x2);
}

//////////////////////////////////////////////////////////////////////////////

void PerCabServicePressed(PerCab_struct * pad) {
   pad[PORT_C] &= ~(0x1 << 0x3);
}

//////////////////////////////////////////////////////////////////////////////

void PerCabServiceReleased(PerCab_struct * pad) {
   pad[PORT_C] |= (0x1 << 0x3);
}

//////////////////////////////////////////////////////////////////////////////

void PerCabStart1Released(PerCab_struct * pad) {
   pad[PORT_C] |= (0x1 << 0x4);
}

//////////////////////////////////////////////////////////////////////////////

void PerCabStart1Pressed(PerCab_struct * pad) {
   if (yabsys.stvInputType == YATTERMNP) { YatterSatStart(); return; } /* start goes to the satellite (RS-422) */
   pad[PORT_C] &= ~(0x1 << 0x4);
}

//////////////////////////////////////////////////////////////////////////////

void PerCabStart2Released(PerCab_struct * pad) {
   pad[PORT_C] |= (0x1 << 0x5);
}

//////////////////////////////////////////////////////////////////////////////

void PerCabStart2Pressed(PerCab_struct * pad) {
   pad[PORT_C] &= ~(0x1 << 0x5);
}

//////////////////////////////////////////////////////////////////////////////

void PerCabMultiCartPressed(PerCab_struct * pad) {
   pad[PORT_C] &= ~(0x1 << 0x6);
}

//////////////////////////////////////////////////////////////////////////////

void PerCabMultiCartReleased(PerCab_struct * pad) {
   pad[PORT_C] |= (0x1 << 0x6);
}

//////////////////////////////////////////////////////////////////////////////

void PerCabPausePressed(PerCab_struct * pad) {
   pad[PORT_C] &= ~(0x1 << 0x7);
}

//////////////////////////////////////////////////////////////////////////////

void PerCabPauseReleased(PerCab_struct * pad) {
   pad[PORT_C] |= (0x1 << 0x7);
}

//////////////////////////////////////////////////////////////////////////////


void PerMouseLeftPressed(PerMouse_struct * mouse) {
   *(mouse->mousebits) |= 1;
}

//////////////////////////////////////////////////////////////////////////////

void PerMouseLeftReleased(PerMouse_struct * mouse) {
   *(mouse->mousebits) &= 0xFE;
}

//////////////////////////////////////////////////////////////////////////////

void PerMouseMiddlePressed(PerMouse_struct * mouse) {
   *(mouse->mousebits) |= 4;
}

//////////////////////////////////////////////////////////////////////////////

void PerMouseMiddleReleased(PerMouse_struct * mouse) {
   *(mouse->mousebits) &= 0xFFFB;
}

//////////////////////////////////////////////////////////////////////////////

void PerMouseRightPressed(PerMouse_struct * mouse) {
   *(mouse->mousebits) |= 2;
}

//////////////////////////////////////////////////////////////////////////////

void PerMouseRightReleased(PerMouse_struct * mouse) {
   *(mouse->mousebits) &= 0xFD;
}

//////////////////////////////////////////////////////////////////////////////

void PerMouseStartPressed(PerMouse_struct * mouse) {
   *(mouse->mousebits) |= 8;
}

//////////////////////////////////////////////////////////////////////////////

void PerMouseStartReleased(PerMouse_struct * mouse) {
   *(mouse->mousebits) &= 0xF7;
}

//////////////////////////////////////////////////////////////////////////////

void PerMouseMove(PerMouse_struct * mouse, s32 dispx, s32 dispy)
{
   /* Saturn Technical Bulletin #44, Tables 1.1 and 1.2. The movement is a
      9-bit two's complement value: D7-D0 in the data byte, the sign in the
      flags byte (-1 = FFH + sign, -256 = 00H + sign). Past -256..+255 the
      Over bit is set (D7-D0 is then undefined, the value is saturated here).
      Flags: bit7 Y Over, bit6 X Over, bit5 Y Sign, bit4 X Sign, bits 3-0
      buttons. The movements add up until the port is read (PerFlush()).
      ST-169-R1 describes D7-D0 as an absolute value instead; the bulletin
      is the later document and is about this mouse (ID E3h). */
   u8 flags = mouse->mousebits[0];
   s32 x = (s32)mouse->mousebits[1] - ((flags & 0x10) ? 256 : 0);
   s32 y = (s32)mouse->mousebits[2] - ((flags & 0x20) ? 256 : 0);
   u8 over = flags & 0xC0;

   x += dispx;
   y += dispy;

   if (x > 255)  { x = 255;  over |= 0x40; }
   if (x < -256) { x = -256; over |= 0x40; }
   if (y > 255)  { y = 255;  over |= 0x80; }
   if (y < -256) { y = -256; over |= 0x80; }

   mouse->mousebits[0] = over | (y < 0 ? 0x20 : 0) | (x < 0 ? 0x10 : 0) | (flags & 0x0F);
   mouse->mousebits[1] = (u8)x;
   mouse->mousebits[2] = (u8)y;
}

//////////////////////////////////////////////////////////////////////////////

void PerAxis1Value(PerAnalog_struct * analog, u32 val)
{
   analog->analogbits[2] = (u8)val;

   //handle wheel left/right standard pad presses depending on wheel position
   if (analog->perid == PERWHEEL)
   {
      int left_is_pressed = (analog->analogbits[0] & (1 << 6)) == 0;
      int right_is_pressed = (analog->analogbits[0] & (1 << 7)) == 0;

      if (val <= 0x67)
         analog->analogbits[0] &= 0xBF;//press left
      else if (left_is_pressed && val >= 0x6f)
         analog->analogbits[0] |= ~0xBF;//release left


      if (val >= 0x97)
         analog->analogbits[0] &= 0x7F;//press right
      else if(right_is_pressed && val <= 0x8f)
         analog->analogbits[0] |= ~0x7F;//release right
   }
   else if (analog->perid == PERMISSIONSTICK ||
      analog->perid == PERTWINSTICKS)
   {
      int left_is_pressed = (analog->analogbits[0] & (1 << 6)) == 0;
      int right_is_pressed = (analog->analogbits[0] & (1 << 7)) == 0;

      /* STTECH34 : gauche a 86 et moins, relachee a 107 ; droite a 170 et
         plus, relachee a 149. */
      if (val <= 0x56)
         analog->analogbits[0] &= 0xBF;//press left
      else if (left_is_pressed && val >= 0x6b)
         analog->analogbits[0] |= ~0xBF;//release left


      if (val >= 0xaa)
         analog->analogbits[0] &= 0x7F;//press right
      else if (right_is_pressed && val <= 0x95)
         analog->analogbits[0] |= ~0x7F;//release right
   }
}

//////////////////////////////////////////////////////////////////////////////

void PerAxis2Value(PerAnalog_struct * analog, u32 val)
{
   analog->analogbits[3] = (u8)val;

   if (analog->perid == PERMISSIONSTICK ||
      analog->perid == PERTWINSTICKS)
   {
      int up_is_pressed = (analog->analogbits[0] & (1 << 4)) == 0;
      int down_is_pressed = (analog->analogbits[0] & (1 << 5)) == 0;

      /* STTECH34 : memes seuils que gauche/droite (le seuil haut etait a
         65H au lieu de 86 = 56H). */
      if (val <= 0x56)
         analog->analogbits[0] &= 0xEF;//press up
      else if (up_is_pressed && val >= 0x6b)
         analog->analogbits[0] |= ~0xEF;//release up


      if (val >= 0xaa)
         analog->analogbits[0] &= 0xDF;//press down
      else if (down_is_pressed && val <= 0x95)
         analog->analogbits[0] |= ~0xDF;//release down
   }
}

//////////////////////////////////////////////////////////////////////////////

void PerAxis3Value(PerAnalog_struct * analog, u32 val)
{
   if (analog->perid != PERMISSIONSTICK)
      analog->analogbits[4] = (u8)val;
   else
      analog->analogbits[4] = (u8)(0xFF - (u8)val);//axis inverted on mission stick
}

//////////////////////////////////////////////////////////////////////////////

void PerAxis4Value(PerAnalog_struct * analog, u32 val)
{
   analog->analogbits[5] = (u8)val;
}

//////////////////////////////////////////////////////////////////////////////

//left stick L/R
void PerAxis5Value(PerAnalog_struct * analog, u32 val)
{
   analog->analogbits[6] = (u8)val;
}

//////////////////////////////////////////////////////////////////////////////

//left stick U/D
void PerAxis6Value(PerAnalog_struct * analog, u32 val)
{
      analog->analogbits[7] = (u8)val;
}

//////////////////////////////////////////////////////////////////////////////

//left stick throttle
void PerAxis7Value(PerAnalog_struct * analog, u32 val)
{
   if (analog->perid != PERTWINSTICKS)
      analog->analogbits[8] = (u8)val;
   else
      analog->analogbits[8] = (u8)(0xFF - (u8)val);//axis inverted on mission stick
}

//////////////////////////////////////////////////////////////////////////////

void PerGunTriggerPressed(PerGun_struct * gun)
{
   *(gun->gunbits) &= ~0x10;
}

//////////////////////////////////////////////////////////////////////////////

void PerGunTriggerReleased(PerGun_struct * gun)
{
   *(gun->gunbits) |= 0x10;
}

//////////////////////////////////////////////////////////////////////////////

void PerGunStartPressed(PerGun_struct * gun)
{
   *(gun->gunbits) &= ~0x20;
}

//////////////////////////////////////////////////////////////////////////////

void PerGunStartReleased(PerGun_struct * gun)
{
   *(gun->gunbits) |= 0x20;
}

//////////////////////////////////////////////////////////////////////////////

void PerGunMove(PerGun_struct * gun, s32 x, s32 y)
{
   if ((x < 0) || (x>_Ygl->rwidth) || (y<0) || (y>_Ygl->rheight)) {
		 *(gun->gunbits) |= 0x40;
	 } else {
		 *(gun->gunbits) &= ~0x40;
	 }

   *(gun->gunbits+1) = x >> 8;
   *(gun->gunbits+2) = x;
   *(gun->gunbits+3) = y >> 8;
   *(gun->gunbits+4) = y;
}

//////////////////////////////////////////////////////////////////////////////

void * PerAddPeripheral(PortData_struct *port, int perid)
{
   int pernum = port->data[0] & 0xF;
   int i;
   int peroffset=1;
   u8 size;
   int current = 1;
   void * controller;

   if (pernum == 0xF)
     return NULL;
   /* The Virtua Gun / Stunner works in SMPC direct mode only: it can't go
      on a multitap (implicit F1h -> 16h, or PerMultitapAdd()), and nothing
      else can be plugged next to it (port status A0h has no connector
      count, the peripheral added after it used to overwrite it). The old
      test only refused pernum == 1, so a gun added to a port that already
      had a multitap (pernum == 6) went into one of its connectors. */
   else if (perid == PERGUN && pernum != 0)
     return NULL;
   else if (port->data[0] == 0xA0)
     return NULL;

   // if only one peripheral is connected use 0xF0(unless Gun), otherwise use 0x00 or 0x10
   if (pernum == 0)
   {
      pernum = 1;

      if (perid != PERGUN)
         port->data[0] = 0xF1;
      else
         port->data[0] = 0xA0;
   }
   else
   {
      if (pernum == 1)
      {
         u8 tmp = peroffset;
         tmp += (port->data[peroffset] & 0xF) + 1;

         for(i = 0;i < 5;i++)
            port->data[tmp + i] = 0xFF;
      }
      pernum = 6;
      port->data[0] = 0x16;

      // figure out where we're at, then add peripheral id + 1
      current = 0;
      size = port->data[peroffset] & 0xF;
      while ((current < pernum) && (size != 0xF))
      {
         peroffset += size + 1;
         current++;
         size = port->data[peroffset] & 0xF;
      }

      if (current == pernum)
      {
         return NULL;
      }
      current++;
   }

   port->data[peroffset] = perid;
   peroffset++;

   // set peripheral data for peripheral to default values and adjust size
   // of port data
   switch (perid)
   {
      case PERPAD:
         port->data[peroffset] = 0xFF;
         port->data[peroffset+1] = 0xFF;
         port->size = peroffset+(perid&0xF);
         break;
      case PERWHEEL:
         port->data[peroffset] = 0xFF;
         port->data[peroffset+1] = 0xFF;
         port->data[peroffset+2] = 0x7F;
         port->size = peroffset+(perid&0xF);
         break;
      case PERMISSIONSTICK:
         port->data[peroffset] = 0xFF;
         port->data[peroffset + 1] = 0xFF;
         port->data[peroffset + 2] = 0x7F;
         port->data[peroffset + 3] = 0x7F;
         port->data[peroffset + 4] = 0x7F;
         port->size = peroffset + (perid & 0xF);
         break;
      case PERTWINSTICKS://also double mission sticks
         port->data[peroffset] = 0xFF;
         port->data[peroffset + 1] = 0xFF;
         //right stick
         port->data[peroffset + 2] = 0x7F;
         port->data[peroffset + 3] = 0x7F;
         port->data[peroffset + 4] = 0x7F;
         //left stick
         port->data[peroffset + 5] = 0x7F;
         port->data[peroffset + 6] = 0x7F;
         port->data[peroffset + 7] = 0x7F;
         port->data[peroffset + 8] = 0x7F; /* BZ : 9 octets (STTECH34) */
         port->size = peroffset + (perid & 0xF);
         break;
      case PER3DPAD:
         port->data[peroffset] = 0xFF;
         port->data[peroffset+1] = 0xFF;
         port->data[peroffset+2] = 0x7F;
         port->data[peroffset+3] = 0x7F;
         port->data[peroffset+4] = 0x7F;
         port->data[peroffset+5] = 0x7F;
         port->size = peroffset+(perid&0xF);
         break;
      case PERGUN:
         port->data[peroffset] = 0x7C;
         port->data[peroffset + 1] = 0xFF;
         port->data[peroffset + 2] = 0xFF;
         port->data[peroffset + 3] = 0xFF;
         port->data[peroffset + 4] = 0xFF;
         port->size = 1;
         break;
      case PERKEYBOARD:
         port->data[peroffset] = 0xFF;
         port->data[peroffset+1] = 0xF8;
         port->data[peroffset+2] = 0x06;
         port->data[peroffset+3] = 0x00;
         port->size = peroffset+(perid&0xF);
         break;
      case PERMOUSE:
         port->data[peroffset] = 0;
         port->data[peroffset + 1] = 0;
         port->data[peroffset + 2] = 0;
         port->size = peroffset+(perid&0xF);
         break;
      default: break;
   }

   if (perid != PERGUN)
   {
      u8 tmp = peroffset;
      tmp += (perid & 0xF);
      for(i = 0;i < (pernum - current);i++)
      {
         port->data[tmp + i] = 0xFF;
         port->size++;
      }
   }

   controller = (port->data + (peroffset - 1));
   switch (perid)
   {
      case PERPAD:
         PerUpdateConfig(perpadbaseconfig, sizeof(perpadbaseconfig)/sizeof(PerBaseConfig_struct), controller);
         break;
      case PERWHEEL:
      case PERMISSIONSTICK:
      case PER3DPAD:
      case PERTWINSTICKS:
         PerUpdateConfig(perpadbaseconfig, sizeof(perpadbaseconfig)/sizeof(PerBaseConfig_struct), controller);
         PerUpdateConfig(peranalogbaseconfig, sizeof(peranalogbaseconfig)/sizeof(PerBaseConfig_struct), controller);
         break;
      case PERGUN:
         PerUpdateConfig(pergunbaseconfig, sizeof(pergunbaseconfig)/sizeof(PerBaseConfig_struct), controller);
         break;
      case PERMOUSE:
         PerUpdateConfig(permousebaseconfig, sizeof(permousebaseconfig)/sizeof(PerBaseConfig_struct), controller);
         break;
   }
   return controller;
}

//////////////////////////////////////////////////////////////////////////////

int PerGetId(void * peripheral)
{
   u8 * id = (u8*)peripheral;
   return *id;
}

//////////////////////////////////////////////////////////////////////////////
// 6Player multitap (Sega 6Player HSS-0103 / Hudson SBom Multitap HC-736)
//
// Port status byte of the INTBACK peripheral data: upper nibble = multitap
// ID, lower nibble = number of connectors. F0h = nothing connected, F1h =
// one peripheral connected directly, 16h = 6Player (ID 1h, 6 connectors).
// Each connector then gives its peripheral ID (type / data size nibbles)
// and data, FFh for an empty connector. References: SMPC sample program
// manual ST-214-111594 (port status display: DIRECT (F1), MULTI-TERMINAL 6
// (16), ID FF = nothing connected), STTECH41 (port status = multitap ID
// upper nibble / connector count lower nibble), ST-162 4.3 (peripheral
// library: multitap 6P connectors, unconnected connectors).
//
// The SBom Multitap is Hudson's version of the 6Player and works with the
// same games (Sega Retro, HC-736): same status here.
//////////////////////////////////////////////////////////////////////////////

#define PER_MULTITAP_STATUS     0x16
#define PER_MULTITAP_CONNECTORS 6

int PerMultitapAdd(PortData_struct * port)
{
   int i;

   if (port == NULL || port->data[0] != 0xF0)
      return -1;

   port->data[0] = PER_MULTITAP_STATUS;
   for (i = 1; i <= PER_MULTITAP_CONNECTORS; i++)
      port->data[i] = 0xFF;
   port->size = 1 + PER_MULTITAP_CONNECTORS;
   return 0;
}

int PerMultitapConnected(PortData_struct * port)
{
   return (port != NULL) && (port->data[0] == PER_MULTITAP_STATUS);
}

//////////////////////////////////////////////////////////////////////////////
// Keyboard
//
// Data format, key codes and pad-compatible buttons: Saturn Technical
// Bulletin #45 "Saturn Keyboard Data Format Ver.1.00" (STTECH45):
//  - one Make or Break code per read, keys are sent one after the other
//    on a roll over, and the Make code is repeated while the last key
//    pressed is held ("Repeat function (on all keys)", a new key starts
//    a new repeat cycle);
//  - CapsLock/NumLock/ScrLock flags toggle on the Make of their key;
//  - pad buttons: arrows = D-pad, ESC = Start, Z/X/C = A/B/C,
//    A/S/D = X/Y/Z, Q/E = L/R. (The bulletin lists "Right: [ESC] key",
//    a typo for Start: the button table and Mednafen both use Start.)
//
// Not given by the bulletin, taken from Mednafen (ss/smpc_iodevice.c,
// IODevice_Keyboard), as allowed when the workspace docs are silent:
//  - repeat delay TS = 400 ms and repeat interval TR = 33.3 ms;
//  - the pad buttons and lock flags change only when the code of their
//    key is actually sent (not when the host key moves), and pressing a
//    direction releases the opposite one (Up/Down, Left/Right);
//  - Pause has no Break of its own: Make and Break are both queued when
//    the key goes down;
//  - a 16 entries code FIFO; when it is full, new codes wait.
// The "wraparound" (ghosting) wait of the real keyboard is not emulated.
//
// Threading: the host state (perkb_host_*) is only written by the port
// (PerKeyboardHostKey*), the rest only by the emulation (SMPC side).
//////////////////////////////////////////////////////////////////////////////

#define PERKB_MAX          12   /* 2 ports x 6 multi-tap slots */
#define PERKB_FIFO_SIZE    16
#define PERKB_EV_MAKE      0x0800
#define PERKB_EV_BREAK     0x0100
#define PERKB_EV_REPEAT    0x1000 /* internal: repeated Make, doesn't toggle the locks */
#define PERKB_CODE_PAUSE   0x82
#define PERKB_REPEAT_DELAY 400000 /* us */
#define PERKB_REPEAT_RATE  33333  /* us */

/* 3rd data */
#define PERKB_LOCK_SCROLL  0x10
#define PERKB_LOCK_NUM     0x20
#define PERKB_LOCK_CAPS    0x40
#define PERKB_MAKE         0x08
#define PERKB_BREAK        0x01
#define PERKB_DATA3_ONES   0x06

/* Pad-compatible buttons, as a 16 bit "pressed" mask laid out like the
   1st (high byte) and 2nd (low byte, bits 7-3) data bytes. */
#define PERKB_BTN_RIGHT 0x8000
#define PERKB_BTN_LEFT  0x4000
#define PERKB_BTN_DOWN  0x2000
#define PERKB_BTN_UP    0x1000
#define PERKB_BTN_START 0x0800
#define PERKB_BTN_A     0x0400
#define PERKB_BTN_C     0x0200
#define PERKB_BTN_B     0x0100
#define PERKB_BTN_R     0x0080
#define PERKB_BTN_X     0x0040
#define PERKB_BTN_Y     0x0020
#define PERKB_BTN_Z     0x0010
#define PERKB_BTN_L     0x0008

typedef struct
{
   PerKeyboard_struct * kb;
   u8 down[PERKB_NUM_CODES]; /* key state as already sent to the Saturn */
   u8 seq[PERKB_NUM_CODES];  /* last perkb_host_seq[] value taken into account */
   u16 fifo[PERKB_FIFO_SIZE];
   u8 fifo_rdp, fifo_wrp, fifo_cnt;
   int rep_code;             /* key being repeated, -1 = none */
   s32 rep_us;               /* time left before the next repeated Make */
   u32 last_frame;
   u16 buttons;              /* PERKB_BTN_* currently reported as pressed */
   u8 lock;                  /* PERKB_LOCK_* */
   u8 last_code;
   u8 model;                 /* PERKB_MODEL_* */
} PerKeyboardState;

static volatile u8 perkb_host_down[PERKB_NUM_CODES];
static volatile u8 perkb_host_seq[PERKB_NUM_CODES]; /* +1 on each host press */
static PerKeyboardState perkb[PERKB_MAX];
static int perkb_count = 0;

void PerKeyboardHostKeyDown(u8 code)
{
   if (code >= PERKB_NUM_CODES || perkb_host_down[code])
      return;
   perkb_host_down[code] = 1;
   perkb_host_seq[code]++;
}

void PerKeyboardHostKeyUp(u8 code)
{
   if (code >= PERKB_NUM_CODES)
      return;
   perkb_host_down[code] = 0;
}

void PerKeyboardHostReleaseAll(void)
{
   int i;
   for (i = 0; i < PERKB_NUM_CODES; i++)
      perkb_host_down[i] = 0;
}

int PerKeyboardIsConnected(void)
{
   return perkb_count > 0;
}

/* Keys a keyboard model physically has (see PERKB_MODEL_* in peripheral.h).
   Saturn Keyboard (JP): the STTECH45 table has no numeric keypad and no
   ISO "< >" key; its keypad codes come from Mednafen's US keyboard. NetLink
   (US, PS/2 adapter): every code except the two Japanese keys "Ro" (51h)
   and "Yen" (6Ah), which a US keyboard doesn't have. */
static int PerKeyboardModelHasKey(int model, int code)
{
   switch (model)
   {
      case PERKB_MODEL_SATURN_JP:
         switch (code)
         {
            case 0x19:                         /* keypad Enter */
            case 0x61:                         /* ISO "< >" */
            case 0x69: case 0x6B: case 0x6C:   /* keypad 1 4 7 */
            case 0x70: case 0x71: case 0x72:   /* keypad 0 . 2 */
            case 0x73: case 0x74: case 0x75:   /* keypad 5 6 8 */
            case 0x79: case 0x7A: case 0x7B:   /* keypad + 3 - */
            case 0x7C: case 0x7D:              /* keypad * 9 */
            case 0x80:                         /* keypad / */
               return 0;
            default:
               return 1;
         }
      case PERKB_MODEL_NETLINK_US:
         return (code != 0x51) && (code != 0x6A);
      default:
         return 1;
   }
}

static void PerKeyboardPush(PerKeyboardState * st, u16 ev)
{
   st->fifo[st->fifo_wrp] = ev;
   st->fifo_wrp = (st->fifo_wrp + 1) % PERKB_FIFO_SIZE;
   st->fifo_cnt++;
}

static void PerKeyboardMake(PerKeyboardState * st, int code)
{
   PerKeyboardPush(st, PERKB_EV_MAKE | code);
   st->down[code] = 1;
   st->rep_code = code;
   st->rep_us = PERKB_REPEAT_DELAY;
}

static void PerKeyboardBreak(PerKeyboardState * st, int code)
{
   PerKeyboardPush(st, PERKB_EV_BREAK | code);
   st->down[code] = 0;
   if (st->rep_code == code)
      st->rep_code = -1;
}

/* Turns the host key changes since the last call into Make/Break codes. */
static void PerKeyboardScan(PerKeyboardState * st)
{
   int code;
   s32 elapsed;
   u32 frames = yabsys.frame_count - st->last_frame;

   st->last_frame = yabsys.frame_count;
   if (frames > 60) frames = 60;
   elapsed = (s32)frames * (yabsys.IsPal ? 20000 : 16683);

   /* Repeat of the last key pressed, before the new changes: a key that
      goes down now restarts the cycle with the full TS delay. At most one
      repeated Make per read, and only when nothing else is waiting, so
      repeats never pile up in front of real key changes when the game
      reads the keyboard less often than TR. No repeat once the host key
      has gone up or down again: its Break / new Make comes next. */
   if (st->rep_code >= 0)
   {
      st->rep_us -= elapsed;
      if (st->rep_us <= 0)
      {
         if (st->fifo_cnt == 0 && perkb_host_down[st->rep_code] &&
             perkb_host_seq[st->rep_code] == st->seq[st->rep_code])
            PerKeyboardPush(st, PERKB_EV_MAKE | PERKB_EV_REPEAT | st->rep_code);
         st->rep_us += PERKB_REPEAT_RATE;
         if (st->rep_us <= 0)
            st->rep_us = PERKB_REPEAT_RATE;
      }
   }

   for (code = 0; code < PERKB_NUM_CODES; code++)
   {
      const u8 host_down = perkb_host_down[code];
      const u8 host_seq = perkb_host_seq[code];
      const int pressed = (host_seq != st->seq[code]); /* host press(es) not seen yet */
      int need;

      /* A key this keyboard model doesn't have is never sent. */
      if (!PerKeyboardModelHasKey(st->model, code))
      {
         st->seq[code] = host_seq;
         continue;
      }

      if (code == PERKB_CODE_PAUSE)
      {
         if (pressed)
         {
            if (st->fifo_cnt > PERKB_FIFO_SIZE - 2)
               break;
            PerKeyboardPush(st, PERKB_EV_MAKE | code);
            PerKeyboardPush(st, PERKB_EV_BREAK | code);
            st->seq[code] = host_seq;
         }
         continue;
      }

      /* Codes needed to bring the Saturn side up to date. A key pressed
         and released between two reads still gives a Make and a Break. */
      need = 0;
      if (st->down[code] && (pressed || !host_down)) need++;          /* Break */
      if ((!st->down[code] || pressed) && (pressed || host_down)) need++; /* Make */
      if (pressed && !host_down) need++;                               /* Break */
      if (need == 0)
         continue;
      if (st->fifo_cnt + need > PERKB_FIFO_SIZE)
         break; /* FIFO full: the remaining changes are sent later */

      if (st->down[code] && (pressed || !host_down))
         PerKeyboardBreak(st, code);
      if (!st->down[code] && (pressed || host_down))
         PerKeyboardMake(st, code);
      if (st->down[code] && !host_down)
         PerKeyboardBreak(st, code);
      st->seq[code] = host_seq;
   }

}

static u16 PerKeyboardButton(int code)
{
   switch (code)
   {
      case 0x8D: return PERKB_BTN_RIGHT; /* -> */
      case 0x86: return PERKB_BTN_LEFT;  /* <- */
      case 0x8A: return PERKB_BTN_DOWN;  /* down arrow */
      case 0x89: return PERKB_BTN_UP;    /* up arrow */
      case 0x76: return PERKB_BTN_START; /* Esc */
      case 0x1A: return PERKB_BTN_A;     /* Z */
      case 0x22: return PERKB_BTN_B;     /* X */
      case 0x21: return PERKB_BTN_C;     /* C */
      case 0x1C: return PERKB_BTN_X;     /* A */
      case 0x1B: return PERKB_BTN_Y;     /* S */
      case 0x23: return PERKB_BTN_Z;     /* D */
      case 0x15: return PERKB_BTN_L;     /* Q */
      case 0x24: return PERKB_BTN_R;     /* E */
      default: return 0;
   }
}

/* Sends the next code (if any) and refreshes the 4 data bytes. */
static void PerKeyboardOutput(PerKeyboardState * st)
{
   u8 mkbrk = 0;

   if (st->fifo_cnt)
   {
      const u16 ev = st->fifo[st->fifo_rdp];
      const int code = ev & 0xFF;
      const int make = (ev & PERKB_EV_MAKE) != 0;
      const u16 btn = PerKeyboardButton(code);

      st->fifo_rdp = (st->fifo_rdp + 1) % PERKB_FIFO_SIZE;
      st->fifo_cnt--;

      if (btn)
      {
         if (make)
         {
            st->buttons |= btn;
            if (btn == PERKB_BTN_UP)    st->buttons &= ~PERKB_BTN_DOWN;
            if (btn == PERKB_BTN_DOWN)  st->buttons &= ~PERKB_BTN_UP;
            if (btn == PERKB_BTN_LEFT)  st->buttons &= ~PERKB_BTN_RIGHT;
            if (btn == PERKB_BTN_RIGHT) st->buttons &= ~PERKB_BTN_LEFT;
         }
         else
            st->buttons &= ~btn;
      }

      if (make && !(ev & PERKB_EV_REPEAT))
      {
         if (code == 0x58) st->lock ^= PERKB_LOCK_CAPS;   /* CapsLock */
         if (code == 0x77) st->lock ^= PERKB_LOCK_NUM;    /* NumLock */
         if (code == 0x7E) st->lock ^= PERKB_LOCK_SCROLL; /* ScrLock */
      }

      mkbrk = make ? PERKB_MAKE : PERKB_BREAK;
      st->last_code = code;
   }

   st->kb->kbbits[0] = ~(st->buttons >> 8) & 0xFF;
   st->kb->kbbits[1] = (~st->buttons & 0xF8) | 0x00; /* KB TYPE 000 = Saturn keyboard */
   st->kb->kbbits[2] = st->lock | mkbrk | PERKB_DATA3_ONES;
   st->kb->kbbits[3] = st->last_code;
}

static void PerJoycardRefresh(PortData_struct * port);

static void PerKeyboardRefresh(PortData_struct * port)
{
   int i;

   for (i = 0; i < perkb_count; i++)
   {
      PerKeyboardState * st = &perkb[i];
      const u8 * p = (const u8 *)st->kb;

      if (p < port->data || p >= port->data + sizeof(port->data))
         continue;

      PerKeyboardScan(st);
      PerKeyboardOutput(st);
   }
}

/* Called by the SMPC right before it copies the port data for an INTBACK.
   During a movie the port data must stay what DoMovie() recorded / read
   back: the keyboard codes and the Joycard outputs are then produced once
   per frame by PerMovieRecordUpdate() (recording) or come from the movie
   (playback). Before, the keyboard bytes read back from a movie were
   overwritten here by the live keyboard state at every INTBACK, so a movie
   recorded with the keyboard desynchronised on playback. */
void PerKeyboardUpdate(PortData_struct * port)
{
   if (MovieIsDeterministic())
      return;
   PerKeyboardRefresh(port);
   PerJoycardRefresh(port);
}

//////////////////////////////////////////////////////////////////////////////
// Hudson SBom Joycard (HC-735), see peripheral.h.
//
// The pad itself is a standard PERPAD in the port data. The bindings don't
// write its bits directly: they set the "held" / "turbo" / switch state
// below, and PerJoycardOutput() makes the pad bits from it and from the
// emulated time (frames x frame length, like the keyboard repeat), so the
// result is the same whatever the host timing and is reproducible in a
// movie. Recomputed once per frame (PerInputFrameUpdate) and at each
// INTBACK (PerKeyboardUpdate), the latter so that a key pressed during the
// frame isn't delayed by a frame.
//////////////////////////////////////////////////////////////////////////////

#define PERJC_MAX            12      /* 2 ports x 6 multitap connectors */
#define PERJC_SLOW_HELD      0x01
#define PERJC_HU_HELD        0x02
#define PERJC_HU_PERIOD_US   66667   /* Start 15 times per second */
#define PERJC_SLOW_PERIOD_US 133333  /* 7.5 times per second (assumption) */

struct PerJoycard_s
{
   PerPad_struct * pad;
   volatile u16 held;   /* PERKB_BTN_* layout, buttons held normally */
   volatile u16 turbo;  /* buttons held through their turbo binding */
   volatile u8 slow;    /* PERJC_SLOW_HELD / PERJC_HU_HELD */
};

static PerJoycard_struct perjc[PERJC_MAX];
static int perjc_count = 0;
static u32 perjc_turbo_period_us = 1000000 / 15;

void PerJoycardSetTurboRate(int presses_per_second)
{
   if (presses_per_second < 1) presses_per_second = 1;
   if (presses_per_second > 30) presses_per_second = 30;
   perjc_turbo_period_us = 1000000 / (u32)presses_per_second;
}

#define DEFINE_JOYCARD_INPUT(func, field, mask) \
static void func##Pressed(PerJoycard_struct * jc) { jc->field |= (mask); } \
static void func##Released(PerJoycard_struct * jc) { jc->field &= (u16)~(mask); }

DEFINE_JOYCARD_INPUT(PerJoycardUp, held, PERKB_BTN_UP)
DEFINE_JOYCARD_INPUT(PerJoycardRight, held, PERKB_BTN_RIGHT)
DEFINE_JOYCARD_INPUT(PerJoycardDown, held, PERKB_BTN_DOWN)
DEFINE_JOYCARD_INPUT(PerJoycardLeft, held, PERKB_BTN_LEFT)
DEFINE_JOYCARD_INPUT(PerJoycardR, held, PERKB_BTN_R)
DEFINE_JOYCARD_INPUT(PerJoycardL, held, PERKB_BTN_L)
DEFINE_JOYCARD_INPUT(PerJoycardStart, held, PERKB_BTN_START)
DEFINE_JOYCARD_INPUT(PerJoycardA, held, PERKB_BTN_A)
DEFINE_JOYCARD_INPUT(PerJoycardB, held, PERKB_BTN_B)
DEFINE_JOYCARD_INPUT(PerJoycardC, held, PERKB_BTN_C)
DEFINE_JOYCARD_INPUT(PerJoycardX, held, PERKB_BTN_X)
DEFINE_JOYCARD_INPUT(PerJoycardY, held, PERKB_BTN_Y)
DEFINE_JOYCARD_INPUT(PerJoycardZ, held, PERKB_BTN_Z)
DEFINE_JOYCARD_INPUT(PerJoycardTurboA, turbo, PERKB_BTN_A)
DEFINE_JOYCARD_INPUT(PerJoycardTurboB, turbo, PERKB_BTN_B)
DEFINE_JOYCARD_INPUT(PerJoycardTurboC, turbo, PERKB_BTN_C)
DEFINE_JOYCARD_INPUT(PerJoycardTurboX, turbo, PERKB_BTN_X)
DEFINE_JOYCARD_INPUT(PerJoycardTurboY, turbo, PERKB_BTN_Y)
DEFINE_JOYCARD_INPUT(PerJoycardTurboZ, turbo, PERKB_BTN_Z)
DEFINE_JOYCARD_INPUT(PerJoycardTurboL, turbo, PERKB_BTN_L)
DEFINE_JOYCARD_INPUT(PerJoycardTurboR, turbo, PERKB_BTN_R)

static void PerJoycardSlowPressed(PerJoycard_struct * jc) { jc->slow |= PERJC_SLOW_HELD; }
static void PerJoycardSlowReleased(PerJoycard_struct * jc) { jc->slow &= (u8)~PERJC_SLOW_HELD; }
static void PerJoycardHuPressed(PerJoycard_struct * jc) { jc->slow |= PERJC_HU_HELD; }
static void PerJoycardHuReleased(PerJoycard_struct * jc) { jc->slow &= (u8)~PERJC_HU_HELD; }

#undef DEFINE_JOYCARD_INPUT

static PerBaseConfig_struct perjoycardbaseconfig[] = {
   { PERPAD_UP, PERCB(PerJoycardUpPressed), PERCB(PerJoycardUpReleased), NULL, NULL },
   { PERPAD_RIGHT, PERCB(PerJoycardRightPressed), PERCB(PerJoycardRightReleased), NULL, NULL },
   { PERPAD_DOWN, PERCB(PerJoycardDownPressed), PERCB(PerJoycardDownReleased), NULL, NULL },
   { PERPAD_LEFT, PERCB(PerJoycardLeftPressed), PERCB(PerJoycardLeftReleased), NULL, NULL },
   { PERPAD_RIGHT_TRIGGER, PERCB(PerJoycardRPressed), PERCB(PerJoycardRReleased), NULL, NULL },
   { PERPAD_LEFT_TRIGGER, PERCB(PerJoycardLPressed), PERCB(PerJoycardLReleased), NULL, NULL },
   { PERPAD_START, PERCB(PerJoycardStartPressed), PERCB(PerJoycardStartReleased), NULL, NULL },
   { PERPAD_A, PERCB(PerJoycardAPressed), PERCB(PerJoycardAReleased), NULL, NULL },
   { PERPAD_B, PERCB(PerJoycardBPressed), PERCB(PerJoycardBReleased), NULL, NULL },
   { PERPAD_C, PERCB(PerJoycardCPressed), PERCB(PerJoycardCReleased), NULL, NULL },
   { PERPAD_X, PERCB(PerJoycardXPressed), PERCB(PerJoycardXReleased), NULL, NULL },
   { PERPAD_Y, PERCB(PerJoycardYPressed), PERCB(PerJoycardYReleased), NULL, NULL },
   { PERPAD_Z, PERCB(PerJoycardZPressed), PERCB(PerJoycardZReleased), NULL, NULL },
   { PERJOYCARD_TURBO_A, PERCB(PerJoycardTurboAPressed), PERCB(PerJoycardTurboAReleased), NULL, NULL },
   { PERJOYCARD_TURBO_B, PERCB(PerJoycardTurboBPressed), PERCB(PerJoycardTurboBReleased), NULL, NULL },
   { PERJOYCARD_TURBO_C, PERCB(PerJoycardTurboCPressed), PERCB(PerJoycardTurboCReleased), NULL, NULL },
   { PERJOYCARD_TURBO_X, PERCB(PerJoycardTurboXPressed), PERCB(PerJoycardTurboXReleased), NULL, NULL },
   { PERJOYCARD_TURBO_Y, PERCB(PerJoycardTurboYPressed), PERCB(PerJoycardTurboYReleased), NULL, NULL },
   { PERJOYCARD_TURBO_Z, PERCB(PerJoycardTurboZPressed), PERCB(PerJoycardTurboZReleased), NULL, NULL },
   { PERJOYCARD_TURBO_L, PERCB(PerJoycardTurboLPressed), PERCB(PerJoycardTurboLReleased), NULL, NULL },
   { PERJOYCARD_TURBO_R, PERCB(PerJoycardTurboRPressed), PERCB(PerJoycardTurboRReleased), NULL, NULL },
   { PERJOYCARD_SLOW, PERCB(PerJoycardSlowPressed), PERCB(PerJoycardSlowReleased), NULL, NULL },
   { PERJOYCARD_HU, PERCB(PerJoycardHuPressed), PERCB(PerJoycardHuReleased), NULL, NULL },
};

/* Emulated time at the start of the current frame, in microseconds. */
static u64 PerEmulatedTimeUs(void)
{
   return (u64)yabsys.frame_count * (u64)(yabsys.IsPal ? 20000 : 16683);
}

/* Free running square wave: 1 during the first half of each period. */
static int PerSquareWave(u64 t_us, u32 period_us)
{
   return (t_us % period_us) < (period_us / 2);
}

static void PerJoycardOutput(PerJoycard_struct * jc, u64 t_us)
{
   u16 pressed = jc->held;
   const u16 turbo = jc->turbo;
   const u8 slow = jc->slow;

   if (turbo && PerSquareWave(t_us, perjc_turbo_period_us))
      pressed |= turbo;

   if (slow & PERJC_HU_HELD)
   {
      if (PerSquareWave(t_us, PERJC_HU_PERIOD_US))
         pressed |= PERKB_BTN_START;
   }
   else if (slow & PERJC_SLOW_HELD)
   {
      if (PerSquareWave(t_us, PERJC_SLOW_PERIOD_US))
         pressed |= PERKB_BTN_START;
   }

   /* Standard pad data, 0 = pressed; bits 2-0 of the 2nd byte stay 1. */
   jc->pad->padbits[0] = (u8)(~(pressed >> 8) & 0xFF);
   jc->pad->padbits[1] = (u8)((~pressed & 0xF8) | 0x07);
}

/* Refreshes the Joycards connected to @p port, or all of them (NULL). */
static void PerJoycardRefresh(PortData_struct * port)
{
   const u64 t_us = PerEmulatedTimeUs();
   int i;

   for (i = 0; i < perjc_count; i++)
   {
      const u8 * p = (const u8 *)perjc[i].pad;
      if (port != NULL && (p < port->data || p >= port->data + sizeof(port->data)))
         continue;
      PerJoycardOutput(&perjc[i], t_us);
   }
}

void FzLevelMusicFrame(void);            /* commfzone.c */
void FzSkipAttractFrame(int start);      /* commfzone.c */

void PerInputFrameUpdate(void)
{
   PerJoycardRefresh(NULL);
   if (yabsys.stvInputType == YATTERMNP) YatterSatFrame();
   if (yabsys.isSTV && yabsys.stvInputType == FANZONEM)
   {
      FzSkipAttractFrame(!(IOPORT[PORT_C] & 0x10));   /* Start 1, active low */
      FzLevelMusicFrame();
   }
}

void PerMovieRecordUpdate(void)
{
   PerJoycardRefresh(NULL);
   PerKeyboardRefresh(&PORTDATA1);
   PerKeyboardRefresh(&PORTDATA2);
}

PerJoycard_struct * PerJoycardAdd(PortData_struct * port)
{
   PerJoycard_struct * jc;
   PerPad_struct * pad;

   if (perjc_count >= PERJC_MAX)
      return NULL;

   /* Plain pad in the port data. PerAddPeripheral() also registers the
      PERPAD bindings on the pad itself; they are never given a key (the
      port binds the Joycard ids to the Joycard below), so they stay idle. */
   pad = (PerPad_struct *) PerAddPeripheral(port, PERPAD);
   if (pad == NULL)
      return NULL;

   jc = &perjc[perjc_count++];
   memset(jc, 0, sizeof(*jc));
   jc->pad = pad;
   PerUpdateConfig(perjoycardbaseconfig, sizeof(perjoycardbaseconfig) / sizeof(PerBaseConfig_struct), jc);
   return jc;
}

//////////////////////////////////////////////////////////////////////////////

void PerFlush(PortData_struct * port)
{
   /* The mouse movement counters restart after each read of the port, for
      every mouse of the port: port->data is the port status, then for each
      connector the peripheral ID and its data (FFh alone when empty). Only
      a mouse in first position used to be flushed, so a mouse on connector
      2 to 6 of a multitap accumulated its movements for ever. */
   int count = port->data[0] & 0x0F;
   int offset = 1;
   int i;

   if ((port->data[0] & 0xF0) != 0x10 && (port->data[0] & 0xF0) != 0xF0)
      return; /* light gun (A0h): no connector */

   for (i = 0; i < count && offset < (int)sizeof(port->data) - 4; i++)
   {
      u8 perid = port->data[offset];
      if (perid == 0xFF)
      {
         offset++;
         continue;
      }
      if (perid == PERMOUSE)
      {
         PerMouse_struct * mouse = (PerMouse_struct *) (port->data + offset);

         mouse->mousebits[0] &= 0x0F;
         mouse->mousebits[1] = 0;
         mouse->mousebits[2] = 0;
      }
      offset += 1 + (perid & 0x0F);
   }
}

//////////////////////////////////////////////////////////////////////////////

void PerKeyDown(u32 key)
{
	unsigned int i = 0;

	while(i < perkeyconfigsize)
	{
		if (key == perkeyconfig[i].key)
		{
			if (perkeyconfig[i].base->Press) perkeyconfig[i].base->Press(perkeyconfig[i].controller);
		}
		i++;
	}
}

//////////////////////////////////////////////////////////////////////////////

void PerKeyUp(u32 key)
{
	unsigned int i = 0;

	while(i < perkeyconfigsize)
	{
		if (key == perkeyconfig[i].key)
		{
			if (perkeyconfig[i].base->Release) perkeyconfig[i].base->Release(perkeyconfig[i].controller);
		}
		i++;
	}
}

//////////////////////////////////////////////////////////////////////////////

void PerSetKey(u32 key, u8 name, void * controller)
{
	unsigned int i = 0;
	while(i < perkeyconfigsize)
	{
		if ((name == perkeyconfig[i].base->name) && (controller == perkeyconfig[i].controller))
		{
			perkeyconfig[i].key = key;
		}
		i++;
	}
}

//////////////////////////////////////////////////////////////////////////////

void PerAxisValue(u32 key, u8 val)
{
   unsigned int i = 0;

   while(i < perkeyconfigsize)
   {
      if (key == perkeyconfig[i].key)
      {
         if (perkeyconfig[i].base->SetAxisValue)
            perkeyconfig[i].base->SetAxisValue(perkeyconfig[i].controller, val);
      }
      i++;
   }
}

//////////////////////////////////////////////////////////////////////////////

void PerAxisMove(u32 key, s32 dispx, s32 dispy)
{
   unsigned int i = 0;

   while(i < perkeyconfigsize)
   {
      if (key == perkeyconfig[i].key)
      {
         if (perkeyconfig[i].base->MoveAxis)
            perkeyconfig[i].base->MoveAxis(perkeyconfig[i].controller, dispx, dispy);
      }
      i++;
   }
}

//////////////////////////////////////////////////////////////////////////////

/* Reset of the IOGA (315-5649) registers, with the machine
   (YabauseResetNoLoad()), not with the host controllers. MAME:
   315_5649.cpp device_reset() (m_port_config = 0xff, m_mode = 0) and
   stv.cpp machine_reset() (m_mux_data = 0). PORT-D (m_system_output, coin
   counters and lockouts) keeps its value as before. The PORT-G counter
   baseline is re-latched on the current counts, like a write of PORT-G
   with bit 7 clear. */
void PerIogaReset(void)
{
   int i;
   m_port_direction = 0xFF;
   m_ioga_mode = 0;
   m_ioga_portg = 0;
   m_adc_channel = 0;
   per_coin_press[0] = per_coin_press[1] = 0;
   per_coin_down[0] = per_coin_down[1] = 0;
   per_coin_frame = 0;
   m_rod_pos[0] = m_rod_center[0]; m_rod_pos[1] = m_rod_center[1];
   m_rod_frame = 0xFFFFFFFF;
   m_sfish_rod = SFISH_ROD_CENTER;
   for (i = 0; i < 8; i++)
      m_adc_set[i] = 0;
   for (i = 0; i < IOGA_PORT_COUNT; i++)
      m_ioga_port_latch[i] = 0xFF;
   mj_mux_data = 0;
   for (i = 0; i < 4; i++)
      IOPORT_COUNTER_BASE[i] = IOPORT_COUNTER[i];
   IogaSerialReset();
}

void PerPortReset(void)
{
  int i;
        PORTDATA1.data[0] = 0xF0;
        PORTDATA1.size = 1;
        PORTDATA2.data[0] = 0xF0;
        PORTDATA2.size = 1;

        for (i=0; i<ioPortMAX; i++)
          IOPORT[i] = 0xFF; //IOPORT are in pull up mode.
        for (i=0; i<256; i++)
          IOkeys[i] = NULL;

        /* Hopper sensor line idles low (0), unlike the general pull-up
           default above, so force it back down for games that have one.
           PORT-A bit 0 (Button 2 / "hopper ?") and PORT-B bit 1 (door
           switch) are likewise active-high/idle-low on these boards. */
        hopper_motor = 0;
        hopper_status = 0;
        hopper_stopping = 0;
        hopper_frame_count = 0;
        hopper_test_override = 0;
        if (PerHopperEnabled()) {
          IOPORT[HOPPER_SENSOR_PORT] &= ~HOPPER_SENSOR_MASK;
          IOPORT[PORT_A] &= ~0x01;
          IOPORT[PORT_B] &= ~0x02;
        }

        IOPORT_COUNTER[0] = IOPORT_COUNTER[1] = IOPORT_COUNTER[2] = IOPORT_COUNTER[3] = 0;
        IOPORT_COUNTER_BASE[0] = IOPORT_COUNTER_BASE[1] = IOPORT_COUNTER_BASE[2] = IOPORT_COUNTER_BASE[3] = 0;
        per_coin_lockout[0] = per_coin_lockout[1] = 0;
        trackball_up = trackball_down = trackball_left = trackball_right = 0;

        /* Mahjong Panel rows are pull-up too, and no row is selected until
           the game writes PORT-E for the first time. */
        for (i=0; i<10; i++)
          MJPORT[i] = 0xFF;
        /* The IOGA registers the game programs (PORT_DIRECTION, output
           latches, mahjong row select, RS-422 receive side) are not touched
           here any more: PerPortReset() also runs when the controllers are
           reconfigured during a game (YabauseThread::reloadControllers()),
           which cleared them behind the game's back. They are reset with
           the machine, by PerIogaReset() from YabauseResetNoLoad(). */

        /* Keyboards are plugged in again by the port (PerKeyboardAdd). The
           host key state is kept: keys still held are sent again as Make. */
        perkb_count = 0;
        /* Joycards too (PerJoycardAdd). */
        perjc_count = 0;

	perkeyconfigsize = 0;
        if (perkeyconfig)
           free(perkeyconfig);
	perkeyconfig = NULL;
}

//////////////////////////////////////////////////////////////////////////////

void PerUpdateConfig(PerBaseConfig_struct * baseconfig, int nelems, void * controller)
{
   u32 oldsize = perkeyconfigsize;
   u32 i, j;

   perkeyconfigsize += nelems;

	 PerConfig_struct *new_data = (PerConfig_struct*)realloc(perkeyconfig, perkeyconfigsize * sizeof(PerConfig_struct));
 	if (new_data == NULL)
 	{
		YuiMsg("Peripheral realloc Error\n");
 	} else {
     perkeyconfig = new_data;
 	}

   j = 0;
   for(i = oldsize;i < perkeyconfigsize;i++)
   {
      perkeyconfig[i].base = baseconfig + j;
      perkeyconfig[i].controller = controller;
			perkeyconfig[i].key = -1;
      j++;
   }
}

//////////////////////////////////////////////////////////////////////////////

PerPad_struct * PerPadAdd(PortData_struct * port)
{
   return (PerPad_struct *) PerAddPeripheral(port, PERPAD);
}

//////////////////////////////////////////////////////////////////////////////

PerMouse_struct * PerMouseAdd(PortData_struct * port)
{
   return (PerMouse_struct *) PerAddPeripheral(port, PERMOUSE);
}

//////////////////////////////////////////////////////////////////////////////

PerAnalog_struct * PerWheelAdd(PortData_struct * port)
{
   return (PerAnalog_struct *) PerAddPeripheral(port, PERWHEEL);
}

//////////////////////////////////////////////////////////////////////////////

PerAnalog_struct * PerMissionStickAdd(PortData_struct * port)
{
   return (PerAnalog_struct *) PerAddPeripheral(port, PERMISSIONSTICK);
}

//////////////////////////////////////////////////////////////////////////////

PerAnalog_struct * Per3DPadAdd(PortData_struct * port)
{
   return (PerAnalog_struct *) PerAddPeripheral(port, PER3DPAD);
}

//////////////////////////////////////////////////////////////////////////////

PerAnalog_struct * PerTwinSticksAdd(PortData_struct * port)
{
   return (PerAnalog_struct *) PerAddPeripheral(port, PERTWINSTICKS);
}

//////////////////////////////////////////////////////////////////////////////

PerGun_struct * PerGunAdd(PortData_struct * port)
{
   return (PerGun_struct *) PerAddPeripheral(port, PERGUN);
}

//////////////////////////////////////////////////////////////////////////////

PerKeyboard_struct * PerKeyboardAdd(PortData_struct * port)
{
   return PerKeyboardAddModel(port, PERKB_MODEL_ANY);
}

PerKeyboard_struct * PerKeyboardAddModel(PortData_struct * port, int model)
{
   PerKeyboard_struct * kb;
   PerKeyboardState * st;
   int i;

   if (perkb_count >= PERKB_MAX)
      return NULL;

   kb = (PerKeyboard_struct *) PerAddPeripheral(port, PERKEYBOARD);
   if (kb == NULL)
      return NULL;

   st = &perkb[perkb_count++];
   memset(st, 0, sizeof(*st));
   st->kb = kb;
   st->model = (u8)model;
   st->rep_code = -1;
   st->last_frame = yabsys.frame_count;
   /* Keys already held when the keyboard is plugged in are sent as Make
      on the first read (down[] = 0, host_down = 1), not twice. */
   for (i = 0; i < PERKB_NUM_CODES; i++)
      st->seq[i] = perkb_host_seq[i];

   return kb;
}

PerCab_struct * PerCabAdd(PortData_struct * port)
{
  PerUpdateConfig(percabinetbaseconfig, sizeof(percabinetbaseconfig)/sizeof(PerBaseConfig_struct), IOPORT);
  return IOPORT;
}

//////////////////////////////////////////////////////////////////////////////
// Dummy Interface
//////////////////////////////////////////////////////////////////////////////

int PERDummyInit(void);
void PERDummyDeInit(void);
int PERDummyHandleEvents(void);

u32 PERDummyScan(u32 flags);
void PERDummyFlush(void);
void PERDummyKeyName(u32 key, char * name, int size);

PerInterface_struct PERDummy = {
PERCORE_DUMMY,
"Dummy Input Interface",
PERDummyInit,
PERDummyDeInit,
PERDummyHandleEvents,
PERDummyScan,
0,
PERDummyFlush,
PERDummyKeyName
};

//////////////////////////////////////////////////////////////////////////////

int PERDummyInit(void) {

   return 0;
}

//////////////////////////////////////////////////////////////////////////////

void PERDummyDeInit(void) {
}

//////////////////////////////////////////////////////////////////////////////

int PERDummyHandleEvents(void) {

   return 0;
}

//////////////////////////////////////////////////////////////////////////////

u32 PERDummyScan(u32 flags) {
   // Scan and return next action based on flags value
   // See PERSF_* in peripheral.h for full list of flags.
   // If no specified flags are supported return 0

   return 0;
}

//////////////////////////////////////////////////////////////////////////////

void PERDummyFlush(void) {
}

//////////////////////////////////////////////////////////////////////////////

void PERDummyKeyName(UNUSED u32 key, char * name, UNUSED int size) {
	*name = 0;
}

u32 PerTakeCoinPresses(int index) {
   u32 n;
   if (index != 0 && index != 1) return 0;
   /* the coin checker sensor (PORT-A) must have been seen first: the game
      shows ERROR 310 (NO COIN CHACKER IN) for a coin pulse with no sensor */
   if ((u32)yabsys.frame_count - per_coin_frame < PER_COIN_PULSE_DELAY)
      return 0;
   n = per_coin_press[index];
   per_coin_press[index] = 0;
   return n;
}

u32 PerGetCoinCounter(int index) {
   return (index == 0 || index == 1) ? per_coin_counter[index] : 0;
}

int PerGetCoinLockout(int index) {
   return (index == 0 || index == 1) ? per_coin_lockout[index] : 0;
}

void PerSetCoinCounters(u32 coin1, u32 coin2) {
   per_coin_counter[0] = coin1;
   per_coin_counter[1] = coin2;
}

/*
   ST-V I/O gate array save state (CART chunk, ST-V block - see
   CartSaveState() in cs0.c). Saved: what the game wrote (PORT-D outputs,
   PORT-G/mode registers, PORT_DIRECTION, mahjong row select), the PORT-G
   counters with their reset baseline, the coin lockouts and the hopper
   simulation. Not saved: the host inputs (IOPORT[], MJPORT[], trackball
   and hopper test keys follow the controls being held), and the coin
   counters, which stand for the cabinet's electromechanical meters
   (bookkeeping kept in <romset>.coins): loading an older state must not
   wind them back.
*/
/* Version 2 adds the RS-422 receive side (2 x FIFO + RXDn register) after
   the version 1 fields; version 3 then adds the PORT-A..G output latches.
   Older blocks still load, with empty FIFOs and latches at 0xff. */
#define PER_IOGA_STATE_VERSION 3
#define PER_IOGA_STATE_LATCH_SIZE IOGA_PORT_COUNT
#define PER_IOGA_STATE_SIZE (4 + 4 + 4*2*2 + 1 + 1 + 4 + 2 + 2)
#define PER_IOGA_STATE_SERIAL_SIZE (IOGA_SERIAL_CHANNELS * (2 + 2 + 1 + IOGA_SERIAL_FIFO_SIZE))

void PerIogaSaveState(void ** stream) {
   u32 version = PER_IOGA_STATE_VERSION;
   s32 frames = hopper_frame_count;
   u8 regs[4];
   u8 hopper[3];

   regs[0] = m_system_output;
   regs[1] = m_ioga_mode;
   regs[2] = m_ioga_portg;
   regs[3] = m_port_direction;
   hopper[0] = hopper_motor;
   hopper[1] = hopper_status;
   hopper[2] = hopper_stopping;

   MemStateWrite(&version, 4, 1, stream);
   MemStateWrite(regs, 1, 4, stream);
   MemStateWrite(IOPORT_COUNTER, 2, 4, stream);
   MemStateWrite(IOPORT_COUNTER_BASE, 2, 4, stream);
   MemStateWrite(&mj_mux_data, 1, 1, stream);
   MemStateWrite(hopper, 1, 1, stream);           /* motor */
   MemStateWrite(&frames, 4, 1, stream);
   MemStateWrite(&hopper[1], 1, 2, stream);       /* status, stopping */
   MemStateWrite(per_coin_lockout, 1, 2, stream);
   {
      int ch;
      for (ch = 0; ch < IOGA_SERIAL_CHANNELS; ch++) {
         MemStateWrite(&ioga_serial_rx[ch].head, 2, 1, stream);
         MemStateWrite(&ioga_serial_rx[ch].count, 2, 1, stream);
         MemStateWrite(&ioga_serial_rx[ch].last, 1, 1, stream);
         MemStateWrite(ioga_serial_rx[ch].buf, 1, IOGA_SERIAL_FIFO_SIZE, stream);
      }
   }
   MemStateWrite(m_ioga_port_latch, 1, IOGA_PORT_COUNT, stream);
}

int PerIogaLoadState(const void * stream, int size) {
   u32 version;
   s32 frames;
   u8 regs[4];
   u8 motor;
   u8 hopper[2];

   if (size < PER_IOGA_STATE_SIZE)
      return -1;
   MemStateRead(&version, 4, 1, stream);
   if (version < 1 || version > PER_IOGA_STATE_VERSION)
      return -1;
   if (version >= 2 && size < PER_IOGA_STATE_SIZE + PER_IOGA_STATE_SERIAL_SIZE)
      return -1;
   if (version >= 3 && size < PER_IOGA_STATE_SIZE + PER_IOGA_STATE_SERIAL_SIZE + PER_IOGA_STATE_LATCH_SIZE)
      return -1;

   MemStateRead(regs, 1, 4, stream);
   MemStateRead(IOPORT_COUNTER, 2, 4, stream);
   MemStateRead(IOPORT_COUNTER_BASE, 2, 4, stream);
   MemStateRead(&mj_mux_data, 1, 1, stream);
   MemStateRead(&motor, 1, 1, stream);
   MemStateRead(&frames, 4, 1, stream);
   MemStateRead(hopper, 1, 2, stream);
   MemStateRead(per_coin_lockout, 1, 2, stream);

   IogaSerialReset();
   if (version >= 2) {
      int ch;
      for (ch = 0; ch < IOGA_SERIAL_CHANNELS; ch++) {
         IogaSerialRx_struct *rx = &ioga_serial_rx[ch];
         MemStateRead(&rx->head, 2, 1, stream);
         MemStateRead(&rx->count, 2, 1, stream);
         MemStateRead(&rx->last, 1, 1, stream);
         MemStateRead(rx->buf, 1, IOGA_SERIAL_FIFO_SIZE, stream);
         if (rx->head >= IOGA_SERIAL_FIFO_SIZE || rx->count > IOGA_SERIAL_FIFO_SIZE)
            rx->head = rx->count = 0; /* corrupt block: start empty */
      }
   }
   {
      int i;
      for (i = 0; i < IOGA_PORT_COUNT; i++)
         m_ioga_port_latch[i] = 0xFF;
   }
   if (version >= 3)
      MemStateRead(m_ioga_port_latch, 1, IOGA_PORT_COUNT, stream);

   m_system_output = regs[0];
   m_ioga_mode = regs[1];
   m_ioga_portg = regs[2];
   m_port_direction = regs[3];
   per_coin_lockout[0] = per_coin_lockout[0] ? 1 : 0;
   per_coin_lockout[1] = per_coin_lockout[1] ? 1 : 0;

   hopper_motor = motor ? 1 : 0;
   hopper_stopping = hopper[1] ? 1 : 0;
   hopper_frame_count = (frames >= 0) ? frames : 0;
   /* The sensor is a bit of the PORT-A input byte: put the line back in
      the state that was saved, not only the flag. */
   if (PerHopperEnabled())
      PerHopperSetSensor(hopper[0] ? 1 : 0);
   else
      hopper_status = 0;
   return 0;
}
