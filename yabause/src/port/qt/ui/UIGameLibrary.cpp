/*  Copyright 2026 Kronos contributors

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
    Foundation, Inc., 51 Franklin Street, Fifth Floor, Boston, MA  02110-1301  USA
*/
#include "UIGameLibrary.h"
#include "../CommonDialogs.h"
#include "../QtYabause.h"
#include "../Settings.h"
#include "../VolatileSettings.h"

#include <QApplication>
#include <QComboBox>
#include <QDateTime>
#include <QDir>
#include <QDirIterator>
#include <QFile>
#include <QFileInfo>
#include <QHBoxLayout>
#include <QLineEdit>
#include <QListWidget>
#include <QMenu>
#include <QMessageBox>
#include <QPainter>
#include <QProgressDialog>
#include <QPushButton>
#include <QRegExp>
#include <QShortcut>
#include <QTextCodec>
#include <QVBoxLayout>

#include <algorithm>

extern "C" {
#include "stv.h"
}

#define LIBRARY_MAX 2000

static const QSize COVER_SIZE( 120, 180 );
static const QSize THUMB_SIZE( 192, 144 );

namespace
{
	void store( const QList<GameLibrary::Entry>& list )
	{
		Settings* s = QtYabause::settings();
		s->remove( "Library/Games" );
		s->beginWriteArray( "Library/Games", list.size() );
		for ( int i = 0; i < list.size(); i++ )
		{
			s->setArrayIndex( i );
			s->setValue( "Path", list.at( i ).path );
			s->setValue( "Serial", list.at( i ).serial );
			s->setValue( "Title", list.at( i ).title );
			s->setValue( "Cover", list.at( i ).cover );
			s->setValue( "Dir", list.at( i ).dir );
			s->setValue( "Played", list.at( i ).played );
		}
		s->endArray();
		s->sync();
	}

	QPixmap fitted( const QPixmap& source, const QSize& size )
	{
		QPixmap out( size );
		out.fill( Qt::transparent );
		const QPixmap scaled = source.scaled( size, Qt::KeepAspectRatio, Qt::SmoothTransformation );
		QPainter p( &out );
		p.drawPixmap( ( size.width() - scaled.width() ) / 2, ( size.height() - scaled.height() ) / 2, scaled );
		return out;
	}

	QPixmap drawnCase( const QSize& size, const QString& heading, const QString& text )
	{
		QPixmap out( size );
		out.fill( Qt::transparent );
		QPainter p( &out );
		p.setRenderHint( QPainter::Antialiasing );
		p.setPen( QColor( 90, 100, 120 ) );
		p.setBrush( QColor( 38, 44, 56 ) );
		p.drawRoundedRect( QRectF( 0.5, 0.5, size.width() - 1, size.height() - 1 ), 8, 8 );
		QFont f = p.font();
		f.setBold( true );
		p.setFont( f );
		p.setPen( Qt::white );
		p.drawText( QRect( 6, 10, size.width() - 12, size.height() / 3 ), Qt::AlignCenter | Qt::TextWrapAnywhere, heading );
		f.setBold( false );
		p.setFont( f );
		p.setPen( QColor( 190, 200, 215 ) );
		p.drawText( QRect( 8, size.height() / 3 + 12, size.width() - 16, size.height() * 2 / 3 - 20 ), Qt::AlignHCenter | Qt::AlignTop | Qt::TextWordWrap, text );
		return out;
	}

	QListWidget* makeGrid( QWidget* parent, const QSize& icon, const QSize& cell )
	{
		QListWidget* list = new QListWidget( parent );
		list->setViewMode( QListView::IconMode );
		list->setIconSize( icon );
		list->setGridSize( cell );
		list->setResizeMode( QListView::Adjust );
		list->setMovement( QListView::Static );
		list->setWordWrap( true );
		list->setTextElideMode( Qt::ElideNone );
		return list;
	}
}

bool GameLibrary::Entry::exists() const
{
	return isSTV() ? QDir( dir ).exists() : QFile::exists( path );
}

