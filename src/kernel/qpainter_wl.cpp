/****************************************************************************
**
** Qt3 with the platform chosen at run time: the Wayland back end of
** QPainter.  Painting goes to a QGfx (QGfxRaster) on the memory of the
** paint device (widget backing store or pixmap).  Based on qpainter_qws.cpp
** of Qt/Embedded 3.3.8b (wayland-proto branch), on the X11 class layout:
** begin_wl() sets the flag WlDev, which the X11 functions test inside
** their existing testf(ExtDev|VxF|WxF) masks before calling these.
**
** The X11 members keep their meaning where they have one on Wayland
** (curPt is the current position in logical coordinates, as on X11; dpy,
** hd, rendhd and the GCs stay 0).  The QGfx lives in QPainterPrivate.
**
** Copyright (C) 1992-2008 Trolltech ASA.  All rights reserved.
** This file is part of the kde3-revival Qt fork; GPL v2 or v3.
**
****************************************************************************/

#include "qwsconfig_wl_p.h" // first: the QWS configuration of the Wayland back end
#include "qpainter.h"
#include "qapplication.h"
#include "qwidget.h"
#include "qbitmap.h"
#include "qpixmapcache.h"
#include "qptrlist.h"
#include "qpaintdevicemetrics.h"
#include "qgfx_qws.h"
#include "qtextlayout_p.h"
#include "qtextengine_p.h"
#include "qfontengine_p.h"
#include "qfontdata_p.h"
#include "qpaintdevice_wl_p.h"
#include <string.h>
#include <stdlib.h>
#include <limits.h>

// the paint event clipping of qt_set_paintevent_clipping() (qpainter_x11.cpp)
extern QPaintDevice *qt_wl_paintevent_device();
extern const QRegion *qt_wl_paintevent_region();

class QPainterPrivate
{
public:
    QGfx *gfx;
};

// the painters on widgets: they get a new QGfx when the regions change
static QPtrList<QPainter> *widgetPainterList = 0;

void qwsUpdateActivePainters()
{
    if ( !widgetPainterList )
	return;
    for ( QPainter *ptr = widgetPainterList->first(); ptr;
	  ptr = widgetPainterList->next() ) {
	delete ptr->d->gfx;
	ptr->d->gfx = qt_wl_graphics_context( ptr->device() );
	ptr->setf( QPainter::VolatileDC );
	ptr->initGfx_wl();
    }
}

QGfx *QPainter::gfx_wl() const
{
    return d ? d->gfx : 0;
}

void QPainter::destroy_wl()
{
    if ( d ) {
	delete d->gfx;
	delete d;
	d = 0;
    }
}

static const uchar dense1_pat[] = { 0xff, 0xbb, 0xff, 0xff, 0xff, 0xbb, 0xff, 0xff };
static const uchar dense2_pat[] = { 0x77, 0xff, 0xdd, 0xff, 0x77, 0xff, 0xdd, 0xff };
static const uchar dense3_pat[] = { 0x55, 0xbb, 0x55, 0xee, 0x55, 0xbb, 0x55, 0xee };
static const uchar dense4_pat[] = { 0x55, 0xaa, 0x55, 0xaa, 0x55, 0xaa, 0x55, 0xaa };
static const uchar dense5_pat[] = { 0xaa, 0x44, 0xaa, 0x11, 0xaa, 0x44, 0xaa, 0x11 };
static const uchar dense6_pat[] = { 0x88, 0x00, 0x22, 0x00, 0x88, 0x00, 0x22, 0x00 };
static const uchar dense7_pat[] = { 0x00, 0x44, 0x00, 0x00, 0x00, 0x44, 0x00, 0x00 };
static const uchar hor_pat[] = {			// horizontal pattern
    0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0xff, 0xff, 0xff,
    0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00,
    0x00, 0x00, 0x00, 0xff, 0xff, 0xff, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00,
    0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0xff, 0xff, 0xff,
    0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00,
    0x00, 0x00, 0x00, 0xff, 0xff, 0xff, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00 };
static const uchar ver_pat[] = {			// vertical pattern
    0x08, 0x82, 0x20, 0x08, 0x82, 0x20, 0x08, 0x82, 0x20, 0x08, 0x82, 0x20,
    0x08, 0x82, 0x20, 0x08, 0x82, 0x20, 0x08, 0x82, 0x20, 0x08, 0x82, 0x20,
    0x08, 0x82, 0x20, 0x08, 0x82, 0x20, 0x08, 0x82, 0x20, 0x08, 0x82, 0x20,
    0x08, 0x82, 0x20, 0x08, 0x82, 0x20, 0x08, 0x82, 0x20, 0x08, 0x82, 0x20,
    0x08, 0x82, 0x20, 0x08, 0x82, 0x20, 0x08, 0x82, 0x20, 0x08, 0x82, 0x20,
    0x08, 0x82, 0x20, 0x08, 0x82, 0x20, 0x08, 0x82, 0x20, 0x08, 0x82, 0x20 };
static const uchar cross_pat[] = {			// cross pattern
    0x08, 0x82, 0x20, 0x08, 0x82, 0x20, 0x08, 0x82, 0x20, 0xff, 0xff, 0xff,
    0x08, 0x82, 0x20, 0x08, 0x82, 0x20, 0x08, 0x82, 0x20, 0x08, 0x82, 0x20,
    0x08, 0x82, 0x20, 0xff, 0xff, 0xff, 0x08, 0x82, 0x20, 0x08, 0x82, 0x20,
    0x08, 0x82, 0x20, 0x08, 0x82, 0x20, 0x08, 0x82, 0x20, 0xff, 0xff, 0xff,
    0x08, 0x82, 0x20, 0x08, 0x82, 0x20, 0x08, 0x82, 0x20, 0x08, 0x82, 0x20,
    0x08, 0x82, 0x20, 0xff, 0xff, 0xff, 0x08, 0x82, 0x20, 0x08, 0x82, 0x20 };
static const uchar bdiag_pat[] = {			// backward diagonal pattern
    0x20, 0x20, 0x10, 0x10, 0x08, 0x08, 0x04, 0x04, 0x02, 0x02, 0x01, 0x01,
    0x80, 0x80, 0x40, 0x40, 0x20, 0x20, 0x10, 0x10, 0x08, 0x08, 0x04, 0x04,
    0x02, 0x02, 0x01, 0x01, 0x80, 0x80, 0x40, 0x40 };
