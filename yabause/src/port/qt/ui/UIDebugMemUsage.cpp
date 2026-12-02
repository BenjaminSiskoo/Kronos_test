/*  Fenetre « Memory & Bus Usage » du debogueur (voir UIDebugMemUsage.h). */

#include "UIDebugMemUsage.h"
#include "../QtYabause.h"
#include "UIDebugStepBar.h"
#include "UIDebugStyle.h"

#include <QTabWidget>
#include <QLabel>
#include <QComboBox>
#include <QCheckBox>
#include <QVBoxLayout>
#include <QHBoxLayout>
#include <QPushButton>
#include <QWidget>
#include <QPainter>
#include <QPen>
#include <QBrush>
#include <QColor>
#include <QFont>
#include <QMouseEvent>
#include <QToolTip>
#include <QString>
#include <QStringList>
#include <QPolygonF>
#include <QPointF>
#include <QRectF>
#include <algorithm>
#include <cmath>
#include <utility>
#include <vector>
#include <string.h>
#include <stdlib.h>

extern "C" {
#include "scsp.h"
#include "memory.h"
#include "scu.h"
#include "vdp2.h"
#include "vdp2debug.h"
}

namespace {

QString hex5(quint32 v)
{
    return QStringLiteral("0x") + QStringLiteral("%1").arg(v, 5, 16, QLatin1Char('0')).toUpper();
}

QString kb1(double bytes)
{
    return QStringLiteral("%1 KB").arg(bytes / 1024.0, 0, 'f', 1);
}

QString swatch(const QColor &c)
{
    return QStringLiteral("<span style=\"background-color:%1\">&nbsp;&nbsp;&nbsp;&nbsp;</span> ").arg(c.name());
}

// ---------------------------------------------------------------------------
// Carte lineaire d'une RAM : lignes de rowBytes octets. En fond, l'occupation
// par bloc (0-100) ; par-dessus, des segments colores (zones que le materiel
// referencie) et des reperes horizontaux (limites de banques).
struct Seg {
    quint32 addr;
    quint32 size;
    QColor color;
    QString tip;
};

struct Mark {
    quint32 addr;
    QString label;
};

class UsageMap : public QWidget
{
public:
    UsageMap(quint32 total, quint32 rowBytes, quint32 blockBytes, QWidget *parent)
        : QWidget(parent), mTotal(total), mRowBytes(rowBytes), mBlock(blockBytes)
    {
        setMouseTracking(true);
        setMinimumSize(520, rows() * kRowH + 2);
        setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Fixed);
        setFixedHeight(rows() * kRowH + 2);
    }
    // heat : 0-100 par bloc ; tips : texte d'infobulle par bloc (peut etre vide).
    void setHeat(const std::vector<unsigned char> &h, const std::vector<QString> &tips = std::vector<QString>())
    {
        mHeat = h;
        mTips = tips;
        update();
    }
    void setSegs(const std::vector<Seg> &s) { mSegs = s; update(); }
    void setMarks(const std::vector<Mark> &m) { mMarks = m; update(); }
    void setHeatLabel(const QString &t) { mHeatLabel = t; }

protected:
    void paintEvent(QPaintEvent *) override
    {
        QPainter p(this);
        p.fillRect(rect(), DbgStyle::canvas(this));
        QFont f(font());
        f.setPixelSize(10);
        p.setFont(f);
        const int w = width() - kMargin - 2;
        const int nrows = rows();
        for (int r = 0; r < nrows; r++) {
            const int y = r * kRowH + 1;
            p.setPen(DbgStyle::dim(this));
            p.drawText(2, y, kMargin - 4, kRowH - 2, Qt::AlignVCenter | Qt::AlignLeft, hex5((quint32)r * mRowBytes));
            p.fillRect(kMargin, y, w, kRowH - 2, DbgStyle::track(this));
            for (quint32 b = 0; b < mRowBytes / mBlock; b++) {
                const quint32 blk = ((quint32)r * mRowBytes) / mBlock + b;
                if (blk >= mHeat.size()) break;
                const int pc = mHeat[blk];
                if (pc == 0) continue;
                const int x0 = kMargin + (int)((double)(b * mBlock) / mRowBytes * w);
                const int x1 = kMargin + (int)((double)((b + 1) * mBlock) / mRowBytes * w);
                p.fillRect(x0, y, std::max(1, x1 - x0), kRowH - 2, QColor(90, 120, 190, std::min(255, 40 + pc * 2)));
            }
            p.setPen(DbgStyle::mix(palette().color(QPalette::Base), palette().color(QPalette::WindowText), 0.22));
            p.drawRect(kMargin, y, w, kRowH - 3);
        }
        for (size_t i = 0; i < mSegs.size(); i++) {
            const Seg &s = mSegs[i];
            quint32 a = s.addr;
            const quint32 end = std::min(mTotal, s.addr + s.size);
            while (a < end) {
                const quint32 row = a / mRowBytes;
                const quint32 rowEnd = (row + 1) * mRowBytes;
                const quint32 segEnd = std::min(end, rowEnd);
                const int x0 = kMargin + (int)((double)(a - row * mRowBytes) / mRowBytes * w);
                const int x1 = kMargin + (int)((double)(segEnd - row * mRowBytes) / mRowBytes * w);
                p.fillRect(x0, (int)row * kRowH + 1, std::max(2, x1 - x0), kRowH - 2, s.color);
                p.setPen(s.color.darker(160));
                p.drawRect(x0, (int)row * kRowH + 1, std::max(2, x1 - x0), kRowH - 3);
                a = segEnd;
            }
        }
        for (size_t i = 0; i < mMarks.size(); i++) {
            const int y = (int)(mMarks[i].addr / mRowBytes) * kRowH;
            p.setPen(QPen(QColor(0, 0, 0), 2));
            p.drawLine(kMargin, y, kMargin + w, y);
            p.setPen(QColor(0, 0, 0));
            p.drawText(kMargin + w - 90, y + 1, 88, kRowH - 2, Qt::AlignVCenter | Qt::AlignRight, mMarks[i].label);
        }
    }

