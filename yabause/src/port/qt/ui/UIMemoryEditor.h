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
#ifndef UIMEMORYEDITOR_H
#define UIMEMORYEDITOR_H

#include "ui_UIMemoryEditor.h"
#include <QByteArray>
#include <QProgressDialog>
#include <QVector>
#include "../YabauseThread.h"
#include "../QtYabause.h"
#include "UIDebugCPU.h"

struct MemorySearchParams
{
   MemorySearchParams() : type( 0 ), start( 0 ), end( 0 ) {}
   int type;          // SEARCH* flags of memory.h
   QString text;
   u32 start;         // first address a match may start at
   u32 end;           // last address a match may cover
};

/* Searches the editor's memory, one 64 KiB chunk per timer tick, with the
   side-effect free reads of the hex editor. A match straddling two chunks is
   found (the chunk read goes past its end by the length of the pattern). */
class MemorySearch : public QObject
{
   Q_OBJECT

public:
   MemorySearch( const MemorySearchParams &params, QObject* owner = 0 );
   ~MemorySearch();
   bool isValid() const { return valid; }
   u32 matchLength() const { return matchLen; }
   void setRange( u32 start, u32 end );
   void start();

public slots:
   void process();
   void cancel();

signals:
   void setBarValue(int progress);
   void setBarRange(int minimum, int maximum);
   void searchResult(bool found, bool cancel, u32 address);

private:
   bool matchesAt( const char *p ) const;

   int steps;
   QTimer *timer;
   bool valid;
   QByteArray pattern;       // exact bytes (hex, text, values)
   QVector<int> rel;         // values of a relative search
   int relWidth;             // 1 or 2 bytes per value
   u32 matchLen;
   u32 step;                 // alignment of a match
   u32 curAddress, startAddress, endAddress;
};

class UIMemoryEditor : public QDialog, public Ui::UIMemoryEditor
{
	Q_OBJECT
public:
   UIMemoryEditor( enum UIDebugCPU::PROCTYPE context, YabauseThread *mYabauseThread, QWidget* p );
private:
   void runSearch();
   void saveGeometryState();
   u32 gotoAddress;
   MemorySearchParams mSearch;     // last search, start moves after each hit
   int mSearchTab;                 // tab the range belongs to
   u32 mMatchLen;
   enum UIDebugCPU::PROCTYPE proc;
   bool mWrapRequested = false;  // the user asked to continue from the beginning
   bool mWrapPass = false;       // second pass of a search

signals:
   void killProgressDialog();

protected:
  void closeEvent(QCloseEvent *e) override;

public slots:
   void accept() Q_DECL_OVERRIDE;
   void reject() Q_DECL_OVERRIDE;
   void done(int r) Q_DECL_OVERRIDE;

protected slots:
   void on_pbGotoAddress_clicked();
   void on_pbSaveSelected_clicked();
   void on_pbSaveTab_clicked();
   void on_pbSearchMemory_clicked();
   void on_pbFindNext_clicked();
   void on_pbLoadFile_clicked();
   void on_cbGroup_currentIndexChanged(int index);
   void on_cbLine_currentIndexChanged(int index);
   void goBack();
   void updateInfo();
   void searchResult(bool found, bool cancel, u32 address);
};

#endif // UIMEMORYEDITOR_H
