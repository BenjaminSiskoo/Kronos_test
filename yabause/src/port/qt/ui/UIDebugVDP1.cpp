/* Copyright 2012 Theo Berkau <cwx@cyberwarriorx.com>

    This file is part of Yabause.

    Yabause is free software; you can redistribute it and/or modify
    it under the terms of the GNU General Public License as published by
    the Free Software Foundation; either version 2 of the License, or
    (at your option) any later version.
*/
#include "UIDebugVDP1.h"
#include "UIDebugGfxEditor.h"
#include "UIDebugMemUsage.h"
#include "UIDebugStepBar.h"
#include "UIDebugStyle.h"
#include "UIEditsExport.h"
#include "CommonDialogs.h"

#include <QImageWriter>
#include <QMessageBox>
#include <QScrollBar>
#include <QGraphicsPixmapItem>
#include <QTreeWidgetItem>
#include <QHeaderView>
#include <QStyle>
#include <QPlainTextEdit>
#include <QTextDocument>
#include <QFile>
#include <QTextStream>
#include <QDateTime>
#include <QApplication>
#include <QWheelEvent>
#include <QMouseEvent>
#include <QColor>
#include <QPainter>
#include <QPixmap>
#include <QPen>
#include <QResizeEvent>
#include <QSignalBlocker>
#include <QGraphicsRectItem>
#include <QGraphicsPathItem>
#include <QGraphicsPolygonItem>
#include <QGraphicsSimpleTextItem>
#include <QCheckBox>
#include <QComboBox>
#include <QPushButton>
#include <QProgressBar>
#include <QFileDialog>
#include <QPainterPath>
#include <QImage>
#include <QHBoxLayout>
#include <QPolygonF>
#include <QGraphicsView>
#include <QVBoxLayout>
#include <QLabel>
#include <QFont>
#include <QStringList>
#include <QPaintEvent>
#include <QPainterPath>
#include <QPalette>
#include <QFontMetrics>
#include <QToolTip>
#include <QShortcut>
#include <QClipboard>
#include <QHelpEvent>
#include <sstream>
#include <iomanip>
#include <cstring>
#include <cmath>
#include <algorithm>

// VDP1 system headers
extern "C" {
#include "vdp1.h"
#include "vdpedit.h"
}

namespace {

// Colonnes de twCommandList (UIDebugVDP1.ui).
const int kColJump = 0;
const int kColCmd  = 1;

struct Vdp1CommandsCount
{
    size_t distortedSprites = 0;
    size_t polygons = 0;
    size_t polylines = 0;
    size_t normalSprites = 0;
    size_t scaledSprites = 0;
    size_t lines = 0;
};

// Prend le type déjà lu plutôt qu'un rang : Vdp1DebugGetCommandType(rang)
// reparcourait toute la table depuis l'adresse 0 à chaque appel.
void Vdp1CountCommandType(Vdp1CommandType commandType, Vdp1CommandsCount& cmdCount)
{
    switch (commandType) {
    case VDPCT_DISTORTED_SPRITE:
    case VDPCT_DISTORTED_SPRITEN:
        cmdCount.distortedSprites++;
        break;
    case VDPCT_NORMAL_SPRITE:
        cmdCount.normalSprites++;
        break;
    case VDPCT_SCALED_SPRITE:
        cmdCount.scaledSprites++;
        break;
    case VDPCT_POLYGON:
        cmdCount.polygons++;
        break;
    case VDPCT_POLYLINE:
    case VDPCT_POLYLINEN:
        cmdCount.polylines++;
        break;
    case VDPCT_LINE:
        cmdCount.lines++;
        break;
    default: break;
    }
}

// Calcul couleur des commandes de tracé, lu dans CMDPMOD (+04h) :
//   bit 15    = MON  (MSB On : seul le bit 15 du pixel du frame buffer est écrit)
//   bit 8     = Mesh
//   bits 2-0  = CCB  0 Replace, 1 Shadow, 2 Half-luminance, 3 Half-transparency,
//                    4 Gouraud, 5 interdit, 6 Gouraud + Half-luminance,
//                    7 Gouraud + Half-transparency
// (même codage que Vdp1DebugCommandAtAddr dans vdp1.c).
struct Vdp1ColorCalcCount
{
    size_t ccb[8] = { 0, 0, 0, 0, 0, 0, 0, 0 };
    size_t msbOn = 0;
    size_t mesh = 0;
};

bool isVdp1DrawCommand(Vdp1CommandType type)
{
    switch (type) {
    case VDPCT_NORMAL_SPRITE:
    case VDPCT_SCALED_SPRITE:
    case VDPCT_DISTORTED_SPRITE:
    case VDPCT_DISTORTED_SPRITEN:
    case VDPCT_POLYGON:
    case VDPCT_POLYLINE:
    case VDPCT_POLYLINEN:
    case VDPCT_LINE:
        return true;
    default:
        return false;
    }
}

const char *const kCcbTag[8]  = { "", "SH", "HL", "HT", "G", "CC5!", "G+HL", "G+HT" };
const char *const kCcbName[8] = { "Replace", "Shadow", "Half-luminance", "Half-transparency",
                                  "Gouraud", "Setting prohibited (5)",
                                  "Gouraud + Half-luminance", "Gouraud + Half-transparency" };

// Teinte de fond par mode : alpha faible pour rester lisible en thème clair
// comme en thème sombre ; la couleur du texte reste celle du type.
QColor ccbBackground(int ccb)
{
    switch (ccb) {
    case 1:  return QColor(128, 128, 128, 70); // Shadow
    case 2:  return QColor(255, 190,   0, 70); // Half-luminance
    case 3:  return QColor(160,  80, 255, 70); // Half-transparency
    case 4:  return QColor(  0, 180, 255, 60); // Gouraud
    case 5:  return QColor(255,   0,   0, 80); // interdit
    case 6:  return QColor(140, 220,   0, 70); // Gouraud + HL
    case 7:  return QColor(255,  80, 170, 70); // Gouraud + HT
    default: return QColor();                  // Replace : pas de teinte
    }
}

// Étiquette ajoutée au nom de la commande, ex. "[G+HT, MSB]". Vide si rien
// d'autre que Replace sans MSB On ni Mesh.
QString colorCalcTag(u16 pmod)
{
    QStringList parts;
    const int ccb = pmod & 0x7;
    if (ccb != 0) parts << QString::fromLatin1(kCcbTag[ccb]);
    if (pmod & 0x8000) parts << QStringLiteral("MSB");
    if (pmod & 0x0100) parts << QStringLiteral("Mesh");
    return parts.isEmpty() ? QString() : QStringLiteral("[") + parts.join(QStringLiteral(", ")) + QStringLiteral("]");
}

std::string buildColorCalcLabel(const Vdp1ColorCalcCount &cc)
{
    bool previous = false;
    std::stringstream out;
    auto addStat = [&](const char *label, size_t count) {
        if (count > 0) {
            if (previous) out << ", ";
            out << label << ": " << count;
            previous = true;
        }
    };
    // Toujours affiché, Replace compris : une liste entièrement en Replace
    // donnait un résumé vide, impossible à distinguer d'une absence de
    // relevé (aucune commande de tracé lue).
    size_t drawCmds = 0;
    for (int i = 0; i < 8; i++) drawCmds += cc.ccb[i];
    if (drawCmds == 0) return "Color calc: no draw command";
    addStat("Replace", cc.ccb[0]);
    addStat("HL", cc.ccb[2]);
    addStat("HT", cc.ccb[3]);
    addStat("Gouraud", cc.ccb[4]);
    addStat("G+HL", cc.ccb[6]);
    addStat("G+HT", cc.ccb[7]);
    addStat("Shadow", cc.ccb[1]);
    addStat("Prohibited CC", cc.ccb[5]);
    addStat("MSB On", cc.msbOn);
    addStat("Mesh", cc.mesh);
    return "Color calc: " + out.str();
}

std::string buildInfoLabel(Vdp1CommandsCount& cmdCount)
{
    bool previous = false;
    std::stringstream infoLabel;

    auto addStat = [&](const char* label, size_t count) {
        if (count > 0) {
            if (previous) infoLabel << ", ";
            infoLabel << label << ": " << count;
            previous = true;
        }
    };

    addStat("Distorted", cmdCount.distortedSprites);
    addStat("Polygons", cmdCount.polygons);
    addStat("PolyLines", cmdCount.polylines);
    addStat("Normal", cmdCount.normalSprites);
    addStat("Scaled", cmdCount.scaledSprites);
    addStat("Lines", cmdCount.lines);

    return infoLabel.str();
}

// Charge VDP1 d'une période (vdp1.c, Vdp1DebugGetCycleStats) : cycles des
// commandes + cycles volés par le CPU, rapportés à la capacité théorique
// (cycles/ligne x lignes). Deux chiffres :
//  - modèle de l'émulateur : celui qui règle réellement le tracé de Kronos ;
//  - estimation : modèle détaillé de Mednafen (lignes, relecture du frame
//    buffer, antialiasing, pixels hors zone), observationnel uniquement.
double vdp1LoadPercent(const Vdp1CycleStats &st)
{
    if (st.budgetCycles == 0) return 0.0;
    return 100.0 * (double)(st.cmdCycles + st.cpuCycles) / (double)st.budgetCycles;
}

double vdp1EstLoadPercent(const Vdp1CycleStats &st)
{
    if (st.budgetCycles == 0) return 0.0;
    return 100.0 * (double)(st.estCycles + st.cpuCycles) / (double)st.budgetCycles;
}

// Ventilation de l'estimation : ou passent les cycles. Le reste (pixels
// x cycles par pixel) se decompose en pixels de base et surcout de relecture
// du frame buffer (ST-013-R3 p.95 : ombre et demi-transparence = 6 fois plus
// long). Chaque part est donnee en % de estCycles.
struct Vdp1Share { const char *label; u64 cycles; };

static int vdp1EstShares(const Vdp1CycleStats &st, Vdp1Share out[6])
{
    const u64 rmwExtra = st.estRmwPixels * 5;                 // 6 cycles au lieu de 1
    const u64 known = st.estSetupCycles + st.estTableCycles + st.estAdjustCycles
                    + st.estTableReadCycles + rmwExtra;
    const u64 pixelsBase = (st.estCycles > known) ? (st.estCycles - known) : st.estPixels;
    int n = 0;
    out[n++] = { "pixels (1 cycle each)", pixelsBase };
    out[n++] = { "frame buffer read (+5 per pixel)", rmwExtra };
    out[n++] = { "line setup (8, +4 pre-clipping)", st.estSetupCycles };
    out[n++] = { "pixel overhead (+19 % at 16 bpp)", st.estAdjustCycles };
    out[n++] = { "Gouraud / color tables", st.estTableCycles };
    out[n++] = { "command table reads (16 each)", st.estTableReadCycles };
    return n;
}

static QString vdp1EstDominantText(const Vdp1CycleStats &st)
{
    if (st.estCycles == 0) return QString();
    Vdp1Share sh[6];
    const int n = vdp1EstShares(st, sh);
    // Les trois parts les plus fortes (>= 5 %), de la plus grande a la plus petite.
    int order[6] = { 0, 1, 2, 3, 4, 5 };
    for (int i = 0; i < n; i++)
        for (int j = i + 1; j < n; j++)
            if (sh[order[j]].cycles > sh[order[i]].cycles) std::swap(order[i], order[j]);
    QStringList parts;
    for (int k = 0; k < 3 && k < n; k++) {
        const double pct = 100.0 * (double)sh[order[k]].cycles / (double)st.estCycles;
        if (pct < 5.0) break;
        parts << QStringLiteral("%1 %2 %").arg(QString::fromLatin1(sh[order[k]].label).section(QLatin1Char('('), 0, 0).trimmed())
                     .arg(pct, 0, 'f', 0);
    }
    if (parts.isEmpty()) return QString();
    return QStringLiteral("Where the estimate goes: ") + parts.join(QStringLiteral(", "));
}

void appendCycleBreakdown(std::stringstream &s, const Vdp1CycleStats &st)
{
    if (st.estCycles == 0) return;
    Vdp1Share sh[6];
    const int n = vdp1EstShares(st, sh);
    s << std::fixed << std::setprecision(1);
    s << "    where the estimate goes:\n";
    for (int i = 0; i < n; i++)
        s << "      " << std::left << std::setw(36) << sh[i].label << std::right << std::setw(12) << sh[i].cycles
          << "  " << std::setw(5) << (100.0 * (double)sh[i].cycles / (double)st.estCycles) << " %\n";
    s.unsetf(std::ios::floatfield);
}

void appendEraseInfo(std::stringstream &s)
{
    Vdp1EraseInfo e;
    Vdp1DebugGetEraseInfo(&e);
    s << "  Erase/write (ST-013-R3 p.49, Tables 4.4 / 4.5): " << e.areaWidth << " x " << e.areaHeight
      << " px, " << (e.is8bpp ? "8" : "16") << " bpp" << (e.doubleInterlace ? ", double interlace" : "") << "\n";
    s << "    cost " << e.cycles << " cyc; V-blank capacity " << e.capacityCycles << " cyc ("
      << e.usablePerLine << " per raster x " << e.linesAvailable << " raster(s))";
    if (e.capacityCycles) {
        s << std::fixed << std::setprecision(0) << "  ->  "
          << (100.0 * (double)e.cycles / (double)e.capacityCycles) << " %";
        s.unsetf(std::ios::floatfield);
    }
    s << "\n    needs " << e.linesNeeded << " raster(s) of " << e.linesAvailable
      << (e.vblankErase ? "   (V-blank erase ON)" : "   (V-blank erase off: erase runs with the display)")
      << (e.vblankErase && e.linesNeeded > e.linesAvailable ? "   DOES NOT FIT" : "") << "\n";
    if (e.lastOverrun)
        s << "    last V-blank erase overran by " << e.lastOverrunLines << " raster(s)\n";
}

void appendCyclePeriod(std::stringstream &s, const char *title, const Vdp1CycleStats &st, bool isFrame)
{
    s << "  " << title << ": ";
    if (st.budgetCycles == 0) {
        s << "n/a (no complete period yet)\n";
        return;
    }
    s << st.fields << (st.fields > 1 ? " fields, " : " field, ")
      << st.lines << " lines x " << st.cyclesPerLine << " cyc\n";
    s << "    budget         = " << st.budgetCycles << " cyc\n";
    s << std::fixed << std::setprecision(1);
    s << "    estimate       = " << st.estCycles << " (commands) + " << st.cpuCycles
      << " (CPU stolen)  ->  " << vdp1EstLoadPercent(st) << " %\n";
    s << "      " << st.estLines << " lines, " << st.estPixels << " pixels";
    if (st.estPixels)
        s << ", " << st.estRmwPixels << " with frame buffer read ("
          << (100.0 * (double)st.estRmwPixels / (double)st.estPixels) << " %)";
    s << "\n";
    if (st.estPixels)
        s << "      " << st.estOffPixels << " line pixels walked outside the clip area ("
          << (100.0 * (double)st.estOffPixels / (double)st.estPixels) << " % of pixels)\n";
    appendCycleBreakdown(s, st);
    s << std::fixed << std::setprecision(1);
    s << "    emulator model = " << st.cmdCycles << " (commands) + " << st.cpuCycles
      << " (CPU stolen)  ->  " << vdp1LoadPercent(st) << " %\n";
    s.unsetf(std::ios::floatfield);
    s << "    commands: " << st.commands << " executed, " << st.skipped << " skipped"
      << "   lists: " << st.lists << " started, " << st.listsEnded << " ended, "
      << st.listsAborted << " aborted\n";
    if (st.blockedLines)
        s << "    blocked lines (DMA concurrency, no budget granted): " << st.blockedLines << "\n";
    if (isFrame)
        s << "    list still drawing at frame change: "
          << (st.runningAtSwap ? "YES (overrun)" : "no") << "\n";
}

// QFontMetrics::horizontalAdvance n'existe qu'à partir de Qt 5.11.
int textWidth(const QFontMetrics &fm, const QString &t)
{
#if QT_VERSION >= QT_VERSION_CHECK(5, 11, 0)
    return fm.horizontalAdvance(t);
#else
    return fm.width(t);
#endif
}

QString groupedNumber(qulonglong v)
{
    // 1234567 -> "1 234 567" : lisible dans la liste sans dépendre de la locale.
    QString d = QString::number(v);
    for (int i = d.size() - 3; i > 0; i -= 3) d.insert(i, QChar(' '));
    return d;
}

// Graphe de charge image par image (Vdp1DebugGetLoadHistory) : barres =
// estimation, ligne = modèle de l'émulateur, repère rouge = liste encore en
// cours au changement de frame buffer. Échelle 0-100 %, étendue si une image
// dépasse 100 %. Pas de Q_OBJECT : aucun signal ni slot, donc pas de moc.
class Vdp1LoadGraph : public QWidget
{
public:
    explicit Vdp1LoadGraph(QWidget *parent) : QWidget(parent)
    {
        setMinimumSize(220, 96);
        setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Preferred);
        setMouseTracking(true);
    }

    void refresh()
    {
        mKronos.assign(VDP1_CYCLE_HISTORY, 0);
        mEst.assign(VDP1_CYCLE_HISTORY, 0);
        mOverrun.assign(VDP1_CYCLE_HISTORY, 0);
        const int n = Vdp1DebugGetLoadHistory(mKronos.data(), mEst.data(), mOverrun.data(), VDP1_CYCLE_HISTORY);
        mKronos.resize(n);
        mEst.resize(n);
        mOverrun.resize(n);
        update();
    }

    QSize sizeHint() const override { return QSize(420, 110); }

protected:
    QRect plotRect() const
    {
        const QFontMetrics fm(font());
        const int left = textWidth(fm, QStringLiteral("100%")) + 6;
        // Marge basse d'une demi-ligne : l'étiquette "0%" est centrée sur l'axe.
        return QRect(left, fm.height() + 4, width() - left - 4, height() - fm.height() - 8 - fm.height() / 2);
    }

    int scaleMax() const
    {
        int top = 1000;
        for (size_t i = 0; i < mEst.size(); i++) top = std::max(top, std::max(mEst[i], mKronos[i]));
        return ((top + 249) / 250) * 250;   // pas de 25 %
    }

    int frameAt(int x) const
    {
        const QRect pr = plotRect();
        if (mEst.empty() || x < pr.left() || x > pr.right()) return -1;
        const double slot = (double)pr.width() / VDP1_CYCLE_HISTORY;
        // Les images les plus récentes sont à droite.
        const int fromRight = (int)((pr.right() - x) / slot);
        const int idx = (int)mEst.size() - 1 - fromRight;
        return (idx >= 0 && idx < (int)mEst.size()) ? idx : -1;
    }

