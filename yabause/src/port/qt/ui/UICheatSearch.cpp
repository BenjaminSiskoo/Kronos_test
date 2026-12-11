/*	Copyright 2012 Theo Berkau <cwx@cyberwarriorx.com>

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
#include "UICheatSearch.h"
#include "UICheatRaw.h"
#include "../CommonDialogs.h"
#include "../Settings.h"
#include "../YabauseThread.h"
#include "CheatStore.h"
#include <QCheckBox>
#include <QDataStream>
#include <QFile>
#include <QGridLayout>
#include <QInputDialog>
#include <QLineEdit>
#include <QMessageBox>
#include <QSaveFile>
#include <QShowEvent>
#include <QSignalBlocker>
#include <QTimer>

extern "C" {
#include "yabause.h"
#include "cs0.h"
#include "sh2int_kronos.h"
}
#include <QApplication>
#include <QBrush>
#include <QColor>
#include <QFont>
#include <QHeaderView>
#include <QIntValidator>
#include <QLabel>
#include <QLocale>
#include <QPalette>
#include <QPushButton>
#include <QRegularExpressionValidator>
#include <QSettings>
#include <QVBoxLayout>
#include <QtGlobal>
#include <cmath>

namespace {

// Showing millions of rows in a QTreeWidget would freeze the dialog, so only
// the first candidates are listed. The search itself always uses all of them.
const int MaxDisplayedResults = 1000;

// Below this many candidates the next logical step is to add a cheat
const qint64 FewCandidates = 20;

const u32 HighWramStart = 0x06000000;
const u32 HighWramEnd   = 0x06100000;
const u32 LowWramStart  = 0x00200000;
const u32 LowWramEnd    = 0x00300000;

const int MaxUndo = 10;
const qint64 NotBcd = Q_INT64_C(-0x7FFFFFFFFFFFFFFF);   // not a BCD value

bool isPercentMode(int mode) { return mode == UICheatSearch::CmpDecreasedByPercent || mode == UICheatSearch::CmpIncreasedByPercent; }

// 0 = known value, 1 = went up/down, 2 = percentage
int categoryOf(int mode)
{
   switch (mode)
   {
      case UICheatSearch::CmpExact: case UICheatSearch::CmpLessThan: case UICheatSearch::CmpGreaterThan:
      case UICheatSearch::CmpNotEqual: case UICheatSearch::CmpBetween:
         return 0;
      case UICheatSearch::CmpDecreasedByPercent: case UICheatSearch::CmpIncreasedByPercent:
         return 2;
      default:
         return 1;
   }
}
bool needsValue(int mode)    { return categoryOf(mode) == 0; }
bool isRelativeMode(int mode){ return categoryOf(mode) != 0; }

u32 readRaw(u32 addr, int size)
{
   switch (size)
   {
      case SEARCHBYTE: return DMAMappedMemoryReadByte(addr);
      case SEARCHWORD: return DMAMappedMemoryReadWord(addr);
      default:         return DMAMappedMemoryReadLong(addr);
   }
}

// One decimal digit per 4 bits (scores, timers...).
qint64 fromBcd(u32 raw, int size)
{
   qint64 v = 0;
   for (int shift = (8 << size) - 4; shift >= 0; shift -= 4)
   {
      const u32 digit = (raw >> shift) & 0xF;
      if (digit > 9)
         return NotBcd;
      v = v * 10 + digit;
   }
   return v;
}

u32 toBcd(qint64 v)
{
   u32 raw = 0;
   for (int shift = 0; v > 0 && shift < 32; shift += 4, v /= 10)
      raw |= (u32)(v % 10) << shift;
   return raw;
}

qint64 toNumber(u32 raw, int size, bool isSigned, bool bcd = false)
{
   if (bcd)
      return fromBcd(raw, size);
   switch (size)
   {
      case SEARCHBYTE: return isSigned ? (qint64)(qint8)raw  : (qint64)(quint8)raw;
      case SEARCHWORD: return isSigned ? (qint64)(qint16)raw : (qint64)(quint16)raw;
      default:         return isSigned ? (qint64)(qint32)raw : (qint64)(quint32)raw;
   }
}

void valueRange(int size, bool isSigned, qint64 *minVal, qint64 *maxVal, bool bcd = false)
{
   const int bits = 8 << size;
   if (bcd)
   {
      *minVal = 0;
      *maxVal = size == SEARCHBYTE ? 99 : size == SEARCHWORD ? 9999 : 99999999;
   }
   else if (isSigned)
   {
      *minVal = -((qint64)1 << (bits - 1));
      *maxVal = ((qint64)1 << (bits - 1)) - 1;
   }
   else
   {
      *minVal = 0;
      *maxVal = ((qint64)1 << bits) - 1;
   }
}

struct ScanParams
{
   int mode;
   int size;
   bool isSigned;
   bool bcd;
   qint64 value;      // value modes, and "by exactly"
   qint64 value2;     // "between"
   double percent;    // percentage modes
   double tolerance;  // percentage modes, in percentage points
};

// "prev" is the value stored at the previous pass, "cur" the one read now.
bool matches(const ScanParams &p, qint64 cur, qint64 prev)
{
   if (cur == NotBcd || (isRelativeMode(p.mode) && prev == NotBcd))
      return false;
   switch (p.mode)
   {
      case UICheatSearch::CmpNotEqual:    return cur != p.value;
      case UICheatSearch::CmpBetween:     return cur >= qMin(p.value, p.value2) && cur <= qMax(p.value, p.value2);
      case UICheatSearch::CmpDecreasedBy: return prev - cur == p.value;
      case UICheatSearch::CmpIncreasedBy: return cur - prev == p.value;
      case UICheatSearch::CmpExact:       return cur == p.value;
      case UICheatSearch::CmpLessThan:    return cur < p.value;
      case UICheatSearch::CmpGreaterThan: return cur > p.value;
      case UICheatSearch::CmpDecreased:   return cur < prev;
      case UICheatSearch::CmpIncreased:   return cur > prev;
      case UICheatSearch::CmpChanged:     return cur != prev;
      case UICheatSearch::CmpUnchanged:   return cur == prev;
      case UICheatSearch::CmpDecreasedByPercent:
      case UICheatSearch::CmpIncreasedByPercent:
      {
         // A ratio against zero is meaningless, and the direction must be
         // right so that a 0 % drift never matches a "decreased by 1 %" search.
         if (prev == 0)
            return false;
         const bool decrease = (p.mode == UICheatSearch::CmpDecreasedByPercent);
         if (decrease ? (cur >= prev) : (cur <= prev))
            return false;
         const double change = std::fabs((double)(cur - prev)) * 100.0 / std::fabs((double)prev);
         return std::fabs(change - p.percent) <= p.tolerance;
      }
   }
   return false;
}

// One pass over a region. The first pass reads the whole region (a plain
// snapshot for the relative modes), the following ones only the candidates
// that survived. Every candidate keeps the value read now, which becomes the
// reference of the next pass.
void runPass(cheatsearch_struct &r, const ScanParams &p)
{
   QVector<result_struct> out;
   const u32 step = 1u << p.size;

   if (!r.scanned)
   {
      const bool snapshot = isRelativeMode(p.mode);
      out.reserve(snapshot ? (int)((r.endAddr - r.startAddr) / step) : 4096);

      for (u32 addr = r.startAddr; addr + step <= r.endAddr; addr += step)
      {
         const u32 raw = readRaw(addr, p.size);
         const qint64 now = toNumber(raw, p.size, p.isSigned, p.bcd);
         if (snapshot ? now != NotBcd : matches(p, now, 0))
         {
            result_struct e;
            e.addr = addr;
            e.val = raw;
            out.append(e);
         }
      }
   }
   else
   {
      out.reserve(r.results.size());

      for (int i = 0; i < r.results.size(); i++)
      {
         const u32 raw = readRaw(r.results[i].addr, p.size);
         if (matches(p, toNumber(raw, p.size, p.isSigned, p.bcd), toNumber(r.results[i].val, p.size, p.isSigned, p.bcd)))
         {
            result_struct e;
            e.addr = r.results[i].addr;
            e.val = raw;
            out.append(e);
         }
      }
   }

   r.results = out;
   r.scanned = true;
   r.history.append(out.size());
}

QString tr_(const char *s) { return QtYabause::translate(QString::fromUtf8(s)); }

QString hexAddr(u32 a) { return "0x" + QString("%1").arg(a, 8, 16, QChar('0')).toUpper(); }

// Writes like a cheat does (through the master SH-2), without waking its
// memory breakpoints: they would stay stuck outside the execution loop.
void writeRaw(u32 addr, int size, u32 raw)
{
   if (!MSH2)
   {
      if (size == SEARCHBYTE) DMAMappedMemoryWriteByte(addr, (u8)raw);
      else if (size == SEARCHWORD) DMAMappedMemoryWriteWord(addr, (u16)raw);
      else DMAMappedMemoryWriteLong(addr, raw);
      return;
   }
   const int armed = MSH2->bp.inbreakpoint;
   MSH2->bp.inbreakpoint = 1;
   if (size == SEARCHBYTE) SH2MappedMemoryWriteByte(MSH2, addr, (u8)raw);
   else if (size == SEARCHWORD) SH2MappedMemoryWriteWord(MSH2, addr, (u16)raw);
   else SH2MappedMemoryWriteLong(MSH2, addr, raw);
   MSH2->bp.inbreakpoint = armed;
}

// Work RAM of an extension cartridge (cs0.c)
QList<QPair<u32, u32> > extensionRam()
{
   QList<QPair<u32, u32> > r;
   if (!CartridgeArea || !CartridgeArea->dram)
      return r;
   if (CartridgeArea->carttype == CART_DRAM8MBIT)
      r << qMakePair(0x02400000u, 0x02480000u) << qMakePair(0x02600000u, 0x02680000u);
   else if (CartridgeArea->carttype == CART_DRAM32MBIT)
      r << qMakePair(0x02400000u, 0x02800000u);
   return r;
}

QColor mixColors(const QColor &a, const QColor &b, double t)
{
   return QColor((int)(a.red() * t + b.red() * (1.0 - t)),
                 (int)(a.green() * t + b.green() * (1.0 - t)),
                 (int)(a.blue() * t + b.blue() * (1.0 - t)));
}

// Secondary text color that follows the current theme, light or dark
QColor dimColor(const QWidget *w)
{
   return mixColors(w->palette().color(QPalette::WindowText), w->palette().color(QPalette::Window), 0.6);
}

void setDim(QWidget *w)
{
   w->setProperty("dim", true);   // colored by the "QLabel[dim]" rule of the dialog stylesheet
}

// A "card" is a checkable button holding a bold title and a dimmed description
void fillCard(QPushButton *b, const QString &title, const QString &sub)
{
   QVBoxLayout *l = new QVBoxLayout(b);
   l->setContentsMargins(14, 8, 14, 8);
   l->setSpacing(2);

   QLabel *t = new QLabel(title, b);
   QFont f = t->font();
   f.setBold(true);
   t->setFont(f);

   QLabel *s = new QLabel(sub, b);
   s->setWordWrap(true);
   setDim(s);

   t->setAttribute(Qt::WA_TransparentForMouseEvents);
   s->setAttribute(Qt::WA_TransparentForMouseEvents);
   l->addWidget(t);
   l->addWidget(s);
}

} // namespace

UICheatSearch::UICheatSearch(QWidget* p, YabauseThread *thread)
    : QDialog(p), mThread(thread)
{
    setupUi(this);
    setWindowFlags(Qt::Window);

    buildExtras();
    setupCards();
    applyStyle();

    QHeaderView *header = twSearchResults->header();
    header->setStretchLastSection(false);
    header->setSectionResizeMode(QHeaderView::ResizeToContents);
    header->setSectionResizeMode(0, QHeaderView::Stretch);
    for (int c = 1; c <= 3; c++)
        twSearchResults->headerItem()->setTextAlignment(c, Qt::AlignRight | Qt::AlignVCenter);
    wAdvanced->setVisible(false);

    pbCardValue->setChecked(true);
    pbEq->setChecked(true);
    pbDec->setChecked(true);
    pbLost->setChecked(true);
    rbUnsigned->setChecked(true);
    rb16Bit->setChecked(true);   // the most common size for counters and life bars
    loadPercentSettings();

    // Everything that changes what the options panel shows
    QList<QPushButton*> buttons = findChildren<QPushButton*>();
    for (int i = 0; i < buttons.count(); i++)
        if (buttons[i]->isCheckable())
            connect(buttons[i], SIGNAL(toggled(bool)), this, SLOT(onCompareChanged()));
    connect(dsbPercent, SIGNAL(valueChanged(double)), this, SLOT(onCompareChanged()));
    connect(cbHighWram, SIGNAL(toggled(bool)), this, SLOT(onCompareChanged()));
    connect(cbLowWram, SIGNAL(toggled(bool)), this, SLOT(onCompareChanged()));
    connect(cbExtRam, SIGNAL(toggled(bool)), this, SLOT(onCompareChanged()));
    connect(leSearchValue2, SIGNAL(textChanged(QString)), this, SLOT(onCompareChanged()));
    connect(leSearchValue, SIGNAL(returnPressed()), pbSearch, SLOT(click()));
    connect(leSearchValue2, SIGNAL(returnPressed()), pbSearch, SLOT(click()));
    connect(leDelta, SIGNAL(returnPressed()), pbSearch, SLOT(click()));
    connect(cbBcd, &QCheckBox::toggled, this, [this](bool on) {
        if (on) rbUnsigned->setChecked(true);
        rbSigned->setEnabled(!on);
        adjustSearchValueQValidator();
        listResults();
        updateUiState();
    });

    mLive = new QTimer(this);
    connect(mLive, SIGNAL(timeout()), this, SLOT(onTick()));
    mLive->start(250);

    mGame = CheatStore::gameKey();
    listResults();
    adjustSearchValueQValidator();
    updateUiState();
    // the options must not be squeezed when "Advanced options" opens
    QPushButton *cards[3] = { pbCardValue, pbCardRelative, pbCardPercent };
    for (int i = 0; i < 3; i++)
        cards[i]->setMinimumHeight(66);
    lHint->setMinimumHeight(lHint->fontMetrics().lineSpacing() * 2);
    resize(qMax(width(), 960), qMax(height(), 700));
    leSearchValue->setFocus();

    QtYabause::retranslateWidget(this);
}

UICheatSearch::~UICheatSearch()
{
    savePercentSettings();
}

// The widgets added to the layout of UICheatSearch.ui.
void UICheatSearch::buildExtras()
{
    auto segment = [](const QString &text, QWidget *parent) {
        QPushButton *b = new QPushButton(text, parent);
        b->setCheckable(true);
        b->setAutoExclusive(true);
        b->setProperty("segment", true);
        return b;
    };
    pbNot = segment(tr_("Different from"), wValueCmp);
    pbBetween = segment(tr_("Between"), wValueCmp);
    // five choices do not fit on one line (same parent: still exclusive)
    delete wValueCmp->layout();
    QGridLayout *grid = new QGridLayout(wValueCmp);
    grid->setContentsMargins(0, 0, 0, 0);
    grid->setSpacing(6);
    grid->addWidget(pbEq, 0, 0, 1, 2);
    grid->addWidget(pbLess, 0, 2, 1, 2);
    grid->addWidget(pbGreater, 0, 4, 1, 2);
    grid->addWidget(pbNot, 1, 0, 1, 3);
    grid->addWidget(pbBetween, 1, 3, 1, 3);

    QVBoxLayout *vv = static_cast<QVBoxLayout *>(pgValue->layout());
    leSearchValue2 = new QLineEdit(pgValue);
    leSearchValue2->setPlaceholderText(tr_("and..."));
    vv->insertWidget(vv->indexOf(leSearchValue) + 1, leSearchValue2);

    QVBoxLayout *vr = static_cast<QVBoxLayout *>(pgRelative->layout());
    leDelta = new QLineEdit(pgRelative);
    leDelta->setPlaceholderText(tr_("by exactly... (optional)"));
    leDelta->setValidator(new QRegularExpressionValidator(QRegularExpression("^\\d{0,10}$"), leDelta));
    vr->insertWidget(vr->indexOf(wRelCmp) + 1, leDelta);

    cbBcd = new QCheckBox(tr_("BCD digits"), gbDataType);
    cbBcd->setToolTip(tr_("One decimal digit per 4 bits: 0x1250 is 1250"));
    gbDataType->layout()->addWidget(cbBcd);
    cbExtRam = new QCheckBox(tr_("Cart RAM"), gbRegions);
    cbExtRam->setToolTip(tr_("Work RAM of the 1 MB or 4 MB cartridge"));
    gbRegions->layout()->addWidget(cbExtRam);

    pbUndo = new QPushButton(tr_("Undo"), this);
    pbUndo->setToolTip(tr_("Back to the results before the last search"));
    hlActions->addWidget(pbUndo);
    connect(pbUndo, &QPushButton::clicked, this, [this]() { undoPass(); });

    twSearchResults->setColumnCount(5);
    twSearchResults->headerItem()->setText(4, tr_("Frozen"));

    // under the list: what can be done with the selected address
    QHBoxLayout *act = new QHBoxLayout();
    pbSet = new QPushButton(tr_("Set value..."), panelRight);
    pbFreeze = new QPushButton(tr_("Freeze"), panelRight);
    pbFreeze->setToolTip(tr_("Keeps the current value, every frame, until it is released (not saved with the cheats)"));
    pbWho = new QPushButton(tr_("Who writes here?"), panelRight);
    pbWho->setToolTip(tr_("Memory breakpoint on both SH-2: shows the code that writes to this address"));
    act->addWidget(pbSet);
    act->addWidget(pbFreeze);
    act->addWidget(pbWho);
    act->addStretch();
    vlRight->addLayout(act);
    connect(pbSet, SIGNAL(clicked()), this, SLOT(onSetValue()));
    connect(pbFreeze, SIGNAL(clicked()), this, SLOT(onFreeze()));
    connect(pbWho, SIGNAL(clicked()), this, SLOT(onWatch()));

    lPaused->setText(tr_("The game can keep running: the values are live."));
    pbPause = new QPushButton(tr_("Pause the game"), this);
    pbSaveSearch = new QPushButton(tr_("Save search..."), this);
    pbLoadSearch = new QPushButton(tr_("Load search..."), this);
    int at = 1;
    hlFooter->insertWidget(at++, pbPause);
    hlFooter->insertWidget(at++, pbSaveSearch);
    hlFooter->insertWidget(at++, pbLoadSearch);
    connect(pbPause, SIGNAL(clicked()), this, SLOT(onPause()));
    connect(pbSaveSearch, SIGNAL(clicked()), this, SLOT(onSaveSearch()));
    connect(pbLoadSearch, SIGNAL(clicked()), this, SLOT(onLoadSearch()));
    for (QPushButton *b : findChildren<QPushButton *>()) b->setAutoDefault(false);
}

bool UICheatSearch::emulationReady() const
{
    if (mThread && mThread->init() < 0)
        return false;
    return LowWram && HighWram;
}

// Another game: the candidates, the undo steps and the breakpoints are gone.
void UICheatSearch::checkGame()
{
    if (!emulationReady())
    {
        mWatched.clear();
        return;
    }
    const QString game = CheatStore::gameKey();
    if (game == mGame)
        return;
    mGame = game;
    mWatched.clear();
    if (hasScannedRegions())
    {
        resetSearch();
        lHint->setText(tr_("Another game was loaded: the previous search was cleared."));
    }
}

void UICheatSearch::resetSearch()
{
    search.clear();
    mUndo.clear();
    listResults();
    updateUiState();
}

void UICheatSearch::showEvent(QShowEvent *e)
{
    QDialog::showEvent(e);
    checkGame();
    updateUiState();
    refreshValues();
}

void UICheatSearch::setupCards()
{
    fillCard(pbCardValue, tr_("An exact number"), tr_("Lives, ammo, score, money..."));
    fillCard(pbCardRelative, tr_("It went up or down"), tr_("You don't know the real value"));
    fillCard(pbCardPercent, tr_("A bar lost or gained a percentage"), tr_("Life bar, energy gauge..."));

    setDim(lSelectHint);
    setDim(lHistory);
    setDim(lPaused);
    setDim(lAdvSummary);
    setDim(lPercentPreview);
    setDim(lHint);
    setDim(lRelTitle);

    QFont f = lTitle->font();
    f.setPointSize(f.pointSize() + 6);
    f.setBold(true);
    lTitle->setFont(f);

    f = lFind->font();
    f.setBold(true);
    f.setPointSize(f.pointSize() + 1);
    lFind->setFont(f);
    lResultsTitle->setFont(f);
}

void UICheatSearch::applyStyle()
{
    // Only palette() colors are used, so the dialog follows light and dark themes
    setStyleSheet(QString::fromLatin1("QLabel[dim=\"true\"] { color: %1; }").arg(dimColor(this).name()) + QString::fromLatin1(
        "QFrame#panelLeft, QFrame#panelRight {"
        "  background: palette(base); border: 1px solid palette(mid); border-radius: 10px; }"

        "QLabel#lResultCount { border: 1px solid palette(mid); border-radius: 10px;"
        "  padding: 2px 10px; font-weight: 600; }"

        "QPushButton[card=\"true\"] { text-align: left; background: transparent;"
        "  border: 2px solid palette(mid); border-radius: 8px; }"
        "QPushButton[card=\"true\"]:hover { border-color: palette(highlight); }"
        "QPushButton[card=\"true\"]:checked { border-color: palette(highlight); background: palette(alternate-base); }"

        "QPushButton[segment=\"true\"] { border: 1px solid palette(mid); border-radius: 6px;"
        "  padding: 6px 10px; background: transparent; }"
        "QPushButton[segment=\"true\"]:hover { border-color: palette(highlight); }"
        "QPushButton[segment=\"true\"]:checked { background: palette(highlight);"
        "  color: palette(highlighted-text); border-color: palette(highlight); }"

        "QPushButton#pbSearch { background: palette(highlight); color: palette(highlighted-text);"
        "  border: none; border-radius: 8px; padding: 8px 18px; font-weight: 600; }"
        "QPushButton#pbSearch:disabled { background: palette(midlight); color: palette(mid); }"

        "QPushButton#pbRestart, QPushButton#pbAddCheat { border: 1px solid palette(mid);"
        "  border-radius: 8px; padding: 6px 14px; background: transparent; }"
        "QPushButton#pbRestart:hover, QPushButton#pbAddCheat:hover { border-color: palette(highlight); }"
        "QPushButton#pbRestart:disabled, QPushButton#pbAddCheat:disabled { color: palette(mid); }"

        "QLineEdit { border: 1px solid palette(mid); border-radius: 6px; padding: 6px 8px;"
        "  background: palette(base); }"
        "QLineEdit:focus { border-color: palette(highlight); }"

        "QTreeWidget { background: transparent; alternate-background-color: palette(alternate-base); border: none; }"
        "QTreeWidget::item { padding: 3px 4px; }"
        "QHeaderView::section { background: transparent; border: none;"
        "  border-bottom: 1px solid palette(mid); padding: 6px 8px; font-weight: 600; }"

        "QToolButton#tbAdvanced { border: none; font-weight: 600; }"
        "QGroupBox { border: 1px solid palette(mid); border-radius: 8px; margin-top: 12px; padding-top: 6px; }"
        "QGroupBox::title { subcontrol-origin: margin; left: 10px; padding: 0 4px; }"));
}

void UICheatSearch::loadPercentSettings()
{
    QSettings *s = QtYabause::settings();
    if (!s)
        return;
    dsbPercent->setValue(s->value("CheatSearch/Percent", dsbPercent->value()).toDouble());
    dsbTolerance->setValue(s->value("CheatSearch/Tolerance", dsbTolerance->value()).toDouble());
}

void UICheatSearch::savePercentSettings() const
{
    QSettings *s = QtYabause::settings();
    if (!s)
        return;
    s->setValue("CheatSearch/Percent", dsbPercent->value());
    s->setValue("CheatSearch/Tolerance", dsbTolerance->value());
}

bool UICheatSearch::hasScannedRegions() const
{
    for (int i = 0; i < search.count(); i++)
        if (search[i].scanned)
            return true;
    return false;
}

int UICheatSearch::compareMode() const
{
    if (pbCardValue->isChecked())
    {
        if (pbNot->isChecked()) return CmpNotEqual;
        if (pbBetween->isChecked()) return CmpBetween;
        if (pbLess->isChecked()) return CmpLessThan;
        if (pbGreater->isChecked()) return CmpGreaterThan;
        return CmpExact;
    }
    if (pbCardRelative->isChecked())
    {
        const bool by = !leDelta->text().isEmpty();
        if (pbInc->isChecked()) return by ? CmpIncreasedBy : CmpIncreased;
        if (pbChg->isChecked()) return CmpChanged;
        if (pbSame->isChecked()) return CmpUnchanged;
        return by ? CmpDecreasedBy : CmpDecreased;
    }
    return pbGained->isChecked() ? CmpIncreasedByPercent : CmpDecreasedByPercent;
}

int UICheatSearch::dataSize() const
{
    return rb8Bit->isChecked() ? SEARCHBYTE : (rb16Bit->isChecked() ? SEARCHWORD : SEARCHLONG);
}

// Current value of a row against the value of the last search.
void UICheatSearch::fillRow(QTreeWidgetItem *it)
{
    const int size = dataSize();
    const bool isSigned = rbSigned->isChecked(), bcd = cbBcd->isChecked();
    const QColor down(209, 52, 56), up(46, 160, 67);
    const QLocale loc;
    const u32 addr = it->data(0, Qt::UserRole).toUInt();
    const u32 prevRaw = it->data(2, Qt::UserRole).toUInt();
    const bool live = emulationReady();
    const u32 curRaw = live ? readRaw(addr, size) : prevRaw;
    const qint64 cur = toNumber(curRaw, size, isSigned, bcd);
    const qint64 prev = toNumber(prevRaw, size, isSigned, bcd);
    const QString rawText = "0x" + QString("%1").arg(curRaw, 2 << size, 16, QChar('0')).toUpper();

    it->setText(1, cur == NotBcd ? rawText : loc.toString(cur));
    it->setText(2, prev == NotBcd ? QString() : loc.toString(prev));
    it->setData(1, Qt::UserRole, (uint)curRaw);   // raw value, used by "Add Cheat"
    it->setToolTip(1, rawText);

    QString change;
    if (cur == prev)
        change = QString::fromUtf8("0 %");
    else if (prev == 0 || prev == NotBcd || cur == NotBcd)
        change = QString::fromUtf8("\xE2\x80\x94");   // em dash, no ratio against zero
    else
    {
        const double pct = (double)(cur - prev) * 100.0 / std::fabs((double)prev);
        change = QString::fromUtf8(cur < prev ? "\xE2\x96\xBC " : "\xE2\x96\xB2 ") + QString("%1%2 %").arg(pct > 0 ? "+" : "").arg(pct, 0, 'f', 1);
    }
    it->setText(3, change);
    it->setForeground(3, cur != prev ? QBrush(cur < prev ? down : up) : QBrush());
    it->setText(4, isFrozen(addr) ? tr_("yes") : QString());
}

void UICheatSearch::refreshValues()
{
    for (int i = 0; i < twSearchResults->topLevelItemCount(); i++)
        fillRow(twSearchResults->topLevelItem(i));
}

void UICheatSearch::listResults()
{
    const QLocale loc;
    bool selected = false;
    const u32 keep = selectedAddress(&selected);

    twSearchResults->setUpdatesEnabled(false);
    twSearchResults->clear();

    qint64 total = 0;
    int shown = 0;
    int passes = -1;

    for (int j = 0; j < search.count(); j++)
    {
        if (!search[j].scanned)
            continue;

        total += search[j].results.size();
        passes = (passes < 0) ? search[j].history.size() : qMin(passes, search[j].history.size());

        for (int i = 0; i < search[j].results.size() && shown < MaxDisplayedResults; i++, shown++)
        {
            const result_struct &res = search[j].results[i];
            QTreeWidgetItem* it = new QTreeWidgetItem(twSearchResults);
            it->setText(0, hexAddr(res.addr));
            it->setData(0, Qt::UserRole, (uint)res.addr);
            it->setData(2, Qt::UserRole, (uint)res.val);
            for (int c = 1; c <= 4; c++)
                it->setTextAlignment(c, Qt::AlignRight | Qt::AlignVCenter);
            fillRow(it);
            if (selected && res.addr == keep)
                twSearchResults->setCurrentItem(it);
        }
    }
    twSearchResults->setUpdatesEnabled(true);

    // Results page or empty-state page
    swResults->setCurrentIndex(shown > 0 ? 1 : 0);
    if (!hasScannedRegions())
        lEmpty->setText(tr_("<h3>Find where a game stores a value</h3>"
                            "<p>1. Pick what you know on the left, then press <b>Search</b> or <b>Take snapshot</b>.<br>"
                            "2. Play until the value changes: this window can stay open.<br>"
                            "3. Search again until only a few addresses remain.<br>"
                            "4. Double-click an address to turn it into a cheat.</p>"));
    else
        lEmpty->setText(tr_("<h3>No address matches</h3>"
                            "<p>Press <b>Undo</b> to go back one step, try a larger tolerance, check the data size in "
                            "<i>Advanced options</i>, or press <b>New search</b> to start over.</p>"));

    // Result counter and narrowing history
    if (!hasScannedRegions())
        lResultCount->setText(tr_("No search yet"));
    else if (total == 1)
        lResultCount->setText(tr_("1 result"));
    else
        lResultCount->setText(tr_("%1 results").arg(loc.toString(total)));

    QString history;
    if (passes >= 2)
    {
        QStringList steps;
        const int first = qMax(0, passes - 6);
        for (int k = first; k < passes; k++)
        {
            qint64 n = 0;
            for (int j = 0; j < search.count(); j++)
                if (search[j].scanned && k < search[j].history.size())
                    n += search[j].history[k];
            steps << loc.toString(n);
        }
        history = tr_("Narrowing down: ") + (first > 0 ? QString::fromUtf8("\xE2\x80\xA6 \xE2\x86\x92 ") : QString())
                  + steps.join(QString::fromUtf8(" \xE2\x86\x92 "));
    }
    lHistory->setText(history);
    lHistory->setVisible(!history.isEmpty());

    if (shown == 0)
        lSelectHint->setText(QString());
    else if (total > shown)
        lSelectHint->setText(tr_("Showing the first %1. Narrow down the search to see the rest.").arg(loc.toString(shown)));
    else
        lSelectHint->setText(tr_("Double-click an address to add it as a cheat."));
}

void UICheatSearch::adjustSearchValueQValidator()
{
    qint64 minVal, maxVal;
    valueRange(dataSize(), rbSigned->isChecked(), &minVal, &maxVal, cbBcd->isChecked());
    QLineEdit *edits[2] = { leSearchValue, leSearchValue2 };
    for (int k = 0; k < 2; k++)
    {
        delete edits[k]->validator();
        // the range itself is checked by the search (32-bit does not fit an int)
        edits[k]->setValidator(new QRegularExpressionValidator(
            QRegularExpression(minVal < 0 ? "^-?\\d{0,10}$" : "^\\d{0,10}$"), edits[k]));
    }
}

void UICheatSearch::updateSteps(int step)
{
    const QColor on = palette().color(QPalette::Highlight);
    const QColor done = palette().color(QPalette::WindowText);
    const QColor off = dimColor(this);
    const char *names[3] = { "Search", "Narrow down", "Add cheat" };

    QStringList parts;
    for (int i = 0; i < 3; i++)
    {
        QString text = tr_(names[i]);
        QString mark = (i < step) ? QString::fromUtf8("\xE2\x9C\x93") : QString::number(i + 1);
        QString html = QString("%1&nbsp;%2").arg(mark).arg(text);
        if (i == step)
            html = QString("<b><span style=\"color:%1\">%2</span></b>").arg(on.name()).arg(html);
        else
            html = QString("<span style=\"color:%1\">%2</span>").arg((i < step ? done : off).name()).arg(html);
        parts << html;
    }
    lSteps->setText(parts.join(QString::fromUtf8("&nbsp;&nbsp;\xE2\x80\xBA&nbsp;&nbsp;")));
}

void UICheatSearch::updateUiState()
{
    const bool scanned = hasScannedRegions();
    const int mode = compareMode();
    const QLocale loc;

    const qint64 count = candidates();
    const bool extension = !extensionRam().isEmpty() && emulationReady();
    cbExtRam->setEnabled(extension && !scanned);
    if (!extension && !scanned) cbExtRam->setChecked(false);
    leSearchValue2->setVisible(mode == CmpBetween);

    // Only the options that make sense for the chosen kind of search are shown
    swOptions->setCurrentIndex(categoryOf(mode));

    // Size and memory areas are fixed once a search has started, otherwise the
    // stored values and addresses would no longer match what is being read
    rbDataSize->setEnabled(!scanned);
    gbRegions->setEnabled(!scanned);
    cbBcd->setEnabled(!scanned);

    pbUndo->setEnabled(!mUndo.isEmpty());
    pbSaveSearch->setEnabled(scanned);

    const bool relativeFirstPass = isRelativeMode(mode) && !scanned;
    pbSearch->setText(tr_(relativeFirstPass ? "Take snapshot" : "Search"));

    bool canSearch = true;
    if (needsValue(mode) && leSearchValue->text().isEmpty())
        canSearch = false;
    if (mode == CmpBetween && leSearchValue2->text().isEmpty())
        canSearch = false;
    if (!scanned && !cbHighWram->isChecked() && !cbLowWram->isChecked() && !cbExtRam->isChecked())
        canSearch = false;
    if ((scanned && count == 0) || !emulationReady())
        canSearch = false;
    pbSearch->setEnabled(canSearch);

    pbRestart->setEnabled(scanned);
    on_twSearchResults_itemSelectionChanged();

    // Percentage example
    if (isPercentMode(mode))
    {
        const double p = dsbPercent->value();
        if (mode == CmpDecreasedByPercent)
            lPercentPreview->setText(p < 100.0
                ? tr_("Example: 100 \xE2\x86\x92 %1 is a loss of %2 %.").arg(100.0 - p, 0, 'f', 1).arg(p, 0, 'f', 1)
                : tr_("A loss of 100 % or more means the value reached zero."));
        else
            lPercentPreview->setText(tr_("Example: 100 \xE2\x86\x92 %1 is a gain of %2 %.").arg(100.0 + p, 0, 'f', 1).arg(p, 0, 'f', 1));
    }

    // Advanced options summary, visible even when the section is folded
    const QString sep = QString::fromUtf8(" \xC2\xB7 ");
    const int size = rb8Bit->isChecked() ? 8 : (rb16Bit->isChecked() ? 16 : 32);
    QString regions;
    if (cbHighWram->isChecked() && cbLowWram->isChecked()) regions = tr_("High + Low WRAM");
    else if (cbHighWram->isChecked()) regions = tr_("High WRAM");
    else if (cbLowWram->isChecked()) regions = tr_("Low WRAM");
    else regions = tr_("no memory selected");
    if (cbExtRam->isChecked())
        regions = (cbHighWram->isChecked() || cbLowWram->isChecked()) ? regions + " + " + tr_("Cart RAM") : tr_("Cart RAM");
    lAdvSummary->setText(QString("%1-bit").arg(size) + sep + (rbSigned->isChecked() ? tr_("Signed") : tr_("Unsigned")) + sep + regions);

    // Contextual help
    QString hint;
    switch (categoryOf(mode))
    {
        case 0:
            hint = tr_("Search, change the value in the game, then search again until only a few addresses remain.");
            break;
        case 1:
            hint = tr_("Each address is compared with its value at the previous search.");
            break;
        default:
            hint = tr_("A life bar going from full to 60 % lost 40 %: enter 40. The tolerance absorbs rounding.");
            break;
    }
    if (relativeFirstPass)
        hint = tr_("Take a snapshot now, play until the value changes, then search.");
    lHint->setText(hint);

    // Step indicator: search -> narrow down -> add cheat
    int step = 0;
    if (scanned)
        step = (count >= 1 && count <= FewCandidates) ? 2 : 1;
    updateSteps(step);
}

void UICheatSearch::onCompareChanged()
{
    updateUiState();
}

void UICheatSearch::on_tbAdvanced_toggled(bool checked)
{
    wAdvanced->setVisible(checked);
    tbAdvanced->setArrowType(checked ? Qt::DownArrow : Qt::RightArrow);
}

u32 UICheatSearch::selectedAddress(bool *ok) const
{
    const QList<QTreeWidgetItem *> sel = twSearchResults->selectedItems();
    *ok = !sel.isEmpty();
    return *ok ? sel.first()->data(0, Qt::UserRole).toUInt() : 0;
}

qint64 UICheatSearch::candidates() const
{
    qint64 n = 0;
    for (int i = 0; i < search.count(); i++)
        n += search[i].results.size();
    return n;
}

QVector<u32> UICheatSearch::addresses(int max) const
{
    QVector<u32> v;
    for (int j = 0; j < search.count(); j++)
        for (int i = 0; i < search[j].results.size() && v.size() < max; i++)
            v.append(search[j].results[i].addr);
    return v;
}

void UICheatSearch::undoPass()
{
    if (mUndo.isEmpty())
        return;
    search = mUndo.takeLast();
    listResults();
    updateUiState();
}

void UICheatSearch::on_twSearchResults_itemSelectionChanged()
{
    bool one = false;
    const u32 addr = selectedAddress(&one);
    pbAddCheat->setEnabled(one);
    pbSet->setEnabled(one && emulationReady());
    pbFreeze->setEnabled(one && emulationReady());
    pbFreeze->setText(tr_(one && isFrozen(addr) ? "Release" : "Freeze"));
    pbWho->setEnabled(!mWatched.isEmpty() || (one && emulationReady()));
    pbWho->setText(tr_(mWatched.isEmpty() ? "Who writes here?" : "Stop watching"));
}

void UICheatSearch::on_twSearchResults_itemDoubleClicked(QTreeWidgetItem *item, int)
{
    if (item)
        on_pbAddCheat_clicked();
}

void UICheatSearch::on_leSearchValue_textChanged(const QString &)
{
    updateUiState();
}

void UICheatSearch::on_rbUnsigned_toggled(bool checked)
{
    if (!checked) return;
    adjustSearchValueQValidator();
    listResults();
    updateUiState();
}

void UICheatSearch::on_rbSigned_toggled(bool checked)
{
    if (!checked) return;
    adjustSearchValueQValidator();
    listResults();
    updateUiState();
}

void UICheatSearch::on_rb8Bit_toggled(bool checked) { if (checked) { adjustSearchValueQValidator(); updateUiState(); } }
void UICheatSearch::on_rb16Bit_toggled(bool checked) { if (checked) { adjustSearchValueQValidator(); updateUiState(); } }
void UICheatSearch::on_rb32Bit_toggled(bool checked) { if (checked) { adjustSearchValueQValidator(); updateUiState(); } }

void UICheatSearch::on_pbRestart_clicked()
{
    resetSearch();
}

void UICheatSearch::on_pbSearch_clicked()
{
    checkGame();
    if (!emulationReady())
        return;

    ScanParams p;
    p.mode = compareMode();
    p.size = dataSize();
    p.isSigned = rbSigned->isChecked();
    p.bcd = cbBcd->isChecked();
    p.value = 0;
    p.value2 = 0;
    p.percent = dsbPercent->value();
    p.tolerance = dsbTolerance->value();

    qint64 minVal, maxVal;
    valueRange(p.size, p.isSigned, &minVal, &maxVal, p.bcd);
    if (needsValue(p.mode))
    {
        bool ok = false, ok2 = true;
        p.value = leSearchValue->text().toLongLong(&ok);
        if (p.mode == CmpBetween)
            p.value2 = leSearchValue2->text().toLongLong(&ok2);
        else
            p.value2 = p.value;
        if (!ok || !ok2 || p.value < minVal || p.value > maxVal || p.value2 < minVal || p.value2 > maxVal)
        {
            lHint->setText(QString("<span style=\"color:#d13438\">%1</span>")
                           .arg(tr_("Value out of range for this data type (%1 to %2).").arg(minVal).arg(maxVal)));
            return;
        }
    }
    else if (p.mode == CmpDecreasedBy || p.mode == CmpIncreasedBy)
        p.value = leDelta->text().toLongLong();

    QList<cheatsearch_struct> before = search;
    if (search.isEmpty())
    {
        QList<QPair<u32, u32> > areas;
        if (cbHighWram->isChecked()) areas << qMakePair(HighWramStart, HighWramEnd);
        if (cbLowWram->isChecked()) areas << qMakePair(LowWramStart, LowWramEnd);
        if (cbExtRam->isChecked()) areas << extensionRam();
        for (int i = 0; i < areas.count(); i++)
        {
            cheatsearch_struct r;
            r.startAddr = areas[i].first;
            r.endAddr = areas[i].second;
            search.append(r);
        }
        mGame = CheatStore::gameKey();
    }

    QApplication::setOverrideCursor(Qt::WaitCursor);
    for (int i = 0; i < search.count(); i++)
        runPass(search[i], p);
    QApplication::restoreOverrideCursor();

    mUndo.append(before);
    while (mUndo.size() > MaxUndo)
        mUndo.removeFirst();

    savePercentSettings();
    listResults();
    updateUiState();
}

void UICheatSearch::on_pbAddCheat_clicked()
{
    bool one = false;
    const u32 selected = selectedAddress(&one);
    if (!one) return;
    const u32 raw = twSearchResults->selectedItems().first()->data(1, Qt::UserRole).toUInt();

    UICheatRaw d(this);
    d.leAddress->setText(hexAddr(selected).mid(2));
    d.leValue->setText(QString::number(raw, 16).toUpper());
    d.rbByte->setChecked(rb8Bit->isChecked());
    d.rbWord->setChecked(rb16Bit->isChecked());
    d.rbLong->setChecked(rb32Bit->isChecked());

    if (!d.exec())
        return;

    // No type selected: nothing sensible can be added.
    if (d.type() == -1) {
        CommonDialogs::error(tr_("Select a code type (Enable, Byte, Word or Long)."));
        return;
    }

    // The hex validators accept an empty field, and toUInt() then returns 0:
    // without these checks a cheat was silently written to 0x00000000 (BIOS).
    bool addrOk = false;
    bool valOk = false;
    const u32 addr = d.leAddress->text().trimmed().toUInt(&addrOk, 16);
    const u32 val = d.leValue->text().trimmed().toUInt(&valOk, 16);
    if (!addrOk || !valOk) {
        CommonDialogs::error(tr_("Invalid Address or Value"));
        return;
    }

    if (CheatAddCode(d.type(), addr, val) != 0) {
        CommonDialogs::error(tr_("Unable to add code"));
        return;
    }

    int count;
    CheatGetList(&count);
    QByteArray desc = CheatStore::encodeDesc(d.teDescription->toPlainText());
    CheatChangeDescriptionByIndex(count - 1, desc.data());
    CheatStore::save();
}

// ===========================================================================
// The selected address: set, freeze, watch
// ===========================================================================

bool UICheatSearch::setValue(u32 addr, const QString &text)
{
    if (!emulationReady())
        return false;
    const int size = dataSize();
    const QString t = text.trimmed();
    bool ok = false;
    u32 raw = 0;
    if (t.startsWith("0x", Qt::CaseInsensitive))
    {
        raw = t.mid(2).toUInt(&ok, 16);
        ok = ok && (size == SEARCHLONG || raw < (1u << (8 << size)));
    }
    else
    {
        const qint64 v = t.toLongLong(&ok);
        qint64 minVal, maxVal;
        valueRange(size, rbSigned->isChecked(), &minVal, &maxVal, cbBcd->isChecked());
        ok = ok && v >= minVal && v <= maxVal;
        raw = cbBcd->isChecked() ? toBcd(v) : (u32)v;
    }
    if (!ok)
        return false;
    // a frozen address takes the new value
    if (isFrozen(addr)) { toggleFreeze(addr); writeRaw(addr, size, raw); toggleFreeze(addr); }
    else writeRaw(addr, size, raw);
    refreshValues();
    return true;
}

void UICheatSearch::onSetValue()
{
    bool one = false;
    const u32 addr = selectedAddress(&one);
    if (!one) return;
    bool ok = false;
    const QString text = QInputDialog::getText(this, windowTitle(), tr_("New value at %1 (decimal, or 0x...)").arg(hexAddr(addr)),
                                               QLineEdit::Normal, QString(), &ok);
    if (ok && !setValue(addr, text))
        lHint->setText(tr_("Value out of range for this data type."));
}

bool UICheatSearch::isFrozen(u32 addr) const
{
    const std::vector<CheatStore::Code> codes = CheatStore::read();
    for (size_t i = 0; i < codes.size(); i++)
        if (codes[i].addr == addr && CheatStore::isFrozen(codes[i]))
            return true;
    return false;
}

// A freeze is a cheat written every frame, put at the head of the list so that
// no condition of another cheat can apply to it.
bool UICheatSearch::toggleFreeze(u32 addr)
{
    if (!emulationReady())
        return false;
    std::vector<CheatStore::Code> codes = CheatStore::read();
    bool removed = false;
    for (size_t i = codes.size(); i > 0; i--)
        if (codes[i - 1].addr == addr && CheatStore::isFrozen(codes[i - 1]))
        {
            codes.erase(codes.begin() + (i - 1));
            removed = true;
        }
    if (!removed)
    {
        const int size = dataSize();
        CheatStore::Code c = { size == SEARCHBYTE ? CHEATTYPE_BYTEWRITE : size == SEARCHWORD ? CHEATTYPE_WORDWRITE : CHEATTYPE_LONGWRITE,
                               addr, readRaw(addr, size), 1, QString("%1 %2").arg(CheatStore::FreezePrefix, hexAddr(addr)) };
        codes.insert(codes.begin(), c);
    }
    const bool ok = CheatStore::write(codes);
    refreshValues();
    on_twSearchResults_itemSelectionChanged();
    return ok;
}

void UICheatSearch::onFreeze()
{
    bool one = false;
    const u32 addr = selectedAddress(&one);
    if (one) toggleFreeze(addr);
}

// Memory breakpoints catch the first address of an access: the byte itself, the
// word and the long that hold it.
bool UICheatSearch::watchWrites(u32 addr, QString *why)
{
    auto fail = [&](const QString &m) { if (why) *why = m; return false; };
    stopWatching();
    if (!emulationReady() || !MSH2 || !SSH2 || !SH2Core)
        return fail(tr_("Start a game first."));
    if (SH2Core->id != SH2CORE_KRONOS_DEBUG_INTERPRETER)
        return fail(tr_("Memory breakpoints only work with the SH-2 core \"%1\". Choose it in the settings, "
                        "restart the game and try again.").arg(QtYabause::translate(SH2KronosDebugInterpreter.Name)));

    const u32 a = addr & 0x0FFFFFFF;
    SH2_struct *cpus[2] = { MSH2, SSH2 };
    const int bytes = 1 << dataSize();
    QVector<u32> where;
    for (int i = 0; i < bytes; i++)
    {
        const u32 candidates3[3] = { a + i, (a + i) & ~1u, (a + i) & ~3u };
        for (int k = 0; k < 3; k++)
            if (!where.contains(candidates3[k]))
                where.append(candidates3[k]);
    }
    // a breakpoint of the user on one of these addresses must stay as it is
    for (int c = 0; c < 2; c++)
    {
        const memorybreakpoint_struct *list = SH2GetMemoryBreakpointList(cpus[c]);
        for (int i = 0; i < cpus[c]->bp.nummemorybreakpoints; i++)
            if (where.contains(list[i].addr))
                return fail(tr_("There is already a memory breakpoint on this address: remove it in the SH-2 debugger first."));
        if (cpus[c]->bp.nummemorybreakpoints + where.size() > SH2_MAX_BREAKPOINTS)
            return fail(tr_("Too many memory breakpoints: remove some in the SH-2 debugger first."));
    }

    // cheats writing there would hide what the game does: switched off
    std::vector<CheatStore::Code> codes = CheatStore::read(), kept;
    int off = 0;
    for (size_t i = 0; i < codes.size(); i++)
    {
        CheatStore::Code c = codes[i];
        const int len = c.type == CHEATTYPE_LONGWRITE ? 4 : c.type == CHEATTYPE_WORDWRITE ? 2 : 1;
        const u32 at = c.addr & 0x0FFFFFFF;
        const bool hits = c.type != CHEATTYPE_ENABLE && c.enable && at < a + bytes && at + len > a;
        if (hits && CheatStore::isFrozen(c))
            continue;
        if (hits) { c.enable = 0; off++; }
        kept.push_back(c);
    }
    CheatStore::write(kept);
    CheatStore::save();

    for (int c = 0; c < 2; c++)
        for (int i = 0; i < where.size(); i++)
            SH2AddMemoryBreakpoint(cpus[c], where[i], BREAK_BYTEWRITE | BREAK_WORDWRITE | BREAK_LONGWRITE);
    mWatched = where;
    if (why)
        *why = tr_("Watching %1: run the game, the debugger offers to open at the next write.").arg(hexAddr(addr))
               + (off ? " " + tr_("%1 cheat code(s) writing there were switched off.").arg(off) : QString());
    refreshValues();
    on_twSearchResults_itemSelectionChanged();
    return true;
}

void UICheatSearch::stopWatching()
{
    if (!mWatched.isEmpty() && emulationReady() && MSH2 && SSH2)
        for (int i = 0; i < mWatched.size(); i++)
        {
            SH2DelMemoryBreakpoint(MSH2, mWatched[i]);
            SH2DelMemoryBreakpoint(SSH2, mWatched[i]);
        }
    mWatched.clear();
    on_twSearchResults_itemSelectionChanged();
}

void UICheatSearch::onWatch()
{
    if (!mWatched.isEmpty())
    {
        stopWatching();
        lHint->setText(tr_("Not watching any more."));
        return;
    }
    bool one = false;
    const u32 addr = selectedAddress(&one);
    if (!one) return;
    QString msg;
    if (watchWrites(addr, &msg))
        lHint->setText(msg);
    else
        QMessageBox::information(this, windowTitle(), msg);
}

// ===========================================================================
// Game, live values, saved searches
// ===========================================================================

void UICheatSearch::onPause()
{
    if (mThread && mThread->init() >= 0)
        mThread->pauseEmulation(!mThread->emulationPaused(), false);
    onTick();
}

void UICheatSearch::onTick()
{
    if (!isVisible())
        return;
    const bool ready = emulationReady();
    checkGame();
    // removed in the SH-2 debugger, or the game was started again
    if (ready && !mWatched.isEmpty() && MSH2 && SH2GetMemoryBreakpointList(MSH2))
    {
        bool there = false;
        for (int i = 0; i < MSH2->bp.nummemorybreakpoints; i++)
            there = there || mWatched.contains(MSH2->bp.memorybreakpoint[i].addr);
        if (!there)
        {
            mWatched.clear();
            on_twSearchResults_itemSelectionChanged();
        }
    }
    pbPause->setEnabled(ready && mThread);
    pbPause->setText(tr_(ready && mThread && mThread->emulationPaused() ? "Resume the game" : "Pause the game"));
    if (ready != pbSearch->property("ready").toBool())
    {
        pbSearch->setProperty("ready", ready);
        updateUiState();
    }
    if (ready)
        refreshValues();
}

static const quint32 kSearchMagic = 0x4B435331;   // "KCS1"

bool UICheatSearch::saveSearch(const QString &path) const
{
    QSaveFile f(path);
    if (!f.open(QIODevice::WriteOnly))
        return false;
    QDataStream out(&f);
    out.setVersion(QDataStream::Qt_5_0);
    out << kSearchMagic << mGame << qint32(dataSize()) << rbSigned->isChecked() << cbBcd->isChecked() << qint32(search.size());
    for (int j = 0; j < search.size(); j++)
    {
        const cheatsearch_struct &r = search[j];
        out << quint32(r.startAddr) << quint32(r.endAddr) << r.scanned << r.history << qint32(r.results.size());
        for (int i = 0; i < r.results.size(); i++)
            out << quint32(r.results[i].addr) << quint32(r.results[i].val);
    }
    return out.status() == QDataStream::Ok && f.commit();
}

bool UICheatSearch::loadSearch(const QString &path, QString *why)
{
    auto fail = [&](const QString &m) { if (why) *why = m; return false; };
    QFile f(path);
    if (!f.open(QIODevice::ReadOnly))
        return fail(tr_("Unable to load file"));
    QDataStream in(&f);
    in.setVersion(QDataStream::Qt_5_0);
    quint32 magic = 0;
    QString game;
    qint32 size = 0, regions = 0;
    bool isSigned = false, bcd = false;
    in >> magic >> game >> size >> isSigned >> bcd >> regions;
    if (in.status() != QDataStream::Ok || magic != kSearchMagic || size < SEARCHBYTE || size > SEARCHLONG || regions < 1 || regions > 8)
        return fail(tr_("This is not a saved cheat search."));
    if (emulationReady() && game != CheatStore::gameKey())
        return fail(tr_("This search belongs to another game (%1).").arg(game));
    QList<cheatsearch_struct> loaded;
    for (int j = 0; j < regions; j++)
    {
        cheatsearch_struct r;
        quint32 a = 0, b = 0;
        qint32 n = 0;
        in >> a >> b >> r.scanned >> r.history >> n;
        // only the memories that can be searched
        const bool known = (a == HighWramStart && b == HighWramEnd) || (a == LowWramStart && b == LowWramEnd)
                           || (a >= 0x02400000 && b <= 0x02800000 && a < b);
        if (in.status() != QDataStream::Ok || !known || n < 0 || (quint32)n > (b - a) >> size)
            return fail(tr_("This is not a saved cheat search."));
        r.startAddr = a;
        r.endAddr = b;
        r.results.reserve(n);
        for (int i = 0; i < n; i++)
        {
            quint32 addr = 0, val = 0;
            in >> addr >> val;
            if (in.status() != QDataStream::Ok || addr < a || addr >= b)
                return fail(tr_("This is not a saved cheat search."));
            result_struct e;
            e.addr = addr;
            e.val = val;
            r.results.append(e);
        }
        loaded.append(r);
    }

    search.clear();
    mUndo.clear();
    {
        QSignalBlocker b1(rb8Bit), b2(rb16Bit), b3(rb32Bit), b4(rbSigned), b5(rbUnsigned), b6(cbBcd);
        (size == SEARCHBYTE ? rb8Bit : size == SEARCHWORD ? rb16Bit : rb32Bit)->setChecked(true);
        (isSigned ? rbSigned : rbUnsigned)->setChecked(true);
        cbBcd->setChecked(bcd);
        rbSigned->setEnabled(!bcd);
    }
    search = loaded;
    mGame = game;
    adjustSearchValueQValidator();
    listResults();
    updateUiState();
    return true;
}

void UICheatSearch::onSaveSearch()
{
    const QString file = CommonDialogs::getSaveFileName(mGame + ".kcs", tr_("Save the search"), tr_("Cheat search (*.kcs)"));
    if (!file.isEmpty() && !saveSearch(file))
        CommonDialogs::error(tr_("Unable to save file"));
}

void UICheatSearch::onLoadSearch()
{
    const QString file = CommonDialogs::getOpenFileName(".", tr_("Load a search"), tr_("Cheat search (*.kcs)"));
    QString why;
    if (!file.isEmpty() && !loadSearch(file, &why))
        CommonDialogs::error(why);
}
