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
#include <QFile>
#include "UIHexEditor.h"
#include "UIHexInput.h"
#include "Settings.h"
#include <QApplication>
#include <QClipboard>
#include <QContextMenuEvent>
#include <QFontMetrics>
#include <QKeyEvent>
#include <QMenu>
#include <QMouseEvent>
#include <QPainter>
#include <QPaintEvent>
#include <QScrollBar>
#include <cstddef>

#include "yabause.h"
#include "memory.h"
#include "cs0.h"
#include "cs2.h"
#include "scu.h"
#include "vdp1.h"
#include "vdp2.h"

/* declared in scu.c, not in scu.h */
extern "C" { extern scudspregs_struct * ScuDsp; }

namespace {

/* The VDP2 register block is read through a table of u16 in address order. */
static_assert( offsetof( Vdp2, RAMCTL ) == 0x0E && offsetof( Vdp2, COBB ) == 0x11E,
               "the VDP2 register shadow is no longer a contiguous u16 array" );

/* Most bytes an edit (fill, paste, load, delete of a selection) may touch:
   each one is kept for the undo. */
const u32 kMaxEditBytes = 0x200000;
/* Largest copy to the clipboard. */
const u32 kMaxCopyBytes = 0x400000;
/* Undo history, in groups (one per keystroke or action) and in bytes. */
const int kMaxUndoGroups = 128;
const int kMaxUndoBytes = 0x400000;

inline int textWidth( const QFontMetrics &fm, QChar c )
{
#if QT_VERSION >= QT_VERSION_CHECK(5, 11, 0)
   return fm.horizontalAdvance( c );
#else
   return fm.width( c );
#endif
}

inline QString tr_( const char *s ) { return QtYabause::translate( QString::fromUtf8( s ) ); }

struct Region
{
   u32 start;
   u32 end;
   const char *name;
};

/* Memory map of the SH-2 side (ST-097 figure 1.3, 13APR94 figure 1-3) as
   built by MappedMemoryInit(). */
const Region kRegions[] =
{
   { 0x00000000, 0x000FFFFF, "BIOS ROM" },
   { 0x00100000, 0x0017FFFF, "SMPC registers" },
   { 0x00180000, 0x001FFFFF, "Backup RAM" },
   { 0x00200000, 0x002FFFFF, "Work RAM-L" },
   { 0x00400000, 0x0041FFFF, "I/O port" },
   { 0x02000000, 0x03FFFFFF, "A-Bus CS0" },
   { 0x04000000, 0x04FFFFFF, "A-Bus CS1" },
   { 0x05800000, 0x058FFFFF, "A-Bus CS2 (CD block)" },
   { 0x05A00000, 0x05AFFFFF, "Sound RAM" },
   { 0x05B00000, 0x05BFFFFF, "SCSP registers" },
   { 0x05C00000, 0x05C7FFFF, "VDP1 VRAM" },
   { 0x05C80000, 0x05CFFFFF, "VDP1 frame buffer" },
   { 0x05D00000, 0x05D7FFFF, "VDP1 registers" },
   { 0x05E00000, 0x05EFFFFF, "VDP2 VRAM" },
   { 0x05F00000, 0x05F7FFFF, "VDP2 color RAM" },
   { 0x05F80000, 0x05FBFFFF, "VDP2 registers" },
   { 0x05FE0000, 0x05FEFFFF, "SCU registers" },
   { 0x06000000, 0x07FFFFFF, "Work RAM-H" }
};

enum ShadowKind { ShadowNone, ShadowVdp1, ShadowVdp2, ShadowCs2, ShadowScu, ShadowScspMidi };

ShadowKind shadowKind( u32 addr )
{
   addr &= 0x0FFFFFFF;
   if ( addr >= 0x05D00000 && addr < 0x05D80000 )
      return ShadowVdp1;
   if ( addr >= 0x05F80000 && addr < 0x05FC0000 )
      return ShadowVdp2;
   if ( addr >= 0x05FE0000 && addr < 0x05FF0000 )
      return ShadowScu;
   if ( addr >= 0x05800000 && addr < 0x05900000 )
   {
      /* the CD block answers in words, and not at all on an ST-V without a
         CD unit; a Netlink cartridge replaces it */
      if ( Cs2Area != NULL && !yabsys.isSTV && ( CartridgeArea == NULL || CartridgeArea->carttype != CART_NETLINK ) )
         return ShadowCs2;
      return ShadowNone;
   }
   if ( addr >= 0x05B00000 && addr < 0x05C00000 )
   {
      /* SCSP common registers 405h (MIBUF) and 407h (MOBUF) pop a MIDI byte */
      const u32 o = addr & 0xFFF;
      if ( o >= 0x400 && o <= 0x43F && ( ( o & 0x3F ) == 0x05 || ( o & 0x3F ) == 0x07 ) )
         return ShadowScspMidi;
   }
   return ShadowNone;
}

u16 vdp1RegWord( u32 o )
{
   const Vdp1 *r = Vdp1Regs;
   if ( r == NULL )
      return 0;
   switch ( o & 0xFE )
   {
      case 0x00: return r->TVMR;
      case 0x02: return r->FBCR;
      case 0x04: return r->PTMR;
      case 0x06: return r->EWDR;
      case 0x08: return r->EWLR;
      case 0x0A: return r->EWRR;
      case 0x0C: return r->ENDR;
      case 0x10: return r->EDSR;
      case 0x12: return r->LOPR;
      case 0x14: return r->COPR;
      case 0x16: /* MODR, as built by Vdp1ReadWord() */
         return 0x1000 | ( ( r->PTMR & 2 ) << 7 ) | ( ( r->FBCR & 0x1E ) << 3 ) | ( r->TVMR & 0xF );
      default: return 0;
   }
}

u16 vdp2RegWord( u32 o )
{
   o &= 0x1FE;
   if ( Vdp2Regs == NULL || o >= 0x120 )
      return 0;
   if ( o == 0x04 ) /* TVSTAT: VBLANK reads as 1 while the display is off */
   {
      const u16 t = Vdp2Regs->TVSTAT;
      return ( Vdp2Regs->TVMD & 0x8000 ) ? t : (u16)( t | 0x8 );
   }
   return ( (const u16 *)Vdp2Regs )[o >> 1];
}

u16 cs2RegWord( u32 o )
{
   switch ( o & 0x3E )
   {
      case 0x08: case 0x0A: return Cs2Area->reg.HIRQ;
      case 0x0C: case 0x0E: return Cs2Area->reg.HIRQMASK;
      case 0x18: case 0x1A: return Cs2Area->reg.CR1;
      case 0x1C: case 0x1E: return Cs2Area->reg.CR2;
      case 0x20: case 0x22: return Cs2Area->reg.CR3;
      case 0x24: case 0x26: return Cs2Area->reg.CR4;
      case 0x28: case 0x2A: return Cs2Area->reg.MPEGRGB;
      default: return 0; /* 00h-06h is the data transfer port */
   }
}

/* ST-097 register map. Only long accesses reach the SCU registers. */
u32 scuRegLong( u32 o )
{
   const Scu *s = ScuRegs;
   if ( s == NULL )
      return 0;
   switch ( o & 0xFC )
   {
      case 0x00: return s->D0R;
      case 0x04: return s->D0W;
      case 0x08: return s->D0C;
      case 0x0C: return s->D0AD;
      case 0x10: return s->D0EN;
      case 0x14: return s->D0MD;
      case 0x20: return s->D1R;
      case 0x24: return s->D1W;
      case 0x28: return s->D1C;
      case 0x2C: return s->D1AD;
      case 0x30: return s->D1EN;
      case 0x34: return s->D1MD;
      case 0x40: return s->D2R;
      case 0x44: return s->D2W;
      case 0x48: return s->D2C;
      case 0x4C: return s->D2AD;
      case 0x50: return s->D2EN;
      case 0x54: return s->D2MD;
      case 0x60: return s->DSTP;
      case 0x7C: return s->DSTA;
      case 0x80: /* PPAF: a read clears V and E, not this */
         return ScuDsp ? ( ScuDsp->ProgControlPort.all & 0x00FD00FF ) : 0;
      case 0x84: return s->PPD;
      case 0x88: return s->PDA;
      case 0x8C: /* PDD: a read advances the address, not this */
         if ( ScuDsp && !ScuDsp->ProgControlPort.part.EX )
            return ScuDsp->MD[ScuDsp->DataRamPage & 3][ScuDsp->DataRamReadAddress & 0x3F];
         return 0;
      case 0x90: return s->T0C;
      case 0x94: return s->T1S;
      case 0x98: return s->T1MD;
      case 0xA0: return s->IMS;
      case 0xA4: return s->IST;
      case 0xA8: return s->AIACK & 0x1;
      case 0xB0: return s->ASR0;
      case 0xB4: return s->ASR1;
      case 0xB8: return s->AREF;
      case 0xC4: return s->RSEL;
      case 0xC8: return s->VER;
      default: return 0;
   }
}

bool shadowByte( u32 addr, u8 *out )
{
   addr &= 0x0FFFFFFF;
   switch ( shadowKind( addr ) )
   {
      case ShadowVdp1:
      {
         const u16 w = vdp1RegWord( addr );
         *out = ( addr & 1 ) ? ( w & 0xFF ) : ( w >> 8 );
         return true;
      }
      case ShadowVdp2:
      {
         const u16 w = vdp2RegWord( addr );
         *out = ( addr & 1 ) ? ( w & 0xFF ) : ( w >> 8 );
         return true;
      }
      case ShadowCs2:
      {
         const u16 w = cs2RegWord( addr );
         *out = ( addr & 1 ) ? ( w & 0xFF ) : ( w >> 8 );
         return true;
      }
      case ShadowScu:
      {
         const u32 l = scuRegLong( addr );
         *out = (u8)( l >> ( ( 3 - ( addr & 3 ) ) * 8 ) );
         return true;
      }
      case ShadowScspMidi:
         *out = 0;
         return true;
      default:
         return false;
   }
}

/* Splits text such as "DE AD be ef", "0xDEAD,0xBEEF" or "dead" into bytes.
   A token with an odd number of digits gets a leading zero. */
QByteArray parseHex( const QString &text, bool *ok )
{
   QByteArray out;
   QString tok;
   bool good = true;
   QString t = text;
   t.replace( QLatin1String( "0x" ), QLatin1String( " " ), Qt::CaseInsensitive );
   for ( int i = 0; i <= t.size() && good; i++ )
   {
      const QChar c = ( i < t.size() ) ? t.at( i ) : QChar( ' ' );
      const ushort u = c.unicode();
      const bool hex = ( u >= '0' && u <= '9' ) || ( u >= 'a' && u <= 'f' ) || ( u >= 'A' && u <= 'F' );
      if ( hex )
         tok += c;
      else if ( c.isSpace() || c == QLatin1Char( ',' ) || c == QLatin1Char( ';' ) || c == QLatin1Char( ':' ) || c == QLatin1Char( '-' ) )
      {
         if ( tok.size() & 1 )
            tok.prepend( QLatin1Char( '0' ) );
         for ( int k = 0; k < tok.size(); k += 2 )
            out.append( (char)tok.mid( k, 2 ).toUInt( 0, 16 ) );
         tok.clear();
      }
      else
         good = false;
   }
   if ( ok )
      *ok = good && !out.isEmpty();
   return ( good && !out.isEmpty() ) ? out : QByteArray();
}

}

