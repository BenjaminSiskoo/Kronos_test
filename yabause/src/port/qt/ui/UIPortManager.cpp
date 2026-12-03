/*	Copyright 2008 Filipe Azevedo <pasnox@gmail.com>
	Copyright 2013 Theo Berkau <cwx@cyberwarriorx.com>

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
#include "UIPortManager.h"
#include "UIPadSetting.h"
#include "UISTVSetting.h"
#include "UIPatocarSetting.h"
#include "UISfishSetting.h"
#include "UIMahjongSetting.h"
#include "UI3DControlPadSetting.h"
#include "UIWheelSetting.h"
#include "UIMissionStickSetting.h"
#include "UIDoubleMissionStickSetting.h"
#include "UIGunSetting.h"
#include "UIMouseSetting.h"
#include "UIButtonListSetting.h"
#include "../CommonDialogs.h"
#include "../Settings.h"
#include "stv.h"

#include <QCheckBox>
#include <QDebug>

/*
key = (peripheralid << 16) | buttonid;
peripheralid = (key >> 16);
buttonid = key & 0xFFFF;
*/

const QString UIPortManager::mSettingsKey = "Input/Port/%1/Id/%2/Controller/%3/Key/%4";
const QString UIPortManager::mSettingsType = "Input/Port/%1/Id/%2/Type";
const QString UIPortManager::mSettingsHopperUI = "Input/Port/%1/Id/%2/HopperCabinetUI";
const QString UIPortManager::mSettingsMahjongUI = "Input/Port/%1/Id/%2/MahjongPanelUI";
const QString UIPortManager::mSettingsSfishUI = "Input/Port/%1/Id/%2/SportFishingUI";

UIPortManager::UIPortManager( QWidget* parent )
	: QGroupBox( parent )
{
	mPort = -1;
	mCore = 0;
	setupUi( this );

	/* 6Player multitap (Sega HSS-0103 / Hudson SBom Multitap): the port
	   reports a multitap even with a single controller plugged in, which is
	   what multiplayer games test (see PerMultitapAdd()). Without it, a
	   multitap is still assumed as soon as 2 controllers are configured. */
	mMultitap = new QCheckBox( QtYabause::translate( "6Player multitap connected" ), this );
	mMultitap->setToolTip( QtYabause::translate( "Sega 6Player or Hudson SBom Multitap in this port: slots 1-6 are its connectors. Not compatible with the gun." ) );
	verticalLayout->insertWidget( 0, mMultitap );
	connect( mMultitap, SIGNAL( toggled( bool ) ), this, SLOT( cbMultitap_toggled( bool ) ) );

	foreach ( QComboBox* cb, findChildren<QComboBox*>( QRegExp( "cbTypeController*", Qt::CaseInsensitive, QRegExp::Wildcard ) ) )
	{
		cb->addItem( QtYabause::translate( "None" ), 0 );
		cb->addItem( QtYabause::translate( "Pad" ), PERPAD );
		cb->addItem( QtYabause::translate( "Twin Stick (Virtual-On)" ), PERPAD_TWINSTICK ); // standard pad, STN-50 stick layout
		cb->addItem( QtYabause::translate( "SBom Joycard (turbo)" ), PERPAD_JOYCARD ); // standard pad + turbo / SLOW / Hu switches
		cb->addItem( QtYabause::translate( "3D Control Pad" ), PER3DPAD );
		cb->addItem(QtYabause::translate("Mission Stick"), PERMISSIONSTICK);
		cb->addItem(QtYabause::translate("Double Mission Stick"), PERTWINSTICKS);
		cb->addItem( QtYabause::translate( "Gun" ), PERGUN );
		cb->addItem( QtYabause::translate( "Saturn Keyboard (JP)" ), PERKEYBOARD ); // no bindings: the whole host keyboard, by key position
		cb->addItem( QtYabause::translate( "NetLink Keyboard (US)" ), PERKEYBOARD_NETLINK ); // same, US/PS/2 key set
		cb->addItem( QtYabause::translate( "Mouse" ), PERMOUSE );
		cb->addItem( QtYabause::translate( "ST-V Cabinet" ), PERCABINET );
		cb->addItem( QtYabause::translate( "Hopper Cabinet" ), PERCABINET_HOPPER ); // same peripheral as ST-V Cabinet, opens patocar/skychal/supgoal/techbowl/micrombc's dedicated dialog directly
		cb->addItem( QtYabause::translate( "Sport Fishing 2 (rod)" ), PERCABINET_SFISH ); // same peripheral as ST-V Cabinet, opens sfish2/sfish2j's dedicated dialog (rod + reel) directly
		cb->addItem( QtYabause::translate( "Mahjong Panel" ), PERCABINET_MAHJONG ); // same peripheral as ST-V Cabinet, opens kiwames/vmahjong/myfairld's dedicated dialog directly
		cb->addItem( QtYabause::translate( "Wheel" ), PERWHEEL );
		connect( cb, SIGNAL( currentIndexChanged( int ) ), this, SLOT( cbTypeController_currentIndexChanged( int ) ) );
	}

	foreach ( QToolButton* tb, findChildren<QToolButton*>( QRegExp( "tbSetJoystick*", Qt::CaseInsensitive, QRegExp::Wildcard ) ) )
	{
		connect( tb, SIGNAL( clicked() ), this, SLOT( tbSetJoystick_clicked() ) );
	}

	foreach ( QToolButton* tb, findChildren<QToolButton*>( QRegExp( "tbClearJoystick*", Qt::CaseInsensitive, QRegExp::Wildcard ) ) )
	{
		connect( tb, SIGNAL( clicked() ), this, SLOT( tbClearJoystick_clicked() ) );
	}

	foreach ( QToolButton* tb, findChildren<QToolButton*>( QRegExp( "tbRemoveJoystick*", Qt::CaseInsensitive, QRegExp::Wildcard ) ) )
	{
		connect( tb, SIGNAL( clicked() ), this, SLOT( tbRemoveJoystick_clicked() ) );
	}
}

