/*  Copyright 2012 Theo Berkau <cwx@cyberwarriorx.com>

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
#ifndef UIDEBUGVDP1_H
#define UIDEBUGVDP1_H

class QGraphicsPixmapItem;

#include "ui_UIDebugVDP1.h"
#include "../QtYabause.h"
#include "UIYabause.h"
#include <QImage>
#include <QPixmap>
#include <QBrush>
#include <vector>
#include <utility>
#include <string>

class QGraphicsView;
class QGraphicsItem;
class QProgressBar;
class QGraphicsRectItem;
class QGraphicsPolygonItem;
class QGraphicsSimpleTextItem;
class QCheckBox;
class QLabel;
class UIDebugStepBar;

class UIDebugVDP1 : public QDialog, public Ui::UIDebugVDP1
{
    Q_OBJECT
public:
    explicit UIDebugVDP1(QWidget* parent = 0, YabauseLocker* lock = 0);
    ~UIDebugVDP1();

protected:
    u32 *vdp1texture = NULL;
    u8  *vdp1RawTexture = NULL;
    int  vdp1RawNumBytes = 0;
    // Dimensions de la texture décodée. Le buffer brut a les siennes :
    // Vdp1DebugRawTextureAtAddr() ne borne pas une largeur/hauteur nulle à 1
    // comme le fait Vdp1DebugTextureAtAddr(), et partager les mêmes variables
    // faisait construire la QImage avec les dimensions du buffer BRUT.
    int  vdp1texturew = 1, vdp1textureh = 1;
    int  vdp1RawW = 0, vdp1RawH = 0;
    YabauseLocker* mLock;
    // Barre de pas (image / ligne / 1/18 de ligne, avant et arriere)
    UIDebugStepBar *mStepBar = nullptr;
    // Copie de l'image de texture actuellement affichée (déjà convertie
    // rgbSwapped), pour que l'inspecteur de pixel (survol de gvTexture)
    // lise exactement ce qui est visible sans reconvertir le buffer brut.
    QImage currentTextureImage;
    // Element pixmap de la texture dans la scene de gvTexture : la case
    // Opaque remplace son image sans reconstruire la scene (zoom conserve).
    QGraphicsPixmapItem *mTexPixItem = nullptr;
    // Cadre rose autour de l'emprise de la texture (deux traits : un
    // fond noir et le trait rose), masquable par la case « Frame ».
    QGraphicsRectItem *mTexFrame = nullptr;
    QGraphicsRectItem *mTexFrameBack = nullptr;
    QPixmap texturePixmap() const;

    // Adresse VRAM de chaque entrée de la liste, relevée en un seul parcours
    // de la table (Vdp1DebugGetCommandList). Le nom, le détail, la texture et
    // le buffer brut d'une ligne portent ainsi sur la même commande.
    std::vector<u32> mCmdAddrs;

    // Paramètres de la commande sélectionnée, utilisés par l'inspecteur de
    // pixel pour retrouver le code couleur brut sous le curseur.
    bool mCurIsSprite = false;
    int  mCurColorMode = 0;   // CMDPMOD bits 5-3
    bool mCurEndCode = false; // ECD = 0 -> end codes actifs
    bool mCurSPD = false;     // SPD = 1 -> code 0 opaque

    // Damier dessiné en coordonnées ÉCRAN (filtre Paint du viewport), donc
    // insensible au zoom.
    QBrush mCheckerBrush;

    // Fenêtre « Aperçu de la trame » : toutes les commandes assemblées à
    // leurs coordonnées (Vdp1DebugRenderFrame), la commande sélectionnée
    // encadrée. Non modale, créée au premier clic, rafraîchie avec la liste.
    QDialog *mFrameDlg = nullptr;
    QGraphicsView *mFrameView = nullptr;
    QLabel *mFrameInfo = nullptr;
    QGraphicsRectItem *mFrameSel = nullptr;       // boite englobante (pointillee)
    QGraphicsPolygonItem *mFrameQuad = nullptr;   // contour reel A-B-C-D (trait rose)
    QGraphicsPolygonItem *mFrameQuadBack = nullptr; // meme contour, fond noir plus epais
    QGraphicsPolygonItem *mFrameFill = nullptr;   // surface couverte, rose translucide
    // Etiquettes a taille fixe (ItemIgnoresTransformations) : 0-3 = sommets
    // A B C D (lettres regroupees si des sommets coincident), 4 = commande.
    QGraphicsRectItem *mFrameBadge[5] = { nullptr, nullptr, nullptr, nullptr, nullptr };
    QGraphicsSimpleTextItem *mFrameBadgeText[5] = { nullptr, nullptr, nullptr, nullptr, nullptr };
    QCheckBox *mFrameCbOutline = nullptr;
    QCheckBox *mFrameCbFill = nullptr;
    QCheckBox *mFrameCbLabels = nullptr;
    QCheckBox *mFrameCbAll = nullptr;     // contour de TOUTES les primitives
    QCheckBox *mFrameCbAuto = nullptr;    // ajustement auto a chaque redimensionnement (desactive par defaut)
    QLabel *mFrameZoomLbl = nullptr;
    // Contours de toutes les primitives, un groupe par forme : 0 normal sprite,
    // 1 scaled sprite, 2 distorted sprite, 3 polygone, 4 polyligne, 5 ligne.
    // mFrameAllBack = meme trace en noir plus epais dessous (lisibilite).
    QGraphicsPathItem *mFrameAll[6] = { nullptr, nullptr, nullptr, nullptr, nullptr, nullptr };
    QGraphicsPathItem *mFrameAllBack = nullptr;
    QGraphicsPolygonItem *mFrameHover = nullptr;  // primitive sous le curseur (jaune)
    std::vector<int> mFrameTypes;   // type (CMDCTRL & 0xF) de chaque commande
    bool mFrameNeedFit = true;      // ajuster au prochain affichage (premiere fois, ou toile redimensionnee)
    bool mFramePanning = false;     // glisser avec le bouton milieu / droit
    QPoint mFramePanLast;
    void clearFrameItems();   // remet a zero les pointeurs apres sc->clear()
    void setFrameScale(double s, bool atCursor);
    void updateFrameZoomLabel();
    void updateFrameHover(int idx);
    void updateFrameAllShapes();

    // Fenetre « Carte de la VRAM » : un bloc par table de commande, texture,
    // table Gouraud et table de couleurs referencee par la liste, a son adresse
    // reelle (Vdp1DebugGetVramMap). Non modale, creee au premier clic,
    // rafraichie avec la liste ; la commande selectionnee y est encadree.
    struct MapBlock { quint32 addr; quint32 size; int type; int w; int h; int firstCmd; int refCount; quint64 cost; };
    QDialog *mMapDlg = nullptr;
    QGraphicsView *mMapView = nullptr;
    QLabel *mMapInfo = nullptr;
    QLabel *mMapSummary = nullptr;
    QProgressBar *mMapBar = nullptr;     // % de la VRAM referencee
    QCheckBox *mMapCbType[6] = { nullptr, nullptr, nullptr, nullptr, nullptr, nullptr };   // filtres par type
    QCheckBox *mMapCbArrows = nullptr;   // fleches de saut
    QCheckBox *mMapCbCost = nullptr;     // couleur = cout estime
    std::vector<MapBlock> mMapBlocks;
    std::vector<std::pair<int, int> > mMapRefs;   // (bloc, commande)
    std::vector<int> mMapSorted;                  // indices de mMapBlocks par adresse
    std::vector<QGraphicsItem*> mMapSelItems;
    void refreshVramMap();
    void updateMapSelection();
    QImage mFrameImage;
    std::vector<int> mFrameBoxes; // 4 entiers par commande : x0 y0 x1 y1
    std::vector<int> mFrameQuads; // 8 entiers par commande : sommets A B C D (x y)

    // Graphe de charge VDP1 (Vdp1LoadGraph, défini dans UIDebugVDP1.cpp) et
    // texte des commandes les plus coûteuses, calculé par fillCommandList et
    // affiché par updateVdp1Registers.
    QWidget *mLoadGraph = nullptr;
    std::string mTopCostText;

    // Liste des commandes : un seul QTreeWidget à deux colonnes alignées,
    // le saut CMDLINK (colonne 0) puis la commande (colonne 1), une ligne
    // par entrée de mCmdAddrs.
    int     commandCount() const;
    int     currentCommandRow() const;
    QString commandName(int row) const;   // commande, étiquette, coût
    QString commandJump(int row) const;   // NEXT/ASSIGN/CALL/RETURN/END
    // Largeur de la liste, ajustée à son contenu par fillCommandList. Elle
    // ne fait que croître tant que la fenêtre est ouverte, pour que le
    // panneau Texture ne change pas de taille à chaque « Image suivante ».
    int     mListWidth = 0;

    void fillCommandList();
    void updateVdp1Registers();
    void syncOnVdp1Entry(int cursel);
    void clearVdp1Display();
    void fitTexture();
    bool rawCodeAt(int x, int y, u32 *code) const;
    void refreshFramePreview();
    void updateFrameSelection();
    void fitFrame();
    int  commandAtFramePoint(int x, int y) const;
    void wheelEvent(QWheelEvent *event) override;
    void resizeEvent(QResizeEvent *event) override;
    bool eventFilter(QObject *watched, QEvent *event) override;

protected slots:
    void on_pbSaveBitmap_clicked();
    void on_pbSaveRawSprite_clicked();
    void on_pbEditSprite_clicked();
    void on_pbSaveEdits_clicked();
    void on_pbRevertEdits_clicked();
    void on_pbNextButton_clicked();
    void on_pbResetZoom_clicked();
    void on_cbOpaque_toggled(bool checked);
    void on_cbTexFrame_toggled(bool checked);
    void on_cbBillDetailed_toggled(bool checked);
    void on_twCommandList_currentItemChanged(QTreeWidgetItem *current, QTreeWidgetItem *previous);
    void on_pbExportDebugInfo_clicked();
    void on_pbFramePreview_clicked();
    void on_pbVramMap_clicked();
    void on_pbUsage_clicked();
};

#endif // UIDEBUGVDP1_H