/*****************************************************************************
 * side-effect free access
 *****************************************************************************/

u8 UIHexEditorWnd::peekByte( u32 addr )
{
   addr &= 0x0FFFFFFF;
   u8 v;
   if ( shadowByte( addr, &v ) )
      return v;
   return DMAMappedMemoryReadByte( addr );
}

u16 UIHexEditorWnd::peekWord( u32 addr )
{
   return (u16)( ( peekByte( addr ) << 8 ) | peekByte( addr + 1 ) );
}

u32 UIHexEditorWnd::peekLong( u32 addr )
{
   return ( (u32)peekWord( addr ) << 16 ) | peekWord( addr + 2 );
}

bool UIHexEditorWnd::isShadowed( u32 addr )
{
   return shadowKind( addr ) != ShadowNone;
}

QByteArray UIHexEditorWnd::parseHexBytes( const QString &text, bool *ok )
{
   return parseHex( text, ok );
}

QString UIHexEditorWnd::regionName( u32 addr )
{
   addr &= 0x0FFFFFFF;
   for ( size_t i = 0; i < sizeof( kRegions ) / sizeof( kRegions[0] ); i++ )
      if ( addr >= kRegions[i].start && addr <= kRegions[i].end )
         return QString::fromLatin1( kRegions[i].name );
   return QString();
}

/* The registers of the VDP, of the SCU and of the CD block do not take byte
   writes: a VDP1 or VDP2 register is written by word (STTECH10 no. 3 for the
   VDP1), the SCU by long. The byte is merged into the word or long that the
   shadow gives, so that the other bytes keep their value. */
void UIHexEditorWnd::writeRaw( u32 addr, u8 val )
{
   addr &= 0x0FFFFFFF;
   switch ( shadowKind( addr ) )
   {
      case ShadowVdp1:
      case ShadowVdp2:
      {
         const u32 a = addr & ~1u;
         u16 w = peekWord( a );
         if ( addr & 1 )
            w = (u16)( ( w & 0xFF00 ) | val );
         else
            w = (u16)( ( w & 0x00FF ) | ( val << 8 ) );
         DMAMappedMemoryWriteWord( a, w );
         break;
      }
      case ShadowScu:
      {
         const u32 a = addr & ~3u;
         const int shift = ( 3 - ( addr & 3 ) ) * 8;
         u32 l = peekLong( a );
         l = ( l & ~( 0xFFu << shift ) ) | ( (u32)val << shift );
         DMAMappedMemoryWriteLong( a, l );
         break;
      }
      default:
         DMAMappedMemoryWriteByte( addr, val );
         break;
   }
}

/*****************************************************************************
 * UIHexEditor: the tabs
 *****************************************************************************/

UIHexEditor::UIHexEditor( QWidget* p )
   : QTabWidget( p ), mBytesPerLine( 16 ), mGroup( 2 )
{
   struct TabDef { const char *name; u32 start; u32 end; };
   /* Ranges follow the map built by MappedMemoryInit(). The SMPC (0010xxxx)
      used to sit at the end of the BIOS tab, with the backup RAM missing;
      the SCSP and SCU registers had no tab. VDP1 and VDP2 registers are
      listed with the 05xxxxxx addresses, not the 25xxxxxx form of the
      documents: the mirror is the same memory. */
   static const TabDef tabs[] =
   {
      { "All",       0x00000000, 0x07FFFFFF },
      { "BIOS",      0x00000000, 0x000FFFFF },
      { "SMPC",      0x00100000, 0x0017FFFF },
      { "Backup",    0x00180000, 0x001FFFFF },
      { "LWRAM",     0x00200000, 0x002FFFFF },
      { "HWRAM",     0x06000000, 0x060FFFFF },
      { "CS0",       0x02000000, 0x03FFFFFF },
      { "CS1",       0x04000000, 0x04FFFFFF },
      { "CS2",       0x05800000, 0x058FFFFF },
      { "68K RAM",   0x05A00000, 0x05AFFFFF },
      { "SCSP REG",  0x05B00000, 0x05BFFFFF },
      { "VDP1 RAM",  0x05C00000, 0x05C7FFFF },
      { "VDP1 FB",   0x05C80000, 0x05CFFFFF },
      { "VDP1 REG",  0x05D00000, 0x05D7FFFF },
      { "VDP2 RAM",  0x05E00000, 0x05EFFFFF },
      { "VDP2 CRAM", 0x05F00000, 0x05F7FFFF },
      { "VDP2 REG",  0x05F80000, 0x05FBFFFF },
      { "SCU REG",   0x05FE0000, 0x05FEFFFF }
   };
   for ( size_t i = 0; i < sizeof( tabs ) / sizeof( tabs[0] ); i++ )
   {
      UIHexEditorWnd *hexEditorWnd = new UIHexEditorWnd( this );
      hexEditorWnd->setStartAddress( tabs[i].start );
      hexEditorWnd->setEndAddress( tabs[i].end );
      addTab( hexEditorWnd, QString::fromLatin1( tabs[i].name ) );
      connect( hexEditorWnd, SIGNAL( jumpRequested( u32 ) ), this, SLOT( onJumpRequested( u32 ) ) );
      connect( hexEditorWnd, SIGNAL( backRequested() ), this, SLOT( goBackSlot() ) );
      connect( hexEditorWnd, SIGNAL( cursorChanged() ), this, SLOT( onWindowChanged() ) );
   }
   setTabPosition( QTabWidget::South );
   connect( this, SIGNAL( currentChanged( int ) ), this, SLOT( onTabChanged( int ) ) );
}