static const uchar fdiag_pat[] = {			// forward diagonal pattern
    0x02, 0x02, 0x04, 0x04, 0x08, 0x08, 0x10, 0x10, 0x20, 0x20, 0x40, 0x40,
    0x80, 0x80, 0x01, 0x01, 0x02, 0x02, 0x04, 0x04, 0x08, 0x08, 0x10, 0x10,
    0x20, 0x20, 0x40, 0x40, 0x80, 0x80, 0x01, 0x01 };
static const uchar dcross_pat[] = {			// diagonal cross pattern
    0x22, 0x22, 0x14, 0x14, 0x08, 0x08, 0x14, 0x14, 0x22, 0x22, 0x41, 0x41,
    0x80, 0x80, 0x41, 0x41, 0x22, 0x22, 0x14, 0x14, 0x08, 0x08, 0x14, 0x14,
    0x22, 0x22, 0x41, 0x41, 0x80, 0x80, 0x41, 0x41 };
static const uchar * const pat_tbl[] = {
    dense1_pat, dense2_pat, dense3_pat, dense4_pat, dense5_pat,
    dense6_pat, dense7_pat,
    hor_pat, ver_pat, cross_pat, bdiag_pat, fdiag_pat, dcross_pat };

void QPainter::updatePen_wl()
{
    if ( testf(ExtDev) ) {
	QPDevCmdParam param[1];
	param[0].pen = &cpen;
	if ( !pdev->cmd( QPaintDevice::PdcSetPen, this, param ) )
	    return;
    }
    if ( d->gfx )
	d->gfx->setPen( cpen );
}

void QPainter::updateBrush_wl()
{
    if ( testf(ExtDev) ) {
	QPDevCmdParam param[1];
	param[0].brush = &cbrush;
	if ( !pdev->cmd( QPaintDevice::PdcSetBrush, this, param ) )
	    return;
    }
    QGfx *gfx = d->gfx;
    if ( !gfx )
	return;

    const uchar *pat = 0;
    int bs = cbrush.style();
    int dd = 0;
    if ( bs >= Dense1Pattern && bs <= DiagCrossPattern ) {
	pat = pat_tbl[ bs-Dense1Pattern ];
	if ( bs <= Dense7Pattern )
	    dd = 8;
	else if ( bs <= CrossPattern )
	    dd = 24;
	else
	    dd = 16;
    }
    if ( pat ) {
	QString key;
	key.sprintf( "$qt-brush$%d", bs );
	QPixmap *pm = QPixmapCache::find( key );
	bool del = FALSE;
	if ( !pm ) {				// not already in pm dict
	    pm = new QBitmap( dd, dd, pat, TRUE );
	    Q_CHECK_PTR( pm );
	    del = !QPixmapCache::insert( key, pm );
	}
	if ( cbrush.data->pixmap )
	    delete cbrush.data->pixmap;
	cbrush.data->pixmap = new QPixmap( *pm );
	if ( del )
	    delete pm;
    }

    gfx->setBrush( cbrush );
    gfx->setBrushPixmap( cbrush.data->pixmap );
}

bool QPainter::begin_wl( const QPaintDevice *pd, bool unclipped )
{
    if ( isActive() ) {				// already active painting
#if defined(QT_CHECK_STATE)
	qWarning( "QPainter::begin: Painter is already active."
		 "\n\tYou must end() the painter before a second begin()" );
#endif
	return FALSE;
    }
    if ( pd == 0 ) {
#if defined(QT_CHECK_NULL)
	qWarning( "QPainter::begin: Paint device cannot be null" );
#endif
	return FALSE;
    }

    const QWidget *copyFrom = 0;
    pdev = redirect( (QPaintDevice*)pd );
    if ( pdev ) {				    // redirected paint device?
	if ( pd->devType() == QInternal::Widget )
	    copyFrom = (const QWidget *)pd;	    // copy widget settings
    } else {
	pdev = (QPaintDevice*)pd;
    }

    if ( pdev->isExtDev() && pdev->paintingActive() ) {
		// somebody else is already painting
#if defined(QT_CHECK_STATE)
	qWarning( "QPainter::begin: Another QPainter is already painting "
		 "this device;\n\tAn extended paint device can only be painted "
	         "by one QPainter at a time." );
#endif
	return FALSE;
    }

    if ( !d ) {
	d = new QPainterPrivate;
	d->gfx = 0;
    }
    bool reinit = flags != IsStartingUp;	// 2nd or 3rd etc. time called
    flags = IsActive | DirtyFont | WlDev;	// init flags
    int dt = pdev->devType();			// get the device type

    if ( (pdev->devFlags & QInternal::ExternalDevice) != 0 ) // external device
	setf(ExtDev);
    else if ( dt == QInternal::Pixmap )		// device is a pixmap
	((QPixmap*)pdev)->detach();		// will modify it

    // the X11 members have no meaning here
    dpy = 0;
    scrn = 0;
    hd = 0;
    rendhd = 0;
    gc = gc_brush = 0;

    delete d->gfx;
    d->gfx = qt_wl_graphics_context( pdev );
    // if gfx == 0 we might have an invalid pixmap
    if ( d->gfx == 0 && !testf(ExtDev) ) {
#if defined(QT_CHECK_NULL)
	if ( dt != QInternal::Pixmap || !((QPixmap*)pdev)->isNull() )
	    qWarning( "QPainter::begin: Unable to get graphics context" );
	else
	    qWarning( "QPainter::begin: Cannot paint null pixmap" );
#endif
	flags = reinit ? 0 : IsStartingUp;
	pdev = 0;
	return FALSE;
    }

    if ( testf(ExtDev) ) {			// external device
	if ( !pdev->cmd( QPaintDevice::PdcBegin, this, 0 ) ) {
	    // could not begin painting
	    flags = reinit ? 0 : IsStartingUp;
	    pdev = 0;
	    return FALSE;
	}
	if ( tabstops )				// update tabstops for device
	    setTabStops( tabstops );
	if ( tabarray )				// update tabarray for device
	    setTabArray( tabarray );
    }

    pdev->painters++;				// also tell paint device
    bro = curPt = QPoint( 0, 0 );
    if ( reinit ) {
	bg_mode = TransparentMode;		// default background mode
	rop = CopyROP;				// default ROP
	wxmat.reset();				// reset world xform matrix
	xmat.reset();
	ixmat.reset();
	txop = txinv = 0;
	if ( dt != QInternal::Widget ) {
	    QFont  defaultFont;			// default drawing tools
	    QPen   defaultPen;
	    QBrush defaultBrush;
	    cfont  = defaultFont;		// set these drawing tools
	    cpen   = defaultPen;
	    cbrush = defaultBrush;
	    bg_col = white;			// default background color
	}
    }
    wx = wy = vx = vy = 0;			// default view origins

    if ( dt == QInternal::Widget ) {		// device is a widget
	QWidget *w = (QWidget*)pdev;
	cfont = w->font();			// use widget font
	cpen = QPen( w->foregroundColor() );	// use widget fg color
	if ( reinit ) {
	    QBrush defaultBrush;
	    cbrush = defaultBrush;
	}
	bg_col = w->backgroundColor();		// use widget bg color
	ww = vw = w->width();			// default view size
	wh = vh = w->height();
	if ( unclipped || w->testWFlags(WPaintUnclipped) ) { // paint direct on device
	    setf( NoCache );
	    setf( UsePrivateCx );		// as on X11: marks "unclipped"
	}
	if ( !widgetPainterList )
	    widgetPainterList = new QPtrList<QPainter>;
	widgetPainterList->prepend( this );
    } else if ( dt == QInternal::Pixmap ) {	// device is a pixmap
	QPixmap *pm = (QPixmap*)pdev;
	bool mono = pm->depth() == 1;		// monochrome bitmap
	if ( mono ) {
	    setf( MonoDev );
	    bg_col = color0;
	    cpen.setColor( color1 );
	}
	ww = vw = pm->width();			// default view size
	wh = vh = pm->height();
    } else if ( testf(ExtDev) ) {		// external device
	ww = vw = pdev->metric( QPaintDeviceMetrics::PdmWidth );
	wh = vh = pdev->metric( QPaintDeviceMetrics::PdmHeight );
    }
    if ( ww == 0 )
	ww = wh = vw = vh = 1024;
    if ( copyFrom ) {				// copy redirected widget
	cfont = copyFrom->font();
	cpen = QPen( copyFrom->foregroundColor() );
	bg_col = copyFrom->backgroundColor();
    }
    if ( testf(ExtDev) ) {			// external device
	setBackgroundColor_wl( bg_col );	// default background color
	setBackgroundMode_wl( TransparentMode ); // default background mode
	setRasterOp_wl( CopyROP );		// default raster operation
	updateBrush_wl();
	updatePen_wl();
    } else {
	initGfx_wl();
    }
    return TRUE;
}

