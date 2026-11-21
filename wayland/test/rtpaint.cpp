// Runtime platform, step 4b: QPainter on pixmaps gives the same pixels on
// Wayland (QGfxRaster in memory) as on X11 (the X server).  Writes PNGs:
//   rtpaint DIR                  (QT3_PLATFORM=x11 or wayland)
//   rtpaint -compare DIR1 DIR2   (no display needed)
// x-*.png must be identical (rectangles, fills, horizontal and vertical
// lines, points, pixmaps, clipping, raster operations, bitmaps);
// text-*.png (step 5: Xft on X11, the FreeType engine on Wayland) are
// compared like t-*.png, and the text measurements are printed (the
// same on both);
// i-*.png are only reported;
// t-*.png are compared with a tolerance: a pixel counts as different only
// when the other image has no pixel of the same colour within 1 pixel
// (diagonals, ellipses, arcs, wide and dashed lines are rasterised by
// different code); at most 1% of the image.
#include <qapplication.h>
#include <qpainter.h>
#include <qpixmap.h>
#include <qbitmap.h>
#include <qimage.h>
#include <qwmatrix.h>
#include <qpointarray.h>
#include <qregion.h>
#include <qfont.h>
#include <qfontmetrics.h>
#include <qdir.h>
#include <qstringlist.h>
#include <stdio.h>
#include <string.h>

static QString outDir;

static void save( const QPixmap &pm, const char *name )
{
    QString f = outDir + "/" + name + ".png";
    if ( !pm.convertToImage().save( f, "PNG" ) )
	printf( "FAIL cannot save %s\n", f.latin1() );
}

static QPixmap canvas( int w = 120, int h = 90 )
{
    QPixmap pm( w, h );
    pm.fill( Qt::white );
    return pm;
}

static QPixmap sprite()
{
    QImage img( 24, 18, 32 );
    img.setAlphaBuffer( TRUE );
    for ( int y = 0; y < img.height(); y++ )
	for ( int x = 0; x < img.width(); x++ ) {
	    int a = ( x >= 16 && y >= 12 ) || ( x + y < 4 ) ? 0 : 255;
	    img.setPixel( x, y, qRgba( x * 10, y * 14, ( x ^ y ) * 16 & 255, a ) );
	}
    QPixmap pm;
    pm.convertFromImage( img );
    return pm;
}

// ---------------------------------------------------------------- exact

static void rects()
{
    QPixmap pm = canvas();
    QPainter p( &pm );
    p.fillRect( 2, 2, 30, 20, QColor( 200, 30, 30 ) );
    p.setPen( Qt::blue );
    p.drawRect( 40, 2, 30, 20 );				// outline
    p.setBrush( QColor( 30, 160, 60 ) );
    p.drawRect( 80, 2, 30, 20 );				// outline + fill
    p.setPen( Qt::NoPen );
    p.drawRect( 2, 30, 30, 20 );				// fill only
    p.setPen( Qt::black );
    p.setBrush( Qt::NoBrush );
    p.drawRect( 40, 30, 1, 1 );					// tiny ones
    p.drawRect( 44, 30, 2, 2 );
    p.drawRect( 48, 30, 3, 1 );
    p.drawRect( 70, 50, -20, -15 );				// negative size
    p.eraseRect( 10, 35, 8, 8 );
    p.fillRect( QRect( 80, 30, 30, 20 ), QBrush( Qt::yellow ) );
    p.setBrush( Qt::cyan );
    p.drawRect( QRect( 2, 60, 116, 25 ) );
    p.end();
    save( pm, "x-rects" );
}