QList<GameLibrary::Entry> GameLibrary::all()
{
	QList<Entry> list;
	Settings* s = QtYabause::settings();
	const int count = s->beginReadArray( "Library/Games" );
	for ( int i = 0; i < count && i < LIBRARY_MAX; i++ )
	{
		s->setArrayIndex( i );
		Entry e;
		e.path = s->value( "Path" ).toString();
		e.serial = s->value( "Serial" ).toString();
		e.title = s->value( "Title" ).toString();
		e.cover = s->value( "Cover" ).toString();
		e.dir = s->value( "Dir" ).toString();
		e.played = s->value( "Played", true ).toBool();
		if ( !e.path.isEmpty() )
			list << e;
	}
	s->endArray();
	return list;
}

QList<GameLibrary::Entry> GameLibrary::recent()
{
	QList<Entry> list;
	foreach ( const Entry& e, all() )
		if ( e.played )
			list << e;
	return list;
}

void GameLibrary::add( const Entry& game )
{
	if ( game.path.isEmpty() )
		return;
	QList<Entry> list = all();
	Entry e = game;
	e.played = true;
	for ( int i = list.size() - 1; i >= 0; i-- )
		if ( list.at( i ).path == e.path )
		{
			e.cover = list.at( i ).cover;
			list.removeAt( i );
		}
	list.prepend( e );
	while ( list.size() > LIBRARY_MAX )
		list.removeLast();
	store( list );
}

int GameLibrary::addScanned( const QList<Entry>& found )
{
	QList<Entry> list = all();
	QStringList known;
	foreach ( const Entry& e, list )
		known << e.path;
	int added = 0;
	foreach ( Entry e, found )
	{
		if ( known.contains( e.path ) || list.size() >= LIBRARY_MAX )
			continue;
		e.played = false;
		known << e.path;
		list << e;
		added++;
	}
	if ( added )
		store( list );
	return added;
}

bool GameLibrary::readHeader( const QString& file, QString& serial, QString& title, QString* discInfo )
{
	const QFileInfo fi( file );
	const QString suffix = fi.suffix().toLower();
	QString data = file;
	if ( suffix == "cue" )
	{
		QFile cue( file );
		if ( !cue.open( QIODevice::ReadOnly ) )
			return false;
		const QString text = QString::fromUtf8( cue.read( 65536 ) );
		QRegExp rx( "FILE\\s+(?:\"([^\"]+)\"|(\\S+))", Qt::CaseInsensitive );
		if ( rx.indexIn( text ) < 0 )
			return false;
		const QString track = rx.cap( 1 ).isEmpty() ? rx.cap( 2 ) : rx.cap( 1 );
		data = fi.absoluteDir().absoluteFilePath( track );
		if ( !QFile::exists( data ) )
		{
			/* sheet written in the local code page, not in UTF-8 */
			cue.seek( 0 );
			if ( rx.indexIn( QString::fromLocal8Bit( cue.read( 65536 ) ) ) >= 0 )
				data = fi.absoluteDir().absoluteFilePath( rx.cap( 1 ).isEmpty() ? rx.cap( 2 ) : rx.cap( 1 ) );
		}
	}
	else if ( suffix == "ccd" )
		data = fi.absolutePath() + "/" + fi.completeBaseName() + ".img";
	else if ( suffix == "mds" )
		data = fi.absolutePath() + "/" + fi.completeBaseName() + ".mdf";
	else if ( suffix == "chd" )
		return false;
	QFile f( data );
	if ( !f.open( QIODevice::ReadOnly ) )
		return false;
	const QByteArray head = f.read( 65536 );
	/* system ID: offset 0 of a 2048 byte sector, 16 of a raw one */
	const int ip = head.indexOf( "SEGA SEGASATURN " );
	if ( ip < 0 || head.size() < ip + 0xD0 )
		return false;
	/* product number (+20h, 10 bytes), up to the first space as in cs2.c */
	serial = QString::fromLatin1( head.mid( ip + 0x20, 10 ) ).simplified().section( ' ', 0, 0 );
	if ( discInfo ) // device information (+38h, 8 bytes), as in cs2.c
		*discInfo = QString::fromLatin1( head.mid( ip + 0x38, 8 ) ).trimmed();
	QByteArray name = head.mid( ip + 0x60, 112 );
	name = QByteArray( name.constData() ); // stops at a zero byte
	QTextCodec* codec = QTextCodec::codecForName( "Shift-JIS" );
	title = ( codec ? codec->toUnicode( name ) : QString::fromLatin1( name ) ).simplified();
	return true;
}

