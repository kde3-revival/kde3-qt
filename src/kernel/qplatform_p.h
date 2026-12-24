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

/*
  The "internal" platform: Qt inside a Wayland compositor (kwin_wayland),
  for the compositor's own windows (KWin's decorations, tab box, menus).
  The Wayland back end runs without a connection: the top-levels' backing
  stores go to the compositor through these calls, and the compositor
  delivers the input with the qt3_internal_* functions below.  The host
  calls qt3_internal_platform() before it creates the QApplication; the
  coordinates of Qt's virtual screen are then the compositor's layout
  coordinates.  C functions, so that a host can look them up (weak
  symbols) and still run with a Qt without them.  Version 1.
*/
struct Qt3InternalPlatform {
    int version;		// 1
    void *data;			// handed back to every call
    int screen_width, screen_height;
    // a top-level shows; popup: a menu/combo list (grab: it wants all the
    // pointer input until it closes); parent: the window it belongs to
    // (0: none); x, y, w, h: in layout coordinates
    void (*map)( void *data, int id, int parent, int popup, int grab, int x, int y, int w, int h );
    void (*unmap)( void *data, int id );
    void (*geometry)( void *data, int id, int x, int y, int w, int h );
    // the window's contents: 32 bpp XRGB (DRM_FORMAT_XRGB8888), owned by Qt,
    // valid during the call
    void (*update)( void *data, int id, const unsigned char *pixels, int w, int h, int stride );
    // the pointer's cursor over our windows: a cursor theme name, 0: hidden
    void (*cursor)( void *data, const char *name );
};
extern "C" {
// TRUE: Qt will run on the internal platform (call before QApplication)
Q_EXPORT int qt3_internal_platform( const Qt3InternalPlatform *platform );
// the pointer: window-local coordinates; button 1 left, 2 right, 3 middle;
// a wheel delta in Qt's units (120 per notch, positive away from the user)
Q_EXPORT void qt3_internal_pointer_enter( int id, double x, double y );
Q_EXPORT void qt3_internal_pointer_motion( double x, double y );
Q_EXPORT void qt3_internal_pointer_button( int button, int pressed );
Q_EXPORT void qt3_internal_pointer_leave( int id );
Q_EXPORT void qt3_internal_pointer_wheel( int delta, int horizontal );
// the keyboard: an xkb keymap as text, evdev key codes, xkb modifier masks
Q_EXPORT void qt3_internal_keyboard_keymap( const char *keymap );
Q_EXPORT void qt3_internal_keyboard_enter( int id );
Q_EXPORT void qt3_internal_keyboard_leave( int id );
Q_EXPORT void qt3_internal_keyboard_key( unsigned int key, int pressed );
Q_EXPORT void qt3_internal_keyboard_modifiers( unsigned int depressed, unsigned int latched,
					       unsigned int locked, unsigned int group );
}
// the host's calls (0: Wayland or X11 as usual)
extern const Qt3InternalPlatform *qt_wl_internal;

class QRect;
class QPaintDevice;

// Wayland: bitBlt() of the back end (qpaintdevice_wl.cpp)
void qt_wl_bitBlt( QPaintDevice *dst, int dx, int dy, const QPaintDevice *src,
		   int sx, int sy, int sw, int sh, Qt::RasterOp rop, bool ignoreMask );
class QRect;
class QSize;
// Wayland (qwindowsystem_wayland.cpp): the screens of QDesktopWidget, one
// per output, left to right; their count, the geometries new[]-allocated
int qt_wl_screens( QRect **rects );
// the layout's size from 0, 0 (the desktop widget's)
QSize qt_wl_layout_size();
// (qapplication_wl.cpp) the outputs changed at run time
void qt_wl_screens_changed();

class QWidget;
class QPoint;
class QBitmap;
// Wayland (qapplication_wl.cpp): commit what was painted, flush the
// requests; qt_wl_sync() also waits for the compositor (a roundtrip)
void qt_wl_flush();
void qt_wl_sync();
// Wayland cursors (qapplication_wl.cpp): the override cursor stack has
// changed; a widget's cursor has changed; the pointer position; the id
// of a cursor for the server (the shape, or a defined bitmap cursor)
void qt_wl_override_cursor_changed();
void qt_wl_enforce_cursor( QWidget *w );
QPoint qt_wl_cursor_pos();
unsigned long qt_wl_cursor_id( int shape, const QBitmap *bm, const QBitmap *mask,
			       int hotX, int hotY );

#endif
