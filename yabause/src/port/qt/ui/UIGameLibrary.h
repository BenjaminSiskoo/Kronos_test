/*  Copyright 2026 Kronos contributors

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
    Foundation, Inc., 51 Franklin Street, Fifth Floor, Boston, MA  02110-1301  USA
*/
#ifndef UIGAMELIBRARY_H
#define UIGAMELIBRARY_H

#include <QDialog>
#include <QImage>
#include <QList>
#include <QPixmap>
#include <QString>

class QListWidget;
class QPushButton;

/* Recent games (disc images) and their covers. Covers are never downloaded:
   the image chosen by the user, else <data folder>/covers/<product number>.png
   (or .jpg), else an image with the name of the disc image next to it, else a
   drawn case showing the product number. */
namespace GameLibrary
{
	struct Entry
	{
		QString path;    // disc image
		QString serial;  // product number of the IP header
		QString title;
		QString cover;   // image chosen by the user, may be empty
	};

	QList<Entry> recent();
	void add( const QString& path, const QString& serial, const QString& title );
	void remove( const QString& path );
	void setCover( const QString& path, const QString& cover );
	void clear();
	QString coversDir();
	QString label( const Entry& e );
	QPixmap cover( const Entry& e, const QSize& size );
}

/* Save states: file of a slot and its thumbnail (same name, .png). */
namespace StateThumbs
{
	QString slotFile( const QString& dir, const QString& serial, int slot );
	QString thumbFile( const QString& stateFile );
	void save( const QString& stateFile, const QImage& frame );
	/* null when there is no thumbnail or when it is older than the state
	   (state written without one, for instance by another program) */
	QPixmap load( const QString& stateFile );
}

/* Library of the recent games, with their covers. */
class UIGameLibrary : public QDialog
{
public:
	explicit UIGameLibrary( QWidget* parent = 0 );
	QString selectedPath() const { return mSelected; }

private:
	void fill();
	void updateButtons();
	void openCurrent();
	QString currentPath() const;

	QListWidget* mList;
	QPushButton* mOpen;
	QPushButton* mCover;
	QPushButton* mRemove;
	QPushButton* mClear;
	QString mSelected;
};

/* The ten save state slots of the running game, with their thumbnails. */
class UIStateBrowser : public QDialog
{
public:
	enum Action { None, Load, Save };

	UIStateBrowser( const QString& dir, const QString& serial, QWidget* parent = 0 );
	Action action() const { return mAction; }
	int slot() const;

private:
	void choose( Action a );
	void updateButtons();

	QListWidget* mList;
	QPushButton* mLoad;
	QPushButton* mSave;
	Action mAction;
};

#endif // UIGAMELIBRARY_H