/* "Disc 1", "(disk 2)", "CD3"... in a file or folder name */
static QRegExp discInName()
{
	return QRegExp( "((?:disc|disk|cd)[ _-]*)([1-9])(?![0-9])", Qt::CaseInsensitive );
}

bool GameLibrary::discNumber( const QString& file, int& number, int& count )
{
	QString serial, title, info;
	if ( readHeader( file, serial, title, &info ) )
	{
		QRegExp rx( "CD-([0-9])/([0-9])" );
		if ( rx.indexIn( info ) >= 0 )
		{
			number = rx.cap( 1 ).toInt();
			count = rx.cap( 2 ).toInt();
			return count > 1;
		}
	}
	QRegExp rx = discInName();
	if ( rx.lastIndexIn( QFileInfo( file ).completeBaseName() ) < 0 )
		return false;
	number = rx.cap( 2 ).toInt();
	count = 0;
	return true;
}

QString GameLibrary::nextDisc( const QString& file )
{
	int number = 0, count = 0;
	if ( !discNumber( file, number, count ) )
		return QString();
	const QFileInfo current( file );
	QString serial, title;
	const bool header = readHeader( file, serial, title );
	/* wanted: the following one, then the first one */
	foreach ( int wanted, QList<int>() << number + 1 << 1 )
	{
		if ( wanted == number || ( count > 0 && wanted > count ) )
			continue;
		/* same name with the other number, in a folder named the same way */
		QRegExp rx = discInName();
		QString name = current.fileName();
		const int at = rx.lastIndexIn( current.completeBaseName() );
		if ( at >= 0 )
		{
			name.replace( at + rx.cap( 1 ).size(), 1, QString::number( wanted ) );
			QString folder = current.absolutePath();
			if ( QFile::exists( folder + "/" + name ) )
				return folder + "/" + name;
			QDir dir( folder );
			QString base = dir.dirName();
			const int in = rx.lastIndexIn( base );
			if ( in >= 0 && dir.cdUp() )
			{
				base.replace( in + rx.cap( 1 ).size(), 1, QString::number( wanted ) );
				const QString other = dir.absoluteFilePath( base + "/" + name );
				if ( QFile::exists( other ) )
					return other;
			}
		}
		if ( !header || serial.isEmpty() || count == 0 )
			continue;
		/* same product number: images of the folder, then of the library */
		QStringList candidates;
		foreach ( const QFileInfo& fi, current.absoluteDir().entryInfoList( QStringList() << "*.cue" << "*.ccd" << "*.mds" << "*.iso", QDir::Files, QDir::Name ) )
			candidates << fi.absoluteFilePath();
		foreach ( const Entry& e, all() )
			if ( !e.isSTV() && e.serial == serial )
				candidates << e.path;
		foreach ( const QString& candidate, candidates )
		{
			QString otherSerial, otherTitle;
			int n = 0, m = 0;
			if ( candidate != current.absoluteFilePath() && readHeader( candidate, otherSerial, otherTitle )
				&& otherSerial == serial && discNumber( candidate, n, m ) && n == wanted && m == count )
				return candidate;
		}
	}
	return QString();
}

void GameLibrary::remove( const QString& path )
{
	QList<Entry> list = all();
	for ( int i = list.size() - 1; i >= 0; i-- )
		if ( list.at( i ).path == path )
			list.removeAt( i );
	store( list );
}

void GameLibrary::setCover( const QString& path, const QString& cover )
{
	QList<Entry> list = all();
	for ( int i = 0; i < list.size(); i++ )
		if ( list.at( i ).path == path )
			list[i].cover = cover;
	store( list );
}

void GameLibrary::removeMissing()
{
	QList<Entry> list = all();
	for ( int i = list.size() - 1; i >= 0; i-- )
		if ( !list.at( i ).exists() )
			list.removeAt( i );
	store( list );
}

