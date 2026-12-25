/*  Copyright 2005 Guillaume Duhamel
	Copyright 2005-2006, 2013 Theo Berkau
	Copyright 2008 Filipe Azevedo <pasnox@gmail.com>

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
#include <QFile>
#include "UISettings.h"
#include "UIYabause.h"
#include "../Settings.h"
#include "../CommonDialogs.h"
#include "ygl.h"
#include "ogl_userfx.h"
#include "stv.h"
/* after ygl.h: YabauseGL.h pulls Qt's gl.h, which must not come before glew.h */
#include "../YabauseGL.h"
#include "UIPortManager.h"
#include "../CameraCapture.h"

#include <QDir>
#include <QDirIterator>
#include <QCoreApplication>
#include <QDoubleSpinBox>
#include <QLabel>
#include <QMap>
#include <QTimer>
#include <QList>
#include <QDesktopWidget>
#include <QImageWriter>
#include <QStorageInfo>
#include <QToolTip>
#include <QListWidget>
#include <QTabBar>
#include <QTabWidget>

#include "VolatileSettings.h"

extern "C" {
extern M68K_struct* M68KCoreList[];
extern SH2Interface_struct* SH2CoreList[];
extern PerInterface_struct* PERCoreList[];
extern CDInterface* CDCoreList[];
extern SoundInterface_struct* SNDCoreList[];
extern VideoInterface_struct* VIDCoreList[];
extern OSD_struct* OSDCoreList[];
}

struct Item
{
	Item( const QString& i, const QString& n, bool e=true, bool s=true, bool z=false, bool p=false)
	{ id = i; Name = n; enableFlag = e; saveFlag = s; ipFlag = z; pathFlag = p;}

	QString id;
	QString Name;
	bool enableFlag;
	bool saveFlag;
	bool ipFlag;
        bool pathFlag;
};

typedef QList<Item> Items;

const Items mSysLanguageID = Items()
	<< Item( "0", "English" )
	<< Item( "1", "Deutsch" )
	<< Item( "2", "French" )
	<< Item( "3", "Spanish" )
	<< Item( "4", "Italian" )
	<< Item( "5", "Japanese" );

const Items mRegions = Items()
  << Item( "E", "Europe (PAL)" )
	<< Item( "U", "North America (NTSC)" )
	<< Item( "J" , "Japan (NTSC)" )
	<< Item( "T", "Asia (NTSC)" );

/* Saturn console region: letters of the area symbols (Disc Format Standards
   Specification Sheet ST-040-R4, table 4.3). "Auto" takes the first area
   symbol of the disc. */
const Items mConsoleRegions = Items()
	<< Item( "Auto", "Auto (first region of the disc)" )
	<< Item( "J", "Japan (NTSC)" )
	<< Item( "T", "Asia (NTSC)" )
	<< Item( "U", "North America (NTSC)" )
	<< Item( "B", "Central/South America (NTSC)" )
	<< Item( "K", "Korea (NTSC)" )
	<< Item( "A", "Asia (PAL)" )
	<< Item( "E", "Europe (PAL)" )
	<< Item( "L", "Central/South America (PAL)" );

const Items mCartridgeTypes = Items()
	<< Item( "0", "None", false, false )
	<< Item( "1", "Pro Action Replay", true, false)
	<< Item( "2", "4 Mbit Backup Ram", true, true )
	<< Item( "3", "8 Mbit Backup Ram", true, true )
	<< Item( "4", "16 Mbit Backup Ram", true, true )
	<< Item( "5", "32 Mbit Backup Ram", true, true )
	<< Item( "6", "8 Mbit Dram", false, false )
	<< Item( "7", "32 Mbit Dram", false, false )
	// The id is the CART_* value of cs0.h that is saved in "Cartridge/Type"
	// and handed to the core: it must never change. Only the position in
	// this list (the display order) is free; the code below always goes
	// through the id (cartridgeItem()), never through the combo index.
	<< Item( "12", "128 Mbit Dram", false, false )
	<< Item( "11", "STV Rom game", true, false, false, true )
	<< Item( "8", "Netlink", false, false, true )
	<< Item( "10", "Japanese Modem", false, false, true )
	<< Item( "9", "16 Mbit ROM", true, false )
	<< Item( "13", "Development Extension", false, false )
	// CART_MPEGCARD (see cs0.h). Like the Netlink/Dram entries above, no
	// path is needed here: the Video CD Card has nothing memory-mapped on
	// the CS0 bus -- all of it goes through CD Block commands
	// (Cs2AuthenticateDevice/Cs2GetMPEGRom/the 0x90-0xAF MPEG commands in
	// cs2.c). Selecting it is optional: setting "Mpeg ROM" (raw dump or
	// .zip) is enough for the card to be detected, and leaves the cartridge
	// port free for a RAM/backup cart, like on real hardware where the card
	// goes in the rear MPEG slot. See Cs2IsMpegCardPresent().
	<< Item( "14", "Video CD Card (MPEG Card)", false, false );

// Item of mCartridgeTypes whose id is the CART_* value cartId (first item,
// "None", when unknown). The combo index, the position in mCartridgeTypes
// and the CART_* value are three different things since the list is no
// longer in CART_* order.
static const Item& cartridgeItem( int cartId )
{
	for ( int i = 0; i < mCartridgeTypes.size(); i++ )
		if ( mCartridgeTypes[i].id.toInt() == cartId )
			return mCartridgeTypes[i];
	return mCartridgeTypes[0];
}

const Items mVideoFilterMode = Items()
	<< Item("0", "None")
	<< Item("1", "Bilinear")
	<< Item("2", "BiCubic")
	<< Item("3", "Deinterlacing Adaptive")
	<< Item("4", "Deinterlacing Debug Adaptive")
	<< Item("5", "Deinterlacing Bob")
	<< Item("14", "Deinterlacing Smooth Bob")
	<< Item("13", "Deinterlacing Blend")
	<< Item("15", "Deinterlacing Adaptive (field-aware)")
	<< Item("6", "Scanline")
	<< Item("7", "Lanczos3")
	<< Item("8", "Sharp Bilinear")
	<< Item("17", "Pixel AA (sharp, lightest blur)")
	<< Item("9", "FXAA")
	<< Item("10", "CRT (Aperture Grille)")
	<< Item("11", "CRT (cgwg)")
	<< Item("12", "Cell Shading (Toon)")
	<< Item("18", "CRT (Geom)")
	<< Item("19", "CRT (Lottes)")
	<< Item("16", "User shader (preset)");

/* Folders searched for the shader presets: the data folder, then the program folder */
static QStringList userShaderFolders()
{
	QStringList l;
	l << QDir::cleanPath( getDataDirPath() + "/shaders" );
	const QString app = QDir::cleanPath( QCoreApplication::applicationDirPath() + "/shaders" );
	if ( !l.contains( app ) )
		l << app;
	return l;
}

const Items mUpscaleFilterMode = Items()
	<< Item("0", "None")
	<< Item("1", "HQ4x")
	<< Item("2", "4xBRZ")
	<< Item("3", "6xBRZ")
	<< Item("4", "Sharpen (Adaptive)")
	<< Item("5", "FSR 1.0 (EASU + RCAS)")
	<< Item("6", "Scale3x")
	<< Item("7", "Scale4x")
	<< Item("8", "5xBR + CRT");

const Items mResolutionMode = Items()
	<< Item("1", "1x (original resolution of the Saturn)")
	<< Item("8", "2x")
	<< Item("128", "3x")
	<< Item("32", "4x")
	<< Item("256", "6x")
	<< Item("64", "Native (current resolution of the window)");

/* Size of the picture rendered with an internal resolution, for the usual
 * 320x224 mode, added after the (translated) name of the list entry. The
 * factor applies to the current Saturn mode, whatever it is. */
static QString resolutionSizeText( int mode )
{
	int k = 0;
	switch ( mode )
	{
		case RES_ORIGINAL:
		case RES_SD:
		case RES_1X: k = 1; break;
		case RES_2X: k = 2; break;
		case RES_3X: k = 3; break;
		case RES_4X: k = 4; break;
		case RES_6X: k = 6; break;
		default: return QString(); /* native: depends on the window */
	}
	return QString( " - %1x%2 (%3p)" ).arg( 320 * k ).arg( 224 * k ).arg( 224 * k );
}