    bool event(QEvent *e) override
    {
        if (e->type() == QEvent::ToolTip) {
            QHelpEvent *he = static_cast<QHelpEvent *>(e);
            const int i = frameAt(he->pos().x());
            if (i >= 0) {
                const int age = (int)mEst.size() - 1 - i;
                QToolTip::showText(he->globalPos(),
                    QStringLiteral("Frame -%1\nEstimate: %2.%3 %\nEmulator model: %4.%5 %%6")
                        .arg(age)
                        .arg(mEst[i] / 10).arg(mEst[i] % 10)
                        .arg(mKronos[i] / 10).arg(mKronos[i] % 10)
                        .arg(mOverrun[i] ? QStringLiteral("\nList still drawing at frame change") : QString()),
                    this);
            } else {
                QToolTip::hideText();
            }
            return true;
        }
        return QWidget::event(e);
    }

    void paintEvent(QPaintEvent *) override
    {
        QPainter p(this);
        p.setRenderHint(QPainter::Antialiasing, false);
        const QPalette pal = palette();
        const QColor text = pal.color(QPalette::WindowText);
        QColor grid = text; grid.setAlpha(50);
        const QColor estColor(230, 140, 30);
        const QColor kronosColor(60, 130, 230);
        const QRect pr = plotRect();
        const QFontMetrics fm(font());

        p.fillRect(pr, pal.color(QPalette::Base));
        const int top = scaleMax();
        auto yOf = [&](int permille) {
            return pr.bottom() - (int)((double)permille * pr.height() / top);
        };

        // Grille tous les 25 %, étiquettes 0/50/100... à gauche.
        for (int v = 0; v <= top; v += 250) {
            const int y = yOf(v);
            p.setPen(v == 1000 ? QPen(text, 1, Qt::DashLine) : QPen(grid));
            p.drawLine(pr.left(), y, pr.right(), y);
            if (v % 500 == 0) {
                p.setPen(text);
                const QString lab = QString::number(v / 10) + QLatin1Char('%');
                p.drawText(QRect(0, y - fm.height() / 2, pr.left() - 4, fm.height()),
                           Qt::AlignRight | Qt::AlignVCenter, lab);
            }
        }

        const int n = (int)mEst.size();
        const double slot = (double)pr.width() / VDP1_CYCLE_HISTORY;
        auto xOf = [&](int i) { return pr.right() - (n - 1 - i + 1) * slot; };

        // Barres : estimation.
        for (int i = 0; i < n; i++) {
            const double x0 = xOf(i);
            const int y = yOf(std::min(mEst[i], top));
            const QRectF bar(x0 + 0.5, y, std::max(1.0, slot - 1.0), pr.bottom() - y + 1);
            p.fillRect(bar, mEst[i] > 1000 ? QColor(220, 50, 50) : estColor);
            if (mOverrun[i])
                p.fillRect(QRectF(x0 + 0.5, pr.top(), std::max(1.0, slot - 1.0), 3), QColor(220, 0, 0));
        }

        // Ligne : modèle de l'émulateur.
        if (n > 0) {
            QPainterPath path;
            for (int i = 0; i < n; i++) {
                const QPointF pt(xOf(i) + slot / 2, yOf(std::min(mKronos[i], top)));
                if (i == 0) path.moveTo(pt); else path.lineTo(pt);
            }
            p.setRenderHint(QPainter::Antialiasing, true);
            p.setPen(QPen(kronosColor, 1.5));
            p.drawPath(path);
            p.setRenderHint(QPainter::Antialiasing, false);
        }

        // Légende sur la ligne du haut.
        int lx = pr.left();
        const int ly = 1;
        auto legend = [&](const QColor &c, const QString &t) {
            p.fillRect(lx, ly + fm.height() / 2 - 4, 10, 8, c);
            lx += 13;
            p.setPen(text);
            p.drawText(lx, ly + fm.ascent(), t);
            lx += textWidth(fm, t) + 12;
        };
        if (n > 0) {
            legend(estColor, QStringLiteral("Estimate %1.%2 %").arg(mEst[n - 1] / 10).arg(mEst[n - 1] % 10));
            legend(kronosColor, QStringLiteral("Emulator model %1.%2 %").arg(mKronos[n - 1] / 10).arg(mKronos[n - 1] % 10));
            legend(QColor(220, 0, 0), QStringLiteral("Overrun"));
        } else {
            p.setPen(text);
            p.drawText(pr, Qt::AlignCenter, QStringLiteral("No frame recorded yet"));
        }
        p.setPen(QPen(grid));
        p.drawRect(pr.adjusted(0, 0, -1, -1));
    }

private:
    std::vector<int> mKronos, mEst;
    std::vector<u8> mOverrun;
};

} // anonymous namespace

void UIDebugVDP1::updateVdp1Registers()
{
    if (!Vdp1Regs) {
        pteVdp1Regs->setPlainText(QtYabause::translate("VDP1 not initialised."));
        return;
    }

    std::stringstream s;
    s << std::hex << std::uppercase << std::setfill('0');

    // TVMR — RE-VÉRIFIÉ contre VDP1 Manual §4.1 p.36-37 : bit0=profondeur
    // couleur (0=16bpp,1=8bpp), bit1=rotation (0=off,1=on), bit2=HDTV
    // (0=NTSC/PAL,1=HDTV/31KC), bit3=VBE. Le "DIE" affiché précédemment
    // (lu au bit 4 de TVMR) N'EXISTE PAS dans TVMR — DIE est en réalité le
    // bit 3 de FBCR (voir plus bas). Bug corrigé.
    u16 tvmr = Vdp1Regs->TVMR;
    int tvm_bpp8 = tvmr & 0x1;           // bit0 : 0=16bpp, 1=8bpp
    int tvm_rotate = (tvmr >> 1) & 0x1;  // bit1 : rotation
    int tvm_hdtv = (tvmr >> 2) & 0x1;    // bit2 : HDTV/31KC
    s << "TVMR    = 0x" << std::setw(4) << tvmr << "\n";
    s << "  TVM=" << (tvmr & 0x7) << " (" << (tvm_bpp8 ? "8bpp" : "16bpp")
      << (tvm_rotate ? " rotation" : "") << (tvm_hdtv ? " HDTV/31KC" : " NTSC/PAL")
      << ")  VBE:" << ((tvmr >> 3) & 1) << "\n";

    // FBCR : le mode réel (érasure/bascule manuelle vs auto) dépend de
    // VBE (TVMR bit 3) + FCM (FBCR bit 1) + FCT (FBCR bit 0) combinés, pas
    // du seul bit 0 de FBCR — table exacte reprise de decodeFBCRMode()
    // (vdp1.c, VDP1 Manual §4.2 Table 4.3 p.41-42) :
    //   VBE=1                -> (VBlankErase, ManualChange)
    //   VBE=0, FCM=0         -> (OneCycleErase, OneCycleChange)
    //   VBE=0, FCM=1, FCT=0  -> ManualErase
    //   VBE=0, FCM=1, FCT=1  -> ManualChange
    u16 fbcr = Vdp1Regs->FBCR;
    int fbcr_vbe = (tvmr >> 3) & 0x1;
    int fbcr_fcm = (fbcr >> 1) & 0x1;
    int fbcr_fct =  fbcr       & 0x1;
    // EOS (bit4) / DIE (bit3) / DIL (bit2) — RE-VÉRIFIÉS §4.2 p.43, absents
    // de l'affichage jusqu'ici.
    int fbcr_eos = (fbcr >> 4) & 0x1;
    int fbcr_die = (fbcr >> 3) & 0x1;
    int fbcr_dil = (fbcr >> 2) & 0x1;
    int vblankErase=0, manualErase=0, oneCycleErase=0, manualChange=0, oneCycleChange=0;
    if (fbcr_vbe == 1)        { vblankErase = 1; manualChange = 1; }
    else if (fbcr_fcm == 0)   { oneCycleErase = 1; oneCycleChange = 1; }
    else if (fbcr_fct == 0)   { manualErase = 1; }
    else                      { manualChange = 1; }
    s << "\nFBCR    = 0x" << std::setw(4) << fbcr << "\n";
    s << "  FCM:" << fbcr_fcm << " FCT:" << fbcr_fct << " VBE(TVMR.3):" << fbcr_vbe
      << " EOS:" << fbcr_eos << " DIE:" << fbcr_die << " DIL:" << fbcr_dil << "\n";
    s << "  -> VBlankErase:" << vblankErase << " ManualErase:" << manualErase
      << " OneCycleErase:" << oneCycleErase << " ManualChange:" << manualChange
      << " OneCycleChange:" << oneCycleChange << "\n";

    // PTMR (Plot Trigger Mode Register) : pilote le déclenchement du
    // dessin des commandes. Bits 1:0 uniquement significatifs.
    u16 ptmr = Vdp1Regs->PTMR;
    static const char *ptmrModes[4] = { "Idle", "Start (1-shot)", "Start each frame", "Prohibited" };
    s << "\nPTMR    = 0x" << std::setw(4) << ptmr << "\n";
    s << "  Mode: " << (ptmr & 0x3) << " (" << ptmrModes[ptmr & 0x3] << ")\n";

    // EDSR (End/Draw Status Register, lecture seule) : reflète l'état de
    // fin de dessin de la trame courante (CEF) et de la précédente (BEF).
    // RE-VÉRIFIÉ contre VDP1 User's Manual ST-013-R3 : "Current End Bit
    // Fetch Status (CEF): bit 1" / "Before End Bit Fetch Status (BEF): bit 0"
    // — CEF et BEF étaient INVERSÉS dans la version précédente (j'avais mis
    // CEF=bit0, BEF=bit1 ; c'est l'inverse). Le décalage Vdp1Regs->EDSR>>=1
    // vu dans vdp1.c reste cohérent avec cette correction : à la bascule de
    // trame, l'ancien CEF (bit1) devient le nouveau BEF (bit0).
    u16 edsr = Vdp1Regs->EDSR;
    s << "\nEDSR    = 0x" << std::setw(4) << edsr << "\n";
    s << "  CEF (Current End): " << ((edsr >> 1) & 0x1)
      << "   BEF (Before End): " << (edsr & 0x1) << "\n";

    // COPR/LOPR (Current/Last Operand Pointer Register, lecture seule) :
    // confirmé par vdp1.c -> regs->COPR = (regs->addr & 0x7FFFF) >> 3;
    // donc l'adresse octet réelle en VRAM VDP1 = valeur registre << 3.
    // RE-CONFIRMÉ mot pour mot par le manuel VDP1 (§4.7 p.55) : "The value
    // resulting from dividing the command table address ... by 8H is
    // written to this register."
    u16 copr = Vdp1Regs->COPR;
    u32 coprAddr = (u32)copr << 3;
    s << "\nCOPR    = 0x" << std::setw(4) << copr
      << "  (command table addr = 0x" << std::setw(5) << coprAddr << ")\n";

    u16 lopr = Vdp1Regs->LOPR;
    u32 loprAddr = (u32)lopr << 3;
    s << "\nLOPR    = 0x" << std::setw(4) << lopr
      << "  (command table addr = 0x" << std::setw(5) << loprAddr << ")\n";

    // MODR (Mode Status Register, lecture seule, §4.9 p.56-57) : ce n'est
    // pas juste un "statut" opaque — c'est un miroir documenté bit-à-bit de
    // plusieurs registres write-only (utile car on ne peut pas relire
    // TVMR/FBCR/PTMR directement). Décodage complet ajouté (raw hex
    // seulement jusqu'ici) :
    //   bits 15-12 = VER (version, doit valoir 1)
    //   bit 8  = PTM1  (miroir de PTMR bit1)
    //   bit 7  = EOS   (miroir de FBCR bit4)
    //   bit 6  = DIE   (miroir de FBCR bit3)
    //   bit 5  = DIL   (miroir de FBCR bit2)
    //   bit 4  = FCM   (miroir de FBCR bit1)
    //   bit 3  = VBE   (miroir de TVMR bit3)
    //   bits 2-0 = TVM (miroir de TVMR bits2-0)
    u16 modr = Vdp1Regs->MODR;
    s << "\nMODR    = 0x" << std::setw(4) << modr << "\n";
    s << "  VER:" << ((modr >> 12) & 0xF) << " PTM1:" << ((modr >> 8) & 1)
      << " EOS:" << ((modr >> 7) & 1) << " DIE:" << ((modr >> 6) & 1)
      << " DIL:" << ((modr >> 5) & 1) << " FCM:" << ((modr >> 4) & 1)
      << " VBE:" << ((modr >> 3) & 1) << " TVM:" << (modr & 0x7) << "\n";

    // EWDR/EWLR/EWRR/ENDR : registres d'effacement du framebuffer.
    // Layout EWLR/EWRR confirmé par vdp1.c ET le manuel VDP1 (§4.4 p.47) :
    //   EWLR bits 14-9 = X1 (6 bits), bits 8-0 = Y1 (9 bits)
    //   EWRR bits 15-9 = X3 (7 bits), bits 8-0 = Y3 (9 bits)
    // Coordonnées pixel réelles (manuel p.47) : X1 = valeur x8 (16bpp) ou
    // x16 (8bpp) ; X3 = valeur x(8 ou 16) - 1. Le facteur dépend de TVMR
    // bit0 (tvm_bpp8, décodé plus haut). Y est en unités de ligne 1:1 en
    // mode normal (le manuel signale un doublement en double-interlace,
    // non pris en compte ici — DIE/DIL sont affichés ci-dessus si besoin).
    u16 ewdr = Vdp1Regs->EWDR;
    s << "\nEWDR    = 0x" << std::setw(4) << ewdr << "  (erase/write fill color)\n";

    u16 ewlr = Vdp1Regs->EWLR;
    u16 ewrr = Vdp1Regs->EWRR;
    int ewX1raw = (ewlr >> 9) & 0x3F, ewY1 = ewlr & 0x1FF;
    int ewX3raw = (ewrr >> 9) & 0x7F, ewY3 = ewrr & 0x1FF;
    int ewXfactor = tvm_bpp8 ? 16 : 8;
    int ewX1px = ewX1raw * ewXfactor;
    int ewX3px = ewX3raw * ewXfactor - 1;
    s << "EWLR    = 0x" << std::setw(4) << ewlr << "\n";
    s << "EWRR    = 0x" << std::setw(4) << ewrr << "\n";
    s << "  Erase area: (" << std::dec << ewX1px << "," << ewY1 << ") - ("
      << ewX3px << "," << ewY3 << ") px  [x" << ewXfactor << " per TVMR bpp, Y=line units]"
      << std::hex << "\n";

    u16 endr = Vdp1Regs->ENDR;
    s << "\nENDR    = 0x" << std::setw(4) << endr << "  (forced draw termination, write-only)\n";

    s << "\n--- Clipping ---\n" << std::dec;
    s << "  System: (" << Vdp1Regs->systemclipX1 << "," << Vdp1Regs->systemclipY1 << ") - (" 
      << Vdp1Regs->systemclipX2 << "," << Vdp1Regs->systemclipY2 << ")\n";
    s << "  Local : (" << Vdp1Regs->localX << "," << Vdp1Regs->localY << ")\n";
    // User clipping (CMDPMOD bit 9 Cmod : 0=dedans, 1=dehors), absent de
    // l'affichage jusqu'ici alors que le registre existe (vdp1.h).
    s << "  User  : (" << Vdp1Regs->userclipX1 << "," << Vdp1Regs->userclipY1 << ") - ("
      << Vdp1Regs->userclipX2 << "," << Vdp1Regs->userclipY2 << ")"
      << "  Mode:" << Vdp1Regs->userclipMode
      /* vdp1_compute.c : userclipMode = clip_enable ? Cmod : 2, ou 2 signifie
       * "pas de clipping utilisateur". Trois etats, pas deux -- le test
       * booleen affichait "outside" pour la valeur 2, c'est-a-dire quand le
       * clipping utilisateur est justement inactif. */
      << " (" << (Vdp1Regs->userclipMode == 0 ? "inside drawing"
                 : Vdp1Regs->userclipMode == 1 ? "outside drawing"
                 : "disabled") << ")\n";

    // --- État interne moteur (Vdp1External) : PAS des registres matériel,
    // section clairement distincte pour ne pas les confondre avec l'état
    // du VDP1 réel — mais très utile pour déboguer le comportement de
    // l'émulateur lui-même (état de la state machine de dessin, etc.)
    s << "\n--- Engine State (internal, not hardware registers) ---\n";
    int stMask = Vdp1External.status & VDP1_STATUS_MASK;
    s << "  status: " << (stMask == VDP1_STATUS_RUNNING ? "RUNNING" : "IDLE")
      << "  switching:" << ((Vdp1External.status & VDP1_SWITCHING) ? 1 : 0)
      << "  switchRequest:" << ((Vdp1External.status & VDP1_SWITCH_REQUEST) ? 1 : 0) << "\n";
    s << "  blocked:" << Vdp1External.blocked
      << "  disptoggle:" << Vdp1External.disptoggle
      << "  checkEDSR:" << Vdp1External.checkEDSR
      << "  current_frame:" << Vdp1External.current_frame
      << "  updateVdp1Ram:" << Vdp1External.updateVdp1Ram << "\n";
    s << "  manualErase:" << Vdp1External.manualerase
      << "  manualChange:" << Vdp1External.manualchange
      << "  oneCycleErase:" << Vdp1External.onecycleerase
      << "  oneLastErase:" << Vdp1External.onelasterase
      << "  oneCycleChange:" << Vdp1External.onecyclechange
      << "  useVBlankErase:" << Vdp1External.useVBlankErase << "\n";
    // Curseur de lecture courant (adresse VRAM octet, pas COPR) : utile
    // pour voir en direct où en est l'interpréteur de commandes.
    s << std::hex;
    s << "  current cmd cursor (addr): 0x" << std::setw(5) << Vdp1Regs->addr << std::dec << "\n";

    // --- Charge VDP1 : total des cycles utilisés par image, comparé à la
    // capacité de tracé de la période. Modèle de cycles de l'émulateur
    // (vdp1.c getNormalCycles/getScaledCycles/...), donc une orientation,
    // pas une mesure exacte du matériel.
    {
        Vdp1CycleStats frame, field;
        int avgPm = 0, peakPm = 0, histCount = 0;
        Vdp1DebugGetCycleStats(&frame, &field, &avgPm, &peakPm, &histCount);
        s << std::dec << std::setfill(' ');
        s << "\n--- VDP1 cycle load ---\n"
          << "  estimate       : detailed model (Mednafen): per-line setup, 6 cycles per pixel\n"
          << "                   when the frame buffer is read (MSB On, shadow, half-transparency),\n"
          << "                   antialiasing pixels, pixels walked outside the clip area.\n"
          << "  emulator model : what Kronos actually charges (vdp1.c getNormalCycles...)"
          << (Vdp1DebugGetBillDetailed()
                  ? " -- option 'Bill detailed model' is ON: Kronos charges the detailed model.\n"
                  : ".\n")
          << "  Neither is a hardware measurement.\n";
        appendCyclePeriod(s, "Last frame (between FB changes)", frame, true);
        appendCyclePeriod(s, "Last field", field, false);
        appendEraseInfo(s);
        if (histCount > 0) {
            std::vector<int> est(VDP1_CYCLE_HISTORY);
            const int n = Vdp1DebugGetLoadHistory(nullptr, est.data(), nullptr, VDP1_CYCLE_HISTORY);
            long sum = 0; int peak = 0;
            for (int i = 0; i < n; i++) { sum += est[i]; peak = std::max(peak, est[i]); }
            const int avgEst = n ? (int)((sum + n / 2) / n) : 0;
            s << "  Last " << histCount << " frames:\n"
              << "    estimate       average " << (avgEst / 10) << "." << (avgEst % 10)
              << " %, peak " << (peak / 10) << "." << (peak % 10) << " %\n"
              << "    emulator model average " << (avgPm / 10) << "." << (avgPm % 10)
              << " %, peak " << (peakPm / 10) << "." << (peakPm % 10) << " %\n";
        }
        if (!mTopCostText.empty())
            s << mTopCostText;
    }

    pteVdp1Regs->setPlainText(QString::fromStdString(s.str()));
}

