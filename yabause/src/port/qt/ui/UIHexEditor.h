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
#ifndef UIHEXEDITOR_H
#define UIHEXEDITOR_H

#include <QAbstractScrollArea>
#include <QByteArray>
#include <QHash>
#include <QPen>
#include <QScrollArea>
#include <QTabWidget>
#include <QTimer>
#include <QVBoxLayout>
#include <QVector>
#include "../QtYabause.h"

/* One tab of the memory editor: a window on one area of the SH-2 address
   space. Addresses are the cache-through form without the 2xxxxxxx bit
   (05F80000, not 25F80000): every access goes through DMAMappedMemory*, which
   only looks at bits 16-27. */
class UIHexEditorWnd : public QAbstractScrollArea
{
	Q_OBJECT
public:
	UIHexEditorWnd( QWidget* parent = 0 );

	/* Read without side effects. The plain DMAMappedMemoryRead*() path is the
	   one the SH-2 uses, so reading the CD block data port empties its FIFO
	   (ST-038), reading SCU PPAF (25FE0080) clears the DSP V and E flags,
	   reading the DSP data port (25FE008C) advances its address, reading the
	   VDP2 TVSTAT clears EXLTFG and EXSYFG, reading EXTEN latches the HV
	   counter, reading the VDP1 EDSR forces the end of the drawing, and
	   reading the SCSP MIBUF/MOBUF pops a MIDI byte. The editor reads every
	   visible byte on each repaint, so these registers are shown from the
	   shadow copy kept by the emulator. */
	static u8 peekByte( u32 addr );
	static u16 peekWord( u32 addr );
	static u32 peekLong( u32 addr );
	static bool isShadowed( u32 addr );
	static QString regionName( u32 addr );
	/* "DE AD be ef", "0xDEAD,0xBEEF" or "dead" to bytes */
	static QByteArray parseHexBytes( const QString &text, bool *ok );

	void setAddrAreaColor(const QColor &color);
	void setStartAddress(u32 address);
	u32 getStartAddress();
	void setEndAddress(u32 address);
	u32 getEndAddress();
	bool contains( u32 address ) const;
	u32 getAddress();
	void goToAddress(u32 address, bool setCursor=true);
	void selectRange( u32 start, u32 length );
	void saveCursorPosition();
	void restoreCursorPosition();
	int scrollValue() const;
	void setScrollValue( int value );
	virtual void setFont(const QFont &font);
	bool saveSelected(QString filename);
	bool saveTab(QString filename);

	/* new in this version */
	int bytesPerLineCount() const { return bytesPerLine; }
	int groupSize() const { return bytesPerGroup; }
	void setLineLayout( int bytesInLine, int bytesInGroup );
	u32 selectionBegin() const { return (u32)selStart; }
	u32 selectionEndExclusive() const { return (u32)selEnd; }
	bool hasSelection() const { return selEnd > selStart; }
	u32 cursorByteAddress() const { return (u32)(cursorAddr >> 1); }
	int editedBytes() const { return origValues.size(); }
	bool canUndo() const { return !undoStack.isEmpty(); }
	bool canRedo() const { return !redoStack.isEmpty(); }
	bool undo();
	bool redo();
	/* fills the selection (or the byte under the cursor) */
	void fillSelection( u8 value );
	/* writes the file at the cursor, or at the start of the selection;
	   returns the number of bytes written, -1 if the file can't be read */
	qint64 loadFile( const QString &filename );
	QSize sizeHint() const;
	QSize minimumSizeHint() const;

signals:
	/* cursor, selection or contents changed */
	void cursorChanged();
	/* the user asked to jump to an address, possibly in another tab */
	void jumpRequested( u32 address );
	void backRequested();

private:
	struct Edit { u32 addr; u8 oldValue; u8 newValue; };
	typedef QVector<Edit> EditGroup;

