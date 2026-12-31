/*  Copyright 2005 Guillaume Duhamel
	Copyright 2005-2006, 2013 Theo Berkau
	Copyright 2008 Filipe Azevedo <pasnox@gmail.com>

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
#ifndef UIYABAUSE_H
#define UIYABAUSE_H

#include "ui_UIYabause.h"
#include "../YabauseThread.h"
#include "UICheatSearch.h"
#include "UIGameLibrary.h"
#include <QTimer>
#include <QPointer>

class YabauseGL;
class QPlainTextEdit;
class QDockWidget;
class QActionGroup;

enum ACTIONS_ENUM
{
	ACTION_NONE = -1,
};

class YabauseLocker
{
public:
	YabauseLocker( YabauseThread* yt, int action = ACTION_NONE, void *bundle = NULL)
	{
		Q_ASSERT( yt );
		mThread = yt;
		//mForceRun = fr;
		mRunning = mThread->emulationRunning();
		mPaused = mThread->emulationPaused();
		mAction = action;
		mBundle = bundle;
		mKeep = false;
		if (action == ACTION_NONE) {
			if ( mRunning && !mPaused )
				mThread->pauseEmulation( true, false );
			else
				emit mThread->emulationAlreadyPaused();
		}
	}
	void lock() {
		if (mAction != ACTION_NONE) {
			if ( mRunning && !mPaused )
				mThread->pauseEmulation( true, false );
			else
				emit mThread->emulationAlreadyPaused();
		}
	}
	void step(){
		if ( mThread->emulationPaused() ) {
			YabauseExec();
		}
	}

	bool isPaused() {
		return mRunning && !mPaused;
	}

	int popAction() {
		int ret = mAction;
		mAction = ACTION_NONE;
		return ret;
	}
	void* popBundle() {
		void *ret = mBundle;
		mBundle = NULL;
		return ret;
	}
	// The caller takes over the pause: the emulation is not resumed on delete
	void keepPaused() { mKeep = true; }
	~YabauseLocker()
	{
		/* init() < 0: the new game could not be started, nothing to resume */
		if ( ( mRunning && !mPaused && !mKeep && mThread->init() >= 0 ) /*|| mForceRun*/ ) {
			mThread->pauseEmulation( false, false );
		}
	}

protected:
	YabauseThread* mThread;
	bool mRunning;
	bool mPaused;
	int mAction;
	void *mBundle;
	bool mKeep;
	//bool mForceRun;
};

#include <functional>

class UIYabause : public QMainWindow, public Ui::UIYabause
{
	Q_OBJECT

public:
	UIYabause( QWidget* parent = 0 );
	~UIYabause();

	void swapBuffers();
	// Graphics editor: the next left click in the game screen is given to
	// "pick" in emulated screen dots (x = -1 when cancelled by a right click).
	void setScreenPick( std::function<void(int, int, const QPoint&)> pick );
	virtual bool eventFilter( QObject* o, QEvent* e );

	// Outils de TAS (voir UIYabause.cpp). tasSeek() : place le film a
	// 'frame' trames executees ; tasSeekFinished() est emis une fois arrive.
	bool tasSeek( int frame, bool resume = false );
	bool tasSeeking() const { return mSeeking; }
	YabauseGL* yabauseGL() const { return mYabauseGL; }

	YabauseThread* mYabauseThread;
private:
	void takeScreenshot(void);
	void saveSlot(int a);
	void loadSlot(int a);
	bool loadStateFile( const QString& file );
	void forgetUndoState();
	QString currentDiscImage() const;
	void insertNextDisc();
	void closeTrayLater();
	void undoLoad();
	void autoSave();
	void offerResume();
	QString stateId() const;
	void openLibraryEntry( const GameLibrary::Entry& e );
	void backgroundPause( Qt::ApplicationState state );
	// state of the machine before the last state load
	QByteArray mUndoState;
	QAction* aUndoLoad = nullptr;
	bool mPausedByFocus = false;
	bool mRunAfterLoad = false;  // game chosen in the library: start it
	bool mRanSinceLoad = false;  // something to auto save
	void saveSlotAs();
	void loadSlotAs();
	// Films d'entrees (movie.c)
	void createMovieMenu();
	void movieRecord();
	void moviePlay();
	void tasSetSpeed( int percent );
	void tasEndSeek();
	int loadGameFromFile(QString const & fullFilePath);
	int loadCDRom();
	void openSettingsOnTabs(int index);
protected:
	YabauseGL* mYabauseGL;
	YabauseLocker *mLocker;

