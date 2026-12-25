/****************************************************************************
**
** Qt3 with the platform chosen at run time: the Wayland back end of
** QPixmap.  The pixels live in the client's memory (QPixmapData::wl), in
** the formats of QGfxRaster: depth 32 = QRgb per pixel, depth 1 = bits
** LSB first.  Based on qpixmap_qws.cpp of the wayland-proto branch,
** without the QWS memory manager.  hd stays 0.
**
** This file is part of the kde3-revival Qt fork; GPL v2 or v3.
**
****************************************************************************/

#include "qwsconfig_wl_p.h" // first: the QWS configuration of the Wayland back end
#include "qpixmap.h"
#include "qbitmap.h"
#include "qimage.h"
#include "qpaintdevicemetrics.h"
#include "qwmatrix.h"
#include "qapplication.h"
#include "qdesktopwidget.h"
#include "qwidget.h"
#include "qgfx_qws.h"
#include "qpaintdevice_wl_p.h"

#include <stdlib.h>
#include <string.h>

extern const uchar *qt_get_bitflip_array();		// qimage.cpp

static int bytes_per_line( int w, int d )
{
    return d == 1 ? ( ( w + 31 ) / 32 ) * 4 : w * 4;
}

/*!
  \internal
  The pixmap's memory as a QGfx (QGfxRaster), for blits and painting.
*/
QGfx *QPixmap::graphicsContext_wl() const
{
    if ( isNull() || !data->wl.bits )
	return 0;
    QGfx *gfx = QGfx::createGfx( depth(), data->wl.bits, data->w, data->h, data->wl.bpl );
    if ( data->d == 1 ) {
	if ( !data->wl.clut ) {
	    data->wl.clut = new QRgb[2];
	    data->wl.clut[0] = qRgb( 255, 255, 255 );
	    data->wl.clut[1] = qRgb( 0, 0, 0 );
	    data->wl.numcols = 2;
	}
	gfx->setClut( data->wl.clut, data->wl.numcols );
    }
    return gfx;
}

void QPixmap::init_wl( int w, int h, int d, bool bitmap, Optimization optim )
{
    static int serial = 0;
    int dd = defaultDepth();

    if ( optim == DefaultOptim )		// use default optimization
	optim = defOptim;

    data = new QPixmapData;
    Q_CHECK_PTR( data );
    memset( (void*)data, 0, sizeof(QPixmapData) );
    data->count  = 1;
    data->uninit = TRUE;
    data->bitmap = bitmap;
    data->ser_no = ++serial;
    data->optim	 = optim;
    hd = 0;

    bool make_null = w == 0 || h == 0;		// create null pixmap
    if ( d == 1 )				// monochrome pixmap
	data->d = 1;
    else					// one depth besides 1: 32
	data->d = dd;
    if ( make_null || w < 0 || h < 0 ) {
#if defined(QT_CHECK_RANGE)
	if ( !make_null )
	    qWarning( "QPixmap: Invalid pixmap parameters" );
#endif
	return;
    }
    data->wl.bpl = bytes_per_line( w, data->d );
    data->wl.bits = (uchar *)calloc( h, data->wl.bpl );
    if ( !data->wl.bits ) {			// out of memory: null pixmap
	qWarning( "QPixmap: out of memory (%dx%d)", w, h );
	return;
    }
    data->w = w;
    data->h = h;
}

void QPixmap::deref_wl()
{
    if ( data && data->deref() ) {		// last reference lost
	delete data->mask;
	delete [] data->wl.clut;
	free( data->wl.bits );
	delete data;
	data = 0;
    }
}

// QPixmap( w, h, bits, isXbitmap ) (for QBitmap): after init( 0, 0, ... )
void QPixmap::initBits_wl( int w, int h, const uchar *bits, bool isXbitmap )
{
    if ( w <= 0 || h <= 0 )			// create null pixmap
	return;
    deref_wl();
    init_wl( w, h, 1, TRUE, defOptim );
    if ( isNull() )
	return;
    data->uninit = FALSE;
    // X bitmaps are LSB first like the pixmap; the others are flipped
    const uchar *flip = isXbitmap ? 0 : qt_get_bitflip_array();
    int sbpl = ( w + 7 ) / 8;
    for ( int y = 0; y < h; y++ ) {
	uchar *dst = data->wl.bits + y * data->wl.bpl;
	const uchar *src = bits + y * sbpl;
	if ( flip ) {
	    for ( int i = 0; i < sbpl; i++ )
		dst[i] = flip[src[i]];
	} else {
	    memcpy( dst, src, sbpl );
	}
    }
}

