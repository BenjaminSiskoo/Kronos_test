/*	Copyright 2012-2013 Theo Berkau <cwx@cyberwarriorx.com>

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

#include "UIMemoryEditor.h"
#include "UIHexEditor.h"
#include "UIHexInput.h"
#include "UIMemorySearch.h"
#include "Settings.h"
#include "../CommonDialogs.h"
#include <QFileInfo>
#include <QFontDatabase>
#include <QRegExp>
#include <QShortcut>
#include <QSignalBlocker>
#include <cstring>

namespace {

inline QString tr_( const char *s ) { return QtYabause::translate( QString::fromUtf8( s ) ); }

}

/*****************************************************************************
 * MemorySearch
 *****************************************************************************/

MemorySearch::MemorySearch( const MemorySearchParams &p, QObject *parent )
   : QObject( parent )
{
   steps = 0;
   valid = false;
   relWidth = 1;
   matchLen = 0;
   step = 1;
   startAddress = p.start;
   endAddress = p.end;
   curAddress = p.start;

   timer = new QTimer( this );
   connect( timer, SIGNAL( timeout() ), this, SLOT( process() ) );

   /* The old search went through MappedMemorySearch(): a "hex value" was
      compared with a single byte (so 1234 never matched), the text search
      forgot its partial match on a mismatch (AAB was not found in AAAB), a
      match across two 64 KiB blocks was lost, the relative searches read
      their values in base 0 while the field asks for hexadecimal, and every
      byte was read with the side effects of a CPU read. */
   const int kind = p.type & 0x70;
   if ( kind == SEARCHHEX )
   {
      bool ok = false;
      pattern = UIHexEditorWnd::parseHexBytes( p.text, &ok );
      valid = ok;
      matchLen = pattern.size();
   }
   else if ( kind == SEARCHSTRING )
   {
      pattern = p.text.toLatin1();
      valid = !pattern.isEmpty();
      matchLen = pattern.size();
   }
   else if ( kind == SEARCHREL8BIT || kind == SEARCHREL16BIT )
   {
      relWidth = ( kind == SEARCHREL16BIT ) ? 2 : 1;
      const QStringList tokens = p.text.split( QRegExp( "[\\s,]+" ), QString::SkipEmptyParts );
      bool ok = tokens.size() >= 2;
      for ( int i = 0; i < tokens.size() && ok; i++ )
      {
         bool good = false;
         const uint v = tokens.at( i ).toUInt( &good, 16 );
         if ( !good || v > ( relWidth == 1 ? 0xFFu : 0xFFFFu ) )
            ok = false;
         else
            rel.push_back( (int)v );
      }
      valid = ok;
      matchLen = (u32)rel.size() * relWidth;
      step = relWidth;
   }
   else
   {
      const int size = 1 << ( p.type & 3 );
      const bool isSigned = ( kind == SEARCHSIGNED );
      bool ok = false;
      u32 bits = 0;
      if ( isSigned )
      {
         const qlonglong v = p.text.trimmed().toLongLong( &ok );
         const qlonglong lo = -( 1LL << ( size * 8 - 1 ) );
         const qlonglong hi = ( 1LL << ( size * 8 - 1 ) ) - 1;
         ok = ok && v >= lo && v <= hi;
         bits = (u32)v;
      }
      else
      {
         const qulonglong v = p.text.trimmed().toULongLong( &ok );
         ok = ok && v <= ( ( 1ULL << ( size * 8 ) ) - 1 );
         bits = (u32)v;
      }
      if ( ok )
      {
         /* the SH-2 and the VDPs are big-endian */
         for ( int i = size - 1; i >= 0; i-- )
            pattern.append( (char)( ( bits >> ( i * 8 ) ) & 0xFF ) );
         valid = true;
         matchLen = size;
         step = size;
      }
   }
}

MemorySearch::~MemorySearch()
{
   delete timer;
}

void MemorySearch::setRange( u32 start, u32 end )
{
   curAddress = startAddress = start;
   endAddress = end;
}

