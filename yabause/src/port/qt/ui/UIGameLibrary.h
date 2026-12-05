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

class QComboBox;
class QLineEdit;
class QListWidget;
class QPushButton;

/* Game library (disc images and ST-V games, played or found by a folder
   scan) and their covers. Covers are never downloaded:
   the image chosen by the user, else <data folder>/covers/<product number>.png
   (or .jpg), else an image with the name of the disc image next to it, else a
   drawn case showing the product number. */
namespace GameLibrary
{
	struct Entry
	{
		QString path;    // disc image, or "stv:<romset>"
		QString serial;  // product number of the IP header, ST-V: romset
		QString title;
		QString cover;   // image chosen by the user, may be empty
		QString dir;     // ST-V: ROM folder
		bool played = true;

		bool isSTV() const { return path.startsWith( "stv:" ); }
		bool exists() const;
	};

	QList<Entry> all();      // the games played last come first
	QList<Entry> recent();   // only the games that were played
	void add( const Entry& e );               // a game that is started
	int addScanned( const QList<Entry>& found ); // returns the number of new games
	/* product number and title of the IP header of a disc image; false if no
	   Saturn header can be read (compressed images are not read) */
	bool readHeader( const QString& file, QString& serial, QString& title, QString* discInfo = 0 );
	/* "CD-n/m" of the IP header; without a readable header, "(Disc n)" in the
	   file name (count is then 0: unknown) */
	bool discNumber( const QString& file, int& number, int& count );
	/* image of the following disc of the same game (the first one after the
	   last), searched next to the file and in the library; empty if none */
	QString nextDisc( const QString& file );
	void remove( const QString& path );
	void setCover( const QString& path, const QString& cover );
	void removeMissing();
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
	QString autoFile( const QString& dir, const QString& id );
	void save( const QString& stateFile, const QImage& frame );
	/* null when there is no thumbnail or when it is older than the state
	   (state written without one, for instance by another program) */
	QPixmap load( const QString& stateFile );
}

/* The game library, with covers, search, sorting and folder scans. */
class UIGameLibrary : public QDialog
{
public:
	explicit UIGameLibrary( QWidget* parent = 0 );
	GameLibrary::Entry selected() const { return mSelected; }

private:
	void fill();
	void updateButtons();
	void openCurrent();
	void chooseCover();
	void removeCurrent();
	void scanDiscs();
	void scanSTV();
	void contextMenu( const QPoint& pos );
	QString currentPath() const;

	QListWidget* mList;
	QPushButton* mOpen;
	QPushButton* mCover;
	QPushButton* mRemove;
	QPushButton* mClear;
	QLineEdit* mSearch;
	QComboBox* mSort;
	GameLibrary::Entry mSelected;
};

/* The ten save state slots of the running game, with their thumbnails. */
class UIStateBrowser : public QDialog
{
public:
	enum Action { None, Load, Save };

	UIStateBrowser( const QString& dir, const QString& serial, QWidget* parent = 0 );
	Action action() const { return mAction; }
	int slot() const;               // -1: the auto save
	QString selectedFile() const;

private:
	void choose( Action a );
	void updateButtons();
	void fill( int row );
	void deleteCurrent();

	QString mDir, mSerial;
	QListWidget* mList;
	QPushButton* mLoad;
	QPushButton* mSave;
	QPushButton* mDelete;
	Action mAction;
};

#endif // UIGAMELIBRARY_H