bool QPainter::end_wl()
{
    if ( !isActive() ) {
#if defined(QT_CHECK_STATE)
	qWarning( "QPainter::end: Missing begin() or begin() failed" );
#endif
	return FALSE;
    }
    killPStack();

    if ( testf(ExtDev) )
	pdev->cmd( QPaintDevice::PdcEnd, this, 0 );

    if ( pdev->devType() == QInternal::Widget && widgetPainterList )
	widgetPainterList->removeRef( this );

    delete d->gfx;
    d->gfx = 0;

    if ( pfont ) {
	delete pfont;
	pfont = 0;
    }

    flags = 0;
    pdev->painters--;
    pdev = 0;
    return TRUE;
}

void QPainter::setBackgroundColor_wl( const QColor &c )
{
    bg_col = c;
    if ( testf(ExtDev) ) {
	QPDevCmdParam param[1];
	param[0].color = &bg_col;
	if ( !pdev->cmd( QPaintDevice::PdcSetBkColor, this, param ) )
	    return;
    }
    if ( d->gfx )
	d->gfx->setBackgroundColor( bg_col );
}

void QPainter::setBackgroundMode_wl( BGMode m )
{
    bg_mode = m;
    if ( testf(ExtDev) ) {
	QPDevCmdParam param[1];
	param[0].ival = m;
	if ( !pdev->cmd( QPaintDevice::PdcSetBkMode, this, param ) )
	    return;
    }
    if ( d->gfx )
	d->gfx->setOpaqueBackground( bg_mode == OpaqueMode );
}

void QPainter::setRasterOp_wl( RasterOp r )
{
    rop = r;
    if ( testf(ExtDev) ) {
	QPDevCmdParam param[1];
	param[0].ival = r;
	if ( !pdev->cmd( QPaintDevice::PdcSetROP, this, param ) )
	    return;
    }
    if ( d->gfx )
	d->gfx->setRop( r );
}

void QPainter::setBrushOrigin_wl( int x, int y )
{
    bro = QPoint( x, y );
    if ( testf(ExtDev) ) {
	QPDevCmdParam param[1];
	param[0].point = &bro;
	pdev->cmd( QPaintDevice::PdcSetBrushOrigin, this, param );
    }
    // the gfx gets the brush offset at each fill (drawRect)
}

// setClipping() has set ClipOn; as on X11 the clip region crgn stays as
// given, painting on the paint event's device is clipped to the event's
// region in both cases
void QPainter::setClipping_wl( bool enable )
{
    if ( testf(ExtDev) ) {
	if ( block_ext )
	    return;
	QPDevCmdParam param[1];
	param[0].ival = enable;
	if ( !pdev->cmd( QPaintDevice::PdcSetClip, this, param ) )
	    return;
    }
    QGfx *gfx = d->gfx;
    if ( !gfx )
	return;
    const QRegion *peRegion = pdev == qt_wl_paintevent_device()
			      ? qt_wl_paintevent_region() : 0;
    if ( enable )
	gfx->setClipRegion( peRegion ? crgn.intersect( *peRegion ) : crgn );
    else if ( peRegion )
	gfx->setClipRegion( *peRegion );
    else
	gfx->setClipping( FALSE );
}

// the painter's state into a new QGfx
void QPainter::initGfx_wl()
{
    QGfx *gfx = d->gfx;
    if ( !gfx )
	return;
    gfx->setBackgroundColor( bg_col );
    gfx->setOpaqueBackground( bg_mode == OpaqueMode );
    gfx->setRop( (RasterOp)rop );
    updateBrush_wl();
    updatePen_wl();
    if ( pdev->devType() == QInternal::Widget &&
	 ( testf(UsePrivateCx) || ((QWidget*)pdev)->testWFlags(WPaintUnclipped) ) ) {
	// paint direct on the device, over the children
	QWidget *w = (QWidget*)pdev;
	gfx->setWidgetRegion( QRect(w->mapToGlobal(QPoint(0,0)), w->size()) );
    }
    setClipping_wl( testf(ClipOn) );
}