	QDockWidget* mLogDock;
	QPlainTextEdit* teLog;
	bool mCanLog;
	// Log dock: size to give back to it the first time it is shown docked
	// (-1 = none), see restoreLogDockState()
	int mLogDockSize;
	void restoreLogDockState();
	void saveLogDockState();
	bool mInit;
	bool mNeedResize;
	QPointer<UICheatSearch> mCheatSearch;
	int oldMouseX, oldMouseY;
	bool mouseCaptured;
	bool cursorShown;

	float mouseXRatio, mouseYRatio;
	int mouseXUp, mouseYUp;
	int mouseSensitivity;
	bool emulateMouse;
	std::function<void(int, int, const QPoint&)> mScreenPick;
	int showMenuBarHeight;
	QTimer* hideMouseTimer;
	QTimer* mouseCursorTimer;
	// Films d'entrees
	QMenu* mMovieMenu;
	QAction* aMovieRecord;
	QAction* aMoviePlay;
	QAction* aMovieStop;
	QAction* aMovieReadOnly;
	QTimer* mMovieTimer;
	QString mMovieTitleSuffix;
	// Outils de TAS
	QAction* aTasFrameAdvance;
	bool mStartupDone;          // start up actions of the first GL resize done
	QAction* aSoundMute = nullptr;
	void createSoundActions();
	void createLibraryActions();
	void openGameLibrary();
	void openStateBrowser();
	void openGame( const QString& path );
	void screenshotMessage( const QString& file );
	QString statesDir() const;
	void stepVolume( int delta );
	void soundOsd( const char* key, const QString& value = QString() );
	QString soundGameId() const;
	int soundVolume() const;
public:
	static QString soundVolumeText( int volume, bool decibels );
protected:
	QAction* aSkipFmv; // F8 : passer la scene de dessin anime en cours (ST-V Yatterman Plus)
	QAction* aTasSkipLag;
	QAction* aTasFastForward;
	QMenu* mTasSpeedMenu;
	QActionGroup* mTasSpeedGroup;
	QAction* aTasSlower;
	QAction* aTasFaster;
	QAction* aTasOSD;
	QAction* aTasEditor;
	QAction* aTasRamWatch;
	// Rewind (Tools > Rewind)
	QAction* aRewind;
	QAction* aRewindEnable;
	// Rewind held down: the emulation stays paused and a timer steps back
	QTimer* mRewindTimer = NULL;
	bool mRewindKeyDown = false;     // the key was pressed and not released yet
	bool mRewindActive = false;      // stepping on the timer
	bool mRewindWasRunning = false;  // resume the emulation at the end
	bool mSeeking;      // avance rapide vers la trame demandee par tasSeek()
	bool mSeekResume;   // reprendre l'emulation une fois arrive
	QList <translation_struct> translations;
	virtual void showEvent( QShowEvent* event );
	virtual void closeEvent( QCloseEvent* event );
	/* Ctrl/Alt + digit shortcuts on layouts where the digits need Shift */
	bool triggerDigitShortcut( QKeyEvent* e );
	virtual void keyPressEvent( QKeyEvent* event );
	virtual void keyReleaseEvent( QKeyEvent* event );
	virtual void changeEvent( QEvent* event ) override;
	virtual void leaveEvent(QEvent * event);
	virtual void mousePressEvent( QMouseEvent* event );
	virtual void mouseReleaseEvent( QMouseEvent* event );
	virtual void mouseMoveEvent( QMouseEvent* event );
	virtual void resizeEvent( QResizeEvent* event );
	virtual void dragEnterEvent(QDragEnterEvent* e) override;
	virtual void dropEvent(QDropEvent* e) override;

public slots:
	void appendLog( const char* msg );
	void appendLogText( const QString& text );
	void logContextMenu( const QPoint& pos );
	void logDockVisibilityChanged( bool visible );
	void pause( bool paused );
	void reset();
	void hideMouse();
	void cursorRestore();
	void toggleEmulateMouse( bool enable, bool show );