void GameLibrary::clear()
{
	store( QList<Entry>() );
}

QString GameLibrary::coversDir()
{
	return getDataDirPath() + "/covers";
}

QString GameLibrary::label( const Entry& e )
{
	const QString name = e.title.isEmpty() ? QFileInfo( e.path ).completeBaseName() : e.title;
	if ( e.isSTV() )
		return QString( "%1 [ST-V]" ).arg( name );
	return e.serial.isEmpty() ? name : QString( "%1 [%2]" ).arg( name, e.serial );
}

QPixmap GameLibrary::cover( const Entry& e, const QSize& size )
{
	QStringList candidates;
	if ( !e.cover.isEmpty() )
		candidates << e.cover;
	QStringList bases;
	/* the product number comes from the disc: only use it as a plain name */
	if ( !e.serial.isEmpty() && !e.serial.contains( '/' ) && !e.serial.contains( '\\' ) )
		bases << coversDir() + "/" + e.serial;
	const QFileInfo fi( e.isSTV() ? e.dir + "/" + e.serial + ".zip" : e.path );
	bases << fi.absolutePath() + "/" + fi.completeBaseName();
	foreach ( const QString& base, bases )
		candidates << base + ".png" << base + ".jpg" << base + ".jpeg";
	foreach ( const QString& file, candidates )
	{
		QPixmap p;
		if ( QFile::exists( file ) && p.load( file ) )
			return fitted( p, size );
	}
	const QString name = e.title.isEmpty() ? fi.completeBaseName() : e.title;
	return drawnCase( size, e.serial.isEmpty() ? QString( "?" ) : e.serial, name );
}

QString StateThumbs::slotFile( const QString& dir, const QString& serial, int slot )
{
	/* same name as YabSaveStateSlot() */
	return QString( "%1/%2_%3.yss" ).arg( dir, serial ).arg( slot, 3, 10, QChar( '0' ) );
}

QString StateThumbs::thumbFile( const QString& stateFile )
{
	QString name = stateFile;
	if ( name.endsWith( ".yss", Qt::CaseInsensitive ) )
		name.chop( 4 );
	return name + ".png";
}

QString StateThumbs::autoFile( const QString& dir, const QString& id )
{
	return QString( "%1/%2_auto.yss" ).arg( dir, id );
}

void StateThumbs::save( const QString& stateFile, const QImage& frame )
{
	const QString file = thumbFile( stateFile );
	QFile::remove( file ); // never keep the picture of the previous state
	if ( frame.isNull() )
		return;
	frame.convertToFormat( QImage::Format_RGB32 )
		.scaled( 320, 240, Qt::KeepAspectRatio, Qt::SmoothTransformation )
		.save( file, "PNG" );
}

QPixmap StateThumbs::load( const QString& stateFile )
{
	const QFileInfo state( stateFile );
	const QFileInfo thumb( thumbFile( stateFile ) );
	QPixmap p;
	if ( state.exists() && thumb.exists() && thumb.lastModified().addSecs( 5 ) >= state.lastModified() )
		p.load( thumb.filePath() );
	return p;
}