void UIDebugVDP1::fillCommandList()
{
    Vdp1CommandsCount cmdCount;
    Vdp1ColorCalcCount ccCount;
    // Budget de la dernière image, pour la part de chaque commande, et
    // classement des commandes les plus coûteuses.
    double frameBudget = 0.0;
    // Position de chaque commande dans le temps de trace : cycles estimes
    // cumules (dans l'ordre de la liste) convertis en lignes de balayage.
    // Montre ou le VDP1 en est a chaque ligne et quelle commande depasse la
    // capacite de l'image (liste encore en cours au changement de frame
    // buffer, BEF). Les cycles voles par le CPU ne sont pas repartis par
    // commande : la position est un minimum.
    u32 posCyclesPerLine = 0, posLinesPerField = 0;
    double cumEst = 0.0;
    int firstOverRow = -1;
    u32 firstOverAddr = 0;
    {
        Vdp1CycleStats lastFrame;
        Vdp1DebugGetCycleStats(&lastFrame, nullptr, nullptr, nullptr, nullptr);
        frameBudget = (double)lastFrame.budgetCycles;
        posCyclesPerLine = lastFrame.cyclesPerLine;
        if (lastFrame.fields > 0) posLinesPerField = lastFrame.lines / lastFrame.fields;
    }
    std::vector<std::pair<u32, int>> costRank;
    // Ligne sélectionnée avant le rafraîchissement : "Image suivante"
    // ramenait systématiquement la sélection sur la commande 0, ce qui
    // obligeait à re-cliquer le sprite étudié à chaque trame.
    const int previousRow = currentCommandRow();

    if (QLabel *lbCount = findChild<QLabel *>(QStringLiteral("lbVdp1ListCount"))) {
        int launched = 0, launchedNext = 0, kept = 0, keptNext = 0;
        Vdp1DebugGetLaunchedCount(&launched, &launchedNext);
        Vdp1DebugGetListCount(&kept, &keptNext);
        /* Le nombre enregistre n'est affiche que s'il est tronque. */
        const auto line = [](const char *title, int total, int recorded) {
            QString l = QStringLiteral("%1: %2").arg(QtYabause::translate(title)).arg(total);
            if (Vdp1DebugGetRecordLists() && recorded < total)
                l += QStringLiteral(" (%1: %2)").arg(QtYabause::translate("recorded only")).arg(recorded);
            return l;
        };
        const QString text = line("Lists in the on-screen frame", launched, kept)
            + QLatin1Char('\n') + line("Lists being drawn", launchedNext, keptNext);
        lbCount->setText(text);
    }

    if (QComboBox *cbList = findChild<QComboBox *>(QStringLiteral("cbVdp1List"))) {
        QSignalBlocker block(cbList);
        int onScreen = 0, building = 0;
        Vdp1DebugGetListCount(&onScreen, &building);
        cbList->clear();
        for (int i = 0; i < onScreen + building; i++) {
            const bool shown = i < onScreen;
            cbList->addItem(QStringLiteral("%1 %2/%3 (line %4)")
                .arg(QtYabause::translate(shown ? "On screen: list" : "Being drawn: list"))
                .arg(shown ? i + 1 : i - onScreen + 1)
                .arg(shown ? onScreen : building)
                .arg(Vdp1DebugGetListLine(i)));
        }
        cbList->setCurrentIndex(Vdp1DebugGetSelectedList());
        cbList->setVisible(cbList->count() > 0);
    }

    {
        // Vider/remplir la liste émet currentItemChanged ; sans blocage,
        // syncOnVdp1Entry était appelé avec des rangs qui ne correspondaient
        // plus à rien pendant la reconstruction.
        QSignalBlocker blockList(twCommandList);
        twCommandList->clear();

        // Largeur du texte le plus long de chaque colonne, pour ajuster le
        // panneau à son contenu (voir la fin de ce bloc). Valeurs plancher :
        // une liste vide ou très courte garde un panneau lisible.
        const QFontMetrics listFm(twCommandList->font());
        QFont listBold(twCommandList->font());
        listBold.setBold(true);
        const QFontMetrics listBoldFm(listBold);
        int maxJumpW = textWidth(listFm, QStringLiteral("NEXT 0x7ffe0"));
        int maxCmdW  = textWidth(listFm, QStringLiteral("System Clipping Coordinates"));
        mCmdAddrs.clear();

        if (Vdp1DebugGetRam())
        {
            // Un seul parcours de la table (au plus 16384 tables de 32 octets
            // dans 512 Ko de VRAM). L'ancien remplissage appelait
            // Vdp1DebugGetCommandAddr(i) puis Vdp1DebugGetCommandType(i) pour
            // chaque i, soit deux parcours complets depuis l'adresse 0 par
            // ligne (O(n^2)), plafonnés en silence à 2000 commandes.
            mCmdAddrs.resize(16384);
            const int n = Vdp1DebugGetCommandList(mCmdAddrs.data(), (int)mCmdAddrs.size());
            mCmdAddrs.resize(n > 0 ? n : 0);

            for (size_t i = 0; i < mCmdAddrs.size(); i++)
            {
                const u32 addr = mCmdAddrs[i];
                char *nameStr = Vdp1DebugGetCommandNumberName(addr);
                if (nameStr == NULL) { mCmdAddrs.resize(i); break; }

                const Vdp1CommandType type = Vdp1DebugGetCommandTypeAtAddr(addr);
                Vdp1CountCommandType(type, cmdCount);

                QString itemText = QtYabause::translate(nameStr);
                QString ccTooltip;
                int itemCcb = 0;
                bool itemMsb = false;
                if (isVdp1DrawCommand(type)) {
                    const u16 pmod = T1ReadWord(Vdp1DebugGetRam(), (addr + 4) & 0x7FFFF);
                    itemCcb = pmod & 0x7;
                    itemMsb = (pmod & 0x8000) != 0;
                    ccCount.ccb[itemCcb]++;
                    if (itemMsb) ccCount.msbOn++;
                    if (pmod & 0x0100) ccCount.mesh++;
                    const QString tag = colorCalcTag(pmod);
                    if (!tag.isEmpty()) itemText += QStringLiteral("  ") + tag;
                    ccTooltip = QStringLiteral("\nColor calc: ") + QString::fromLatin1(kCcbName[itemCcb]);
                    if (itemMsb) ccTooltip += QStringLiteral("\nMSB On");
                    if (pmod & 0x0100) ccTooltip += QStringLiteral("\nMesh");
                }

                // Coût de la commande dans le tracé capturé (vdp1.c,
                // Vdp1DebugGetCommandCost) : estimation détaillée, et le
                // modèle de l'émulateur en infobulle.
                QString costTooltip;
                {
                    Vdp1CommandCost cost;
                    // Seulement pour la liste capturée : avant le premier "Image
                    // suivante", la liste affichée est la VRAM vivante et la
                    // table des coûts ne couvre qu'une partie du tracé en cours.
                    if (Vdp1DebugGetFrameRam() && Vdp1DebugGetCommandCost(addr, &cost)) {
                        itemText += QStringLiteral("   ") + groupedNumber(cost.estCycles) + QStringLiteral(" cyc");
                        if (frameBudget)
                            itemText += QStringLiteral(" (%1 %)").arg(100.0 * cost.estCycles / frameBudget, 0, 'f', 1);
                        if (cost.offPixels)
                            itemText += QStringLiteral("   off-zone ") + groupedNumber(cost.offPixels) + QStringLiteral(" px");
                        // Position temporelle (fin de la commande dans le trace).
                        QString posTip;
                        if (isVdp1DrawCommand(type) && posCyclesPerLine > 0 && posLinesPerField > 0) {
                            cumEst += (double)cost.estCycles;
                            const u32 endLine = (u32)(cumEst / (double)posCyclesPerLine);
                            const u32 fieldNo = endLine / posLinesPerField + 1;
                            const u32 lineInField = endLine % posLinesPerField;
                            const bool over = frameBudget > 0.0 && cumEst > frameBudget;
                            itemText += QStringLiteral("   @F%1:L%2").arg(fieldNo).arg(lineInField);
                            if (over) itemText += QStringLiteral(" OVER");
                            posTip = QStringLiteral("\nEnds around field %1, line %2 of %3 (estimate, cumulated from the list start, CPU-stolen cycles not included)")
                                         .arg(fieldNo).arg(lineInField).arg(posLinesPerField);
                            if (over) {
                                posTip += QStringLiteral("\nBeyond the frame budget: the VDP1 would still be drawing at the frame buffer change");
                                if (firstOverRow < 0) { firstOverRow = (int)i; firstOverAddr = addr; }
                            }
                        }
                        costTooltip = QStringLiteral("\nCost in this draw: estimate %1 cyc, emulator model %2 cyc"
                                                     "\n%3 line(s), %4 pixel(s), %5 with frame buffer read, %6 outside the clip area%7")
                            .arg(cost.estCycles).arg(cost.kronosCycles)
                            .arg(cost.lines).arg(cost.pixels).arg(cost.rmwPixels).arg(cost.offPixels)
                            .arg(cost.executions > 1 ? QStringLiteral("\nExecuted %1 times").arg(cost.executions) : QString());
                        costTooltip += posTip;
                        if (isVdp1DrawCommand(type))
                            costRank.push_back(std::make_pair(cost.estCycles, (int)i));
                    } else if (Vdp1DebugGetFrameRam()) {
                        costTooltip = QStringLiteral("\nNot reached in this draw");
                    }
                }

                QTreeWidgetItem *item = new QTreeWidgetItem();
                if (itemCcb != 0) {
                    item->setBackground(kColJump, ccbBackground(itemCcb));
                    item->setBackground(kColCmd, ccbBackground(itemCcb));
                }
                if (itemMsb) {
                    QFont f = item->font(kColCmd);
                    f.setBold(true);
                    item->setFont(kColCmd, f);
                }

                // Couleur par type réel (enum Vdp1CommandType, vdp1.h).
                switch (type)
                {
                    case VDPCT_NORMAL_SPRITE:
                    case VDPCT_SCALED_SPRITE:
                    case VDPCT_DISTORTED_SPRITE:
                    case VDPCT_DISTORTED_SPRITEN:
                        item->setForeground(kColCmd, Qt::darkGreen); // Sprites
                        break;
                    case VDPCT_POLYGON:
                        item->setForeground(kColCmd, Qt::blue); // Polygon
                        break;
                    case VDPCT_POLYLINE:
                    case VDPCT_POLYLINEN:
                        item->setForeground(kColCmd, Qt::darkCyan); // Polyline
                        break;
                    case VDPCT_LINE:
                        item->setForeground(kColCmd, QColor(180, 90, 0)); // Line (dark orange)
                        break;
                    case VDPCT_USER_CLIPPING_COORDINATES:
                    case VDPCT_USER_CLIPPING_COORDINATESN:
                    case VDPCT_SYSTEM_CLIPPING_COORDINATES:
                    case VDPCT_LOCAL_COORDINATES:
                        item->setForeground(kColCmd, Qt::gray); // Clipping / local coords
                        break;
                    case VDPCT_INVALID:
                        item->setForeground(kColCmd, Qt::red); // Invalid command word
                        break;
                    default:
                        break; // VDPCT_DRAW_END: leave at the default text color
                }

                // Adresse VRAM en infobulle : permet de rapprocher une ligne
                // de l'export brut ou d'un point d'arrêt mémoire.
                const QString tip = QString("0x%1").arg(addr, 5, 16, QChar('0')).toUpper() + ccTooltip + costTooltip;
                item->setToolTip(kColJump, tip);
                item->setToolTip(kColCmd, tip);
                item->setText(kColCmd, itemText);

                // Colonne « Jump » : destination donnée par CMDCTRL/CMDLINK.
                // NEXT est le cas courant : grisé, pour que ASSIGN, CALL,
                // RETURN et END ressortent. CMDCTRL bit 14 = commande sautée
                // (non tracée), le saut restant suivi.
                char *rawStr = Vdp1DebugGetCommandRaw(addr);
                QString jump = rawStr ? QString::fromLatin1(rawStr) : QString();
                free(rawStr);
                const u16 ctrl = T1ReadWord(Vdp1DebugGetRam(), addr & 0x7FFFF);
                if (jump.startsWith(QLatin1String("NEXT")))
                    item->setForeground(kColJump, Qt::gray);
                if (!(ctrl & 0x8000) && (ctrl & 0x4000))
                    jump += QStringLiteral(" (skip)");
                item->setText(kColJump, jump);

                maxJumpW = qMax(maxJumpW, textWidth(listFm, jump));
                maxCmdW  = qMax(maxCmdW, textWidth(itemMsb ? listBoldFm : listFm, itemText));

                twCommandList->addTopLevelItem(item);
            }
        }

        // Panneau ajusté au contenu : les deux colonnes, la barre de
        // défilement et le cadre. La marge par colonne est volontairement
        // large : les marges internes des cellules dépendent du style (le
        // style Windows 11 en met plus que PM_FocusFrameHMargin), et trop
        // juste, le nom le plus long était abrégé. Plafonné, la
        // colonne Command abrégeant alors son texte par « … ».
        {
            const int pad = 2 * (style()->pixelMetric(QStyle::PM_FocusFrameHMargin) + 1) + 20;
            int w = maxJumpW + pad + maxCmdW + pad
                  + style()->pixelMetric(QStyle::PM_ScrollBarExtent)
                  + 2 * twCommandList->frameWidth();
            w = qMin(w, 520);
            if (w > mListWidth) {
                mListWidth = w;
                twCommandList->setFixedWidth(w);
            }
        }
    }

    // Commandes les plus coûteuses du tracé capturé (panneau des registres).
    {
        std::stringstream top;
        std::sort(costRank.begin(), costRank.end(),
                  [](const std::pair<u32, int> &a, const std::pair<u32, int> &b) { return a.first > b.first; });
        if (!costRank.empty()) {
            top << "  Heaviest commands in the captured draw (estimate):\n";
            for (size_t k = 0; k < costRank.size() && k < 8; k++) {
                const int row = costRank[k].second;
                const QString name = commandName(row).section(QStringLiteral("   "), 0, 0);
                top << "    #" << row << " @0x" << std::hex << std::uppercase << std::setw(5) << std::setfill('0')
                    << mCmdAddrs[row] << std::dec << std::setfill(' ') << "  " << costRank[k].first << " cyc";
                if (frameBudget)
                    top << " (" << std::fixed << std::setprecision(1) << 100.0 * costRank[k].first / frameBudget << " %)";
                top.unsetf(std::ios::floatfield);
                top << "  " << name.toStdString() << "\n";
            }
        }
        mTopCostText = top.str();
    }

    // Une ligne par rubrique (types, calcul couleur, charge, source) : le
    // bandeau occupe désormais toute la largeur, sous les panneaux.
    QStringList infoLines;
    {
        const std::string types = buildInfoLabel(cmdCount);
        if (!types.empty()) infoLines << QString::fromStdString(types);
    }
    infoLines << QString::fromStdString(buildColorCalcLabel(ccCount));
    QString info;
    {
        // Résumé de la charge VDP1 de la dernière image (détail dans le
        // panneau des registres).
        Vdp1CycleStats frame;
        Vdp1DebugGetCycleStats(&frame, nullptr, nullptr, nullptr, nullptr);
        if (frame.budgetCycles != 0) {
            info += QtYabause::translate("VDP1 load: %1 % estimated (%2 / %3 cycles, %4 field(s)), emulator model %5 %")
                        .arg(vdp1EstLoadPercent(frame), 0, 'f', 1)
                        .arg(groupedNumber(frame.estCycles + frame.cpuCycles))
                        .arg(groupedNumber(frame.budgetCycles))
                        .arg(frame.fields)
                        .arg(vdp1LoadPercent(frame), 0, 'f', 1);
            if (frame.runningAtSwap)
                info += QtYabause::translate(" OVERRUN");
            infoLines << info;
            const QString split = vdp1EstDominantText(frame);
            if (!split.isEmpty()) infoLines << split;
            if (firstOverRow >= 0)
                infoLines << QStringLiteral("Estimate exceeds the frame budget at command #%1 (0x%2)")
                                 .arg(firstOverRow).arg(firstOverAddr, 0, 16);
        }
        {
            // Une seule ligne, seulement quand l'erase se fait pendant le V-blank
            // (VBE) : c'est le cas ou la capacite du manuel (p.49) s'applique.
            // Le detail est dans l'export (.txt).
            Vdp1EraseInfo er;
            Vdp1DebugGetEraseInfo(&er);
            if (er.vblankErase && er.capacityCycles) {
                QString e = QStringLiteral("V-blank erase: %1 % of the V-blank capacity")
                                .arg(100.0 * er.cycles / (double)er.capacityCycles, 0, 'f', 0);
                if (er.linesNeeded > er.linesAvailable) e += QStringLiteral(" - DOES NOT FIT");
                infoLines << e;
            }
        }
    }
    infoLines << (Vdp1DebugGetFrameRam()
        ? QtYabause::translate("Source: VRAM captured at draw start")
        : QtYabause::translate("Source: live VRAM (Next frame captures the drawn list)"));
    lVDP1Info->setText(infoLines.join(QStringLiteral("\n")));
    if (mLoadGraph)
        static_cast<Vdp1LoadGraph *>(mLoadGraph)->refresh();

    // Avant syncOnVdp1Entry : celui-ci place le cadre de sélection dans
    // l'aperçu, qui doit déjà correspondre à la nouvelle liste.
    if (mFrameDlg && mFrameDlg->isVisible())
        refreshFramePreview();
    if (mMapDlg && mMapDlg->isVisible())
        refreshVramMap();

    if (commandCount() > 0)
        syncOnVdp1Entry((previousRow >= 0 && previousRow < commandCount()) ? previousRow : 0);
    else
        clearVdp1Display();

    updateVdp1Registers();
}