UIHexEditorWnd *UIHexEditor::currentWindow() const
{
   return qobject_cast<UIHexEditorWnd *>( currentWidget() );
}

void UIHexEditor::onWindowChanged()
{
   if ( sender() == currentWidget() )
      emit cursorChanged();
}

void UIHexEditor::onTabChanged( int )
{
   emit cursorChanged();
}

void UIHexEditor::goBackSlot()
{
   goBack();
}

void UIHexEditor::onJumpRequested( u32 address )
{
   goToAddress( address, true );
}

void UIHexEditor::goToAddress( u32 address, bool setCursor, bool recordHistory )
{
   address &= 0x0FFFFFFF;
   UIHexEditorWnd *cur = currentWindow();
   if ( cur == NULL )
      return;

   if ( recordHistory && cur->cursorByteAddress() != address )
   {
      backStack.push_back( cur->cursorByteAddress() );
      if ( backStack.size() > 64 )
         backStack.remove( 0 );
   }

   if ( !cur->contains( address ) )
   {
      /* the smallest area that holds the address */
      int best = -1;
      u32 bestSize = 0;
      for ( int i = 0; i < count(); i++ )
      {
         UIHexEditorWnd *w = qobject_cast<UIHexEditorWnd *>( widget( i ) );
         if ( w == NULL || !w->contains( address ) )
            continue;
         const u32 size = w->getEndAddress() - w->getStartAddress();
         if ( best < 0 || size < bestSize )
         {
            best = i;
            bestSize = size;
         }
      }
      if ( best >= 0 )
         setCurrentIndex( best );
   }
   currentWindow()->goToAddress( address, setCursor );
}

void UIHexEditor::selectRange( u32 start, u32 length )
{
   goToAddress( start, true, true );
   currentWindow()->selectRange( start, length );
}

void UIHexEditor::goBack()
{
   if ( backStack.isEmpty() )
      return;
   const u32 address = backStack.last();
   backStack.pop_back();
   goToAddress( address, true, false );
}

UIHexEditorWnd *UIHexEditor::wnd( int index ) const
{
   return qobject_cast<UIHexEditorWnd *>( widget( index ) );
}

void UIHexEditor::saveCursorPosition()
{
   Settings *settings = QtYabause::settings();
   settings->setValue( "Debug/MemoryEditorTab", QVariant( currentIndex() ) );
   settings->setValue( "Debug/MemoryEditorLine", QVariant( mBytesPerLine ) );
   settings->setValue( "Debug/MemoryEditorGroup", QVariant( mGroup ) );
   for ( int i = 0; i < count(); i++ )
      if ( UIHexEditorWnd *w = wnd( i ) )
         settings->setValue( QString( "Debug/MemoryEditorScroll%1" ).arg( i ), QVariant( w->scrollValue() ) );
}

void UIHexEditor::restoreCursorPosition()
{
   Settings *settings = QtYabause::settings();
   const int line = settings->value( "Debug/MemoryEditorLine", QVariant( 16 ) ).toInt();
   const int group = settings->value( "Debug/MemoryEditorGroup", QVariant( 2 ) ).toInt();
   setLineLayout( line, group );
   for ( int i = 0; i < count(); i++ )
      if ( UIHexEditorWnd *w = wnd( i ) )
         w->setScrollValue( settings->value( QString( "Debug/MemoryEditorScroll%1" ).arg( i ), QVariant( 0 ) ).toInt() );
   const int tab = settings->value( "Debug/MemoryEditorTab", QVariant( 0 ) ).toInt();
   if ( tab >= 0 && tab < count() )
      setCurrentIndex( tab );
}

u32 UIHexEditor::getStartAddress()
{
   return currentWindow()->getStartAddress();
}

u32 UIHexEditor::getEndAddress()
{
   return currentWindow()->getEndAddress();
}

bool UIHexEditor::saveSelected( QString filename )
{
   return currentWindow()->saveSelected( filename );
}

bool UIHexEditor::saveTab( QString filename )
{
   return currentWindow()->saveTab( filename );
}

int UIHexEditor::bytesPerLineCount() const
{
   return mBytesPerLine;
}

int UIHexEditor::groupSize() const
{
   return mGroup;
}

void UIHexEditor::setLineLayout( int bytesInLine, int bytesInGroup )
{
   if ( ( bytesInLine != 8 && bytesInLine != 16 && bytesInLine != 32 ) ||
        ( bytesInGroup != 1 && bytesInGroup != 2 && bytesInGroup != 4 ) )
      return;
   mBytesPerLine = bytesInLine;
   mGroup = bytesInGroup;
   for ( int i = 0; i < count(); i++ )
      if ( UIHexEditorWnd *w = wnd( i ) )
         w->setLineLayout( bytesInLine, bytesInGroup );
   updateGeometry();
}

/*****************************************************************************
 * UIHexEditorWnd
 *****************************************************************************/

UIHexEditorWnd::UIHexEditorWnd( QWidget* p )
	: QAbstractScrollArea( p )
{
   gapSizeAddrHex = 10;
   gapSizeHexText = 16;
   bytesPerLine = 16;
   bytesPerGroup = 2;
   nibblesPerGroup = bytesPerGroup * 2;
   hexCharsInLine = bytesPerLine * 2 + (bytesPerLine / bytesPerGroup) - 1;

   fontAscent = fontWidth = fontHeight = 0;
   headerHeight = yPosEdit = posAddr = posHex = posText = 0;
   hoverX = hoverY = -1;
   cursorX = cursorY = cursorTextX = cursorTextY = 0;
   blinkCursor = false;
   cursorAddr = 0;
   autoScrollDir = 0;
   selStart = selEnd = selFirst = 0;
   editDepth = 0;
   textEdit = false;
   startAddress = 0;
   endAddress = 0xFFFFFFFF;
   setAddrAreaColor(this->palette().color(QPalette::AlternateBase));

   setStartAddress(0);
   setEndAddress(0x07FFFFFF);
   adjustSettings();
   resetSelection(0);
   goToAddress(0);

   connect(verticalScrollBar(), SIGNAL(valueChanged(int)), this, SLOT(sliderUpdate(int)));

   connect(&cursorTimer, SIGNAL(timeout()), this, SLOT(updateCursor()));
   cursorTimer.setInterval(500);
   cursorTimer.start();

   connect(&autoScrollTimer, SIGNAL(timeout()), this, SLOT(autoScroll()));
   autoScrollTimer.setInterval(30);

   setMouseTracking(true);
   setFocusPolicy(Qt::StrongFocus);
}

void UIHexEditorWnd::sliderUpdate(int)
{
   setCursorPos(cursorAddr);
}

void UIHexEditorWnd::setAddrAreaColor(const QColor &color)
{
   addrAreaColor = color;
   viewport()->update();
}

void UIHexEditorWnd::setStartAddress(u32 address)
{
   startAddress = address;
   adjustSettings();
}

u32 UIHexEditorWnd::getStartAddress()
{
   return startAddress;
}

void UIHexEditorWnd::setEndAddress(u32 address)
{
   endAddress = address;
   adjustSettings();
}

u32 UIHexEditorWnd::getEndAddress()
{
   return endAddress;
}

bool UIHexEditorWnd::contains( u32 address ) const
{
   return address >= startAddress && address <= endAddress;
}