UIGameLibrary::UIGameLibrary( QWidget* parent )
	: QDialog( parent )
{
	setWindowTitle( QtYabause::translate( "Game library" ) );
	resize( 860, 560 );

	mSearch = new QLineEdit( this );
	mSearch->setPlaceholderText( QtYabause::translate( "Search (title or product number)" ) );
	mSearch->setClearButtonEnabled( true );
	mSort = new QComboBox( this );
	mSort->addItem( QtYabause::translate( "Last played" ) );
	mSort->addItem( QtYabause::translate( "Title" ) );
	mSort->addItem( QtYabause::translate( "Product number" ) );
	mSort->setCurrentIndex( qBound( 0, QtYabause::settings()->value( "Library/Sort", 0 ).toInt(), 2 ) );
	QPushButton* discs = new QPushButton( QtYabause::translate( "Scan a disc folder..." ), this );
	QPushButton* stv = new QPushButton( QtYabause::translate( "Scan a ST-V folder..." ), this );

	mList = makeGrid( this, COVER_SIZE, QSize( 160, 240 ) );
	mList->setContextMenuPolicy( Qt::CustomContextMenu );
	mOpen = new QPushButton( QtYabause::translate( "Open" ), this );
	mCover = new QPushButton( QtYabause::translate( "Choose cover..." ), this );
	mRemove = new QPushButton( QtYabause::translate( "Remove from list" ), this );
	mClear = new QPushButton( QtYabause::translate( "Clear list" ), this );
	QPushButton* close = new QPushButton( QtYabause::translate( "Close" ), this );
	foreach ( QPushButton* b, QList<QPushButton*>() << discs << stv << mCover << mRemove << mClear << close )
		b->setAutoDefault( false );
	mOpen->setDefault( true );

	QHBoxLayout* top = new QHBoxLayout;
	top->addWidget( mSearch, 1 );
	top->addWidget( mSort );
	top->addWidget( discs );
	top->addWidget( stv );
	QHBoxLayout* buttons = new QHBoxLayout;
	buttons->addWidget( mCover );
	buttons->addWidget( mRemove );
	buttons->addWidget( mClear );
	buttons->addStretch();
	buttons->addWidget( mOpen );
	buttons->addWidget( close );
	QVBoxLayout* layout = new QVBoxLayout( this );
	layout->addLayout( top );
	layout->addWidget( mList );
	layout->addLayout( buttons );

	connect( close, &QPushButton::clicked, this, &QDialog::reject );
	connect( mOpen, &QPushButton::clicked, this, [this]{ openCurrent(); } );
	connect( mList, &QListWidget::itemActivated, this, [this]( QListWidgetItem* ){ openCurrent(); } );
	connect( mList, &QListWidget::itemSelectionChanged, this, [this]{ updateButtons(); } );
	connect( mList, &QListWidget::customContextMenuRequested, this, [this]( const QPoint& p ){ contextMenu( p ); } );
	connect( mRemove, &QPushButton::clicked, this, [this]{ removeCurrent(); } );
	connect( new QShortcut( QKeySequence::Delete, mList ), &QShortcut::activated, this, [this]{ removeCurrent(); } );
	connect( mCover, &QPushButton::clicked, this, [this]{ chooseCover(); } );
	connect( discs, &QPushButton::clicked, this, [this]{ scanDiscs(); } );
	connect( stv, &QPushButton::clicked, this, [this]{ scanSTV(); } );
	connect( mSearch, &QLineEdit::textChanged, this, [this]( const QString& ){ fill(); } );
	connect( mSort, static_cast<void (QComboBox::*)( int )>( &QComboBox::currentIndexChanged ), this, [this]( int i ){
		QtYabause::settings()->setValue( "Library/Sort", i );
		fill();
	} );
	connect( mClear, &QPushButton::clicked, this, [this]{
		if ( CommonDialogs::question( QtYabause::translate( "Clear the whole game library? No file is deleted." ) ) )
		{
			GameLibrary::clear();
			fill();
		}
	} );

	fill();
	mList->setFocus();
}

void UIGameLibrary::fill()
{
	const QString keep = currentPath();
	const QString filter = mSearch->text().trimmed();
	QList<GameLibrary::Entry> games = GameLibrary::all();
	const int sort = mSort->currentIndex();
	if ( sort > 0 )
		std::stable_sort( games.begin(), games.end(), [sort]( const GameLibrary::Entry& a, const GameLibrary::Entry& b ){
			const QString x = sort == 1 ? GameLibrary::label( a ) : a.serial;
			const QString y = sort == 1 ? GameLibrary::label( b ) : b.serial;
			return QString::localeAwareCompare( x.toLower(), y.toLower() ) < 0;
		} );
	mList->clear();
	foreach ( const GameLibrary::Entry& e, games )
	{
		if ( !filter.isEmpty() && !GameLibrary::label( e ).contains( filter, Qt::CaseInsensitive )
			&& !e.serial.contains( filter, Qt::CaseInsensitive ) )
			continue;
		const bool there = e.exists();
		QString text = GameLibrary::label( e );
		if ( !there )
			text += "\n" + QtYabause::translate( "(file missing)" );
		QListWidgetItem* it = new QListWidgetItem( QIcon( GameLibrary::cover( e, COVER_SIZE ) ), text, mList );
		it->setData( Qt::UserRole, e.path );
		it->setToolTip( QDir::toNativeSeparators( e.isSTV() ? e.dir + "/" + e.serial : e.path ) );
		it->setTextAlignment( Qt::AlignHCenter | Qt::AlignTop );
		if ( !there )
			it->setForeground( Qt::gray );
		if ( e.path == keep )
			mList->setCurrentItem( it );
	}
	if ( mList->count() && !mList->currentItem() )
		mList->setCurrentRow( 0 );
	updateButtons();
}