    void mouseMoveEvent(QMouseEvent *e) override
    {
        const int w = width() - kMargin - 2;
        const int x = e->pos().x() - kMargin;
        const int row = e->pos().y() / kRowH;
        if (x < 0 || x >= w || row < 0 || row >= rows()) { QToolTip::hideText(); return; }
        const quint32 addr = (quint32)row * mRowBytes + (quint32)((double)x / w * mRowBytes);
        if (addr >= mTotal) { QToolTip::hideText(); return; }
        QString t = hex5(addr);
        const quint32 blk = addr / mBlock;
        if (blk < mTips.size() && !mTips[blk].isEmpty())
            t += QStringLiteral("   ") + mTips[blk];
        else if (blk < mHeat.size())
            t += QStringLiteral("   %1: %2 % of the %3 KB block").arg(mHeatLabel.isEmpty() ? QStringLiteral("non-zero") : mHeatLabel)
                     .arg((int)mHeat[blk]).arg(mBlock / 1024);
        int shown = 0;
        for (size_t i = 0; i < mSegs.size() && shown < 4; i++) {
            if (addr >= mSegs[i].addr && addr < mSegs[i].addr + mSegs[i].size) {
                t += QStringLiteral("\n") + mSegs[i].tip;
                shown++;
            }
        }
        QToolTip::showText(e->globalPos(), t, this);
    }

private:
    static const int kRowH = 18;
    static const int kMargin = 60;
    int rows() const { return (int)((mTotal + mRowBytes - 1) / mRowBytes); }
    quint32 mTotal, mRowBytes, mBlock;
    std::vector<unsigned char> mHeat;
    std::vector<QString> mTips;
    std::vector<Seg> mSegs;
    std::vector<Mark> mMarks;
    QString mHeatLabel;
};

// ---------------------------------------------------------------------------
// CRAM : une case par entree, couleur reelle ; les entrees qu'aucun NBG ne lit
// sont estompees, les autres portent une bande par ecran.
class CramView : public QWidget
{
public:
    CramView(int entries, const std::vector<unsigned char> &use, QWidget *parent)
        : QWidget(parent), mEntries(entries), mUse(use)
    {
        setMouseTracking(true);
        for (int i = 0; i < mEntries; i++) mRgb.push_back(Vdp2DebugGetCramRgb(i));
        setFixedSize(kCols * kCell + 2, (mEntries / kCols) * kCell + 2);
    }
    static QColor screenColor(int n)
    {
        static const QColor c[4] = { QColor(220, 60, 60), QColor(60, 170, 70), QColor(60, 100, 220), QColor(230, 160, 40) };
        return c[n & 3];
    }

protected:
    void paintEvent(QPaintEvent *) override
    {
        QPainter p(this);
        p.fillRect(rect(), DbgStyle::canvas(this));
        for (int i = 0; i < mEntries; i++) {
            const int x = (i % kCols) * kCell + 1, y = (i / kCols) * kCell + 1;
            const quint32 c = mRgb[i];
            p.fillRect(x, y, kCell - 1, kCell - 1, QColor((c >> 16) & 0xFF, (c >> 8) & 0xFF, c & 0xFF));
            const int u = (i < (int)mUse.size()) ? mUse[i] : 0;
            if (u == 0) {
                p.fillRect(x, y, kCell - 1, kCell - 1, QColor(255, 255, 255, 150));
            } else {
                int cnt = 0;
                for (int n = 0; n < 4; n++) if (u & (1 << n)) cnt++;
                int k = 0;
                for (int n = 0; n < 4; n++) {
                    if (!(u & (1 << n))) continue;
                    const int h = (kCell - 1) / cnt;
                    p.fillRect(x, y + (kCell - 1) - (k + 1) * h, kCell - 1, h, screenColor(n));
                    k++;
                }
            }
        }
        // limites de palettes de 16 entrees : trait fin tous les 16 pas
        p.setPen(QColor(0, 0, 0, 60));
        for (int r = 0; r < mEntries / kCols; r++)
            p.drawLine(0, r * kCell, width(), r * kCell);
    }

    void mouseMoveEvent(QMouseEvent *e) override
    {
        const int cx = (e->pos().x() - 1) / kCell, cy = (e->pos().y() - 1) / kCell;
        const int i = cy * kCols + cx;
        if (cx < 0 || cx >= kCols || cy < 0 || i < 0 || i >= mEntries) { QToolTip::hideText(); return; }
        const quint32 c = mRgb[i];
        QStringList users;
        const int u = (i < (int)mUse.size()) ? mUse[i] : 0;
        for (int n = 0; n < 4; n++) if (u & (1 << n)) users << QStringLiteral("NBG%1").arg(n);
        QToolTip::showText(e->globalPos(),
            QStringLiteral("CRAM[%1] (0x%2)  palette %3 entry %4\nRGB %5,%6,%7  #%8\nread by: %9")
                .arg(i).arg(i, 3, 16, QLatin1Char('0')).arg(i / 16).arg(i % 16)
                .arg((c >> 16) & 0xFF).arg((c >> 8) & 0xFF).arg(c & 0xFF)
                .arg(c, 6, 16, QLatin1Char('0'))
                .arg(users.isEmpty() ? QStringLiteral("no NBG (maybe sprites, RBG or unused)") : users.join(QStringLiteral(", "))),
            this);
    }

private:
    static const int kCols = 64;
    static const int kCell = 17;
    int mEntries;
    std::vector<unsigned char> mUse;
    std::vector<quint32> mRgb;
};

// ---------------------------------------------------------------------------
// Barres de charge avec pic et historique.
struct BarRow {
    QString label;
    QString detail;               // texte a droite de la valeur
    double value;                 // dernier pourcentage
    double peak;                  // maximum de l'historique
    std::vector<double> history;  // pourcentages, du plus ancien au plus recent
};

class UsageBars : public QWidget
{
public:
    explicit UsageBars(QWidget *parent) : QWidget(parent)
    {
        setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Fixed);
    }
    void setRows(const std::vector<BarRow> &r)
    {
        mRows = r;
        setFixedHeight((int)r.size() * kH + 6);
        update();
    }