	void installSH2BreakpointHandlers();
	bool ensureCoreReady();
	void breakpointHandlerMSH2(breakpoint_userdata *userdata);
	void breakpointHandlerSSH2(breakpoint_userdata *userdata);
	void breakpointHandlerM68K();
	void breakpointHandlerSCUDSP();
	void breakpointHandlerSCSPDSP();
	void runActions();
	void runActionsAlreadyPaused();
	// Films d'entrees
	void movieRecordTriggered();
	void moviePlayTriggered();
	void movieStopTriggered();
	void movieReadOnlyTriggered();
	void movieTimerTick();
	// Outils de TAS
	void tasFrameAdvance();
	void skipFmvTriggered();
	void rewindTriggered();
	void rewindEnableToggled( bool toggled );
	void rewindStepPaused();
	void rewindTick();
	void rewindEnd();
	void tasSkipLagToggled( bool toggled );
	void tasFastForwardToggled( bool toggled );
	void tasSpeedTriggered( QAction* action );
	void tasSlowerTriggered();
	void tasFasterTriggered();
	void tasOSDToggled( bool toggled );
	void tasEditorTriggered();
	void tasRamWatchTriggered();
	void tasPauseRequested();
protected slots:
	void errorReceived( const QString& error, bool internal = true );
	void sizeRequested( const QSize& size );
	void toggleFullscreen( int width, int height, bool f, int videoFormat );
	void fullscreenRequested( bool fullscreen );
	void refreshStatesActions();
   void adjustHeight(int & height);
	// file menu
	void on_aFileSettings_triggered();
	void on_aFileOpenISO_triggered();
	void on_aFileOpenCDRom_triggered();
	void on_aFileOpenSTV_triggered();
	void on_mFileSaveState_triggered( QAction* );
	void on_mFileLoadState_triggered( QAction* );
	void on_aFileSaveStateAs_triggered();
	void on_aFileLoadStateAs_triggered();
	void on_aFileScreenshot_triggered();
	void on_aFileQuit_triggered();
	// emulation menu
	void on_aEmulationRun_triggered();
	void on_aEmulationPause_triggered();
	void on_aEmulationReset_triggered();
	void on_aEmulationVSync_toggled( bool toggled );
	// tools
	void on_aToolsBackupManager_triggered();
	void on_aToolsCheatsList_triggered();
	void on_aToolsCheatSearch_triggered();
	void on_aToolsTransfer_triggered();
	// view menu
	void on_aViewFPS_triggered( bool toggled );
	void on_aViewLayerVdp1_triggered();
	void on_aViewLayerNBG0_triggered();
	void on_aViewLayerNBG1_triggered();
	void on_aViewLayerNBG2_triggered();
	void on_aViewLayerNBG3_triggered();
	void on_aViewLayerRBG0_triggered();
	void on_aViewLayerRBG1_triggered();
	void on_aViewFullscreen_triggered( bool b );
	// debug menu
	void on_aViewDebugMSH2_triggered();
	void on_aViewDebugSSH2_triggered();
	void on_aViewDebugVDP1_triggered();
	void on_aViewDebugVDP2_triggered();
	void on_aViewDebugGfxEditor_triggered();
	void on_aViewDebugTextEditor_triggered();
	void on_aViewDebugM68K_triggered();
	void on_aViewDebugSH2Profile_triggered();
	void on_aViewDebugLuaConsole_triggered();
        void on_aViewDebugSCSP_triggered();
        void on_aViewDebugSCSPChan_triggered();
	void on_aViewDebugSCUDSP_triggered();
	void on_aViewDebugSCSPDSP_triggered();
	void on_aViewDebugMemoryEditor_triggered();
	// help menu
	void on_aHelpReport_triggered();
	void on_aHelpCompatibilityList_triggered();
	void on_aHelpAbout_triggered();
	// toolbar
	void on_aSound_triggered();
	void on_cbSound_toggled( bool toggled );
	void on_sVolume_valueChanged( int value );
	void applySoundSettings();
	void rememberGame();
	void applicationStateChanged( Qt::ApplicationState state );
	void on_cbVideoDriver_currentIndexChanged( int id );
	void sendThreadReset();
	void threadInitialized();
signals:
	void requestReset();
	// une trame vient d'etre executee par l'avance image par image
	void tasFrameStepped();
	// tasSeek() est arrive (ou a ete abandonne)
	void tasSeekFinished();
};

#endif // UIYABAUSE_H