QString UIGameLibrary::currentPath() const
{
	QListWidgetItem* it = mList->currentItem();
	return it ? it->data( Qt::UserRole ).toString() : QString();
}

static GameLibrary::Entry entryOf( const QString& path )
{
	foreach ( const GameLibrary::Entry& e, GameLibrary::all() )
		if ( e.path == path )
			return e;
	return GameLibrary::Entry();
}

void UIGameLibrary::updateButtons()
{
	const QString path = currentPath();
	mOpen->setEnabled( !path.isEmpty() && entryOf( path ).exists() );
	mCover->setEnabled( !path.isEmpty() );
	mRemove->setEnabled( !path.isEmpty() );
	mClear->setEnabled( !GameLibrary::all().isEmpty() );
}

void UIGameLibrary::openCurrent()
{
	const GameLibrary::Entry e = entryOf( currentPath() );
	if ( e.path.isEmpty() || !e.exists() )
		return;
	mSelected = e;
	accept();
}

void UIGameLibrary::chooseCover()
{
	const QString path = currentPath();
	if ( path.isEmpty() )
		return;
	const QString file = CommonDialogs::getOpenFileName( GameLibrary::coversDir(), QtYabause::translate( "Choose a cover image" ), QtYabause::translate( "Images (*.png *.jpg *.jpeg *.bmp)" ) );
	if ( !file.isEmpty() )
	{
		GameLibrary::setCover( path, file );
		fill();
	}
}

void UIGameLibrary::removeCurrent()
{
	const QString path = currentPath();
	if ( path.isEmpty() )
		return;
	GameLibrary::remove( path );
	fill();
}

void UIGameLibrary::contextMenu( const QPoint& pos )
{
	if ( QListWidgetItem* it = mList->itemAt( pos ) )
		mList->setCurrentItem( it );
	const QString path = currentPath();
	QMenu menu( this );
	QAction* open = menu.addAction( QtYabause::translate( "Open" ) );
	QAction* cover = menu.addAction( QtYabause::translate( "Choose cover..." ) );
	QAction* remove = menu.addAction( QtYabause::translate( "Remove from list" ) );
	menu.addSeparator();
	QAction* missing = menu.addAction( QtYabause::translate( "Remove all missing games" ) );
	open->setEnabled( mOpen->isEnabled() );
	cover->setEnabled( !path.isEmpty() );
	remove->setEnabled( !path.isEmpty() );
	const QAction* chosen = menu.exec( mList->viewport()->mapToGlobal( pos ) );
	if ( chosen == open )
		openCurrent();
	else if ( chosen == cover )
		chooseCover();
	else if ( chosen == remove )
		removeCurrent();
	else if ( chosen == missing )
	{
		GameLibrary::removeMissing();
		fill();
	}
}

/* Disc images of a folder and its subfolders. .iso files are skipped in a
   folder that has a .cue, .ccd or .mds sheet (they are its tracks); .bin and
   .zip files are not scanned. */
