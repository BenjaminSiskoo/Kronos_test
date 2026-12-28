/*  Copyright 2005 Guillaume Duhamel
	Copyright 2005-2006 Theo Berkau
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
#ifndef YABAUSEGL_H
#define YABAUSEGL_H

#ifdef HAVE_LIBGL
#include <QOpenGLWindow>
#include <QOpenGLFunctions>

class YabauseGL : public QOpenGLWindow, protected QOpenGLFunctions
#else
#include <QWidget>
#include <QImage>
class YabauseGL : public QWidget
#endif
{
	Q_OBJECT

public:

	YabauseGL( );

	void updateView( const QSize& size = QSize() );
	void swapBuffers();
	void getScale(float *xRatio, float *yRatio, int *xUp, int *yUp);
	void pause(bool);
  QImage grabFrameBuffer();
	void makeCurrent();
	bool isPaused() { return mPause;}
	/* Tool-assisted speedruns: runs exactly one frame while the emulation is
	   paused (frame advance). Returns false if a frame is already being
	   emulated (called from a nested event loop). */
	bool stepFrame();
	bool inFrame() const { return mInFrame; }

	/* Presentation of the frames on the host display ("Video/SwapMode").
	   This is independent of the speed limiter of the core (the
	   "General/EnableVSync" setting, which only decides whether the core
	   waits for the console frame rate): the limiter stays the master clock,
	   the swap interval only decides whether the host waits for its vertical
	   blank before showing a finished frame. */
	enum SwapMode {
		SwapOff = 0,      /* no wait: lowest latency, tearing possible */
		SwapVSync = 1,    /* wait for the vertical blank: no tearing */
		SwapAdaptive = 2  /* vertical blank, but a late frame is shown at once
		                     (needs the swap control tear extension; falls
		                     back to SwapVSync when it is not there) */
	};
	/* Can be called from the settings dialog at any time: the new mode is
	   applied at the next swap. lowLatency makes the swap wait until the
	   display has taken the frame (glFinish) so that the driver cannot queue
	   frames ahead; it has no effect with SwapOff. */
	static void setRequestedSwapMode(int mode, bool lowLatency);

private:
	void requestFrame();
	/* Gives the video core the size of the window in physical pixels. */
	void resizeCore(const QSize& size);
	void pauseFrame();
	void applySwapInterval();
Q_SIGNALS:
	void glInitialized();
public:
	QImage grabPresentedFrame();
signals:
	void emulationPaused();
	/* The movie code asked to stop on this very frame (seek target reached,
	   end of a read-only playback): no further frame has been requested. */
	void pauseRequested();
	void frameSwapped();

protected:
        void initializeGL() override;
        void resizeGL(int width, int height) override;
        /* Re-draws the last composed frame while the emulation is paused, see
           YabauseGL::paintGL(). */
        void paintGL() override;
        void keyPressEvent( QKeyEvent* e ) override;
        void keyReleaseEvent( QKeyEvent* e ) override;

protected:
    bool event(QEvent *event) override;

		bool mPause;
		/* Re-entrancy guard for YabauseExec(). See YabauseGL::event(). */
		bool mInFrame = false;
		/* Swap interval last handed to the driver (-1 adaptive, 0 off, 1 on);
		   99 = nothing applied yet. */
		int mAppliedInterval = 99;
		/* Device pixel ratio the video core was last sized with. */
		qreal mPixelRatio = 1.0;

};

struct FrameRequest : public QEvent
{
	static const QEvent::Type mType = static_cast<QEvent::Type>(2000);
	FrameRequest():QEvent(mType){};
};
struct FrameStop : public QEvent
{
	static const QEvent::Type mType = static_cast<QEvent::Type>(2200);
	FrameStop():QEvent(mType){};
};
#endif // YABAUSEGL_H