const Items mAspectRatio = Items()
	<< Item("0", "Original aspect ratio")
	<< Item("1", "Stretch to window")
	<< Item("2", "Pixel Perfect - Full screen")
	<< Item("3", "Pixel Perfect")
	<< Item("4", "Widescreen 16:9 (stretched, black bars)")
	<< Item("5", "Widescreen 16:10 (stretched, black bars)")
	<< Item("6", "Ultrawide 21:9 (stretched, black bars)");

const Items mSwapMode = Items()
	<< Item("0", "Off (lowest latency, tearing possible)")
	<< Item("1", "V-Sync")
	<< Item("2", "Adaptive V-Sync");

const Items mMeshMode = Items()
	<< Item("0", "Original")
	<< Item("1", "Improved");

const Items mBandingMode = Items()
	<< Item("0", "Original")
	<< Item("1", "Improved");

const Items mWireframe = Items()
	<< Item("0", "Off")
	<< Item("1", "On (sprite colors)")
	<< Item("2", "On (white)");

UISettings::UISettings(QList <translation_struct> *translations, QWidget* p )
	: QDialog( p )
{
	// setup dialog
	setupUi( this );

	/* Host name, IPv4 or IPv6 address: the core resolves any of them (the
	   field used to accept four numbers only, so no DNS name of an opponent). */
	leCartridgeModemIP->setValidator(new QRegExpValidator(QRegExp("^[A-Za-z0-9._:\\-\\[\\]]*$"), leCartridgeModemIP));
	leCartridgeModemPort->setValidator(new QIntValidator(1, 65535, leCartridgeModemPort));

	pmPort1->setPort( 1 );
	pmPort1->loadSettings();
	pmPort2->setPort( 2 );
	pmPort2->loadSettings();

	if ( p && !p->isFullScreen() )
	{
		setWindowFlags( Qt::Sheet );
	}

	// The pages are chosen from the side bar (lwPages); the QTabWidget is only
	// used as a stack, so its own tab bar is hidden. The page order is the
	// one used by UIYabause::openSettingsOnTabs().
	twPages->tabBar()->hide();
	setupSideBar();

	setupCdDrives();

	// load cores informations
	loadCores();

#ifdef HAVE_LIBMINI18N
	trans = *translations;
	loadTranslations();
#else
   lTranslation->hide();
	cbTranslation->hide();
#endif

	populateShortcutsView();

	// load settings
	loadSettings();

	// connections: only the "..." buttons of this dialog. findChildren() used
	// to catch the tool buttons of the two UIPortManager too (not harmful,
	// tbBrowse_clicked() ignores them, but 36 useless connections).
	QToolButton* const browseButtons[] = { tbBios, tbBiosSettings, tbCdRom, tbSaveStates, tbScreenshots,
		tbCartridge, tbMemory, tbMpegROM, tbFloppyFolder, tbAddr2Line, tbElfFile, tbTraceFile };
	for ( QToolButton* tb : browseButtons )
		connect( tb, SIGNAL( clicked() ), this, SLOT( tbBrowse_clicked() ) );

	// User shader: the card is usable when the filter is selected
	connect( cbFilterMode, static_cast<void ( QComboBox::* )( int )>( &QComboBox::currentIndexChanged ), this,
		[this]( int ) { cardUserShader->setEnabled( cbFilterMode->itemData( cbFilterMode->currentIndex() ).toInt() == AA_USER_SHADER ); } );
	connect( cbUserShader, static_cast<void ( QComboBox::* )( int )>( &QComboBox::currentIndexChanged ), this,
		[this]( int ) {
			if ( mUserShaderBusy )
				return;
			YglUserFxSetParamsSpec( "" ); // values belong to one preset
			applyUserShaderPreset();
		} );
	connect( tbUserShaderBrowse, &QToolButton::clicked, this, [this]() {
		const QString f = CommonDialogs::getOpenFileName( userShaderFolders().first(),
			QtYabause::translate( "Choose a shader preset" ), QtYabause::translate( "Shader presets (*.kfx *.glsl);;All files (*)" ) );
		if ( f.isEmpty() )
			return;
		refreshUserShaderList( f );
		YglUserFxSetParamsSpec( "" );
		applyUserShaderPreset();
	} );
	connect( pbUserShaderReload, &QPushButton::clicked, this, [this]() {
		refreshUserShaderList( cbUserShader->itemData( cbUserShader->currentIndex() ).toString() );
		YglUserFxReload();
		rebuildUserShaderParams();
	} );
	connect( pbUserShaderReset, &QPushButton::clicked, this, [this]() {
		YglUserFxSetParamsSpec( "" );
		rebuildUserShaderParams();
	} );
	// Rewind: the numbers follow the check box
	connect( cbRewind, &QCheckBox::toggled, this, [this]( bool on ) { sbRewindInterval->setEnabled( on ); sbRewindSeconds->setEnabled( on ); sbRewindMemory->setEnabled( on ); } );
	// GDB stub / tracer: dependent widgets follow their check box
	connect( cbGdbStub, &QCheckBox::toggled, this, [this]( bool on ) { sbGdbPort->setEnabled( on ); cbGdbRemote->setEnabled( on ); } );
	connect( cbSH2Trace, &QCheckBox::toggled, this, [this]( bool on ) { leTraceFile->setEnabled( on ); tbTraceFile->setEnabled( on ); leTraceOpts->setEnabled( on ); } );
	sbGdbPort->setEnabled( cbGdbStub->isChecked() ); cbGdbRemote->setEnabled( cbGdbStub->isChecked() );
	leTraceFile->setEnabled( cbSH2Trace->isChecked() ); tbTraceFile->setEnabled( cbSH2Trace->isChecked() ); leTraceOpts->setEnabled( cbSH2Trace->isChecked() );

	updateGunMouseLabel( sGunMouseSensitivity->value() );
}

void UISettings::setupSideBar()
{
	// ":/settings/<name>.png" (see resources.qrc), same order as the pages
	static const char* const icons[] = { "general", "video", "sound", "cart", "input", "advanced", "shortcuts", "debug" };

	lwPages->clear();
	for ( int i = 0; i < twPages->count(); i++ )
	{
		QListWidgetItem* item = new QListWidgetItem( twPages->tabText( i ), lwPages );
		if ( i < (int)( sizeof( icons ) / sizeof( icons[ 0 ] ) ) )
			item->setIcon( QIcon( QString( ":/settings/%1.png" ).arg( icons[ i ] ) ) );
	}

	connect( lwPages, SIGNAL( currentRowChanged( int ) ), twPages, SLOT( setCurrentIndex( int ) ) );
	/* QListWidget::setCurrentRow() is not a slot (Qt5: plain member, and an
	   overloaded one), so the string-based SLOT() connection failed at run time
	   ("No such slot QListWidget::setCurrentRow( int )"): the side bar did not
	   follow a page change made by the code. */
	connect( twPages, &QTabWidget::currentChanged, lwPages, [this]( int index ) { lwPages->setCurrentRow( index ); } );
	lwPages->setCurrentRow( twPages->currentIndex() );
}

void UISettings::refreshSideBar()
{
	// the tab texts are translated by retranslateWidget(): copy them again
	for ( int i = 0; i < lwPages->count() && i < twPages->count(); i++ )
		lwPages->item( i )->setText( twPages->tabText( i ) );
}

void UISettings::updateGunMouseLabel( int value )
{
	lGunMouseValue->setText( QString( "%1 %" ).arg( value ) );
}

void UISettings::on_sGunMouseSensitivity_valueChanged( int value )
{
	updateGunMouseLabel( value );
}

QList<QAction*> UISettings::parentActions() const
{
	// parent() is NULL when the dialog is created without a main window
	QObject* const mainWindow = parent();
	return mainWindow ? mainWindow->findChildren<QAction*>() : QList<QAction*>();
}

void UISettings::reject()
{
	// The video options are applied to the running core as soon as they are
	// changed in the dialog (changeFilterMode()...). Cancelling used to leave
	// them applied until the dialog was opened again: put the saved values
	// back, which also applies them to the core again.
	loadSettings();
	QDialog::reject();
}

void UISettings::setCurrentOpenedTab(int idx)
{
	if ( idx >= 0 && idx < twPages->count() )
		twPages->setCurrentIndex( idx );
}

int UISettings::exec()
{
	// load settings
	loadSettings();
	// retranslate widgets
	QtYabause::retranslateWidget( this );
	refreshSideBar();

	return QDialog::exec();
}

