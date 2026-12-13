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

#include "CheatStore.h"

#include <cstring>
#include <QDir>
#include <QFile>
#include <QRegExp>
#include <QRegularExpression>
#include <QStringList>
#include "../Settings.h"
#include "../VolatileSettings.h"

extern "C" {
#include "yabause.h"
#include "cs2.h"
}

namespace CheatStore {

const char *const FreezePrefix = "[freeze]";

static QString sKey;      // game whose cheats are in the list

QString decodeDesc(const char *s)
{
    if (!s) return QString();
    const QByteArray raw(s);
    const QString u = QString::fromUtf8(raw);
    return u.contains(QChar(0xFFFD)) ? QString::fromLatin1(raw) : u;
}

QByteArray encodeDesc(const QString &s)
{
    QString t = s;
    while (t.toUtf8().size() > 254) t.chop(1);
    return t.toUtf8();
}

std::vector<Code> read()
{
    std::vector<Code> v;
    int n = 0;
    const cheatlist_struct *list = CheatGetList(&n);
    for (int i = 0; list && i < n; i++) {
        Code c = { list[i].type, list[i].addr, list[i].val, list[i].enable, decodeDesc(list[i].desc) };
        v.push_back(c);
    }
    return v;
}

bool write(const std::vector<Code> &codes)
{
    CheatClearCodes();
    bool ok = true;
    int n = 0;
    for (size_t i = 0; i < codes.size(); i++) {
        if (CheatAddCode(codes[i].type, codes[i].addr, codes[i].val) != 0) { ok = false; continue; }
        QByteArray d = encodeDesc(codes[i].desc);
        CheatChangeDescriptionByIndex(n, d.data());
        if (!codes[i].enable) CheatDisableCode(n);
        n++;
    }
    return ok;
}

std::vector<Group> groups(const std::vector<Code> &codes)
{
    std::vector<Group> out;
    const int n = (int)codes.size();
    for (int i = 0; i < n; ) {
        const int first = i;
        const QString desc = codes[i].desc;
        for (;;) {
            while (i < n - 1 && codes[i].type == CHEATTYPE_ENABLE) i++;
            i++;
            if (i >= n || desc.isEmpty() || codes[i].desc != desc) break;
        }
        Group g = { first, i - first };
        out.push_back(g);
    }
    return out;
}

static const char *const kWords[] = { "", "IF", "BYTE", "WORD", "LONG" };

QString toText(const Code &c)
{
    if (c.addr <= 0x0FFFFFFF && c.type != CHEATTYPE_LONGWRITE && c.val <= 0xFFFF) {
        const char digit = c.type == CHEATTYPE_WORDWRITE ? '1' : c.type == CHEATTYPE_BYTEWRITE ? '3' : 'D';
        return (QLatin1Char(digit) + QString("%1 %2").arg(c.addr, 7, 16, QChar('0')).arg(c.val, 4, 16, QChar('0'))).toUpper();
    }
    const int width = c.type == CHEATTYPE_BYTEWRITE ? 2 : c.type == CHEATTYPE_LONGWRITE ? 8 : 4;
    const QString hex = QString("%1 %2").arg(c.addr, 8, 16, QChar('0')).arg(c.val, width, 16, QChar('0')).toUpper();
    return QString::fromLatin1(kWords[c.type >= CHEATTYPE_ENABLE && c.type <= CHEATTYPE_LONGWRITE ? c.type : 0]) + ' ' + hex;
}

bool parse(const QString &text, std::vector<Code> &out, QString *why)
{
    auto fail = [&](const QString &m) { if (why) *why = m; out.clear(); return false; };
    auto tr_ = [](const char *s) { return QtYabause::translate(QString::fromUtf8(s)); };
    out.clear();
    QStringList tok = text.split(QRegularExpression("[\\s+,;]+"));
    tok.removeAll(QString());
    auto hex = [](const QString &s, int maxDigits, u32 *v) {
        if (s.isEmpty() || s.size() > maxDigits || !QRegExp("[0-9A-Fa-f]+").exactMatch(s)) return false;
        *v = s.toUInt(0, 16);
        return true;
    };
    for (int i = 0; i < tok.size(); ) {
        Code c = { CHEATTYPE_NONE, 0, 0, 1, QString() };
        for (int t = CHEATTYPE_ENABLE; t <= CHEATTYPE_LONGWRITE; t++)
            if (tok[i].compare(QLatin1String(kWords[t]), Qt::CaseInsensitive) == 0) c.type = t;
        if (c.type != CHEATTYPE_NONE) {
            const int digits = c.type == CHEATTYPE_BYTEWRITE ? 2 : c.type == CHEATTYPE_LONGWRITE ? 8 : 4;
            if (i + 2 >= tok.size() || !hex(tok[i + 1], 8, &c.addr) || !hex(tok[i + 2], digits, &c.val))
                return fail(tr_("Incomplete or invalid line after \"%1\".").arg(tok[i]));
            i += 3;
        } else {
            QString a, v;
            if (tok[i].size() == 12) { a = tok[i].left(8); v = tok[i].mid(8); i++; }
            else if (tok[i].size() == 8 && i + 1 < tok.size()) { a = tok[i]; v = tok[i + 1]; i += 2; }
            else return fail(tr_("\"%1\" is not a code: 8 digits, then 4.").arg(tok[i]));
            u32 full = 0;
            if (!hex(a, 8, &full) || !hex(v, 4, &c.val)) return fail(tr_("\"%1 %2\" is not a code.").arg(a, v));
            c.addr = full & 0x0FFFFFFF;
            switch (full >> 28) {
            case 0x1: c.type = CHEATTYPE_WORDWRITE; break;
            case 0x3: c.type = CHEATTYPE_BYTEWRITE; c.val &= 0xFF; break;
            case 0xD: c.type = CHEATTYPE_ENABLE; break;
            case 0xB:
            case 0xF: continue;                   // master code: nothing to do here
            default:  return fail(tr_("Code type %1 is not supported.").arg(QString::number(full >> 28, 16).toUpper()));
            }
        }
        out.push_back(c);
    }
    if (out.empty()) return fail(tr_("No code to add (master codes are not needed)."));
    if (out.back().type == CHEATTYPE_ENABLE)
        return fail(tr_("The last line is a condition: add the code it controls after it."));
    return true;
}

bool isFrozen(const Code &c) { return c.desc.startsWith(QLatin1String(FreezePrefix)); }

QString gameKey()
{
    QString id;
    if (yabsys.isSTV)
        id = QtYabause::volatileSettings()->value("Cartridge/STVGame").toString();
    else if (cdip)
        id = QString::fromLatin1(cdip->itemnum, (int)qstrnlen(cdip->itemnum, sizeof(cdip->itemnum)));
    id = id.trimmed();
    id.replace(QRegExp("[^A-Za-z0-9_.-]"), "_");
    return id;
}

QString fileOf(const QString &key) { return getDataDirPath() + "/cheats/" + key + ".yct"; }

void gameLoaded()
{
    sKey = gameKey();
    int n = 0;
    CheatGetList(&n);
    if (sKey.isEmpty() || n > 0) return;
    const QString f = fileOf(sKey);
    if (!QFile::exists(f)) return;
    if (CheatLoad(QFile::encodeName(f).constData()) != 0) {
        // unreadable: kept aside so that save() cannot overwrite it
        QFile::remove(f + ".bad");
        QFile::rename(f, f + ".bad");
        YuiMsg("Cheat file not readable, renamed to %s.bad\n", QFile::encodeName(f).constData());
        return;
    }
    CheatGetList(&n);
    YuiMsg("%d cheat code(s) loaded from %s\n", n, QFile::encodeName(f).constData());
}

void save()
{
    if (sKey.isEmpty()) return;
    int n = 0, kept = 0;
    const cheatlist_struct *list = CheatGetList(&n);
    for (int i = 0; list && i < n; i++)
        if (!list[i].desc || strncmp(list[i].desc, FreezePrefix, strlen(FreezePrefix)) != 0)
            kept++;
    const QString f = fileOf(sKey);
    if (kept == 0) { QFile::remove(f); return; }
    QDir().mkpath(getDataDirPath() + "/cheats");
    // The "Freeze" codes are left out by the engine itself: the live list used
    // to be emptied and rebuilt around the save, which the emulation thread
    // could run into.
    const QString tmp = f + ".tmp";
    if (CheatSaveExcept(QFile::encodeName(tmp).constData(), FreezePrefix) == 0) {
        QFile::remove(f);
        QFile::rename(tmp, f);
    } else {
        QFile::remove(tmp);
        YuiMsg("Unable to save the cheats of the game to %s\n", QFile::encodeName(f).constData());
    }
}

void gameClosing()
{
    save();
    sKey.clear();
}

}