u32 UIHexEditorWnd::getAddress()
{
   return (u32)(cursorAddr >> 1);
}

void UIHexEditorWnd::setFont(const QFont &font)
{
   QWidget::setFont(font);
   adjustSettings();
   setCursorPos(cursorAddr);
}

int UIHexEditorWnd::scrollValue() const
{
   return verticalScrollBar()->value();
}

void UIHexEditorWnd::setScrollValue( int value )
{
   verticalScrollBar()->setValue( value );
   setCursorPos( clampNibble( (s64)verticalScrollBar()->value() * bytesPerLine * 2, false ) );
   resetSelection( cursorAddr );
}

void UIHexEditorWnd::setLineLayout( int bytesInLine, int bytesInGroup )
{
   if ( bytesInLine == bytesPerLine && bytesInGroup == bytesPerGroup )
      return;
   const s64 top = (s64)verticalScrollBar()->value() * bytesPerLine;
   bytesPerLine = bytesInLine;
   bytesPerGroup = bytesInGroup;
   nibblesPerGroup = bytesPerGroup * 2;
   hexCharsInLine = bytesPerLine * 2 + (bytesPerLine / bytesPerGroup) - 1;
   adjustSettings();
   verticalScrollBar()->setValue( (int)( top / bytesPerLine ) );
   setCursorPos( cursorAddr );
   updateGeometry();
   viewport()->update();
}

QSize UIHexEditorWnd::sizeHint() const
{
   const QFontMetrics fm( font() );
   const int fw = textWidth( fm, QLatin1Char( '9' ) );
   const int w = 4 + 8 * fw + 10 + ( bytesPerLine * 2 + bytesPerLine / bytesPerGroup - 1 ) * fw + 16 + ( bytesPerLine + 1 ) * fw;
   return QSize( w + verticalScrollBar()->sizeHint().width() + 2 * frameWidth(), 360 );
}

QSize UIHexEditorWnd::minimumSizeHint() const
{
   return QSize( sizeHint().width(), 120 );
}

int UIHexEditorWnd::visibleRows() const
{
   if ( fontHeight <= 0 )
      return 1;
   const int rows = ( viewport()->height() - yPosEdit ) / fontHeight;
   return rows < 1 ? 1 : rows;
}

int UIHexEditorWnd::hexX( int column ) const
{
   return posHex + ( ( column / bytesPerGroup ) * ( nibblesPerGroup + 1 ) + ( column % bytesPerGroup ) * 2 ) * fontWidth;
}

s64 UIHexEditorWnd::clampNibble( s64 pos, bool lastNibbleAllowed ) const
{
   const s64 lo = (s64)startAddress * 2;
   const s64 hi = (s64)endAddress * 2 + ( lastNibbleAllowed ? 1 : 0 );
   if ( pos < lo )
      return lo;
   if ( pos > hi )
      return hi;
   return pos;
}

void UIHexEditorWnd::goToAddress(u32 address, bool setCursor)
{
   address &= 0x0FFFFFFF;
   if ( address < startAddress )
      address = startAddress;
   if ( address > endAddress )
      address = endAddress;

   const int rows = visibleRows();
   const s64 row = address / bytesPerLine;
   const s64 top = verticalScrollBar()->value();
   if ( row < top || row >= top + rows )
   {
      /* keep a little of what comes before */
      const s64 above = rows > 4 ? 2 : 0;
      verticalScrollBar()->setValue( (int)( row > above ? row - above : 0 ) );
   }
   if (setCursor)
   {
      setCursorPos((s64)address * 2);
      resetSelection((s64)address * 2);
   }
   viewport()->update();
}

void UIHexEditorWnd::selectRange( u32 start, u32 length )
{
   if ( length == 0 || !contains( start ) )
      return;
   s64 end = (s64)start + length;
   if ( end > (s64)endAddress + 1 )
      end = (s64)endAddress + 1;
   selFirst = start;
   selStart = start;
   selEnd = end;
   setCursorPos( (s64)start * 2 );
   viewport()->update();
   emit cursorChanged();
}

void UIHexEditorWnd::saveCursorPosition()
{
   /* kept for the callers of the old widget: the tabs are saved by UIHexEditor */
}

void UIHexEditorWnd::restoreCursorPosition()
{
}

/*****************************************************************************
 * edits and undo
 *****************************************************************************/

void UIHexEditorWnd::beginEdit()
{
   if ( editDepth++ == 0 )
      curGroup.clear();
}

void UIHexEditorWnd::endEdit()
{
   if ( --editDepth > 0 )
      return;
   editDepth = 0;
   if ( curGroup.isEmpty() )
      return;
   undoStack.push_back( curGroup );
   redoStack.clear();
   curGroup.clear();

   int total = 0;
   for ( int i = 0; i < undoStack.size(); i++ )
      total += undoStack[i].size();
   while ( undoStack.size() > 1 && ( undoStack.size() > kMaxUndoGroups || total > kMaxUndoBytes ) )
   {
      total -= undoStack.first().size();
      undoStack.remove( 0 );
   }
   emit cursorChanged();
}

void UIHexEditorWnd::pokeByte( u32 addr, u8 val )
{
   if ( !contains( addr ) )
      return;
   const u8 before = peekByte( addr );
   writeRaw( addr, val );
   const u8 after = peekByte( addr );
   if ( after == before )
      return;   /* ROM, or a register that ignores the write */

   const bool grouped = ( editDepth > 0 );
   if ( !grouped )
      beginEdit();
   Edit e;
   e.addr = addr;
   e.oldValue = before;
   e.newValue = after;
   curGroup.push_back( e );

   QHash<u32, u8>::iterator it = origValues.find( addr );
   if ( it == origValues.end() )
      origValues.insert( addr, before );
   else if ( it.value() == after )
      origValues.erase( it );

   if ( !grouped )
      endEdit();
}

void UIHexEditorWnd::applyGroup( const EditGroup &group, bool undoing )
{
   for ( int n = 0; n < group.size(); n++ )
   {
      const Edit &e = undoing ? group[group.size() - 1 - n] : group[n];
      const u8 target = undoing ? e.oldValue : e.newValue;
      writeRaw( e.addr, target );
      const u8 now = peekByte( e.addr );
      QHash<u32, u8>::iterator it = origValues.find( e.addr );
      if ( it == origValues.end() )
         origValues.insert( e.addr, undoing ? e.newValue : e.oldValue );
      else if ( it.value() == now )
         origValues.erase( it );
   }
}

bool UIHexEditorWnd::undo()
{
   if ( undoStack.isEmpty() )
      return false;
   const EditGroup g = undoStack.last();
   undoStack.pop_back();
   applyGroup( g, true );
   redoStack.push_back( g );
   const u32 where = g.first().addr;
   setCursorPos( (s64)where * 2 );
   resetSelection( cursorAddr );
   ensureCursorVisible();
   viewport()->update();
   emit cursorChanged();
   return true;
}

bool UIHexEditorWnd::redo()
{
   if ( redoStack.isEmpty() )
      return false;
   const EditGroup g = redoStack.last();
   redoStack.pop_back();
   applyGroup( g, false );
   undoStack.push_back( g );
   const u32 where = g.first().addr;
   setCursorPos( (s64)where * 2 );
   resetSelection( cursorAddr );
   ensureCursorVisible();
   viewport()->update();
   emit cursorChanged();
   return true;
}

void UIHexEditorWnd::clearBytes( u32 first, u32 count )
{
   for ( u32 i = 0; i < count; i++ )
      pokeByte( first + i, 0 );
}

void UIHexEditorWnd::fillSelection( u8 value )
{
   u32 first = cursorByteAddress();
   u32 count = 1;
   if ( hasSelection() )
   {
      first = selectionBegin();
      count = selectionEndExclusive() - first;
   }
   if ( count > kMaxEditBytes )
   {
      QApplication::beep();
      return;
   }
   beginEdit();
   for ( u32 i = 0; i < count; i++ )
      pokeByte( first + i, value );
   endEdit();
   viewport()->update();
   emit cursorChanged();
}

