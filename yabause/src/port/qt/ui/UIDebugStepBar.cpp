/*  Barre de pas du debogueur (voir UIDebugStepBar.h). */

#include "UIDebugStepBar.h"
#include "../QtYabause.h"
#include "UIDebugStyle.h"

#include <QPushButton>
#include <QComboBox>
#include <QSpinBox>
#include <QLabel>
#include <QHBoxLayout>
#include <QVBoxLayout>
#include <QFont>
#include <QString>
#include <QVariant>
#include <QStringList>
#include <QApplication>
#include <QFrame>
#include <QGridLayout>
#include <QMouseEvent>
#include <QToolTip>
#include <QPainter>
#include <QPainterPath>

#include <stdlib.h>

#include "yabause.h"
#include "memory.h"
#include "movie.h"
#include "scu.h"
#include "vdp1.h"
#include "vdp2.h"
#include "sh2core.h"

namespace {

QString tr_(const char *s) { return QtYabause::translate(QString::fromLatin1(s)); }

// Le coeur est initialise (un jeu est charge) : sinon aucun pas n'est possible.
bool coreReady()
{
    return MSH2 != NULL && yabsys.MaxLineCount > 0;
}

QString fmtBytes(unsigned n)
{
    if (n >= 1024) return QStringLiteral("%1 KB").arg(n / 1024.0, 0, 'f', 1);
    return QStringLiteral("%1 B").arg(n);
}

} // namespace

// ===========================================================================
//  DebugStepper
// ===========================================================================
DebugStepper &DebugStepper::instance()
{
    static DebugStepper s;
    return s;
}

void DebugStepper::attach()
{
    mAttached++;
}

void DebugStepper::detach()
{
    if (mAttached > 0) mAttached--;
    if (mAttached == 0) {
        // l'emulation doit repartir d'une frontiere d'image
        finishFrame();
        mHist.clear();
        mFrame = 0;
        mActivity = Activity();
        mLastFrameCount = 0xFFFFFFFFu;
    }
}

int DebugStepper::position() const { return YabauseSliceGetPosition(); }
int DebugStepper::length() const { return YabauseSliceGetLength(); }
int DebugStepper::perLine() const { return YabauseSliceDecilinesPerLine(); }

bool DebugStepper::backBlockedByMovie() const { return MovieIsActive() != 0; }

const DebugStepper::Snap *DebugStepper::findSnap(int frame) const
{
    for (size_t i = 0; i < mHist.size(); i++)
        if (mHist[i].frame == frame) return &mHist[i];
    return nullptr;
}

bool DebugStepper::canGoBack() const
{
    if (backBlockedByMovie()) return false;
    const int target = YabauseSliceIsMidFrame() ? mFrame : mFrame - 1;
    return findSnap(target) != nullptr;
}

void DebugStepper::synced()
{
    mLastFrameCount = (unsigned)yabsys.frame_count;
    mLastMid = YabauseSliceIsMidFrame() != 0;
}

void DebugStepper::revalidate()
{
    if (!coreReady()) return;
    if ((unsigned)yabsys.frame_count != mLastFrameCount) {
        // l'emulation a avance sans nous : les etats gardes ne decrivent plus
        // la suite
        mHist.clear();
        mFrame = 0;
        mActivity = Activity();
        synced();
    } else if (mLastMid && !YabauseSliceIsMidFrame()) {
        // l'image en cours a ete terminee ailleurs (Next Frame, reprise de l'emulation)
        mFrame++;
        synced();
    }
}

void DebugStepper::trim()
{
    const size_t budget = (size_t)512 * 1024 * 1024;
    size_t total = 0;
    for (size_t i = 0; i < mHist.size(); i++) total += (size_t)mHist[i].data.size();
    while (!mHist.empty() && ((int)mHist.size() > mMaxEntries || total > budget)) {
        total -= (size_t)mHist.front().data.size();
        mHist.pop_front();
    }
}

