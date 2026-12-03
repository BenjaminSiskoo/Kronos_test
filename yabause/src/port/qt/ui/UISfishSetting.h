/*	Copyright 2005 Guillaume Duhamel
	Copyright 2005-2008 Theo Berkau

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
#ifndef UISFISHSETTING_H
#define UISFISHSETTING_H

#include "ui_UISfishSetting.h"
#include "UIControllerSetting.h"
#include "QtYabause.h"

#include <QMap>

class QTimer;

// Key-binding dialog for Sport Fishing 2 (sfish2/sfish2j): JAMMA controls plus
// the fishing rod (PERJAMMA_ROD_* / PERJAMMA_REEL_*, see PerSfishExec() in
// peripheral.c).
class UISfishSetting : public UIControllerSetting, public Ui::UISfishSetting
{
	Q_OBJECT

public:
	UISfishSetting( PerInterface_struct* core, uint port, uint pad, uint perType, QWidget* parent = 0 );
	virtual ~UISfishSetting();
};

#endif // UISFISHSETTING_H
