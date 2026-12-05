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
#ifndef YABAUSETHREAD_H
#define YABAUSETHREAD_H

#include <QThread>
#include <QSize>
#include <QMutexLocker>
#include <QList>
#include <QByteArray>
#include <QVariant>

#include "QtYabause.h"

class CameraCapture;

class YabauseThread : public QObject
{
	Q_OBJECT

public:
	YabauseThread( QObject* owner = 0 );
	virtual ~YabauseThread();

	yabauseinit_struct* yabauseConf();
	bool emulationRunning();
	bool emulationPaused();
	inline int init() const { return mInit; }

	void SetCdInserted(bool state) {mIsCdIn=state;mIsCDDirty=true;};
	bool IsCDInserted() {return mIsCdIn;};
	void OpenTray();
	int CloseTray();
	/* disc change without restarting the emulator: tray left open, then
	   closed on the disc of the settings */
	void ejectDisc();
	bool isTrayOpen() const { return mTrayOpen; }
	bool insertDisc();

protected:
	yabauseinit_struct mYabauseConf;
	bool showFPS;
	QMutex mMutex;
	bool mPause;
	int mInit;

	void deInitEmulation();
	void loadCommandLineBinary();
	void dropCommandLineBinary();
	void resetYabauseConf();

	/* Chaines de mYabauseConf, voir YabauseThread.cpp. */
	const char *confString( const char *previous, const QByteArray &value );
	static QByteArray pathBytes( const QVariant &value );
	void retireConfStrings( const yabauseinit_struct &previous );
	void freeRetiredStrings();
	QList<char *> mRetiredStrings;
	bool mIsCdIn;
	bool mIsCDDirty;
	bool mTrayOpen;
	/* Print Club webcam (PrintClub/Camera), see CameraCapture.h */
	CameraCapture* mCamera;

public slots:
	void initEmulation();
	bool pauseEmulation( bool pause, bool reset );
	bool resetEmulation();
	void reloadControllers();
	void reloadCommPort();
	void reloadCamera();
	void reloadClock();
	void reloadSettings();

signals:
	void requestSize( const QSize& size );
	void requestFullscreen( bool fullscreen );
	void soundSettingsChanged();
	void gameLoaded();
	void error( const QString& error, bool internal = true );
	void pause( bool paused );
	void reset();
	void toggleEmulateMouse( bool enable, bool show );
	void emulationAlreadyPaused();
	void initDone();
};

#endif // YABAUSETHREAD_H
