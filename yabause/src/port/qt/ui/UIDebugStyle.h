/*  Style commun des fenetres du debogueur (barre de pas, Memory & Bus Usage,
    carte VRAM VDP1) : cartes arrondies, pastilles, boutons plats, onglets en
    pilules. Tout vient de la palette de l'application (palette(base),
    palette(mid), palette(highlight)...) : le style suit le theme clair ou
    sombre du systeme, aucune couleur de fond n'est fixee en dur.

    Utilisation : widget->setStyleSheet(DbgStyle::sheet()) sur la fenetre ou
    sur la barre ; objectName "card", "chip", "metric", "flat", "accent",
    "title", "subtitle". Une pastille change de ton avec la propriete "tone"
    (ok, warn, bad, info, off) : DbgStyle::setTone().

    This file is part of Yabause (Kronos fork) and is distributed under the
    terms of the GNU General Public License, version 2 or later. */
#ifndef UIDEBUGSTYLE_H
#define UIDEBUGSTYLE_H

#include <QWidget>
#include <QLabel>
#include <QStyle>
#include <QColor>
#include <QString>
#include <QVariant>
#include <QIcon>
#include <QPixmap>
#include <QPainter>
#include <QPainterPath>
#include <QPalette>
#include <QPolygonF>
#include <QPointF>
#include <QRectF>

namespace DbgStyle {

inline QColor mix(const QColor &a, const QColor &b, double t)
{
    return QColor((int)(a.red() * (1.0 - t) + b.red() * t + 0.5),
                  (int)(a.green() * (1.0 - t) + b.green() * t + 0.5),
                  (int)(a.blue() * (1.0 - t) + b.blue() * t + 0.5));
}

// Texte secondaire.
inline QColor dim(const QWidget *w)
{
    return mix(w->palette().color(QPalette::WindowText), w->palette().color(QPalette::Window), 0.45);
}

// Fond des pistes (barres, frises, cases vides).
inline QColor track(const QWidget *w)
{
    return mix(w->palette().color(QPalette::Base), w->palette().color(QPalette::WindowText), 0.10);
}

// Fond des zones de dessin (cartes de memoire).
inline QColor canvas(const QWidget *w)
{
    return w->palette().color(QPalette::Base);
}

inline QString sheet()
{
    return QString::fromLatin1(
        "QFrame#card { background: palette(base); border: 1px solid palette(mid); border-radius: 10px; }"
        "QLabel#title { font-size: 16pt; font-weight: 600; }"
        "QLabel#subtitle { color: palette(mid); }"
        "QLabel#chip { border: 1px solid palette(mid); border-radius: 9px; padding: 1px 9px; font-weight: 600; }"
        "QLabel#chip[tone=\"off\"] { color: palette(mid); }"
        "QLabel#chip[tone=\"ok\"] { border-color: #46a758; color: #46a758; }"
        "QLabel#chip[tone=\"warn\"] { border-color: #d9962b; color: #d9962b; }"
        "QLabel#chip[tone=\"bad\"] { border-color: #d94b3f; color: #d94b3f; }"
        "QLabel#chip[tone=\"info\"] { border-color: palette(highlight); color: palette(highlight); }"
        "QLabel#metric { border: 1px solid palette(mid); border-radius: 8px; padding: 3px 8px; }"
        "QPushButton#flat, QPushButton#accent { border: 1px solid palette(mid); border-radius: 8px; padding: 4px 12px; background: transparent; }"
        "QPushButton#flat:hover, QPushButton#accent:hover { border-color: palette(highlight); }"
        "QPushButton#flat:pressed { background: palette(midlight); }"
        "QPushButton#flat:disabled, QPushButton#accent:disabled { color: palette(mid); }"
        "QPushButton#accent { background: palette(highlight); color: palette(highlighted-text); border-color: palette(highlight); }"
        "QPushButton#accent:disabled { background: transparent; border-color: palette(mid); }"
        "QTabWidget::pane { border: 1px solid palette(mid); border-radius: 10px; top: -1px; }"
        "QTabBar::tab { padding: 5px 14px; border: 1px solid transparent; border-radius: 8px; margin: 2px 2px 4px 2px; }"
        "QTabBar::tab:selected { background: palette(highlight); color: palette(highlighted-text); }"
        "QTabBar::tab:hover:!selected { border-color: palette(highlight); }"
        "QProgressBar { border: 1px solid palette(mid); border-radius: 7px; background: palette(base); text-align: center; min-height: 16px; }"
        "QProgressBar::chunk { background: palette(highlight); border-radius: 6px; }"
        "QCheckBox { spacing: 6px; }");
}

// Change le ton d'une pastille (ok, warn, bad, info, off) et la repeint.
inline void setTone(QWidget *w, const char *tone)
{
    const QString t = QString::fromLatin1(tone);
    if (w->property("tone").toString() == t) return;
    w->setProperty("tone", t);
    w->style()->unpolish(w);
    w->style()->polish(w);
    w->update();
}

inline QLabel *chip(const QString &text, QWidget *parent, const char *tone = "off")
{
    QLabel *l = new QLabel(text, parent);
    l->setObjectName(QStringLiteral("chip"));
    l->setAlignment(Qt::AlignCenter);
    l->setProperty("tone", QString::fromLatin1(tone));
    return l;
}

// Icones de transport dessinees (pas de ressource a embarquer) :
// 0 debut (|<), 1 recul (<), 2 avance (>), 3 fin (>|).
inline QIcon icon(int kind, const QWidget *w)
{
    QIcon ic;
    for (int state = 0; state < 2; state++) {
        QColor c = w->palette().color(QPalette::ButtonText);
        if (state == 1) c = mix(c, w->palette().color(QPalette::Button), 0.6);
        QPixmap pm(64, 64);
        pm.fill(Qt::transparent);
        QPainter p(&pm);
        p.setRenderHint(QPainter::Antialiasing);
        p.setPen(Qt::NoPen);
        p.setBrush(c);
        QPolygonF tri;
        switch (kind) {
        case 0: tri << QPointF(52, 14) << QPointF(22, 32) << QPointF(52, 50); p.drawRoundedRect(QRectF(10, 14, 7, 36), 2, 2); break;
        case 1: tri << QPointF(46, 14) << QPointF(18, 32) << QPointF(46, 50); break;
        case 2: tri << QPointF(18, 14) << QPointF(46, 32) << QPointF(18, 50); break;
        default: tri << QPointF(12, 14) << QPointF(42, 32) << QPointF(12, 50); p.drawRoundedRect(QRectF(47, 14, 7, 36), 2, 2); break;
        }
        p.drawPolygon(tri);
        p.end();
        ic.addPixmap(pm, state == 0 ? QIcon::Normal : QIcon::Disabled);
    }
    return ic;
}

} // namespace DbgStyle

#endif