void QPixmap::fill_wl( const QColor &fillColor )
{
    if ( isNull() )
	return;
    detach();					// detach other references
    if ( data->d == 1 ) {
	// color1 (pixel 1) sets the bits
	memset( data->wl.bits, ( fillColor.pixel() & 1 ) ? 0xff : 0,
		data->h * data->wl.bpl );
    } else {
	QRgb rgb = fillColor.rgb() | 0xff000000;
	for ( int y = 0; y < data->h; y++ ) {
	    QRgb *p = (QRgb *)( data->wl.bits + y * data->wl.bpl );
	    for ( int x = 0; x < data->w; x++ )
		p[x] = rgb;
	}
    }
    data->wl.hasAlpha = FALSE;
}

int QPixmap::metric_wl( int m ) const
{
    // the fake screen of qt_init_wl(): 96 dpi
    switch ( m ) {
    case QPaintDeviceMetrics::PdmWidth:
	return width();
    case QPaintDeviceMetrics::PdmHeight:
	return height();
    case QPaintDeviceMetrics::PdmWidthMM:
	return ( width() * 254 + 480 ) / 960;
    case QPaintDeviceMetrics::PdmHeightMM:
	return ( height() * 254 + 480 ) / 960;
    case QPaintDeviceMetrics::PdmNumColors:
	return 1 << depth();
    case QPaintDeviceMetrics::PdmDepth:
	return depth();
    case QPaintDeviceMetrics::PdmDpiX:
    case QPaintDeviceMetrics::PdmPhysicalDpiX:
	return QPaintDevice::x11AppDpiX();
    case QPaintDeviceMetrics::PdmDpiY:
    case QPaintDeviceMetrics::PdmPhysicalDpiY:
	return QPaintDevice::x11AppDpiY();
    default:
	qWarning( "QPixmap::metric: Invalid metric command" );
	return 0;
    }
}

QImage QPixmap::convertToImage_wl() const
{
    QImage image;
    if ( isNull() ) {
#if defined(QT_CHECK_NULL)
	qWarning( "QPixmap::convertToImage: Cannot convert a null pixmap" );
#endif
	return image;
    }
    int w = width(), h = height(), d = depth();
    bool mono = d == 1;
    if ( !image.create( w, h, d, mono ? 2 : 0,
			mono ? QImage::LittleEndian : QImage::IgnoreEndian ) )
	return image;
    int n = mono ? ( w + 7 ) / 8 : w * 4;
    for ( int y = 0; y < h; y++ )
	memcpy( image.scanLine( y ), data->wl.bits + y * data->wl.bpl, n );

    if ( mono ) {				// bitmap
	image.setColor( 0, qRgb( 255, 255, 255 ) );
	image.setColor( 1, qRgb( 0, 0, 0 ) );
    } else if ( data->wl.hasAlpha ) {
	image.setAlphaBuffer( TRUE );
    } else if ( mask() ) {
	QImage alpha = mask()->convertToImage();
	bool ale = alpha.bitOrder() == QImage::LittleEndian;
	for ( int i = 0; i < h; i++ ) {
	    uchar *asrc = alpha.scanLine( i );
	    Q_UINT32 *p = (Q_UINT32 *)image.scanLine( i );
	    for ( int x = 0; x < w; x++ ) {
		bool set = ale ? ( asrc[x >> 3] & ( 1 << ( x & 7 ) ) )
			       : ( asrc[x >> 3] & ( 1 << ( 7 - ( x & 7 ) ) ) );
		if ( !set )
		    *p = *p & 0x00ffffff;
		++p;
	    }
	}
	image.setAlphaBuffer( TRUE );
    }
    return image;
}