void UISettings::requestFile( const QString& c, QLineEdit* e, const QString& filters, QString proposedPath)
{
	auto const & path = proposedPath.isEmpty() ? e->text() : proposedPath;
	const QString s = CommonDialogs::getOpenFileName(path, c, filters );
	if ( !s.isNull() )
		e->setText( s );
}

void UISettings::requestNewFile( const QString& c, QLineEdit* e, const QString& filters, QString proposedPath)
{
	auto const & path = proposedPath.isEmpty() ? e->text(): proposedPath;
	const QString s = CommonDialogs::getSaveFileName(path, c, filters );
	if ( !s.isNull() )
		e->setText( s );
}

void UISettings::requestFolder( const QString& c, QLineEdit* e, QString proposedPath)
{
	auto const & path = proposedPath.isEmpty() ? e->text() : proposedPath;
	const QString s = CommonDialogs::getExistingDirectory(path, c );
	if ( !s.isNull() ) {
		e->setText( s );
  }
}

void UISettings::requestSTVFolder( const QString& c, QLineEdit* e, QString proposedPath )
{
	auto const & path = proposedPath.isEmpty() ? e->text() : proposedPath;
	const QString existingDirectoryPath = CommonDialogs::getExistingDirectory(path, c );
	if ( existingDirectoryPath.isNull() )
		return; // cancelled: keep the folder and the list of games as they are
	e->setText( existingDirectoryPath );
	/* toStdString() donne de l'UTF-8, que fopen() de Windows ne comprend pas
	   pour un caractere non ASCII : encodage du systeme de fichiers. */
	int const nbGames = STVGetRomList(QFile::encodeName(existingDirectoryPath).constData(), 1);
	cbSTVGame->clear();
	for(int i = 0; i< nbGames; i++){
		cbSTVGame->addItem(getSTVGameName(i),getSTVRomset(i));
	}
	cbSTVGame->model()->sort(0);
}

QStringList getCdDriveList()
{
	QStringList list;

#if defined Q_OS_WIN
	foreach (const QStorageInfo &storage, QStorageInfo::mountedVolumes()) {
		QFileInfo drive(storage.rootPath());
		LPCWSTR driveString = (LPCWSTR)drive.filePath().utf16();
		if (GetDriveTypeW(driveString) == DRIVE_CDROM)
			list.append(storage.rootPath());
	}
#elif defined Q_OS_LINUX
	// /proc/sys/dev/cdrom/info: "drive name:\t\tsr0\tsr1". The old code read
	// one name into a 10 byte buffer (overflow with a longer name) and
	// ignored the other drives of the line.
	QFile f( "/proc/sys/dev/cdrom/info" );
	if ( f.open( QIODevice::ReadOnly | QIODevice::Text ) )
	{
		while ( !f.atEnd() )
		{
			const QString line = QString::fromLocal8Bit( f.readLine() );
			if ( !line.startsWith( "drive name:" ) )
				continue;
			const QStringList names = line.mid( 11 ).split( QRegExp( "\\s+" ), QString::SkipEmptyParts );
			foreach ( const QString& name, names )
				list.append( "/dev/" + name );
		}
	}
#elif defined Q_OS_MAC
#endif
	return list;
}

void UISettings::setupCdDrives()
{
	QStringList list=getCdDriveList();
	foreach(QString string, list)
		cbCdDrive->addItem(string);
}

void UISettings::on_leBios_textChanged(const QString & text)
{
	if (QFileInfo(text).exists())
		cbEnableBiosEmulation->setEnabled(true);
	else
		cbEnableBiosEmulation->setEnabled(false);
}

void UISettings::on_leBiosSettings_textChanged(const QString & text){
	if (QFileInfo(text).exists()){
		cbSysLanguageID->setVisible(false);
		lSysLanguageID->setVisible(false);
	}
	else{
		Settings const * const s = QtYabause::settings();
		cbSysLanguageID->setVisible(true);
		lSysLanguageID->setVisible(true);
		cbSysLanguageID->setCurrentIndex( cbSysLanguageID->findData( s->value( "General/SystemLanguageID", mSysLanguageID.at( 0 ).id ).toString() ) );
	}
}

/* Print Club camera (PrintClub/Camera, read by YabauseThread::reloadCamera()):
   item data "" = automatic (first camera), "none" = no camera, else the
   unique ID of a camera. A saved camera that is not plugged in now stays in
   the list, so opening and closing the dialog does not lose it. */
void UISettings::setupCameras( const QString& selected )
{
	cbCamera->clear();
	cbCamera->addItem( QtYabause::translate( "Automatic (first camera)" ), QString() );
	cbCamera->addItem( QtYabause::translate( "None (test pattern)" ), QString( "none" ) );
	if ( !CameraCapture::available() )
	{
		const QString why = QtYabause::translate( "Kronos was built without camera support (openpnp-capture)." );
		cbCamera->setCurrentIndex( 1 );
		cbCamera->setEnabled( false );
		cbCamera->setToolTip( why );
		tbCameraRefresh->setEnabled( false );
		lCameraHint->setText( why );
		return;
	}
	foreach ( const CameraCapture::Device& d, CameraCapture::devices() )
		cbCamera->addItem( d.name, d.id );
	int i = cbCamera->findData( selected );
	if ( i < 0 )
	{
		cbCamera->addItem( QtYabause::translate( "%1 (not connected)" ).arg( selected ), selected );
		i = cbCamera->count() - 1;
	}
	cbCamera->setCurrentIndex( i );
}

void UISettings::on_tbCameraRefresh_clicked()
{
	setupCameras( cbCamera->currentData().toString() );
}

void UISettings::on_cbFloppyEnabled_toggled( bool checked )
{
	leFloppyFolder->setEnabled( checked );
	tbFloppyFolder->setEnabled( checked );
	cbFloppyWriteProtect->setEnabled( checked );
}

void UISettings::tbBrowse_clicked()
{
	// get toolbutton sender
	QToolButton* tb = qobject_cast<QToolButton*>( sender() );

	if ( tb == tbBios )
		requestFile( QtYabause::translate( "Choose a bios file" ), leBios );
	else if ( tb == tbBiosSettings )
		requestNewFile( QtYabause::translate("Choose a file to store bios settings"), leBiosSettings);
	else if ( tb == tbCdRom )
	{
		// Test the core id stored with the item, not its label: the label is
		// translated (e.g. "Dummy CD Drive" -> "Lecteur CD factice"), so a
		// text match on "dummy"/"iso" only worked with the English UI.
		const int cdCore = cbCdRom->itemData( cbCdRom->currentIndex() ).toInt();
		if ( cdCore == CDCORE_DUMMY )
		{
			CommonDialogs::error( QtYabause::translate( "The dummies cores don't need configuration." ) );
			return;
		}
		else if ( cdCore == CDCORE_ISO )
			requestFile( QtYabause::translate( "Select your iso/cue/bin/zip file" ), leCdRom, QtYabause::translate( "CD Images (*.iso *.ISO *.cue *.CUE *.bin *.BIN *.mds *.MDS *.ccd *.CCD *.zip *.ZIP *.chd *.CHD)" ) );
		else
			requestFolder( QtYabause::translate( "Choose a cdrom drive/mount point" ), leCdRom );
	}
	else if ( tb == tbSaveStates )
		requestFolder( QtYabause::translate( "Choose a folder to store save states" ), leSaveStates );
	else if (tb == tbScreenshots)
	{
		requestFolder(QtYabause::translate("Choose a folder to store screenshots"), leScreenshots);
	}
	else if ( tb == tbCartridge )
	{
		const Item& cart = cartridgeItem( cbCartridge->itemData( cbCartridge->currentIndex() ).toInt() );
		auto pathProposal = leCartridge->text();
		if (leCartridge->text().isEmpty())
		{
			auto path = QtYabause::DefaultPaths::Cartridge();
			if (cart.saveFlag)
			{
				auto suggestedName = cart.Name;
				suggestedName = suggestedName.remove(' ');
				path = path.append("/").append(suggestedName).append(".ramfile");
			}
			else if (cart.enableFlag)
			{
				path = path.append("/");
			}
			pathProposal = path;
		}
		if (cart.pathFlag) {
            requestSTVFolder( QtYabause::translate( "Choose a STV cartridge folder" ), leCartridge, pathProposal);
        }
		else if (cart.saveFlag)
		{
			requestNewFile( QtYabause::translate( "Choose a cartridge file" ), leCartridge, QString(), pathProposal);
		}
		else if(cart.enableFlag)
		{
			requestFile( QtYabause::translate( "Open a cartridge file" ), leCartridge, QString(), pathProposal);
		}
	}
	else if ( tb == tbMemory )
		requestNewFile( QtYabause::translate( "Choose a memory file" ), leMemory );
	else if ( tb == tbFloppyFolder )
		requestFolder( QtYabause::translate( "Choose the floppy disk folder" ), leFloppyFolder );
	else if ( tb == tbMpegROM )
		requestFile( QtYabause::translate( "Open a mpeg rom" ), leMpegROM, QtYabause::translate( "Video CD Card ROM (*.bin *.BIN *.rom *.ROM *.zip *.ZIP);;All files (*)" ) );
	else if ( tb == tbAddr2Line )
		requestFile( QtYabause::translate( "Choose the location of the addr2line executable" ), leAddr2Line );
	else if ( tb == tbElfFile )
		requestFile( QtYabause::translate( "Choose the ELF file of the game" ), leElfFile, QtYabause::translate( "ELF files (*.elf *.ELF);;All files (*)" ) );
	else if ( tb == tbTraceFile )
		requestNewFile( QtYabause::translate( "Choose the SH-2 trace file" ), leTraceFile );
}

