#include "UISfishSetting.h"
#include "UIPortManager.h"
#include "../Settings.h"
#include "stv.h"

#include <QKeyEvent>
#include <QTimer>

UISfishSetting::UISfishSetting( PerInterface_struct* core, uint port, uint pad, uint perType, QWidget* parent )
	: UIControllerSetting( core, port, pad, perType, parent )
{
	setupUi( this );
	setInfos(lInfos);

	mButtons[ tbRodUp ] = PERJAMMA_ROD_UP;
	mButtons[ tbRodDown ] = PERJAMMA_ROD_DOWN;
	mButtons[ tbReelForward ] = PERJAMMA_REEL_FORWARD;
	mButtons[ tbReelBackward ] = PERJAMMA_REEL_BACKWARD;
	mButtons[ tbCoin1 ] = PERJAMMA_COIN1;
	mButtons[ tbStart1 ] = PERJAMMA_START1;
	mButtons[ tbService ] = PERJAMMA_SERVICE;
	mButtons[ tbTest ] = PERJAMMA_TEST;
	mButtons[ tbUp ] = PERPAD_UP;
	mButtons[ tbDown ] = PERPAD_DOWN;
	mButtons[ tbLeft ] = PERPAD_LEFT;
	mButtons[ tbRight ] = PERPAD_RIGHT;
	mButtons[ tbA ] = PERPAD_A;
	mButtons[ tbB ] = PERPAD_B;
	mButtons[ tbC ] = PERPAD_C;

	mNames[ PERJAMMA_ROD_UP ] = QtYabause::translate( "Rod Up" );
	mNames[ PERJAMMA_ROD_DOWN ] = QtYabause::translate( "Rod Down" );
	mNames[ PERJAMMA_REEL_FORWARD ] = QtYabause::translate( "Reel Forward" );
	mNames[ PERJAMMA_REEL_BACKWARD ] = QtYabause::translate( "Reel Backward" );
	mNames[ PERJAMMA_COIN1 ] = "Coin1";
	mNames[ PERJAMMA_START1 ] = "Start1";
	mNames[ PERJAMMA_SERVICE ] = "Service";
	mNames[ PERJAMMA_TEST ] = "Test";
	mNames[ PERPAD_UP ] = QtYabause::translate( "Up" );
	mNames[ PERPAD_DOWN ] = QtYabause::translate( "Down" );
	mNames[ PERPAD_LEFT ] = QtYabause::translate( "Left" );
	mNames[ PERPAD_RIGHT ] = QtYabause::translate( "Right" );
	mNames[ PERPAD_A ] = "1";
	mNames[ PERPAD_B ] = "2";
	mNames[ PERPAD_C ] = "3";

	mScanMasks[ PERJAMMA_ROD_UP ] = PERSF_KEY | PERSF_BUTTON | PERSF_HAT;
	mScanMasks[ PERJAMMA_ROD_DOWN ] = PERSF_KEY | PERSF_BUTTON | PERSF_HAT;
	mScanMasks[ PERJAMMA_REEL_FORWARD ] = PERSF_KEY | PERSF_BUTTON | PERSF_HAT;
	mScanMasks[ PERJAMMA_REEL_BACKWARD ] = PERSF_KEY | PERSF_BUTTON | PERSF_HAT;
	mScanMasks[ PERJAMMA_COIN1 ] = PERSF_KEY | PERSF_BUTTON | PERSF_HAT;
	mScanMasks[ PERJAMMA_START1 ] = PERSF_KEY | PERSF_BUTTON | PERSF_HAT;
	mScanMasks[ PERJAMMA_SERVICE ] = PERSF_KEY | PERSF_BUTTON | PERSF_HAT;
	mScanMasks[ PERJAMMA_TEST ] = PERSF_KEY | PERSF_BUTTON | PERSF_HAT;
	mScanMasks[ PERPAD_UP ] = PERSF_KEY | PERSF_BUTTON | PERSF_HAT;
	mScanMasks[ PERPAD_DOWN ] = PERSF_KEY | PERSF_BUTTON | PERSF_HAT;
	mScanMasks[ PERPAD_LEFT ] = PERSF_KEY | PERSF_BUTTON | PERSF_HAT;
	mScanMasks[ PERPAD_RIGHT ] = PERSF_KEY | PERSF_BUTTON | PERSF_HAT;
	mScanMasks[ PERPAD_A ] = PERSF_KEY | PERSF_BUTTON | PERSF_HAT;
	mScanMasks[ PERPAD_B ] = PERSF_KEY | PERSF_BUTTON | PERSF_HAT;
	mScanMasks[ PERPAD_C ] = PERSF_KEY | PERSF_BUTTON | PERSF_HAT;

	loadPadSettings();

	foreach ( QToolButton* tb, findChildren<QToolButton*>() )
	{
		connect( tb, SIGNAL( clicked() ), this, SLOT( tbButton_clicked() ) );
	}

	connect( mTimer, SIGNAL( timeout() ), this, SLOT( timer_timeout() ) );

	QtYabause::retranslateWidget( this );
}

UISfishSetting::~UISfishSetting()
{
}