UIPortManager::~UIPortManager()
{
}

void UIPortManager::setPort( uint port )
{
	mPort = port;
}

void UIPortManager::setCore( PerInterface_struct* core )
{
	Q_ASSERT( core );
	mCore = core;
}

void UIPortManager::loadSettings()
{
	// reset gui
	foreach ( QComboBox* cb, findChildren<QComboBox*>( QRegExp( "cbTypeController*", Qt::CaseInsensitive, QRegExp::Wildcard ) ) )
	{
		bool blocked = cb->blockSignals( true );
		cb->setCurrentIndex( 0 );
		cb->blockSignals( blocked );
	}

	foreach ( QToolButton* tb, findChildren<QToolButton*>( QRegExp( "tbSetJoystick*", Qt::CaseInsensitive, QRegExp::Wildcard ) ) )
	{
		tb->setEnabled( false );
	}

	foreach ( QToolButton* tb, findChildren<QToolButton*>( QRegExp( "tbClearJoystick*", Qt::CaseInsensitive, QRegExp::Wildcard ) ) )
	{
		tb->setEnabled( false );
	}

	foreach ( QToolButton* tb, findChildren<QToolButton*>( QRegExp( "tbRemoveJoystick*", Qt::CaseInsensitive, QRegExp::Wildcard ) ) )
	{
		tb->setEnabled( false );
	}

	// load settings
	Settings* settings = QtYabause::settings();

	{
		bool blocked = mMultitap->blockSignals( true );
		mMultitap->setChecked( settings->value( QString( SETTINGS_PORT_MULTITAP ).arg( mPort ), false ).toBool() );
		mMultitap->blockSignals( blocked );
	}

	settings->beginGroup( QString( "Input/Port/%1/Id" ).arg( mPort ) );
	QStringList ids = settings->childGroups();
	settings->endGroup();

	if (ids.isEmpty() && mPort == 1)
	{
		QComboBox* cb = findChild<QComboBox*>( QString( "cbTypeController1" ) );
		cb->setCurrentIndex(1);
	}

	ids.sort();
	foreach ( const QString& id, ids )
	{
		uint type = settings->value( QString( mSettingsType ).arg( mPort ).arg( id ) ).toUInt();
		// mSettingsType always holds the real PERCABINET value (see
		// cbTypeController_currentIndexChanged) - mSettingsHopperUI/
		// mSettingsMahjongUI are what tell us whether "Hopper Cabinet" or
		// "Mahjong Panel" was the one picked.
		if ( type == PERCABINET && settings->value( QString( mSettingsHopperUI ).arg( mPort ).arg( id ), false ).toBool() )
			type = PERCABINET_HOPPER;
		else if ( type == PERCABINET && settings->value( QString( mSettingsMahjongUI ).arg( mPort ).arg( id ), false ).toBool() )
			type = PERCABINET_MAHJONG;
		else if ( type == PERCABINET && settings->value( QString( mSettingsSfishUI ).arg( mPort ).arg( id ), false ).toBool() )
			type = PERCABINET_SFISH;
		QComboBox* cb = findChild<QComboBox*>( QString( "cbTypeController%1" ).arg( id ) );
		if ( cb )
			cb->setCurrentIndex( cb->findData( type ) );
	}
}