void UIDebugVDP1::clearVdp1Display()
{
    pteCommandInfo->clear();
    if (vdp1texture) { free(vdp1texture); vdp1texture = NULL; }
    if (vdp1RawTexture) { free(vdp1RawTexture); vdp1RawTexture = NULL; }
    vdp1RawNumBytes = 0;
    vdp1RawW = vdp1RawH = 0;
    mCurIsSprite = false;
    currentTextureImage = QImage();
    lTextureInfo->setText(QtYabause::translate("No texture"));
    lTexturePixelInfo->setText(QtYabause::translate("Move the mouse over the texture to inspect a pixel."));
    pbSaveBitmap->setEnabled(false);
    pbSaveRawSprite->setEnabled(false);
    if (gvTexture->scene()) gvTexture->scene()->clear();
    mTexPixItem = nullptr;   // detruit par clear()
    mTexFrame = nullptr;
    mTexFrameBack = nullptr;
}

UIDebugVDP1::UIDebugVDP1(QWidget* p, YabauseLocker* lock) : QDialog(p), mLock(lock)
{
    setupUi(this);

    // Ctrl+C: the texture shown, on the system clipboard
    connect(new QShortcut(QKeySequence::Copy, this), &QShortcut::activated, this, [this]() {
        if (!currentTextureImage.isNull()) QApplication::clipboard()->setImage(currentTextureImage);
    });

    // Barre de pas, au-dessus de la rangee de boutons du bas.
    mStepBar = new UIDebugStepBar(this);
    mStepBar->setUsable(mLock != NULL);
    mStepBar->onMoved = [this]() { fillCommandList(); };
    verticalLayout_12->insertWidget(verticalLayout_12->count() - 1, mStepBar);

    // L'option reste active apres la fermeture de la fenetre : la refleter.
    cbBillDetailed->blockSignals(true);
    cbBillDetailed->setChecked(Vdp1DebugGetBillDetailed() != 0);
    cbBillDetailed->blockSignals(false);
    QGraphicsScene *scene = new QGraphicsScene(this);
    // Damier de transparence.
    //
    // Il était posé en fond de SCÈNE (setBackgroundBrush(Qt::Dense7Pattern)).
    // Le fond de scène est peint en coordonnées de scène, donc agrandi par
    // le zoom comme la texture elle-même : avec fitInView sur un sprite 8x8,
    // chaque point du motif Dense7 devenait un gros carré noir de la taille
    // d'un texel, sur toute la vue -- y compris hors de la texture. On ne
    // distinguait plus le motif des pixels du sprite.
    //
    // Le damier est maintenant peint en coordonnées ÉCRAN, dans le filtre
    // Paint du viewport (eventFilter), AVANT que QGraphicsView ne dessine la
    // scène : cases de 8 px fixes quel que soit le zoom, gris clair/gris
    // moyen, jamais confondables avec un texel noir. Le styleSheet du .ui
    // ("background-color: transparent") empêche de passer par la palette du
    // viewport, d'où le filtre plutôt que QPalette::Base.
    {
        QPixmap tile(16, 16);
        tile.fill(QColor(0xCC, 0xCC, 0xCC));
        QPainter tp(&tile);
        tp.fillRect(0, 0, 8, 8, QColor(0x99, 0x99, 0x99));
        tp.fillRect(8, 8, 8, 8, QColor(0x99, 0x99, 0x99));
        tp.end();
        mCheckerBrush = QBrush(tile);
    }
    // Le styleSheet de gvTexture (.ui) est restreint au selecteur
    // "QGraphicsView { ... }". Ecrit sans selecteur, il s'appliquait aussi a
    // l'info-bulle du widget ("Ctrl+wheel to zoom"), dont le fond devenait
    // transparent : sous Windows 7 sans composition, une barre noire
    // apparaissait apres 2 s de survol du sprite.
    scene->setBackgroundBrush(Qt::NoBrush);
    gvTexture->setBackgroundBrush(Qt::NoBrush);
    gvTexture->setScene(scene);
    // Un défilement par blit (viewport->scroll) déplacerait le damier avec
    // le contenu et le désalignerait de la grille écran : tout repeindre.
    gvTexture->setViewportUpdateMode(QGraphicsView::FullViewportUpdate);
    // Texels nets : pas de lissage quand on agrandit un sprite.
    gvTexture->setRenderHint(QPainter::SmoothPixmapTransform, false);

    // Capture de la VRAM VDP1 au début de chaque tracé tant que la fenêtre
    // est ouverte (vdp1.c, Vdp1DebugCaptureFrame). Toutes les fonctions
    // Vdp1Debug* lisent cet instantané dès qu'il existe -- c'est-à-dire
    // après le premier "Image suivante" -- au lieu de la VRAM vivante.
    Vdp1DebugSetCapture(1);

    // Graphe de charge : a droite de la barre de pas, sur la meme ligne que
    // les boutons d'avance (et non plus dans le bandeau d'information).
    mLoadGraph = new Vdp1LoadGraph(this);
    mLoadGraph->setToolTip(QString());
    mLoadGraph->setSizePolicy(QSizePolicy::Fixed, QSizePolicy::Preferred);
    mLoadGraph->setFixedWidth(340);
    {
        QHBoxLayout *barRow = new QHBoxLayout();
        barRow->setContentsMargins(0, 0, 0, 0);
        verticalLayout_12->removeWidget(mStepBar);
        barRow->addWidget(mStepBar, 1);
        barRow->addWidget(mLoadGraph, 0);
        verticalLayout_12->insertLayout(verticalLayout_12->count() - 1, barRow);
    }

    // Liste des commandes : la colonne Jump, en premier, a la largeur de
    // son contenu ; la colonne Command prend le reste, si bien que les deux
    // sont alignées. Si le panneau est trop étroit, la fin de la commande
    // (le coût) est abrégée par « … » -- l'infobulle le donne en entier.
    {
        QHeaderView *hdr = twCommandList->header();
        hdr->setSectionsMovable(false);
        hdr->setStretchLastSection(false);
        hdr->setSectionResizeMode(kColJump, QHeaderView::ResizeToContents);
        hdr->setSectionResizeMode(kColCmd, QHeaderView::Stretch);
        twCommandList->setTextElideMode(Qt::ElideRight);
        twCommandList->setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
        // La largeur du panneau est fixée par fillCommandList d'après le
        // contenu. La légende, sous la liste, se replie à cette largeur au
        // lieu d'élargir le panneau.
        QSizePolicy sp = lCommandColorLegend->sizePolicy();
        sp.setHorizontalPolicy(QSizePolicy::Ignored);
        lCommandColorLegend->setSizePolicy(sp);
    }

    // Filtre d'événements plutôt que surcharger mouseMoveEvent : la cible
    // réelle des mouvements de souris est gvTexture->viewport(), pas
    // gvTexture lui-même ni ce QDialog. Alimente l'inspecteur de pixel
    // (lTexturePixelInfo) -- même schéma que UIDebugVDP2Viewer.
    gvTexture->viewport()->installEventFilter(this);
    gvTexture->viewport()->setMouseTracking(true);

    // Hauteur fixe des deux lignes d'information sous la texture. Le texte
    // de l'inspecteur passe de 1 a 3 lignes (et davantage avec le retour a
    // la ligne) selon le texel survole : chaque changement redimensionnait
    // gvTexture, qui recentrait la scene -- le sprite "bougeait" sous le
    // curseur. La largeur est ignoree pour la meme raison (une longue ligne
    // de couleur elargissait la colonne Texture). Le texte ne pilote plus
    // la mise en page.
    {
        const int ls = lTexturePixelInfo->fontMetrics().lineSpacing();
        lTextureInfo->setSizePolicy(QSizePolicy::Ignored, QSizePolicy::Fixed);
        lTextureInfo->setFixedHeight(2 * ls + 4);
        lTextureInfo->setAlignment(Qt::AlignLeft | Qt::AlignTop);
        lTexturePixelInfo->setSizePolicy(QSizePolicy::Ignored, QSizePolicy::Fixed);
        lTexturePixelInfo->setFixedHeight(4 * ls + 4);
        lTexturePixelInfo->setAlignment(Qt::AlignLeft | Qt::AlignTop);
    }

    // Largeurs des panneaux de texte, en caractères de leur police à chasse
    // fixe : le détail de commande au plus juste (ses lignes courantes font
    // 32 caractères), les registres en 38 caractères d'une police un peu
    // plus petite (8 pt, .ui) pour que la plupart de leurs lignes ne soient
    // plus repliées. Tout le reste de la fenêtre
    // va au panneau Texture (horizontalLayout_main, stretch 0,0,1,0 dans
    // le .ui).
    {
        auto fixTextWidth = [this](QPlainTextEdit *pte, int chars) {
            const QFontMetrics fm(pte->font());
            pte->setFixedWidth(chars * textWidth(fm, QStringLiteral("0"))
                + 2 * (int)pte->document()->documentMargin()
                + style()->pixelMetric(QStyle::PM_ScrollBarExtent)
                + 2 * pte->frameWidth() + 4);
        };
        fixTextWidth(pteCommandInfo, 34);
        fixTextWidth(pteVdp1Regs, 38);
    }

    /* Plusieurs listes VDP1 par image : option d'enregistrement et choix de
     * la liste affichee. */
    {
        QCheckBox *cbRec = new QCheckBox(QtYabause::translate("Record all lists of a frame"), this);
        cbRec->setToolTip(QtYabause::translate("Stays on after closing this window: check it, play, then pause and reopen."));
        cbRec->setChecked(Vdp1DebugGetRecordLists() != 0);
        QComboBox *cbList = new QComboBox(this);
        cbList->setObjectName(QStringLiteral("cbVdp1List"));
        QLabel *lbCount = new QLabel(this);
        lbCount->setObjectName(QStringLiteral("lbVdp1ListCount"));
        lbCount->setWordWrap(true);
        verticalLayout_10b->insertWidget(0, lbCount);
        verticalLayout_10b->insertWidget(1, cbRec);
        verticalLayout_10b->insertWidget(2, cbList);
        connect(cbRec, &QCheckBox::toggled, this, [this](bool on) {
            Vdp1DebugSetRecordLists(on ? 1 : 0);
            fillCommandList();
        });
        connect(cbList, QOverload<int>::of(&QComboBox::currentIndexChanged), this, [this](int i) {
            Vdp1DebugSelectList(i);
            fillCommandList();
        });
    }

    fillCommandList();

    // was missing: the dialog stayed in English whatever the language
    QtYabause::retranslateWidget(this);
}

UIDebugVDP1::~UIDebugVDP1()
{
    // Détruire l'aperçu AVANT la fin de ce destructeur : son viewport a ce
    // dialogue pour filtre d'événements, et la destruction automatique des
    // enfants (après ~UIDebugVDP1) lui enverrait encore des événements
    // alors que l'objet est déjà à moitié détruit.
    if (mMapDlg) {
        mMapView->viewport()->removeEventFilter(this);
        delete mMapDlg;
        mMapDlg = nullptr;
        mMapView = nullptr;
        mMapInfo = nullptr;
        mMapSummary = nullptr;
        mMapBar = nullptr;
        mMapSelItems.clear();
    }
    if (mFrameDlg) {
        mFrameView->viewport()->removeEventFilter(this);
        delete mFrameDlg;
        mFrameDlg = nullptr;
        mFrameView = nullptr;
        clearFrameItems();
        mFrameCbOutline = mFrameCbFill = mFrameCbLabels = nullptr;
        mFrameInfo = nullptr;
    }
    clearVdp1Display();
    // L'émulation est encore suspendue par le YabauseLocker de l'appelant
    // (UIYabause : UIDebugVDP1(NULL, &locker).exec()) : libérer l'instantané
    // ici ne peut pas croiser un Vdp1DebugCaptureFrame().
    Vdp1DebugSetCapture(0);
    Vdp1DebugSelectList(-1);
}

void UIDebugVDP1::syncOnVdp1Entry(int cursel)
{
    if (cursel < 0 || cursel >= commandCount() ||
        cursel >= (int)mCmdAddrs.size()) return;

    const u32 addr = mCmdAddrs[cursel];

    char tempstr[4096];
    // Garantir la null-termination même si Vdp1DebugCommandAtAddr remplit
    // le buffer en entier ou ne le termine pas explicitement.
    memset(tempstr, 0, sizeof(tempstr));
    {
        QSignalBlocker blockList(twCommandList);
        twCommandList->setCurrentItem(twCommandList->topLevelItem(cursel));
    }

    // Variantes adressées : l'adresse relevée par fillCommandList, pas un
    // rang re-résolu en reparcourant la table à chaque clic.
    Vdp1DebugCommandAtAddr(addr, tempstr);
    tempstr[sizeof(tempstr) - 1] = '\0';
    QString info = QString("Command address = 0x%1\n").arg(addr, 5, 16, QChar('0')).toUpper()
                 + QtYabause::translate(tempstr);
    {
        Vdp1CommandCost cost;
        if (Vdp1DebugGetFrameRam() && Vdp1DebugGetCommandCost(addr, &cost)) {
            info += QStringLiteral("\nCost in the captured draw:\n"
                                   "  estimate       = %1 cyc (table fetch included)\n"
                                   "  emulator model = %2 cyc\n"
                                   "  lines %3, pixels %4 (%5 with frame buffer read)\n"
                                   "  line pixels walked outside the clip area: %6\n")
                        .arg(cost.estCycles).arg(cost.kronosCycles)
                        .arg(cost.lines).arg(cost.pixels).arg(cost.rmwPixels).arg(cost.offPixels);
            if (cost.executions > 1)
                info += QStringLiteral("  executed %1 times (CALL)\n").arg(cost.executions);
        } else if (Vdp1DebugGetFrameRam()) {
            info += QStringLiteral("\nCost: not reached in the captured draw.\n");
        }
    }
    pteCommandInfo->setPlainText(info);

    // Nettoyage avant nouvelle allocation
    if (vdp1texture) { free(vdp1texture); vdp1texture = NULL; }
    if (vdp1RawTexture) { free(vdp1RawTexture); vdp1RawTexture = NULL; }
    vdp1RawNumBytes = 0;
    vdp1RawW = vdp1RawH = 0;

    vdp1texture    = Vdp1DebugTextureAtAddr(addr, &vdp1texturew, &vdp1textureh);
    vdp1RawTexture = Vdp1DebugRawTextureAtAddr(addr, &vdp1RawW, &vdp1RawH, &vdp1RawNumBytes);

    // Paramètres utiles à l'inspecteur de pixel (CMDCTRL +0, CMDPMOD +4).
    mCurIsSprite = false;
    u8 *ram = Vdp1DebugGetRam();
    if (ram && addr != 0xFFFFFFFF) {
        const u16 ctrl = T1ReadWord(ram, addr);
        const u16 pmod = T1ReadWord(ram, addr + 4);
        mCurIsSprite  = !(ctrl & 0xC000) && ((ctrl & 0xF) <= 3);
        mCurColorMode = (pmod >> 3) & 0x7;
        mCurEndCode   = !(pmod & 0x0080);
        mCurSPD       =  (pmod & 0x0040) != 0;
    }

    pbSaveBitmap->setEnabled(vdp1texture != NULL);
    pbSaveRawSprite->setEnabled(vdp1RawTexture != NULL);

    QGraphicsScene *sc = gvTexture->scene();
    sc->clear();
    mTexPixItem = nullptr;   // detruit par clear()
    mTexFrame = nullptr;
    mTexFrameBack = nullptr;

    if (vdp1texture) {
        QImage img((uchar *)vdp1texture, vdp1texturew, vdp1textureh, QImage::Format_ARGB32);
        // .copy() : vdp1texture est libéré au prochain syncOnVdp1Entry (ou
        // dans le destructeur) -- sans copie profonde, currentTextureImage
        // pointerait sur de la mémoire libérée dès la sélection suivante.
        currentTextureImage = img.rgbSwapped().copy();

        const QRectF r(0, 0, vdp1texturew, vdp1textureh);
        // Cadre autour de l'emprise de la texture, sous le pixmap : sans lui
        // un sprite entièrement transparent (code 0 partout, SPD = 0) ne
        // laissait voir que le fond, sans aucune idée de sa taille.
        // Fond noir sous le trait rose : le cadre reste lisible sur un
        // fond rose ou sombre.
        QPen backPen(QColor(0, 0, 0, 200));
        backPen.setCosmetic(true);
        backPen.setWidth(4);
        mTexFrameBack = sc->addRect(r, backPen, Qt::NoBrush);
        mTexFrameBack->setZValue(-2);
        QPen framePen(QColor(255, 0, 255));
        framePen.setCosmetic(true);
        framePen.setWidth(2);
        mTexFrame = sc->addRect(r, framePen, Qt::NoBrush);
        mTexFrame->setZValue(-1);
        mTexFrameBack->setVisible(cbTexFrame->isChecked());
        mTexFrame->setVisible(cbTexFrame->isChecked());

        QGraphicsPixmapItem *pix = sc->addPixmap(texturePixmap());
        pix->setTransformationMode(Qt::FastTransformation); // texels nets
        mTexPixItem = pix;
        sc->setSceneRect(r);
        fitTexture();

        int transparent = 0;
        for (int y = 0; y < currentTextureImage.height(); y++) {
            const QRgb *line = reinterpret_cast<const QRgb *>(currentTextureImage.constScanLine(y));
            for (int x = 0; x < currentTextureImage.width(); x++)
                if (qAlpha(line[x]) == 0) transparent++;
        }
        const int total = vdp1texturew * vdp1textureh;
        QString t = QtYabause::translate("%1 x %2 px").arg(vdp1texturew).arg(vdp1textureh);
        if (mCurIsSprite) {
            t += "  -  " + QtYabause::translate("%1 / %2 transparent pixels").arg(transparent).arg(total);
            if (transparent == total)
                t += "\n" + QtYabause::translate("Fully transparent texture (every pixel is a transparent or end code)");
        }
        lTextureInfo->setText(t);
    } else {
        currentTextureImage = QImage();
        sc->setSceneRect(QRectF());
        gvTexture->resetTransform();
        lTextureInfo->setText(QtYabause::translate(
            "No texture for this command (draw end, skipped, clipping,\n"
            "local coordinates, or an invalid command word)"));
    }
    lTexturePixelInfo->setText(QtYabause::translate("Move the mouse over the texture to inspect a pixel."));
    updateFrameSelection();
    updateMapSelection();
}

