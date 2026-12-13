/*	Copyright 2008 Filipe Azevedo <pasnox@gmail.com>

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
#ifndef UICHEATS_H
#define UICHEATS_H

#include "ui_UICheats.h"
#include "../QtYabause.h"
#include "CheatStore.h"
#include <QPushButton>
#include <QLineEdit>

class UICheats : public QDialog, public Ui::UICheats
{
	Q_OBJECT

public:
	UICheats( QWidget* parent = 0 );

	// ---- used by the tests too ----
	bool addText( const QString& codes, const QString& description, QString* why = 0 );
	bool replaceCheat( int row, const QString& codes, const QString& description, QString* why = 0 );
	void removeCheat( int row );
	void setCheatEnabled( int row, bool on );
	QString cheatText( int row ) const;

protected:
	std::vector<CheatStore::Code> mCodes;
	std::vector<CheatStore::Group> mGroups;
	QPushButton* pbEdit;
	QPushButton* pbCopy;
	QPushButton* pbEnableAll;
	QPushButton* pbDisableAll;
	QLineEdit* leFilter;

	void reload( int select = -1 );
	void applyFilter();
	void setAllEnabled( bool on );
	void store( int select = -1 );
	void addRawCode( int type, const QString& address, const QString& value, const QString& description );
	int currentRow() const;

protected slots:
	void on_twCheats_itemSelectionChanged();
	void on_twCheats_itemChanged( QTreeWidgetItem* item, int column );
	void on_twCheats_itemDoubleClicked( QTreeWidgetItem* item, int column );
	void on_pbDelete_clicked();
	void on_pbClear_clicked();
	void on_pbAR_clicked();
	void on_pbRaw_clicked();
	void on_pbSaveFile_clicked();
	void on_pbLoadFile_clicked();
	void editCheat();
	void copyCheat();
	void on_leFilter_textChanged( const QString& );
	void enableAll() { setAllEnabled( true ); }
	void disableAll() { setAllEnabled( false ); }
};

#endif // UICHEATS_H