void QPainter::drawPolyInternal_wl( const QPointArray &a, bool close )
{
    QGfx *gfx = d->gfx;
    if ( a.size() < 2 || !gfx )
	return;

    int x1, y1, x2, y2;				// connect last to first point
    a.point( a.size()-1, &x1, &y1 );
    a.point( 0, &x2, &y2 );
    bool do_close = close && !(x1 == x2 && y1 == y2);

    if ( close && cbrush.style() != NoBrush ) {	// filled polygon
	gfx->setBrushOffset( -bro.x(), -bro.y() );	// the spans add their x
	// QGfxRaster::drawPolygon() draws the outline with the pen too
	gfx->drawPolygon( a, FALSE, 0, a.size() );
	return;
    }
    if ( cpen.style() != NoPen ) {		// draw outline
	gfx->drawPolyline( a, 0, a.size() );
	if ( do_close )
	    gfx->drawLine( x1, y1, x2, y2 );
    }
}

void QPainter::drawPoint_wl( int x, int y )
{
    if ( testf(ExtDev) ) {
	QPDevCmdParam param[1];
	QPoint p( x, y );
	param[0].point = &p;
	if ( !pdev->cmd( QPaintDevice::PdcDrawPoint, this, param ) )
	    return;
    }
    QGfx *gfx = d->gfx;
    if ( !gfx || cpen.style() == NoPen )
	return;
    map( x, y, &x, &y );
    gfx->drawPoint( x, y );
}

void QPainter::drawPoints_wl( const QPointArray& a, int index, int npoints )
{
    if ( cpen.style() == NoPen && !testf(ExtDev) )
	return;
    QPointArray pa = a;
    if ( testf(ExtDev) ) {
	QPDevCmdParam param[1];
	for ( int i=0; i<npoints; i++ ) {
	    QPoint p( pa[index+i].x(), pa[index+i].y() );
	    param[0].point = &p;
	    if ( !pdev->cmd( QPaintDevice::PdcDrawPoint, this, param ) )
		return;
	}
    }
    QGfx *gfx = d->gfx;
    if ( !gfx || cpen.style() == NoPen )
	return;
    if ( txop != TxNone ) {
	pa = xForm( a, index, npoints );
	if ( pa.size() != a.size() ) {
	    index = 0;
	    npoints = pa.size();
	}
    }
    gfx->drawPoints( pa, index, npoints );
}

void QPainter::moveTo_wl( int x, int y )
{
    if ( testf(ExtDev) ) {
	QPDevCmdParam param[1];
	QPoint p( x, y );
	param[0].point = &p;
	if ( !pdev->cmd( QPaintDevice::PdcMoveTo, this, param ) || !d->gfx )
	    return;
    }
    curPt = QPoint( x, y );
}

// from (cx, cy) to (x, y), both in logical coordinates; lineTo() has
// already moved curPt
void QPainter::lineTo_wl( int cx, int cy, int x, int y )
{
    if ( testf(ExtDev) ) {
	QPDevCmdParam param[1];
	QPoint p( x, y );
	param[0].point = &p;
	if ( !pdev->cmd( QPaintDevice::PdcLineTo, this, param ) )
	    return;
    }
    QGfx *gfx = d->gfx;
    if ( !gfx || cpen.style() == NoPen )
	return;
    map( x, y, &x, &y );
    map( cx, cy, &cx, &cy );
    gfx->drawLine( cx, cy, x, y );
}

void QPainter::drawLine_wl( int x1, int y1, int x2, int y2 )
{
    if ( testf(ExtDev) ) {
	QPDevCmdParam param[2];
	QPoint p1(x1, y1), p2(x2, y2);
	param[0].point = &p1;
	param[1].point = &p2;
	if ( !pdev->cmd( QPaintDevice::PdcDrawLine, this, param ) )
	    return;
    }
    QGfx *gfx = d->gfx;
    if ( !gfx || cpen.style() == NoPen )
	return;
    map( x1, y1, &x1, &y1 );
    map( x2, y2, &x2, &y2 );
    gfx->drawLine( x1, y1, x2, y2 );
}

void QPainter::drawRect_wl( int x, int y, int w, int h )
{
    if ( testf(ExtDev) ) {
	QPDevCmdParam param[1];
	QRect r( x, y, w, h );
	param[0].rect = &r;
	if ( !pdev->cmd( QPaintDevice::PdcDrawRect, this, param ) )
	    return;
    }
    QGfx *gfx = d->gfx;
    if ( !gfx )
	return;
    if ( txop == TxRotShear ) {			// rotate/shear polygon
	QPointArray pa = xmat.mapToPolygon( QRect(x, y, w, h) );
	pa.resize( 5 );
	pa.setPoint( 4, pa.point( 0 ) );
	drawPolyInternal_wl( pa );
	return;
    }
    map( x, y, w, h, &x, &y, &w, &h );
    if ( w <= 0 || h <= 0 ) {
	if ( w == 0 || h == 0 )
	    return;
	fix_neg_rect( &x, &y, &w, &h );
    }

    if ( cpen.style() != NoPen ) {
	if ( cpen.width() > 1 ) {
	    QPointArray a( QRect(x,y,w,h), TRUE );
	    drawPolyInternal_wl( a );
	    return;
	}
	int x1 = x;
	int y1 = y;
	int x2 = x + (w-1);
	int y2 = y + (h-1);
	gfx->drawLine( x1, y1, x2, y1 );
	if ( h > 1 ) {
	    gfx->drawLine( x1, y2, x2, y2 );
	    if ( h > 2 ) {
		gfx->drawLine( x1, y1+1, x1, y2-1 );
		if ( w > 1 )
		    gfx->drawLine( x2, y1+1, x2, y2-1 );
	    }
	}
	x += 1;
	y += 1;
	w -= 2;
	h -= 2;
    }

    if ( cbrush.style() != NoBrush && w > 0 && h > 0 ) {
	// the tiles start at (x, y): their phase there, X11's pattern
	// origin being the brush origin
	gfx->setBrushOffset( x-bro.x(), y-bro.y() );
	gfx->fillRect( x, y, w, h );
    }
}

