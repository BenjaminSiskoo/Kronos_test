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
#include <QApplication>
#include <QBoxLayout>
#include <QClipboard>
#include <QDialogButtonBox>
#include <QFile>
#include <QHeaderView>
#include <QLabel>
#include <QLineEdit>
#include <QPlainTextEdit>
#include <QSignalBlocker>
#include "UICheats.h"
#include "UICheatAR.h"
#include "UICheatRaw.h"
#include "../CommonDialogs.h"

using CheatStore::Code;

static QString tr_( const char* s ) { return QtYabause::translate( QString::fromUtf8( s ) ); }

UICheats::UICheats( QWidget* p )
    : QDialog( p )
{
    setupUi( this );
    if ( p && !p->isFullScreen() )
        setWindowFlags( Qt::Sheet );

    twCheats->setColumnCount( 2 );
    twCheats->setHeaderLabels( QStringList() << tr_( "Cheat" ) << tr_( "Codes" ) );
    twCheats->header()->setSectionResizeMode( 0, QHeaderView::ResizeToContents );
    twCheats->setRootIsDecorated( false );

    pbEdit = new QPushButton( tr_( "Edit..." ), this );
    pbCopy = new QPushButton( tr_( "Copy codes" ), this );
    QHBoxLayout* row = new QHBoxLayout();
    row->addWidget( pbEdit );
    row->addWidget( pbCopy );
    pbEnableAll = new QPushButton( tr_( "Enable all" ), this );
    pbDisableAll = new QPushButton( tr_( "Disable all" ), this );
    row->addWidget( pbEnableAll );
    row->addWidget( pbDisableAll );
    row->addStretch();
    QLabel* auto_ = new QLabel( tr_( "The list is saved and loaded again for each game." ), this );
    row->addWidget( auto_ );
    static_cast<QBoxLayout*>( layout() )->insertLayout( 1, row );
    connect( pbEdit, SIGNAL( clicked() ), this, SLOT( editCheat() ) );
    connect( pbCopy, SIGNAL( clicked() ), this, SLOT( copyCheat() ) );
    connect( pbEnableAll, SIGNAL( clicked() ), this, SLOT( enableAll() ) );
    connect( pbDisableAll, SIGNAL( clicked() ), this, SLOT( disableAll() ) );

    // a long list (a database entry, a search) is looked through by text
    leFilter = new QLineEdit( this );
    leFilter->setClearButtonEnabled( true );
    leFilter->setPlaceholderText( tr_( "Filter..." ) );
    static_cast<QBoxLayout*>( layout() )->insertWidget( 0, leFilter );
    connect( leFilter, SIGNAL( textChanged( const QString& ) ), this, SLOT( on_leFilter_textChanged( const QString& ) ) );

    reload();
    QtYabause::retranslateWidget( this );
}

void UICheats::reload( int select )
{
    QSignalBlocker block( twCheats );
    twCheats->clear();
    mCodes = CheatStore::read();
    mGroups = CheatStore::groups( mCodes );
    for ( size_t g = 0; g < mGroups.size(); g++ )
    {
        const CheatStore::Group& gr = mGroups[g];
        QStringList codes;
        int on = 0;
        for ( int i = gr.first; i < gr.first + gr.count; i++ )
        {
            codes << CheatStore::toText( mCodes[i] );
            on += mCodes[i].enable ? 1 : 0;
        }
        QTreeWidgetItem* it = new QTreeWidgetItem( twCheats );
        const QString d = mCodes[gr.first].desc;
        it->setText( 0, d.isEmpty() ? tr_( "(no description)" ) : d );
        it->setText( 1, codes.join( " ; " ) );
        it->setToolTip( 1, codes.join( "\n" ) );
        it->setCheckState( 0, on == gr.count ? Qt::Checked : on ? Qt::PartiallyChecked : Qt::Unchecked );
    }
    if ( select >= 0 && select < twCheats->topLevelItemCount() )
        twCheats->setCurrentItem( twCheats->topLevelItem( select ) );
    pbClear->setEnabled( !mCodes.empty() );
    pbSaveFile->setEnabled( !mCodes.empty() );
    pbEnableAll->setEnabled( !mCodes.empty() );
    pbDisableAll->setEnabled( !mCodes.empty() );
    applyFilter();
    on_twCheats_itemSelectionChanged();
}