qint64 UIHexEditorWnd::loadFile( const QString &filename )
{
   QFile f( filename );
   if ( !f.open( QIODevice::ReadOnly ) )
      return -1;
   u32 at = hasSelection() ? selectionBegin() : cursorByteAddress();
   qint64 room = (qint64)endAddress + 1 - at;
   qint64 n = f.size();
   if ( n > room )
      n = room;
   if ( n > (qint64)kMaxEditBytes )
      n = kMaxEditBytes;
   const QByteArray data = f.read( n );
   if ( data.isEmpty() )
      return 0;
   beginEdit();
   for ( int i = 0; i < data.size(); i++ )
      pokeByte( at + i, (u8)data.at( i ) );
   endEdit();
   selectRange( at, (u32)data.size() );
   return data.size();
}

/*****************************************************************************
 * painting
 *****************************************************************************/

void UIHexEditorWnd::updateCursor()
{
   if ( !hasFocus() )
      return;
   blinkCursor = !blinkCursor;
   /* only the row of the caret: the rest does not change */
   viewport()->update( QRect( 0, cursorY - 1, viewport()->width(), fontHeight + 2 ) );
}

void UIHexEditorWnd::focusInEvent( QFocusEvent *event )
{
   blinkCursor = true;
   viewport()->update();
   QAbstractScrollArea::focusInEvent( event );
}

void UIHexEditorWnd::focusOutEvent( QFocusEvent *event )
{
   autoScrollTimer.stop();
   viewport()->update();
   QAbstractScrollArea::focusOutEvent( event );
}

void UIHexEditorWnd::changeEvent( QEvent *event )
{
   QAbstractScrollArea::changeEvent( event );
   if ( event->type() == QEvent::FontChange )
   {
      adjustSettings();
      updateGeometry();
   }
   else if ( event->type() == QEvent::PaletteChange )
      addrAreaColor = palette().color( QPalette::AlternateBase );
}

void UIHexEditorWnd::adjustSettings()
{
   QSize areaSize = viewport()->size();

   fontAscent = fontMetrics().ascent();
   fontWidth = textWidth( fontMetrics(), QLatin1Char( '9' ) );
   fontHeight = fontMetrics().height();
   if ( fontWidth < 1 )
      fontWidth = 1;
   if ( fontHeight < 1 )
      fontHeight = 1;

   headerHeight = fontHeight + 2;
   yPosEdit = headerHeight + 1;
   posAddr = 4;
   posHex = posAddr + 8 * fontWidth + gapSizeAddrHex;
   posText = posHex + hexCharsInLine * fontWidth + gapSizeHexText;

   /* the last row has to be reachable: count the rows that fit under the header */
   const int rows = visibleRows();
   const int minValue = startAddress / bytesPerLine;
   int maxValue = (int)( endAddress / bytesPerLine ) - rows + 1;
   if ( maxValue < minValue )
      maxValue = minValue;
   verticalScrollBar()->setRange( minValue, maxValue );
   verticalScrollBar()->setSingleStep( 1 );
   verticalScrollBar()->setPageStep( rows );
   Q_UNUSED( areaSize );

   setCursorPos( cursorAddr );
   viewport()->update();
}

void UIHexEditorWnd::resizeEvent( QResizeEvent * )
{
   adjustSettings();
}

void UIHexEditorWnd::drawHeaderArea( QPainter *painter )
{
   const QPalette &pal = palette();
   const int cursorCol = (int)( ( cursorAddr >> 1 ) % bytesPerLine );

   painter->fillRect( QRect( 0, 0, viewport()->width(), headerHeight ), addrAreaColor );

   for ( int col = 0; col < bytesPerLine; col++ )
   {
      const int x = hexX( col );
      QColor c = pal.color( QPalette::Text );
      c.setAlpha( 170 );
      if ( col == cursorCol )
      {
         painter->fillRect( QRect( x, 0, fontWidth * 2, headerHeight ), pal.color( QPalette::Highlight ) );
         c = pal.color( QPalette::HighlightedText );
      }
      else if ( col == hoverX )
         painter->fillRect( QRect( x, 0, fontWidth * 2, headerHeight ), pal.color( QPalette::Midlight ) );
      painter->setPen( c );
      const QString label = QString( "%1" ).arg( col, 1, 16, QLatin1Char( '0' ) ).toUpper();
      painter->drawText( col < 0x10 ? x + fontWidth / 2 : x, fontAscent + 1, label );
   }
   for ( int col = 0; col < bytesPerLine; col++ )
   {
      const int x = posText + col * fontWidth;
      QColor c = pal.color( QPalette::Text );
      c.setAlpha( 170 );
      if ( col == cursorCol )
      {
         painter->fillRect( QRect( x, 0, fontWidth, headerHeight ), pal.color( QPalette::Highlight ) );
         c = pal.color( QPalette::HighlightedText );
      }
      else if ( col == hoverX )
         painter->fillRect( QRect( x, 0, fontWidth, headerHeight ), pal.color( QPalette::Midlight ) );
      painter->setPen( c );
      painter->drawText( x, fontAscent + 1, QString( "%1" ).arg( col & 0xF, 1, 16, QLatin1Char( '0' ) ).toUpper() );
   }
}

void UIHexEditorWnd::drawRows( QPainter *painter, const QRect &clip )
{
   const QPalette &pal = palette();
   const QColor normal = pal.color( QPalette::Text );
   /* the odd groups get another tint, as before, but one that follows the theme */
   const QColor hl = pal.color( QPalette::Highlight );
   QColor alt( ( normal.red() + hl.red() ) / 2, ( normal.green() + hl.green() ) / 2, ( normal.blue() + hl.blue() ) / 2 );
   const bool darkTheme = pal.color( QPalette::Base ).lightness() < 128;
   const QColor edited = darkTheme ? QColor( 255, 110, 100 ) : QColor( 200, 30, 30 );
   const QColor selBack = pal.color( QPalette::Highlight );
   const QColor selText = pal.color( QPalette::HighlightedText );
   QColor rowTint = hl;
   rowTint.setAlpha( 45 );
   QColor hoverTint = hl;
   hoverTint.setAlpha( 30 );

   const s64 top = (s64)verticalScrollBar()->value() * bytesPerLine;
   const int rows = visibleRows() + 1;
   const s64 cursorLine = ( cursorAddr >> 1 ) / bytesPerLine;

   painter->fillRect( QRect( 0, headerHeight, posHex - gapSizeAddrHex / 2, viewport()->height() ), addrAreaColor );

   for ( int r = 0; r < rows; r++ )
   {
      const s64 line = top + (s64)r * bytesPerLine;
      if ( line > (s64)endAddress )
         break;
      const int rowTop = yPosEdit + r * fontHeight;
      if ( rowTop + fontHeight < clip.top() || rowTop > clip.bottom() )
         continue;
      const int base = rowTop + fontAscent;

      if ( line / bytesPerLine == cursorLine )
         painter->fillRect( QRect( 0, rowTop, posHex - gapSizeAddrHex / 2, fontHeight ), rowTint );
      painter->setPen( normal );
      painter->drawText( posAddr, base, QString( "%1" ).arg( (qulonglong)line, 8, 16, QLatin1Char( '0' ) ).toUpper() );

      for ( int col = 0; col < bytesPerLine; col++ )
      {
         const s64 a = line + col;
         if ( a > (s64)endAddress )
            break;
         const u8 v = peekByte( (u32)a );
         const bool selected = ( a >= selStart && a < selEnd );
         const bool isEdited = origValues.contains( (u32)a );
         const int x = hexX( col );
         const int tx = posText + col * fontWidth;

         if ( line == hoverY && col == hoverX && !selected )
         {
            painter->fillRect( QRect( x, rowTop, fontWidth * 2, fontHeight ), hoverTint );
            painter->fillRect( QRect( tx, rowTop, fontWidth, fontHeight ), hoverTint );
         }

         QColor color = ( ( col / bytesPerGroup ) & 1 ) ? alt : normal;
         if ( isEdited )
            color = edited;
         if ( selected )
         {
            /* extend the band over the gap to the next group when it is selected too */
            int w = fontWidth * 2;
            if ( ( col + 1 ) % bytesPerGroup == 0 && a + 1 < selEnd && col + 1 < bytesPerLine )
               w += fontWidth;
            painter->fillRect( QRect( x, rowTop, w, fontHeight ), selBack );
            painter->fillRect( QRect( tx, rowTop, fontWidth, fontHeight ), selBack );
            color = selText;
         }
         painter->setPen( color );
         painter->drawText( x, base, QString( "%1" ).arg( v, 2, 16, QLatin1Char( '0' ) ).toUpper() );

         /* ASCII only: the Latin-1 half is noise (the Saturn text is Shift-JIS) */
         const QChar ch = ( v >= 0x20 && v < 0x7F ) ? QChar( (ushort)v ) : QChar( '.' );
         painter->drawText( tx, base, QString( ch ) );
      }
   }

   /* caret: a bar in the active pane, an underline in the other one */
   const int caretRow = (int)( cursorLine - verticalScrollBar()->value() );
   if ( caretRow >= 0 && caretRow < rows )
   {
      const int col = (int)( ( cursorAddr >> 1 ) % bytesPerLine );
      const int rowTop = yPosEdit + caretRow * fontHeight;
      const QColor caret = pal.color( QPalette::Text );
      const int byteX = hexX( col );
      const int textX = posText + col * fontWidth;
      const int nibbleX = cursorX;
      const bool active = hasFocus();
      if ( active && !textEdit )
      {
         painter->fillRect( QRect( byteX, rowTop + fontHeight - 2, fontWidth * 2, 2 ), caret );
         if ( blinkCursor && !hasSelection() )
            painter->fillRect( QRect( nibbleX, rowTop, 2, fontHeight ), caret );
      }
      else
         painter->fillRect( QRect( byteX, rowTop + fontHeight - 2, fontWidth * 2, 2 ), caret );

      if ( active && textEdit )
      {
         painter->fillRect( QRect( textX, rowTop + fontHeight - 2, fontWidth, 2 ), caret );
         if ( blinkCursor && !hasSelection() )
            painter->fillRect( QRect( textX, rowTop, 2, fontHeight ), caret );
      }
      else
         painter->fillRect( QRect( textX, rowTop + fontHeight - 2, fontWidth, 2 ), caret );
   }
}