void UIPortManager::cbMultitap_toggled( bool checked )
{
	QtYabause::settings()->setValue( QString( SETTINGS_PORT_MULTITAP ).arg( mPort ), checked );
}

void UIPortManager::cbTypeController_currentIndexChanged( int id )
{
	QObject* frame = sender()->parent();
	QList<QToolButton*> buttons = frame->findChildren<QToolButton*>();
	uint type = qobject_cast<QComboBox*>( sender() )->itemData( id ).toInt();
	uint controllerId = frame->objectName().remove( "fController" ).toUInt();

	switch ( type )
	{
		case PERPAD:
		case PERPAD_TWINSTICK:
		case PERPAD_JOYCARD:
      case PERMISSIONSTICK:
      case PERTWINSTICKS:
		case PERWHEEL:
		case PER3DPAD:
		case PERMOUSE:
		case PERCABINET:
		case PERCABINET_HOPPER:
		case PERCABINET_MAHJONG:
		case PERCABINET_SFISH:
			buttons.at( 0 )->setEnabled( true );
			buttons.at( 1 )->setEnabled( true );
			buttons.at( 2 )->setEnabled( true );
			break;
		case PERGUN:
			buttons.at( 0 )->setEnabled( true );
			buttons.at( 1 )->setEnabled( true );
			buttons.at( 2 )->setEnabled( true );
			break;
		case PERKEYBOARD:
		case PERKEYBOARD_NETLINK:
			buttons.at( 0 )->setEnabled( false );
			buttons.at( 1 )->setEnabled( false );
			buttons.at( 2 )->setEnabled( true );
			break;
		default:
			buttons.at( 0 )->setEnabled( false );
			buttons.at( 1 )->setEnabled( false );
			buttons.at( 2 )->setEnabled( false );
			break;
	}

	Settings* settings = QtYabause::settings();
	// PERCABINET_HOPPER/PERCABINET_MAHJONG are UI-only sugar for "same
	// cabinet peripheral, open a different dialog". YabauseThread.cpp reads
	// this Type value directly with a switch() over real peripheral.h
	// constants at emulation start, so always persist the real PERCABINET
	// there; the dropdown choice itself is remembered separately via
	// mSettingsHopperUI/mSettingsMahjongUI.
	const bool isHopperUI = ( type == PERCABINET_HOPPER );
	const bool isMahjongUI = ( type == PERCABINET_MAHJONG );
	const bool isSfishUI = ( type == PERCABINET_SFISH );
	settings->setValue( QString( mSettingsType ).arg( mPort ).arg( controllerId ), ( isHopperUI || isMahjongUI || isSfishUI ) ? (uint)PERCABINET : type );
	settings->setValue( QString( mSettingsHopperUI ).arg( mPort ).arg( controllerId ), isHopperUI );
	settings->setValue( QString( mSettingsMahjongUI ).arg( mPort ).arg( controllerId ), isMahjongUI );
	settings->setValue( QString( mSettingsSfishUI ).arg( mPort ).arg( controllerId ), isSfishUI );
}