	void pokeByte( u32 addr, u8 val );
	void writeRaw( u32 addr, u8 val );
	void beginEdit();
	void endEdit();
	void applyGroup( const EditGroup &group, bool undoing );
	bool handleKey(QKeyEvent *event);
	bool navigate(QKeyEvent *event);
	void typeCharacter( QChar ch );
	void zeroSelectionOrByte( bool backspace );
	void copySelection( int format );
	void pasteClipboard();
	void adjustSettings();
	void clearBytes( u32 first, u32 count );
	void ensureCursorVisible();
	s64 clampNibble( s64 pos, bool lastNibbleAllowed ) const;
	s64 posFromPoint( QPoint pos, bool inText ) const;
	void dragTo( QPoint pos );
	void resetSelection();
	void resetSelection(s64 pos);
	void setSelection(s64 pos);
	u64 getSelectionStart();
	u64 getSelectionEnd();
	int visibleRows() const;
	int hexX( int column ) const;
	void drawHeaderArea(QPainter *painter);
	void drawRows(QPainter *painter, const QRect &clip);
	QByteArray readRange( u32 first, u32 count ) const;
	bool saveMemory(QString filename, u32 first, u32 endExclusive);

	QTimer cursorTimer;
	QTimer autoScrollTimer;

	int hexCharsInLine;
	int gapSizeAddrHex;
	int gapSizeHexText;
	int bytesPerGroup;
	int nibblesPerGroup;
	int bytesPerLine;
	QColor addrAreaColor;

	int fontAscent, fontWidth, fontHeight;

	int headerHeight;
	int yPosEdit;
	int posAddr;
	int posHex;
	int posText;

	int hoverX, hoverY;
	int cursorX, cursorY;
	int cursorTextX, cursorTextY;
	bool blinkCursor;
	s64 cursorAddr;      /* in nibbles */
	bool textEdit;

	QPoint autoScrollDragPos;
	int autoScrollDir;
	s64 selStart, selEnd, selFirst;   /* in bytes, selEnd excluded */

	u32 startAddress;
	u32 endAddress;       /* last byte of the area */

	QVector<EditGroup> undoStack;
	QVector<EditGroup> redoStack;
	EditGroup curGroup;
	int editDepth;
	QHash<u32, u8> origValues;   /* value before the first edit, for the bytes that still differ */

protected:
	void keyPressEvent(QKeyEvent *event);
	void mouseMoveEvent(QMouseEvent * event);
	void mousePressEvent(QMouseEvent * event);
	void mouseReleaseEvent(QMouseEvent * event);
	void contextMenuEvent(QContextMenuEvent * event);
	void paintEvent(QPaintEvent *event);
	void resizeEvent(QResizeEvent * event);
	void changeEvent(QEvent *event);
	void focusInEvent(QFocusEvent *event);
	void focusOutEvent(QFocusEvent *event);
	void setCursorPos(s64 position);
	void setHoverPos(s64 position);
private slots:
	void updateCursor();
	void autoScroll();
	void sliderUpdate(int value);
	virtual bool focusNextPrevChild(bool next);
	void menuFill();
	void menuGoToPointer();
};

class UIHexEditor : public QTabWidget
{
   Q_OBJECT
public:
   UIHexEditor( QWidget* parent = 0 );

   /* Jumps to an address of the SH-2 map, in the current tab when it holds it,
      else in the tab of the smallest area that does. */
   void goToAddress(u32 address, bool setCursor=true, bool recordHistory=true);
   void selectRange( u32 start, u32 length );
   void goBack();
   bool canGoBack() const { return !backStack.isEmpty(); }
   void saveCursorPosition();
   void restoreCursorPosition();
   u32 getStartAddress();
   u32 getEndAddress();
   bool saveSelected(QString filename);
   bool saveTab(QString filename);
   UIHexEditorWnd *currentWindow() const;
   int bytesPerLineCount() const;
   int groupSize() const;
   void setLineLayout( int bytesInLine, int bytesInGroup );

signals:
   /* current tab's cursor, selection or contents changed (also on a tab change) */
   void cursorChanged();

private slots:
   void onJumpRequested( u32 address );
   void onTabChanged( int index );
   void onWindowChanged();
   void goBackSlot();

private:
   UIHexEditorWnd *wnd( int index ) const;
   QVector<u32> backStack;
   int mBytesPerLine;
   int mGroup;
};

#endif // UIHEXEDITOR_H