void UIHexEditorWnd::paintEvent( QPaintEvent *event )
{
   QPainter painter( viewport() );
   const QPalette &pal = palette();
   painter.setFont( font() );
   painter.fillRect( event->rect(), pal.color( QPalette::Base ) );

   drawRows( &painter, event->rect() );
   drawHeaderArea( &painter );

   painter.setPen( pal.color( QPalette::Mid ) );
   int linePos = posText - ( gapSizeHexText / 2 );
   painter.drawLine( linePos, yPosEdit, linePos, viewport()->height() );
   linePos = posHex - ( gapSizeAddrHex / 2 );
   painter.drawLine( linePos, yPosEdit, linePos, viewport()->height() );
   painter.drawLine( 0, headerHeight, viewport()->width(), headerHeight );
}

/*****************************************************************************
 * cursor and selection
 *****************************************************************************/

void UIHexEditorWnd::setCursorPos( s64 position )
{
   blinkCursor = true;

   position = clampNibble( position, true );

   cursorAddr = position;
   const s64 lineN = 2 * (s64)bytesPerLine;
   const s64 rel = position - (s64)verticalScrollBar()->value() * lineN;
   const s64 row = rel >= 0 ? rel / lineN : -( ( -rel + lineN - 1 ) / lineN );
   const int x = (int)( rel - row * lineN );
   cursorY = yPosEdit + (int)row * fontHeight;
   cursorTextY = cursorY;
   cursorX = posHex + ( ( ( x / nibblesPerGroup ) * ( nibblesPerGroup + 1 ) ) + ( x % nibblesPerGroup ) ) * fontWidth;
   cursorTextX = posText + ( x / 2 ) * fontWidth;

   viewport()->update();
   emit cursorChanged();
}

void UIHexEditorWnd::ensureCursorVisible()
{
   const s64 row = ( cursorAddr >> 1 ) / bytesPerLine;
   const int rows = visibleRows();
   const s64 top = verticalScrollBar()->value();
   if ( row < top )
      verticalScrollBar()->setValue( (int)row );
   else if ( row >= top + rows )
      verticalScrollBar()->setValue( (int)( row - rows + 1 ) );
}

void UIHexEditorWnd::setHoverPos( s64 position )
{
   if ( position < 0 )
      return;
   s64 byteAddr = position / 2;
   if ( byteAddr < startAddress )
      byteAddr = startAddress;
   if ( byteAddr > endAddress )
      byteAddr = endAddress;
   const int newY = (int)( ( byteAddr / bytesPerLine ) * bytesPerLine );
   const int newX = (int)( byteAddr % bytesPerLine );
   if ( newX == hoverX && newY == hoverY )
      return;
   hoverX = newX;
   hoverY = newY;
   viewport()->update();
}

s64 UIHexEditorWnd::posFromPoint( QPoint pos, bool inText ) const
{
   if ( pos.y() < yPosEdit )
      return -1;
   const s64 lineN = 2 * (s64)bytesPerLine;
   const s64 row = ( pos.y() - yPosEdit ) / fontHeight;
   const s64 line = ( (s64)verticalScrollBar()->value() + row ) * lineN;
   if ( inText )
   {
      int c = ( pos.x() - posText ) / fontWidth;
      if ( pos.x() < posText )
         c = 0;
      if ( c > bytesPerLine - 1 )
         c = bytesPerLine - 1;
      return line + c * 2;
   }
   int c = ( pos.x() - posHex ) / fontWidth;
   if ( pos.x() < posHex )
      c = 0;
   const int perGroup = nibblesPerGroup + 1;
   int g = c / perGroup;
   int rem = c % perGroup;
   int nib = g * nibblesPerGroup + ( rem >= nibblesPerGroup ? nibblesPerGroup : rem );
   if ( nib > (int)lineN - 1 )
      nib = (int)lineN - 1;
   return line + nib;
}

void UIHexEditorWnd::resetSelection()
{
   selStart = selFirst;
   selEnd = selFirst;
   emit cursorChanged();
}

void UIHexEditorWnd::resetSelection(s64 pos)
{
   if (pos < 0)
      pos = 0;
   pos = pos / 2;
   if ( pos < startAddress )
      pos = startAddress;
   if ( pos > (s64)endAddress + 1 )
      pos = (s64)endAddress + 1;
   selFirst = pos;
   selStart = pos;
   selEnd = pos;
}

void UIHexEditorWnd::setSelection(s64 pos)
{
   if (pos < 0)
      pos = 0;
   pos = pos / 2;
   if ( pos < startAddress )
      pos = startAddress;
   if (pos >= (s64)endAddress + 1)
      pos = (s64)endAddress + 1;

   if (pos >= selFirst)
   {
      selEnd = pos;
      selStart = selFirst;
   }
   else
   {
      selStart = pos;
      selEnd = selFirst;
   }
}

u64 UIHexEditorWnd::getSelectionStart()
{
   return selStart;
}

u64 UIHexEditorWnd::getSelectionEnd()
{
   return selEnd;
}

/*****************************************************************************
 * mouse
 *****************************************************************************/

void UIHexEditorWnd::dragTo( QPoint pos )
{
   int dir = 0;
   if ( pos.y() < yPosEdit )
   {
      dir = -1;
      pos.setY( yPosEdit );
   }
   else if ( pos.y() >= viewport()->height() )
   {
      dir = 1;
      pos.setY( viewport()->height() - 1 );
   }
   const s64 p = posFromPoint( pos, textEdit );
   if ( p >= 0 )
   {
      const s64 np = textEdit ? ( p & ~1LL ) : p;
      setCursorPos( np );
      setSelection( np );
   }
   autoScrollDir = dir;
   autoScrollDragPos = pos;
   if ( dir != 0 && !autoScrollTimer.isActive() )
      autoScrollTimer.start();
   else if ( dir == 0 )
      autoScrollTimer.stop();
}

