// Runtime platform, step 3: a QApplication without windows starts, runs its
// event loop (a timer) and quits, on X11 and on Wayland.
#include <qapplication.h>
#include <qtimer.h>
#include <qcolor.h>
#include <qfont.h>
#include <qpaintdevice.h>
#include <stdio.h>

extern bool qt_wayland;

int main( int argc, char **argv )
{
    QApplication app( argc, argv );
    printf( "platform %s, display %p, depth %d, dpi %d, red pixel 0x%06x\n",
	    qt_wayland ? "wayland" : "x11", (void*)QPaintDevice::x11AppDisplay(),
	    QPaintDevice::x11AppDepth(), QPaintDevice::x11AppDpiY(),
	    QColor( 255, 0, 0 ).pixel() );
    QTimer::singleShot( 300, &app, SLOT(quit()) );
    int r = app.exec();
    printf( "event loop done (%d)\n", r );
    return r;
}