// Hides the cheats that contain no word of the filter, in the description or
// in the codes (so that an address can be looked for too).
void UICheats::applyFilter()
{
    const QString f = leFilter ? leFilter->text().trimmed() : QString();
    for ( int i = 0; i < twCheats->topLevelItemCount(); i++ )
    {
        QTreeWidgetItem* it = twCheats->topLevelItem( i );
        it->setHidden( !f.isEmpty() && !it->text( 0 ).contains( f, Qt::CaseInsensitive )
                                    && !it->text( 1 ).contains( f, Qt::CaseInsensitive ) );
    }
}

void UICheats::on_leFilter_textChanged( const QString& ) { applyFilter(); }

// Every cheat that is shown (the whole list when there is no filter).
void UICheats::setAllEnabled( bool on )
{
    for ( size_t g = 0; g < mGroups.size(); g++ )
    {
        if ( twCheats->topLevelItem( (int)g )->isHidden() )
            continue;
        for ( int i = mGroups[g].first; i < mGroups[g].first + mGroups[g].count; i++ )
            mCodes[i].enable = on ? 1 : 0;
    }
    store( currentRow() );
}

// mCodes changed: into the engine, the file of the game and the window.
void UICheats::store( int select )
{
    if ( !CheatStore::write( mCodes ) )
        CommonDialogs::error( tr_( "Unable to add code" ) );
    CheatStore::save();
    reload( select );
}

int UICheats::currentRow() const
{
    QTreeWidgetItem* it = twCheats->currentItem();
    return it && it->isSelected() ? twCheats->indexOfTopLevelItem( it ) : -1;
}

bool UICheats::addText( const QString& text, const QString& description, QString* why )
{
    std::vector<Code> add;
    if ( !CheatStore::parse( text, add, why ) )
        return false;
    QString d = description.trimmed();
    // several codes of one cheat are kept together by their description
    if ( d.isEmpty() && add.size() > 1 )
        d = tr_( "Cheat %1" ).arg( mGroups.size() + 1 );
    for ( size_t i = 0; i < add.size(); i++ )
    {
        add[i].desc = d;
        mCodes.push_back( add[i] );
    }
    store();
    twCheats->setCurrentItem( twCheats->topLevelItem( twCheats->topLevelItemCount() - 1 ) );
    return true;
}

bool UICheats::replaceCheat( int row, const QString& text, const QString& description, QString* why )
{
    if ( row < 0 || row >= (int)mGroups.size() )
        return false;
    std::vector<Code> add;
    if ( !CheatStore::parse( text, add, why ) )
        return false;
    const CheatStore::Group gr = mGroups[row];
    QString d = description.trimmed();
    if ( d.isEmpty() && add.size() > 1 )
        d = tr_( "Cheat %1" ).arg( row + 1 );
    for ( size_t i = 0; i < add.size(); i++ )
    {
        add[i].desc = d;
        add[i].enable = mCodes[gr.first].enable;
    }
    mCodes.erase( mCodes.begin() + gr.first, mCodes.begin() + gr.first + gr.count );
    mCodes.insert( mCodes.begin() + gr.first, add.begin(), add.end() );
    store( row );
    return true;
}

void UICheats::removeCheat( int row )
{
    if ( row < 0 || row >= (int)mGroups.size() )
        return;
    const CheatStore::Group gr = mGroups[row];
    mCodes.erase( mCodes.begin() + gr.first, mCodes.begin() + gr.first + gr.count );
    store();
}

// A condition and the code it controls are always switched together.
void UICheats::setCheatEnabled( int row, bool on )
{
    if ( row < 0 || row >= (int)mGroups.size() )
        return;
    const CheatStore::Group gr = mGroups[row];
    for ( int i = gr.first; i < gr.first + gr.count; i++ )
        mCodes[i].enable = on ? 1 : 0;
    store( row );
}

QString UICheats::cheatText( int row ) const
{
    if ( row < 0 || row >= (int)mGroups.size() )
        return QString();
    QStringList codes;
    for ( int i = mGroups[row].first; i < mGroups[row].first + mGroups[row].count; i++ )
        codes << CheatStore::toText( mCodes[i] );
    return codes.join( "\n" );
}

void UICheats::on_twCheats_itemSelectionChanged()
{
    const bool one = currentRow() >= 0;
    pbDelete->setEnabled( one );
    pbEdit->setEnabled( one );
    pbCopy->setEnabled( one );
}

void UICheats::on_twCheats_itemChanged( QTreeWidgetItem* it, int column )
{
    if ( !it || column != 0 )
        return;
    const int row = twCheats->indexOfTopLevelItem( it );
    const bool on = it->checkState( 0 ) != Qt::Unchecked;
    // the list is rebuilt: not from inside the signal of one of its items
    QMetaObject::invokeMethod( this, [this, row, on]() { setCheatEnabled( row, on ); }, Qt::QueuedConnection );
}