// Image affichee dans gvTexture. Case Opaque : les texels transparents
// (alpha 0) gardent leur couleur au lieu de laisser voir le damier, comme
// la case Opaque du VDP2 Viewer. currentTextureImage, lue par
// l'inspecteur de pixel, garde toujours son canal alpha.
QPixmap UIDebugVDP1::texturePixmap() const
{
    if (currentTextureImage.isNull()) return QPixmap();
    if (cbOpaque->isChecked())
        return QPixmap::fromImage(currentTextureImage.convertToFormat(QImage::Format_RGB32));
    return QPixmap::fromImage(currentTextureImage);
}

void UIDebugVDP1::on_cbOpaque_toggled(bool)
{
    // Remplace seulement l'image : zoom et position de la vue conserves.
    if (mTexPixItem) mTexPixItem->setPixmap(texturePixmap());
}

void UIDebugVDP1::on_cbBillDetailed_toggled(bool on)
{
    Vdp1DebugSetBillDetailed(on ? 1 : 0);
}

void UIDebugVDP1::on_cbTexFrame_toggled(bool on)
{
    if (mTexFrameBack) mTexFrameBack->setVisible(on);
    if (mTexFrame) mTexFrame->setVisible(on);
}

// Zoom d'ajustement : facteur ENTIER dès que la texture tient au moins une
// fois dans la vue, pour que chaque texel occupe exactement N x N pixels
// écran (fitInView donnait un facteur fractionnaire, d'où des texels de
// tailles inégales).
void UIDebugVDP1::fitTexture()
{
    gvTexture->resetTransform();
    if (!gvTexture->scene() || currentTextureImage.isNull()) return;

    const QRectF r(0, 0, currentTextureImage.width(), currentTextureImage.height());
    const QSize vp = gvTexture->viewport()->size();
    const double margin = 6.0;
    const double sx = (vp.width()  - 2 * margin) / r.width();
    const double sy = (vp.height() - 2 * margin) / r.height();
    double s = std::min(sx, sy);
    if (s >= 1.0) s = std::floor(s);
    else if (s <= 0.0) s = 1.0;
    gvTexture->scale(s, s);
    gvTexture->centerOn(r.center());
}

void UIDebugVDP1::resizeEvent(QResizeEvent *event)
{
    QDialog::resizeEvent(event);
    fitTexture();
}

// Code couleur brut (tel que lu en VRAM) du texel (x, y), à partir du buffer
// renvoyé par Vdp1DebugRawTextureAtAddr. 4 bpp : deux texels par octet, le
// premier dans le quartet fort ; 16 bpp : mot big-endian.
bool UIDebugVDP1::rawCodeAt(int x, int y, u32 *code) const
{
    if (!mCurIsSprite || !vdp1RawTexture || x < 0 || y < 0 ||
        x >= vdp1RawW || y >= vdp1RawH) return false;

    const int idx = y * vdp1RawW + x;
    switch (mCurColorMode) {
    case 0:
    case 1: {
        const int b = idx / 2;
        if (b >= vdp1RawNumBytes) return false;
        *code = (idx & 1) ? (vdp1RawTexture[b] & 0xF) : (vdp1RawTexture[b] >> 4);
        return true;
    }
    case 2:
    case 3:
    case 4:
        if (idx >= vdp1RawNumBytes) return false;
        *code = vdp1RawTexture[idx];
        return true;
    case 5:
        if (2 * idx + 1 >= vdp1RawNumBytes) return false;
        *code = ((u32)vdp1RawTexture[2 * idx] << 8) | vdp1RawTexture[2 * idx + 1];
        return true;
    default:
        return false;
    }
}

void UIDebugVDP1::wheelEvent(QWheelEvent *event)
{
    // Même schéma que UIDebugVDP2Viewer::wheelEvent : Ctrl+molette zoome,
    // seulement quand le curseur est au-dessus de la vue texture. Les
    // sprites VDP1 vont de 8x8 à 504x255 px -- les petits sont difficiles
    // à inspecter en détail sans zoom, qui n'existait pas du tout avant.
    if ((event->modifiers() & Qt::ControlModifier) && gvTexture->underMouse())
    {
        const double scaleFactor = 1.15;
        if (event->angleDelta().y() > 0)
            gvTexture->scale(scaleFactor, scaleFactor);
        else
            gvTexture->scale(1.0 / scaleFactor, 1.0 / scaleFactor);
        event->accept();
        return;
    }
    QDialog::wheelEvent(event);
}

void UIDebugVDP1::on_pbResetZoom_clicked()
{
    fitTexture();
}

// ============================================================
//  Pixel inspector : même principe que UIDebugVDP2Viewer -- survoler la
//  texture affiche ses coordonnées et sa couleur RGBA exacte, lues sur
//  currentTextureImage (donc cohérentes avec le zoom appliqué).
// ============================================================
// ---- Carte de la VRAM VDP1 -------------------------------------------------
// 512 Ko en 64 lignes de 8 Ko ; 1 pixel = 8 octets (granularite de CMDLINK,
// CMDSRCA, CMDGRDA, CMDCOLR), donc 1024 pixels par ligne.
static const int kMapRowBytes = 0x2000;
static const int kMapBytesPerPx = 8;
static const int kMapRowPx = kMapRowBytes / kMapBytesPerPx;
static const int kMapRowH = 16;
static const int kMapMargin = 64;
static const int kMapRows = 0x80000 / kMapRowBytes;

static QString mapHex(quint32 v)
{
    return QStringLiteral("0x") + QStringLiteral("%1").arg(v, 5, 16, QLatin1Char('0')).toUpper();
}

static QColor mapColor(int type)
{
    switch (type) {
    case VDP1_BLK_TABLE:   return QColor(70, 130, 230);
    case VDP1_BLK_TEX4:    return QColor(120, 200, 120);
    case VDP1_BLK_TEX8:    return QColor(230, 190, 60);
    case VDP1_BLK_TEX16:   return QColor(230, 120, 60);
    case VDP1_BLK_GOURAUD: return QColor(200, 90, 200);
    case VDP1_BLK_CLUT:    return QColor(60, 200, 200);
    default:               return QColor(150, 150, 150);
    }
}

// Degrade vert -> rouge pour t dans [0,1].
static QColor mapHeat(double t)
{
    if (t < 0) t = 0;
    if (t > 1) t = 1;
    return QColor::fromHsv((int)(120.0 * (1.0 - t)), 190, 235);
}

static QString mapTypeName(int type)
{
    switch (type) {
    case VDP1_BLK_TABLE:   return QStringLiteral("Command table");
    case VDP1_BLK_TEX4:    return QStringLiteral("Texture 4 bpp");
    case VDP1_BLK_TEX8:    return QStringLiteral("Texture 8 bpp");
    case VDP1_BLK_TEX16:   return QStringLiteral("Texture 16 bpp");
    case VDP1_BLK_GOURAUD: return QStringLiteral("Gouraud table");
    case VDP1_BLK_CLUT:    return QStringLiteral("Color table (CLUT)");
    default:               return QStringLiteral("?");
    }
}

// Rectangles (un par ligne de 8 Ko traversee) d'une zone [addr, addr + size).
static QVector<QRectF> mapRects(quint32 addr, quint32 size)
{
    QVector<QRectF> out;
    const quint32 end = addr + size;
    while (addr < end) {
        const quint32 row = addr / kMapRowBytes;
        const quint32 rowEnd = (row + 1) * kMapRowBytes;
        const quint32 segEnd = std::min(end, rowEnd);
        const double x = kMapMargin + (double)(addr - row * kMapRowBytes) / kMapBytesPerPx;
        const double w = std::max(1.0, (double)(segEnd - addr) / kMapBytesPerPx);
        out.append(QRectF(x, (double)row * kMapRowH + 1, w, kMapRowH - 2));
        addr = segEnd;
    }
    return out;
}

static bool mapAddrAt(const QPointF &sp, quint32 *addr)
{
    if (sp.x() < kMapMargin || sp.x() >= kMapMargin + kMapRowPx ||
        sp.y() < 0 || sp.y() >= kMapRows * kMapRowH)
        return false;
    const int row = (int)(sp.y() / kMapRowH);
    const int col = (int)(sp.x() - kMapMargin);
    *addr = (quint32)row * kMapRowBytes + (quint32)col * kMapBytesPerPx;
    return true;
}

bool UIDebugVDP1::eventFilter(QObject *watched, QEvent *event)
{
    if (mMapView && watched == mMapView->viewport())
    {
        switch (event->type())
        {
        case QEvent::Wheel:
        {
            QWheelEvent *we = static_cast<QWheelEvent*>(event);
            if (we->modifiers() & Qt::ControlModifier) {
                const double f = (we->angleDelta().y() > 0) ? 1.15 : 1.0 / 1.15;
                mMapView->scale(f, f);
                return true;
            }
            break;
        }
        case QEvent::MouseMove:
        case QEvent::MouseButtonPress:
        {
            QMouseEvent *me = static_cast<QMouseEvent*>(event);
            quint32 addr = 0;
            // Blocs contenant l'adresse (plusieurs si recouvrement).
            std::vector<int> hit;
            if (mapAddrAt(mMapView->mapToScene(me->pos()), &addr)) {
                for (size_t k = 0; k < mMapSorted.size(); k++) {
                    const MapBlock &b = mMapBlocks[mMapSorted[k]];
                    if (b.addr > addr) break;
                    if (b.type >= 0 && b.type < 6 && mMapCbType[b.type] && !mMapCbType[b.type]->isChecked())
                        continue;
                    if (addr < b.addr + b.size) hit.push_back(mMapSorted[k]);
                }
            } else {
                if (event->type() == QEvent::MouseMove) mMapInfo->setText(QString());
                break;
            }
            if (event->type() == QEvent::MouseButtonPress) {
                if (me->button() == Qt::LeftButton && !hit.empty())
                    syncOnVdp1Entry(mMapBlocks[hit[0]].firstCmd);
                break;
            }
            QString t = mapHex(addr);
            for (size_t k = 0; k < hit.size() && k < 3; k++) {
                const MapBlock &b = mMapBlocks[hit[k]];
                t += QStringLiteral("   |   %1  %2-%3  %4 bytes")
                        .arg(mapTypeName(b.type))
                        .arg(mapHex(b.addr))
                        .arg(mapHex(b.addr + b.size - 1))
                        .arg(b.size);
                if (b.w > 0)
                    t += QStringLiteral("  %1x%2").arg(b.w).arg(b.h);
                t += QStringLiteral("  first used by #%1").arg(b.firstCmd);
                if (b.firstCmd >= 0 && b.firstCmd < commandCount())
                    t += QStringLiteral(" (%1)").arg(commandName(b.firstCmd));
                if (b.refCount > 1)
                    t += QStringLiteral(", %1 references").arg(b.refCount);
            }
            if (hit.size() > 3)
                t += QStringLiteral("   | +%1 overlapping").arg((int)hit.size() - 3);
            else if (hit.size() > 1)
                t += QStringLiteral("   | OVERLAP");
            mMapInfo->setText(t);
            break;
        }
        default:
            break;
        }
        return QDialog::eventFilter(watched, event);
    }

    if (mFrameView && watched == mFrameView->viewport())
    {
        switch (event->type())
        {
        case QEvent::Paint:
        {
            QPainter p(mFrameView->viewport());
            p.fillRect(static_cast<QPaintEvent*>(event)->rect(), mCheckerBrush);
            break;
        }
        case QEvent::Resize:
            // Plus d'ajustement force : le zoom choisi est conserve. Seule la
            // case « Auto-fit » (decochee par defaut) le refait.
            if (mFrameCbAuto && mFrameCbAuto->isChecked())
                fitFrame();
            break;
        case QEvent::Wheel:
        {
            // Molette = zoom autour du curseur (continu, 0.1x a 128x). Maj :
            // pas fin. Le defilement se fait au bouton milieu ou droit.
            QWheelEvent *we = static_cast<QWheelEvent*>(event);
            const double steps = we->angleDelta().y() / 120.0;
            const double base = (we->modifiers() & Qt::ShiftModifier) ? 1.05 : 1.25;
            setFrameScale(mFrameView->transform().m11() * std::pow(base, steps), true);
            return true;
        }
        case QEvent::Leave:
            updateFrameHover(-1);
            break;
        case QEvent::MouseButtonRelease:
        {
            QMouseEvent *me = static_cast<QMouseEvent*>(event);
            if (mFramePanning && (me->button() == Qt::MiddleButton || me->button() == Qt::RightButton)) {
                mFramePanning = false;
                mFrameView->viewport()->unsetCursor();
                return true;
            }
            break;
        }
        case QEvent::MouseMove:
        case QEvent::MouseButtonPress:
        {
            QMouseEvent *me = static_cast<QMouseEvent*>(event);
            if (event->type() == QEvent::MouseButtonPress &&
                (me->button() == Qt::MiddleButton || me->button() == Qt::RightButton)) {
                mFramePanning = true;
                mFramePanLast = me->pos();
                mFrameView->viewport()->setCursor(Qt::ClosedHandCursor);
                return true;
            }
            if (event->type() == QEvent::MouseMove && mFramePanning) {
                const QPoint d = me->pos() - mFramePanLast;
                mFramePanLast = me->pos();
                mFrameView->horizontalScrollBar()->setValue(mFrameView->horizontalScrollBar()->value() - d.x());
                mFrameView->verticalScrollBar()->setValue(mFrameView->verticalScrollBar()->value() - d.y());
                return true;
            }
            const QPointF sp = mFrameView->mapToScene(me->pos());
            const int x = (int)std::floor(sp.x()), y = (int)std::floor(sp.y());
            const int idx = commandAtFramePoint(x, y);
            if (event->type() == QEvent::MouseButtonPress) {
                if (me->button() == Qt::LeftButton && idx >= 0)
                    syncOnVdp1Entry(idx);
            } else {
                updateFrameHover(idx);
                QString t = QString("(%1, %2)").arg(x).arg(y);
                if (idx >= 0 && idx < commandCount())
                    t += "   " + QtYabause::translate("Command #%1 at 0x%2: %3")
                            .arg(idx)
                            .arg(mCmdAddrs[idx], 5, 16, QChar('0'))
                            .arg(commandName(idx));
                mFrameInfo->setText(t);
            }
            break;
        }
        default:
            break;
        }
        return QDialog::eventFilter(watched, event);
    }

    if (watched == gvTexture->viewport())
    {
        if (event->type() == QEvent::Paint)
        {
            // Damier en coordonnées écran, peint avant la scène (le
            // gestionnaire Paint de QGraphicsView s'exécute après ce filtre
            // puisqu'on renvoie false). Voir le constructeur.
            QPainter p(gvTexture->viewport());
            p.fillRect(static_cast<QPaintEvent*>(event)->rect(), mCheckerBrush);
        }
        else if (event->type() == QEvent::MouseMove)
        {
            QMouseEvent *me = static_cast<QMouseEvent*>(event);
            QPointF scenePos = gvTexture->mapToScene(me->pos());
            int px = (int)std::floor(scenePos.x());
            int py = (int)std::floor(scenePos.y());

            if (!currentTextureImage.isNull() && px >= 0 && py >= 0 &&
                px < currentTextureImage.width() && py < currentTextureImage.height())
            {
                QColor c = currentTextureImage.pixelColor(px, py);
                QString t = QtYabause::translate("Pixel (%1, %2)  R=%3 G=%4 B=%5 A=%6")
                    .arg(px).arg(py)
                    .arg(c.red()).arg(c.green()).arg(c.blue()).arg(c.alpha());
                // Code brut lu en VRAM : indispensable pour savoir si un texel
                // transparent l'est par son code (0, ou MSB = 0 en RGB, avec
                // SPD = 0), par un end code, ou parce qu'il suit le second end
                // code de sa ligne.
                u32 code;
                if (rawCodeAt(px, py, &code)) {
                    const int digits = (mCurColorMode <= 1) ? 1 : (mCurColorMode <= 4 ? 2 : 4);
                    t += "\n" + QtYabause::translate("Raw code = 0x%1")
                                    .arg(code, digits, 16, QChar('0')).toUpper();
                    const u32 endCode = (mCurColorMode <= 1) ? 0xF
                                      : (mCurColorMode <= 4 ? 0xFF : 0x7FFF);
                    // Même règle que Vdp1DebugTextureAtAddr et le moteur
                    // (vdp1_prog_compute*.h) : code 0 transparent en modes
                    // palette, MSB = 0 transparent en mode RGB.
                    const bool transp = !mCurSPD &&
                        ((mCurColorMode == 5) ? !(code & 0x8000) : (code == 0));
                    if (mCurEndCode && code == endCode)
                        t += "  " + QtYabause::translate("(end code)");
                    else if (transp)
                        t += "  " + QtYabause::translate("(transparent code)");
                    else if (c.alpha() == 0)
                        t += "  " + QtYabause::translate("(after the 2nd end code of the line)");
                    // Chemin complet jusqu'à la couleur : banque ou LUT,
                    // décalage CRAOFB, index et contenu de la Color RAM.
                    const int row = currentCommandRow();
                    if (!transp && !(mCurEndCode && code == endCode) &&
                        row >= 0 && row < (int)mCmdAddrs.size()) {
                        char ctext[256];
                        if (Vdp1DebugTexelColorText(mCmdAddrs[row], code, ctext, sizeof(ctext)) > 0)
                            t += "\n" + QString::fromLatin1(ctext);
                    }
                }
                lTexturePixelInfo->setText(t);
            }
            else
            {
                lTexturePixelInfo->setText(QtYabause::translate("Move the mouse over the texture to inspect a pixel."));
            }
        }
        else if (event->type() == QEvent::Leave)
        {
            lTexturePixelInfo->setText(QtYabause::translate("Move the mouse over the texture to inspect a pixel."));
        }
    }
    return QDialog::eventFilter(watched, event);
}