void UIGameLibrary::scanDiscs()
{
	const QString dir = CommonDialogs::getExistingDirectory( QtYabause::settings()->value( "Library/DiscFolder" ).toString(), QtYabause::translate( "Choose a folder of disc images" ) );
	if ( dir.isEmpty() )
		return;
	QtYabause::settings()->setValue( "Library/DiscFolder", dir );

	QProgressDialog progress( QtYabause::translate( "Scanning..." ), QtYabause::translate( "Cancel" ), 0, 0, this );
	progress.setWindowModality( Qt::WindowModal );
	progress.setMinimumDuration( 300 );

	QList<GameLibrary::Entry> found;
	QDirIterator walk( dir, QStringList() << "*.cue" << "*.ccd" << "*.mds" << "*.chd" << "*.iso", QDir::Files, QDirIterator::Subdirectories );
	int n = 0;
	while ( walk.hasNext() && !progress.wasCanceled() )
	{
		const QFileInfo fi( walk.next() );
		progress.setValue( ++n );
		qApp->processEvents();
		const QString suffix = fi.suffix().toLower();
		if ( suffix == "iso" && !fi.absoluteDir().entryList( QStringList() << "*.cue" << "*.ccd" << "*.mds", QDir::Files ).isEmpty() )
			continue;
		GameLibrary::Entry e;
		e.path = fi.absoluteFilePath();
		/* compressed images are listed by name, the header is read when the
		   game is first started */
		if ( !GameLibrary::readHeader( e.path, e.serial, e.title ) && suffix != "chd" )
			continue;
		found << e;
	}
	progress.reset();
	const int added = GameLibrary::addScanned( found );
	fill();
	QMessageBox::information( this, windowTitle(), QtYabause::translate( "%1 disc images found, %2 added." ).arg( found.size() ).arg( added ) );
}

void UIGameLibrary::scanSTV()
{
	VolatileSettings* vs = QtYabause::volatileSettings();
	const QString current = vs->value( "Cartridge/Path/STVRomgame" ).toString();
	const QString dir = CommonDialogs::getExistingDirectory( current, QtYabause::translate( "Choose the ST-V ROM folder (with stvbios.zip)" ) );
	if ( dir.isEmpty() )
		return;
	QList<GameLibrary::Entry> found;
	QApplication::setOverrideCursor( Qt::WaitCursor );
	const int count = STVGetRomList( QFile::encodeName( dir ).constData(), 0 );
	for ( int i = 0; i < count; i++ )
	{
		GameLibrary::Entry e;
		e.serial = QString::fromLatin1( getSTVRomset( i ) );
		e.title = QString::fromLatin1( getSTVGameName( i ) );
		e.path = "stv:" + e.serial;
		e.dir = dir;
		found << e;
	}
	/* the list of the core is shared: give it back the configured folder */
	const QString configured = vs->value( "Cartridge/Path" ).toString();
	if ( !configured.isEmpty() && QFileInfo( configured ).isDir() )
		STVGetRomList( QFile::encodeName( configured ).constData(), 0 );
	QApplication::restoreOverrideCursor();
	const int added = GameLibrary::addScanned( found );
	fill();
	QMessageBox::information( this, windowTitle(), QtYabause::translate( "%1 ST-V games found, %2 added." ).arg( found.size() ).arg( added ) );
}

UIStateBrowser::UIStateBrowser( const QString& dir, const QString& serial, QWidget* parent )
	: QDialog( parent ), mAction( None ), mDir( dir ), mSerial( serial )
{
	setWindowTitle( QtYabause::translate( "Save states" ) );
	resize( 1090, 660 );

	mList = makeGrid( this, THUMB_SIZE, QSize( 208, 214 ) );

	mDelete = new QPushButton( QtYabause::translate( "Delete" ), this );
	mLoad = new QPushButton( QtYabause::translate( "Load" ), this );
	mSave = new QPushButton( QtYabause::translate( "Save" ), this );
	QPushButton* close = new QPushButton( QtYabause::translate( "Close" ), this );
	mDelete->setAutoDefault( false );
	mSave->setAutoDefault( false );
	close->setAutoDefault( false );
	mLoad->setDefault( true );

	QHBoxLayout* buttons = new QHBoxLayout;
	buttons->addWidget( mDelete );
	buttons->addStretch();
	buttons->addWidget( mLoad );
	buttons->addWidget( mSave );
	buttons->addWidget( close );
	QVBoxLayout* layout = new QVBoxLayout( this );
	layout->addWidget( mList );
	layout->addLayout( buttons );

	connect( close, &QPushButton::clicked, this, &QDialog::reject );
	connect( mDelete, &QPushButton::clicked, this, [this]{ deleteCurrent(); } );
	connect( new QShortcut( QKeySequence::Delete, mList ), &QShortcut::activated, this, [this]{ deleteCurrent(); } );
	connect( mLoad, &QPushButton::clicked, this, [this]{ choose( Load ); } );
	connect( mSave, &QPushButton::clicked, this, [this]{ choose( Save ); } );
	connect( mList, &QListWidget::itemActivated, this, [this]( QListWidgetItem* ){ choose( Load ); } );
	connect( mList, &QListWidget::itemSelectionChanged, this, [this]{ updateButtons(); } );

	fill( 0 );
}