protected:
    void paintEvent(QPaintEvent *) override
    {
        QPainter p(this);
        p.setRenderHint(QPainter::Antialiasing);
        p.fillRect(rect(), DbgStyle::canvas(this));
        const QColor text = palette().color(QPalette::WindowText);
        const QColor trackC = DbgStyle::track(this);
        const int labelW = 310, valueW = 220, histW = 160;
        const int barX = labelW + 4;
        int barW = width() - barX - valueW - histW - 12;
        if (barW < 80) barW = 80;
        for (size_t i = 0; i < mRows.size(); i++) {
            const BarRow &r = mRows[i];
            const int y = (int)i * kH + 3;
            p.setPen(text);
            p.drawText(2, y, labelW, kH - 4, Qt::AlignVCenter | Qt::AlignLeft, r.label);
            const QRectF track(barX, y + 3, barW, kH - 10);
            p.setPen(Qt::NoPen);
            p.setBrush(trackC);
            p.drawRoundedRect(track, 5, 5);
            const double v = std::max(0.0, std::min(100.0, r.value));
            if (v > 0.0) {
                p.setBrush(levelColor(r.value));
                p.drawRoundedRect(QRectF(track.left(), track.top(), std::max(6.0, track.width() * v / 100.0), track.height()), 5, 5);
            }
            const double pk = barX + barW * std::max(0.0, std::min(100.0, r.peak)) / 100.0;
            p.setPen(QPen(text, 2));
            p.drawLine(QPointF(pk, y + 1), QPointF(pk, y + kH - 6));
            p.setPen(text);
            p.drawText(barX + barW + 8, y, valueW, kH - 4, Qt::AlignVCenter | Qt::AlignLeft,
                       QStringLiteral("%1 %  (peak %2 %)").arg(r.value, 0, 'f', 1).arg(r.peak, 0, 'f', 1)
                       + (r.detail.isEmpty() ? QString() : QStringLiteral("  ") + r.detail));
            const int hx = barX + barW + valueW + 6;
            p.setPen(Qt::NoPen);
            p.setBrush(trackC);
            p.drawRoundedRect(QRectF(hx, y + 2, histW, kH - 8), 5, 5);
            if (r.history.size() > 1) {
                QPolygonF line;
                for (size_t k = 0; k < r.history.size(); k++) {
                    const double hv = std::max(0.0, std::min(100.0, r.history[k]));
                    line << QPointF(hx + 3 + (double)k * (histW - 7) / (double)(r.history.size() - 1),
                                    y + 3 + (kH - 11) * (1.0 - hv / 100.0));
                }
                p.setBrush(Qt::NoBrush);
                p.setPen(QPen(palette().color(QPalette::Highlight), 1.5));
                p.drawPolyline(line);
            }
        }
    }

private:
    static const int kH = 24;
    static QColor levelColor(double pc)
    {
        if (pc >= 85.0) return QColor(220, 60, 50);
        if (pc >= 60.0) return QColor(235, 170, 40);
        return QColor(70, 170, 90);
    }
    std::vector<BarRow> mRows;
};

QLabel *makeNote(const QString &t, QWidget *parent)
{
    QLabel *l = new QLabel(t, parent);
    l->setWordWrap(true);
    l->setTextFormat(Qt::RichText);
    l->setObjectName(QStringLiteral("metric"));
    return l;
}

// Union des intervalles [debut, fin) : octets couverts.
quint32 unionBytes(std::vector<std::pair<quint32, quint32> > iv)
{
    std::sort(iv.begin(), iv.end());
    quint32 used = 0, cursor = 0;
    for (size_t i = 0; i < iv.size(); i++) {
        if (iv[i].second > cursor) {
            used += iv[i].second - std::max(cursor, iv[i].first);
            cursor = iv[i].second;
        }
    }
    return used;
}

} // namespace

UIDebugMemUsage::UIDebugMemUsage(QWidget *parent)
    : QDialog(parent)
{
    setWindowTitle(QtYabause::translate("Memory & Bus Usage"));
    setStyleSheet(DbgStyle::sheet());
    resize(1180, 760);
    QVBoxLayout *lay = new QVBoxLayout(this);
    lay->setContentsMargins(16, 14, 16, 12);
    lay->setSpacing(10);

    QLabel *title = new QLabel(QtYabause::translate("Memory & Bus Usage"), this);
    title->setObjectName(QStringLiteral("title"));
    QLabel *sub = new QLabel(QtYabause::translate("Where the memory goes and how busy the buses are. Step through a frame to watch the activity build up."), this);
    sub->setObjectName(QStringLiteral("subtitle"));
    lay->addWidget(title);
    lay->addWidget(sub);

    mStepBar = new UIDebugStepBar(this);
    mStepBar->onMoved = [this]() { rebuild(); };
    lay->addWidget(mStepBar);
    mTabs = new QTabWidget(this);
    buildTabs();
    lay->addWidget(mTabs, 1);
    QPushButton *pbClose = new QPushButton(QtYabause::translate("Close"), this);
    pbClose->setObjectName(QStringLiteral("flat"));
    connect(pbClose, &QPushButton::clicked, this, &QDialog::accept);
    QHBoxLayout *bl = new QHBoxLayout();
    bl->addStretch(1);
    bl->addWidget(pbClose);
    lay->addLayout(bl);
}

// ---------------------------------------------------------------------------
void UIDebugMemUsage::buildTabs()
{
    buildVdp2Tabs(mTabs);
    mTabs->addTab(buildSoundRamTab(), QtYabause::translate("Sound RAM"));
    mTabs->addTab(buildSh2RamTab(), QtYabause::translate("SH-2 RAM"));
    mTabs->addTab(buildBusTab(), QtYabause::translate("Buses / DMA"));
}

// Apres un pas : on relit tout. L'onglet et les choix de la vue des RAM sont gardes.
void UIDebugMemUsage::rebuild()
{
    const int tab = mTabs->currentIndex();
    const int view = mViewCombo ? mViewCombo->currentIndex() : 0;
    const int src = mSrcCombo ? mSrcCombo->currentIndex() : 0;
    mTabs->setUpdatesEnabled(false);
    while (mTabs->count() > 0) {
        QWidget *w = mTabs->widget(0);
        mTabs->removeTab(0);
        delete w;
    }
    mRamPanels.clear();
    mViewCombo = nullptr;
    mSrcCombo = nullptr;
    mCountCb = nullptr;
    buildTabs();
    if (mViewCombo) mViewCombo->setCurrentIndex(view);
    if (mSrcCombo) mSrcCombo->setCurrentIndex(src);
    if (tab >= 0 && tab < mTabs->count()) mTabs->setCurrentIndex(tab);
    mTabs->setUpdatesEnabled(true);
}