void UISettings::on_cbInput_currentIndexChanged( int id )
{
	PerInterface_struct* core = QtYabause::getPERCore( cbInput->itemData( id ).toInt() );
	if ( !core ) // id == -1 (empty combo) or unknown core: Init() used to be called before the check
		return;
	core->Init();

	pmPort1->setCore( core );
	pmPort2->setCore( core );
}

void UISettings::on_cbCdRom_currentIndexChanged( int id )
{
	CDInterface* core = QtYabause::getCDCore( cbCdRom->itemData( id ).toInt() );
	if ( !core )
		return;

	switch (core->id)
	{
		case CDCORE_DUMMY:
			cbCdDrive->setVisible(false);
			leCdRom->setVisible(false);
			tbCdRom->setVisible(false);
			break;
		case CDCORE_ISO:
			cbCdDrive->setVisible(false);
			leCdRom->setVisible(true);
			tbCdRom->setVisible(true);
			break;
		case CDCORE_ARCH:
			cbCdDrive->setVisible(true);
			leCdRom->setVisible(false);
			tbCdRom->setVisible(false);
			break;
		default: break;
	}
}

void UISettings::on_cbClockSync_stateChanged( int state )
{
	dteBaseTime->setVisible( state == Qt::Checked );
}

void UISettings::changeAspectRatio(int id)
{
    if (id >= 0 && id < mAspectRatio.size() && VIDCore != NULL) VIDCore->SetSettingValue(VDP_SETTING_ASPECT_RATIO, (mAspectRatio.at(id).id).toInt());
}

void UISettings::changeWireframe(int id)
{
    if (id >= 0 && id < mWireframe.size() && VIDCore != NULL) VIDCore->SetSettingValue(VDP_SETTING_WIREFRAME, (mWireframe.at(id).id).toInt());
}

void UISettings::changeMeshMode(int id)
{
    if (id >= 0 && id < mMeshMode.size() && VIDCore != NULL) VIDCore->SetSettingValue(VDP_SETTING_MESH_MODE, (mMeshMode.at(id).id).toInt());
}

void UISettings::changeBandingMode(int id)
{
    if (id >= 0 && id < mBandingMode.size() && VIDCore != NULL) VIDCore->SetSettingValue(VDP_SETTING_BANDING_MODE, (mBandingMode.at(id).id).toInt());
}

void UISettings::changeResolution(int id)
{
    if (id >= 0 && id < mResolutionMode.size() && VIDCore != NULL) VIDCore->SetSettingValue(VDP_SETTING_RESOLUTION_MODE, (mResolutionMode.at(id).id).toInt());
}

void UISettings::changeFilterMode(int id)
{
    if (id >= 0 && id < mVideoFilterMode.size() && VIDCore != NULL) VIDCore->SetSettingValue(VDP_SETTING_FILTERMODE, (mVideoFilterMode.at(id).id).toInt());
}

void UISettings::changeUpscaleMode(int id)
{
    if (id >= 0 && id < mUpscaleFilterMode.size() && VIDCore != NULL) VIDCore->SetSettingValue(VDP_SETTING_UPSCALMODE, (mUpscaleFilterMode.at(id).id).toInt());
}

void UISettings::on_cbCartridge_currentIndexChanged( int index )
{
	if (index < 0) return;
	// index is the combo position; id is the CART_* value (see cartridgeItem)
	int const id = cbCartridge->itemData( index ).toInt();
	const Item& cart = cartridgeItem( id );
	Settings const* const s = QtYabause::settings();
	auto const path = s->value(getCartridgePathSettingsKey(id)).toString();

	if (cart.enableFlag)
	{
		auto const prevSelectedCartridgeType = selectedCartridgeType;
		if(prevSelectedCartridgeType != id || leCartridge->text().isEmpty())
		{
			if((cart.pathFlag && QDir().exists(path)) || (QFile::exists(path)))
			{
				leCartridge->setText(path);
			}
			else
			{
				leCartridge->clear();
				tbCartridge->click();
			}
		}
	}
	else
	{
		leCartridge->clear();
	}

	leCartridge->setVisible(cart.enableFlag);
	tbCartridge->setVisible(cart.enableFlag);
	if (id == CART_ROMSTV) {
		lCartridgeSTVPath->setVisible(cart.enableFlag);
		lCartridgePath->setVisible(false);
	} else {
		lCartridgeSTVPath->setVisible(false);
		lCartridgePath->setVisible(cart.enableFlag);
	}
	lCartridgeModemIP->setVisible(cart.ipFlag);
	leCartridgeModemIP->setVisible(cart.ipFlag);
	lCartridgeModemPort->setVisible(cart.ipFlag);
	leCartridgeModemPort->setVisible(cart.ipFlag);
	if (cart.pathFlag) {
		QString const & str = leCartridge->text();
		int const nbGames = STVGetRomList(QFile::encodeName(str).constData(), 0);
		cbSTVGame->clear();
		for(int i = 0; i < nbGames; i++){
			cbSTVGame->addItem(getSTVGameName(i),getSTVRomset(i));
		}
		cbSTVGame->model()->sort(0);
		VolatileSettings * const vs = QtYabause::volatileSettings();
		int curGame = cbSTVGame->findData( vs->value( "Cartridge/STVGame" ).toString());
		cbSTVGame->setCurrentIndex( curGame );
	}
	cbSTVGame->setVisible(cart.pathFlag);
	lSTVGame->setVisible(cart.pathFlag);
	lRegion->setVisible(cart.pathFlag);
	cbRegion->setVisible(cart.pathFlag);
	selectedCartridgeType = id;
}