static void hvlines()
{
    QPixmap pm = canvas();
    QPainter p( &pm );
    p.setPen( Qt::red );
    p.drawLine( 2, 2, 100, 2 );
    p.drawLine( 100, 6, 2, 6 );					// right to left
    p.drawLine( 2, 10, 2, 80 );
    p.drawLine( 6, 80, 6, 10 );					// bottom to top
    p.setPen( QColor( 0, 128, 0 ) );
    p.moveTo( 10, 20 );
    p.lineTo( 60, 20 );
    p.lineTo( 60, 50 );
    p.lineTo( 10, 50 );
    p.lineTo( 10, 20 );
    QPointArray seg( 4 );
    seg.setPoint( 0, 70, 20 ); seg.setPoint( 1, 110, 20 );
    seg.setPoint( 2, 70, 30 ); seg.setPoint( 3, 70, 70 );
    p.setPen( Qt::blue );
    p.drawLineSegments( seg );
    QPointArray pl( 4 );
    pl.setPoint( 0, 20, 60 ); pl.setPoint( 1, 50, 60 );
    pl.setPoint( 2, 50, 85 ); pl.setPoint( 3, 90, 85 );
    p.drawPolyline( pl );
    p.drawLine( 80, 60, 80, 60 );				// one point
    p.end();
    save( pm, "x-hvlines" );
}

static void points()
{
    QPixmap pm = canvas( 40, 30 );
    QPainter p( &pm );
    p.setPen( Qt::magenta );
    for ( int i = 0; i < 30; i += 3 )
	p.drawPoint( i, i % 25 );
    QPointArray a( 5 );
    for ( int i = 0; i < 5; i++ )
	a.setPoint( i, 30 + i, 2 * i );
    p.setPen( Qt::darkBlue );
    p.drawPoints( a );
    p.drawPoints( a, 1, 2 );
    p.end();
    save( pm, "x-points" );
}

static void pixmaps()
{
    QPixmap s = sprite();
    QPixmap pm = canvas();
    QPainter p( &pm );
    p.fillRect( 60, 0, 60, 90, QColor( 90, 90, 200 ) );
    p.drawPixmap( 2, 2, s );					// masked
    p.drawPixmap( 30, 2, s, 4, 3, 12, 10 );			// part
    p.drawPixmap( 50, 30, s );					// over two colours
    p.drawPixmap( -5, 60, s );					// clipped by the device
    QPixmap opaque( 20, 15 );
    opaque.fill( QColor( 250, 180, 20 ) );
    p.drawPixmap( 90, 5, opaque );
    p.drawTiledPixmap( 5, 25, 40, 30, opaque, 3, 2 );
    p.drawTiledPixmap( 70, 50, 45, 35, s, 5, 4 );		// masked tiles
    p.end();
    save( pm, "x-pixmaps" );
}

static void translated()
{
    QPixmap pm = canvas();
    QPainter p( &pm );
    p.translate( 20, 10 );
    p.fillRect( 0, 0, 20, 15, Qt::red );
    p.setPen( Qt::black );
    p.drawRect( 25, 0, 20, 15 );
    p.drawLine( 0, 30, 60, 30 );
    p.drawPixmap( 50, 40, sprite() );
    p.setWindow( -10, -10, 120, 90 );				// a pure translation
    p.fillRect( 0, 60, 10, 10, Qt::green );
    p.end();
    save( pm, "x-translated" );
}

static void clipping()
{
    QPixmap pm = canvas();
    QPainter p( &pm );
    p.setClipRect( 10, 10, 50, 40 );
    p.fillRect( 0, 0, 120, 90, QColor( 200, 100, 0 ) );
    QRegion r( 70, 5, 40, 30 );
    r = r.unite( QRegion( 80, 30, 30, 50 ) );
    r = r.subtract( QRegion( 90, 15, 10, 30 ) );
    p.setClipRegion( r );
    p.fillRect( 0, 0, 120, 90, QColor( 0, 100, 200 ) );
    p.setClipping( FALSE );
    p.setPen( Qt::black );
    p.drawLine( 0, 85, 119, 85 );
    p.setClipping( TRUE );
    p.drawLine( 0, 60, 119, 60 );				// only in the region
    p.end();
    save( pm, "x-clip" );
}