// the dashed focus rectangle with the pen and raster operation that
// drawWinFocusRect() has set; FALSE when nothing is to be drawn
bool QPainter::drawWinFocusRect_wl( int x, int y, int w, int h )
{
    if ( testf(ExtDev) ) {
	QPDevCmdParam param[1];
	QRect r( x, y, w, h );
	param[0].rect = &r;
	if ( !pdev->cmd( QPaintDevice::PdcDrawRect, this, param ) )
	    return FALSE;
    }
    QGfx *gfx = d->gfx;
    if ( !gfx )
	return FALSE;
    map( x, y, w, h, &x, &y, &w, &h );
    if ( w <= 0 || h <= 0 ) {
	if ( w == 0 || h == 0 )
	    return FALSE;
	fix_neg_rect( &x, &y, &w, &h );
    }
    static char winfocus_line[] = { 1, 1 };
    gfx->setDashes( winfocus_line, 2 );
    gfx->setDashedLines( TRUE );
    int x2 = x + (w-1);
    int y2 = y + (h-1);
    gfx->drawLine( x, y, x2, y );
    if ( h > 1 ) {
	gfx->drawLine( x, y2, x2, y2 );
	if ( h > 2 ) {
	    gfx->drawLine( x, y+1, x, y2-1 );
	    if ( w > 1 )
		gfx->drawLine( x2, y+1, x2, y2-1 );
	}
    }
    gfx->setDashedLines( FALSE );
    return TRUE;
}

void QPainter::drawRoundRect_wl( int x, int y, int w, int h, int xRnd, int yRnd )
{
    if ( xRnd <= 0 || yRnd <= 0 ) {
	drawRect_wl( x, y, w, h );		// draw normal rectangle
	return;
    }
    if ( xRnd >= 100 )				// fix ranges
	xRnd = 99;
    if ( yRnd >= 100 )
	yRnd = 99;
    if ( testf(ExtDev) ) {
	QPDevCmdParam param[3];
	QRect r( x, y, w, h );
	param[0].rect = &r;
	param[1].ival = xRnd;
	param[2].ival = yRnd;
	if ( !pdev->cmd( QPaintDevice::PdcDrawRoundRect, this, param ) )
	    return;
    }
    if ( !d->gfx )
	return;
    QPointArray a;
    if ( w <= 0 || h <= 0 )
	fix_neg_rect( &x, &y, &w, &h );
    w--;
    h--;
    int rxx = w*xRnd/200;
    int ryy = h*yRnd/200;
    int rxx2 = 2*rxx;
    int ryy2 = 2*ryy;
    int xx, yy;

    a.makeEllipse( x, y, rxx2, ryy2 );
    int s = a.size()/4;
    int i = 0;
    while ( i < s ) {
	a.point( i, &xx, &yy );
	xx += w - rxx2;
	a.setPoint( i++, xx, yy );
    }
    i = 2*s;
    while ( i < 3*s ) {
	a.point( i, &xx, &yy );
	yy += h - ryy2;
	a.setPoint( i++, xx, yy );
    }
    while ( i < 4*s ) {
	a.point( i, &xx, &yy );
	xx += w - rxx2;
	yy += h - ryy2;
	a.setPoint( i++, xx, yy );
    }
    drawPolyInternal_wl( xForm(a) );
}

void QPainter::drawEllipse_wl( int x, int y, int w, int h )
{
    if ( testf(ExtDev) ) {
	QPDevCmdParam param[1];
	QRect r( x, y, w, h );
	param[0].rect = &r;
	if ( !pdev->cmd( QPaintDevice::PdcDrawEllipse, this, param ) )
	    return;
    }
    QGfx *gfx = d->gfx;
    if ( !gfx )
	return;
    QPointArray a;
    a.makeArc( x, y, w, h, 0, 360*16, xmat );
    QPen tmppen = cpen;
    tmppen.setJoinStyle( BevelJoin );
    gfx->setPen( tmppen );
    drawPolyInternal_wl( a );
    gfx->setPen( cpen );
}

void QPainter::drawArc_wl( int x, int y, int w, int h, int a, int alen )
{
    if ( testf(ExtDev) ) {
	QPDevCmdParam param[3];
	QRect r( x, y, w, h );
	param[0].rect = &r;
	param[1].ival = a;
	param[2].ival = alen;
	if ( !pdev->cmd( QPaintDevice::PdcDrawArc, this, param ) )
	    return;
    }
    if ( !d->gfx )
	return;
    QPointArray pa;
    pa.makeArc( x, y, w, h, a, alen, xmat );	// arc polyline
    drawPolyInternal_wl( pa, FALSE );
}

void QPainter::drawPie_wl( int x, int y, int w, int h, int a, int alen )
{
    // Make sure "a" is 0..360*16, as otherwise a*4 may overflow 16 bits.
    if ( a > (360*16) ) {
	a = a % (360*16);
    } else if ( a < 0 ) {
	a = a % (360*16);
	if ( a < 0 ) a += (360*16);
    }
    if ( testf(ExtDev) ) {
	QPDevCmdParam param[3];
	QRect r( x, y, w, h );
	param[0].rect = &r;
	param[1].ival = a;
	param[2].ival = alen;
	if ( !pdev->cmd( QPaintDevice::PdcDrawPie, this, param ) )
	    return;
    }
    if ( !d->gfx )
	return;
    QPointArray pa;
    pa.makeArc( x, y, w, h, a, alen, xmat );	// arc polyline
    int n = pa.size();
    int cx, cy;
    xmat.map( x+w/2, y+h/2, &cx, &cy );
    pa.resize( n+2 );
    pa.setPoint( n, cx, cy );			// add legs
    pa.setPoint( n+1, pa.at(0) );
    drawPolyInternal_wl( pa );
}

void QPainter::drawChord_wl( int x, int y, int w, int h, int a, int alen )
{
    if ( testf(ExtDev) ) {
	QPDevCmdParam param[3];
	QRect r( x, y, w, h );
	param[0].rect = &r;
	param[1].ival = a;
	param[2].ival = alen;
	if ( !pdev->cmd( QPaintDevice::PdcDrawChord, this, param ) )
	    return;
    }
    if ( !d->gfx )
	return;
    QPointArray pa;
    pa.makeArc( x, y, w-1, h-1, a, alen, xmat ); // arc polygon
    int n = pa.size();
    pa.resize( n+1 );
    pa.setPoint( n, pa.at(0) );			// connect endpoints
    drawPolyInternal_wl( pa );
}

