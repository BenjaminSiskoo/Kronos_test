/*  Copyright 2026 Kronos fork contributors

    This file is part of Kronos.

    Kronos is free software; you can redistribute it and/or modify
    it under the terms of the GNU General Public License as published by
    the Free Software Foundation; either version 2 of the License, or
    (at your option) any later version.

    Kronos is distributed in the hope that it will be useful,
    but WITHOUT ANY WARRANTY; without even the implied warranty of
    MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the
    GNU General Public License for more details.

    You should have received a copy of the GNU General Public License
    along with Kronos; if not, write to the Free Software
    Foundation, Inc., 51 Franklin Street, Fifth Floor, Boston, MA 02110-1301  USA
*/

/*  Font of a game, as a sheet of glyphs of the same size: glyph number
    (code - firstCode), left to right then top to bottom. Used by the text
    editor for the preview of the translations, and by the graphics editor to
    build accented letters from the letters of the font. */

#ifndef GAMEFONT_H
#define GAMEFONT_H

#include <QImage>
#include <QJsonObject>
#include <QString>
#include <QStringList>
#include <vector>
#include <stdint.h>
#include "../TextTools.h"

struct GameFont {
    QImage sheet;          // ARGB, background transparent
    int cellW, cellH;
    int firstCode;         // code of the first glyph of the sheet
    bool proportional;     // advance = inked width + spacing, else cellW + spacing
    int spacing;           // dots between two letters
    int maxWidth;          // width of the text box in dots, 0 = not checked
    int maxLines;          // lines of the text box, 0 = not checked
    GameFont() : cellW(8), cellH(8), firstCode(0x20), proportional(false), spacing(0), maxWidth(0), maxLines(0) {}

    bool valid() const { return !sheet.isNull() && cellW > 0 && cellH > 0 && sheet.width() >= cellW && sheet.height() >= cellH; }
    int glyphCount() const { return valid() ? (sheet.width() / cellW) * (sheet.height() / cellH) : 0; }
    QJsonObject toJson() const;
    static GameFont fromJson(const QJsonObject &o);
};

struct GameTextLayout {
    QImage picture;        // the lines drawn with the font (null without a font)
    QStringList problems;  // lines too wide, too many lines, letters without glyph
};

// Draws 'text' with the font: letters are found through the character table.
// Control codes (no glyph, <$XX>) take no room. 'missingToo' also reports the
// letters that have no glyph in the sheet.
GameTextLayout layoutGameText(const GameFont &font, const TextTools::CharTable &table, const QString &text,
                              bool missingToo = true);

// ---- accented letters ----

enum GameAccent { AccentAcute = 0, AccentGrave, AccentCircumflex, AccentDiaeresis, AccentCedilla };
struct AccentedChar { const char *text; const char *base; int accent; };   // UTF-8
const std::vector<AccentedChar> &accentedChars();

// Glyph of 'base' (w * h codes, 'background' = empty dot) with an accent drawn
// in its most used ink code. The letter is shortened, or else moved, when there
// is no room for the accent. False (and why) when it cannot be done.
bool makeAccentedGlyph(const std::vector<uint32_t> &base, int w, int h, uint32_t background, int accent,
                       std::vector<uint32_t> &out, QString *why = 0);

#endif