void DebugStepper::pushSnapshot()
{
    void *buf = NULL;
    size_t size = 0;
    MovieStateSetLight(1);
    const int status = YabSaveStateBuffer(&buf, &size);
    MovieStateSetLight(0);
    if (status != 0 || buf == NULL || size == 0 || size > 0x7FFFFFFFu) {
        free(buf);
        return;
    }
    // les etats d'images egales ou posterieures ne sont plus l'avenir de celui-ci
    while (!mHist.empty() && mHist.back().frame >= mFrame) mHist.pop_back();
    Snap s;
    s.frame = mFrame;
    s.data = QByteArray(static_cast<const char *>(buf), (int)size);
    free(buf);
    mHist.push_back(s);
    trim();
}

bool DebugStepper::loadSnap(const Snap &s)
{
    MovieStateSetLight(1);
    const int status = YabLoadStateBuffer(s.data.constData(), (size_t)s.data.size());
    MovieStateSetLight(0);
    if (status != 0) {
        mWhy = tr_("Loading the saved state failed.");
        mHist.clear();
        return false;
    }
    mSkipSnap = true;
    return true;
}

bool DebugStepper::runToAbs(int pos)
{
    const bool mid = YabauseSliceIsMidFrame() != 0;
    const int cur = position();
    if (pos < cur) { mWhy = tr_("Cannot run backwards from here."); return false; }
    if (pos == cur) return true;
    if (!mid) {
        // debut d'image : on garde l'etat pour pouvoir revenir
        if (mSkipSnap) mSkipSnap = false;
        else pushSnapshot();
    }
    YabauseSliceRunTo(pos);
    if (!YabauseSliceIsMidFrame()) mFrame++;   // l'image est terminee
    return true;
}

void DebugStepper::finishFrame()
{
    if (coreReady() && YabauseSliceIsMidFrame()) runToAbs(length());
    synced();
}

bool DebugStepper::gotoCoord(int frame, int pos)
{
    if (frame == mFrame && pos >= position())
        return runToAbs(pos);
    const Snap *found = findSnap(frame);
    if (found == nullptr) {
        mWhy = tr_("No saved state for that frame: step forward with this bar first (or raise the history size).");
        return false;
    }
    const Snap s = *found;       // copie : le ring ne bouge pas pendant le rejeu
    finishFrame();
    if (!loadSnap(s)) return false;
    mFrame = frame;
    return runToAbs(pos);
}

bool DebugStepper::timed(bool forward, const std::function<bool()> &move)
{
    mWhy.clear();
    if (!coreReady()) { mWhy = tr_("No game is running."); return false; }
    revalidate();
    ScuBusFrame a, b;
    ScuDebugGetBusCurrent(&a);
    const bool ok = move();
    ScuDebugGetBusCurrent(&b);
    if (ok) {
        Activity act;
        if (!forward) {
            act.kind = Activity::Back;
        } else if (b.cycles < a.cycles) {
            act.kind = Activity::Crossed;     // VBlank-IN : les compteurs ont ete remis a zero
        } else if (b.cycles == a.cycles) {
            act.kind = Activity::Idle;
        } else {
            act.kind = Activity::Forward;
            act.cycles = b.cycles - a.cycles;
            for (int i = 0; i < 3; i++) act.dmaBytes[i] = b.dmaBytes[i] - a.dmaBytes[i];
            act.cpuHeld = b.cpuBusHeld - a.cpuBusHeld;
            act.vdp1Held = b.vdp1Held - a.vdp1Held;
            act.dsp = b.dspCycles - a.dspCycles;
            act.shDmaBytes[0] = b.shDmaBytes[0][0] - a.shDmaBytes[0][0];
            act.shDmaBytes[1] = b.shDmaBytes[0][1] - a.shDmaBytes[0][1];
            act.shDmaBytes[2] = b.shDmaBytes[1][0] - a.shDmaBytes[1][0];
            act.shDmaBytes[3] = b.shDmaBytes[1][1] - a.shDmaBytes[1][1];
        }
        mActivity = act;
    }
    synced();
    return ok;
}