void UICheats::on_twCheats_itemDoubleClicked( QTreeWidgetItem*, int ) { editCheat(); }

void UICheats::editCheat()
{
    const int row = currentRow();
    if ( row < 0 )
        return;
    QDialog d( this );
    d.setWindowTitle( tr_( "Edit cheat" ) );
    QVBoxLayout* v = new QVBoxLayout( &d );
    v->addWidget( new QLabel( tr_( "Description :" ), &d ) );
    QLineEdit* name = new QLineEdit( mCodes[mGroups[row].first].desc, &d );
    v->addWidget( name );
    v->addWidget( new QLabel( tr_( "Codes, one per line (1: word, 3: byte, D: condition, or BYTE/WORD/LONG/IF address value)" ), &d ) );
    QPlainTextEdit* codes = new QPlainTextEdit( cheatText( row ), &d );
    v->addWidget( codes );
    QLabel* err = new QLabel( &d );
    err->setWordWrap( true );
    v->addWidget( err );
    QDialogButtonBox* bb = new QDialogButtonBox( QDialogButtonBox::Ok | QDialogButtonBox::Cancel, &d );
    v->addWidget( bb );
    connect( bb, &QDialogButtonBox::rejected, &d, &QDialog::reject );
    connect( bb, &QDialogButtonBox::accepted, &d, [&]() {
        QString why;
        if ( replaceCheat( row, codes->toPlainText(), name->text(), &why ) )
            d.accept();
        else
            err->setText( why );
    } );
    d.resize( 460, 300 );
    d.exec();
}

void UICheats::copyCheat()
{
    const int row = currentRow();
    if ( row >= 0 )
        QApplication::clipboard()->setText( cheatText( row ) );
}

void UICheats::on_pbDelete_clicked() { removeCheat( currentRow() ); }

void UICheats::on_pbClear_clicked()
{
    mCodes.clear();
    store();
}

void UICheats::on_pbAR_clicked()
{
    UICheatAR d( this );
    while ( d.exec() )
    {
        QString why;
        if ( addText( d.leCode->toPlainText(), d.teDescription->toPlainText(), &why ) )
            return;
        CommonDialogs::error( tr_( "Unable to add code" ) + "\n" + why );
    }
}

void UICheats::addRawCode( int t, const QString& a, const QString& v, const QString& d )
{
    bool bAddr, bVal;
    u32 addr = a.toUInt( &bAddr, 16 );
    u32 val = v.toUInt( &bVal, 16 );

    if ( !bAddr || !bVal )
    {
        CommonDialogs::error( tr_( "Invalid Address or Value" ) );
        return;
    }

    const Code c = { t, addr, val, 1, d.trimmed() };
    mCodes.push_back( c );
    store();
}

void UICheats::on_pbRaw_clicked()
{
    UICheatRaw d( this );
    if ( d.exec() && d.type() != -1 )
        addRawCode( d.type(), d.leAddress->text(), d.leValue->text(), d.teDescription->toPlainText() );
}

void UICheats::on_pbSaveFile_clicked()
{
    const QString s = CommonDialogs::getSaveFileName( ".", tr_( "Choose a cheat file to save to" ), tr_( "Kronos Cheat Files (*.yct);;All Files (*)" ) );
    if ( !s.isEmpty() )
        if ( CheatSave( QFile::encodeName( s ).constData() ) != 0 )
            CommonDialogs::error( tr_( "Unable to save file" ) );
}

void UICheats::on_pbLoadFile_clicked()
{
    const QString s = CommonDialogs::getOpenFileName( ".", tr_( "Choose a cheat file to open" ), tr_( "Kronos Cheat Files (*.yct);;All Files (*)" ) );
    if ( s.isEmpty() )
        return;

    // CheatLoad() returns -1 when the file cannot be opened (or memory runs
    // out), -2 when it is not a cheat file and -3 when it is truncated or
    // corrupted. On failure the codes already loaded are kept.
    const int ret = CheatLoad( QFile::encodeName( s ).constData() );
    if ( ret != 0 )
    {
        QString msg;
        switch ( ret )
        {
            case -2: msg = tr_( "This is not a Kronos cheat file" ); break;
            case -3: msg = tr_( "The cheat file is truncated or corrupted" ); break;
            default: msg = tr_( "Unable to load file" ); break;
        }
        CommonDialogs::error( msg );
        return;
    }
    CheatStore::save();
    reload();
}