bool MemorySearch::matchesAt( const char *p ) const
{
   if ( rel.isEmpty() )
      return memcmp( p, pattern.constData(), pattern.size() ) == 0;

   int prev = 0;
   for ( int k = 0; k < rel.size(); k++ )
   {
      const u8 *q = (const u8 *)p + k * relWidth;
      const int v = ( relWidth == 1 ) ? q[0] : ( ( q[0] << 8 ) | q[1] );
      if ( k > 0 && ( v - prev ) != ( rel[k] - rel[k - 1] ) )
         return false;
      prev = v;
   }
   return true;
}

void MemorySearch::process()
{
   const quint64 chunk = 0x10000;

   if ( !valid || matchLen == 0 || curAddress > endAddress )
   {
      timer->stop();
      emit searchResult( false, false, 0 );
      return;
   }

   /* matches that start in [cur, last]; the buffer runs matchLen-1 bytes
      further so that one that straddles the end of the chunk is seen */
   const quint64 last = qMin<quint64>( endAddress, (quint64)curAddress + chunk - 1 );
   const quint64 readEnd = qMin<quint64>( endAddress, last + matchLen - 1 );
   const int n = (int)( readEnd - curAddress + 1 );
   QByteArray buf;
   buf.resize( n );
   for ( int i = 0; i < n; i++ )
      buf[i] = (char)UIHexEditorWnd::peekByte( curAddress + (u32)i );

   quint64 a = curAddress;
   if ( step > 1 )
      a = ( a + step - 1 ) / step * step;
   for ( ; a <= last; a += step )
   {
      const quint64 off = a - curAddress;
      if ( off + matchLen > (quint64)n )
         break;
      if ( matchesAt( buf.constData() + off ) )
      {
         timer->stop();
         emit searchResult( true, false, (u32)a );
         return;
      }
   }

   if ( last >= endAddress )
   {
      timer->stop();
      emit searchResult( false, false, 0 );
      return;
   }

   curAddress = (u32)( last + 1 );
   steps++;
   emit setBarValue( steps );
}

void MemorySearch::start()
{
   steps = 0;
   const quint64 span = ( endAddress >= startAddress ) ? ( (quint64)endAddress - startAddress ) : 0;
   emit setBarRange( 0, (int)( span / 0x10000 ) + 1 );
   timer->start( 0 );
}

void MemorySearch::cancel()
{
   timer->stop();
   emit searchResult( false, true, 0 );
}

/*****************************************************************************
 * UIMemoryEditor
 *****************************************************************************/

UIMemoryEditor::UIMemoryEditor( enum UIDebugCPU::PROCTYPE proc, YabauseThread *mYabauseThread, QWidget* p )
	: QDialog( p )
{
	// set up dialog
	setupUi( this );
	if ( p && !p->isFullScreen() )
		setWindowFlags( Qt::WindowMaximizeButtonHint | Qt::Sheet | Qt::WindowCloseButtonHint );

   gotoAddress = 0;
   mSearch.type = SEARCHHEX;
   mSearchTab = -1;
   mMatchLen = 1;

   /* the system fixed font: "Courier New", which the .ui asked for, is not
      installed everywhere */
   QFont mono = QFontDatabase::systemFont( QFontDatabase::FixedFont );
   mono.setPointSize( 9 );
   /* integer advances: the bytes are drawn one by one on a grid of whole pixels */
   mono.setStyleStrategy( QFont::ForceIntegerMetrics );
   saMemoryEditor->setFont( mono );
   lInfo->setFont( mono );
   lInfo->setMinimumHeight( QFontMetrics( mono ).lineSpacing() * 3 + 4 );

   cbGroup->addItem( "1", 1 );
   cbGroup->addItem( "2", 2 );
   cbGroup->addItem( "4", 4 );
   cbLine->addItem( "8", 8 );
   cbLine->addItem( "16", 16 );
   cbLine->addItem( "32", 32 );

   if (mYabauseThread->init() < 0)
   {
      saMemoryEditor->setEnabled(false);
      pbGotoAddress->setEnabled(false);
      pbSaveSelected->setEnabled(false);
	    pbSaveTab->setEnabled(false);
      pbSearchMemory->setEnabled(false);
      pbFindNext->setEnabled(false);
      pbLoadFile->setEnabled(false);
      cbGroup->setEnabled(false);
      cbLine->setEnabled(false);
   }
   else
      saMemoryEditor->setFocus();

	this->proc = proc;

	// retranslate widgets
	QtYabause::retranslateWidget( this );

   pbGotoAddress->setToolTip( "Ctrl+G" );
   pbSearchMemory->setToolTip( "Ctrl+F" );
   pbFindNext->setToolTip( "F3" );
   new QShortcut( QKeySequence( Qt::CTRL + Qt::Key_G ), this, SLOT( on_pbGotoAddress_clicked() ) );
   new QShortcut( QKeySequence( Qt::CTRL + Qt::Key_F ), this, SLOT( on_pbSearchMemory_clicked() ) );
   new QShortcut( QKeySequence( Qt::Key_F3 ), this, SLOT( on_pbFindNext_clicked() ) );
   new QShortcut( QKeySequence( Qt::ALT + Qt::Key_Left ), this, SLOT( goBack() ) );

   saMemoryEditor->restoreCursorPosition();

   {
      const QSignalBlocker b1( cbGroup );
      const QSignalBlocker b2( cbLine );
      cbGroup->setCurrentIndex( qMax( 0, cbGroup->findData( saMemoryEditor->groupSize() ) ) );
      cbLine->setCurrentIndex( qMax( 0, cbLine->findData( saMemoryEditor->bytesPerLineCount() ) ) );
   }
   const int wanted = saMemoryEditor->sizeHint().width() + 40;
   if ( width() < wanted )
      resize( wanted, height() );

   connect( saMemoryEditor, SIGNAL( cursorChanged() ), this, SLOT( updateInfo() ) );
   updateInfo();
}