/* Slots 0 to 9, then the auto save when there is one. */
void UIStateBrowser::fill( int row )
{
	mList->clear();
	for ( int i = 0; i <= 10; i++ )
	{
		const bool isAuto = i == 10;
		const QString file = isAuto ? StateThumbs::autoFile( mDir, mSerial ) : StateThumbs::slotFile( mDir, mSerial, i );
		const QFileInfo fi( file );
		if ( isAuto && !fi.exists() )
			continue;
		QPixmap p = StateThumbs::load( file );
		if ( p.isNull() )
			p = drawnCase( THUMB_SIZE, isAuto ? QString( "A" ) : QString::number( i ), fi.exists() ? QtYabause::translate( "No thumbnail" ) : QtYabause::translate( "Empty" ) );
		else
			p = fitted( p, THUMB_SIZE );
		QString text = isAuto ? QtYabause::translate( "Auto save" ) : QtYabause::translate( "Slot %1" ).arg( i );
		if ( fi.exists() )
			text += "\n" + QLocale().toString( fi.lastModified().date(), QLocale::ShortFormat )
				+ "\n" + fi.lastModified().time().toString( "HH:mm:ss" );
		QListWidgetItem* it = new QListWidgetItem( QIcon( p ), text, mList );
		it->setData( Qt::UserRole, fi.exists() );
		it->setData( Qt::UserRole + 1, isAuto ? -1 : i );
		it->setData( Qt::UserRole + 2, file );
		if ( fi.exists() )
			it->setToolTip( QDir::toNativeSeparators( file ) );
		it->setTextAlignment( Qt::AlignHCenter | Qt::AlignTop );
	}
	mList->setCurrentRow( qBound( 0, row, mList->count() - 1 ) );
	updateButtons();
}

int UIStateBrowser::slot() const
{
	QListWidgetItem* it = mList->currentItem();
	return it ? it->data( Qt::UserRole + 1 ).toInt() : 0;
}

QString UIStateBrowser::selectedFile() const
{
	QListWidgetItem* it = mList->currentItem();
	return it ? it->data( Qt::UserRole + 2 ).toString() : QString();
}

void UIStateBrowser::updateButtons()
{
	QListWidgetItem* it = mList->currentItem();
	const bool used = it && it->data( Qt::UserRole ).toBool();
	mLoad->setEnabled( used );
	mDelete->setEnabled( used );
	mSave->setEnabled( it != 0 && slot() >= 0 );
}

void UIStateBrowser::deleteCurrent()
{
	QListWidgetItem* it = mList->currentItem();
	if ( !it || !it->data( Qt::UserRole ).toBool() )
		return;
	const QString file = selectedFile();
	if ( !CommonDialogs::question( QtYabause::translate( "Delete this save state?\n%1" ).arg( QFileInfo( file ).fileName() ) ) )
		return;
	if ( !QFile::remove( file ) )
		CommonDialogs::error( QtYabause::translate( "Couldn't delete %1" ).arg( QDir::toNativeSeparators( file ) ) );
	else
		QFile::remove( StateThumbs::thumbFile( file ) );
	fill( mList->currentRow() );
}

void UIStateBrowser::choose( Action a )
{
	QListWidgetItem* it = mList->currentItem();
	if ( !it || ( a == Load && !it->data( Qt::UserRole ).toBool() ) || ( a == Save && slot() < 0 ) )
		return;
	if ( a == Save && it->data( Qt::UserRole ).toBool() &&
		!CommonDialogs::question( QtYabause::translate( "Overwrite the state of slot %1?" ).arg( slot() ) ) )
		return;
	mAction = a;
	accept();
}
