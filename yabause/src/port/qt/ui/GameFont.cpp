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

#include "GameFont.h"

#include <QBuffer>
#include <QPainter>
#include <algorithm>
#include <map>

#include "../QtYabause.h"

static QString trf(const char *s) { return QtYabause::translate(QString::fromUtf8(s)); }

QJsonObject GameFont::toJson() const
{
    QJsonObject o;
    if (!valid()) return o;
    QByteArray png;
    QBuffer b(&png);
    b.open(QIODevice::WriteOnly);
    sheet.save(&b, "PNG");
    o["png"] = QString::fromLatin1(png.toBase64());
    o["cellW"] = cellW;
    o["cellH"] = cellH;
    o["firstCode"] = firstCode;
    o["proportional"] = proportional;
    o["spacing"] = spacing;
    o["maxWidth"] = maxWidth;
    o["maxLines"] = maxLines;
    return o;
}

GameFont GameFont::fromJson(const QJsonObject &o)
{
    GameFont f;
    const QByteArray png = QByteArray::fromBase64(o["png"].toString().toLatin1());
    QImage img;
    if (!img.loadFromData(png, "PNG")) return f;
    f.sheet = img.convertToFormat(QImage::Format_ARGB32);
    f.cellW = qBound(1, o["cellW"].toInt(8), 64);
    f.cellH = qBound(1, o["cellH"].toInt(8), 64);
    f.firstCode = o["firstCode"].toInt(0x20);
    f.proportional = o["proportional"].toBool();
    f.spacing = o["spacing"].toInt();
    f.maxWidth = o["maxWidth"].toInt();
    f.maxLines = o["maxLines"].toInt();
    return f;
}

// First and last inked column of a glyph, false for an empty one.
static bool inkColumns(const GameFont &f, int glyph, int *first, int *last)
{
    const int cols = f.sheet.width() / f.cellW;
    const int x0 = (glyph % cols) * f.cellW, y0 = (glyph / cols) * f.cellH;
    *first = f.cellW;
    *last = -1;
    for (int y = 0; y < f.cellH; y++)
        for (int x = 0; x < f.cellW; x++)
            if (qAlpha(f.sheet.pixel(x0 + x, y0 + y))) { *first = qMin(*first, x); *last = qMax(*last, x); }
    return *last >= 0;
}

