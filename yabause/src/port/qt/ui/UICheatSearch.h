/* Copyright 2012 Theo Berkau <cwx@cyberwarriorx.com>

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
#ifndef UICHEATSEARCH_H
#define UICHEATSEARCH_H

#include "ui_UICheatSearch.h"
#include "../QtYabause.h"
#include <QList>
#include <QVector>
#include <QMap>

class QCheckBox;
class QLineEdit;
class QPushButton;
class QTimer;
class YabauseThread;

// One searchable memory region. "results" holds every remaining candidate
// together with the value it had at the last pass (used as the reference for
// the "decreased / increased / by %" comparisons). It is a plain value type, so
// copying the list between UIYabause and the dialog needs no manual memory
// management. "scanned" is false until the first pass has been done.
struct cheatsearch_struct
{
   cheatsearch_struct() : scanned(false), startAddr(0), endAddr(0) {}

   QVector<result_struct> results;
   QVector<qint64> history;   // number of candidates after each pass, for the "narrowing" display
   bool scanned;
   u32 startAddr;
   u32 endAddr;   // exclusive
};

class UICheatSearch : public QDialog, public Ui::UICheatSearch
{
    Q_OBJECT

public:
   enum CompareMode
   {
      CmpExact = 0,
      CmpLessThan,
      CmpGreaterThan,
      CmpDecreased,
      CmpIncreased,
      CmpChanged,
      CmpUnchanged,
      CmpDecreasedByPercent,
      CmpIncreasedByPercent,
      CmpNotEqual,
      CmpBetween,
      CmpDecreasedBy,
      CmpIncreasedBy
   };

   // Not modal: it lives as long as the main window and keeps its search.
   // 'thread' may be null (tests): the emulation is then taken as running.
   UICheatSearch(QWidget* p, YabauseThread *thread);
   virtual ~UICheatSearch();

   // ---- used by the tests too ----
   qint64 candidates() const;
   QVector<u32> addresses(int max = 1000) const;
   void undoPass();
   bool setValue(u32 addr, const QString &text);
   bool toggleFreeze(u32 addr);
   bool isFrozen(u32 addr) const;
   bool saveSearch(const QString &path) const;
   bool loadSearch(const QString &path, QString *why = 0);
   bool watchWrites(u32 addr, QString *why);          // memory breakpoints on both SH-2
   void stopWatching();
   void refreshValues();

protected:
   QList<cheatsearch_struct> search;
   QList<QList<cheatsearch_struct> > mUndo;
   YabauseThread *mThread;
   QString mGame;                  // game the candidates belong to
   QTimer *mLive;
   QVector<u32> mWatched;          // addresses of the memory breakpoints set

   QPushButton *pbNot, *pbBetween, *pbUndo, *pbSet, *pbFreeze, *pbWho, *pbPause, *pbSaveSearch, *pbLoadSearch;
   QLineEdit *leSearchValue2, *leDelta;
   QCheckBox *cbBcd, *cbExtRam;

   void showEvent(QShowEvent *e) override;
   bool emulationReady() const;
   void checkGame();
   void buildExtras();
   void resetSearch();
   int  dataSize() const;
   u32  selectedAddress(bool *ok) const;
   void listResults();
   void fillRow(QTreeWidgetItem *it);
   void adjustSearchValueQValidator();
   void updateUiState();
   void updateSteps(int step);
   void setupCards();
   void applyStyle();
   bool hasScannedRegions() const;
   int  compareMode() const;
   void loadPercentSettings();
   void savePercentSettings() const;

protected slots:
   void on_twSearchResults_itemSelectionChanged();
   void on_twSearchResults_itemDoubleClicked(QTreeWidgetItem *item, int column);
   void on_leSearchValue_textChanged(const QString &text);
   void on_pbRestart_clicked();
   void on_pbSearch_clicked();
   void on_pbAddCheat_clicked();
   void on_rbUnsigned_toggled(bool checked);
   void on_rbSigned_toggled(bool checked);
   void on_rb8Bit_toggled(bool checked);
   void on_rb16Bit_toggled(bool checked);
   void on_rb32Bit_toggled(bool checked);
   void on_tbAdvanced_toggled(bool checked);
   void onCompareChanged();
   void onSetValue();
   void onFreeze();
   void onWatch();
   void onPause();
   void onSaveSearch();
   void onLoadSearch();
   void onTick();
};

#endif