void UISettings::loadCores()
{
	// CD Drivers
	for ( int i = 0; CDCoreList[i] != NULL; i++ )
		cbCdRom->addItem( QtYabause::translate( CDCoreList[i]->Name ), CDCoreList[i]->id );

#if YAB_PORT_OSD
	// OSD Drivers
	for ( int i = 0; OSDCoreList[i] != NULL; i++ )
		cbOSDCore->addItem( QtYabause::translate( OSDCoreList[i]->Name ), OSDCoreList[i]->id );
#else
	delete cbOSDCore;
	delete lOSDCore;
#endif

	// Video FilterMode
	foreach(const Item& it, mVideoFilterMode)
		cbFilterMode->addItem(QtYabause::translate(it.Name), it.id);

        connect(cbFilterMode, SIGNAL(currentIndexChanged(int)), this, SLOT(changeFilterMode(int)));

        //Upscale Mode
        foreach(const Item& it, mUpscaleFilterMode)
		cbUpscaleMode->addItem(QtYabause::translate(it.Name), it.id);

        connect(cbUpscaleMode, SIGNAL(currentIndexChanged(int)), this, SLOT(changeUpscaleMode(int)));
	cbUpscaleMode->setToolTip( QtYabause::translate( "HQ4x, xBRZ and Scale3x/4x work on the picture at the original Saturn resolution: the detail added by a higher internal resolution is lost with them. Sharpen, FSR 1.0 and 5xBR + CRT read the picture at the internal resolution." ) );

	// Resolution
  foreach(const Item& it, mResolutionMode)
    cbResolution->addItem(QtYabause::translate(it.Name) + resolutionSizeText(it.id.toInt()), it.id);
  cbResolution->setToolTip( QtYabause::translate( "Sizes given for the 320x224 mode. The factor applies to the mode used by the game: 352x240 at 4x gives 1408x960, a PAL 320x256 picture gives 1280x1024, a 704x448 interlaced picture gives 2816x1792. A factor too high for the graphics card is lowered." ) );

  connect(cbResolution, SIGNAL(currentIndexChanged(int)), this, SLOT(changeResolution(int)));

  foreach(const Item& it, mAspectRatio)
    cbAspectRatio->addItem(QtYabause::translate(it.Name), it.id);

  connect(cbAspectRatio, SIGNAL(currentIndexChanged(int)), this, SLOT(changeAspectRatio(int)));

  foreach(const Item& it, mSwapMode)
    cbSwapMode->addItem(QtYabause::translate(it.Name), it.id);
  /* the low latency box only means something with a V-Sync mode */
  connect(cbSwapMode, SIGNAL(currentIndexChanged(int)), this, SLOT(updateSwapModeWidgets()));

	foreach(const Item& it, mWireframe)
    cbWireframeFilter->addItem(QtYabause::translate(it.Name), it.id);

  connect(cbWireframeFilter, SIGNAL(currentIndexChanged(int)), this, SLOT(changeWireframe(int)));

	foreach(const Item& it, mMeshMode)
		cbMeshModeFilter->addItem(QtYabause::translate(it.Name), it.id);

	foreach(const Item& it, mBandingMode)
		cbBandingModeFilter->addItem(QtYabause::translate(it.Name), it.id);

	connect(cbMeshModeFilter, SIGNAL(currentIndexChanged(int)), this, SLOT(changeMeshMode(int)));

	connect(cbBandingModeFilter, SIGNAL(currentIndexChanged(int)), this, SLOT(changeBandingMode(int)));

	// SND Drivers
	for ( int i = 0; SNDCoreList[i] != NULL; i++ )
		cbSoundCore->addItem( QtYabause::translate( SNDCoreList[i]->Name ), SNDCoreList[i]->id );

	// Cartridge Types
	foreach ( const Item& it, mCartridgeTypes )
		cbCartridge->addItem( QtYabause::translate( it.Name ), it.id );

	// Input Drivers
	for ( int i = 0; PERCoreList[i] != NULL; i++ )
		cbInput->addItem( QtYabause::translate( PERCoreList[i]->Name ), PERCoreList[i]->id );

	// Regions
	foreach ( const Item& it, mRegions )
		cbRegion->addItem( QtYabause::translate( it.Name ), it.id );

	// Saturn console region
	foreach ( const Item& it, mConsoleRegions )
		cbConsoleRegion->addItem( QtYabause::translate( it.Name ), it.id );

	// images filter that qt can write
	QStringList filters;
	foreach(QByteArray ba, QImageWriter::supportedImageFormats())
		if (!filters.contains(ba, Qt::CaseInsensitive))
			filters << QString(ba).toLower();
	for (auto entry : filters)
	{
		cbScreenshotImageFormat->addItem(entry, entry);
	}

	// System Language
	foreach ( const Item& it, mSysLanguageID  )
		cbSysLanguageID ->addItem( QtYabause::translate( it.Name ), it.id );

	// SH2 Interpreters
	for ( int i = 0; SH2CoreList[i] != NULL; i++ )
		cbSH2Interpreter->addItem( QtYabause::translate( SH2CoreList[i]->Name ), SH2CoreList[i]->id );

   //68k cores
   for (int i = 0; M68KCoreList[i] != NULL; i++)
      cb68kCore->addItem(QtYabause::translate(M68KCoreList[i]->Name), M68KCoreList[i]->id);

}

void UISettings::loadTranslations()
{
	cbTranslation->addItem(QString::fromUtf8(_("Use System Locale")), "");
	cbTranslation->addItem("English", "#");
	for (int i = 0; i < this->trans.count(); i++)
		cbTranslation->addItem(trans[i].name.left(1).toUpper()+trans[i].name.mid(1), trans[i].file);

}

void UISettings::populateShortcutsView()
{
	QList<QAction *> actions = parentActions();
	foreach ( QAction* action, actions )
	{
		if (action->text().isEmpty() || !action->isShortcutVisibleInContextMenu())
			continue;

		actionsList.append(action);
	}

	int row=0;
	twShortcuts->setRowCount(actionsList.count());
	foreach ( QAction* action, actionsList )
	{
		QString text = QtYabause::translate(QtYabause::sourceText(action));
		text = text.remove('&');
		QTableWidgetItem *tblItem = new QTableWidgetItem(text);
		tblItem->setFlags(tblItem->flags() ^ Qt::ItemIsEditable);
		twShortcuts->setItem(row, 0, tblItem);
		tblItem = new QTableWidgetItem(action->shortcut().toString());
		twShortcuts->setItem(row, 1, tblItem);
		row++;
	}
	QHeaderView *headerView = twShortcuts->horizontalHeader();
#if QT_VERSION >= 0x04FF00
	headerView->setSectionResizeMode(QHeaderView::Stretch);
	headerView->setSectionResizeMode(1, QHeaderView::Interactive);
#else
	headerView->setResizeMode(QHeaderView::Stretch);
	headerView->setResizeMode(1, QHeaderView::Interactive);
#endif
}

void UISettings::applyShortcuts()
{
	for (int row = 0; row < (int)actionsList.size(); ++row)
	{
		QAction *action = actionsList[row];
		action->setShortcut(QKeySequence(twShortcuts->item(row, 1)->text()));
	}
}