void QPainter::drawLineSegments_wl( const QPointArray &a, int index, int nlines )
{
    if ( testf(ExtDev) ) {
	QPointArray pa = a;
	if ( 2*nlines != (int)pa.size() ) {
	    pa = QPointArray( nlines*2 );
	    for ( int i=0; i<nlines*2; i++ )
		pa.setPoint( i, a.point(index+i) );
	}
	QPDevCmdParam param[1];
	param[0].ptarr = (QPointArray*)&pa;
	if ( !pdev->cmd( QPaintDevice::PdcDrawLineSegments, this, param ) )
	    return;
    }
    QGfx *gfx = d->gfx;
    if ( !gfx || cpen.style() == NoPen )
	return;
    bool tx = txop != TxNone;
    int x1, y1, x2, y2;
    for ( int i=0; i<nlines; i++ ) {
	a.point( index++, &x1, &y1 );
	a.point( index++, &x2, &y2 );
	if ( tx ) {
	    map( x1, y1, &x1, &y1 );
	    map( x2, y2, &x2, &y2 );
	}
	gfx->drawLine( x1, y1, x2, y2 );
    }
}

void QPainter::drawPolyline_wl( const QPointArray &a, int index, int npoints )
{
    QPointArray pa = a;
    if ( testf(ExtDev) ) {
	if ( npoints != (int)pa.size() ) {
	    pa = QPointArray( npoints );
	    for ( int i=0; i<npoints; i++ )
		pa.setPoint( i, a.point(index+i) );
	    index = 0;
	}
	QPDevCmdParam param[1];
	param[0].ptarr = (QPointArray*)&pa;
	if ( !pdev->cmd( QPaintDevice::PdcDrawPolyline, this, param ) )
	    return;
    }
    QGfx *gfx = d->gfx;
    if ( !gfx || cpen.style() == NoPen )
	return;
    if ( txop != TxNone ) {
	pa = xForm( pa, index, npoints );
	if ( pa.size() != (uint)npoints || index != 0 ) {
	    index   = 0;
	    npoints = pa.size();
	}
    }
    gfx->drawPolyline( pa, index, npoints );
}

void QPainter::drawPolygon_wl( const QPointArray &a, bool winding,
			       int index, int npoints )
{
    QPointArray pa = a;
    if ( testf(ExtDev) ) {
	if ( npoints != (int)a.size() ) {
	    pa = QPointArray( npoints );
	    for ( int i=0; i<npoints; i++ )
		pa.setPoint( i, a.point(index+i) );
	    index = 0;
	}
	QPDevCmdParam param[2];
	param[0].ptarr = (QPointArray*)&pa;
	param[1].ival = winding;
	if ( !pdev->cmd( QPaintDevice::PdcDrawPolygon, this, param ) )
	    return;
    }
    QGfx *gfx = d->gfx;
    if ( !gfx )
	return;
    if ( txop != TxNone ) {
	pa = xForm( pa, index, npoints );
	if ( pa.size() != (uint)npoints || index != 0 ) {
	    index   = 0;
	    npoints = pa.size();
	}
    }
    // the fill with the brush and the outline with the pen
    gfx->setBrushOffset( -bro.x(), -bro.y() );	// the spans add their x
    gfx->drawPolygon( pa, winding, index, npoints );
}

void QPainter::drawCubicBezier_wl( const QPointArray &a, int index )
{
    QPointArray pa( a );
    if ( index != 0 || a.size() > 4 ) {
	pa = QPointArray( 4 );
	for ( int i=0; i<4; i++ )
	    pa.setPoint( i, a.point(index+i) );
    }
    if ( testf(ExtDev) ) {
	QPDevCmdParam param[1];
	param[0].ptarr = (QPointArray*)&pa;
	if ( !pdev->cmd( QPaintDevice::PdcDrawCubicBezier, this, param ) )
	    return;
    }
    QGfx *gfx = d->gfx;
    if ( !gfx || cpen.style() == NoPen )
	return;
    if ( txop != TxNone )
	pa = xForm( pa );
    pa = pa.cubicBezier();
    gfx->drawPolyline( pa, 0, pa.size() );
}

// the source and alpha of a blit from a pixmap
static void qt_wl_set_pixmap_source( QGfx *gfx, const QPixmap &pixmap )
{
    gfx->setSource( &pixmap );
    const QBitmap *mask = pixmap.mask();
    if ( mask && !mask->isNull() ) {
	gfx->setAlphaType( QGfx::LittleEndianMask );
	gfx->setAlphaSource( mask->scanLine_wl(0), mask->bytesPerLine_wl() );
    } else if ( pixmap.hasAlphaChannel() ) {
	gfx->setAlphaType( QGfx::InlineAlpha );
    } else {
	gfx->setAlphaType( QGfx::IgnoreAlpha );
    }
}

// drawPixmap() has checked the source rectangle
void QPainter::drawPixmap_wl( int x, int y, const QPixmap &pixmap,
			      int sx, int sy, int sw, int sh )
{
    // the transformed pixmap is drawn with VxF and WxF cleared
    bool xf = testf(VxF|WxF);
    if ( testf(ExtDev) || ( xf && ( txop == TxScale || txop == TxRotShear ) ) ) {
	if ( sx != 0 || sy != 0 ||
	     sw != pixmap.width() || sh != pixmap.height() ) {
	    QPixmap tmp( sw, sh, pixmap.depth() );
	    bitBlt( &tmp, 0, 0, &pixmap, sx, sy, sw, sh, CopyROP, TRUE );
	    if ( pixmap.mask() ) {
		QBitmap mask( sw, sh );
		bitBlt( &mask, 0, 0, pixmap.mask(), sx, sy, sw, sh,
			CopyROP, TRUE );
		tmp.setMask( mask );
	    }
	    drawPixmap( x, y, tmp );
	    return;
	}
	if ( testf(ExtDev) ) {
	    QPDevCmdParam param[2];
	    QRect r( x, y, pixmap.width(), pixmap.height() );
	    param[0].rect	= &r;
	    param[1].pixmap = &pixmap;
	    if ( !pdev->cmd( QPaintDevice::PdcDrawPixmap, this, param ) || !d->gfx )
		return;
	}
	if ( xf && ( txop == TxScale || txop == TxRotShear ) ) {
	    QWMatrix mat( m11(), m12(),
			  m21(), m22(),
			  dx(),  dy() );
	    mat = QPixmap::trueMatrix( mat, sw, sh );
	    QPixmap pm = pixmap.xForm( mat );
	    if ( !pm.mask() && txop == TxRotShear ) {
		QBitmap bm_clip( sw, sh, 1 );
		bm_clip.fill( color1 );
		pm.setMask( bm_clip.xForm(mat) );
	    }
	    map( x, y, &x, &y );		// compute position of pixmap
	    int dx, dy;
	    mat.map( 0, 0, &dx, &dy );
	    uint save_flags = flags;
	    flags = IsActive | WlDev | (save_flags & ClipOn);
	    drawPixmap( x-dx, y-dy, pm );
	    flags = save_flags;
	    return;
	}
    }
    QGfx *gfx = d->gfx;
    if ( !gfx )
	return;
    if ( xf )
	map( x, y, &x, &y );
    qt_wl_set_pixmap_source( gfx, pixmap );
    gfx->blt( x, y, sw, sh, sx, sy );
}