bool DebugStepper::stepForward(int n)
{
    return timed(true, [this, n]() {
        const int len = length();
        int p = position() + (n < 1 ? 1 : n);
        if (p > len) p = len;
        return runToAbs(p);
    });
}

bool DebugStepper::stepBackward(int n)
{
    return timed(false, [this, n]() {
        if (backBlockedByMovie()) { mWhy = tr_("Stepping back is not available while an input movie is loaded."); return false; }
        const int len = length();
        int f = mFrame;
        int p = position() - (n < 1 ? 1 : n);
        while (p < 0) { f--; p += len; }
        if (!mHist.empty() && f < mHist.front().frame) { f = mHist.front().frame; p = 0; }
        return gotoCoord(f, p);
    });
}

bool DebugStepper::frameForward()
{
    return timed(true, [this]() { return runToAbs(length()); });
}

bool DebugStepper::frameBackward()
{
    return timed(false, [this]() {
        if (backBlockedByMovie()) { mWhy = tr_("Stepping back is not available while an input movie is loaded."); return false; }
        int f = YabauseSliceIsMidFrame() ? mFrame : mFrame - 1;
        if (!mHist.empty() && f < mHist.front().frame) f = mHist.front().frame;
        return gotoCoord(f, 0);
    });
}

bool DebugStepper::goTo(int line, int step)
{
    const bool fwd = true;
    return timed(fwd, [this, line, step]() {
        const int len = length();
        int p = line * perLine() + step;
        if (p < 0) p = 0;
        if (p > len) p = len;
        if (p >= position()) return runToAbs(p);
        if (backBlockedByMovie()) { mWhy = tr_("Stepping back is not available while an input movie is loaded."); return false; }
        return gotoCoord(mFrame, p);
    });
}

bool DebugStepper::runToEvent(int ev)
{
    return timed(true, [this, ev]() {
        int pos = YabauseSliceNextEvent(ev);
        if (pos < 0) {
            // plus d'evenement de ce genre dans l'image : celui de la suivante
            finishFrame();
            pos = YabauseSliceNextEvent(ev);
            if (pos < 0) { mWhy = tr_("No such event in this video mode."); return false; }
        }
        return runToAbs(pos);
    });
}

DebugStepper::Status DebugStepper::status() const
{
    Status st;
    st.frame = mFrame;
    st.perLine = perLine();
    st.len = length() > 0 ? length() : 1;
    st.pos = position();
    st.mid = YabauseSliceIsMidFrame() != 0;
    st.line = st.mid ? st.pos / st.perLine : 0;
    st.step = st.mid ? st.pos % st.perLine : 0;
    st.maxLines = yabsys.MaxLineCount;
    st.vblankLine = yabsys.VBlankLineCount;
    if (Vdp2Regs != NULL) {
        st.vblank = (Vdp2Regs->TVSTAT & 0x0008) != 0;
        st.hblank = (Vdp2Regs->TVSTAT & 0x0004) != 0;
    }
    st.vdp1Drawing = ((Vdp1External.status & VDP1_STATUS_MASK) == VDP1_STATUS_RUNNING);
    if (Vdp1Regs != NULL) {
        st.cef = (Vdp1Regs->EDSR >> 1) & 1;
        st.bef = Vdp1Regs->EDSR & 1;
    }
    st.history = (int)mHist.size();
    return st;
}

// ===========================================================================
//  Frise : une image entiere (de la ligne 0 a la derniere), zone de VBlank
//  teintee, repere de position, clic = aller a cet endroit.
// ===========================================================================
class StepTimeline : public QWidget
{
public:
    explicit StepTimeline(QWidget *parent)
        : QWidget(parent)
    {
        setMouseTracking(true);
        setFixedHeight(22);
        setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Fixed);
        setCursor(Qt::PointingHandCursor);
    }
    std::function<void(int, int)> onPick;   // ligne, pas

    void setStatus(const DebugStepper::Status &s)
    {
        mS = s;
        update();
    }