void UISettings::loadSettings()
{
	// get settings pointer
	Settings const * const s = QtYabause::settings();

	// general
	leBios->setText( s->value( "General/Bios" ).toString() );
	leBiosSettings->setText( s->value( "General/BiosSettings" ).toString() );
	cbEnableBiosEmulation->setChecked( s->value( "General/EnableEmulatedBios" ).toBool() );
	cbUseCache->setChecked( s->value( "General/SH2Cache" ).toBool() );
	cbSH2AccurateTiming->setChecked( s->value( "General/SH2AccurateTiming", true ).toBool() );
	cbCdRom->setCurrentIndex( cbCdRom->findData( s->value( "General/CdRom", QtYabause::defaultCDCore().id ).toInt() ) );
	leCdRom->setText( s->value( "General/CdRomISO" ).toString() );
	QtYabause::updateTitle();
	if (s->value( "General/CdRom", QtYabause::defaultCDCore().id ).toInt() == CDCORE_ARCH)
	{
		int const driveIndex = leCdRom->text().isEmpty() ? 0 : cbCdDrive->findText(leCdRom->text());
		cbCdDrive->setCurrentIndex(driveIndex < 0 ? 0 : driveIndex); // the saved drive may be gone
	}

	leSaveStates->setText( s->value( "General/SaveStates", getDataDirPath() ).toString() );
	//screenshots: the folder is created when a picture is taken, not here
	leScreenshots->setText(s->value(QtYabause::SettingKeys::ScreenshotsDirectory, QtYabause::DefaultPaths::Screenshots()).toString());
	cbScreenshotImageFormat->setCurrentIndex(cbScreenshotImageFormat->findData(s->value(QtYabause::SettingKeys::ScreenshotsFormat, cbScreenshotImageFormat->itemData(0))));
	cbSysLanguageID->setCurrentIndex( cbSysLanguageID->findData( s->value( "General/SystemLanguageID", mSysLanguageID.at( 0 ).id ).toString() ) );
	{
		int idx = cbConsoleRegion->findData( s->value( "General/ConsoleRegion", mConsoleRegions.at( 0 ).id ).toString() );
		cbConsoleRegion->setCurrentIndex( idx < 0 ? 0 : idx );
	}
#ifdef HAVE_LIBMINI18N
	int i;
	if ((i=cbTranslation->findData(s->value( "General/Translation" ).toString())) != -1)
		cbTranslation->setCurrentIndex(i);
	else
		cbTranslation->setCurrentIndex(0);
#endif
	cbEnableVSync->setChecked( s->value( "General/EnableVSync", 1 ).toBool() );
	cbShowFPS->setChecked( s->value( "General/ShowFPS" ).toBool() );
	cbAutostart->setChecked( s->value( "autostart", 1 ).toBool() );

	bool clocksync = s->value( "General/ClockSync" ).toBool();
	cbClockSync->setChecked( clocksync );
	dteBaseTime->setVisible( clocksync );

	QString dt = s->value( "General/FixedBaseTime" ).toString();
	if (!dt.isEmpty())
		dteBaseTime->setDateTime( QDateTime::fromString( dt,Qt::ISODate) );
	else
		dteBaseTime->setDateTime( QDateTime(QDate(1998, 1, 1), QTime(12, 0, 0)) );

#if YAB_PORT_OSD
	cbOSDCore->setCurrentIndex( cbOSDCore->findData( s->value( "Video/OSDCore", QtYabause::defaultOSDCore().id ).toInt() ) );
#endif
	cbFullscreen->setChecked( s->value( "Video/Fullscreen", false ).toBool() );

	cbFilterMode->setCurrentIndex(cbFilterMode->findData(s->value("Video/filter_type", mVideoFilterMode.at(0).id).toInt()));
	loadUserShaderSettings( s );
        cbUpscaleMode->setCurrentIndex(cbUpscaleMode->findData(s->value("Video/upscale_type", mUpscaleFilterMode.at(0).id).toInt()));
	cbResolution->setCurrentIndex(cbResolution->findData(s->value("Video/resolution_mode", mResolutionMode.at(0).id).toInt()));
  cbAspectRatio->setCurrentIndex(cbAspectRatio->findData(s->value("Video/AspectRatio", mAspectRatio.at(0).id).toInt()));
  {
    int idx = cbSwapMode->findData(s->value("Video/SwapMode", mSwapMode.at(0).id).toInt());
    cbSwapMode->setCurrentIndex(idx < 0 ? 0 : idx);
    cbLowLatencyPresent->setChecked(s->value("Video/LowLatencyPresent", false).toBool());
    updateSwapModeWidgets();
  }
	cbWireframeFilter->setCurrentIndex(cbWireframeFilter->findData(s->value("Video/Wireframe", mWireframe.at(0).id).toInt()));
	cbMeshModeFilter->setCurrentIndex(cbMeshModeFilter->findData(s->value("Video/MeshMode", mMeshMode.at(0).id).toInt()));
	cbBandingModeFilter->setCurrentIndex(cbBandingModeFilter->findData(s->value("Video/BandingMode", mBandingMode.at(0).id).toInt()));

	// sound
	cbSoundCore->setCurrentIndex( cbSoundCore->findData( s->value( "Sound/SoundCore", QtYabause::defaultSNDCore().id ).toInt() ) );
	cbMonoDownmix->setChecked( s->value( "Sound/MonoDownmix", false ).toBool() );
	cbVolumeDecibels->setChecked( s->value( "Sound/VolumeDecibels", false ).toBool() );
	cbPerGameVolume->setChecked( s->value( "Sound/PerGameVolume", false ).toBool() );
	cbMuteBackground->setChecked( s->value( "Sound/MuteInBackground", false ).toBool() );
	cbMuteFastForward->setChecked( s->value( "Sound/MuteFastForward", false ).toBool() );
	hsVolume->setValue( s->value( "Sound/Volume", 100 ).toInt() );
	hsCddaVolume->setValue( s->value( "Sound/CddaVolume", 100 ).toInt() );
	mLoadedVolume = hsVolume->value();
	{
		auto const showLevels = [this]{
			lVolumeValue->setText( UIYabause::soundVolumeText( hsVolume->value(), cbVolumeDecibels->isChecked() ) );
			lCddaValue->setText( QString( "%1 %" ).arg( hsCddaVolume->value() ) );
		};
		connect( hsVolume, &QSlider::valueChanged, this, showLevels );
		connect( hsCddaVolume, &QSlider::valueChanged, this, showLevels );
		connect( cbVolumeDecibels, &QCheckBox::toggled, this, showLevels );
		showLevels();
	}

	// cartridge/memory
	tbCartridge->setEnabled(false);
	cbCartridge->setCurrentIndex( cbCartridge->findData( s->value( "Cartridge/Type", CART_DRAM32MBIT ).toInt() ) );
	tbCartridge->setEnabled(true);
	leCartridge->setText( s->value(getCartridgePathSettingsKey()).toString() );
	leCartridgeModemIP->setText( s->value( "Cartridge/ModemIP", QString("127.0.0.1") ).toString() );
	leCartridgeModemPort->setText( s->value( "Cartridge/ModemPort", QString("1337") ).toString() );
  cbSTVGame->setCurrentIndex( cbSTVGame->findData( s->value( "Cartridge/STVGame" ).toString() ) );
	leMemory->setText( s->value( "Memory/Path", getDataDirPath().append( "/bkram.bin" ) ).toString() );
	leMpegROM->setText( s->value( "MpegROM/Path" ).toString() );
	/* Meme valeur par defaut que YabauseThread::reloadSettings() (true). */
	checkBox_extended_internal_backup->setChecked(s->value("Memory/ExtendMemory", false).toBool());
	/* Lecteur de disquette (connecteur de communication, commfdd.c). Meme
	   regle que YabauseThread::reloadCommPort() : sans cle FloppyEnabled
	   (ancien .ini), le lecteur est branche des qu'un dossier est donne. */
	{
		const QString floppyFolder = s->value( "CommPort/FloppyFolder" ).toString();
		cbFloppyEnabled->setChecked( s->value( "CommPort/FloppyEnabled", !floppyFolder.isEmpty() ).toBool() );
		leFloppyFolder->setText( floppyFolder.isEmpty() ? getDataDirPath().append( "/floppy" ) : floppyFolder );
		cbFloppyWriteProtect->setChecked( s->value( "CommPort/FloppyWriteProtect", false ).toBool() );
		on_cbFloppyEnabled_toggled( cbFloppyEnabled->isChecked() );
	}
	setupCameras( s->value( "PrintClub/Camera", QString() ).toString() );
  	//the path needs to go into the volatile settings since we keep only one cartridge path there to keep things simple.

	// input
	cbInput->setCurrentIndex( cbInput->findData( s->value( "Input/PerCore", QtYabause::defaultPERCore().id ).toInt() ) );
	sGunMouseSensitivity->setValue(s->value( "Input/GunMouseSensitivity", 100).toInt() );
	updateGunMouseLabel( sGunMouseSensitivity->value() );

	// advanced
	cbRegion->setCurrentIndex( cbRegion->findData( s->value( "STV/Region", mRegions.at( 0 ).id ).toString() ) );
	cbSH2Interpreter->setCurrentIndex( cbSH2Interpreter->findData( s->value( "Advanced/SH2Interpreter", QtYabause::defaultSH2Core().id ).toInt() ) );
   cb68kCore->setCurrentIndex(cb68kCore->findData(s->value("Advanced/68kCore", QtYabause::default68kCore().id).toInt()));

	// debug
	leAddr2Line->setText( s->value( "Debug/Addr2Line" ).toString() );
	leElfFile->setText( s->value( "Debug/ElfFile" ).toString() );
	cbRewind->setChecked( s->value( "Rewind/Enabled", false ).toBool() );
	sbRewindInterval->setValue( s->value( "Rewind/Interval", 3 ).toInt() );
	sbRewindSeconds->setValue( s->value( "Rewind/Seconds", 30 ).toInt() );
	sbRewindMemory->setValue( s->value( "Rewind/MemoryMB", 512 ).toInt() );
	sbRewindInterval->setEnabled( cbRewind->isChecked() ); sbRewindSeconds->setEnabled( cbRewind->isChecked() ); sbRewindMemory->setEnabled( cbRewind->isChecked() );
	cbGdbStub->setChecked( s->value( "Debug/GdbStubEnabled", false ).toBool() );
	sbGdbPort->setValue( s->value( "Debug/GdbStubPort", 43434 ).toInt() );
	cbGdbRemote->setChecked( s->value( "Debug/GdbStubRemote", false ).toBool() );
	cbSH2Trace->setChecked( s->value( "Debug/TraceEnabled", false ).toBool() );
	leTraceFile->setText( s->value( "Debug/TraceFile" ).toString() );
	leTraceOpts->setText( s->value( "Debug/TraceOptions" ).toString() );
	sbGdbPort->setEnabled( cbGdbStub->isChecked() ); cbGdbRemote->setEnabled( cbGdbStub->isChecked() );
	leTraceFile->setEnabled( cbSH2Trace->isChecked() ); tbTraceFile->setEnabled( cbSH2Trace->isChecked() ); leTraceOpts->setEnabled( cbSH2Trace->isChecked() );

	//shortcuts
	{
		auto const actions = parentActions();
		for(auto const action : actions)
		{
			if (action->text().isEmpty() || !action->isShortcutVisibleInContextMenu())
				continue;

			// same key as saveSettings(): the group was missing and the
			// translated text was used, so nothing was ever found here
			auto const var = s->value(QString("Shortcuts/") + QtYabause::sourceText(action));
			if(!var.isValid() || var.isNull() )
			{
				continue;
			}
			action->setShortcut(QKeySequence(var.toString()));
		}
	}
}

