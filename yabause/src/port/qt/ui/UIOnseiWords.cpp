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

/*! \file UIOnseiWords.cpp
	\brief See UIOnseiWords.h.
*/

#include "UIOnseiWords.h"

#include <QDialog>
#include <QLabel>
#include <QListWidget>
#include <QTimer>
#include <QVBoxLayout>
#include <QWidget>

extern "C" {
#include "onsei.h"
}

namespace
{
	/* romaji of the hiragana U+3041 to U+3093; "x" marks the small kana */
	const char * const romajiTable[] = {
		"xa", "a", "xi", "i", "xu", "u", "xe", "e", "xo", "o",
		"ka", "ga", "ki", "gi", "ku", "gu", "ke", "ge", "ko", "go",
		"sa", "za", "shi", "ji", "su", "zu", "se", "ze", "so", "zo",
		"ta", "da", "chi", "di", "xtsu", "tsu", "du", "te", "de", "to",
		"do", "na", "ni", "nu", "ne", "no", "ha", "ba", "pa", "hi",
		"bi", "pi", "fu", "bu", "pu", "he", "be", "pe", "ho", "bo",
		"po", "ma", "mi", "mu", "me", "mo", "xya", "ya", "xyu", "yu",
		"xyo", "yo", "ra", "ri", "ru", "re", "ro", "xwa", "wa", "wi",
		"we", "wo", "n" };

	/* Shift-JIS hiragana and long vowel mark, as the board receives them */
	QString wordText( const u16 * w )
	{
		QString s;
		for ( ; *w; ++w ) {
			if ( *w >= 0x829F && *w <= 0x82F1 )
				s += QChar( 0x3041 + ( *w - 0x829F ) );
			else if ( *w == 0x815B )
				s += QChar( 0x30FC );
			else
				s += QChar( '?' );
		}
		return s;
	}

	/* reading aid for who doesn't read kana */
	QString romaji( const QString & kana )
	{
		QString out;
		bool twice = false; /* small tsu: doubles the next consonant */
		for ( const QChar & c : kana ) {
			const ushort u = c.unicode();
			if ( u == 0x30FC ) {
				if ( !out.isEmpty() )
					out += out.right( 1 );
				continue;
			}
			if ( u < 0x3041 || u > 0x3093 ) {
				out += QChar( '?' );
				continue;
			}
			QString r = QString::fromLatin1( romajiTable[u - 0x3041] );
			if ( r == "xtsu" ) {
				twice = true;
				continue;
			}
			if ( r.startsWith( 'x' ) ) {
				r.remove( 0, 1 );
				if ( r.startsWith( 'y' ) && out.endsWith( 'i' ) ) {
					/* ki + small ya = kya, shi + small ya = sha */
					out.chop( 1 );
					if ( out.endsWith( "sh" ) || out.endsWith( "ch" ) || out.endsWith( 'j' ) )
						r.remove( 0, 1 );
				}
				else if ( !r.startsWith( 'y' ) && !out.isEmpty() &&
				          QString( "aiueo" ).contains( out.at( out.size() - 1 ) ) ) {
					/* fu + small a = fa */
					if ( out.endsWith( "fu" ) || out.endsWith( "vu" ) )
						out.chop( 1 );
				}
			}
			if ( twice ) {
				out += r.left( 1 );
				twice = false;
			}
			out += r;
		}
		return out;
	}

	class WordList : public QDialog
	{
	public:
		explicit WordList( QWidget * window )
			: QDialog( window, Qt::Tool ), mWindow( window ), mList( new QListWidget( this ) )
		{
			setWindowTitle( QStringLiteral( "ONSEI - Say a word" ) );
			setAttribute( Qt::WA_ShowWithoutActivating );
			QVBoxLayout * layout = new QVBoxLayout( this );
			layout->addWidget( new QLabel( QStringLiteral( "The game is listening: click the word to say." ), this ) );
			layout->addWidget( mList );
			mList->setFocusPolicy( Qt::NoFocus );
			resize( 280, 360 );
			QObject::connect( mList, &QListWidget::itemClicked, this, [this]( QListWidgetItem * item ) {
				if ( OnseiSay( item->data( Qt::UserRole ).toInt() ) == 0 )
					hide();
				mWindow->activateWindow(); /* the keyboard goes back to the game */
			} );
		}

		void fill()
		{
			mList->clear();
			const int count = OnseiWordCount();
			for ( int i = 0; i < count; i++ ) {
				const u16 * w = OnseiWord( i );
				if ( !w )
					continue;
				const QString kana = wordText( w );
				QListWidgetItem * item = new QListWidgetItem(
					QStringLiteral( "%1   (%2)" ).arg( kana, romaji( kana ) ), mList );
				item->setData( Qt::UserRole, i );
			}
			/* the game loads the accepted answers first: sorted, so that
			   the order doesn't give them away */
			mList->sortItems();
		}

	private:
		QWidget * mWindow;
		QListWidget * mList;
	};
}

void UIOnseiWords::install( QWidget * window )
{
	QTimer * timer = new QTimer( window );
	WordList * dialog = nullptr;
	bool wasListening = false;

	QObject::connect( timer, &QTimer::timeout, window, [window, dialog, wasListening]() mutable {
		const bool listening = OnseiIsListening() != 0;
		if ( listening && !wasListening ) {
			if ( !dialog )
				dialog = new WordList( window );
			dialog->fill();
			dialog->show();
		}
		else if ( !listening && wasListening && dialog )
			dialog->hide();
		wasListening = listening;
	} );
	timer->start( 100 );
}