// ---------------------------------------------------------------------------
void UIDebugMemUsage::buildVdp2Tabs(QTabWidget *tabs)
{
    std::vector<Vdp2VramBlock> blocks(4096);
    std::vector<unsigned char> cramUse(2048, 0);
    Vdp2VramInfo info;
    const int nb = Vdp2DebugGetVramMap(blocks.data(), (int)blocks.size(), &info, cramUse.data(), (int)cramUse.size());

    // ---- VRAM
    QWidget *w = new QWidget(this);
    QVBoxLayout *lay = new QVBoxLayout(w);
    const quint32 total = 0x80000, rowBytes = 0x8000, block = 0x1000;

    std::vector<unsigned char> heat(total / block, 0);
    quint32 sz = 0;
    const int nh = MemDebugBlockUsage(4, block, heat.data(), (int)heat.size(), &sz);
    heat.resize(nh > 0 ? nh : 0);

    static const char *typeNames[8] = { "pattern name plane", "character data (referenced cells)", "bitmap",
                                        "line scroll table", "vertical cell scroll table", "back screen table",
                                        "line color screen table", "rotation parameter table" };
    const QColor typeColors[8] = { QColor(70, 130, 230), QColor(80, 180, 90), QColor(235, 150, 50), QColor(150, 90, 200),
                                   QColor(210, 90, 190), QColor(110, 110, 110), QColor(50, 190, 190), QColor(210, 70, 60) };
    std::vector<Seg> segs;
    std::vector<std::pair<quint32, quint32> > iv;
    quint32 perType[8] = { 0, 0, 0, 0, 0, 0, 0, 0 };
    for (int i = 0; i < nb; i++) {
        const Vdp2VramBlock &b = blocks[i];
        if (b.type < 0 || b.type > 7) continue;
        Seg s;
        s.addr = b.addr;
        s.size = b.size;
        s.color = typeColors[b.type];
        QString who = (b.screen >= 0) ? QStringLiteral("NBG%1 ").arg(b.screen) : QString();
        s.tip = who + QString::fromLatin1(typeNames[b.type]) + QStringLiteral("  %1-%2  %3 bytes")
                    .arg(hex5(b.addr)).arg(hex5(b.addr + b.size - 1)).arg(b.size);
        if (b.type == VDP2_BLK_MAP)
            s.tip += QStringLiteral("  (%1x%2 characters)").arg(b.w).arg(b.h);
        else if (b.type == VDP2_BLK_BITMAP)
            s.tip += QStringLiteral("  (%1x%2 dots)").arg(b.w).arg(b.h);
        segs.push_back(s);
        iv.push_back(std::make_pair(b.addr, b.addr + b.size));
        perType[b.type] += b.size;
    }
    const quint32 used = unionBytes(iv);

    std::vector<Mark> marks;
    {
        Mark m;
        m.addr = 0x00000; m.label = info.splitA ? QStringLiteral("VRAM-A0") : QStringLiteral("VRAM-A"); marks.push_back(m);
        if (info.splitA) { m.addr = 0x20000; m.label = QStringLiteral("VRAM-A1"); marks.push_back(m); }
        m.addr = 0x40000; m.label = info.splitB ? QStringLiteral("VRAM-B0") : QStringLiteral("VRAM-B"); marks.push_back(m);
        if (info.splitB) { m.addr = 0x60000; m.label = QStringLiteral("VRAM-B1"); marks.push_back(m); }
    }

    UsageMap *map = new UsageMap(total, rowBytes, block, w);
    map->setHeat(heat);
    map->setSegs(segs);
    map->setMarks(marks);
    QString legend;
    for (int t = 0; t < 8; t++)
        legend += swatch(typeColors[t]) + QString::fromLatin1(typeNames[t]) + QStringLiteral(" &nbsp; ");
    legend += swatch(QColor(123, 147, 200)) + QStringLiteral("non-zero data. 1 row = 32 KB, thick lines = bank limits.");
    lay->addWidget(makeNote(legend, w));
    lay->addWidget(map);

    QStringList parts;
    for (int t = 0; t < 8; t++)
        if (perType[t]) parts << QStringLiteral("%1: %2").arg(QString::fromLatin1(typeNames[t])).arg(kb1(perType[t]));
    lay->addWidget(makeNote(
        QStringLiteral("<b>Referenced:</b> %1 of 512 KB (%2 %)  |  display %3x%4, CRAM mode %5, NBG decoded: %6<br>%7")
            .arg(kb1(used)).arg(100.0 * used / total, 0, 'f', 1).arg(info.hres).arg(info.lines).arg(info.cramMode)
            .arg(info.nbgOn ? QStringLiteral("NBG0-3 mask %1").arg(info.nbgOn) : QStringLiteral("none"))
            .arg(parts.join(QStringLiteral("  |  "))), w));
    {
        QStringList notes;
        if (info.note & 1) notes << QStringLiteral("RBG1 is active: it replaces NBG0-3 and is <b>not decoded</b>");
        if (info.note & 2) notes << QStringLiteral("RBG0/RBG1 maps, cells and coefficient tables are <b>not decoded</b> (only the rotation parameter table address is shown)");
        notes << QStringLiteral("VDP1 frame buffers and sprite data are not in VDP2 VRAM and are not shown here");
        lay->addWidget(makeNote(notes.join(QStringLiteral(". ")) +
            QStringLiteral(". Cells are the characters actually named by the pattern name tables, so unused parts of a large character set stay empty. "
                           "Vertical cell scroll table size is estimated from the display width."), w));
    }
    lay->addStretch(1);
    tabs->addTab(w, QtYabause::translate("VDP2 VRAM"));

    // ---- CRAM
    QWidget *cw = new QWidget(this);
    QVBoxLayout *cl = new QVBoxLayout(cw);
    int usedEntries = 0;
    int perScreen[4] = { 0, 0, 0, 0 };
    for (int i = 0; i < info.cramEntries && i < (int)cramUse.size(); i++) {
        if (cramUse[i]) usedEntries++;
        for (int n = 0; n < 4; n++) if (cramUse[i] & (1 << n)) perScreen[n]++;
    }
    QString cleg;
    for (int n = 0; n < 4; n++)
        cleg += swatch(CramView::screenColor(n)) + QStringLiteral("NBG%1 (%2 entries) &nbsp; ").arg(n).arg(perScreen[n]);
    cleg += QStringLiteral("faded = not read by any NBG. 1 row = 4 palettes of 16 entries.");
    cl->addWidget(makeNote(cleg, cw));
    CramView *cv = new CramView(info.cramEntries, cramUse, cw);
    cl->addWidget(cv);
    cl->addWidget(makeNote(
        QStringLiteral("<b>Color RAM:</b> %1 entries (%2), <b>read by NBG0-3:</b> %3 (%4 %)<br>"
                       "Entries are those reached by the cell and bitmap dots of NBG0-3 in 16, 256 and 2048 colors, offset by CRAOFA; dot 0 is skipped "
                       "when transparency is on. RBG0/RBG1, VDP1 sprites (CRAOFB), the line color screen and color-offset effects also read the CRAM and "
                       "are <b>not counted</b>, so a faded entry is not necessarily free.")
            .arg(info.cramEntries)
            .arg(info.cramMode == 0 ? QStringLiteral("RGB 5:5:5, mode 0") : (info.cramMode == 1 ? QStringLiteral("RGB 5:5:5, mode 1") : QStringLiteral("RGB 8:8:8")))
            .arg(usedEntries).arg(100.0 * usedEntries / std::max(1, info.cramEntries), 0, 'f', 1), cw));
    cl->addStretch(1);
    tabs->addTab(cw, QtYabause::translate("VDP2 CRAM"));
}