void UIMemoryEditor::closeEvent(QCloseEvent* evt)
{
  saMemoryEditor->saveCursorPosition();
  QDialog::closeEvent(evt);
}

void UIMemoryEditor::accept()
{
  saMemoryEditor->saveCursorPosition();
  QDialog::accept();
}

void UIMemoryEditor::reject()
{
  saMemoryEditor->saveCursorPosition();
  QDialog::reject();
}

void UIMemoryEditor::done(int r)
{
  saMemoryEditor->saveCursorPosition();
  QDialog::done(r);
}

void UIMemoryEditor::goBack()
{
   saMemoryEditor->goBack();
}

void UIMemoryEditor::on_cbGroup_currentIndexChanged(int)
{
   on_cbLine_currentIndexChanged( 0 );
}

void UIMemoryEditor::on_cbLine_currentIndexChanged(int)
{
   saMemoryEditor->setLineLayout( cbLine->currentData().toInt(), cbGroup->currentData().toInt() );
   const int wanted = saMemoryEditor->sizeHint().width() + 40;
   if ( width() < wanted )
      resize( wanted, height() );
   saMemoryEditor->setFocus();
}

/* Address, area and the values under the cursor. Every value is read big-endian,
   as the SH-2 and the VDPs see it, without side effects. */
void UIMemoryEditor::updateInfo()
{
   UIHexEditorWnd *w = saMemoryEditor->currentWindow();
   if ( w == NULL )
      return;
   const u32 a = w->cursorByteAddress();
   QString region = UIHexEditorWnd::regionName( a );
   if ( region.isEmpty() )
      region = tr_( "unmapped" );

   QString l1 = QString( "%1  %2" ).arg( QString( "%1" ).arg( a, 8, 16, QLatin1Char( '0' ) ).toUpper() ).arg( region );
   l1 += "  |  " + tr_( "Cache-through address: %1" ).arg( QString( "%1" ).arg( a | 0x20000000, 8, 16, QLatin1Char( '0' ) ).toUpper() );
   if ( w->hasSelection() )
   {
      const u32 b = w->selectionBegin();
      const u32 e = w->selectionEndExclusive();
      l1 += "  |  " + tr_( "Selected: %1 bytes (%2-%3)" ).arg( e - b )
         .arg( QString( "%1" ).arg( b, 8, 16, QLatin1Char( '0' ) ).toUpper() )
         .arg( QString( "%1" ).arg( e - 1, 8, 16, QLatin1Char( '0' ) ).toUpper() );
   }
   if ( w->editedBytes() > 0 )
      l1 += "  |  " + tr_( "Edited bytes: %1" ).arg( w->editedBytes() );

   const u8 b8 = UIHexEditorWnd::peekByte( a );
   const u16 w16 = UIHexEditorWnd::peekWord( a );
   const u32 l32 = UIHexEditorWnd::peekLong( a );
   float f;
   memcpy( &f, &l32, sizeof( f ) );
   /* A double is 8 bytes, most significant long first: 40F00000 00000000 is
      65536.0, while its first long alone is the float 7.5. */
   const u64 l64 = ( (u64)l32 << 32 ) | UIHexEditorWnd::peekLong( a + 4 );
   double d;
   memcpy( &d, &l64, sizeof( d ) );
   QString l2 = QString( "u8 %1  s8 %2  |  u16 %3  s16 %4  |  u32 %5  s32 %6  |  %7  |  float %8" )
      .arg( b8 ).arg( (s8)b8 )
      .arg( w16 ).arg( (s16)w16 )
      .arg( l32 ).arg( (s32)l32 )
      .arg( QString( "%1" ).arg( b8, 8, 2, QLatin1Char( '0' ) ) )
      .arg( QString::number( f, 'g', 9 ) );
   /* own line: 17 digits would widen the window */
   l2 += "\n" + QString( "double (8 bytes) %1" ).arg( QString::number( d, 'g', 17 ) );

   QString l3;
   if ( UIHexEditorWnd::isShadowed( a ) )
      l3 = tr_( "Register area: shown from the emulator's copy, a real read would have side effects." );

   lInfo->setText( l1 + "\n" + l2 + ( l3.isEmpty() ? QString() : "\n" + l3 ) );
}