void UIPortManager::tbSetJoystick_clicked()
{
	uint controllerId = sender()->objectName().remove( "tbSetJoystick" ).toUInt();
	QComboBox* cb = findChild<QComboBox*>( QString( "cbTypeController%1" ).arg( controllerId ) );
	uint type = cb->itemData(cb->currentIndex()).toUInt();
	switch (type)
	{
		case PERPAD:
		{
			QMap<uint, PerPad_struct*>& padsbits = *QtYabause::portPadsBits( mPort );

			PerPad_struct* padBits = padsbits[ controllerId ];

			if ( !padBits )
			{
				padBits = PerPadAdd( mPort == 1 ? &PORTDATA1 : &PORTDATA2 );

				if ( !padBits )
				{
					CommonDialogs::warning( QtYabause::translate( "Can't plug in the new controller, cancelling." ) );
					return;
				}

				padsbits[ controllerId ] = padBits;
			}

			UIPadSetting ups( mCore, mPort, controllerId, type, this );
			ups.exec();
			break;
		}
		case PERPAD_TWINSTICK:
		{
			// Bindings only: the pad is plugged in by reloadControllers().
			UIButtonListSetting dlg( mCore, mPort, controllerId, type,
				QtYabause::translate( "Twin Stick (HSS-0151)" ), UIButtonListSetting::twinStickEntries(), this );
			dlg.exec();
			break;
		}
		case PERPAD_JOYCARD:
		{
			UIButtonListSetting dlg( mCore, mPort, controllerId, type,
				QtYabause::translate( "SBom Joycard (HC-735)" ), UIButtonListSetting::joycardEntries(), this );
			dlg.exec();
			break;
		}
		case PERCABINET:
		case PERCABINET_HOPPER:
		case PERCABINET_MAHJONG:
		case PERCABINET_SFISH:
		{
			QMap<uint, PerCab_struct*>& padsbits = *QtYabause::portIOBits( );

			PerCab_struct* padBits = padsbits[ controllerId ];

                        if ( !padBits )
			{
				padBits = PerCabAdd(NULL);

				if ( !padBits )
				{
					CommonDialogs::warning( QtYabause::translate( "Can't plug in the new controller, cancelling." ) );
					return;
				}

				padsbits[ controllerId ] = padBits;
			}

			// Key bindings are stored/looked up under the real PERCABINET
			// value (see cbTypeController_currentIndexChanged and
			// YabauseThread.cpp), never under the PERCABINET_HOPPER /
			// PERCABINET_MAHJONG sentinels - so always hand the dialogs
			// the real type.
			if ( type == PERCABINET_MAHJONG || yabsys.stvInputType == STVMP || yabsys.stvInputType == VMAHJONG || yabsys.stvInputType == MYFAIRLD )
			{
				// "Mahjong Panel" was picked explicitly, or a Mahjong
				// Panel game (kiwames/vmahjong/myfairld) is loaded: it has
				// a completely different, much larger control panel (A-N
				// tiles, Kan/Pon/Chi/Reach/Ron...) than the generic
				// STV/STV6B JAMMA layout, so it gets its own dialog.
				UIMahjongSetting ums( mCore, mPort, controllerId, PERCABINET, this );
				ums.exec();
			}
			else if ( type == PERCABINET_HOPPER || yabsys.stvInputType == PATOCAR || yabsys.stvInputType == MICROMBC )
			{
				// "Hopper Cabinet" was picked explicitly, or a hopper game
				// (patocar/skychal/supgoal/techbowl/micrombc) is loaded:
				// they have a completely different control panel (hopper
				// motor, medal slot, power/door switches...) from the
				// generic STV/STV6B JAMMA layout, so they get their own
				// dialog rather than the generic ST-V Cabinet one.
				UIPatocarSetting ups( mCore, mPort, controllerId, PERCABINET, this );
				ups.exec();
			}
			else if ( type == PERCABINET_SFISH || yabsys.stvInputType == SFISH2 )
			{
				// sfish2/sfish2j (Sport Fishing 2): JAMMA controls plus the
				// fishing rod (angle + reel handle), see UISfishSetting.
				UISfishSetting uss( mCore, mPort, controllerId, PERCABINET, this );
				uss.exec();
			}
			else
			{
				UISTVSetting ups( mCore, mPort, controllerId, PERCABINET, this );
				ups.exec();
			}
			break;
		}
      case PERWHEEL:
      {
         QMap<uint, PerAnalog_struct*>& analogbits = *QtYabause::portAnalogBits(mPort);

         PerAnalog_struct* analogBits = analogbits[controllerId];

         if (!analogBits)
         {
            analogBits = PerWheelAdd(mPort == 1 ? &PORTDATA1 : &PORTDATA2);

            if (!analogBits)
            {
               CommonDialogs::warning(QtYabause::translate("Can't plug in the new controller, cancelling."));
               return;
            }

            analogbits[controllerId] = analogBits;
         }

         UIWheelSetting uas(mCore, mPort, controllerId, type, this);
         uas.exec();
         break;
      }
      case PERMISSIONSTICK:
      {
         QMap<uint, PerAnalog_struct*>& analogbits = *QtYabause::portAnalogBits(mPort);

         PerAnalog_struct* analogBits = analogbits[controllerId];

         if (!analogBits)
         {
            analogBits = PerMissionStickAdd(mPort == 1 ? &PORTDATA1 : &PORTDATA2);

            if (!analogBits)
            {
               CommonDialogs::warning(QtYabause::translate("Can't plug in the new controller, cancelling."));
               return;
            }

            analogbits[controllerId] = analogBits;
         }

         UIMissionStickSetting uas(mCore, mPort, controllerId, type, this);
         uas.exec();
         break;
      }
      case PERTWINSTICKS:
      {
         QMap<uint, PerAnalog_struct*>& analogbits = *QtYabause::portAnalogBits(mPort);

         PerAnalog_struct* analogBits = analogbits[controllerId];

         if (!analogBits)
         {
            analogBits = PerTwinSticksAdd(mPort == 1 ? &PORTDATA1 : &PORTDATA2);

            if (!analogBits)
            {
               CommonDialogs::warning(QtYabause::translate("Can't plug in the new controller, cancelling."));
               return;
            }

            analogbits[controllerId] = analogBits;
         }

         UIDoubleMissionStickSetting uas(mCore, mPort, controllerId, type, this);
         uas.exec();
         break;
      }
		case PER3DPAD:
		{
			QMap<uint, PerAnalog_struct*>& analogbits = *QtYabause::portAnalogBits( mPort );

			PerAnalog_struct* analogBits = analogbits[ controllerId ];

			if ( !analogBits )
			{
				analogBits = Per3DPadAdd( mPort == 1 ? &PORTDATA1 : &PORTDATA2 );

				if ( !analogBits )
				{
					CommonDialogs::warning( QtYabause::translate( "Can't plug in the new controller, cancelling." ) );
					return;
				}

				analogbits[ controllerId ] = analogBits;
			}

			UI3DControlPadSetting uas( mCore, mPort, controllerId, type, this );
			uas.exec();
			break;
		}
		case PERGUN:
		{
			QMap<uint, PerGun_struct*>& gunbits = *QtYabause::portGunBits( mPort );

			PerGun_struct* gunBits = gunbits[ controllerId ];

			if ( !gunBits )
			{
				gunBits = PerGunAdd( mPort == 1 ? &PORTDATA1 : &PORTDATA2 );

				if ( !gunBits )
				{
					CommonDialogs::warning( QtYabause::translate( "Can't plug in the new controller, cancelling." ) );
					return;
				}

				gunbits[ controllerId ] = gunBits;
			}

			UIGunSetting ums( mCore, mPort, controllerId, type, this );
			ums.exec();
			break;
		}
		case PERMOUSE:
		{
			QMap<uint, PerMouse_struct*>& mousebits = *QtYabause::portMouseBits( mPort );

			PerMouse_struct* mouseBits = mousebits[ controllerId ];

			if ( !mouseBits )
			{
				mouseBits = PerMouseAdd( mPort == 1 ? &PORTDATA1 : &PORTDATA2 );

				if ( !mouseBits )
				{
					CommonDialogs::warning( QtYabause::translate( "Can't plug in the new controller, cancelling." ) );
					return;
				}

				mousebits[ controllerId ] = mouseBits;
			}

			UIMouseSetting ums( mCore, mPort, controllerId, type, this );
			ums.exec();
			break;
		}
		default: break;
	}
}

