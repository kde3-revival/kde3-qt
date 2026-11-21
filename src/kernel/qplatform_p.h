/****************************************************************************
**
** The window system Qt runs on, chosen once at start-up (X11 or Wayland).
**
** This file is part of the kde3-revival Qt fork; GPL v2 or v3.
**
****************************************************************************/

#ifndef QPLATFORM_P_H
#define QPLATFORM_P_H

//
//  W A R N I N G
//  -------------
//
// This file is not part of the Qt API.  It exists for the convenience
// of Qt's own implementation.  This header file may change from version
// to version without notice, or even be removed.
//

#ifndef QT_H
#include "qglobal.h"
#include "qnamespace.h"
#endif

// TRUE when the application talks to a Wayland compositor (the platform
// code then goes to the *_wl back end); fixed by qt_choose_platform()
// before anything else and never changed afterwards
extern Q_EXPORT bool qt_wayland;

#if defined(Q_CC_GNU)
#  define QT_WL_LIKELY_X11( c ) __builtin_expect( !!(c), 0 )
#else
#  define QT_WL_LIKELY_X11( c ) (c)
#endif

// At the entry of a platform function: QT_WL_DISPATCH( return foo_wl( a ) );
#define QT_WL_DISPATCH( call ) do { if ( QT_WL_LIKELY_X11( qt_wayland ) ) { call; } } while ( 0 )

// Decides from $QT3_PLATFORM, $DISPLAY and $WAYLAND_DISPLAY (X11 first
// while both exist)
void qt_choose_platform();

class QRect;
class QPaintDevice;

// Wayland: bitBlt() of the back end (qpaintdevice_wl.cpp)
void qt_wl_bitBlt( QPaintDevice *dst, int dx, int dy, const QPaintDevice *src,
		   int sx, int sy, int sw, int sh, Qt::RasterOp rop, bool ignoreMask );
// Wayland: the screens of QDesktopWidget (count, geometries, empty work
// areas), new[]-allocated; replaces the arrays it is given
void qt_wl_screens( int *count, QRect **rects, QRect **workareas );

#endif