void UIMemoryEditor::on_pbGotoAddress_clicked()
{
   UIHexEditorWnd *w = saMemoryEditor->currentWindow();
   UIHexInput hex( w ? w->cursorByteAddress() : gotoAddress, 4, this );

   if (hex.exec() == QDialog::Accepted)
   {
      gotoAddress = hex.getValue();
      saMemoryEditor->goToAddress(gotoAddress);
      saMemoryEditor->setFocus();
   }
}

void UIMemoryEditor::on_pbSaveSelected_clicked()
{
   UIHexEditorWnd *w = saMemoryEditor->currentWindow();
   if ( w == NULL || !w->hasSelection() )
   {
      CommonDialogs::information( tr_( "Select the bytes to save first." ) );
      return;
   }
   QString fn = CommonDialogs::getSaveFileName( getDataDirPath(), QtYabause::translate( "Choose a location for binary file" ), QtYabause::translate( "Binary Files (*.bin)" ) );
   if (!fn.isEmpty() && !saMemoryEditor->saveSelected(fn))
      CommonDialogs::error( tr_( "Can't write the file." ), QtYabause::translate( "Error" ) );
}

void UIMemoryEditor::on_pbSaveTab_clicked()
{
	QString fn = CommonDialogs::getSaveFileName(getDataDirPath(), QtYabause::translate("Choose a location for binary file"), QtYabause::translate("Binary Files (*.bin)"));
	if (!fn.isEmpty() && !saMemoryEditor->saveTab(fn))
		CommonDialogs::error( tr_( "Can't write the file." ), QtYabause::translate( "Error" ) );
}

void UIMemoryEditor::on_pbLoadFile_clicked()
{
   UIHexEditorWnd *w = saMemoryEditor->currentWindow();
   if ( w == NULL )
      return;
   const QString fn = CommonDialogs::getOpenFileName( getDataDirPath(), tr_( "Choose a file to load into memory" ),
                                                      tr_( "Binary Files (*.bin);;All Files (*)" ) );
   if ( fn.isEmpty() )
      return;
   const qint64 size = QFileInfo( fn ).size();
   const qint64 n = w->loadFile( fn );
   if ( n < 0 )
      CommonDialogs::error( QtYabause::translate( "Can't read the file." ), QtYabause::translate( "Error" ) );
   else if ( n < size )
      CommonDialogs::information( tr_( "Only the first %1 bytes of the file fit and were loaded." ).arg( n ) );
   updateInfo();
   saMemoryEditor->setFocus();
}