/* Applied by saveSettings() only: writing it here changed the running session
   even when the dialog was cancelled. */
void UISettings::on_cbAutostart_toggled(bool){
}

void UISettings::saveSettings()
{
	// get settings pointer
	Settings * const s = QtYabause::settings();
        s->setValue( "General/Version", Settings::programVersion() );

	// general
	s->setValue( "General/Bios", leBios->text() );
	s->setValue( "General/BiosSettings", leBiosSettings->text() );
	s->setValue( "General/EnableEmulatedBios", cbEnableBiosEmulation->isChecked() );
	s->setValue( "General/SH2Cache", cbUseCache->isChecked() );
	s->setValue( "General/SH2AccurateTiming", cbSH2AccurateTiming->isChecked() );
	s->setValue( "General/CdRom", cbCdRom->itemData( cbCdRom->currentIndex() ).toInt() );
	CDInterface* core = QtYabause::getCDCore( cbCdRom->itemData( cbCdRom->currentIndex() ).toInt() );
	if ( core && core->id == CDCORE_ARCH )
		s->setValue( "General/CdRomISO", cbCdDrive->currentText() );
	else
		s->setValue( "General/CdRomISO", leCdRom->text() );
	s->setValue( "General/SaveStates", leSaveStates->text() );
	s->setValue(QtYabause::SettingKeys::ScreenshotsDirectory, leScreenshots->text());
	s->setValue(QtYabause::SettingKeys::ScreenshotsFormat, cbScreenshotImageFormat->itemData(cbScreenshotImageFormat->currentIndex()).toString());
	s->setValue( "General/SystemLanguageID", cbSysLanguageID->itemData( cbSysLanguageID->currentIndex() ).toString() );
	s->setValue( "General/ConsoleRegion", cbConsoleRegion->itemData( cbConsoleRegion->currentIndex() ).toString() );
#ifdef HAVE_LIBMINI18N
	s->setValue( "General/Translation", cbTranslation->itemData(cbTranslation->currentIndex()).toString() );
#endif
	s->setValue( "General/EnableVSync", cbEnableVSync->isChecked() );
	s->setValue( "General/ShowFPS", cbShowFPS->isChecked() );
	s->setValue( "autostart", cbAutostart->isChecked() );
	QtYabause::volatileSettings()->setValue( "autostart", cbAutostart->isChecked() );

	// video
#if YAB_PORT_OSD
	s->setValue( "Video/OSDCore", cbOSDCore->itemData( cbOSDCore->currentIndex() ).toInt() );
#endif
	// Move Outdated window/fullscreen keys
	s->remove("Video/Width");
	s->remove("Video/Height");

	// Save new version of keys
        s->setValue("Video/AspectRatio", cbAspectRatio->itemData(cbAspectRatio->currentIndex()).toInt());
	s->setValue("Video/SwapMode", cbSwapMode->itemData(cbSwapMode->currentIndex()).toInt());
	s->setValue("Video/LowLatencyPresent", cbLowLatencyPresent->isChecked());
	/* applied at the next swap, no restart needed where the platform allows it */
	YabauseGL::setRequestedSwapMode(cbSwapMode->itemData(cbSwapMode->currentIndex()).toInt(), cbLowLatencyPresent->isChecked());
				s->setValue("Video/Wireframe", cbWireframeFilter->itemData(cbWireframeFilter->currentIndex()).toInt());
				s->setValue("Video/MeshMode", cbMeshModeFilter->itemData(cbMeshModeFilter->currentIndex()).toInt());
				s->setValue("Video/BandingMode", cbBandingModeFilter->itemData(cbBandingModeFilter->currentIndex()).toInt());

	s->setValue( "Video/Fullscreen", cbFullscreen->isChecked() );
	s->setValue( "Video/filter_type", cbFilterMode->itemData(cbFilterMode->currentIndex()).toInt());
	saveUserShaderSettings( s );
	s->setValue( "Video/upscale_type", cbUpscaleMode->itemData(cbUpscaleMode->currentIndex()).toInt());
	s->setValue("Video/resolution_mode", cbResolution->itemData(cbResolution->currentIndex()).toInt());

	s->setValue( "General/ClockSync", cbClockSync->isChecked() );
	s->setValue( "General/FixedBaseTime", dteBaseTime->dateTime().toString(Qt::ISODate));

	// sound
	s->setValue( "Sound/SoundCore", cbSoundCore->itemData( cbSoundCore->currentIndex() ).toInt() );
	s->setValue( "Sound/MonoDownmix", cbMonoDownmix->isChecked() );
	s->setValue( "Sound/VolumeDecibels", cbVolumeDecibels->isChecked() );
	s->setValue( "Sound/PerGameVolume", cbPerGameVolume->isChecked() );
	s->setValue( "Sound/MuteInBackground", cbMuteBackground->isChecked() );
	s->setValue( "Sound/MuteFastForward", cbMuteFastForward->isChecked() );
	s->setValue( "Sound/CddaVolume", hsCddaVolume->value() );
	s->setValue( "Sound/Volume", hsVolume->value() );
	// a volume chosen here replaces the one given with --volume
	if ( hsVolume->value() != mLoadedVolume )
		QtYabause::volatileSettings()->removeValue( "Sound/Override/Volume" );

	// cartridge/memory
	int currentCart = s->value( "Cartridge/Type").toInt();
	int newCart = cbCartridge->itemData( cbCartridge->currentIndex() ).toInt();
	if ( currentCart != newCart) {
		if (currentCart != CART_ROMSTV) {
			s->setValue( "Cartridge/LastCart", currentCart);
		}
		if ((currentCart == CART_ROMSTV) || (newCart == CART_ROMSTV)) {
			yabsys.isReloadingImage = 2;
		}
	}
	s->setValue( "Cartridge/Type", cbCartridge->itemData( cbCartridge->currentIndex() ).toInt() );
	s->setValue(getCartridgePathSettingsKey(), leCartridge->text() );
	s->setValue( "Cartridge/ModemIP", leCartridgeModemIP->text() );
	s->setValue( "Cartridge/ModemPort", leCartridgeModemPort->text() );
	if (s->value( "Cartridge/STVGame").toString() != cbSTVGame->currentData().toString()) {
		yabsys.isReloadingImage = 2;
	}
  s->setValue( "Cartridge/STVGame", cbSTVGame->currentData().toString() );
  s->setValue( "Cartridge/STVGameName", cbSTVGame->currentText() );
	s->setValue( "Memory/Path", leMemory->text() );
	s->setValue( "MpegROM/Path", leMpegROM->text() );
  s->setValue("Memory/ExtendMemory", checkBox_extended_internal_backup->isChecked());
	s->setValue( "CommPort/FloppyEnabled", cbFloppyEnabled->isChecked() );
	s->setValue( "CommPort/FloppyFolder", leFloppyFolder->text() );
	s->setValue( "CommPort/FloppyWriteProtect", cbFloppyWriteProtect->isChecked() );
	if ( CameraCapture::available() )
		s->setValue( "PrintClub/Camera", cbCamera->currentData().toString() );
	s->setValue("Cartridge/Path", leCartridge->text());

	// input
	s->setValue( "Input/PerCore", cbInput->itemData( cbInput->currentIndex() ).toInt() );
	s->setValue( "Input/GunMouseSensitivity", sGunMouseSensitivity->value() );

	// advanced
	s->setValue( "STV/Region", cbRegion->itemData( cbRegion->currentIndex() ).toString() );
	s->setValue( "Advanced/SH2Interpreter", cbSH2Interpreter->itemData( cbSH2Interpreter->currentIndex() ).toInt() );
   s->setValue("Advanced/68kCore", cb68kCore->itemData(cb68kCore->currentIndex()).toInt());

	// shortcuts
	applyShortcuts();
	s->beginGroup("Shortcuts");
	auto const actions = parentActions();
	for ( auto const * const action : actions )
	{
		if (action->text().isEmpty() || !action->isShortcutVisibleInContextMenu())
			continue;

		// English text as key, whatever the UI language (see QtYabause::sourceText)
		s->setValue(QtYabause::sourceText(action), action->shortcut().toString());
	}
	s->endGroup();

	// debug
	s->setValue( "Debug/Addr2Line", leAddr2Line->text() );
	s->setValue( "Debug/ElfFile", leElfFile->text() );
	s->setValue( "Rewind/Enabled", cbRewind->isChecked() );
	s->setValue( "Rewind/Interval", sbRewindInterval->value() );
	s->setValue( "Rewind/Seconds", sbRewindSeconds->value() );
	s->setValue( "Rewind/MemoryMB", sbRewindMemory->value() );
	s->setValue( "Debug/GdbStubEnabled", cbGdbStub->isChecked() );
	s->setValue( "Debug/GdbStubPort", sbGdbPort->value() );
	s->setValue( "Debug/GdbStubRemote", cbGdbRemote->isChecked() );
	s->setValue( "Debug/TraceEnabled", cbSH2Trace->isChecked() );
	s->setValue( "Debug/TraceFile", leTraceFile->text() );
	s->setValue( "Debug/TraceOptions", leTraceOpts->text() );
	QtYabause::updateTitle();
}