void UIHexEditorWnd::autoScroll()
{
   if ( autoScrollDir == 0 )
   {
      autoScrollTimer.stop();
      return;
   }
   verticalScrollBar()->setValue( verticalScrollBar()->value() + autoScrollDir );
   QPoint p = autoScrollDragPos;
   p.setY( autoScrollDir < 0 ? yPosEdit - 1 : viewport()->height() );
   dragTo( p );
}

void UIHexEditorWnd::mouseMoveEvent(QMouseEvent * event)
{
   const bool inText = event->pos().x() >= posText - gapSizeHexText / 2;
   if ( event->buttons() & Qt::LeftButton )
   {
      dragTo( event->pos() );
      return;
   }
   setHoverPos( posFromPoint( event->pos(), inText ) );
   if ( event->pos().y() >= yPosEdit && event->pos().x() >= posHex )
      viewport()->setCursor( Qt::IBeamCursor );
   else
      viewport()->setCursor( Qt::ArrowCursor );
}

void UIHexEditorWnd::mousePressEvent(QMouseEvent * event)
{
   setFocus();
   if ( event->button() != Qt::LeftButton || event->pos().y() < yPosEdit )
      return;
   const bool inText = event->pos().x() >= posText - gapSizeHexText / 2;
   textEdit = inText;
   s64 pos = posFromPoint( event->pos(), inText );
   if ( pos < 0 )
      return;
   pos = clampNibble( pos, true );
   if ( event->modifiers() & Qt::ShiftModifier )
   {
      setSelection( pos );
      setCursorPos( pos );
   }
   else
   {
      resetSelection( pos );
      setCursorPos( pos );
   }
}

void UIHexEditorWnd::mouseReleaseEvent(QMouseEvent *)
{
   autoScrollTimer.stop();
   autoScrollDir = 0;
}

void UIHexEditorWnd::contextMenuEvent( QContextMenuEvent *event )
{
   if ( event->pos().y() >= yPosEdit )
   {
      const bool inText = event->pos().x() >= posText - gapSizeHexText / 2;
      s64 pos = posFromPoint( event->pos(), inText );
      if ( pos >= 0 )
      {
         pos = clampNibble( pos, true );
         const s64 byteAddr = pos / 2;
         if ( !( byteAddr >= selStart && byteAddr < selEnd ) )
         {
            textEdit = inText;
            resetSelection( pos );
            setCursorPos( pos );
         }
      }
   }

   QMenu menu( this );
   QAction *aUndo = menu.addAction( tr_( "Undo" ) );
   aUndo->setShortcut( QKeySequence::Undo );
   aUndo->setEnabled( canUndo() );
   QAction *aRedo = menu.addAction( tr_( "Redo" ) );
   aRedo->setShortcut( QKeySequence::Redo );
   aRedo->setEnabled( canRedo() );
   menu.addSeparator();
   QAction *aCopyHex = menu.addAction( tr_( "Copy as hex" ) );
   aCopyHex->setShortcut( QKeySequence::Copy );
   QAction *aCopyText = menu.addAction( tr_( "Copy as text" ) );
   QAction *aCopyC = menu.addAction( tr_( "Copy as C array" ) );
   QAction *aCopyAddr = menu.addAction( tr_( "Copy address" ) );
   QAction *aPaste = menu.addAction( tr_( "Paste" ) );
   aPaste->setShortcut( QKeySequence::Paste );
   menu.addSeparator();
   QAction *aFill = menu.addAction( tr_( "Fill selection..." ) );
   QAction *aPtr = menu.addAction( tr_( "Go to pointer" ) );
   QAction *aBack = menu.addAction( tr_( "Go back" ) );
   aBack->setShortcut( QKeySequence( Qt::ALT + Qt::Key_Left ) );

   QAction *chosen = menu.exec( event->globalPos() );
   if ( chosen == NULL )
      return;
   if ( chosen == aUndo )
      undo();
   else if ( chosen == aRedo )
      redo();
   else if ( chosen == aCopyHex )
      copySelection( 0 );
   else if ( chosen == aCopyText )
      copySelection( 1 );
   else if ( chosen == aCopyC )
      copySelection( 2 );
   else if ( chosen == aCopyAddr )
      copySelection( 3 );
   else if ( chosen == aPaste )
      pasteClipboard();
   else if ( chosen == aFill )
      menuFill();
   else if ( chosen == aPtr )
      menuGoToPointer();
   else if ( chosen == aBack )
      emit backRequested();
   viewport()->update();
}

void UIHexEditorWnd::menuFill()
{
   UIHexInput input( 0, 1, this );
   if ( input.exec() == QDialog::Accepted )
      fillSelection( (u8)input.getValue() );
}

void UIHexEditorWnd::menuGoToPointer()
{
   emit jumpRequested( peekLong( cursorByteAddress() ) );
}

/*****************************************************************************
 * keyboard
 *****************************************************************************/

bool UIHexEditorWnd::navigate( QKeyEvent *e )
{
   const s64 lineN = 2 * (s64)bytesPerLine;
   const s64 page = (s64)visibleRows() * lineN;
   const s64 here = cursorAddr & ~1LL;
   const s64 lineStart = here - ( here % lineN );
   s64 target = here;
   bool select = false;

   if ( e->matches( QKeySequence::MoveToNextChar ) )            target = here + 2;
   else if ( e->matches( QKeySequence::MoveToPreviousChar ) )   target = here - 2;
   else if ( e->matches( QKeySequence::MoveToNextLine ) )       target = here + lineN;
   else if ( e->matches( QKeySequence::MoveToPreviousLine ) )   target = here - lineN;
   else if ( e->matches( QKeySequence::MoveToStartOfLine ) )    target = lineStart;
   else if ( e->matches( QKeySequence::MoveToEndOfLine ) )      target = lineStart + lineN - 2;
   else if ( e->matches( QKeySequence::MoveToNextPage ) )       target = here + page;
   else if ( e->matches( QKeySequence::MoveToPreviousPage ) )   target = here - page;
   else if ( e->matches( QKeySequence::MoveToStartOfDocument ) ) target = (s64)startAddress * 2;
   else if ( e->matches( QKeySequence::MoveToEndOfDocument ) )  target = (s64)endAddress * 2;
   else
   {
      select = true;
      if ( e->matches( QKeySequence::SelectNextChar ) )            target = here + 2;
      else if ( e->matches( QKeySequence::SelectPreviousChar ) )   target = here - 2;
      else if ( e->matches( QKeySequence::SelectNextLine ) )       target = here + lineN;
      else if ( e->matches( QKeySequence::SelectPreviousLine ) )   target = here - lineN;
      else if ( e->matches( QKeySequence::SelectStartOfLine ) )    target = lineStart;
      else if ( e->matches( QKeySequence::SelectEndOfLine ) )      target = lineStart + lineN;
      else if ( e->matches( QKeySequence::SelectNextPage ) )       target = here + page;
      else if ( e->matches( QKeySequence::SelectPreviousPage ) )   target = here - page;
      else if ( e->matches( QKeySequence::SelectStartOfDocument ) ) target = (s64)startAddress * 2;
      else if ( e->matches( QKeySequence::SelectEndOfDocument ) )  target = ( (s64)endAddress + 1 ) * 2;
      else
         return false;
   }

   if ( !select )
   {
      setCursorPos( clampNibble( target, false ) );
      resetSelection( cursorAddr );
   }
   else
   {
      setSelection( target );
      setCursorPos( clampNibble( target, false ) );
   }
   ensureCursorVisible();
   return true;
}