static void rops()
{
    QPixmap pm = canvas();
    QPainter p( &pm );
    p.fillRect( 0, 0, 60, 90, QColor( 40, 120, 220 ) );
    p.setRasterOp( Qt::XorROP );
    p.fillRect( 30, 20, 60, 40, QColor( 255, 255, 0 ) );
    p.setPen( Qt::white );
    p.drawLine( 10, 70, 110, 70 );
    p.setRasterOp( Qt::NotROP );
    p.fillRect( 5, 5, 20, 10, Qt::black );
    p.setRasterOp( Qt::OrROP );
    p.fillRect( 95, 5, 20, 80, QColor( 0, 0, 128 ) );
    p.setRasterOp( Qt::AndROP );
    p.fillRect( 5, 75, 50, 10, QColor( 255, 0, 255 ) );
    p.setRasterOp( Qt::CopyROP );
    p.fillRect( 70, 75, 10, 10, Qt::red );
    p.end();
    save( pm, "x-rops" );
}

static void bitmaps()
{
    QBitmap bm( 48, 32, TRUE );
    QPainter p( &bm );
    p.fillRect( 4, 4, 20, 10, Qt::color1 );
    p.setPen( Qt::color1 );
    p.drawRect( 26, 2, 18, 20 );
    p.drawLine( 0, 30, 47, 30 );
    p.setPen( Qt::color0 );
    p.drawLine( 10, 9, 20, 9 );
    p.end();
    QPixmap c = canvas( 48, 32 );
    QPainter q( &c );
    q.fillRect( 0, 0, 48, 32, QColor( 10, 120, 10 ) );
    q.end();
    c.setMask( bm );
    QPixmap out = canvas( 48, 32 );
    QPainter r( &out );
    r.drawPixmap( 0, 0, c );
    r.end();
    save( bm, "x-bitmap" );
    save( out, "x-bitmap-mask" );
}

static void patterns()
{
    QPixmap pm = canvas( 140, 60 );
    QPainter p( &pm );
    p.setPen( Qt::NoPen );
    for ( int i = 0; i < 14; i++ ) {
	p.setBrush( QBrush( Qt::black, (Qt::BrushStyle)( Qt::Dense1Pattern + i % 13 ) ) );
	p.drawRect( ( i % 7 ) * 20, ( i / 7 ) * 30, 18, 28 );
    }
    p.end();
    save( pm, "x-patterns" );
}

static void patternsWithPen()
{
    QPixmap pm = canvas( 140, 60 );
    QPainter p( &pm );
    p.setPen( Qt::darkRed );
    for ( int i = 0; i < 14; i++ ) {
	if ( i == 7 )
	    p.setBrushOrigin( 3, 5 );
	p.setBrush( QBrush( Qt::blue, (Qt::BrushStyle)( Qt::Dense1Pattern + ( i * 5 ) % 13 ) ) );
	p.drawRect( ( i % 7 ) * 20 + 1, ( i / 7 ) * 30 + 2, 17, 25 );
    }
    p.end();
    save( pm, "x-patterns-pen" );
}

static void patternShapes()
{
    QPixmap pm = canvas( 120, 60 );
    QPainter p( &pm );
    p.setPen( Qt::black );
    p.setBrush( QBrush( Qt::darkGreen, Qt::DiagCrossPattern ) );
    p.drawEllipse( 4, 4, 50, 50 );
    p.setBrushOrigin( 2, 1 );
    p.setBrush( QBrush( Qt::red, Qt::Dense5Pattern ) );
    QPointArray tri( 3 );
    tri.setPoint( 0, 60, 55 );
    tri.setPoint( 1, 90, 5 );
    tri.setPoint( 2, 115, 55 );
    p.drawPolygon( tri );
    p.end();
    save( pm, "t-pattern-shapes" );
}

static void opaquePatterns()
{
    QPixmap pm = canvas( 80, 40 );
    QPainter p( &pm );
    p.setPen( Qt::NoPen );
    p.setBackgroundMode( Qt::OpaqueMode );
    p.setBackgroundColor( QColor( 255, 200, 200 ) );
    p.setBrush( QBrush( Qt::blue, Qt::CrossPattern ) );
    p.drawRect( 0, 0, 38, 38 );
    p.setBrush( QBrush( Qt::darkGreen, Qt::Dense4Pattern ) );
    p.drawRect( 40, 0, 38, 38 );
    p.end();
    save( pm, "x-opaque-patterns" );
}

