// Runtime platform: QPainter micro-benchmark, to check that the X11 path
// does not get slower with the Wayland back end in the same library.
// Prints the client CPU time (user+sys, less noisy than wall time, which
// includes the X server) and the wall time per section, best of N runs.
//   rtbench [runs]
#include <qapplication.h>
#include <qpainter.h>
#include <qpixmap.h>
#include <qimage.h>
#include <qwidget.h>
#include <qfont.h>
#include <sys/resource.h>
#include <sys/time.h>
#include <stdio.h>
#include <stdlib.h>

static double cpu()
{
    struct rusage r;
    getrusage( RUSAGE_SELF, &r );
    return r.ru_utime.tv_sec + r.ru_utime.tv_usec / 1e6 + r.ru_stime.tv_sec + r.ru_stime.tv_usec / 1e6;
}

static double wall()
{
    struct timeval t;
    gettimeofday( &t, 0 );
    return t.tv_sec + t.tv_usec / 1e6;
}

static void primitives( QPaintDevice *pd )
{
    QPainter p( pd );
    for ( int i = 0; i < 200000; i++ ) {
	p.setPen( QColor( i & 255, (i >> 2) & 255, 128 ) );
	p.drawLine( i % 300, 0, 299 - i % 300, 199 );
	p.drawPoint( i % 300, i % 200 );
	p.fillRect( i % 280, i % 180, 20, 20, QColor( 0, i & 255, 0 ) );
	p.drawRect( i % 250, i % 150, 50, 50 );
    }
}

static void xformed( QPaintDevice *pd )
{
    QPainter p( pd );
    p.translate( 10, 10 );
    p.scale( 1.5, 1.5 );
    for ( int i = 0; i < 100000; i++ ) {
	p.setBrush( QColor( i & 255, 0, 0 ) );
	p.drawEllipse( i % 150, i % 100, 30, 20 );
	p.drawLine( 0, i % 100, 150, 100 - i % 100 );
    }
}

static void text( QPaintDevice *pd )
{
    QPainter p( pd );
    p.setFont( QFont( "Sans", 10 ) );
    for ( int i = 0; i < 40000; i++ )
	p.drawText( 5, 15 + i % 180, QString( "The quick brown fox %1" ).arg( i ) );
}

static void pixmaps( QPaintDevice *pd )
{
    QPixmap small( 32, 32 );
    small.fill( Qt::blue );
    QPainter p( pd );
    for ( int i = 0; i < 100000; i++ )
	p.drawPixmap( i % 268, i % 168, small );
}

static void convert()
{
    QPixmap pm( 300, 200 );
    pm.fill( Qt::white );
    for ( int i = 0; i < 500; i++ ) {
	QImage img = pm.convertToImage();
	pm.convertFromImage( img );
    }
}

static void widgets()
{
    for ( int i = 0; i < 3000; i++ ) {
	QWidget *w = new QWidget;
	w->setGeometry( 10, 10, 100, 100 );
	for ( int j = 0; j < 10; j++ )
	    (void) new QWidget( w );
	delete w;
    }
}

typedef void (*Fn)( QPaintDevice * );

int main( int argc, char **argv )
{
    QApplication app( argc, argv );
    int runs = argc > 1 ? atoi( argv[1] ) : 5;
    QPixmap pm( 300, 200 );
    pm.fill( Qt::white );
    struct { const char *name; Fn fn; } tests[] = {
	{ "primitives", primitives }, { "xformed", xformed },
	{ "text", text }, { "pixmaps", pixmaps },
	{ "convert", 0 }, { "widgets", 0 } };
    double tc = 0, tw = 0;
    for ( unsigned t = 0; t < sizeof(tests) / sizeof(tests[0]); t++ ) {
	double bc = 1e9, bw = 1e9;
	for ( int r = 0; r < runs; r++ ) {
	    QApplication::syncX();
	    double c0 = cpu(), w0 = wall();
	    if ( tests[t].fn )
		tests[t].fn( &pm );
	    else if ( t == 4 )
		convert();
	    else
		widgets();
	    QApplication::syncX();
	    double c = cpu() - c0, w = wall() - w0;
	    if ( c < bc ) bc = c;
	    if ( w < bw ) bw = w;
	}
	printf( "%-11s cpu %7.1f ms  wall %7.1f ms\n", tests[t].name, bc * 1e3, bw * 1e3 );
	tc += bc; tw += bw;
    }
    printf( "%-11s cpu %7.1f ms  wall %7.1f ms\n", "total", tc * 1e3, tw * 1e3 );
    return 0;
}