// ---------------------------------------------------------------------------
QWidget *UIDebugMemUsage::buildSoundRamTab()
{
    QWidget *w = new QWidget(this);
    QVBoxLayout *lay = new QVBoxLayout(w);
    const quint32 total = 0x80000, rowBytes = 0x8000, block = 0x1000;

    std::vector<unsigned char> heat(total / block, 0);
    quint32 sz = 0;
    const int nb = MemDebugBlockUsage(2, block, heat.data(), (int)heat.size(), &sz);
    heat.resize(nb > 0 ? nb : 0);
    int nonZeroBlocks = 0;
    double nonZeroSum = 0.0;
    for (size_t i = 0; i < heat.size(); i++) { if (heat[i]) nonZeroBlocks++; nonZeroSum += heat[i]; }

    std::vector<Seg> segs;
    struct Key { quint32 sa, size; int pcm8; };
    std::vector<Key> keys;
    int active = 0, configured = 0;
    for (int ch = 0; ch < 32; ch++) {
        quint32 sa = 0, ns = 0;
        int pcm8 = 0, lp = 0, keyed = 0;
        if (!ScspDebugGetSlotInfo(ch, &sa, &ns, &pcm8, &lp, &keyed)) continue;
        configured++;
        if (keyed) active++;
        quint32 size = ns * (pcm8 ? 1u : 2u);
        if (size == 0) size = 2;
        if (sa >= total) continue;
        if (sa + size > total) size = total - sa;
        const QString slotTip = QStringLiteral("slot %1%2").arg(ch).arg(keyed ? QStringLiteral(" (key on)") : QString());
        bool found = false;
        for (size_t k = 0; k < keys.size(); k++) {
            if (keys[k].sa == sa && keys[k].size == size && keys[k].pcm8 == pcm8) {
                segs[k].tip += QStringLiteral(", ") + slotTip;
                if (keyed) segs[k].color = pcm8 ? QColor(40, 170, 60) : QColor(235, 120, 40);
                found = true;
                break;
            }
        }
        if (found) continue;
        Key k = { sa, size, pcm8 };
        keys.push_back(k);
        Seg s;
        s.addr = sa;
        s.size = size;
        s.color = keyed ? (pcm8 ? QColor(40, 170, 60) : QColor(235, 120, 40))
                        : (pcm8 ? QColor(150, 210, 150) : QColor(240, 190, 140));
        s.tip = QStringLiteral("Sample %1-%2, %3 samples %4, loop mode %5: %6")
                    .arg(hex5(sa)).arg(hex5(sa + size - 1)).arg(ns)
                    .arg(pcm8 ? QStringLiteral("8-bit") : QStringLiteral("16-bit")).arg(lp).arg(slotTip);
        segs.push_back(s);
    }
    quint32 ringAddr = 0, ringSize = 0;
    const bool haveRing = ScspDebugGetDspRing(&ringAddr, &ringSize) != 0;
    if (haveRing) {
        Seg s;
        s.addr = ringAddr & (total - 1);
        s.size = std::min(ringSize, total - s.addr);
        s.color = QColor(150, 90, 200);
        s.tip = QStringLiteral("DSP ring buffer %1-%2 (RBP/RBL)").arg(hex5(s.addr)).arg(hex5(s.addr + s.size - 1));
        segs.push_back(s);
    }
    std::vector<std::pair<quint32, quint32> > iv;
    for (size_t i = 0; i < segs.size(); i++) iv.push_back(std::make_pair(segs[i].addr, segs[i].addr + segs[i].size));
    const quint32 used = unionBytes(iv);

    UsageMap *map = new UsageMap(total, rowBytes, block, w);
    map->setHeat(heat);
    map->setSegs(segs);
    lay->addWidget(makeNote(
        swatch(QColor(232, 120, 40)) + QStringLiteral("16-bit sample, key on &nbsp; ") +
        swatch(QColor(240, 190, 140)) + QStringLiteral("16-bit, idle &nbsp; ") +
        swatch(QColor(40, 170, 60)) + QStringLiteral("8-bit, key on &nbsp; ") +
        swatch(QColor(150, 210, 150)) + QStringLiteral("8-bit, idle &nbsp; ") +
        swatch(QColor(150, 90, 200)) + QStringLiteral("DSP ring buffer &nbsp; ") +
        swatch(QColor(123, 147, 200)) + QStringLiteral("non-zero data (68000 code, tables, anything written). 1 row = 32 KB."), w));
    lay->addWidget(map);
    lay->addWidget(makeNote(
        QStringLiteral("<b>Referenced by SCSP slots%1:</b> %2 of 512 KB (%3 %)  |  slots configured: %4, key on: %5<br>"
                       "<b>Non-zero data:</b> %6 of %7 4-KB blocks hold data (average fill %8 %)")
            .arg(haveRing ? QStringLiteral(" and DSP ring") : QString())
            .arg(kb1(used)).arg(100.0 * used / total, 0, 'f', 1).arg(configured).arg(active)
            .arg(nonZeroBlocks).arg((int)heat.size()).arg(heat.empty() ? 0.0 : nonZeroSum / heat.size(), 0, 'f', 1), w));
    lay->addWidget(makeNote(
        QStringLiteral("Slots are read from the SCSP registers (SA, LEA, PCM8B): the region is SA to SA + LEA samples, "
                       "so a loop shorter than the whole sample still shows the whole region. The 68000 program, "
                       "driver variables and anything the SH-2 wrote without a slot using it are only visible as non-zero data."), w));
    lay->addStretch(1);
    return w;
}