// drawTiledPixmap() has normalised the offsets; no scaling transformation
void QPainter::drawTiledPixmap_wl( int x, int y, int w, int h,
				   const QPixmap &pixmap, int sx, int sy )
{
    QGfx *gfx = d->gfx;
    if ( !gfx )
	return;
    map( x, y, &x, &y );
    qt_wl_set_pixmap_source( gfx, pixmap );
    gfx->setBrushOffset( sx, sy );
    gfx->tiledBlt( x, y, w, h );
}

void qt_draw_transformed_rect_wl( QPainter *p,  int x, int y, int w,  int h, bool fill )
{
    QGfx *gfx = p->d->gfx;
    if ( !gfx )
	return;
    QPointArray points(5);
    int xp = x,  yp = y;
    p->map( xp, yp, &xp, &yp );
    points[0] = QPoint( xp,  yp );
    xp = x + w; yp = y;
    p->map( xp, yp, &xp, &yp );
    points[1] = QPoint( xp,  yp );
    xp = x + w; yp = y + h;
    p->map( xp, yp, &xp, &yp );
    points[2] = QPoint( xp,  yp );
    xp = x; yp = y + h;
    p->map( xp, yp, &xp, &yp );
    points[3] = QPoint( xp,  yp );
    points[4] = points[0];

    if ( fill )
	gfx->drawPolygon( points, FALSE, 0, 4 );
    else
	gfx->drawPolyline( points, 0, 5 );
}

void qt_draw_background_wl( QPainter *p, int x, int y, int w,  int h )
{
    if ( p->testf(QPainter::ExtDev) ) {
	if ( p->pdev->devType() == QInternal::Printer )
	    p->fillRect( x, y, w, h, p->bg_col );
	return;
    }
    QGfx *gfx = p->d->gfx;
    if ( !gfx )
	return;
    gfx->setPen( QPen::NoPen );
    gfx->setBrush( QBrush(p->backgroundColor()) );
    qt_draw_transformed_rect_wl( p, x, y, w, h, TRUE );
    gfx->setBrush( p->cbrush );
    gfx->setPen( p->cpen );
}

void QPainter::drawTextItem_wl( int x, int y, const QTextItem &ti, int textFlags )
{
    if ( testf(ExtDev) ) {
	QPDevCmdParam param[2];
	QPoint p( x, y );
	param[0].point = &p;
	param[1].textItem = &ti;
	if ( !pdev->cmd( QPaintDevice::PdcDrawTextItem, this, param ) || !d->gfx )
	    return;
    }
    if ( !d->gfx )
	return;

    QTextEngine *engine = ti.engine;
    QScriptItem *si = &engine->items[ti.item];

    engine->shape( ti.item );
    QFontEngine *fe = si->fontEngine;
    if ( !fe )
	return;

    x += si->x;
    y += si->y;

    // the Wayland font database makes FreeType and box engines only
    if ( fe->type() == QFontEngine::Freetype )
	drawGlyphsFT_wl( (QFontEngineFT *)fe, x, y, engine, si, textFlags );
    else if ( fe->type() == QFontEngine::Box )
	drawBoxes_wl( (QFontEngineBox *)fe, x, y, engine, si, textFlags );
}

// a rectangle in the pen colour, as XFillPolygon() with the pen's GC
static void qt_wl_fill_text_rect( QPainter *p, QGfx *gfx, int x, int y, int w, int h )
{
    gfx->setPen( QPen::NoPen );
    gfx->setBrush( QBrush( p->pen().color() ) );
    qt_draw_transformed_rect_wl( p, x, y, w, h, TRUE );
    gfx->setBrush( p->brush() );
    gfx->setPen( p->pen() );
}

// the underline, overline and strike out lines (drawLines() of
// qfontengine_x11.cpp)
static void qt_wl_draw_text_lines( QPainter *p, QGfx *gfx, QFontEngine *fe, int baseline,
				   int x1, int w, int textFlags )
{
    int lw = fe->lineThickness();
    if ( textFlags & Qt::Underline ) {
	int pos = fe->underlinePosition();
	qt_wl_fill_text_rect( p, gfx, x1, baseline + pos, w, lw );
    }
    if ( textFlags & Qt::Overline ) {
	int pos = fe->ascent() + 1;
	if ( !pos ) pos = 1;
	qt_wl_fill_text_rect( p, gfx, x1, baseline - pos, w, lw );
    }
    if ( textFlags & Qt::StrikeOut ) {
	int pos = fe->ascent() / 3;
	if ( !pos ) pos = 1;
	qt_wl_fill_text_rect( p, gfx, x1, baseline - pos, w, lw );
    }
}

void QPainter::drawBoxes_wl( QFontEngineBox *fe, int x, int y, const QTextEngine *engine,
			     const QScriptItem *si, int textFlags )
{
    // QFontEngineBox::draw(): an outlined square per glyph
    QGfx *gfx = d->gfx;
    GlyphAttributes *glyphAttributes = engine->glyphAttributes( (QScriptItem *)si );
    const int size = fe->size();
    gfx->setBrush( QBrush() );
    for ( int k = 0; k < si->num_glyphs; k++ ) {
	if ( !glyphAttributes[k].zeroWidth )
	    qt_draw_transformed_rect_wl( this, x + k * size, y - size + 2, size - 3, size - 3, FALSE );
    }
    gfx->setBrush( cbrush );
    if ( textFlags != 0 )
	qt_wl_draw_text_lines( this, gfx, fe, y, x, si->num_glyphs * size, textFlags );
}