// ============================================================
//  Aperçu de la trame
//
//  Chaque ligne de la liste n'est qu'un morceau de l'image : un personnage
//  est souvent découpé en plusieurs sprites 8x8 ou 8x32 (Mickey : 10 à 19
//  commandes selon l'animation). Cette fenêtre assemble toutes les commandes
//  à leurs coordonnées, avec la commande sélectionnée encadrée, pour voir à
//  quoi correspond chaque ligne. Cliquer un sprite sélectionne sa commande.
//
//  Ce n'est pas le rendu exact du VDP1 : le calcul de couleur (ombre, demi-
//  luminance, demi-transparence, Gouraud), le mesh et le clipping utilisateur
//  sont dessinés avec les formules des shaders, mais HSS et MON sont ignorés
//  et les scaled/distorted sprites sont plaqués par échantillonnage direct.
//  Voir Vdp1DebugRenderFrameEx (vdp1.c).
//  Vue : molette = zoom au curseur, bouton milieu/droit = défilement, boutons
//  - / + / Fit / 1:1 ; l'ajustement automatique est optionnel.
// ============================================================
void UIDebugVDP1::on_pbFramePreview_clicked()
{
    if (!mFrameDlg)
    {
        mFrameDlg = new QDialog(this);
        mFrameDlg->setWindowTitle(QtYabause::translate("VDP1 Frame Preview"));
        mFrameDlg->resize(700, 560);

        QVBoxLayout *lay = new QVBoxLayout(mFrameDlg);
        mFrameView = new QGraphicsView(mFrameDlg);
        mFrameView->setScene(new QGraphicsScene(mFrameDlg));
        mFrameView->setViewportUpdateMode(QGraphicsView::FullViewportUpdate);
        mFrameView->setRenderHint(QPainter::SmoothPixmapTransform, false);
        mFrameView->setMouseTracking(true);
        mFrameView->viewport()->setMouseTracking(true);
        mFrameView->viewport()->installEventFilter(this);
        mFrameView->setToolTip(QtYabause::translate("Wheel: zoom at the cursor (Shift = fine). Middle or right button drag: pan. Click: select the command under the cursor."));
        mFrameView->setTransformationAnchor(QGraphicsView::AnchorUnderMouse);
        mFrameView->setResizeAnchor(QGraphicsView::NoAnchor);
        lay->addWidget(mFrameView, 1);

        // Options d'affichage de la commande selectionnee.
        QHBoxLayout *opt = new QHBoxLayout();
        mFrameCbOutline = new QCheckBox(QtYabause::translate("Outline"), mFrameDlg);
        mFrameCbOutline->setToolTip(QtYabause::translate("Real quad outline (solid) and bounding box before clipping (dashed)"));
        mFrameCbFill = new QCheckBox(QtYabause::translate("Fill"), mFrameDlg);
        mFrameCbFill->setToolTip(QtYabause::translate("Translucent fill of the area covered by the quad"));
        mFrameCbLabels = new QCheckBox(QtYabause::translate("Labels"), mFrameDlg);
        mFrameCbLabels->setToolTip(QtYabause::translate("Vertices A B C D (as written in the command) and command number / address"));
        mFrameCbAll = new QCheckBox(QtYabause::translate("All shapes"), mFrameDlg);
        mFrameCbAll->setToolTip(QtYabause::translate("Outline every primitive with its real shape: normal sprite (cyan), scaled (green), distorted (yellow), polygon (orange), polyline (red), line (violet)"));
        mFrameCbAuto = new QCheckBox(QtYabause::translate("Auto-fit"), mFrameDlg);
        mFrameCbAuto->setToolTip(QtYabause::translate("Refit the zoom each time the window is resized (off: your zoom is kept)"));
        mFrameCbOutline->setChecked(true);
        mFrameCbFill->setChecked(true);
        mFrameCbLabels->setChecked(true);
        mFrameCbAll->setChecked(true);
        mFrameCbAuto->setChecked(false);
        opt->addWidget(mFrameCbOutline);
        opt->addWidget(mFrameCbFill);
        opt->addWidget(mFrameCbLabels);
        opt->addWidget(mFrameCbAll);
        opt->addStretch(1);
        // Zoom : - / + / Fit / 1:1, plus le facteur courant.
        QPushButton *bMinus = new QPushButton(QStringLiteral("-"), mFrameDlg);
        QPushButton *bPlus  = new QPushButton(QStringLiteral("+"), mFrameDlg);
        QPushButton *bFit   = new QPushButton(QtYabause::translate("Fit"), mFrameDlg);
        QPushButton *b11    = new QPushButton(QStringLiteral("1:1"), mFrameDlg);
        bMinus->setFixedWidth(30);
        bPlus->setFixedWidth(30);
        bFit->setToolTip(QtYabause::translate("Fit the whole image in the window"));
        b11->setToolTip(QtYabause::translate("Actual size (one VDP1 pixel = one screen pixel)"));
        mFrameZoomLbl = new QLabel(QStringLiteral("x1"), mFrameDlg);
        mFrameZoomLbl->setMinimumWidth(54);
        mFrameZoomLbl->setAlignment(Qt::AlignRight | Qt::AlignVCenter);
        opt->addWidget(bMinus);
        opt->addWidget(mFrameZoomLbl);
        opt->addWidget(bPlus);
        opt->addWidget(bFit);
        opt->addWidget(b11);
        opt->addWidget(mFrameCbAuto);
        lay->addLayout(opt);
        connect(bMinus, &QPushButton::clicked, this, [this]() { setFrameScale(mFrameView->transform().m11() / 1.5, false); });
        connect(bPlus,  &QPushButton::clicked, this, [this]() { setFrameScale(mFrameView->transform().m11() * 1.5, false); });
        connect(bFit,   &QPushButton::clicked, this, [this]() { fitFrame(); });
        connect(b11,    &QPushButton::clicked, this, [this]() { setFrameScale(1.0, false); });
        connect(mFrameCbAuto, &QCheckBox::toggled, this, [this](bool on) { if (on) fitFrame(); });
        connect(mFrameCbAll, &QCheckBox::toggled, this, [this](bool) { updateFrameAllShapes(); });
        connect(mFrameCbOutline, &QCheckBox::toggled, this, [this](bool) { updateFrameSelection(); });
        connect(mFrameCbFill,    &QCheckBox::toggled, this, [this](bool) { updateFrameSelection(); });
        connect(mFrameCbLabels,  &QCheckBox::toggled, this, [this](bool) { updateFrameSelection(); });

        mFrameInfo = new QLabel(mFrameDlg);
        mFrameInfo->setWordWrap(true);
        lay->addWidget(mFrameInfo);
    }

    refreshFramePreview();
    mFrameDlg->show();
    mFrameDlg->raise();
    mFrameDlg->activateWindow();
    // Ajustement une seule fois (premiere ouverture, ou toile de taille
    // differente) : rouvrir la fenetre ne doit pas perdre le zoom choisi.
    if (mFrameNeedFit) {
        fitFrame();
        mFrameNeedFit = false;
    }
}

void UIDebugVDP1::refreshFramePreview()
{
    if (!mFrameDlg) return;

    QGraphicsScene *sc = mFrameView->scene();
    const QSize prevSize = mFrameImage.size();
    sc->clear();
    clearFrameItems();
    mFrameImage = QImage();
    mFrameTypes.assign(mCmdAddrs.size(), 0);
    if (u8 *typeRam = Vdp1DebugGetRam())
        for (size_t k = 0; k < mCmdAddrs.size(); k++)
            mFrameTypes[k] = (int)(T1ReadWord(typeRam, mCmdAddrs[k] & 0x7FFFF) & 0xF);
    mFrameBoxes.assign(mCmdAddrs.size() * 4, 0);
    mFrameQuads.assign(mCmdAddrs.size() * 8, 0);

    int w = 0, h = 0;
    u32 *fb = mCmdAddrs.empty() ? NULL
        : Vdp1DebugRenderFrameEx(mCmdAddrs.data(), (int)mCmdAddrs.size(), &w, &h, mFrameBoxes.data(), mFrameQuads.data());
    if (fb)
    {
        QImage img((uchar *)fb, w, h, QImage::Format_ARGB32);
        mFrameImage = img.rgbSwapped().copy(); // fb libéré juste après
        free(fb);

        const QRectF r(0, 0, w, h);
        QPen border(QColor(128, 128, 128));
        border.setCosmetic(true);
        sc->addRect(r, border, Qt::NoBrush)->setZValue(-1);
        QGraphicsPixmapItem *pix = sc->addPixmap(QPixmap::fromImage(mFrameImage));
        pix->setTransformationMode(Qt::FastTransformation);
        if (mFrameImage.size() != prevSize)
            mFrameNeedFit = true;

        // Primitive sous le curseur (jaune), sous la selection.
        QPen hovPen(QColor(255, 235, 0));
        hovPen.setCosmetic(true);
        hovPen.setWidth(2);
        hovPen.setJoinStyle(Qt::RoundJoin);
        mFrameHover = sc->addPolygon(QPolygonF(), hovPen, QBrush(QColor(255, 235, 0, 55)));
        mFrameHover->setZValue(8);
        mFrameHover->setVisible(false);

        // Boite englobante (pointillee) : emprise de la commande, avant clipping.
        QPen boxPen(QColor(255, 0, 255, 200));
        boxPen.setCosmetic(true);
        boxPen.setWidth(1);
        boxPen.setStyle(Qt::DashLine);
        mFrameSel = sc->addRect(QRectF(), boxPen, Qt::NoBrush);
        mFrameSel->setZValue(10);
        mFrameSel->setVisible(false);
        // Surface couverte par le quad.
        mFrameFill = sc->addPolygon(QPolygonF(), QPen(Qt::NoPen), QBrush(QColor(255, 0, 255, 70)));
        mFrameFill->setZValue(9);
        mFrameFill->setVisible(false);
        // Contour reel A-B-C-D, a deux tons : fond noir epais sous le trait
        // rose, pour rester lisible sur n'importe quelle image.
        QPen backPen(QColor(0, 0, 0, 220));
        backPen.setCosmetic(true);
        backPen.setWidth(4);
        backPen.setJoinStyle(Qt::RoundJoin);
        mFrameQuadBack = sc->addPolygon(QPolygonF(), backPen, Qt::NoBrush);
        mFrameQuadBack->setZValue(10);
        mFrameQuadBack->setVisible(false);
        QPen quadPen(QColor(255, 0, 255));
        quadPen.setCosmetic(true);
        quadPen.setWidth(2);
        quadPen.setJoinStyle(Qt::RoundJoin);
        mFrameQuad = sc->addPolygon(QPolygonF(), quadPen, Qt::NoBrush);
        mFrameQuad->setZValue(11);
        mFrameQuad->setVisible(false);
        // Etiquettes (taille fixe quel que soit le zoom).
        for (int i = 0; i < 5; i++) {
            QPen badgePen(QColor(255, 0, 255));
            badgePen.setCosmetic(true);
            badgePen.setWidth(1);
            mFrameBadge[i] = sc->addRect(QRectF(), badgePen,
                QBrush(i == 4 ? QColor(200, 0, 200, 235) : QColor(20, 20, 20, 225)));
            mFrameBadge[i]->setFlag(QGraphicsItem::ItemIgnoresTransformations, true);
            mFrameBadge[i]->setZValue(12);
            mFrameBadge[i]->setVisible(false);
            mFrameBadgeText[i] = new QGraphicsSimpleTextItem(mFrameBadge[i]);
            mFrameBadgeText[i]->setBrush(QBrush(Qt::white));
        }
        sc->setSceneRect(r);

        mFrameInfo->setText(QtYabause::translate("%1 x %2 px (system clipping)").arg(w).arg(h)
            + "   |   "
            + QtYabause::translate("Approximation: color calculation, Gouraud, mesh and user clipping drawn; HSS and MON ignored"));
    }
    else
    {
        sc->setSceneRect(QRectF());
        mFrameInfo->setText(QtYabause::translate("Nothing to draw"));
    }
    updateFrameAllShapes();
    updateFrameSelection();
}

void UIDebugVDP1::clearFrameItems()
{
    mFrameHover = nullptr;
    mFrameAllBack = nullptr;
    for (int i = 0; i < 6; i++) mFrameAll[i] = nullptr;
    mFrameSel = nullptr;
    mFrameQuad = nullptr;
    mFrameQuadBack = nullptr;
    mFrameFill = nullptr;
    for (int i = 0; i < 5; i++) { mFrameBadge[i] = nullptr; mFrameBadgeText[i] = nullptr; }
}

void UIDebugVDP1::updateFrameSelection()
{
    if (!mFrameDlg || !mFrameSel) return;

    // Tout masquer, puis n'afficher que ce que les cases demandent.
    mFrameSel->setVisible(false);
    if (mFrameQuad) mFrameQuad->setVisible(false);
    if (mFrameQuadBack) mFrameQuadBack->setVisible(false);
    if (mFrameFill) mFrameFill->setVisible(false);
    for (int i = 0; i < 5; i++)
        if (mFrameBadge[i]) mFrameBadge[i]->setVisible(false);

    const int row = currentCommandRow();
    if (row < 0 || (size_t)(4 * row + 3) >= mFrameBoxes.size() ||
        mFrameBoxes[4 * row + 2] < mFrameBoxes[4 * row])
        return;

    const bool showOutline = !mFrameCbOutline || mFrameCbOutline->isChecked();
    const bool showFill    = !mFrameCbFill    || mFrameCbFill->isChecked();
    const bool showLabels  = !mFrameCbLabels  || mFrameCbLabels->isChecked();

    const int *b = &mFrameBoxes[4 * row];
    mFrameSel->setRect(QRectF(b[0], b[1], b[2] - b[0] + 1, b[3] - b[1] + 1));
    mFrameSel->setVisible(showOutline);

    auto setBadge = [this](int i, const QString &text, const QPointF &p) {
        QGraphicsRectItem *box = mFrameBadge[i];
        QGraphicsSimpleTextItem *tx = mFrameBadgeText[i];
        if (!box || !tx) return;
        tx->setText(text);
        const QRectF tr = tx->boundingRect();
        // Coordonnees locales = pixels ecran (ItemIgnoresTransformations) :
        // l'etiquette est decalee de 6 px du point qu'elle designe.
        box->setRect(QRectF(6, 6, tr.width() + 8, tr.height() + 2));
        tx->setPos(10, 7);
        box->setPos(p);
        box->setVisible(true);
    };

    if (mFrameQuad && mFrameQuadBack && mFrameFill && (size_t)(8 * row + 7) < mFrameQuads.size()) {
        const int *q = &mFrameQuads[8 * row];
        QPolygonF poly;
        for (int k = 0; k < 4; k++)
            poly << QPointF(q[2 * k] + 0.5, q[2 * k + 1] + 0.5);   // centres de pixels
        mFrameQuad->setPolygon(poly);
        mFrameQuadBack->setPolygon(poly);
        mFrameFill->setPolygon(poly);
        mFrameQuad->setVisible(showOutline);
        mFrameQuadBack->setVisible(showOutline);
        mFrameFill->setVisible(showFill);

        if (showLabels) {
            // Sommets A B C D comme ecrits dans la commande. Des sommets qui
            // coincident (ligne : C et D = B) partagent une seule etiquette.
            static const char letters[4] = { 'A', 'B', 'C', 'D' };
            bool used[4] = { false, false, false, false };
            for (int k = 0; k < 4; k++) {
                if (used[k]) continue;
                used[k] = true;
                QString t = QString(QChar(letters[k]));
                for (int j = k + 1; j < 4; j++) {
                    if (q[2 * j] == q[2 * k] && q[2 * j + 1] == q[2 * k + 1]) {
                        t += QChar(',');
                        t += QChar(letters[j]);
                        used[j] = true;
                    }
                }
                setBadge(k, t, poly[k]);
            }
            // Numero et adresse de la commande, ramenes dans l'image si le
            // coin haut gauche de son emprise est hors champ.
            if ((size_t)row < mCmdAddrs.size() && !mFrameImage.isNull()) {
                const double ax = std::min(std::max(b[0], 0), mFrameImage.width() - 1);
                const double ay = std::min(std::max(b[1], 0), mFrameImage.height() - 1);
                setBadge(4, QStringLiteral("#%1  0x%2").arg(row)
                              .arg(QString::number((qulonglong)mCmdAddrs[row], 16).rightJustified(5, QLatin1Char('0')).toUpper()),
                         QPointF(ax, ay));
            }
        }
    }
    // Sprite hors du clipping système : le cadre reste visible, la vue
    // s'étend pour l'inclure plutôt que de le perdre hors champ.
    const QRectF wanted = QRectF(0, 0, mFrameImage.width(), mFrameImage.height()).united(mFrameSel->rect());
    if (mFrameView->scene()->sceneRect() != wanted)
        mFrameView->scene()->setSceneRect(wanted);
    // On ne fait defiler la vue que si la commande est entierement hors
    // champ : avant, chaque selection recentrait l'image et faisait sauter
    // le zoom/la position choisis.
    const QRectF vis = mFrameView->mapToScene(mFrameView->viewport()->rect()).boundingRect();
    if (!vis.intersects(mFrameSel->rect()))
        mFrameView->ensureVisible(mFrameSel->rect(), 8, 8);
}

void UIDebugVDP1::updateFrameAllShapes()
{
    if (!mFrameView) return;
    QGraphicsScene *sc = mFrameView->scene();
    if (mFrameAllBack) { sc->removeItem(mFrameAllBack); delete mFrameAllBack; mFrameAllBack = nullptr; }
    for (int g = 0; g < 6; g++)
        if (mFrameAll[g]) { sc->removeItem(mFrameAll[g]); delete mFrameAll[g]; mFrameAll[g] = nullptr; }
    if (!mFrameCbAll || !mFrameCbAll->isChecked() || mFrameImage.isNull()) return;

    QPainterPath paths[6], all;
    const int n = (int)mFrameBoxes.size() / 4;
    for (int i = 0; i < n && (size_t)(8 * i + 7) < mFrameQuads.size() && (size_t)i < mFrameTypes.size(); i++) {
        const int *b = &mFrameBoxes[4 * i];
        if (b[2] < b[0]) continue;                      // rien de trace
        const int *q = &mFrameQuads[8 * i];
        const int t = mFrameTypes[i];
        QPointF p[4];
        for (int k = 0; k < 4; k++) p[k] = QPointF(q[2 * k] + 0.5, q[2 * k + 1] + 0.5);
        int g;
        QPainterPath sub;
        switch (t) {
            case 0:  g = 0; break;
            case 1:  g = 1; break;
            case 2:
            case 3:  g = 2; break;
            case 4:  g = 3; break;
            case 6:  g = 5; break;
            default: g = 4; break;                      // 5, 7 : polyligne
        }
        sub.moveTo(p[0]);
        if (t == 6) {
            sub.lineTo(p[1]);                           // ligne : A-B
        } else {
            sub.lineTo(p[1]); sub.lineTo(p[2]); sub.lineTo(p[3]);
            sub.closeSubpath();                         // la polyligne se referme aussi (D-A)
        }
        paths[g].addPath(sub);
        all.addPath(sub);
    }
    static const QColor col[6] = {
        QColor(0, 200, 255), QColor(80, 225, 80), QColor(255, 210, 0),
        QColor(255, 140, 0), QColor(255, 80, 80), QColor(205, 130, 255)
    };
    QPen backPen(QColor(0, 0, 0, 150));
    backPen.setCosmetic(true);
    backPen.setWidth(3);
    backPen.setJoinStyle(Qt::RoundJoin);
    mFrameAllBack = sc->addPath(all, backPen, Qt::NoBrush);
    mFrameAllBack->setZValue(4);
    for (int g = 0; g < 6; g++) {
        QPen pen(col[g]);
        pen.setCosmetic(true);
        pen.setWidth(1);
        pen.setJoinStyle(Qt::RoundJoin);
        mFrameAll[g] = sc->addPath(paths[g], pen, Qt::NoBrush);
        mFrameAll[g]->setZValue(5);
    }
}