// ---------------------------------------------------------------------------
QWidget *UIDebugMemUsage::buildSh2RamTab()
{
    QWidget *w = new QWidget(this);
    QVBoxLayout *lay = new QVBoxLayout(w);

    // Commandes : vue, source, comptage.
    QHBoxLayout *ctl = new QHBoxLayout();
    ctl->addWidget(new QLabel(QtYabause::translate("View:"), w));
    mViewCombo = new QComboBox(w);
    mViewCombo->addItem(QtYabause::translate("Content (non-zero words)"));
    mViewCombo->addItem(QtYabause::translate("Reads"));
    mViewCombo->addItem(QtYabause::translate("Writes"));
    mViewCombo->addItem(QtYabause::translate("Reads + writes"));
    ctl->addWidget(mViewCombo);
    ctl->addWidget(new QLabel(QtYabause::translate("Source:"), w));
    mSrcCombo = new QComboBox(w);
    mSrcCombo->addItem(QtYabause::translate("All"));
    mSrcCombo->addItem(QtYabause::translate("Master SH-2"));
    mSrcCombo->addItem(QtYabause::translate("Slave SH-2"));
    mSrcCombo->addItem(QtYabause::translate("DMA / other"));
    ctl->addWidget(mSrcCombo);
    mCountCb = new QCheckBox(QtYabause::translate("Count accesses"), w);
    mCountCb->setChecked(MemDebugAccessEnabled() != 0);
    mCountCb->setToolTip(QtYabause::translate("Counters are off by default. Tick this, then let the game run or step with the bar above: they keep accumulating until reset."));
    ctl->addWidget(mCountCb);
    QPushButton *pbReset = new QPushButton(QtYabause::translate("Reset counters"), w);
    ctl->addWidget(pbReset);
    ctl->addStretch(1);
    lay->addLayout(ctl);
    connect(mViewCombo, static_cast<void (QComboBox::*)(int)>(&QComboBox::currentIndexChanged), this, [this](int) { refreshRamPanels(); });
    connect(mSrcCombo, static_cast<void (QComboBox::*)(int)>(&QComboBox::currentIndexChanged), this, [this](int) { refreshRamPanels(); });
    connect(mCountCb, &QCheckBox::toggled, this, [this](bool on) { MemDebugAccessEnable(on ? 1 : 0); });
    connect(pbReset, &QPushButton::clicked, this, [this]() { MemDebugAccessReset(); refreshRamPanels(); });

    lay->addWidget(makeNote(QStringLiteral(
        "Each cell is a 4-KB block, darker = more content or more accesses (logarithmic scale for accesses). Hover for details. "
        "Access counts only include accesses that reach the Work RAM handlers: reads served by the SH-2 cache and instruction fetches are not counted, "
        "and each access counts 1 whatever its size."), w));

    struct Target { int kind; const char *name; quint32 row; };
    const Target targets[3] = {
        { 0, "Work RAM-H (0x06000000, 1 MB)", 0x10000 },
        { 1, "Work RAM-L (0x00200000, 1 MB)", 0x10000 },
        { 3, "Expansion RAM cartridge", 0x40000 },
    };
    const quint32 block = 0x1000;
    mRamPanels.clear();
    for (int t = 0; t < 3; t++) {
        std::vector<unsigned char> probe(0x400000 / block, 0);
        quint32 total = 0;
        const int nb = MemDebugBlockUsage(targets[t].kind, block, probe.data(), (int)probe.size(), &total);
        if (nb <= 0 || total == 0) {
            lay->addWidget(makeNote(QStringLiteral("<b>%1</b>: not present").arg(QString::fromLatin1(targets[t].name)), w));
            continue;
        }
        QLabel *sum = makeNote(QString(), w);
        UsageMap *map = new UsageMap(total, targets[t].row, block, w);
        lay->addWidget(sum);
        lay->addWidget(map);
        RamPanel rp;
        rp.kind = targets[t].kind;
        rp.map = map;
        rp.summary = sum;
        mRamPanels.push_back(rp);
    }
    lay->addStretch(1);
    refreshRamPanels();
    return w;
}