void UISettings::updateSwapModeWidgets()
{
	const int mode = cbSwapMode->itemData(cbSwapMode->currentIndex()).toInt();
	cbLowLatencyPresent->setEnabled(mode != YabauseGL::SwapOff);
}


/* ---------------------------------------------------------------------------
 * User shader presets (Video page). The loader is in ogl_userfx.c; everything
 * called here is plain file and parsing work, no OpenGL.
 * ------------------------------------------------------------------------- */

/* Fills the combo with the presets of the shaders folders. Bare .glsl files
 * are listed only at the top of a folder: inside a sub folder they are most
 * likely the passes of a .kfx preset. `select` is a full path; a file from
 * elsewhere (Browse...) is added to the list. */
void UISettings::refreshUserShaderList( const QString& select )
{
	const bool wasBusy = mUserShaderBusy;
	mUserShaderBusy = true;
	cbUserShader->clear();
	cbUserShader->addItem( QtYabause::translate( "(none)" ), QString() );

	QMap<QString, QString> found; // label -> full path, sorted by label
	foreach ( const QString& folder, userShaderFolders() )
	{
		const QDir top( folder );
		if ( !top.exists() )
			continue;
		QDirIterator it( folder, QStringList() << "*.kfx" << "*.glsl", QDir::Files, QDirIterator::Subdirectories );
		while ( it.hasNext() )
		{
			const QFileInfo fi( it.next() );
			const bool direct = ( fi.absolutePath() == top.absolutePath() );
			if ( !direct && fi.suffix().compare( "kfx", Qt::CaseInsensitive ) != 0 )
				continue;
			const QString label = top.relativeFilePath( fi.absoluteFilePath() );
			if ( !found.contains( label ) )
				found.insert( label, fi.absoluteFilePath() );
		}
	}
	for ( QMap<QString, QString>::const_iterator i = found.constBegin(); i != found.constEnd(); ++i )
		cbUserShader->addItem( i.key(), i.value() );

	if ( !select.isEmpty() && cbUserShader->findData( select ) < 0 )
		cbUserShader->addItem( QFileInfo( select ).fileName(), select );
	const int idx = cbUserShader->findData( select );
	cbUserShader->setCurrentIndex( idx < 0 ? 0 : idx );
	mUserShaderBusy = wasBusy;
}

void UISettings::updateUserShaderStatus()
{
	const QString path = cbUserShader->itemData( cbUserShader->currentIndex() ).toString();
	if ( path.isEmpty() )
	{
		lUserShaderStatus->setText( QtYabause::translate( "No preset selected." ) );
		return;
	}
	const QString msg = QString::fromLocal8Bit( YglUserFxGetStatus() );
	const int n = YglUserFxGetPassCount();
	if ( n > 0 && msg == "ok" )
		lUserShaderStatus->setText( QString( "%1: %2 pass(es). %3" ).arg( QString::fromUtf8( YglUserFxGetName() ) ).arg( n )
			.arg( QtYabause::translate( "Compile errors are written to the log." ) ) );
	else
		lUserShaderStatus->setText( msg );
}

/* One spin box per "#pragma parameter" of the preset. A change is applied to
 * the picture at once. */
void UISettings::rebuildUserShaderParams()
{
	QGridLayout* const gl = glUserShaderParams;
	while ( QLayoutItem* item = gl->takeAt( 0 ) )
	{
		delete item->widget();
		delete item;
	}
	const int count = YglUserFxGetParamCount();
	for ( int i = 0; i < count; i++ )
	{
		YglUserFxParam p;
		if ( YglUserFxGetParam( i, &p ) != 0 )
			continue;
		int dec = 0;
		double a = p.step, b = p.def;
		while ( dec < 6 && ( qAbs( a - qRound( a ) ) > 1e-4 || qAbs( b - qRound( b ) ) > 1e-4 ) )
		{
			a *= 10.0;
			b *= 10.0;
			dec++;
		}
		QLabel* const label = new QLabel( QString::fromUtf8( p.label ) );
		QDoubleSpinBox* const sb = new QDoubleSpinBox;
		sb->setDecimals( dec );
		sb->setRange( p.min, p.max );
		sb->setSingleStep( p.step );
		sb->setValue( p.value );
		sb->setToolTip( QString::fromLatin1( p.name ) );
		const QByteArray name( p.name );
		connect( sb, static_cast<void ( QDoubleSpinBox::* )( double )>( &QDoubleSpinBox::valueChanged ), this,
			[name]( double v ) { YglUserFxSetParamValue( name.constData(), (float)v ); } );
		gl->addWidget( label, i, 0 );
		gl->addWidget( sb, i, 1 );
	}
	gl->setColumnStretch( 0, 1 );
	pbUserShaderReset->setEnabled( count > 0 );
	updateUserShaderStatus();
	// the shaders are compiled by the next frame: show its verdict a moment later
	QTimer::singleShot( 800, this, [this]() { if ( isVisible() ) updateUserShaderStatus(); } );
}

void UISettings::applyUserShaderPreset()
{
	const QByteArray path = QFile::encodeName( cbUserShader->itemData( cbUserShader->currentIndex() ).toString() );
	YglUserFxSetPreset( path.constData() );
	rebuildUserShaderParams();
}

void UISettings::loadUserShaderSettings( const Settings* s )
{
	// the values first: they apply whatever the order of the next calls
	YglUserFxSetParamsSpec( s->value( "Video/UserShaderParams" ).toString().toLatin1().constData() );
	refreshUserShaderList( s->value( "Video/UserShaderPreset" ).toString() );
	applyUserShaderPreset();
	cardUserShader->setEnabled( cbFilterMode->itemData( cbFilterMode->currentIndex() ).toInt() == AA_USER_SHADER );
}

void UISettings::saveUserShaderSettings( Settings* s ) const
{
	char spec[2048];
	YglUserFxGetParamsSpec( spec, sizeof( spec ) );
	s->setValue( "Video/UserShaderPreset", cbUserShader->itemData( cbUserShader->currentIndex() ).toString() );
	s->setValue( "Video/UserShaderParams", QString::fromLatin1( spec ) );
}

void UISettings::accept()
{
	saveSettings();
	QDialog::accept();
}

QString UISettings::getCartridgePathSettingsKey(int cartridgeType) const
{
	// selectedCartridgeType and cartridgeType are CART_* values, not combo indexes
	auto name = cartridgeItem(selectedCartridgeType).Name;
	if (cartridgeType != -1)
	{
		name = cartridgeItem(cartridgeType).Name;
	}
	name = name.remove(' ');
	return "Cartridge/Path/" + name;
}
