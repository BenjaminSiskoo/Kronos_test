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

/*  The cheat list of utils/src/cheat.c seen by the Qt port: descriptions in
    UTF-8, a "cheat" made of several codes (a condition and its write), a text
    form for editing, and one file per game saved and loaded automatically. */

#ifndef CHEATSTORE_H
#define CHEATSTORE_H

#include <QString>
#include <vector>
#include "../QtYabause.h"

namespace CheatStore {

struct Code {
    int type;          // CHEATTYPE_*
    u32 addr, val;
    int enable;
    QString desc;
};
struct Group { int first, count; };

QString decodeDesc(const char *s);          // UTF-8, or Latin-1 for older files
QByteArray encodeDesc(const QString &s);    // UTF-8 that fits in a cheat file

std::vector<Code> read();
bool write(const std::vector<Code> &codes); // replaces the whole list

// Codes that make one cheat: a condition with the code it controls, and the
// neighbours that have the same description.
std::vector<Group> groups(const std::vector<Code> &codes);

// Text form: Action Replay codes (1: word, 3: byte, D: condition), or
// "BYTE|WORD|LONG|IF address value" for what they cannot write.
QString toText(const Code &c);
bool parse(const QString &text, std::vector<Code> &out, QString *why = 0);

// Codes made by "Freeze" in the cheat search: never written to the game file.
extern const char *const FreezePrefix;
bool isFrozen(const Code &c);

QString gameKey();                          // product number or ST-V name, "" if unknown
QString fileOf(const QString &key);
void gameLoaded();                          // loads the cheats of the game
void save();                                // after every change of the list
void gameClosing();

}

#endif