protected:
    QRectF trackRect() const { return QRectF(8, 5, width() - 16, 12); }

    int posAt(int x) const
    {
        const QRectF tr = trackRect();
        double t = (x - tr.left()) / tr.width();
        if (t < 0.0) t = 0.0;
        if (t > 1.0) t = 1.0;
        int p = (int)(t * (mS.len - 1) + 0.5);
        return p < 0 ? 0 : p;
    }

    void paintEvent(QPaintEvent *) override
    {
        QPainter p(this);
        p.setRenderHint(QPainter::Antialiasing);
        const QRectF tr = trackRect();
        const double len = mS.len > 0 ? (double)mS.len : 1.0;
        const QColor hl = palette().color(QPalette::Highlight);
        QPainterPath clip;
        clip.addRoundedRect(tr, 8, 8);

        p.setPen(Qt::NoPen);
        p.setBrush(DbgStyle::track(this));
        p.drawPath(clip);

        p.save();
        p.setClipPath(clip);
        double xv = tr.right();
        if (mS.vblankLine > 0 && mS.vblankLine < mS.maxLines) {
            xv = tr.left() + tr.width() * ((double)mS.vblankLine * mS.perLine / len);
            p.setBrush(QColor(217, 150, 43, 90));
            p.drawRect(QRectF(xv, tr.top(), tr.right() - xv, tr.height()));
        }
        const double cur = tr.left() + tr.width() * ((double)mS.pos / len);
        if (cur > tr.left()) {
            p.setBrush(QColor(hl.red(), hl.green(), hl.blue(), 150));
            p.drawRect(QRectF(tr.left(), tr.top(), cur - tr.left(), tr.height()));
        }
        p.restore();

        // repere de position
        p.setPen(QPen(hl, 2));
        p.drawLine(QPointF(cur, tr.top() - 3), QPointF(cur, tr.bottom() + 3));
    }

    void mouseMoveEvent(QMouseEvent *e) override
    {
        const int pos = posAt(e->pos().x());
        const int per = mS.perLine > 0 ? mS.perLine : 18;
        QToolTip::showText(e->globalPos(),
                           QStringLiteral("line %1, step %2 (click to go there)").arg(pos / per).arg(pos % per), this);
    }

    void mousePressEvent(QMouseEvent *e) override
    {
        if (e->button() != Qt::LeftButton || !onPick) return;
        const int pos = posAt(e->pos().x());
        const int per = mS.perLine > 0 ? mS.perLine : 18;
        onPick(pos / per, pos % per);
    }

private:
    DebugStepper::Status mS;
};

// ===========================================================================
//  UIDebugStepBar
// ===========================================================================
UIDebugStepBar::UIDebugStepBar(QWidget *parent)
    : QWidget(parent)
{
    DebugStepper::instance().attach();
    DebugStepper::instance().revalidate();
    buildUi();
    refresh();
}

UIDebugStepBar::~UIDebugStepBar()
{
    DebugStepper::instance().detach();
}