/*
  QFontEngineXft::draw() on Wayland: the glyphs at Qt's positions, each
  composited on its own with the pen colour (the X servers with glamor,
  Xwayland among them, composite the glyphs of a CompositeText request one
  by one: where glyphs overlap the result is that of Xft on those servers;
  the software renderer adds them into one mask first, which is a little
  darker there).
*/
struct QWlGlyphSpec
{
    glyph_t glyph;
    int x, y;			// the glyph's origin in 26.6 device coordinates
};

static void qt_wl_draw_glyph_specs( QGfx *gfx, QFontEngineFT *fe, const QWlGlyphSpec *specs, int n,
				    QRgb color, const QRect &device )
{
    static const QGfx::MaskFormat formats[] = {
	QGfx::MaskMono, QGfx::MaskGray, QGfx::MaskLcd, QGfx::MaskColor };
    for ( int i = 0; i < n; ++i ) {
	// the subpixel phase of the origin (fractional positioning)
	const int phase = ( specs[i].x >> 4 ) & 3;
	const QFtGlyph *g = fe->glyph( specs[i].glyph, TRUE, phase );
	if ( !g->width || !g->height )
	    continue;
	const int gx = ( specs[i].x >> 6 ) - g->x;
	const int gy = ( specs[i].y >> 6 ) - g->y;
	if ( !device.intersects( QRect( gx, gy, g->width, g->height ) ) )
	    continue;
	gfx->blendMask( gx, gy, g->width, g->height, g->data, g->pitch,
			formats[g->format], color );
    }
}

void QPainter::drawGlyphsFT_wl( QFontEngineFT *fe, int x, int y, const QTextEngine *engine,
				const QScriptItem *si, int textFlags )
{
    QGfx *gfx = d ? d->gfx : 0;
    if ( !gfx || !si->num_glyphs )
	return;

    const int xorig = x;
    const int yorig = y;

    GlyphAttributes *glyphAttributes = engine->glyphAttributes( (QScriptItem *)si );

    QFontEngineFT *fnt = fe;
    bool transform = FALSE;
    const double scale = fe->scale();
    if ( txop >= TxScale || scale < 0.9999 || scale > 1.001 ) {
	// as QFontEngineXft: a font with the painter's matrix; Xft draws
	// what it cannot transform into an image and transforms that, here
	// the untransformed glyphs are drawn at the transformed positions
	FT_Face face = fe->lockFace();
	bool can_scale = face && ( face->face_flags & FT_FACE_FLAG_SCALABLE );
	double size = ( m11()*m22() - m12()*m21() ) * scale * scale
		      * fe->fontDef.pixelSize * fe->fontDef.pixelSize;
	if ( size > 256*256 || scale < .9999 || scale > 1.001 )
	    can_scale = FALSE;
	if ( can_scale ) {
	    QFontEngineFT *t = fe->transformedEngine( m11()*scale, -m21()*scale,
						      -m12()*scale, m22()*scale );
	    if ( t )
		fnt = t;
	}
	transform = TRUE;
    } else if ( txop == TxTranslate ) {
	map( x, y, &x, &y );
    }

    glyph_t *glyphs = engine->glyphs( (QScriptItem *)si );
    advance_t *advances = engine->advances( (QScriptItem *)si );
    qoffset_t *offsets = engine->offsets( (QScriptItem *)si );

    if ( textFlags != 0 )
	qt_wl_draw_text_lines( this, gfx, fe, yorig, xorig, si->width, textFlags );

    if ( si->isSpace )
	return;

    QRect device( 0, 0, pdev->metric( QPaintDeviceMetrics::PdmWidth ),
		  pdev->metric( QPaintDeviceMetrics::PdmHeight ) );
    if ( pdev->devType() == QInternal::Widget && ((QWidget *)pdev)->isTopLevel() ) {
	// a top-level paints its frame too (QWSManager: the caption)
	const QWidget *w = (const QWidget *)pdev;
	QRect fg = w->frameGeometry();
	device = QRect( fg.topLeft() - w->geometry().topLeft(), fg.size() );
    }
    const QRgb color = cpen.color().rgb();
    const bool rtl = si->analysis.bidiLevel % 2;
    // fractional positioning (HarfBuzz): the exact positions from the
    // item's integer origin, rounded to a quarter pixel (the subpixel
    // phase of the glyph image), as QFontEngineXft::drawFixed() on X11;
    // transformed text keeps the integer positions
    const qfixedpos_t *fixed = si->fixedPositions && !transform ? engine->fixedPositions( si ) : 0;
    int pen = 0;
    QWlGlyphSpec specs[64];
    int nspecs = 0;
    for ( int k = 0; k < si->num_glyphs; ++k ) {
	const int i = rtl ? si->num_glyphs - 1 - k : k;
	int xp = x;
	int yp = y;
	int fx = 0, fy = 0;
	if ( fixed ) {
	    const int gx = x * 64 + pen + fixed[i].x;
	    const int gy = y * 64 + fixed[i].y;
	    pen += fixed[i].advance;
	    if ( si->hasPositioning && glyphAttributes[i].zeroWidth )
		continue;
	    fx = ( ( gx + 8 ) >> 4 ) * 16;
	    fy = ( ( gy + 32 ) >> 6 ) * 64;
	    xp = fx >> 6;
	    yp = fy >> 6;
	} else {
	    x += advances[i];
	    if ( si->hasPositioning ) {
		if ( glyphAttributes[i].zeroWidth )
		    continue;
		xp += offsets[i].x;
		yp += offsets[i].y;
	    }
	    if ( transform )
		map( xp, yp, &xp, &yp );
	    fx = xp * 64;
	    fy = yp * 64;
	}
	// as the short coordinates of XftGlyphSpec
	if ( xp >= SHRT_MAX || xp <= SHRT_MIN || yp >= SHRT_MAX || yp <= SHRT_MIN )
	    continue;
	specs[nspecs].glyph = glyphs[i];
	specs[nspecs].x = fx;
	specs[nspecs].y = fy;
	if ( ++nspecs == 64 ) {
	    qt_wl_draw_glyph_specs( gfx, fnt, specs, nspecs, color, device );
	    nspecs = 0;
	}
    }
    if ( nspecs )
	qt_wl_draw_glyph_specs( gfx, fnt, specs, nspecs, color, device );
}