void UIDebugVDP1::updateFrameHover(int idx)
{
    if (!mFrameHover) return;
    if (idx < 0 || idx == currentCommandRow() ||
        (size_t)(8 * idx + 7) >= mFrameQuads.size() || (size_t)(4 * idx + 3) >= mFrameBoxes.size() ||
        mFrameBoxes[4 * idx + 2] < mFrameBoxes[4 * idx]) {
        mFrameHover->setVisible(false);
        return;
    }
    const int *q = &mFrameQuads[8 * idx];
    QPolygonF poly;
    for (int k = 0; k < 4; k++)
        poly << QPointF(q[2 * k] + 0.5, q[2 * k + 1] + 0.5);
    mFrameHover->setPolygon(poly);
    mFrameHover->setVisible(true);
}

void UIDebugVDP1::updateFrameZoomLabel()
{
    if (!mFrameZoomLbl || !mFrameView) return;
    const double s = mFrameView->transform().m11();
    mFrameZoomLbl->setText(s >= 10.0 ? QStringLiteral("x%1").arg(s, 0, 'f', 0)
                                     : QStringLiteral("x%1").arg(s, 0, 'f', 2));
}

// Zoom borne a [0.1, 128]. atCursor : le point sous la souris reste fixe
// (molette) ; sinon le centre de la vue (boutons - / +).
void UIDebugVDP1::setFrameScale(double s, bool atCursor)
{
    if (!mFrameView) return;
    const double cur = mFrameView->transform().m11();
    s = std::min(std::max(s, 0.1), 128.0);
    if (cur > 0.0 && std::fabs(s - cur) > 1e-9) {
        const double f = s / cur;
        mFrameView->setTransformationAnchor(atCursor ? QGraphicsView::AnchorUnderMouse
                                                     : QGraphicsView::AnchorViewCenter);
        mFrameView->scale(f, f);
    }
    updateFrameZoomLabel();
}

void UIDebugVDP1::fitFrame()
{
    if (!mFrameView) return;
    mFrameView->resetTransform();
    if (mFrameImage.isNull()) return;
    const QSize vp = mFrameView->viewport()->size();
    const double s0 = std::min((vp.width() - 12.0) / mFrameImage.width(),
                               (vp.height() - 12.0) / mFrameImage.height());
    const double s = (s0 >= 1.0) ? std::floor(s0) : (s0 > 0.0 ? s0 : 1.0);
    mFrameView->scale(s, s);
    mFrameView->centerOn(mFrameImage.width() / 2.0, mFrameImage.height() / 2.0);
    updateFrameZoomLabel();
}

// Distance d'un point a un segment.
static double frameSegDist(const QPointF &p, const QPointF &a, const QPointF &b)
{
    const QPointF ab = b - a;
    const double len2 = ab.x() * ab.x() + ab.y() * ab.y();
    double t = 0.0;
    if (len2 > 0.0)
        t = std::min(1.0, std::max(0.0, ((p.x() - a.x()) * ab.x() + (p.y() - a.y()) * ab.y()) / len2));
    const QPointF d = p - (a + ab * t);
    return std::sqrt(d.x() * d.x() + d.y() * d.y());
}

// Commande dessinée en dernier (donc visible au-dessus) dont la FORME contient
// (x, y) : rectangle pour les sprites normaux et scaled, quadrilatere reel
// pour distorted et polygone, segments pour lignes et polylignes (tolerance
// d'environ 3 pixels ecran). Plus la simple boite englobante : un quad penche
// ou une ligne diagonale n'accrochait que du vide. -1 si aucune.
int UIDebugVDP1::commandAtFramePoint(int x, int y) const
{
    const double scale = mFrameView ? std::max(0.1, mFrameView->transform().m11()) : 1.0;
    const double tol = std::max(0.75, 3.0 / scale);
    const QPointF pt(x + 0.5, y + 0.5);
    for (int i = (int)mFrameBoxes.size() / 4 - 1; i >= 0; i--)
    {
        const int *b = &mFrameBoxes[4 * i];
        if (b[2] < b[0]) continue;
        if (pt.x() < b[0] - tol || pt.x() > b[2] + 1 + tol ||
            pt.y() < b[1] - tol || pt.y() > b[3] + 1 + tol)
            continue;
        const int t = ((size_t)i < mFrameTypes.size()) ? mFrameTypes[i] : 0;
        if (t == 0 || t == 1) {
            if (pt.x() >= b[0] && pt.x() <= b[2] + 1 && pt.y() >= b[1] && pt.y() <= b[3] + 1)
                return i;
            continue;
        }
        if ((size_t)(8 * i + 7) >= mFrameQuads.size()) continue;
        const int *q = &mFrameQuads[8 * i];
        QPointF p[4];
        for (int k = 0; k < 4; k++) p[k] = QPointF(q[2 * k] + 0.5, q[2 * k + 1] + 0.5);
        if (t == 6) {
            if (frameSegDist(pt, p[0], p[1]) <= tol) return i;
            continue;
        }
        if (t == 5 || t == 7) {
            for (int k = 0; k < 4; k++)
                if (frameSegDist(pt, p[k], p[(k + 1) & 3]) <= tol) return i;
            continue;
        }
        QPolygonF poly;
        poly << p[0] << p[1] << p[2] << p[3];
        if (poly.containsPoint(pt, Qt::OddEvenFill)) return i;
        for (int k = 0; k < 4; k++)
            if (frameSegDist(pt, p[k], p[(k + 1) & 3]) <= tol) return i;
    }
    return -1;
}

int UIDebugVDP1::commandCount() const
{
    return twCommandList->topLevelItemCount();
}

void UIDebugVDP1::on_pbVramMap_clicked()
{
    if (!mMapDlg)
    {
        mMapDlg = new QDialog(this);
        mMapDlg->setWindowTitle(QtYabause::translate("VDP1 VRAM Map"));
        mMapDlg->resize(1180, 740);
        mMapDlg->setStyleSheet(DbgStyle::sheet());

        QVBoxLayout *lay = new QVBoxLayout(mMapDlg);
        lay->setContentsMargins(16, 14, 16, 12);
        lay->setSpacing(8);

        QLabel *mapTitle = new QLabel(QtYabause::translate("VDP1 VRAM Map"), mMapDlg);
        mapTitle->setObjectName(QStringLiteral("title"));
        QLabel *mapSub = new QLabel(QtYabause::translate("What the current command list references in the 512 KB of VDP1 VRAM."), mMapDlg);
        mapSub->setObjectName(QStringLiteral("subtitle"));
        lay->addWidget(mapTitle);
        lay->addWidget(mapSub);

        QLabel *legend = new QLabel(mMapDlg);
        legend->setObjectName(QStringLiteral("metric"));
        legend->setWordWrap(true);
        legend->setTextFormat(Qt::RichText);
        QString html;
        const int types[6] = { VDP1_BLK_TABLE, VDP1_BLK_TEX4, VDP1_BLK_TEX8, VDP1_BLK_TEX16, VDP1_BLK_GOURAUD, VDP1_BLK_CLUT };
        for (int i = 0; i < 6; i++)
            html += QStringLiteral("<span style=\"background-color:%1\">&nbsp;&nbsp;&nbsp;&nbsp;</span> %2 &nbsp;&nbsp; ")
                        .arg(mapColor(types[i]).name()).arg(mapTypeName(types[i]));
        html += QStringLiteral("<span style=\"background-color:#ebebeb\">&nbsp;&nbsp;&nbsp;&nbsp;</span> not referenced &nbsp;&nbsp; "
                               "<span style=\"color:#d00000\">red outline</span> = overlapping blocks &nbsp;&nbsp; "
                               "arrows: <span style=\"color:#3c3c3c\">ASSIGN</span> <span style=\"color:#009600\">CALL</span> <span style=\"color:#c80000\">RETURN</span>");
        legend->setText(html);
        lay->addWidget(legend);

        QHBoxLayout *opts = new QHBoxLayout();
        for (int i = 0; i < 6; i++) {
            mMapCbType[i] = new QCheckBox(mapTypeName(i), mMapDlg);
            mMapCbType[i]->setChecked(true);
            mMapCbType[i]->setToolTip(QtYabause::translate("Show or hide this kind of block"));
            connect(mMapCbType[i], &QCheckBox::toggled, this, [this](bool) { refreshVramMap(); });
            opts->addWidget(mMapCbType[i]);
        }
        mMapCbArrows = new QCheckBox(QtYabause::translate("Jump arrows"), mMapDlg);
        mMapCbArrows->setChecked(true);
        mMapCbArrows->setToolTip(QtYabause::translate("Arrows between command tables when the list does not go to the next table: ASSIGN (grey), CALL (green), RETURN (red)"));
        connect(mMapCbArrows, &QCheckBox::toggled, this, [this](bool) { refreshVramMap(); });
        opts->addWidget(mMapCbArrows);
        mMapCbCost = new QCheckBox(QtYabause::translate("Color by cost"), mMapDlg);
        mMapCbCost->setToolTip(QtYabause::translate("Color blocks from green to red by the estimated cycles of the commands that use them (needs a captured frame)"));
        connect(mMapCbCost, &QCheckBox::toggled, this, [this](bool) { refreshVramMap(); });
        opts->addWidget(mMapCbCost);
        opts->addStretch(1);
        QPushButton *pbExp = new QPushButton(QtYabause::translate("Export PNG..."), mMapDlg);
        pbExp->setObjectName(QStringLiteral("flat"));
        auto mapImage = [this]() {
            QGraphicsScene *s = mMapView->scene();
            const double k = 2.0;
            QImage img(QSize((int)(s->sceneRect().width() * k), (int)(s->sceneRect().height() * k)), QImage::Format_ARGB32);
            img.fill(Qt::white);
            QPainter p(&img);
            p.setRenderHint(QPainter::Antialiasing);
            s->render(&p, QRectF(0, 0, img.width(), img.height()), s->sceneRect());
            p.end();
            return img;
        };
        connect(pbExp, &QPushButton::clicked, this, [this, mapImage]() {
            const QString fn = QFileDialog::getSaveFileName(mMapDlg, QtYabause::translate("Export VRAM map"),
                                                            QStringLiteral("vdp1_vram_map.png"), QStringLiteral("PNG (*.png)"));
            if (fn.isEmpty()) return;
            mMapInfo->setText(mapImage().save(fn) ? QtYabause::translate("Saved: ") + fn : QtYabause::translate("Could not save ") + fn);
        });
        connect(new QShortcut(QKeySequence::Copy, mMapDlg), &QShortcut::activated, this, [this, mapImage]() {
            QApplication::clipboard()->setImage(mapImage());
            mMapInfo->setText(QtYabause::translate("VRAM map copied to the clipboard."));
        });
        opts->addWidget(pbExp);
        lay->addLayout(opts);

        mMapBar = new QProgressBar(mMapDlg);
        mMapBar->setRange(0, 100);
        mMapBar->setFormat(QtYabause::translate("VRAM referenced by this command list: %p% of 512 KB"));
        mMapBar->setToolTip(QtYabause::translate("Share of the 512 KB of VDP1 VRAM covered by command tables, textures, Gouraud tables and color tables used by the list (overlaps counted once)"));
        lay->addWidget(mMapBar);

        mMapView = new QGraphicsView(mMapDlg);
        mMapView->setScene(new QGraphicsScene(mMapDlg));
        mMapView->setMouseTracking(true);
        mMapView->viewport()->setMouseTracking(true);
        mMapView->viewport()->installEventFilter(this);
        mMapView->setToolTip(QtYabause::translate("Each row is 8 KB, 1 pixel = 8 bytes. Ctrl+wheel to zoom, click a block to select its command."));
        lay->addWidget(mMapView, 1);

        mMapInfo = new QLabel(mMapDlg);
        mMapInfo->setMinimumHeight(mMapInfo->fontMetrics().height() + 4);
        lay->addWidget(mMapInfo);

        mMapSummary = new QLabel(mMapDlg);
        mMapSummary->setWordWrap(true);
        mMapSummary->setToolTip(QtYabause::translate("Only memory referenced by this command list is shown; data the game wrote without using it in this frame is not."));
        lay->addWidget(mMapSummary);
    }
    refreshVramMap();
    mMapDlg->show();
    mMapDlg->raise();
    mMapDlg->activateWindow();
}

void UIDebugVDP1::on_pbUsage_clicked()
{
    UIDebugMemUsage dlg(this);
    dlg.exec();
    // la fenetre a pu faire avancer l'emulation
    if (mStepBar) {
        mStepBar->setUsable(mLock != NULL);
        fillCommandList();
    }
}