void UIDebugStepBar::buildUi()
{
    setStyleSheet(DbgStyle::sheet());
    QVBoxLayout *outer = new QVBoxLayout(this);
    outer->setContentsMargins(0, 0, 0, 0);

    QFrame *card = new QFrame(this);
    card->setObjectName(QStringLiteral("card"));
    outer->addWidget(card);
    QVBoxLayout *v = new QVBoxLayout(card);
    v->setContentsMargins(12, 8, 12, 8);
    v->setSpacing(6);

    // ---- Transport + pastilles d'etat ----
    QHBoxLayout *r1 = new QHBoxLayout();
    r1->setSpacing(6);
    const QSize isz(14, 14);
    pbFrameBack = new QPushButton(DbgStyle::icon(0, this), tr_("Frame"), this);
    pbFrameBack->setToolTip(tr_("Go back to the start of the current frame (or of the previous one when already there)"));
    pbBack = new QPushButton(DbgStyle::icon(1, this), tr_("Step"), this);
    pbBack->setToolTip(tr_("Go back by the chosen amount: the state saved at the start of the frame is reloaded and replayed. Hold to repeat."));
    pbFwd = new QPushButton(DbgStyle::icon(2, this), tr_("Step"), this);
    pbFwd->setToolTip(tr_("Run the chosen amount of emulated time. Hold to repeat."));
    pbFrameFwd = new QPushButton(DbgStyle::icon(3, this), tr_("Frame"), this);
    pbFrameFwd->setToolTip(tr_("Run to the end of the current frame (a whole frame when at a frame boundary)"));
    QPushButton *all[4] = { pbFrameBack, pbBack, pbFwd, pbFrameFwd };
    for (int i = 0; i < 4; i++) {
        all[i]->setObjectName(QStringLiteral("flat"));
        all[i]->setIconSize(isz);
    }
    pbFwd->setLayoutDirection(Qt::RightToLeft);        // icone a droite du texte
    pbFrameFwd->setLayoutDirection(Qt::RightToLeft);
    pbBack->setAutoRepeat(true);
    pbFwd->setAutoRepeat(true);
    pbBack->setAutoRepeatDelay(400);
    pbFwd->setAutoRepeatDelay(400);
    pbBack->setAutoRepeatInterval(150);
    pbFwd->setAutoRepeatInterval(150);

    sbCount = new QSpinBox(this);
    sbCount->setRange(1, 999);
    sbCount->setValue(1);
    sbCount->setToolTip(tr_("How many units per step"));
    cbUnit = new QComboBox(this);
    cbUnit->addItem(tr_("1/18 line"), 1);
    cbUnit->addItem(tr_("line"), -1);          // -1 : une ligne entiere (nombre de pas par ligne)
    cbUnit->addItem(tr_("8 lines"), -8);
    cbUnit->addItem(tr_("32 lines"), -32);
    cbUnit->setToolTip(tr_("Unit of a step. The emulation runs the SH-2s, SCU, SMPC and CD block in slices of 1/18 of a line."));

    r1->addWidget(pbFrameBack);
    r1->addWidget(pbBack);
    r1->addWidget(sbCount);
    r1->addWidget(cbUnit);
    r1->addWidget(pbFwd);
    r1->addWidget(pbFrameFwd);
    // Position et historique sur la meme ligne que le transport.
    lPos = new QLabel(this);
    QFont bold = lPos->font();
    bold.setBold(true);
    lPos->setFont(bold);
    lHist = new QLabel(this);
    lHist->setObjectName(QStringLiteral("subtitle"));
    r1->addSpacing(10);
    r1->addWidget(lPos);
    r1->addStretch(1);
    r1->addWidget(lHist);
    chVBlank = DbgStyle::chip(QStringLiteral("VBLANK"), this);
    chHBlank = DbgStyle::chip(QStringLiteral("HBLANK"), this);
    chVdp1 = DbgStyle::chip(QStringLiteral("VDP1"), this);
    chEdsr = DbgStyle::chip(QStringLiteral("EDSR"), this);
    chVBlank->setToolTip(tr_("TVSTAT.VBLANK"));
    chHBlank->setToolTip(tr_("TVSTAT.HBLANK"));
    chEdsr->setToolTip(tr_("VDP1 EDSR: CEF = drawing finished, BEF = drawing ended with the frame buffer swapped"));
    r1->addWidget(chVBlank);
    r1->addWidget(chHBlank);
    r1->addWidget(chVdp1);
    r1->addWidget(chEdsr);
    v->addLayout(r1);

    timeline = new StepTimeline(this);
    timeline->setMinimumWidth(180);
    timeline->onPick = [this](int line, int step) {
        if (mUsable) moved(DebugStepper::instance().goTo(line, step));
    };

    // ---- Sauts ----
    QHBoxLayout *r2 = new QHBoxLayout();
    r2->setSpacing(6);
    r2->addWidget(timeline, 1);                  // la frise occupe la place restante
    r2->addSpacing(8);
    r2->addWidget(new QLabel(tr_("Go to line"), this));
    sbLine = new QSpinBox(this);
    sbLine->setRange(0, 400);
    r2->addWidget(sbLine);
    r2->addWidget(new QLabel(tr_("step"), this));
    sbStep = new QSpinBox(this);
    sbStep->setRange(0, 17);
    r2->addWidget(sbStep);
    pbGoTo = new QPushButton(tr_("Go"), this);
    pbGoTo->setObjectName(QStringLiteral("flat"));
    pbGoTo->setToolTip(tr_("Move to that position of the current frame (back if needed)"));
    r2->addWidget(pbGoTo);
    r2->addSpacing(18);
    r2->addWidget(new QLabel(tr_("Run past"), this));
    cbEvent = new QComboBox(this);
    cbEvent->addItem(tr_("HBlank-OUT (start of a visible line)"), 0);
    cbEvent->addItem(tr_("HBlank-IN"), 1);
    cbEvent->addItem(tr_("VBlank-IN"), 2);
    cbEvent->addItem(tr_("VBlank-OUT (start of VDP1 drawing)"), 3);
    cbEvent->setCurrentIndex(2);
    r2->addWidget(cbEvent);
    pbEvent = new QPushButton(tr_("Run"), this);
    pbEvent->setObjectName(QStringLiteral("accent"));
    pbEvent->setToolTip(tr_("Run until just after the step that raises the event (next one after the current position)"));
    r2->addWidget(pbEvent);
    v->addLayout(r2);

    // ---- Activite du dernier deplacement ----
    metricsBox = new QWidget(this);
    QGridLayout *g = new QGridLayout(metricsBox);
    g->setContentsMargins(0, 0, 0, 0);
    g->setSpacing(6);
    static const char *titles[8] = { "SH-2 cycles", "SCU DMA L0", "SCU DMA L1", "SCU DMA L2",
                                     "CPU bus held", "VDP1 blocked", "SCU DSP", "SH-2 DMAC" };
    for (int i = 0; i < 8; i++) {
        QLabel *m = new QLabel(metricsBox);
        m->setObjectName(QStringLiteral("metric"));
        m->setTextFormat(Qt::RichText);
        m->setProperty("title", QString::fromLatin1(titles[i]));
        g->addWidget(m, i / 4, i % 4);
        mMetrics.push_back(m);
    }
    for (int c = 0; c < 4; c++) g->setColumnStretch(c, 1);
    v->addWidget(metricsBox);
    lNote = new QLabel(this);
    lNote->setWordWrap(true);
    v->addWidget(lNote);

    connect(pbFwd, &QPushButton::clicked, this, [this]() { if (mUsable) moved(DebugStepper::instance().stepForward(stepSize())); });
    connect(pbBack, &QPushButton::clicked, this, [this]() { if (mUsable) moved(DebugStepper::instance().stepBackward(stepSize())); });
    connect(pbFrameFwd, &QPushButton::clicked, this, [this]() { if (mUsable) moved(DebugStepper::instance().frameForward()); });
    connect(pbFrameBack, &QPushButton::clicked, this, [this]() { if (mUsable) moved(DebugStepper::instance().frameBackward()); });
    connect(pbGoTo, &QPushButton::clicked, this, [this]() { if (mUsable) moved(DebugStepper::instance().goTo(sbLine->value(), sbStep->value())); });
    connect(pbEvent, &QPushButton::clicked, this, [this]() {
        if (mUsable) moved(DebugStepper::instance().runToEvent(cbEvent->currentData().toInt()));
    });
}