static void pixmapBrush()
{
    QPixmap tile( 8, 6 );
    tile.fill( Qt::yellow );
    QPainter t( &tile );
    t.fillRect( 0, 0, 4, 3, Qt::red );
    t.end();
    QPixmap pm = canvas( 60, 40 );
    QPainter p( &pm );
    p.setPen( Qt::NoPen );
    p.setBrush( QBrush( Qt::black, tile ) );
    p.drawRect( 3, 3, 50, 30 );
    p.end();
    save( pm, "x-pixmap-brush" );
}

static void focusRect()
{
    QPixmap pm = canvas( 60, 40 );
    QPainter p( &pm );
    p.fillRect( 30, 0, 30, 40, Qt::black );
    p.drawWinFocusRect( 2, 2, 50, 30, Qt::white );
    p.drawWinFocusRect( 10, 10, 40, 20 );			// XOR
    p.end();
    save( pm, "x-focusrect" );
}

static void image()
{
    QImage img = sprite().convertToImage();
    QPixmap pm = canvas( 60, 40 );
    QPainter p( &pm );
    p.drawImage( 2, 2, img );
    p.drawImage( 30, 10, img, 2, 2, 20, 12 );
    p.end();
    save( pm, "x-image" );
}

// ------------------------------------------------------------- tolerant

static void diagonals()
{
    QPixmap pm = canvas();
    QPainter p( &pm );
    p.setPen( Qt::black );
    for ( int i = 0; i <= 8; i++ )
	p.drawLine( 60, 45, 60 + ( i - 4 ) * 14, ( i % 2 ) ? 2 : 88 );
    p.setPen( Qt::red );
    p.drawLine( 2, 2, 40, 88 );
    p.drawLine( 118, 2, 80, 30 );
    p.end();
    save( pm, "t-diagonals" );
}

static void shapes()
{
    QPixmap pm = canvas( 160, 120 );
    QPainter p( &pm );
    p.setPen( Qt::black );
    p.setBrush( QColor( 250, 220, 100 ) );
    p.drawEllipse( 2, 2, 50, 36 );
    p.drawRoundRect( 56, 2, 50, 36, 30, 40 );
    p.drawPie( 110, 2, 46, 46, 30 * 16, 120 * 16 );
    p.drawChord( 2, 44, 50, 36, 200 * 16, 140 * 16 );
    p.setBrush( Qt::NoBrush );
    p.drawArc( 56, 44, 50, 36, 0, 270 * 16 );
    p.drawEllipse( 110, 52, 40, 28 );
    QPointArray poly( 5 );
    poly.setPoint( 0, 10, 90 ); poly.setPoint( 1, 50, 85 );
    poly.setPoint( 2, 40, 115 ); poly.setPoint( 3, 25, 100 );
    poly.setPoint( 4, 5, 115 );
    p.setBrush( Qt::blue );
    p.drawPolygon( poly );
    QPointArray tri( 3 );
    tri.setPoint( 0, 60, 115 ); tri.setPoint( 1, 100, 90 ); tri.setPoint( 2, 110, 115 );
    p.setBrush( Qt::green );
    p.drawConvexPolygon( tri );
    QPointArray bez( 4 );
    bez.setPoint( 0, 115, 115 ); bez.setPoint( 1, 125, 85 );
    bez.setPoint( 2, 145, 118 ); bez.setPoint( 3, 155, 88 );
    p.drawCubicBezier( bez );
    p.end();
    save( pm, "t-shapes" );
}

static void widePens()
{
    QPixmap pm = canvas();
    QPainter p( &pm );
    p.setPen( QPen( Qt::black, 3 ) );
    p.drawLine( 5, 5, 110, 5 );
    p.drawLine( 5, 12, 60, 50 );
    p.setPen( QPen( Qt::red, 4 ) );
    p.setBrush( Qt::NoBrush );
    p.drawRect( 70, 15, 40, 30 );
    p.setPen( QPen( Qt::blue, 1, Qt::DashLine ) );
    p.drawLine( 5, 60, 115, 60 );
    p.setPen( QPen( Qt::blue, 1, Qt::DotLine ) );
    p.drawLine( 5, 66, 115, 66 );
    p.setPen( QPen( Qt::darkGreen, 1, Qt::DashDotLine ) );
    p.drawLine( 5, 72, 115, 72 );
    p.drawLine( 5, 75, 115, 88 );
    p.end();
    save( pm, "t-pens" );
}

