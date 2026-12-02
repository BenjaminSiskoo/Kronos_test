/*  Barre de pas du debogueur : avance / retour d'une image, d'une ligne ou de
    1/18 de ligne, saut a une ligne ou a un evenement (HBlank, VBlank), pour
    suivre l'activite des bus, des DMA et du dessin pas a pas.

    - L'avance utilise YabauseEmulateSlice() (ctrl/src/yabause.c) : l'image est
      executee par tranches, sans rien changer au deroulement.
    - Le retour en arriere recharge l'etat sauvegarde au debut de l'image
      visee (un etat par image parcourue avec cette barre) puis rejoue
      jusqu'a la position demandee. Le rejeu est exact tant que les entrees
      (manettes) ne changent pas ; il est refuse pendant un film d'entrees.
    - Plusieurs fenetres du debogueur peuvent porter la barre : la position et
      l'historique sont partages (DebugStepper). Quand la derniere barre est
      detruite, l'image en cours est terminee pour que l'emulation reparte
      d'une frontiere d'image.

    This file is part of Yabause (Kronos fork) and is distributed under the
    terms of the GNU General Public License, version 2 or later. */
#ifndef UIDEBUGSTEPBAR_H
#define UIDEBUGSTEPBAR_H

#include <QWidget>
#include <QByteArray>
#include <QString>
#include <deque>
#include <vector>
#include <functional>

class QPushButton;
class QComboBox;
class QSpinBox;
class QLabel;

// ---------------------------------------------------------------------------
//  Moteur partage (une seule instance).
// ---------------------------------------------------------------------------
class DebugStepper
{
public:
    static DebugStepper &instance();

    void attach();   // une barre de plus
    void detach();   // une barre de moins ; a la derniere, termine l'image

    // Position courante (voir YabauseSliceGetPosition) : numero d'image
    // (relatif a l'ouverture de la barre), pas dans l'image.
    int frame() const { return mFrame; }
    int position() const;
    int length() const;
    int perLine() const;
    int historyCount() const { return (int)mHist.size(); }
    bool canGoBack() const;
    bool backBlockedByMovie() const;

    // Les fonctions renvoient false quand rien n'a pu etre fait ; why() dit
    // pourquoi. Aucune n'agit si l'emulation n'est pas en pause.
    bool stepForward(int decilines);
    bool stepBackward(int decilines);
    bool frameForward();             // jusqu'a la fin de l'image en cours
    bool frameBackward();            // debut de l'image en cours, ou de la precedente
    bool goTo(int line, int step);   // position dans l'image
    bool runToEvent(int ev);         // 0 HBlank-OUT, 1 HBlank-IN, 2 VBlank-IN, 3 VBlank-OUT
    void finishFrame();
    // A appeler quand l'emulation a pu avancer sans la barre (Live, Next Frame) :
    // l'historique est abandonne si c'est le cas.
    void revalidate();

    // Position et etat du materiel a la position courante.
    struct Status {
        int frame = 0;          // numero d'image (relatif a l'ouverture de la barre)
        int pos = 0;            // pas dans l'image (0 a len)
        int len = 1;            // nombre de pas de l'image
        int perLine = 18;       // pas par ligne
        int line = 0, step = 0;
        int maxLines = 0;       // lignes de l'image
        int vblankLine = 0;     // ligne ou commence le VBlank
        bool mid = false;       // au milieu d'une image
        bool vblank = false, hblank = false, vdp1Drawing = false;
        int cef = 0, bef = 0;   // EDSR du VDP1
        int history = 0;        // etats gardes
    };
    Status status() const;

    // Activite des bus / DMA pendant le dernier deplacement.
    struct Activity {
        enum Kind { None, Forward, Back, Crossed, Idle } kind = None;
        unsigned cycles = 0;
        unsigned dmaBytes[3] = { 0, 0, 0 };
        unsigned cpuHeld = 0, vdp1Held = 0, dsp = 0;
        unsigned shDmaBytes[4] = { 0, 0, 0, 0 };   // maitre ch0, ch1, esclave ch0, ch1
    };
    const Activity &activity() const { return mActivity; }
    QString why() const { return mWhy; }

    void setMaxHistory(int frames) { mMaxEntries = frames < 1 ? 1 : frames; trim(); }
    int maxHistory() const { return mMaxEntries; }

private:
    DebugStepper() = default;

    struct Snap { int frame; QByteArray data; };

    bool runToAbs(int pos);
    bool gotoCoord(int frame, int pos);
    void pushSnapshot();
    const Snap *findSnap(int frame) const;
    bool loadSnap(const Snap &s);
    void trim();
    void synced();
    bool timed(bool forward, const std::function<bool()> &move);

    int mAttached = 0;
    int mFrame = 0;
    bool mSkipSnap = false;
    bool mLastMid = false;
    unsigned mLastFrameCount = 0xFFFFFFFFu;
    int mMaxEntries = 24;
    std::deque<Snap> mHist;
    Activity mActivity;
    mutable QString mWhy;
};

// ---------------------------------------------------------------------------
//  Widget.
// ---------------------------------------------------------------------------
class StepTimeline;

class UIDebugStepBar : public QWidget
{
public:
    explicit UIDebugStepBar(QWidget *parent = nullptr);
    ~UIDebugStepBar() override;

    // Appele apres chaque deplacement reussi ou non (mise a jour de la fenetre).
    std::function<void()> onMoved;

    // Vrai quand une emulation en pause est disponible ; faux (par exemple
    // pendant Live) : les boutons sont grises.
    void setUsable(bool usable);
    void refresh();                   // relit la position (apres une avance faite ailleurs)

private:
    void buildUi();
    void moved(bool ok);
    int stepSize() const;

    QPushButton *pbFrameBack = nullptr, *pbBack = nullptr, *pbFwd = nullptr, *pbFrameFwd = nullptr;
    QPushButton *pbGoTo = nullptr, *pbEvent = nullptr;
    QComboBox *cbUnit = nullptr, *cbEvent = nullptr;
    QSpinBox *sbCount = nullptr, *sbLine = nullptr, *sbStep = nullptr;
    QLabel *lPos = nullptr, *lHist = nullptr, *lNote = nullptr;
    QLabel *chVBlank = nullptr, *chHBlank = nullptr, *chVdp1 = nullptr, *chEdsr = nullptr;
    QWidget *metricsBox = nullptr;
    std::vector<QLabel *> mMetrics;
    StepTimeline *timeline = nullptr;
    bool mUsable = true;
};

#endif