int UIDebugStepBar::stepSize() const
{
    const int unit = cbUnit->currentData().toInt();
    const int per = (unit > 0) ? unit : (-unit) * DebugStepper::instance().perLine();
    return sbCount->value() * per;
}

void UIDebugStepBar::setUsable(bool usable)
{
    mUsable = usable;
    if (usable) DebugStepper::instance().revalidate();
    refresh();
}

void UIDebugStepBar::refresh()
{
    DebugStepper &st = DebugStepper::instance();
    const DebugStepper::Status s = st.status();

    lPos->setText(s.mid
        ? QStringLiteral("Frame #%1   line %2 / %3   step %4 / %5").arg(s.frame).arg(s.line).arg(s.maxLines).arg(s.step).arg(s.perLine)
        : QStringLiteral("Frame #%1   %2").arg(s.frame).arg(tr_("at the frame boundary (next frame not started)")));
    lHist->setText(QStringLiteral("%1 saved state(s)").arg(s.history));
    timeline->setStatus(s);

    DbgStyle::setTone(chVBlank, s.vblank ? "warn" : "off");
    DbgStyle::setTone(chHBlank, s.hblank ? "info" : "off");
    chVdp1->setText(s.vdp1Drawing ? QStringLiteral("VDP1 drawing") : QStringLiteral("VDP1 idle"));
    DbgStyle::setTone(chVdp1, s.vdp1Drawing ? "ok" : "off");
    chEdsr->setText(QStringLiteral("CEF %1  BEF %2").arg(s.cef).arg(s.bef));
    DbgStyle::setTone(chEdsr, "off");

    // activite du dernier deplacement
    const DebugStepper::Activity &a = st.activity();
    QString note;
    bool showMetrics = false;
    switch (a.kind) {
    case DebugStepper::Activity::Forward: showMetrics = true; break;
    case DebugStepper::Activity::Back:
        note = tr_("Went back: the state was reloaded at the start of the frame and replayed."); break;
    case DebugStepper::Activity::Crossed:
        note = tr_("VBlank-IN was crossed: the bus counters restarted, no difference to show."); break;
    case DebugStepper::Activity::Idle:
        note = tr_("No SH-2 time elapsed."); break;
    default: break;
    }
    metricsBox->setVisible(showMetrics);
    if (showMetrics) {
        QString vals[8];
        vals[0] = QStringLiteral("+%1").arg(a.cycles);
        for (int i = 0; i < 3; i++) vals[1 + i] = fmtBytes(a.dmaBytes[i]);
        vals[4] = QStringLiteral("%1 cycles").arg(a.cpuHeld);
        vals[5] = QStringLiteral("%1 cycles").arg(a.vdp1Held);
        vals[6] = QStringLiteral("%1 cycles").arg(a.dsp);
        vals[7] = fmtBytes(a.shDmaBytes[0] + a.shDmaBytes[1] + a.shDmaBytes[2] + a.shDmaBytes[3]);
        const QString dimName = DbgStyle::dim(this).name();
        for (size_t i = 0; i < mMetrics.size(); i++)
            mMetrics[i]->setText(QStringLiteral("<span style=\"color:%1;font-size:8pt\">%2</span><br><b>%3</b>")
                                     .arg(dimName).arg(mMetrics[i]->property("title").toString()).arg(vals[i]));
        mMetrics[7]->setToolTip(QStringLiteral("master ch0 %1, ch1 %2 | slave ch0 %3, ch1 %4")
                                    .arg(fmtBytes(a.shDmaBytes[0])).arg(fmtBytes(a.shDmaBytes[1]))
                                    .arg(fmtBytes(a.shDmaBytes[2])).arg(fmtBytes(a.shDmaBytes[3])));
    }
    lNote->setText(note);
    lNote->setVisible(!note.isEmpty());

    const bool back = mUsable && st.canGoBack();
    pbFwd->setEnabled(mUsable);
    pbFrameFwd->setEnabled(mUsable);
    pbGoTo->setEnabled(mUsable);
    pbEvent->setEnabled(mUsable);
    pbBack->setEnabled(back);
    pbFrameBack->setEnabled(back);
    if (mUsable && !back)
        pbBack->setToolTip(st.backBlockedByMovie()
            ? tr_("Stepping back is not available while an input movie is loaded.")
            : tr_("Nothing to go back to yet: step forward with this bar first. Each frame you step through is kept."));
}

void UIDebugStepBar::moved(bool ok)
{
    // refresh() remplace la note : le message d'echec est remis apres
    const QString why = ok ? QString() : DebugStepper::instance().why();
    refresh();
    if (!why.isEmpty()) { lNote->setText(why); lNote->setVisible(true); }
    if (onMoved) onMoved();
}