void UIHexEditorWnd::typeCharacter( QChar ch )
{
   const ushort c = ch.unicode();
   if ( textEdit )
   {
      if ( !( c >= 0x20 && c < 0x7F ) )
         return;
   }
   else if ( !( ( c >= '0' && c <= '9' ) || ( c >= 'a' && c <= 'f' ) || ( c >= 'A' && c <= 'F' ) ) )
      return;

   /* typing replaces nothing but what is under the caret: a selection only
      moves the caret to its start */
   if ( hasSelection() )
   {
      setCursorPos( (s64)selectionBegin() * 2 );
      resetSelection( cursorAddr );
   }

   const u32 addr = (u32)( cursorAddr >> 1 );
   if ( textEdit )
   {
      pokeByte( addr, (u8)c );
      setCursorPos( clampNibble( cursorAddr + 2, false ) );
   }
   else
   {
      const int digit = ( c <= '9' ) ? c - '0' : ( ( c | 0x20 ) - 'a' + 10 );
      const u8 old = peekByte( addr );
      const u8 nv = ( cursorAddr & 1 ) ? (u8)( ( old & 0xF0 ) | digit ) : (u8)( ( old & 0x0F ) | ( digit << 4 ) );
      pokeByte( addr, nv );
      setCursorPos( cursorAddr + 1 );
   }
   resetSelection( cursorAddr );
   ensureCursorVisible();
}

void UIHexEditorWnd::zeroSelectionOrByte( bool backspace )
{
   if ( hasSelection() )
   {
      const u32 first = selectionBegin();
      const u32 count = selectionEndExclusive() - first;
      if ( count > kMaxEditBytes )
      {
         QApplication::beep();
         return;
      }
      clearBytes( first, count );
      setCursorPos( (s64)first * 2 );
      resetSelection( cursorAddr );
      return;
   }
   const u32 addr = (u32)( cursorAddr >> 1 );
   if ( backspace )
   {
      if ( addr > startAddress )
      {
         pokeByte( addr - 1, 0 );
         setCursorPos( (s64)( addr - 1 ) * 2 );
         resetSelection( cursorAddr );
      }
   }
   else
      pokeByte( addr, 0 );
}

QByteArray UIHexEditorWnd::readRange( u32 first, u32 count ) const
{
   QByteArray data;
   data.resize( (int)count );
   for ( u32 i = 0; i < count; i++ )
      data[(int)i] = (char)peekByte( first + i );
   return data;
}

void UIHexEditorWnd::copySelection( int format )
{
   u32 first = cursorByteAddress();
   u32 count = 1;
   if ( hasSelection() )
   {
      first = selectionBegin();
      count = selectionEndExclusive() - first;
   }
   if ( format == 3 )
   {
      QApplication::clipboard()->setText( QString( "%1" ).arg( first, 8, 16, QLatin1Char( '0' ) ).toUpper() );
      return;
   }
   if ( count > kMaxCopyBytes )
   {
      QApplication::beep();
      return;
   }
   const QByteArray data = readRange( first, count );
   QString result;
   if ( format == 1 )
   {
      for ( int i = 0; i < data.size(); i++ )
      {
         const u8 v = (u8)data.at( i );
         result.append( ( v >= 0x20 && v < 0x7F ) ? QChar( (ushort)v ) : QChar( '.' ) );
      }
   }
   else if ( format == 2 )
   {
      result = QString( "const unsigned char data[%1] = {\n" ).arg( data.size() );
      for ( int i = 0; i < data.size(); i++ )
      {
         if ( i % 16 == 0 )
            result += "    ";
         result += QString( "0x%1" ).arg( (u8)data.at( i ), 2, 16, QLatin1Char( '0' ) ).toUpper();
         if ( i + 1 < data.size() )
            result += ( i % 16 == 15 ) ? ",\n" : ", ";
      }
      result += "\n};\n";
      result.replace( "0X", "0x" );
   }
   else
   {
      for ( int i = 0; i < data.size(); i++ )
      {
         if ( i )
            result += QLatin1Char( ' ' );
         result += QString( "%1" ).arg( (u8)data.at( i ), 2, 16, QLatin1Char( '0' ) ).toUpper();
      }
   }
   QApplication::clipboard()->setText( result );
}

void UIHexEditorWnd::pasteClipboard()
{
   const QString text = QApplication::clipboard()->text();
   QByteArray bytes;
   if ( textEdit )
      bytes = text.toLatin1();
   else
   {
      bool ok = false;
      bytes = parseHex( text, &ok );
      if ( !ok )
         bytes.clear();
   }
   if ( bytes.isEmpty() )
   {
      QApplication::beep();
      return;
   }
   const u32 at = hasSelection() ? selectionBegin() : cursorByteAddress();
   qint64 room = (qint64)endAddress + 1 - at;
   qint64 n = bytes.size();
   if ( n > room )
      n = room;
   if ( n > (qint64)kMaxEditBytes )
      n = kMaxEditBytes;
   beginEdit();
   for ( qint64 i = 0; i < n; i++ )
      pokeByte( at + (u32)i, (u8)bytes.at( (int)i ) );
   endEdit();
   setCursorPos( clampNibble( ( (s64)at + n ) * 2, false ) );
   resetSelection( cursorAddr );
   ensureCursorVisible();
}

bool UIHexEditorWnd::handleKey( QKeyEvent *e )
{
   const Qt::KeyboardModifiers mods = e->modifiers();

   if ( mods == Qt::AltModifier && e->key() == Qt::Key_Left )
   {
      emit backRequested();
      return true;
   }
   if ( e->matches( QKeySequence::Copy ) )
   {
      copySelection( textEdit ? 1 : 0 );
      return true;
   }
   if ( e->matches( QKeySequence::Paste ) )
   {
      pasteClipboard();
      return true;
   }
   if ( e->matches( QKeySequence::Undo ) )
   {
      undo();
      return true;
   }
   if ( e->matches( QKeySequence::Redo ) || ( mods == Qt::ControlModifier && e->key() == Qt::Key_Y ) )
   {
      redo();
      return true;
   }
   if ( e->matches( QKeySequence::SelectAll ) )
   {
      selFirst = startAddress;
      selStart = startAddress;
      selEnd = (s64)endAddress + 1;
      emit cursorChanged();
      return true;
   }
   if ( navigate( e ) )
      return true;
   if ( e->key() == Qt::Key_Tab && mods == Qt::NoModifier )
   {
      textEdit = !textEdit;
      return true;
   }
   if ( e->matches( QKeySequence::Delete ) )
   {
      zeroSelectionOrByte( false );
      return true;
   }
   if ( e->key() == Qt::Key_Backspace && mods == Qt::NoModifier )
   {
      zeroSelectionOrByte( true );
      return true;
   }
   if ( !( mods & ( Qt::ControlModifier | Qt::MetaModifier ) ) && !e->text().isEmpty() )
   {
      const QChar ch = e->text().at( 0 );
      if ( ch.unicode() >= 0x20 )
      {
         typeCharacter( ch );
         return true;
      }
   }
   return false;
}

void UIHexEditorWnd::keyPressEvent(QKeyEvent *event)
{
   beginEdit();
   const bool handled = handleKey( event );
   endEdit();
   if ( handled )
      event->accept();
   else
      event->ignore();   /* Escape and the other keys of the dialog */
   viewport()->update();
}

bool UIHexEditorWnd::focusNextPrevChild(bool)
{
   return false;
}

/*****************************************************************************
 * save
 *****************************************************************************/

bool UIHexEditorWnd::saveSelected(QString filename)
{
   if ( !hasSelection() )
      return false;
   return saveMemory(filename, selectionBegin(), selectionEndExclusive());
}

bool UIHexEditorWnd::saveTab(QString filename)
{
   return saveMemory(filename, startAddress, (u32)( (u64)endAddress + 1 ));
}

/* Written 64 KiB at a time: the All tab is 128 MiB and the old code
   allocated it whole. endExclusive is a u32, so 0 stands for 2^32. */
bool UIHexEditorWnd::saveMemory(QString filename, u32 first, u32 endExclusive)
{
   QFile f( filename );
   if ( !f.open( QIODevice::WriteOnly | QIODevice::Truncate ) )
      return false;

   const u64 total = (u64)( endExclusive - first );
   u64 done = 0;
   while ( done < total )
   {
      const u32 n = (u32)qMin<u64>( 0x10000, total - done );
      const QByteArray chunk = readRange( first + (u32)done, n );
      if ( f.write( chunk ) != chunk.size() )
      {
         f.close();
         return false;
      }
      done += n;
   }
   f.close();
   return true;
}
