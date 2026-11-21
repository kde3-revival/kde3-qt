// Runtime platform, step 4: pixmaps in memory on Wayland give the same
// pixels as X11 pixmaps.  Writes PNGs into a directory:
//   rtpixmap DIR                 (QT3_PLATFORM=x11 or wayland)
//   rtpixmap -compare DIR1 DIR2  (no display needed: compares the PNGs)
#include <qapplication.h>
#include <qpixmap.h>
#include <qbitmap.h>
#include <qimage.h>
#include <qwmatrix.h>
#include <qdir.h>
#include <qstringlist.h>
#include <stdio.h>
#include <string.h>

static QImage pattern()
{
    QImage img( 64, 48, 32 );
    img.setAlphaBuffer( TRUE );
    for ( int y = 0; y < img.height(); y++ )
	for ( int x = 0; x < img.width(); x++ ) {
	    int a = ( x >= 40 && y >= 30 ) ? 0 : 255;	// a transparent corner
	    img.setPixel( x, y, qRgba( x * 4, y * 5, ( x ^ y ) * 8 & 255, a ) );
	}
    return img;
}

static void save( const QImage &img, const QString &dir, const char *name )
{
    QString f = dir + "/" + name + ".png";
    if ( !img.save( f, "PNG" ) )
	printf( "FAIL cannot save %s\n", f.latin1() );
}

static int compare( const QString &d1, const QString &d2 )
{
    QStringList files = QDir( d1 ).entryList( "*.png" );
    int fails = 0;
    for ( QStringList::Iterator it = files.begin(); it != files.end(); ++it ) {
	QImage a( d1 + "/" + *it ), b( d2 + "/" + *it );
	if ( a.isNull() || b.isNull() || a.size() != b.size() ) {
	    printf( "FAIL %s: missing or different size\n", (*it).latin1() );
	    fails++;
	    continue;
	}
	a = a.convertDepth( 32 );
	b = b.convertDepth( 32 );
	int diff = 0;
	for ( int y = 0; y < a.height(); y++ )
	    for ( int x = 0; x < a.width(); x++ ) {
		QRgb p = a.pixel( x, y ), q = b.pixel( x, y );
		if ( !a.hasAlphaBuffer() ) p |= 0xff000000;
		if ( !b.hasAlphaBuffer() ) q |= 0xff000000;
		if ( qAlpha( p ) == 0 && qAlpha( q ) == 0 )
		    continue;		// transparent: the colour does not matter
		if ( p != q )
		    diff++;
	    }
	printf( "%s %s: %d different pixels of %d\n", diff ? "FAIL" : "PASS",
		(*it).latin1(), diff, a.width() * a.height() );
	fails += diff != 0;
    }
    printf( "%d files, %d different\n", (int)files.count(), fails );
    return fails ? 1 : 0;
}

int main( int argc, char **argv )
{
    if ( argc == 4 && !strcmp( argv[1], "-compare" ) )
	return compare( argv[2], argv[3] );
    QApplication app( argc, argv );
    QString dir = argc > 1 ? argv[1] : ".";
    QDir().mkdir( dir );

    QImage img = pattern();
    QPixmap pm;
    pm.convertFromImage( img );
    save( pm.convertToImage(), dir, "roundtrip" );		// with a mask
    save( pm.mask()->convertToImage(), dir, "roundtrip-mask" );

    QPixmap filled( 40, 30 );
    filled.fill( QColor( 10, 200, 30 ) );
    save( filled.convertToImage(), dir, "fill" );

    QPixmap dst( 80, 60 );
    dst.fill( Qt::white );
    bitBlt( &dst, 8, 6, &pm, 0, 0, 64, 48 );			// masked
    bitBlt( &dst, 50, 40, &filled, 0, 0, 20, 15, Qt::XorROP );
    save( dst.convertToImage(), dir, "bitblt" );

    QPixmap c = pm;
    c.resize( 32, 24 );					// copy through bitBlt
    save( c.convertToImage(), dir, "resize" );

    static const uchar xbm[] = { 0xff, 0x00, 0x81, 0x7e, 0x55, 0xaa, 0x0f, 0xf0,
				 0x3c, 0xc3, 0x18, 0x24, 0x01, 0x80, 0xff, 0xff };
    QBitmap bm( 16, 8, xbm, TRUE );
    save( bm.convertToImage(), dir, "bitmap" );

    QWMatrix m;
    m.scale( 2.0, 1.5 );
    save( pm.xForm( m ).convertToImage(), dir, "xform-scale" );
    QWMatrix r;
    r.rotate( 90 );
    save( pm.xForm( r ).convertToImage(), dir, "xform-rotate" );

    QImage opaque = img.copy();
    opaque.setAlphaBuffer( FALSE );
    QPixmap op( opaque );
    printf( "hasAlpha %d/%d, depth %d, %s\n", pm.hasAlpha(), op.hasAlpha(), op.depth(),
	    dir.latin1() );
    save( op.convertToImage(), dir, "opaque" );
    printf( "done\n" );
    return 0;
}
