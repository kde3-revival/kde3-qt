/****************************************************************************
**
** Qt3 with the platform chosen at run time: start-up and clean-up of the
** Wayland back end.
**
** The public ABI is the X11 one, so the X11 statics of QPaintDevice are
** filled with a fake TrueColor 32 bpp screen (DPI 96): X11 code that only
** reads them (QColor, font sizes, depth checks in applications) keeps
** working; only the Display stays NULL.  XRender is off.
**
** This file is part of the kde3-revival Qt fork; GPL v2 or v3.
**
****************************************************************************/

#include "qplatformdefs.h"
#include "qapplication.h"
#include "qpaintdevice.h"
#include "qcolor.h"
#include "qfont.h"
#include "qcursor.h"
#include "qpainter.h"
#include "qplatform_p.h"
#if defined(QT_THREAD_SUPPORT)
#include "qthread.h"
#endif

#include <X11/Xlib.h>
#include <X11/Xutil.h>
#include <wayland-client.h>
#include <stdlib.h>

extern bool qt_use_xrender;                     // qapplication_x11.cpp

static Visual wl_visual;                        // the fake X11 visual
static int wl_depth[1] = { 32 };
static int wl_cells[1] = { 256 };
static Qt::HANDLE wl_root[1] = { 0 };
static Qt::HANDLE wl_cmap[1] = { 0 };
static bool wl_defcmap[1] = { FALSE };
static void *wl_vis[1] = { &wl_visual };
static bool wl_defvis[1] = { FALSE };

struct wl_display *qt_wl_display = 0;

struct wl_display *qt_wayland_display()
{
    return qt_wl_display;
}

void qt_init_wl( int *, char ** )
{
    wl_visual.c_class = TrueColor;
    wl_visual.red_mask = 0xff0000;
    wl_visual.green_mask = 0x00ff00;
    wl_visual.blue_mask = 0x0000ff;
    wl_visual.bits_per_rgb = 8;
    wl_visual.map_entries = 256;

    QPaintDevice::x_appdisplay = 0;
    QPaintDevice::x_appscreen = 0;
    QPaintDevice::x_appdepth_arr = wl_depth;
    QPaintDevice::x_appcells_arr = wl_cells;
    QPaintDevice::x_approotwindow_arr = wl_root;
    QPaintDevice::x_appcolormap_arr = wl_cmap;
    QPaintDevice::x_appdefcolormap_arr = wl_defcmap;
    QPaintDevice::x_appvisual_arr = wl_vis;
    QPaintDevice::x_appdefvisual_arr = wl_defvis;
    QPaintDevice::x_appdepth = 32;
    QPaintDevice::x_appcells = 256;
    QPaintDevice::x_approotwindow = 0;
    QPaintDevice::x_appcolormap = 0;
    QPaintDevice::x_appdefcolormap = FALSE;
    QPaintDevice::x_appvisual = &wl_visual;
    QPaintDevice::x_appdefvisual = FALSE;
    qt_use_xrender = FALSE;

    qt_wl_display = wl_display_connect( 0 );
    if ( !qt_wl_display )
	qFatal( "%s: cannot connect to the Wayland display (WAYLAND_DISPLAY=%s)",
		qAppName(), getenv( "WAYLAND_DISPLAY" ) ? getenv( "WAYLAND_DISPLAY" ) : "" );

    QColor::initialize();
    QFont::initialize();
    QCursor::initialize();
    QPainter::initialize();
#if defined(QT_THREAD_SUPPORT)
    QThread::initialize();
#endif
}

void qt_cleanup_wl()
{
    QFont::cleanup();
    QColor::cleanup();
#if defined(QT_THREAD_SUPPORT)
    QThread::cleanup();
#endif
    if ( qt_wl_display ) {
	wl_display_disconnect( qt_wl_display );
	qt_wl_display = 0;
    }
    QPaintDevice::x_appdepth_arr = 0;
    QPaintDevice::x_appcells_arr = 0;
    QPaintDevice::x_approotwindow_arr = 0;
    QPaintDevice::x_appcolormap_arr = 0;
    QPaintDevice::x_appdefcolormap_arr = 0;
    QPaintDevice::x_appvisual_arr = 0;
    QPaintDevice::x_appdefvisual_arr = 0;
    QPaintDevice::x_appvisual = 0;
}