static void transformed()
{
    QPixmap pm = canvas();
    QPainter p( &pm );
    p.translate( 60, 45 );
    p.rotate( 30 );
    p.setPen( Qt::black );
    p.setBrush( QColor( 150, 200, 255 ) );
    p.drawRect( -30, -15, 60, 30 );
    p.resetXForm();
    p.scale( 2, 1.5 );
    p.drawPixmap( 2, 2, sprite() );
    p.end();
    save( pm, "t-xform" );
}

// ----------------------------------------------------------------- text

static QFont pxFont( const char *family, int px, bool bold = FALSE, bool italic = FALSE )
{
    QFont f( family );
    f.setPixelSize( px );
    f.setBold( bold );
    f.setItalic( italic );
    return f;
}

static const char *const textSample = "Wayland ăâîșț ĂÂÎȘȚ Ąę fi AV To";

static void metrics( const QFont &f )
{
    QFontMetrics fm( f );
    QString s = QString::fromUtf8( textSample );
    QRect br = fm.boundingRect( s );
    printf( "metrics %s %dpx: ascent %d descent %d height %d leading %d width %d"
	    " bounding %d,%d %dx%d maxWidth %d\n",
	    f.family().latin1(), f.pixelSize(), fm.ascent(), fm.descent(), fm.height(),
	    fm.leading(), fm.width( s ), br.x(), br.y(), br.width(), br.height(), fm.maxWidth() );
}

static void text()
{
    QPixmap pm = canvas( 360, 150 );
    QPainter p( &pm );
    QString s = QString::fromUtf8( textSample );
    int y = 4;
    static const struct { const char *family; int px; bool bold, italic; } fonts[] = {
	{ "Liberation Sans", 13, FALSE, FALSE }, { "Liberation Serif", 16, FALSE, TRUE },
	{ "Liberation Mono", 12, FALSE, FALSE }, { "Noto Sans", 11, TRUE, FALSE },
	{ "Misc Fixed", 13, FALSE, FALSE }, { "Noto Sans", 20, FALSE, FALSE } };
    for ( unsigned i = 0; i < sizeof(fonts) / sizeof(fonts[0]); ++i ) {
	QFont f = pxFont( fonts[i].family, fonts[i].px, fonts[i].bold, fonts[i].italic );
	metrics( f );
	p.setFont( f );
	p.setPen( i % 2 ? QColor( 20, 60, 160 ) : Qt::black );
	QFontMetrics fm( f );
	p.drawText( 4, y + fm.ascent(), s );
	y += fm.lineSpacing();
    }
    p.end();
    save( pm, "text-lines" );
}

static void textDecorations()
{
    QPixmap pm = canvas( 240, 90 );
    QPainter p( &pm );
    QFont f = pxFont( "Liberation Sans", 14 );
    f.setUnderline( TRUE );
    p.setFont( f );
    p.setPen( QColor( 160, 0, 0 ) );
    p.drawText( 4, 20, QString::fromUtf8( "Underline ȘȚ" ) );
    f.setUnderline( FALSE );
    f.setStrikeOut( TRUE );
    p.setFont( f );
    p.drawText( 4, 42, QString::fromUtf8( "Strike out ăî" ) );
    f.setStrikeOut( FALSE );
    p.setFont( f );
    p.setClipRect( 10, 50, 100, 12 );
    p.setPen( Qt::black );
    p.drawText( 4, 66, QString::fromUtf8( "Clipped ÂÎ text" ) );
    p.setClipping( FALSE );
    p.translate( 120, 0 );
    p.drawText( QRect( 0, 50, 110, 36 ), Qt::AlignCenter | Qt::WordBreak,
		QString::fromUtf8( "Centered, wrapped Țară" ) );
    p.end();
    save( pm, "text-decorations" );
}

