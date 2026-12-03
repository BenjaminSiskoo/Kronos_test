/*  Copyright 2026 Kronos team

    This file is part of Kronos.

    Kronos is free software; you can redistribute it and/or modify
    it under the terms of the GNU General Public License as published by
    the Free Software Foundation; either version 2 of the License, or
    (at your option) any later version.

    Kronos is distributed in the hope that it will be useful,
    but WITHOUT ANY WARRANTY; without even the implied warranty of
    MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the
    GNU General Public License for more details.

    You should have received a copy of the GNU General Public License
    along with Kronos; if not, write to the Free Software
    Foundation, Inc., 51 Franklin Street, Fifth Floor, Boston, MA 02110-1301  USA
*/

/*! \file commsatyatter.h
    \brief Satellite station of Yatterman Plus (yattrmnp, ST-V) on the
    RS-422 / SCI link, as a CommPortDevice (sci.h).

    The game (master SH-2 SCI) polls its satellites with frames
    F0 b1 b2 b3 b4 b5 b6 b7 sum F1 and waits for F0 b1..b8 F2 (b8 = sum of
    b1..b7 & 7F). This device answers every poll and adds the events a
    station sends: coin, start, player seated + mission parameters, main
    start, and the "mission done" acknowledgement.

    Plugged by the ST-V loader when the romset input type is YATTERMNP
    (stv.c). The host keys call YatterSatCoin() / YatterSatStart()
    (peripheral.c, COIN1 / START1).
*/

#ifndef COMMSATYATTER_H
#define COMMSATYATTER_H

#include "sci.h"

#ifdef __cplusplus
extern "C" {
#endif

/** The satellite. Plug it with SCISetCommPortDevice(YatterSatGetDevice()). */
CommPortDevice * YatterSatGetDevice(void);

/** Host COIN1 key: one coin, sent at the next poll (b1 = 11 then b1 = 12). */
void YatterSatCoin(void);

/** Host START1 key: start event (b1 = 07) once the coin has been taken
    into account; the "player seated + mission" event follows. */
void YatterSatStart(void);

/** 1 if the running game is Yatterman Plus (yattrmnp), recognised from its code in Work RAM-H. */
int YatterSatIsGame(void);

/** Once per frame (called by the input code): handles a pending FMV skip request. */
void YatterSatFrame(void);

/** Skip the FMV (mode 7) of Yatterman Plus: Qt action F8 (UIYabause.cpp). Ignored if the running game is not yattrmnp. */
void YatterSkipFmvRequest(void);

#ifdef __cplusplus
}
#endif

#endif