GameTextLayout layoutGameText(const GameFont &font, const TextTools::CharTable &table, const QString &text, bool missingToo)
{
    GameTextLayout r;
    if (!font.valid() || text.isEmpty()) return r;
    const QByteArray utf8 = text.toUtf8();
    std::vector<uint8_t> bytes;
    std::string err;
    if (!table.encode(std::string(utf8.constData(), (size_t)utf8.size()), bytes, err)) {
        r.problems << QString::fromUtf8(err.c_str());
        return r;
    }
    struct Glyph { int index, srcX, width, x; };
    std::vector<std::vector<Glyph> > lines(1);
    std::vector<int> widths(1, 0);
    QStringList missing;
    int pen = 0;
    for (size_t i = 0; i < bytes.size(); ) {
        const TextTools::TblEntry *e = table.match(&bytes[i], bytes.size() - i);
        if (!e) { i++; continue; }                   // raw control byte
        i += e->bytes.size();
        if (e->kind == TextTools::NewLine || e->text == "\n") {
            lines.push_back(std::vector<Glyph>());
            widths.push_back(0);
            pen = 0;
            continue;
        }
        if (e->kind == TextTools::End || e->text.empty() || (e->text[0] == '<' && e->text.size() > 1)) continue;
        int code = 0;
        for (size_t k = 0; k < e->bytes.size(); k++) code = code << 8 | e->bytes[k];
        const int index = code - font.firstCode;
        const bool space = e->text == " " || e->text == "\xE3\x80\x80";
        Glyph g = { -1, 0, font.cellW, pen };
        if (index >= 0 && index < font.glyphCount()) {
            g.index = index;
            int a, b;
            if (font.proportional) {
                if (inkColumns(font, index, &a, &b)) { g.srcX = a; g.width = b - a + 1; }
                else g.width = qMax(1, font.cellW / 2);
            }
        } else {
            if (font.proportional && space) g.width = qMax(1, font.cellW / 2);
            if (!space) missing << QString::fromUtf8(e->text.c_str());
        }
        lines.back().push_back(g);
        widths.back() = pen + g.width;
        pen += g.width + font.spacing;
    }
    int widest = qMax(1, font.maxWidth);
    for (size_t l = 0; l < widths.size(); l++) {
        widest = qMax(widest, widths[l]);
        if (font.maxWidth > 0 && widths[l] > font.maxWidth)
            r.problems << trf("Line %1 is %2 dots wide, the box has %3.").arg((int)l + 1).arg(widths[l]).arg(font.maxWidth);
    }
    if (font.maxLines > 0 && (int)lines.size() > font.maxLines)
        r.problems << trf("%1 lines, the box has %2.").arg((int)lines.size()).arg(font.maxLines);
    missing.removeDuplicates();
    if (missingToo && !missing.isEmpty()) r.problems << trf("No glyph in the font for: %1").arg(missing.join(" "));

    r.picture = QImage(widest + 1, (int)lines.size() * (font.cellH + 1), QImage::Format_ARGB32);
    r.picture.fill(qRgb(32, 32, 48));
    QPainter p(&r.picture);
    const int cols = font.sheet.width() / font.cellW;
    for (size_t l = 0; l < lines.size(); l++)
        for (size_t k = 0; k < lines[l].size(); k++) {
            const Glyph &g = lines[l][k];
            const int y = (int)l * (font.cellH + 1);
            if (g.index < 0) {
                if (g.width > 2) { p.setPen(QColor(255, 80, 80)); p.drawRect(g.x, y + 1, g.width - 2, font.cellH - 3); }
                continue;
            }
            p.drawImage(g.x, y, font.sheet, (g.index % cols) * font.cellW + g.srcX, (g.index / cols) * font.cellH, g.width, font.cellH);
        }
    if (font.maxWidth > 0) {
        p.setPen(QColor(255, 200, 0));
        p.drawLine(font.maxWidth, 0, font.maxWidth, r.picture.height());
    }
    return r;
}

const std::vector<AccentedChar> &accentedChars()
{
    static const std::vector<AccentedChar> v = {
        { "\xC3\xA9", "e", AccentAcute },      { "\xC3\xA8", "e", AccentGrave },
        { "\xC3\xAA", "e", AccentCircumflex }, { "\xC3\xAB", "e", AccentDiaeresis },
        { "\xC3\xA0", "a", AccentGrave },      { "\xC3\xA2", "a", AccentCircumflex },
        { "\xC3\xAE", "i", AccentCircumflex }, { "\xC3\xAF", "i", AccentDiaeresis },
        { "\xC3\xB4", "o", AccentCircumflex }, { "\xC3\xB9", "u", AccentGrave },
        { "\xC3\xBB", "u", AccentCircumflex }, { "\xC3\xA7", "c", AccentCedilla },
        { "\xC3\x89", "E", AccentAcute },      { "\xC3\x88", "E", AccentGrave },
        { "\xC3\x8A", "E", AccentCircumflex }, { "\xC3\x80", "A", AccentGrave },
        { "\xC3\x87", "C", AccentCedilla },
    };
    return v;
}