static void textTransformed()
{
    QPixmap pm = canvas( 200, 140 );
    QPainter p( &pm );
    p.setFont( pxFont( "Liberation Sans", 14 ) );
    p.setPen( Qt::black );
    p.translate( 30, 120 );
    p.rotate( -30 );
    p.drawText( 0, 0, QString::fromUtf8( "Rotated ăâî" ) );
    p.resetXForm();
    p.scale( 1.5, 1.5 );
    p.drawText( 10, 20, QString::fromUtf8( "Scaled ȘȚ" ) );
    p.end();
    save( pm, "text-xform" );
}

// informational (i-*.png, not counted): with Xft, text drawn into a
// QBitmap does not show on Xwayland (Xft's depth 1 path); the Wayland
// engine sets the pixels with at least half coverage
static void textBitmap()
{
    QBitmap bm( 120, 24, TRUE );
    QPainter p( &bm );
    p.setFont( pxFont( "Liberation Sans", 16 ) );
    p.setPen( Qt::color1 );
    p.drawText( 2, 18, QString::fromUtf8( "Mask ĂÎ" ) );
    p.end();
    save( bm, "i-text-bitmap" );
}

// -------------------------------------------------------------- compare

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
	bool exact = (*it).startsWith( "x-" );
	int w = a.width(), h = a.height();
	int diff = 0, far = 0, maxd = 0;
	for ( int y = 0; y < h; y++ )
	    for ( int x = 0; x < w; x++ ) {
		QRgb p = a.pixel( x, y ) | 0xff000000, q = b.pixel( x, y ) | 0xff000000;
		if ( p == q )
		    continue;
		diff++;
		// the largest channel difference (antialiased text)
		maxd = QMAX( maxd, QABS( qRed( p ) - qRed( q ) ) );
		maxd = QMAX( maxd, QABS( qGreen( p ) - qGreen( q ) ) );
		maxd = QMAX( maxd, QABS( qBlue( p ) - qBlue( q ) ) );
		// a colour of one image without a match within 1 pixel in the other
		bool pm = FALSE, qm = FALSE;
		for ( int dy = -1; dy <= 1; dy++ )
		    for ( int dx = -1; dx <= 1; dx++ ) {
			int xx = x + dx, yy = y + dy;
			if ( xx < 0 || yy < 0 || xx >= w || yy >= h )
			    continue;
			if ( ( b.pixel( xx, yy ) | 0xff000000 ) == p ) pm = TRUE;
			if ( ( a.pixel( xx, yy ) | 0xff000000 ) == q ) qm = TRUE;
		    }
		if ( !pm || !qm )
		    far++;
	    }
	bool ok = exact ? diff == 0 : far * 100 <= w * h;
	if ( (*it).startsWith( "i-" ) ) {
	    printf( "INFO %s: %d different pixels\n", (*it).latin1(), diff );
	    continue;
	}
	printf( "%s %s: %d different pixels (max channel difference %d), %d without a match nearby, of %d\n",
		ok ? "PASS" : "FAIL", (*it).latin1(), diff, maxd, far, w * h );
	fails += !ok;
    }
    printf( "%d files, %d failed\n", (int)files.count(), fails );
    return fails ? 1 : 0;
}

int main( int argc, char **argv )
{
    if ( argc == 4 && !strcmp( argv[1], "-compare" ) )
	return compare( argv[2], argv[3] );
    QApplication app( argc, argv );
    outDir = argc > 1 ? argv[1] : ".";
    QDir().mkdir( outDir );

    rects();
    hvlines();
    points();
    pixmaps();
    translated();
    clipping();
    rops();
    bitmaps();
    patterns();
    patternsWithPen();
    patternShapes();
    opaquePatterns();
    pixmapBrush();
    focusRect();
    image();
    diagonals();
    shapes();
    widePens();
    transformed();
    text();
    textDecorations();
    textTransformed();
    textBitmap();
    printf( "done %s\n", outDir.latin1() );
    return 0;
}
