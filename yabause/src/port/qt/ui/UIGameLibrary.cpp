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

#include <QDateTime>
#include <QDialogButtonBox>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QHBoxLayout>
#include <QListWidget>
#include <QPainter>
#include <QPushButton>
#include <QVBoxLayout>

#define RECENT_MAX 20

static const QSize COVER_SIZE( 120, 180 );
static const QSize THUMB_SIZE( 192, 144 );

namespace
{
	void store( const QList<GameLibrary::Entry>& list )
	{
		Settings* s = QtYabause::settings();
		s->remove( "Library" );
		s->beginWriteArray( "Library/Games", list.size() );
		for ( int i = 0; i < list.size(); i++ )
		{
			s->setArrayIndex( i );
			s->setValue( "Path", list.at( i ).path );
			s->setValue( "Serial", list.at( i ).serial );
			s->setValue( "Title", list.at( i ).title );
			s->setValue( "Cover", list.at( i ).cover );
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

QList<GameLibrary::Entry> GameLibrary::recent()
{
	QList<Entry> list;
	Settings* s = QtYabause::settings();
	const int count = s->beginReadArray( "Library/Games" );
	for ( int i = 0; i < count && i < RECENT_MAX; i++ )
	{
		s->setArrayIndex( i );
		Entry e;
		e.path = s->value( "Path" ).toString();
		e.serial = s->value( "Serial" ).toString();
		e.title = s->value( "Title" ).toString();
		e.cover = s->value( "Cover" ).toString();
		if ( !e.path.isEmpty() )
			list << e;
	}
	s->endArray();
	return list;
}

void GameLibrary::add( const QString& path, const QString& serial, const QString& title )
{
	if ( path.isEmpty() )
		return;
	QList<Entry> list = recent();
	Entry e;
	e.path = path;
	e.serial = serial;
	e.title = title;
	for ( int i = list.size() - 1; i >= 0; i-- )
		if ( list.at( i ).path == path )
		{
			e.cover = list.at( i ).cover;
			list.removeAt( i );
		}
	list.prepend( e );
	while ( list.size() > RECENT_MAX )
		list.removeLast();
	store( list );
}

void GameLibrary::remove( const QString& path )
{
	QList<Entry> list = recent();
	for ( int i = list.size() - 1; i >= 0; i-- )
		if ( list.at( i ).path == path )
			list.removeAt( i );
	store( list );
}

void GameLibrary::setCover( const QString& path, const QString& cover )
{
	QList<Entry> list = recent();
	for ( int i = 0; i < list.size(); i++ )
		if ( list.at( i ).path == path )
			list[i].cover = cover;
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
	const QFileInfo fi( e.path );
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
	resize( 720, 520 );

	mList = makeGrid( this, COVER_SIZE, QSize( 160, 240 ) );
	mOpen = new QPushButton( QtYabause::translate( "Open" ), this );
	mCover = new QPushButton( QtYabause::translate( "Choose cover..." ), this );
	mRemove = new QPushButton( QtYabause::translate( "Remove from list" ), this );
	mClear = new QPushButton( QtYabause::translate( "Clear list" ), this );
	QPushButton* close = new QPushButton( QtYabause::translate( "Close" ), this );
	mOpen->setDefault( true );

	QHBoxLayout* buttons = new QHBoxLayout;
	buttons->addWidget( mCover );
	buttons->addWidget( mRemove );
	buttons->addWidget( mClear );
	buttons->addStretch();
	buttons->addWidget( mOpen );
	buttons->addWidget( close );
	QVBoxLayout* layout = new QVBoxLayout( this );
	layout->addWidget( mList );
	layout->addLayout( buttons );

	connect( close, &QPushButton::clicked, this, &QDialog::reject );
	connect( mOpen, &QPushButton::clicked, this, [this]{ openCurrent(); } );
	connect( mList, &QListWidget::itemActivated, this, [this]( QListWidgetItem* ){ openCurrent(); } );
	connect( mList, &QListWidget::itemSelectionChanged, this, [this]{ updateButtons(); } );
	connect( mRemove, &QPushButton::clicked, this, [this]{
		GameLibrary::remove( currentPath() );
		fill();
	} );
	connect( mClear, &QPushButton::clicked, this, [this]{
		if ( CommonDialogs::question( QtYabause::translate( "Clear the list of recent games?" ) ) )
		{
			GameLibrary::clear();
			fill();
		}
	} );
	connect( mCover, &QPushButton::clicked, this, [this]{
		const QString path = currentPath();
		const QString file = CommonDialogs::getOpenFileName( GameLibrary::coversDir(), QtYabause::translate( "Choose a cover image" ), QtYabause::translate( "Images (*.png *.jpg *.jpeg *.bmp)" ) );
		if ( !path.isEmpty() && !file.isEmpty() )
		{
			GameLibrary::setCover( path, file );
			fill();
		}
	} );

	fill();
}

void UIGameLibrary::fill()
{
	mList->clear();
	foreach ( const GameLibrary::Entry& e, GameLibrary::recent() )
	{
		QListWidgetItem* it = new QListWidgetItem( QIcon( GameLibrary::cover( e, COVER_SIZE ) ), GameLibrary::label( e ), mList );
		it->setData( Qt::UserRole, e.path );
		it->setToolTip( QDir::toNativeSeparators( e.path ) );
		it->setTextAlignment( Qt::AlignHCenter | Qt::AlignTop );
		if ( !QFile::exists( e.path ) )
			it->setForeground( Qt::gray );
	}
	if ( mList->count() )
		mList->setCurrentRow( 0 );
	updateButtons();
}

QString UIGameLibrary::currentPath() const
{
	QListWidgetItem* it = mList->currentItem();
	return it ? it->data( Qt::UserRole ).toString() : QString();
}

void UIGameLibrary::updateButtons()
{
	const QString path = currentPath();
	mOpen->setEnabled( !path.isEmpty() && QFile::exists( path ) );
	mCover->setEnabled( !path.isEmpty() );
	mRemove->setEnabled( !path.isEmpty() );
	mClear->setEnabled( mList->count() > 0 );
}

void UIGameLibrary::openCurrent()
{
	const QString path = currentPath();
	if ( path.isEmpty() || !QFile::exists( path ) )
		return;
	mSelected = path;
	accept();
}

UIStateBrowser::UIStateBrowser( const QString& dir, const QString& serial, QWidget* parent )
	: QDialog( parent ), mAction( None )
{
	setWindowTitle( QtYabause::translate( "Save states" ) );
	resize( 1090, 460 );

	mList = makeGrid( this, THUMB_SIZE, QSize( 208, 196 ) );
	for ( int i = 0; i < 10; i++ )
	{
		const QString file = StateThumbs::slotFile( dir, serial, i );
		const QFileInfo fi( file );
		QPixmap p = StateThumbs::load( file );
		if ( p.isNull() )
			p = drawnCase( THUMB_SIZE, QString::number( i ), fi.exists() ? QtYabause::translate( "No thumbnail" ) : QtYabause::translate( "Empty" ) );
		else
			p = fitted( p, THUMB_SIZE );
		QString text = QtYabause::translate( "Slot %1" ).arg( i );
		if ( fi.exists() )
			text += "\n" + fi.lastModified().toString( Qt::SystemLocaleShortDate );
		QListWidgetItem* it = new QListWidgetItem( QIcon( p ), text, mList );
		it->setData( Qt::UserRole, fi.exists() );
		it->setTextAlignment( Qt::AlignHCenter | Qt::AlignTop );
	}

	mLoad = new QPushButton( QtYabause::translate( "Load" ), this );
	mSave = new QPushButton( QtYabause::translate( "Save" ), this );
	QPushButton* close = new QPushButton( QtYabause::translate( "Close" ), this );
	mLoad->setDefault( true );

	QHBoxLayout* buttons = new QHBoxLayout;
	buttons->addStretch();
	buttons->addWidget( mLoad );
	buttons->addWidget( mSave );
	buttons->addWidget( close );
	QVBoxLayout* layout = new QVBoxLayout( this );
	layout->addWidget( mList );
	layout->addLayout( buttons );

	connect( close, &QPushButton::clicked, this, &QDialog::reject );
	connect( mLoad, &QPushButton::clicked, this, [this]{ choose( Load ); } );
	connect( mSave, &QPushButton::clicked, this, [this]{ choose( Save ); } );
	connect( mList, &QListWidget::itemActivated, this, [this]( QListWidgetItem* ){ choose( Load ); } );
	connect( mList, &QListWidget::itemSelectionChanged, this, [this]{ updateButtons(); } );

	mList->setCurrentRow( 0 );
	updateButtons();
}

int UIStateBrowser::slot() const
{
	return mList->currentRow();
}

void UIStateBrowser::updateButtons()
{
	QListWidgetItem* it = mList->currentItem();
	mLoad->setEnabled( it && it->data( Qt::UserRole ).toBool() );
	mSave->setEnabled( it != 0 );
}

void UIStateBrowser::choose( Action a )
{
	QListWidgetItem* it = mList->currentItem();
	if ( !it || ( a == Load && !it->data( Qt::UserRole ).toBool() ) )
		return;
	if ( a == Save && it->data( Qt::UserRole ).toBool() &&
		!CommonDialogs::question( QtYabause::translate( "Overwrite the state of slot %1?" ).arg( slot() ) ) )
		return;
	mAction = a;
	accept();
}