void UIDebugVDP1::refreshVramMap()
{
    if (!mMapDlg) return;

    QGraphicsScene *sc = mMapView->scene();
    sc->clear();
    mMapSelItems.clear();
    mMapBlocks.clear();
    mMapRefs.clear();
    mMapSorted.clear();

    std::vector<Vdp1VramBlock> cb(8192);
    std::vector<Vdp1VramRef> cr(mCmdAddrs.size() * 4 + 16);
    int nrefs = 0;
    const int nb = mCmdAddrs.empty() ? 0
        : Vdp1DebugGetVramMap(mCmdAddrs.data(), (int)mCmdAddrs.size(), cb.data(), (int)cb.size(),
                              cr.data(), (int)cr.size(), &nrefs);
    for (int i = 0; i < nb; i++) {
        MapBlock b;
        b.addr = cb[i].addr; b.size = cb[i].size; b.type = cb[i].type;
        b.w = cb[i].w; b.h = cb[i].h; b.firstCmd = cb[i].firstCmd; b.refCount = cb[i].refCount; b.cost = 0;
        mMapBlocks.push_back(b);
    }
    for (int i = 0; i < nrefs; i++)
        mMapRefs.push_back(std::make_pair(cr[i].block, cr[i].cmd));
    for (int i = 0; i < nb; i++)
        mMapSorted.push_back(i);
    std::sort(mMapSorted.begin(), mMapSorted.end(), [this](int a, int b) {
        const MapBlock &x = mMapBlocks[a], &y = mMapBlocks[b];
        return (x.addr != y.addr) ? (x.addr < y.addr) : (x.type < y.type);
    });

    // Cout estime par commande, puis par bloc : table = sa propre commande ;
    // ressource = somme des commandes distinctes qui l'utilisent.
    const bool haveCost = (Vdp1DebugGetFrameRam() != 0);
    const bool costMode = mMapCbCost && mMapCbCost->isChecked() && haveCost;
    std::vector<quint32> cmdCost(mCmdAddrs.size(), 0);
    std::vector<char> cmdHas(mCmdAddrs.size(), 0);
    std::vector<int> cmdTable(mCmdAddrs.size(), -1);
    quint64 maxCost = 0;
    if (haveCost) {
        for (size_t i = 0; i < mCmdAddrs.size(); i++) {
            Vdp1CommandCost cc;
            if (Vdp1DebugGetCommandCost(mCmdAddrs[i], &cc)) { cmdCost[i] = cc.estCycles; cmdHas[i] = 1; }
        }
    }
    for (size_t i = 0; i < mMapRefs.size(); i++) {
        const int bi = mMapRefs[i].first, ci = mMapRefs[i].second;
        if (ci < 0 || ci >= (int)mCmdAddrs.size()) continue;
        if (mMapBlocks[bi].type == VDP1_BLK_TABLE) {
            if (cmdTable[ci] < 0) cmdTable[ci] = bi;
            if (ci == mMapBlocks[bi].firstCmd) mMapBlocks[bi].cost += cmdCost[ci];
        } else {
            // une commande appelee deux fois (meme adresse) n'est comptee qu'une fois
            bool dup = false;
            for (int j = 0; j < ci; j++)
                if (mCmdAddrs[j] == mCmdAddrs[ci]) { dup = true; break; }
            if (!dup) mMapBlocks[bi].cost += cmdCost[ci];
        }
    }
    for (int bi = 0; bi < nb; bi++)
        if (mMapBlocks[bi].cost > maxCost) maxCost = mMapBlocks[bi].cost;
    const auto visible = [this](int t) {
        return t < 0 || t >= 6 || !mMapCbType[t] || mMapCbType[t]->isChecked();
    };
    const auto colorOf = [&](int bi) -> QColor {
        const MapBlock &b = mMapBlocks[bi];
        if (!costMode) return mapColor(b.type);
        if (b.cost == 0 || maxCost == 0) return QColor(190, 190, 200);
        return mapHeat(std::sqrt((double)b.cost / (double)maxCost));
    };

    // Fond : zone non referencee, adresse de chaque ligne.
    sc->setSceneRect(0, 0, kMapMargin + kMapRowPx, kMapRows * kMapRowH);
    QFont mapFont(mMapView->font());
    mapFont.setPixelSize(10);
    const QFontMetrics sfm(mapFont);
    QPen sep(QColor(200, 200, 200));
    sep.setCosmetic(true);
    for (int r = 0; r < kMapRows; r++) {
        QGraphicsRectItem *bg = sc->addRect(QRectF(kMapMargin, r * kMapRowH, kMapRowPx, kMapRowH), sep, QBrush(QColor(235, 235, 235)));
        bg->setZValue(0);
        QGraphicsSimpleTextItem *lab = sc->addSimpleText(
            mapHex((quint32)r * kMapRowBytes), mapFont);
        lab->setPos(2, r * kMapRowH + 2);
        lab->setZValue(0);
    }

    // Recouvrements : balayage par adresse ; used / plus grand trou.
    std::vector<char> overlap(nb, 0);
    int overlapCount = 0;
    quint32 maxEnd = 0;
    int maxEndBlock = -1;
    quint32 used = 0, largestGap = 0, cursor = 0;
    for (size_t k = 0; k < mMapSorted.size(); k++) {
        const int bi = mMapSorted[k];
        const MapBlock &b = mMapBlocks[bi];
        if (maxEndBlock >= 0 && b.addr < maxEnd) {
            if (!overlap[bi]) { overlap[bi] = 1; overlapCount++; }
            if (!overlap[maxEndBlock]) { overlap[maxEndBlock] = 1; overlapCount++; }
        }
        if (b.addr > cursor) largestGap = std::max(largestGap, b.addr - cursor);
        const quint32 end = b.addr + b.size;
        if (end > cursor) { used += end - std::max(cursor, b.addr); cursor = end; }
        if (end > maxEnd) { maxEnd = end; maxEndBlock = bi; }
    }
    if (cursor < 0x80000) largestGap = std::max(largestGap, (quint32)0x80000 - cursor);

    // Ressources d'abord (sous les tables), puis tables regroupees en series
    // contigues et consecutives dans l'ordre d'execution.
    for (size_t k = 0; k < mMapSorted.size(); k++) {
        const MapBlock &b = mMapBlocks[mMapSorted[k]];
        if (b.type == VDP1_BLK_TABLE || !visible(b.type)) continue;
        const QColor col = colorOf(mMapSorted[k]);
        QPen pen(col.darker(160));
        pen.setCosmetic(true);
        const QVector<QRectF> rs = mapRects(b.addr, b.size);
        for (int i = 0; i < rs.size(); i++) {
            QGraphicsRectItem *it = sc->addRect(rs[i], pen, QBrush(col));
            it->setZValue(1);
            if (i == 0 && b.w > 0) {
                const QString txt = QStringLiteral("%1x%2 %3").arg(b.w).arg(b.h)
                    .arg(b.type == VDP1_BLK_TEX4 ? 4 : (b.type == VDP1_BLK_TEX8 ? 8 : 16));
                if (textWidth(sfm, txt) + 4 <= rs[i].width()) {
                    QGraphicsSimpleTextItem *t = new QGraphicsSimpleTextItem(txt, it);
                    t->setFont(mapFont);
                    t->setPos(rs[i].x() + 2, rs[i].y() + 1);
                }
            }
        }
    }
    {
        std::vector<int> tabs;
        for (size_t k = 0; k < mMapSorted.size(); k++)
            if (mMapBlocks[mMapSorted[k]].type == VDP1_BLK_TABLE && visible(VDP1_BLK_TABLE))
                tabs.push_back(mMapSorted[k]);
        for (size_t k = 0; k < tabs.size();) {
            size_t e = k;
            const QColor col = colorOf(tabs[k]);
            QPen pen(col.darker(160));
            pen.setCosmetic(true);
            while (!costMode && e + 1 < tabs.size() &&
                   mMapBlocks[tabs[e + 1]].addr == mMapBlocks[tabs[e]].addr + 0x20 &&
                   mMapBlocks[tabs[e + 1]].firstCmd == mMapBlocks[tabs[e]].firstCmd + 1)
                e++;
            const MapBlock &first = mMapBlocks[tabs[k]];
            const MapBlock &last = mMapBlocks[tabs[e]];
            const QVector<QRectF> rs = mapRects(first.addr, last.addr + last.size - first.addr);
            for (int i = 0; i < rs.size(); i++) {
                QGraphicsRectItem *it = sc->addRect(rs[i], pen, QBrush(col));
                it->setZValue(2);
                if (i == 0) {
                    const QString txt = (e == k) ? QStringLiteral("#%1").arg(first.firstCmd)
                                                 : QStringLiteral("#%1-#%2").arg(first.firstCmd).arg(last.firstCmd);
                    if (textWidth(sfm, txt) + 4 <= rs[i].width()) {
                        QGraphicsSimpleTextItem *t = new QGraphicsSimpleTextItem(txt, it);
                        t->setFont(mapFont);
                        t->setBrush(QBrush(costMode ? Qt::black : Qt::white));
                        t->setPos(rs[i].x() + 2, rs[i].y() + 1);
                    }
                }
            }
            k = e + 1;
        }
    }
    QPen red(QColor(208, 0, 0));
    red.setCosmetic(true);
    red.setWidth(2);
    for (int bi = 0; bi < nb; bi++) {
        if (!overlap[bi] || !visible(mMapBlocks[bi].type)) continue;
        const QVector<QRectF> rs = mapRects(mMapBlocks[bi].addr, mMapBlocks[bi].size);
        for (int i = 0; i < rs.size(); i++)
            sc->addRect(rs[i], red, Qt::NoBrush)->setZValue(3);
    }

    // Fleches de saut entre tables : chaque couple de commandes consecutives
    // de la liste dont la seconde n'est pas la table suivante en memoire.
    int arrows = 0;
    if (mMapCbArrows && mMapCbArrows->isChecked() && visible(VDP1_BLK_TABLE)) {
        for (size_t i = 0; i + 1 < mCmdAddrs.size() && arrows < 3000; i++) {
            if (mCmdAddrs[i + 1] == mCmdAddrs[i] + 0x20) continue;
            if (cmdTable[i] < 0 || cmdTable[i + 1] < 0) continue;
            const int lt = Vdp1DebugGetLinkType(mCmdAddrs[i]);
            const QColor ac = (lt == 2) ? QColor(0, 150, 0) : (lt == 3) ? QColor(200, 0, 0) : QColor(60, 60, 60);
            const QPointF p0 = mapRects(mCmdAddrs[i], 0x20)[0].center();
            const QPointF p1 = mapRects(mCmdAddrs[i + 1], 0x20)[0].center();
            const double off = ((i & 1) ? 1.0 : -1.0) * (30.0 + (double)(i % 5) * 12.0);
            QPainterPath path(p0);
            path.cubicTo(p0 + QPointF(off, 0), p1 + QPointF(off, 0), p1);
            QPen ap(ac);
            ap.setCosmetic(true);
            ap.setWidth(1);
            QGraphicsPathItem *pi = sc->addPath(path, ap);
            pi->setZValue(5);
            const double dx = (off > 0) ? -1.0 : 1.0;   // l'arrivee se fait horizontalement
            QPolygonF head;
            head << p1 << QPointF(p1.x() - dx * 8, p1.y() - 3.5) << QPointF(p1.x() - dx * 8, p1.y() + 3.5);
            QGraphicsPolygonItem *hi = sc->addPolygon(head, ap, QBrush(ac));
            hi->setZValue(5);
            arrows++;
        }
    }

    // Resume d'occupation.
    if (mMapBar) mMapBar->setValue((int)(100.0 * used / 0x80000 + 0.5));
    quint32 bytes[6] = { 0, 0, 0, 0, 0, 0 };
    int counts[6] = { 0, 0, 0, 0, 0, 0 };
    for (int bi = 0; bi < nb; bi++) {
        const int t = mMapBlocks[bi].type;
        if (t >= 0 && t < 6) { bytes[t] += mMapBlocks[bi].size; counts[t]++; }
    }
    QStringList parts;
    for (int t = 0; t < 6; t++)
        parts << QStringLiteral("%1: %2 (%3 KB)").arg(mapTypeName(t)).arg(counts[t]).arg(bytes[t] / 1024.0, 0, 'f', 1);
    mMapSummary->setText(parts.join(QStringLiteral("  |  ")) +
        QStringLiteral("\nReferenced: %1 KB of 512 KB (%2 %)  |  largest unreferenced gap: %3 KB  |  overlapping blocks: %4")
            .arg(used / 1024.0, 0, 'f', 1).arg(100.0 * used / 0x80000, 0, 'f', 1)
            .arg(largestGap / 1024.0, 0, 'f', 1).arg(overlapCount) +
        (arrows ? QStringLiteral("  |  jump arrows: %1").arg(arrows) : QString()) +
        (costMode ? QStringLiteral("\nCost colors: estimated cycles of the commands using the block (green = low, red = %1 cycles, square-root scale)").arg(maxCost)
                  : (mMapCbCost && mMapCbCost->isChecked() ? QStringLiteral("\nCost colors need a captured frame") : QString())));
    mMapInfo->setText(QString());

    updateMapSelection();
}

void UIDebugVDP1::updateMapSelection()
{
    if (!mMapDlg || !mMapView) return;
    QGraphicsScene *sc = mMapView->scene();
    for (size_t i = 0; i < mMapSelItems.size(); i++)
        delete mMapSelItems[i];            // retire aussi l'element de la scene
    mMapSelItems.clear();

    const int row = currentCommandRow();
    if (row < 0) return;

    QPen back(QColor(0, 0, 0, 220));
    back.setCosmetic(true);
    back.setWidth(5);
    QPen pink(QColor(255, 0, 255));
    pink.setCosmetic(true);
    pink.setWidth(3);
    QRectF target;
    bool haveTarget = false;
    for (size_t i = 0; i < mMapRefs.size(); i++) {
        if (mMapRefs[i].second != row) continue;
        const MapBlock &b = mMapBlocks[mMapRefs[i].first];
        const QVector<QRectF> rs = mapRects(b.addr, b.size);
        for (int k = 0; k < rs.size(); k++) {
            const QRectF r = rs[k].adjusted(-1, -1, 1, 1);
            QGraphicsRectItem *a = sc->addRect(r, back, Qt::NoBrush);
            a->setZValue(10);
            QGraphicsRectItem *p = sc->addRect(r, pink, Qt::NoBrush);
            p->setZValue(11);
            mMapSelItems.push_back(a);
            mMapSelItems.push_back(p);
            if (!haveTarget) { target = r; haveTarget = true; }
        }
    }
    if (haveTarget)
        mMapView->ensureVisible(target, 20, 40);
}

int UIDebugVDP1::currentCommandRow() const
{
    QTreeWidgetItem *cur = twCommandList->currentItem();
    return cur ? twCommandList->indexOfTopLevelItem(cur) : -1;
}

QString UIDebugVDP1::commandName(int row) const
{
    QTreeWidgetItem *it = (row >= 0) ? twCommandList->topLevelItem(row) : nullptr;
    return it ? it->text(kColCmd) : QString();
}

QString UIDebugVDP1::commandJump(int row) const
{
    QTreeWidgetItem *it = (row >= 0) ? twCommandList->topLevelItem(row) : nullptr;
    return it ? it->text(kColJump) : QString();
}

// currentItemChanged plutôt que itemSelectionChanged : l'élément courant est
// passé en argument, il ne dépend pas de l'ordre dans lequel le modèle de
// sélection met à jour la sélection puis l'élément courant.
void UIDebugVDP1::on_twCommandList_currentItemChanged(QTreeWidgetItem *current, QTreeWidgetItem *)
{
    if (current)
        syncOnVdp1Entry(twCommandList->indexOfTopLevelItem(current));
}

void UIDebugVDP1::on_pbSaveRawSprite_clicked()
{
    const QString answer = CommonDialogs::getSaveFileName(
        QString(), 
        QtYabause::translate("Save Raw Data"), 
        "*.bin");

    if (!answer.isEmpty() && vdp1RawTexture) {
        QFile outputFile(answer);
        if (outputFile.open(QIODevice::WriteOnly)) {
            outputFile.write((const char*)vdp1RawTexture, vdp1RawNumBytes);
            outputFile.close();
        }
    }
}

// ============================================================
//  Edition : l'editeur graphique s'ouvre sur le sprite selectionne (ou sur
//  la liste des sprites si la commande n'en est pas un). Il travaille sur la
//  meme memoire que ce dialogue (instantane pris au debut du trace) et y
//  recopie ses edits, d'ou le rafraichissement au retour.
// ============================================================
void UIDebugVDP1::on_pbEditSprite_clicked()
{
    const int row = currentCommandRow();
    {
        UIDebugGfxEditor ed(this);
        if (row >= 0 && row < (int)mCmdAddrs.size() && mCurIsSprite)
            ed.openSpriteCommand(mCmdAddrs[row]);
        ed.exec();
    }
    // L'editeur peut avoir fait tourner le jeu : la liste a change.
    fillCommandList();
}

void UIDebugVDP1::on_pbSaveEdits_clicked()
{
    UIEditsExport dlg(this);
    dlg.exec();
    syncOnVdp1Entry(currentCommandRow());
}

void UIDebugVDP1::on_pbRevertEdits_clicked()
{
    if (VdpEditCount(-1) == 0)
        return;
    if (QMessageBox::question(this, QtYabause::translate("Revert all edits"),
            QtYabause::translate("Put every original graphic and color back and forget all %1 edit(s)?")
                .arg(VdpEditCount(-1)), QMessageBox::Yes | QMessageBox::No, QMessageBox::No) != QMessageBox::Yes)
        return;
    VdpEditRevertAll();
    syncOnVdp1Entry(currentCommandRow());
}

void UIDebugVDP1::on_pbSaveBitmap_clicked()
{
    const QString s = CommonDialogs::getSaveFileName(
        QString(), 
        QtYabause::translate("Save Bitmap"), 
        "*.png;;*.bmp");

    if (!s.isEmpty() && !currentTextureImage.isNull()) {
        // Réutilise l'image déjà affichée (voir syncOnVdp1Entry) au lieu de
        // reconvertir vdp1texture indépendamment : les deux ne peuvent plus
        // diverger, et ça n'exige plus vdp1texture (qui pourrait déjà avoir
        // été libéré) pour rester valide.
        if (!currentTextureImage.save(s))
            CommonDialogs::error(QtYabause::translate("An error occured while writing file."));
    }
}

void UIDebugVDP1::on_pbNextButton_clicked()
{
    if (mLock) {
        // Désactiver le bouton pendant l'exécution pour éviter les
        // double-clics (même précaution que UIDebugVDP2::on_pbNextButton_clicked)
        pbNextButton->setEnabled(false);
        QApplication::setOverrideCursor(Qt::WaitCursor);

        mLock->step();
        fillCommandList();
        if (mStepBar) mStepBar->setUsable(true);

        QApplication::restoreOverrideCursor();
        pbNextButton->setEnabled(true);
    }
}

// ============================================================
//  on_pbExportDebugInfo_clicked
//  Sauvegarde dans un unique fichier .txt : les registres VDP1, le résumé
//  de la table de commandes, la liste complète des commandes (jump list +
//  liste détaillée), et le détail de la commande actuellement sélectionnée.
//  Miroir de UIDebugVDP2Viewer::on_pbExportDebugInfo_clicked().
// ============================================================
void UIDebugVDP1::on_pbExportDebugInfo_clicked()
{
    // S'assurer que les registres affichés sont à jour avant export
    updateVdp1Registers();

    const QString suggested = QString("vdp1_debug_%1.txt")
        .arg(QDateTime::currentDateTime().toString("yyyyMMdd_hhmmss"));

    QString s = CommonDialogs::getSaveFileName(suggested,
        QtYabause::translate("Choose a location for the text file"),
        QtYabause::translate("Text files (*.txt)"));
    if (s.isEmpty())
        return;

    // Certains dialogues natifs n'ajoutent pas automatiquement l'extension
    // du filtre sélectionné : on la garantit nous-mêmes.
    if (!s.endsWith(".txt", Qt::CaseInsensitive))
        s += ".txt";

    QFile f(s);
    if (!f.open(QIODevice::WriteOnly | QIODevice::Text | QIODevice::Truncate)) {
        CommonDialogs::error(QtYabause::translate("An error occured while writing file."));
        return;
    }

    QTextStream ts(&f);
#if QT_VERSION < QT_VERSION_CHECK(6, 0, 0)
    ts.setCodec("UTF-8");
#endif

    ts << "Yabause VDP1 Debug Export\n";
    ts << "Generated: " << QDateTime::currentDateTime().toString(Qt::ISODate) << "\n";
    ts << "==================================================\n\n";

    ts << "########## VDP1 REGISTERS ##########\n\n";
    ts << pteVdp1Regs->toPlainText() << "\n\n";

    ts << "########## SUMMARY ##########\n\n";
    ts << lVDP1Info->text() << "\n\n";

    const int n = commandCount();
    ts << "########## COMMAND LIST (" << n << " entries) ##########\n\n";
    for (int i = 0; i < n; ++i) {
        const QString name = commandName(i);
        const QString raw  = commandJump(i);
        ts << "[" << i << "] " << name;
        if (!raw.isEmpty())
            ts << "  -  " << raw;
        ts << "\n";
    }
    ts << "\n";

    /* Raw dump of the head of the VDP1 command table. The decoded list above
       follows the JP field and therefore stops at the first END, which hides
       the case where a game leaves a "draw nothing" stub at address 0 while
       the real list it used to build sits further on -- or is simply absent.
       0xC0 = six 32-byte command tables, the size of a typical FMV list
       (system clip, user clip, local coords, background sprite, frame sprite,
       draw end). */
    ts << "########## VDP1 RAM 0x00000-0x00200 et 0x01000-0x010C0 (raw) ##########\n\n";
    // Même mémoire que la liste affichée : l'instantané pris au début du
    // tracé s'il existe, la VRAM vivante sinon.
    u8 *dumpRam = Vdp1DebugGetRam();
    ts << (Vdp1DebugGetFrameRam() ? "Source: VRAM captured at draw start\n\n"
                                  : "Source: live VRAM\n\n");
    if (dumpRam) {
        /* Deux fenetres : la tete de liste, et 0x1000 -- la cible du stub
           "call" que le jeu depose parfois en 0x00000. Sans la seconde on ne
           peut pas dire si la liste reelle vit la-bas ou si l'adresse ne
           contient qu'un END. */
        /* first window widened to 0x200 (16 command tables): lists with
           more than six commands (Zero Divide title menu: 5 sprites after
           the clipping/local commands) were cut before their sprites. */
        static const u32 kWindows[2] = { 0x00000, 0x01000 };
        static const u32 kSizes[2] = { 0x200, 0xC0 };
        for (int w = 0; w < 2; w++) {
        for (u32 a = kWindows[w]; a < kWindows[w] + kSizes[w]; a += 16) {
            ts << QString("%1  ").arg(a, 5, 16, QChar('0')).toUpper();
            for (int i = 0; i < 16; i += 2)
                ts << QString("%1 ").arg(T1ReadWord(dumpRam, a + i),
                                         4, 16, QChar('0')).toUpper();
            if ((a & 0x1F) == 0) {
                u16 ctrl = T1ReadWord(dumpRam, a);
                ts << "  <- cmd @" << QString("%1").arg(a, 5, 16, QChar('0')).toUpper();
                if (ctrl & 0x8000)
                    ts << "  END";
                else {
                    const char *jp;
                    switch ((ctrl >> 12) & 3) {
                        case 0:  jp = "next";   break;
                        case 1:  jp = "assign"; break;
                        case 2:  jp = "call";   break;
                        default: jp = "return"; break;
                    }
                    ts << QString("  type=%1 JP=%2")
                            .arg(ctrl & 0xF, 1, 16).toUpper()
                            .arg(QString::fromLatin1(jp));
                }
            }
            ts << "\n";
        }
        if (w == 0) ts << "\n";
        }
        ts << "\nEach command table is 0x20 bytes: CMDCTRL CMDLINK CMDPMOD CMDCOLR\n"
              "CMDSRCA CMDSIZE CMDXA CMDYA CMDXB CMDYB CMDXC CMDYC CMDXD CMDYD\n"
              "CMDGRDA (dummy). CMDCTRL bit15 = END, bits 13-12 = JP\n"
              "(0 next, 1 assign, 2 call, 3 return), bits 3-0 = command type.\n\n";
    } else {
        ts << "VDP1 RAM is NULL.\n\n";
    }

    const int cur = currentCommandRow();
    ts << "########## SELECTED COMMAND DETAIL";
    if (cur >= 0)
        ts << " (#" << cur << ")";
    ts << " ##########\n\n";
    ts << pteCommandInfo->toPlainText() << "\n";

    ts.flush();
    f.close();

    if (f.error() != QFile::NoError)
        CommonDialogs::error(QtYabause::translate("An error occured while writing file."));
}
