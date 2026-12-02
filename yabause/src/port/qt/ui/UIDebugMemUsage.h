/*  Fenetre « Memory & Bus Usage » du debogueur : occupation des memoires
    (VDP2 VRAM et CRAM, Sound RAM, RAM du SH-2) et charge des bus / DMA.
    La fenetre lit des instantanes (fonctions Debug des modules C). Sa barre
    de pas (UIDebugStepBar) fait avancer ou reculer l'emulation par image,
    ligne ou 1/18 de ligne, puis les onglets sont reconstruits : on voit
    l'activite des bus et des DMA se former pendant l'image.

    This file is part of Yabause (Kronos fork) and is distributed under the
    terms of the GNU General Public License, version 2 or later. */
#ifndef UIDEBUGMEMUSAGE_H
#define UIDEBUGMEMUSAGE_H

#include <QDialog>
#include <vector>

class QTabWidget;
class QLabel;
class QComboBox;
class QCheckBox;
class QWidget;
class UIDebugStepBar;

class UIDebugMemUsage : public QDialog
{
public:
    explicit UIDebugMemUsage(QWidget *parent = nullptr);

private:
    struct RamPanel { int kind; QWidget *map; QLabel *summary; };
    std::vector<RamPanel> mRamPanels;
    QComboBox *mViewCombo = nullptr;
    QComboBox *mSrcCombo = nullptr;
    QCheckBox *mCountCb = nullptr;
    QTabWidget *mTabs = nullptr;
    UIDebugStepBar *mStepBar = nullptr;

    void buildTabs();
    void rebuild();

    QWidget *buildSoundRamTab();
    QWidget *buildSh2RamTab();
    QWidget *buildBusTab();
    void buildVdp2Tabs(QTabWidget *tabs);
    void refreshRamPanels();
};

#endif