bool makeAccentedGlyph(const std::vector<uint32_t> &base, int w, int h, uint32_t background, int accent,
                       std::vector<uint32_t> &out, QString *why)
{
    if (w < 3 || h < 5 || base.size() != (size_t)w * h) { if (why) *why = trf("the glyph is too small"); return false; }
    out = base;
    auto rowEmpty = [&](int y) {
        for (int x = 0; x < w; x++) if (out[(size_t)y * w + x] != background) return false;
        return true;
    };
    auto limits = [&](int *top, int *bottom) {
        *top = 0;
        while (*top < h && rowEmpty(*top)) (*top)++;
        *bottom = h - 1;
        while (*bottom >= 0 && rowEmpty(*bottom)) (*bottom)--;
    };
    int top, bottom;
    limits(&top, &bottom);
    if (top >= h) { if (why) *why = trf("the base letter is empty"); return false; }

    // the dot of the i gives its place to the accent
    if (accent != AccentCedilla) {
        int gap = top;
        while (gap <= bottom && !rowEmpty(gap)) gap++;
        const int dot = gap - top, rest = bottom - gap;
        if (gap < bottom && dot <= qMax(2, h / 6) && rest >= 2 * dot) {
            for (int y = top; y < gap; y++)
                for (int x = 0; x < w; x++) out[(size_t)y * w + x] = background;
            limits(&top, &bottom);
        }
    }

    std::map<uint32_t, int> use;
    int left = w, right = -1;
    for (int y = top; y <= bottom; y++)
        for (int x = 0; x < w; x++) {
            const uint32_t c = out[(size_t)y * w + x];
            if (c == background) continue;
            use[c]++;
            left = qMin(left, x);
            right = qMax(right, x);
        }
    uint32_t ink = background;
    int best = 0;
    for (std::map<uint32_t, int>::const_iterator it = use.begin(); it != use.end(); ++it)
        if (it->second > best) { best = it->second; ink = it->first; }

    // shape of the accent: rows of '#' and '.', two rows (three from 16 dots)
    const bool big = h >= 14 && w >= 10;
    QStringList shape;
    switch (accent) {
    case AccentAcute:      shape = big ? QStringList{ "..##", ".##.", "##.." } : QStringList{ ".#", "#." }; break;
    case AccentGrave:      shape = big ? QStringList{ "##..", ".##.", "..##" } : QStringList{ "#.", ".#" }; break;
    case AccentCircumflex: shape = big ? QStringList{ "..##..", ".####.", "##..##" } : QStringList{ ".#.", "#.#" }; break;
    case AccentDiaeresis:  shape = big ? QStringList{ "##..##", "##..##" } : QStringList{ "#.#" }; break;
    default:               shape = big ? QStringList{ ".##.", "..##", "###." } : QStringList{ ".#", "#." }; break;
    }
    const int sh = shape.size(), sw = shape[0].size();

    // room on the accent side, with a free row between letter and accent when
    // there is one. Without enough rows the letter is shortened (a row that
    // repeats its neighbour is removed), so that it stays on the same line;
    // only then moved.
    const bool below = accent == AccentCedilla;
    int room = below ? h - 1 - bottom : top;
    if (room < sh) {
        std::vector<int> rows;
        for (int y = top; y <= bottom; y++) rows.push_back(y);
        int need = sh - room;
        while (need > 0 && (int)rows.size() > 3) {
            int found = -1;
            for (size_t k = 1; k + 1 < rows.size() && found < 0; k++)
                if (std::equal(out.begin() + rows[k] * w, out.begin() + (rows[k] + 1) * w, out.begin() + rows[k - 1] * w)) found = (int)k;
            if (found < 0) break;
            rows.erase(rows.begin() + found);
            need--;
        }
        const int slack = below ? top : h - 1 - bottom;    // free rows on the other side
        if (need > slack) { if (why) *why = trf("no room for the accent above or below the letter"); return false; }
        std::vector<uint32_t> moved((size_t)w * h, background);
        const int start = below ? top - need : bottom + need - (int)rows.size() + 1;
        for (size_t k = 0; k < rows.size(); k++)
            std::copy(out.begin() + rows[k] * w, out.begin() + (rows[k] + 1) * w, moved.begin() + (start + (int)k) * w);
        out.swap(moved);
        top = start;
        bottom = start + (int)rows.size() - 1;
        room = below ? h - 1 - bottom : top;
    }
    const int y0 = below ? bottom + 1 : qMax(0, top - sh - (room > sh ? 1 : 0));
    const int x0 = qBound(0, (left + right + 1 - sw) / 2, w - sw);
    for (int y = 0; y < sh && y0 + y < h; y++)
        for (int x = 0; x < sw && x0 + x < w; x++)
            if (shape[y][x] == QLatin1Char('#')) out[(size_t)(y0 + y) * w + x0 + x] = ink;
    return true;
}
