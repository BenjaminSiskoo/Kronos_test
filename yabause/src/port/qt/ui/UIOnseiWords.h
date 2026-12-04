/*	Copyright 2026 Kronos team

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

/*! \file UIOnseiWords.h
	\brief Word list of the voice recognition board of Magical Zunou Power
	(ctrl/src/onsei.c): shown while the game listens, the clicked word is
	the one the player "says".
*/

#ifndef UIONSEIWORDS_H
#define UIONSEIWORDS_H

class QWidget;

namespace UIOnseiWords
{
	/** Watches the board and shows the list over @p window when the game
	    listens. Costs nothing for the other games. */
	void install( QWidget * window );
}

#endif