void UIMemoryEditor::on_pbSearchMemory_clicked()
{
   UIHexEditorWnd *area = saMemoryEditor->currentWindow();
   if ( area == NULL )
      return;

   /* the range belongs to a tab: a search started in another one used the
      limits of the first */
   const int tab = saMemoryEditor->currentIndex();
   if ( mSearchTab != tab )
   {
      mSearch.start = area->getStartAddress();
      mSearch.end = area->getEndAddress();
      mSearchTab = tab;
   }

   UIMemorySearch memorySearch( this );
   memorySearch.setParameters( mSearch.type, mSearch.text, mSearch.start, mSearch.end );
   if (memorySearch.exec() == QDialog::Accepted)
   {
      bool ok;
      mSearch.type = memorySearch.cbType->itemData(memorySearch.cbType->currentIndex()).toInt();
      mSearch.text = memorySearch.leValue->text();
      mSearch.start = memorySearch.leStartAddress->text().toUInt(&ok, 16);
      mSearch.end = memorySearch.leEndAddress->text().toUInt(&ok, 16);
      runSearch();
   }
}

void UIMemoryEditor::on_pbFindNext_clicked()
{
   if ( mSearch.text.isEmpty() || mSearchTab != saMemoryEditor->currentIndex() )
   {
      on_pbSearchMemory_clicked();
      return;
   }
   runSearch();
}

void UIMemoryEditor::runSearch()
{
   UIHexEditorWnd *wnd = saMemoryEditor->currentWindow();
   if ( wnd == NULL )
      return;
   const u32 areaStart = wnd->getStartAddress();

   mWrapPass = false;
   do
   {
      MemorySearch search( mSearch );
      if ( !search.isValid() )
      {
         CommonDialogs::error( tr_( "The search value is not valid." ), QtYabause::translate( "Error" ) );
         return;
      }
      mMatchLen = search.matchLength();
      mWrapRequested = false;
      if (mWrapPass)
      {
         /* from the beginning of the area up to the first start address; the
            end is extended so that a match that starts before it is found */
         quint64 end = (quint64)mSearch.start + mMatchLen - 1;
         if (end > mSearch.end)
            end = mSearch.end;
         search.setRange(areaStart, (u32)end);
      }

      QProgressDialog progress( QtYabause::translate("Searching memory..."), QtYabause::translate("Cancel"), 0, 100, this );
      progress.setWindowModality( Qt::WindowModal );
      progress.setMinimumDuration( 0 );

      connect(&search, SIGNAL(searchResult(bool, bool, u32)), this, SLOT(searchResult(bool, bool, u32)));
      connect(this, SIGNAL(killProgressDialog()), &progress, SLOT(accept()));
      connect(&progress, SIGNAL(canceled()), &search, SLOT(cancel()));
      connect(&search, SIGNAL(setBarValue(int)), &progress, SLOT(setValue(int)));
      connect(&search, SIGNAL(setBarRange(int, int)), &progress, SLOT(setRange(int, int)));

      search.start();
      progress.exec();
      disconnect(this, SIGNAL(killProgressDialog()), &progress, SLOT(accept()));
      mWrapPass = mWrapRequested;
   } while (mWrapRequested);
}

void UIMemoryEditor::searchResult(bool found, bool cancel, u32 address)
{
   if (!cancel)
   {
      emit killProgressDialog();
      if (found)
      {
         saMemoryEditor->selectRange(address, mMatchLen);
         /* the next search continues after this match */
         mSearch.start = ( address < 0xFFFFFFFFu ) ? address + 1 : address;
      }
      else
      {
         UIHexEditorWnd *wnd = saMemoryEditor->currentWindow();
         if (!mWrapPass && mSearch.start > wnd->getStartAddress())
         {
            mWrapRequested = CommonDialogs::question(QtYabause::translate("Finished searching up to end of memory, continue from the beginning?"));
         }
         else
            CommonDialogs::error( QtYabause::translate( "No matches found." ) );
      }
   }
}