void UIDebugMemUsage::refreshRamPanels()
{
    const int view = mViewCombo ? mViewCombo->currentIndex() : 0;     // 0 contenu, 1 lectures, 2 ecritures, 3 les deux
    const int src = mSrcCombo ? mSrcCombo->currentIndex() : 0;        // 0 tous, 1 maitre, 2 esclave, 3 DMA
    const quint32 block = 0x1000;
    static const char *names[3] = { "Work RAM-H", "Work RAM-L", "Expansion RAM" };
    static const char *srcNames[3] = { "master", "slave", "DMA" };

    for (size_t pi = 0; pi < mRamPanels.size(); pi++) {
        const RamPanel &rp = mRamPanels[pi];
        UsageMap *map = static_cast<UsageMap *>(rp.map);
        const QString name = QString::fromLatin1(names[rp.kind == 0 ? 0 : (rp.kind == 1 ? 1 : 2)]);
        std::vector<unsigned char> heat(0x400000 / block, 0);
        std::vector<QString> tips;
        quint32 total = 0;
        const int nb = MemDebugBlockUsage(rp.kind, block, heat.data(), (int)heat.size(), &total);
        heat.resize(nb > 0 ? nb : 0);

        if (view == 0 || rp.kind > 1) {
            int used = 0;
            double sumPc = 0.0;
            for (int i = 0; i < nb; i++) { if (heat[i]) used++; sumPc += heat[i]; }
            map->setHeatLabel(QStringLiteral("non-zero"));
            map->setHeat(heat);
            rp.summary->setText(QStringLiteral("<b>%1</b> (content): %2 of %3 blocks hold data (%4 %), average fill %5 %")
                                    .arg(name).arg(used).arg(nb).arg(100.0 * used / std::max(1, nb), 0, 'f', 1)
                                    .arg(sumPc / std::max(1, nb), 0, 'f', 1));
            continue;
        }

        // Compteurs d'acces : [src][rw][bloc]
        std::vector<quint32> buf(3 * 2 * 256, 0);
        MemDebugAccessGet(rp.kind, buf.data());
        std::vector<quint64> cnt(256, 0);
        quint64 maxCount = 0, totalCount = 0;
        int touched = 0;
        tips.assign(256, QString());
        for (int b = 0; b < 256; b++) {
            quint64 n = 0;
            QStringList rd, wr;
            for (int s = 0; s < 3; s++) {
                const quint32 r = buf[(s * 2 + 0) * 256 + b], wv = buf[(s * 2 + 1) * 256 + b];
                if (r) rd << QStringLiteral("%1 %2").arg(QString::fromLatin1(srcNames[s])).arg(r);
                if (wv) wr << QStringLiteral("%1 %2").arg(QString::fromLatin1(srcNames[s])).arg(wv);
                if (src != 0 && src != s + 1) continue;
                if (view == 1 || view == 3) n += r;
                if (view == 2 || view == 3) n += wv;
            }
            cnt[b] = n;
            if (n) { touched++; totalCount += n; if (n > maxCount) maxCount = n; }
            tips[b] = QStringLiteral("reads: %1 | writes: %2")
                          .arg(rd.isEmpty() ? QStringLiteral("-") : rd.join(QStringLiteral(", ")))
                          .arg(wr.isEmpty() ? QStringLiteral("-") : wr.join(QStringLiteral(", ")));
        }
        std::vector<unsigned char> h2((size_t)nb, 0);
        for (int b = 0; b < nb && b < 256; b++) {
            if (cnt[b] == 0 || maxCount == 0) continue;
            const int pc = (int)(100.0 * std::log(1.0 + (double)cnt[b]) / std::log(1.0 + (double)maxCount));
            h2[b] = (unsigned char)std::max(1, std::min(100, pc));
        }
        map->setHeatLabel(QStringLiteral("accesses (relative)"));
        map->setHeat(h2, tips);
        rp.summary->setText(QStringLiteral("<b>%1</b> (%2, %3): %4 of %5 blocks touched (%6 %), %7 accesses in total, busiest block %8%9")
                                .arg(name)
                                .arg(view == 1 ? QStringLiteral("reads") : (view == 2 ? QStringLiteral("writes") : QStringLiteral("reads + writes")))
                                .arg(src == 0 ? QStringLiteral("all sources") : QString::fromLatin1(srcNames[src - 1]))
                                .arg(touched).arg(nb).arg(100.0 * touched / std::max(1, nb), 0, 'f', 1)
                                .arg(totalCount).arg(maxCount)
                                .arg(MemDebugAccessEnabled() ? QString() : QStringLiteral("  <i>(counting is off: tick \"Count accesses\", run, then reopen)</i>")));
    }
}