bool QPixmap::convertFromImage_wl( const QImage &img, int conversion_flags )
{
    if ( img.isNull() ) {
#if defined(QT_CHECK_NULL)
	qWarning( "QPixmap::convertFromImage: Cannot convert a null image" );
#endif
	return FALSE;
    }

    QImage image = img;
    int w = image.width();
    int h = image.height();
    int d = image.depth();			// source depth
    int dd = defaultDepth();			// destination depth
    bool force_mono = ( isQBitmap() ||
			( conversion_flags & ColorMode_Mask ) == MonoOnly );

    if ( !force_mono && d == 1 && ( conversion_flags & ColorMode_Mask ) != ColorOnly &&
	 image.numColors() == 2 ) {
	QRgb c0 = image.color( 0 );		// Auto: convert to best
	QRgb c1 = image.color( 1 );
	force_mono = QMIN( c0, c1 ) == qRgb( 0, 0, 0 ) &&
		     QMAX( c0, c1 ) == qRgb( 255, 255, 255 );
    }
    if ( force_mono ) {
	if ( d != 1 )
	    image = image.convertDepth( 1, conversion_flags );	// dither
	if ( image.bitOrder() == QImage::BigEndian )
	    image = image.convertBitOrder( QImage::LittleEndian );
	dd = 1;
    } else if ( d != 32 ) {
	image = image.convertDepth( 32, conversion_flags );
    }

    // partial alpha stays in the pixels; 0/255 alpha becomes the mask
    bool partialalpha = FALSE;
    if ( dd == 32 && image.hasAlphaBuffer() ) {
	for ( int y = 0; y < h && !partialalpha; y++ ) {
	    const QRgb *p = (const QRgb *)image.scanLine( y );
	    for ( int x = 0; x < w; x++ ) {
		int t = qAlpha( p[x] );
		if ( t > 0 && t < 255 ) {
		    partialalpha = TRUE;
		    break;
		}
	    }
	}
    }

    // detach other references and re-init()
    bool ibm = isQBitmap();
    detach();
    deref_wl();
    init_wl( w, h, dd, ibm, defOptim );
    if ( isNull() )
	return FALSE;

    int n = dd == 1 ? ( w + 7 ) / 8 : w * 4;
    for ( int y = 0; y < h; y++ )
	memcpy( data->wl.bits + y * data->wl.bpl, image.scanLine( y ), n );
    if ( dd == 32 && !partialalpha ) {		// opaque pixels
	for ( int y = 0; y < h; y++ ) {
	    QRgb *p = (QRgb *)( data->wl.bits + y * data->wl.bpl );
	    for ( int x = 0; x < w; x++ )
		p[x] |= 0xff000000;
	}
    }

    if ( image.hasAlphaBuffer() && dd == 32 ) {
#ifndef QT_NO_IMAGE_DITHER_TO_1
	if ( !partialalpha ) {
	    QBitmap m;
	    m = image.createAlphaMask( conversion_flags );
	    setMask( m );
	} else
#endif
	    data->wl.hasAlpha = TRUE;
    }
    data->uninit = FALSE;
    return TRUE;
}

// TODO (runtime-platform step 6): from the backing store of the window
extern QImage qt_wl_grab_screen( const QRect &r );

/*
  The screen (the desktop window, or the root window's id as X11 programs
  pass it): the outputs' pixels through the compositor (ext-image-copy-
  capture-v1), in QDesktopWidget's coordinates as X11's root window.  Other
  windows are the compositor's to show: of one of ours its contents
  (grabWidget()), else nothing.
*/
QPixmap QPixmap::grabWindow_wl( WId window, int x, int y, int w, int h )
{
    QWidget *desktop = QApplication::desktop();
    QWidget *own = window ? QWidget::find( window ) : 0;
    if ( own && own != desktop ) {
	if ( w < 0 ) w = own->width() - x;
	if ( h < 0 ) h = own->height() - y;
	return grabWidget( own, x, y, w, h );
    }
    QRect all = desktop->geometry();
    if ( w < 0 ) w = all.width() - x;
    if ( h < 0 ) h = all.height() - y;
    QImage img = qt_wl_grab_screen( QRect( all.x() + x, all.y() + y, w, h ) );
    if ( img.isNull() ) {
	qWarning( "QPixmap::grabWindow: the compositor gives no screenshot (ext-image-copy-capture-v1)" );
	return QPixmap();
    }
    QPixmap pm;
    pm.convertFromImage( img );
    return pm;
}

QPixmap QPixmap::xForm_wl( const QWMatrix &matrix ) const
{
    // through QImage::xForm(): the same nearest-pixel transformation as
    // the X11 QPixmap::xForm() (qt_xForm_helper)
    if ( isNull() )
	return copy();
    QImage img = convertToImage_wl().xForm( matrix );
    if ( img.isNull() )
	return QPixmap();
    if ( depth() == 1 ) {
	QBitmap bm;
	bm.convertFromImage( img, MonoOnly );
	return bm;
    }
    QPixmap pm;
    pm.convertFromImage( img );
    return pm;
}

bool QPixmap::hasAlpha_wl() const
{
    return data->wl.hasAlpha || data->mask;
}

bool QPixmap::hasAlphaChannel_wl() const
{
    return data->wl.hasAlpha;
}
