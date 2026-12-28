#include <QApplication>

#include "QtYabause.h"
#include "VolatileSettings.h"
#include "Settings.h"
#include "stv.h"
#include "ui/UIYabause.h"

#ifndef NO_CLI
#include "Arguments.h"
#endif

#if defined(HAVE_GDBSTUB) && HAVE_GDBSTUB
#include <QCoreApplication>
#include "gdb/stub.h"

/* Called by the GDB stub (ctrl/src/gdb/stub.c) while the target is halted and
   GDB is thinking: keeps the window alive (the stub runs inside a frame, the
   nested frame requests are dropped by YabauseGL::event()). Returns 0 when the
   main window was closed, the stub then lets the emulation resume. */
static int gdbStubIdle(void)
{
    QCoreApplication::processEvents(QEventLoop::AllEvents, 5);
    UIYabause* w = QtYabause::mainWindow(false);
    return !QCoreApplication::closingDown() && (w == NULL || w->isVisible());
}
#endif

int main( int argc, char** argv )
{
#ifdef _WIN32
    auto stdout_type = GetFileType(GetStdHandle(STD_OUTPUT_HANDLE));
    auto stderr_type = GetFileType(GetStdHandle(STD_ERROR_HANDLE));
    if (AttachConsole(ATTACH_PARENT_PROCESS)) {
        if (stdout_type == FILE_TYPE_UNKNOWN) freopen("CONOUT$", "w", stdout);
        if (stderr_type == FILE_TYPE_UNKNOWN) freopen("CONOUT$", "w", stderr);
    }
#endif

    QApplication::setAttribute(Qt::AA_UseDesktopOpenGL);
    /* Scale the interface with the display (4K screens). Qt 6 always does.
       PassThrough keeps the real factor: Qt 5 rounds 125 % down to 100 % and
       150 % up to 200 %. All of this must precede the QApplication. */
#if QT_VERSION < QT_VERSION_CHECK(6, 0, 0)
    QApplication::setAttribute(Qt::AA_EnableHighDpiScaling);
    QApplication::setAttribute(Qt::AA_UseHighDpiPixmaps);
#if QT_VERSION >= QT_VERSION_CHECK(5, 14, 0)
    QGuiApplication::setHighDpiScaleFactorRoundingPolicy(Qt::HighDpiScaleFactorRoundingPolicy::PassThrough);
#endif
#endif
    QApplication app( argc, argv );

    app.setApplicationName( QString( "Kronos v%1" ).arg( VERSION ) );
    Settings::setIniInformations();

#ifdef HAVE_LIBMINI18N
    if ( QtYabause::setTranslationFile() == -1 )
        qWarning( "Can't set translation file" );
#endif

#ifndef NO_CLI
    Arguments::parse();
#endif

#if defined(HAVE_GDBSTUB) && HAVE_GDBSTUB
    GdbStubSetIdleHook(gdbStubIdle);
#endif

    QtYabause::updateTitle();
    UIYabause* window = QtYabause::mainWindow();

    /* -f / --fullscreen and -a / --autostart are read by Arguments::parse()
       and applied by UIYabause once the GL window exists. They were handled a
       second time here. */
    window->show();

    QObject::connect( &app, SIGNAL( lastWindowClosed() ), &app, SLOT( quit() ) );
    
    int i = app.exec();
    QtYabause::closeTranslation();
    return i;
}