// ---------------------------------------------------------------------------
QWidget *UIDebugMemUsage::buildBusTab()
{
    QWidget *w = new QWidget(this);
    QVBoxLayout *lay = new QVBoxLayout(w);

    std::vector<ScuBusFrame> hist(SCU_BUS_HISTORY);
    const int n = ScuDebugGetBusHistory(hist.data(), (int)hist.size());
    hist.resize(n > 0 ? n : 0);

    std::vector<BarRow> rows;
    if (!hist.empty()) {
        const auto add = [&](const QString &label, double (*get)(const ScuBusFrame &, int, int), int a, int b) {
            BarRow r;
            r.label = label;
            for (size_t i = 0; i < hist.size(); i++) r.history.push_back(get(hist[i], a, b));
            r.value = r.history.back();
            r.peak = *std::max_element(r.history.begin(), r.history.end());
            rows.push_back(r);
        };
        add(QStringLiteral("SCU DMA level 0 busy"),
            [](const ScuBusFrame &f, int, int) { return f.cycles ? 100.0 * f.dmaBusy[0] / f.cycles : 0.0; }, 0, 0);
        add(QStringLiteral("SCU DMA level 1 busy"),
            [](const ScuBusFrame &f, int, int) { return f.cycles ? 100.0 * f.dmaBusy[1] / f.cycles : 0.0; }, 0, 0);
        add(QStringLiteral("SCU DMA level 2 busy"),
            [](const ScuBusFrame &f, int, int) { return f.cycles ? 100.0 * f.dmaBusy[2] / f.cycles : 0.0; }, 0, 0);
        add(QStringLiteral("SH-2 stalled by SCU DMA (CPU bus held)"),
            [](const ScuBusFrame &f, int, int) { return f.cycles ? 100.0 * f.cpuBusHeld / f.cycles : 0.0; }, 0, 0);
        add(QStringLiteral("VDP1 blocked by SCU DMA"),
            [](const ScuBusFrame &f, int, int) { return f.cycles ? 100.0 * f.vdp1Held / f.cycles : 0.0; }, 0, 0);
        add(QStringLiteral("B-Bus load (upper bound: 16-bit bus, 2-cycle minimum access = 1 byte per cycle)"),
            [](const ScuBusFrame &f, int, int) { return f.cycles ? 100.0 * f.busBytes[2] / f.cycles : 0.0; }, 0, 0);
        add(QStringLiteral("SCU DSP running"),
            [](const ScuBusFrame &f, int, int) { return f.cycles ? 100.0 * f.dspCycles / f.cycles : 0.0; }, 0, 0);
        for (int cpu = 0; cpu < 2; cpu++) {
            for (int ch = 0; ch < 2; ch++) {
                add(QStringLiteral("%1 SH-2 DMAC channel %2 busy").arg(cpu ? QStringLiteral("Slave") : QStringLiteral("Master")).arg(ch),
                    [](const ScuBusFrame &f, int a, int b) { return f.cycles ? 100.0 * f.shDmaBusy[a][b] / f.cycles : 0.0; }, cpu, ch);
            }
        }
    }

    // Cycle patterns du VDP2 : part des 8 creneaux de chaque banque de VRAM.
    {
        int cyc[4][8];
        int splitA = 0, splitB = 0;
        Vdp2DebugGetCyclePatterns(cyc, &splitA, &splitB);
        // ST-058-R2 p.31-32 : 8 creneaux T0-T7 en mode normal, mais seulement
        // T0-T3 en haute resolution / moniteur special (T4-T7 ignores).
        const int nSlots = Vdp2DebugGetCycleSlots();
        static const char *bank[4] = { "VRAM-A0", "VRAM-A1", "VRAM-B0", "VRAM-B1" };
        for (int b = 0; b < 4; b++) {
            int disp = 0, cpu = 0;
            for (int t = 0; t < nSlots; t++) {
                if (cyc[b][t] == 0xE) cpu++;
                else if (cyc[b][t] != 0xF) disp++;
            }
            // Attente maximale d'un acces CPU : le VDP2 n'accepte l'acces CPU que dans
            // un creneau "CPU Read/Write" (ST-058-R2 p.35). On donne le plus grand
            // ecart circulaire entre deux creneaux CPU, en creneaux (pas en ns : le
            // manuel ne donne pas la duree d'un creneau).
            int worstGap = 0;
            if (cpu > 0) {
                int last = -1, firstCpu = -1;
                for (int t = 0; t < nSlots; t++) {
                    if (cyc[b][t] != 0xE) continue;
                    if (firstCpu < 0) firstCpu = t;
                    else if (t - last > worstGap) worstGap = t - last;
                    last = t;
                }
                const int wrap = nSlots - last + firstCpu;
                if (wrap > worstGap) worstGap = wrap;
            }
            BarRow r;
            r.label = QStringLiteral("VDP2 %1 cycle slots used by display").arg(QString::fromLatin1(bank[b]));
            r.value = 100.0 * disp / nSlots;
            r.peak = r.value;
            r.detail = QStringLiteral("%1/%2 display, %3/%2 CPU").arg(disp).arg(nSlots).arg(cpu);
            if (cpu > 0)
                r.detail += QStringLiteral(" (a CPU access waits up to %1 slots for its turn)").arg(worstGap);
            else
                r.detail += QStringLiteral(" (no CPU slot: CPU accesses are not served during display)");
            if ((b == 1 && !splitA) || (b == 3 && !splitB))
                r.detail += QStringLiteral(" (bank not split)");
            rows.push_back(r);
        }
    }

    UsageBars *bars = new UsageBars(w);
    bars->setRows(rows);
    lay->addWidget(bars);

    if (hist.empty()) {
        lay->addWidget(makeNote(QStringLiteral("No frame recorded yet for the DMA bars (run the emulation for a few frames first)."), w));
    } else {
        const ScuBusFrame &last = hist.back();
        QStringList vol;
        vol << QStringLiteral("CPU bus (Work RAM): %1").arg(kb1(last.busBytes[0]))
            << QStringLiteral("A-Bus: %1").arg(kb1(last.busBytes[1]))
            << QStringLiteral("B-Bus: %1").arg(kb1(last.busBytes[2]));
        QStringList dmab;
        for (int i = 0; i < 3; i++) dmab << QStringLiteral("level %1: %2").arg(i).arg(kb1(last.dmaBytes[i]));
        lay->addWidget(makeNote(QStringLiteral("<b>Last frame</b> (%1 SH-2 cycles; %2 frames recorded).<br>"
                                               "SCU DMA bytes read + written per bus: %3<br>SCU DMA bytes moved: %4<br>"
                                               "SH-2 DMAC bytes: master ch0 %5, ch1 %6; slave ch0 %7, ch1 %8")
                                    .arg(last.cycles).arg((int)hist.size()).arg(vol.join(QStringLiteral("  |  ")))
                                    .arg(dmab.join(QStringLiteral("  |  ")))
                                    .arg(kb1(last.shDmaBytes[0][0])).arg(kb1(last.shDmaBytes[0][1]))
                                    .arg(kb1(last.shDmaBytes[1][0])).arg(kb1(last.shDmaBytes[1][1])), w));
    }
    {
        // Image en cours : ce que le pas de la barre vient de produire.
        ScuBusFrame cur;
        ScuDebugGetBusCurrent(&cur);
        const auto pct = [&cur](u32 v) {
            return cur.cycles ? QStringLiteral("%1 %").arg(100.0 * v / cur.cycles, 0, 'f', 1) : QStringLiteral("-");
        };
        lay->addWidget(makeNote(
            QStringLiteral("<b>Current frame so far</b> (since the last VBlank-IN: %1 SH-2 cycles; move with the step bar above).<br>"
                           "SCU DMA busy L0/L1/L2: %2 / %3 / %4 | SH-2 stalled by DMA: %5 | VDP1 blocked: %6 | DSP: %7<br>"
                           "SCU DMA bytes L0/L1/L2: %8 / %9 / %10 | bus bytes CPU/A/B: %11 / %12 / %13<br>"
                           "SH-2 DMAC bytes: master ch0 %14, ch1 %15; slave ch0 %16, ch1 %17")
                .arg(cur.cycles).arg(pct(cur.dmaBusy[0])).arg(pct(cur.dmaBusy[1])).arg(pct(cur.dmaBusy[2]))
                .arg(pct(cur.cpuBusHeld)).arg(pct(cur.vdp1Held)).arg(pct(cur.dspCycles))
                .arg(kb1(cur.dmaBytes[0])).arg(kb1(cur.dmaBytes[1])).arg(kb1(cur.dmaBytes[2]))
                .arg(kb1(cur.busBytes[0])).arg(kb1(cur.busBytes[1])).arg(kb1(cur.busBytes[2]))
                .arg(kb1(cur.shDmaBytes[0][0])).arg(kb1(cur.shDmaBytes[0][1]))
                .arg(kb1(cur.shDmaBytes[1][0])).arg(kb1(cur.shDmaBytes[1][1])), w));
    }
    lay->addWidget(makeNote(
        QStringLiteral("Bar = last recorded frame, black tick = peak of the recorded frames, curve = history (oldest to newest, 0-100 %). "
                       "Green below 60 %, orange from 60 %, red from 85 %.<br>"
                       "DMA bars measure <b>Kronos's model</b>, not the hardware: busy time is the time a transfer consumed from its "
                       "budget (SCU DMA) or units x per-unit cost (SH-2 DMAC), over the SH-2 cycles of the frame. A DMA that spans several frames "
                       "shows full load on each. The B-Bus line assumes 1 byte per cycle (a 16-bit write costs 2 cycles in the SCU DMA code); no A-Bus or "
                       "CPU-bus capacity figure is documented, so those buses are given as volumes only.<br>"
                       "VDP2 bars come from the cycle pattern registers (CYCA0-CYCB1): of the 8 access slots of a bank, the share that fetches pattern names, "
                       "characters or vertical scroll for the display (codes other than 0xE CPU and 0xF none), with the CPU slots counted apart. It is the "
                       "configured allocation, not a measure of actual accesses, and has no history."), w));
    lay->addStretch(1);
    return w;
}
