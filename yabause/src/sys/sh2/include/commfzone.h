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

/*! \file commfzone.h
    \brief Coin / medal I/O sub-board of Fantasy Zone (fanzonem) on the SH-2
    SCI, as a CommPortDevice (sci.h). See commfzone.c.
*/

#ifndef COMMFZONE_H
#define COMMFZONE_H

#include "sci.h"

#ifdef __cplusplus
extern "C" {
#endif

/** The sub-board. Plug it with FzoneEnable(1). */
CommPortDevice * FzoneGetDevice(void);

/** Plugs (1) or unplugs (0) the sub-board on the communication connector. */
void FzoneEnable(int on);

#ifdef __cplusplus
}
#endif

#endif