void UIPortManager::tbClearJoystick_clicked()
{
	uint controllerId = sender()->objectName().remove( "tbClearJoystick" ).toUInt();
	const QString group = QString( "Input/Port/%1/Id/%2" ).arg( mPort ).arg( controllerId );
	Settings* settings = QtYabause::settings();
	uint type = settings->value( QString( mSettingsType ).arg( mPort ).arg( controllerId ), 0 ).toUInt();
	// HopperCabinetUI / MahjongPanelUI live in the same group: keep them,
	// or the dropdown falls back from "Hopper Cabinet" / "Mahjong Panel"
	// to "ST-V Cabinet" on the next loadSettings().
	const bool isHopperUI = settings->value( QString( mSettingsHopperUI ).arg( mPort ).arg( controllerId ), false ).toBool();
	const bool isMahjongUI = settings->value( QString( mSettingsMahjongUI ).arg( mPort ).arg( controllerId ), false ).toBool();
	const bool isSfishUI = settings->value( QString( mSettingsSfishUI ).arg( mPort ).arg( controllerId ), false ).toBool();

	settings->remove( group );

	if ( type > 0 )
	{
		settings->setValue( QString( mSettingsType ).arg( mPort ).arg( controllerId ), type );
		settings->setValue( QString( mSettingsHopperUI ).arg( mPort ).arg( controllerId ), isHopperUI );
		settings->setValue( QString( mSettingsMahjongUI ).arg( mPort ).arg( controllerId ), isMahjongUI );
		settings->setValue( QString( mSettingsSfishUI ).arg( mPort ).arg( controllerId ), isSfishUI );
	}
}

void UIPortManager::tbRemoveJoystick_clicked()
{
	uint controllerId = sender()->objectName().remove( "tbRemoveJoystick" ).toUInt();
	QComboBox* cb = findChild<QComboBox*>( QString( "cbTypeController%1" ).arg( controllerId ) );
	cb->setCurrentIndex(0);
}
