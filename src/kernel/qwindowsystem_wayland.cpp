/****************************************************************************
**
** Qt3 on Wayland (prototype): the Wayland side of the QWS-derived platform.
**
** - QWaylandScreen: the QScreen of QWS; it has no framebuffer of its own
**   (only a scratch buffer for code that still asks for the screen gfx).
** - QWSServer: the in-process "server" that the QWS client code talks to.
**   Every top-level widget (window id from QWSDisplay::takeId) becomes a
**   wl_surface with an xdg_toplevel or an xdg_popup.  The region the client
**   requests is always granted in full: windows do not clip each other, the
**   compositor composes the surfaces.
** - Each surface has a backing store in memory (32 bpp, the QGfxRaster
**   format == WL_SHM_FORMAT_XRGB8888 on little endian); QWidget::
**   graphicsContext() paints into it (qt_wl_widget_gfx), and qt_wl_flush()
**   copies it into a free wl_shm buffer and commits, before the event loop
**   sleeps, throttled by frame callbacks.
** - Wayland has no global coordinates; QWS has them everywhere.  As in fox2
**   (lib/cairo/wayland/fxwayland.h) we keep a virtual screen: a top-level is
**   where Qt put it, a popup is placed relative to its parent with an
**   xdg_positioner, so the translation between them stays exact.
** - Input: wl_pointer / wl_keyboard (xkbcommon) -> QWSMouseEvent /
**   QWSKeyEvent / QWSFocusEvent, queued with qt_client_enqueue as the QWS
**   server did.  Key repeat is done here (wl_keyboard.repeat_info).
**
** This file is part of the kde3-revival Qt fork; GPL v2 or v3.
**
****************************************************************************/

#include "qwsconfig_wl_p.h" // first: the QWS configuration of the Wayland back end
#include "qwindowsystem_qws.h"
#include "qwsdisplay_qws.h"
#include "qwsregionmanager_qws.h"
#include "qwsproperty_qws.h"
#include "qwsdecoration_qws.h"
#include "qwsmanager_qws.h"
#include "qgfx_qws.h"
#include "qapplication.h"
#include "qwidget.h"
#include "qwidgetlist.h"
#include "qobjectlist.h"
#include "qsocketnotifier.h"
#include "qintdict.h"
#include "qvaluelist.h"
#include "qptrqueue.h"
#include "qcursor.h"
#include "qevent.h"
#include "qimage.h"
#include "qmime.h"
#include "qdatetime.h"
#include "qstrlist.h"
#include "qplatform_p.h"
#include <signal.h>

#include <wayland-client.h>
#include <wayland-cursor.h>
#include <xkbcommon/xkbcommon.h>
#include <xkbcommon/xkbcommon-compose.h>
#include "xdg-shell-client-protocol.h"
#include "xdg-decoration-unstable-v1-client-protocol.h"
#include "cursor-shape-v1-client-protocol.h"
#include "primary-selection-unstable-v1-client-protocol.h"
#include "xdg-activation-v1-client-protocol.h"
#include "xdg-output-unstable-v1-client-protocol.h"
#include "ext-image-capture-source-v1-client-protocol.h"
#include "ext-image-copy-capture-v1-client-protocol.h"
#include "kde3-shell-v1-client-protocol.h"

#include <sys/mman.h>
#include <sys/time.h>
#include <unistd.h>
#include <fcntl.h>
#include <string.h>
#include <stdlib.h>
#include <stdio.h>
#include <errno.h>
#include <poll.h>
#include <locale.h>
#include <linux/input-event-codes.h>

extern void qt_client_enqueue( const QWSEvent * );
extern QPtrQueue<QWSCommand> *qt_get_server_queue();
extern QScreen *qt_screen;
extern QWSDisplay *qt_fbdpy;

QWSServer *qwsServer = 0;
QPoint QWSServer::mousePosition;

static bool wl_debug = FALSE;
#define WLDBG if ( wl_debug ) qDebug

/*****************************************************************************
  Connection state
 *****************************************************************************/

struct QWlBuffer {
    wl_buffer *buffer;
    uchar *data;
    int w, h, size;
    bool busy;
};

struct QWlWindow {
    int id;
    bool popup, grab;
    wl_surface *surface;
    xdg_surface *xsurface;
    xdg_toplevel *toplevel;
    xdg_popup *xpopup;
    zxdg_toplevel_decoration_v1 *deco;
    QWlWindow *parent;          // popup: the window it is placed in
    QRect rect;                 // the surface, virtual screen coordinates
    uchar *mem;                 // backing store: rect.size(), 32 bpp
    int mw, mh;
    bool mapped;                // has a role
    bool configured;            // first configure came
    bool dirty;                 // painted since the last commit
    bool frame_pending;
    uint cfg_serial;
    bool need_ack;
    int cfg_w, cfg_h;           // size the compositor asked for (0: ours)
    bool cfg_pending;           // a size to apply in the next loop round
    bool maximized, activated, resizing;
    uint map_order;             // popups: the topmost grabbing one is the parent of the next
    QWlBuffer bufs[3];
    wl_callback *frame_cb;
    QString title;
    kde3_toplevel_v1 *k3;       // kwin_wayland: position, type, states
    uint wm_id;                 // kwin_wayland: the id in kde3_wm_v1 (0: not known)
    uint surface_serial;        // a new one for every wl_surface (qt_wl_window_surface())

    QWlWindow( int i ) : id( i ), popup( FALSE ), grab( FALSE ), surface( 0 ), xsurface( 0 ),
	toplevel( 0 ), xpopup( 0 ), deco( 0 ), parent( 0 ), mem( 0 ), mw( 0 ), mh( 0 ),
	mapped( FALSE ), configured( FALSE ), dirty( FALSE ), frame_pending( FALSE ),
	cfg_serial( 0 ), need_ack( FALSE ), cfg_w( 0 ), cfg_h( 0 ), cfg_pending( FALSE ),
	maximized( FALSE ), activated( FALSE ), resizing( FALSE ), map_order( 0 ), frame_cb( 0 ), k3( 0 ), wm_id( 0 ), surface_serial( 0 )
    { memset( bufs, 0, sizeof(bufs) ); }
};

// what the application says about a top-level (X11: _NET_WM_WINDOW_TYPE,
// _NET_WM_STATE written before or after it is mapped): kept for its life
struct QWlHints {
    int type;                   // kde3_toplevel_v1 window_type, -1: Qt's own
    uint states, mask;          // the states set (or cleared) in mask
    int strut[12];              // _NET_WM_STRUT_PARTIAL (kde3-shell version 4)
    bool has_strut;
    bool tray;                  // a system tray icon (KWin::setSystemTrayWindowFor())
    QWlHints() : type( -1 ), states( 0 ), mask( 0 ), has_strut( FALSE ), tray( FALSE ) { memset( strut, 0, sizeof(strut) ); }
};

// One wl_output: all are bound, each is a screen of QDesktopWidget, at its
// place in the compositor's layout (xdg-output; without it the outputs
// side by side in the order of the registry).  They come and go at run time
// (hotplug): the screens follow (qt_wl_screens_changed()).
struct QWlOutput {
    uint32_t name;              // the registry's
    wl_output *output;
    zxdg_output_v1 *xdg;
    int mode_w, mode_h, scale;  // the current mode
    QRect logical;              // xdg-output: place and size in the layout
};

struct QWlDisplay {
    wl_display *display;
    wl_registry *registry;
    wl_compositor *compositor;
    wl_shm *shm;
    xdg_wm_base *wmbase;
    wl_seat *seat;
    wl_pointer *pointer;
    wl_keyboard *keyboard;
    zxdg_decoration_manager_v1 *decomgr;
    wp_cursor_shape_manager_v1 *cursormgr;
    wp_cursor_shape_device_v1 *shapedev;
    wl_output *output;          // the first one (the cursor's scale)
    int out_w, out_h, out_scale;    // the layout's size (from 0, 0)
    QPtrList<QWlOutput> outputs;
    zxdg_output_manager_v1 *xoutmgr;
    ext_output_image_capture_source_manager_v1 *capsrcmgr;  // screenshots
    ext_image_copy_capture_manager_v1 *capmgr;
    QValueList<QRect> screens;  // the layout: QDesktopWidget's screens
    bool layout_dirty;          // an output changed: see apply_outputs()
    bool layout_ready;          // after startup: changes are announced

    QIntDict<QWlWindow> windows;
    QIntDict<QWlHints> hints;   // kdelibs' KWin::setType()/setState() by window id
    QWlWindow *ptrwin, *keywin;
    QWlWindow *grabwin;         // being moved or resized by the compositor
    QWlWindow *pending_out;     // its focus out, held back during the grab
    double px, py;
    int buttons;                // Qt button state
    int mods;                   // Qt modifier state (ShiftButton...)
    uint ptr_serial, input_serial, enter_serial;
    uint grab_serial;           // last button or key press
    uint press_serial;          // last button press (drags start with it)
    uint shape;                 // current cursor shape (0: hidden)
    int custom;                 // or the id of a bitmap cursor (0: none)
    wl_cursor_theme *ctheme;    // without cursor-shape-v1: the cursor theme
    wl_surface *csurface;
    xkb_context *xkb;
    xkb_compose_table *ctable;  // dead keys and the Compose key
    xkb_compose_state *cstate;
    uint swallowed[8];          // keys eaten by a compose sequence (no release)
    wl_data_device_manager *ddm;
    wl_data_device *ddev;
    QWlWindow *dndwin;          // a drag is over it
    xkb_keymap *keymap;
    xkb_state *xkbstate;
    int repeat_rate, repeat_delay;
    uint repeat_key;
    int next_id;
    QWSPropertyManager props;
    QPtrList<QWSInternalWindowInfo> infos;
};

static QWlDisplay *wl = 0;

// The internal platform (qplatform_p.h): no connection, the host composes
#define WL_INTERNAL ( qt_wl_internal != 0 )
#define HOST qt_wl_internal

static void flush_display()
{
    if ( wl && wl->display )
	wl_display_flush( wl->display );
}

static int qt_wl_time()
{
    struct timeval tv;
    gettimeofday( &tv, 0 );
    return (int)(tv.tv_sec*1000 + tv.tv_usec/1000);
}

/*****************************************************************************
  The screen: no framebuffer, only the output's size
 *****************************************************************************/

class QWaylandScreen : public QScreen
{
public:
    QWaylandScreen( int id ) : QScreen( id ) {}
    bool connect( const QString & ) {
	w = dw = wl ? wl->out_w : 1920;
	h = dh = wl ? wl->out_h : 1080;
	d = 32;
	lstep = w * 4;
	size = lstep * h;
	mapsize = size + 4096 + 65536;
	data = (uchar*)calloc( 1, mapsize );
	return TRUE;
    }
    bool initDevice() { return TRUE; }
    void disconnect() { free( data ); data = 0; }
    void setMode( int, int, int ) {}
    void shutdownDevice() {}
    bool supportsDepth( int dd ) const { return dd == 1 || dd == 32; }   // 1: masks
    int pixmapDepth() const { return 32; }
};

QScreen *qt_wayland_get_screen( int display_id )
{
    qt_screen = new QWaylandScreen( display_id );
    qt_screen->connect( QString::null );
    return qt_screen;
}

/*****************************************************************************
  Buffers
 *****************************************************************************/

static void buffer_release( void *data, wl_buffer * )
{
    ((QWlBuffer*)data)->busy = FALSE;
}
static const wl_buffer_listener buffer_listener = { buffer_release };

static void destroy_buffer( QWlBuffer &b )
{
    if ( b.buffer ) {
	wl_buffer_destroy( b.buffer );
	munmap( b.data, b.size );
    }
    memset( &b, 0, sizeof(b) );
}

static bool create_buffer( QWlBuffer &b, int w, int h, uint format = WL_SHM_FORMAT_XRGB8888 )
{
    int stride = w * 4;
    int size = stride * h;
    int fd = memfd_create( "qt3-wl-shm", MFD_CLOEXEC );
    if ( fd < 0 || ftruncate( fd, size ) < 0 ) {
	if ( fd >= 0 ) close( fd );
	return FALSE;
    }
    void *data = mmap( 0, size, PROT_READ|PROT_WRITE, MAP_SHARED, fd, 0 );
    if ( data == MAP_FAILED ) {
	close( fd );
	return FALSE;
    }
    wl_shm_pool *pool = wl_shm_create_pool( wl->shm, fd, size );
    b.buffer = wl_shm_pool_create_buffer( pool, 0, w, h, stride, format );
    wl_shm_pool_destroy( pool );
    close( fd );
    b.data = (uchar*)data;
    b.w = w; b.h = h; b.size = size;
    b.busy = FALSE;
    wl_buffer_add_listener( b.buffer, &buffer_listener, &b );
    return TRUE;
}

static QWlBuffer *free_buffer( QWlWindow *win )
{
    for ( int i = 0; i < 3; i++ ) {
	QWlBuffer &b = win->bufs[i];
	if ( b.buffer && !b.busy && ( b.w != win->mw || b.h != win->mh ) )
	    destroy_buffer( b );
	if ( b.buffer && !b.busy )
	    return &b;
    }
    for ( int i = 0; i < 3; i++ ) {
	QWlBuffer &b = win->bufs[i];
	if ( !b.buffer ) {
	    if ( create_buffer( b, win->mw, win->mh ) )
		return &b;
	    return 0;
	}
    }
    return 0;   // all three held by the compositor
}

/*****************************************************************************
  xdg-shell
 *****************************************************************************/

static void wm_base_ping( void *, xdg_wm_base *b, uint32_t serial )
{
    xdg_wm_base_pong( b, serial );
}
static const xdg_wm_base_listener wm_base_listener = { wm_base_ping };

static void xsurface_configure( void *data, xdg_surface *, uint32_t serial )
{
    QWlWindow *win = (QWlWindow*)data;
    win->cfg_serial = serial;
    win->need_ack = TRUE;
    win->configured = TRUE;
    win->dirty = TRUE;          // the ack goes with a commit
    if ( win->toplevel && win->cfg_w > 0 && win->cfg_h > 0 &&
	 ( win->cfg_w != win->mw || win->cfg_h != win->mh ) )
	win->cfg_pending = TRUE;
    WLDBG( "configure %d serial %u size %dx%d (have %dx%d)", win->id, serial,
	   win->cfg_w, win->cfg_h, win->mw, win->mh );
}
static const xdg_surface_listener xsurface_listener = { xsurface_configure };

static void toplevel_configure( void *data, xdg_toplevel *, int32_t w, int32_t h,
				wl_array *states )
{
    QWlWindow *win = (QWlWindow*)data;
    win->cfg_w = w;
    win->cfg_h = h;
    win->maximized = win->activated = win->resizing = FALSE;
    uint32_t *s;
    for ( s = (uint32_t*)states->data;
	  (char*)s < (char*)states->data + states->size; s++ ) {
	if ( *s == XDG_TOPLEVEL_STATE_MAXIMIZED ) win->maximized = TRUE;
	if ( *s == XDG_TOPLEVEL_STATE_ACTIVATED ) win->activated = TRUE;
	if ( *s == XDG_TOPLEVEL_STATE_RESIZING ) win->resizing = TRUE;
    }
}

// Work done once outside the Wayland listeners (they must not re-enter
// the display), from the event loop.  The timer is a 0 ms one, which
// fires again in any event loop the work runs: close() asking "Really
// Quit?" (Konsole) ran this twice, the inner run deleted the object and
// the outer one crashed on it.  So the timer goes before the work.
class QWlOnce : public QObject
{
public:
    QWlOnce() { startTimer( 0 ); }
protected:
    virtual void run() = 0;
    void timerEvent( QTimerEvent * ) {
	killTimers();
	run();
	delete this;
    }
};

class QWlCloser : public QWlOnce
{
public:
    QWlCloser( int i ) : id( i ) {}
    int id;
protected:
    void run() {
	QWidget *w = QWidget::find( (WId)id );
	if ( w )
	    w->close();
    }
};

static void toplevel_close( void *data, xdg_toplevel * )
{
    new QWlCloser( ((QWlWindow*)data)->id );   // close() outside the listener
}
static void toplevel_bounds( void *, xdg_toplevel *, int32_t, int32_t ) {}
static void toplevel_caps( void *, xdg_toplevel *, wl_array * ) {}
static const xdg_toplevel_listener toplevel_listener = {
    toplevel_configure, toplevel_close, toplevel_bounds, toplevel_caps
};

static bool wl_internal_move = FALSE;

class QWlMover : public QWlOnce
{
public:
    QWlMover( int i, const QPoint &d ) : id( i ), delta( d ) {}
    int id; QPoint delta;
protected:
    void run() {
	QWidget *w = QWidget::find( (WId)id );
	if ( w && w->isVisible() ) {
	    wl_internal_move = TRUE;
	    w->move( w->pos() + delta );
	    wl_internal_move = FALSE;
	}
    }
};

static void popup_configure( void *data, xdg_popup *, int32_t x, int32_t y,
			     int32_t, int32_t )
{
    QWlWindow *win = (QWlWindow*)data;
    if ( !win->parent )
	return;
    // Where the compositor put it, in the virtual screen: Qt must believe
    // it is there, or the pointer coordinates are wrong
    QPoint p = win->parent->rect.topLeft() + QPoint( x, y );
    if ( p != win->rect.topLeft() ) {
	WLDBG( "popup %d moved by the compositor to %d,%d", win->id, p.x(), p.y() );
	new QWlMover( win->id, p - win->rect.topLeft() );
    }
}
static void popup_done( void *data, xdg_popup * )
{
    QWlWindow *win = (QWlWindow*)data;
    WLDBG( "popup_done %d", win->id );
    new QWlCloser( win->id );
}
static void popup_repositioned( void *, xdg_popup *, uint32_t ) {}
static const xdg_popup_listener popup_listener = {
    popup_configure, popup_done, popup_repositioned
};

static void frame_done( void *data, wl_callback *cb, uint32_t )
{
    QWlWindow *win = (QWlWindow*)data;
    wl_callback_destroy( cb );
    win->frame_cb = 0;
    win->frame_pending = FALSE;
}
static const wl_callback_listener frame_listener = { frame_done };

/*****************************************************************************
  Windows
 *****************************************************************************/

static QWlWindow *find_window( int id, bool create )
{
    QWlWindow *win = wl->windows.find( id );
    if ( win || !create )
	return win;
    win = new QWlWindow( id );
    wl->windows.insert( id, win );
    QWSInternalWindowInfo *info = new QWSInternalWindowInfo;
    info->winid = id;
    info->clientid = 0;
    wl->infos.append( info );
    // the QWS region manager is where the client reads its allocation
    qt_fbdpy->regionManager()->add( id, QRegion() );
    return win;
}

// The backing store follows the region: QWS keeps what is on the screen
// where it is (it exposes only what is new), so the old content stays at
// the same virtual screen position: shifted when the top-left moves
static void resize_backing( QWlWindow *win, const QRect &nr )
{
    QRect old = win->rect;
    if ( nr.size() == QSize( win->mw, win->mh ) && nr.topLeft() == old.topLeft() && win->mem )
	return;
    int w = nr.width(), h = nr.height();
    uchar *mem = (uchar*)calloc( (size_t)w * h, 4 );
    if ( win->mem ) {
	// Qt 3's intersection of rectangles apart is not normalized: a width
	// or height below 0 (a move by more than the window's width)
	QRect keep = QRect( old.topLeft(), QSize( win->mw, win->mh ) ) & nr;
	if ( keep.isEmpty() )
	    keep = QRect();
	for ( int y = keep.top(); keep.isValid() && y <= keep.bottom(); y++ )
	    memcpy( mem + ( (y - nr.y())*w + keep.x() - nr.x() )*4,
		    win->mem + ( (y - old.y())*win->mw + keep.x() - old.x() )*4,
		    keep.width()*4 );
	free( win->mem );
    }
    win->mem = mem;
    win->mw = w;
    win->mh = h;
    win->dirty = TRUE;
}

// The window a popup is placed in: the topmost grabbing popup (xdg-shell
// wants nested grabs as a chain: a submenu is the child of its menu), else
// the parent widget's top-level, else the active popup, else the active
// window
static QWlWindow *popup_parent( QWidget *w )
{
    QWlWindow *top = 0;
    QIntDictIterator<QWlWindow> it( wl->windows );
    for ( ; it.current(); ++it ) {
	QWlWindow *c = it.current();
	if ( c->mapped && c->popup && c->grab && c->id != (int)w->winId() &&
	     ( !top || c->map_order > top->map_order ) )
	    top = c;
    }
    if ( top )
	return top;
    QWidget *p = 0;
    if ( w->parentWidget() )
	p = w->parentWidget()->topLevelWidget();
    if ( !p || !p->isVisible() || p == w ) {
	QWidget *ap = qApp->activePopupWidget();
	p = ( ap && ap != w ) ? ap : 0;
    }
    if ( !p ) p = qApp->activeWindow();
    QWlWindow *pw = p ? find_window( p->winId(), FALSE ) : 0;
    if ( pw && pw->mapped ) return pw;
    if ( wl->ptrwin && wl->ptrwin->mapped ) return wl->ptrwin;
    if ( wl->keywin && wl->keywin->mapped ) return wl->keywin;
    return 0;
}

/*****************************************************************************
  Activation (xdg-activation-v1): the first window takes the token of the
  launcher ($XDG_ACTIVATION_TOKEN); later windows (dialogs) and
  QWidget::setActiveWindow() ask for a token with the serial of the last
  input in our focused window, as GTK does.  Without it, GNOME may only
  say that the window "is ready".
 *****************************************************************************/

static xdg_activation_v1 *wl_activation = 0;

// kwin_wayland (kde3-shell-v1): KWin draws the decorations; version 2:
// positions, window types and states (kde3_toplevel_v1)
static kde3_shell_v1 *wl_kde3_shell = 0;
static uint wl_kde3_shell_version = 0;

bool qt_wl_server_decorations()
{
    return wl_kde3_shell != 0;
}

bool qt_wl_compositor_move = FALSE;

// kde3_toplevel_v1.geometry: Qt follows the compositor, outside the listener
class QWlFrameFollow : public QWlOnce
{
public:
    QWlFrameFollow( int i, int x, int y, int l, int t, int r, int b )
	: id( i ), gx( x ), gy( y ), fl( l ), ft( t ), fr( r ), fb( b ) {}
protected:
    void run() {
	QWidget *w = QWidget::find( (WId)id );
	if ( w && w->isTopLevel() )
	    w->setFrameFromCompositor_wl( gx, gy, fl, ft, fr, fb );
    }
private:
    int id, gx, gy, fl, ft, fr, fb;
};

static void k3_geometry( void *data, kde3_toplevel_v1 *, int32_t x, int32_t y, int32_t, int32_t,
			 int32_t l, int32_t t, int32_t r, int32_t b )
{
    QWlWindow *win = (QWlWindow*)data;
    WLDBG( "kde3 geometry %d: %d,%d frame %d %d %d %d", win->id, x, y, l, t, r, b );
    new QWlFrameFollow( win->id, x, y, l, t, r, b );
}
static void k3_states( void *, kde3_toplevel_v1 *, uint32_t ) {}
static void k3_window_id( void *data, kde3_toplevel_v1 *, uint32_t id )
{
    QWlWindow *win = (QWlWindow*)data;
    WLDBG( "kde3 window id %d: %u", win->id, id );
    win->wm_id = id;
}
static const kde3_toplevel_v1_listener k3_listener = { k3_geometry, k3_states, k3_window_id };

// kdelibs (KWin, KWinModule): the id kwin_wayland knows a top-level of
// ours by (kde3_toplevel_v1.window_id), 0 if none
uint qt_wl_window_id( WId wid )
{
    if ( !wl )
	return 0;
    QWlWindow *win = find_window( (int)wid, FALSE );
    return win ? win->wm_id : 0;
}

static void k3_describe( QWlWindow *win, QWidget *w );

// A foreign subsurface under a top-level of ours (wpepart's web view: WebKit's
// frames, no copy through Qt): the top-level's wl_surface, 0 while it is not
// mapped.  *serial changes with every new surface (Qt makes one each time
// the window is shown): a subsurface of the old one is gone with it.
wl_surface *qt_wl_window_surface( WId wid, uint *serial )
{
    QWlWindow *win = ( wl && !WL_INTERNAL ) ? find_window( (int)wid, FALSE ) : 0;
    if ( serial )
	*serial = win && win->surface ? win->surface_serial : 0;
    return win && win->mapped ? win->surface : 0;
}

// A subsurface's new position takes effect with its parent's next commit:
// one now, without a new buffer of ours.
void qt_wl_commit_window( WId wid )
{
    QWlWindow *win = ( wl && !WL_INTERNAL ) ? find_window( (int)wid, FALSE ) : 0;
    if ( win && win->mapped && win->surface && win->configured ) {
	wl_surface_commit( win->surface );
	flush_display();
    }
}

// kdelibs (KWin::setType(), KWin::setState() of a window of ours): the
// type (-1: unchanged) and the states in mask, sent now if it is mapped,
// else when it is
void qt_wl_set_window_hints( WId wid, int type, uint states, uint mask )
{
    if ( !wl )
	return;
    QWlHints *h = wl->hints.find( (int)wid );
    if ( !h ) {
	h = new QWlHints;
	wl->hints.insert( (int)wid, h );
    }
    if ( type >= 0 )
	h->type = type;
    h->states = ( h->states & ~mask ) | ( states & mask );
    h->mask |= mask;
    QWlWindow *win = find_window( (int)wid, FALSE );
    QWidget *w = QWidget::find( wid );
    if ( win && win->k3 && w ) {
	k3_describe( win, w );
	wl_display_flush( wl->display );
    }
}

// kdelibs (KWin::setSystemTrayWindowFor() of a window of ours): a system
// tray icon.  Wayland has no system tray (XEmbed) yet: the window is never
// shown, rather than as a window of its own.
static void unmap_window( QWlWindow *win );

void qt_wl_set_window_tray( WId wid )
{
    if ( !wl )
	return;
    QWlHints *h = wl->hints.find( (int)wid );
    if ( !h ) {
	h = new QWlHints;
	wl->hints.insert( (int)wid, h );
    }
    h->tray = TRUE;
    QWlWindow *win = find_window( (int)wid, FALSE );
    if ( win && win->mapped )
	unmap_window( win );
}

// kdelibs (KWin::setStrut(), KWin::setExtendedStrut() of a window of ours,
// kicker's panels): left, right, top, bottom: width, start, end each
void qt_wl_set_window_strut( WId wid, const int *strut )
{
    if ( !wl )
	return;
    QWlHints *h = wl->hints.find( (int)wid );
    if ( !h ) {
	h = new QWlHints;
	wl->hints.insert( (int)wid, h );
    }
    memcpy( h->strut, strut, sizeof(h->strut) );
    h->has_strut = TRUE;
    QWlWindow *win = find_window( (int)wid, FALSE );
    if ( win && win->k3
	 && wl_proxy_get_version( (wl_proxy*)win->k3 ) >= KDE3_TOPLEVEL_V1_SET_STRUT_SINCE_VERSION ) {
	kde3_toplevel_v1_set_strut( win->k3, strut[0], strut[1], strut[2], strut[3], strut[4], strut[5],
				    strut[6], strut[7], strut[8], strut[9], strut[10], strut[11] );
	wl_display_flush( wl->display );
    }
}

// what X11 says through _NET_WM_WINDOW_TYPE and _NET_WM_STATE
static void k3_describe( QWlWindow *win, QWidget *w )
{
    uint type = KDE3_TOPLEVEL_V1_WINDOW_TYPE_NORMAL;
    if ( w->testWFlags( Qt::WStyle_Splash ) )
	type = KDE3_TOPLEVEL_V1_WINDOW_TYPE_SPLASH;
    else if ( w->testWFlags( Qt::WType_Dialog ) )
	type = KDE3_TOPLEVEL_V1_WINDOW_TYPE_DIALOG;
    else if ( w->testWFlags( Qt::WStyle_Tool ) )
	type = KDE3_TOPLEVEL_V1_WINDOW_TYPE_UTILITY;
    uint states = 0;
    // a popup without a window to be placed in (X11: override-redirect):
    // no taskbar button, no pager
    if ( w->testWFlags( Qt::WType_Popup ) || w->testWFlags( Qt::WX11BypassWM ) )
	states |= KDE3_TOPLEVEL_V1_STATE_SKIP_TASKBAR | KDE3_TOPLEVEL_V1_STATE_SKIP_PAGER;
    if ( w->testWFlags( Qt::WStyle_StaysOnTop ) )
	states |= KDE3_TOPLEVEL_V1_STATE_KEEP_ABOVE;
    if ( w->testWFlags( Qt::WShowModal ) )
	states |= KDE3_TOPLEVEL_V1_STATE_MODAL;
    if ( QWlHints *h = wl->hints.find( win->id ) ) {
	if ( h->type >= 0 )
	    type = h->type;
	states = ( states & ~h->mask ) | ( h->states & h->mask );
    }
    kde3_toplevel_v1_set_window_type( win->k3, type );
    kde3_toplevel_v1_set_states( win->k3, states );
    QWlHints *h = wl->hints.find( win->id );
    if ( h && h->has_strut
	 && wl_proxy_get_version( (wl_proxy*)win->k3 ) >= KDE3_TOPLEVEL_V1_SET_STRUT_SINCE_VERSION )
	kde3_toplevel_v1_set_strut( win->k3, h->strut[0], h->strut[1], h->strut[2], h->strut[3],
				    h->strut[4], h->strut[5], h->strut[6], h->strut[7], h->strut[8],
				    h->strut[9], h->strut[10], h->strut[11] );
    // a position the application chose (or had before it was hidden)
    if ( w->hasUserPosition_wl() ) {
	QRect f = w->frameGeometry();
	WLDBG( "kde3 position %d: %d,%d", win->id, f.x(), f.y() );
	kde3_toplevel_v1_set_position( win->k3, f.x(), f.y() );
    }
}

// QWidget::move() of a mapped top-level (qwidget_wl.cpp)
void qt_wl_toplevel_moved( QWidget *tlw )
{
    if ( !wl || qt_wl_compositor_move )
	return;
    QWlWindow *win = find_window( tlw->winId(), FALSE );
    if ( !win || !win->k3 || !win->mapped )
	return;
    QRect f = tlw->frameGeometry();
    WLDBG( "kde3 move %d: %d,%d", win->id, f.x(), f.y() );
    kde3_toplevel_v1_set_position( win->k3, f.x(), f.y() );
    flush_display();
}

static void token_done( void *data, xdg_activation_token_v1 *t, const char *token )
{
    QWlWindow *win = wl->windows.find( (int)(long)data );
    if ( win && win->surface && win->toplevel ) {
	WLDBG( "activate %d", win->id );
	xdg_activation_v1_activate( wl_activation, token, win->surface );
    }
    xdg_activation_token_v1_destroy( t );
}
static const xdg_activation_token_v1_listener token_listener = { token_done };

static void request_activation( QWlWindow *win )
{
    if ( !wl_activation || !win->toplevel || win == wl->keywin )
	return;
    xdg_activation_token_v1 *t = xdg_activation_v1_get_activation_token( wl_activation );
    xdg_activation_token_v1_add_listener( t, &token_listener, (void*)(long)win->id );
    if ( wl->input_serial )
	xdg_activation_token_v1_set_serial( t, wl->input_serial, wl->seat );
    if ( wl->keywin && wl->keywin->surface )
	xdg_activation_token_v1_set_surface( t, wl->keywin->surface );
    QCString appid = qApp ? QCString( qApp->name() ) : QCString( "qt3" );
    xdg_activation_token_v1_set_app_id( t, appid );
    xdg_activation_token_v1_commit( t );
}

// The limits of the surface: those of the widget plus the frame (X11:
// WM_NORMAL_HINTS); xdg state, applied with the next commit
static void set_size_limits( QWlWindow *win, QWidget *w )
{
    // xdg_toplevel: a protocol error for negative sizes or a maximum below
    // the minimum, which X11 accepts in WM_NORMAL_HINTS and Qt has for a
    // moment in setFixedSize() (minimum set first) or while the surface
    // does not have the widget's new size yet
    int fw = QMAX( win->rect.width() - w->width(), 0 );
    int fh = QMAX( win->rect.height() - w->height(), 0 );
    QSize mn = w->minimumSize(), mx = w->maximumSize();
    int minw = QMAX( mn.width(), 1 ) + fw, minh = QMAX( mn.height(), 1 ) + fh;
    xdg_toplevel_set_min_size( win->toplevel, minw, minh );
    xdg_toplevel_set_max_size( win->toplevel,
	mx.width() < QWIDGETSIZE_MAX ? QMAX( mx.width() + fw, minw ) : 0,
	mx.height() < QWIDGETSIZE_MAX ? QMAX( mx.height() + fh, minh ) : 0 );
}

// QWidget::setMinimumSize/setMaximumSize of a mapped top-level
void qt_wl_update_size_limits( QWidget *tlw )
{
    QWlWindow *win = wl ? find_window( tlw->winId(), FALSE ) : 0;
    if ( win && win->toplevel ) {
	set_size_limits( win, tlw );
	win->dirty = TRUE;	// a commit carries the new state
    }
}

// Placed in another window, without a frame (xdg_popup): a popup menu, a
// frameless tool window, and in a client what X11 shows override-redirect
// (WX11BypassWM: tool tips, kicker's KickerTip, which have no other flag;
// the compositor's own such windows, KWin's TabBox, are its top-levels)
static bool is_popup( QWidget *w )
{
    return w && ( w->testWFlags( Qt::WType_Popup ) || ( !WL_INTERNAL && w->testWFlags( Qt::WX11BypassWM ) ) ||
		  ( w->testWFlags( Qt::WStyle_Tool ) &&
		    !w->testWFlags( Qt::WStyle_NormalBorder ) &&
		    !w->testWFlags( Qt::WStyle_DialogBorder ) ) );
}

static void map_window( QWlWindow *win, QWidget *w )
{
    if ( WL_INTERNAL ) {
	bool popup = is_popup( w );
	QWlWindow *parent = popup ? popup_parent( w ) : 0;
	if ( !parent && w && w->parentWidget() )
	    parent = find_window( w->parentWidget()->topLevelWidget()->winId(), FALSE );
	win->popup = popup;
	win->parent = popup ? parent : 0;
	win->grab = w && w->testWFlags( Qt::WType_Popup );
	static uint internal_map_counter = 0;
	win->map_order = ++internal_map_counter;
	win->mapped = win->configured = win->dirty = TRUE;
	WLDBG( "internal map %d%s at %d,%d %dx%d", win->id, popup ? " popup" : "",
	       win->rect.x(), win->rect.y(), win->mw, win->mh );
	HOST->map( HOST->data, win->id, parent ? parent->id : 0, popup, win->grab,
		   win->rect.x(), win->rect.y(), win->mw, win->mh );
	return;
    }
    if ( QWlHints *h = wl->hints.find( win->id ) ) {
	if ( h->tray ) {
	    WLDBG( "tray icon %d: not shown (no system tray)", win->id );
	    return;
	}
    }
    win->surface = wl_compositor_create_surface( wl->compositor );
    wl_surface_set_user_data( win->surface, win );
    static uint surface_serials = 0;
    win->surface_serial = ++surface_serials;
    win->xsurface = xdg_wm_base_get_xdg_surface( wl->wmbase, win->surface );
    xdg_surface_add_listener( win->xsurface, &xsurface_listener, win );
    bool popup = is_popup( w );
    QWlWindow *parent = popup ? popup_parent( w ) : 0;
    if ( popup && parent ) {
	win->popup = TRUE;
	win->parent = parent;
	xdg_positioner *pos = xdg_wm_base_create_positioner( wl->wmbase );
	xdg_positioner_set_size( pos, win->mw, win->mh );
	QPoint rel = win->rect.topLeft() - parent->rect.topLeft();
	xdg_positioner_set_anchor_rect( pos, rel.x(), rel.y(), 1, 1 );
	xdg_positioner_set_anchor( pos, XDG_POSITIONER_ANCHOR_TOP_LEFT );
	xdg_positioner_set_gravity( pos, XDG_POSITIONER_GRAVITY_BOTTOM_RIGHT );
	xdg_positioner_set_constraint_adjustment( pos,
	    XDG_POSITIONER_CONSTRAINT_ADJUSTMENT_SLIDE_X |
	    XDG_POSITIONER_CONSTRAINT_ADJUSTMENT_SLIDE_Y );
	win->xpopup = xdg_surface_get_popup( win->xsurface, parent->xsurface, pos );
	xdg_positioner_destroy( pos );
	xdg_popup_add_listener( win->xpopup, &popup_listener, win );
	if ( w->testWFlags( Qt::WType_Popup ) && wl->grab_serial ) {
	    xdg_popup_grab( win->xpopup, wl->seat, wl->grab_serial );
	    win->grab = TRUE;
	}
	WLDBG( "map popup %d at %d,%d rel %d,%d in %d", win->id, win->rect.x(),
	       win->rect.y(), rel.x(), rel.y(), parent->id );
    } else {
	win->toplevel = xdg_surface_get_toplevel( win->xsurface );
	xdg_toplevel_add_listener( win->toplevel, &toplevel_listener, win );
	xdg_toplevel_set_title( win->toplevel, win->title.utf8() );
	QCString appid = qApp ? QCString( qApp->name() ) : QCString( "qt3" );
	xdg_toplevel_set_app_id( win->toplevel, appid );
	// the parent: the widget's, else for a modal dialog the visible main
	// widget (QDialog::show()'s transient-for hint on X11)
	QWidget *pwid = 0;
	if ( w && w->parentWidget() )
	    pwid = w->parentWidget()->topLevelWidget();
	else if ( w && w->testWFlags( Qt::WShowModal ) && qApp && qApp->mainWidget()
		  && qApp->mainWidget() != w && qApp->mainWidget()->isVisible()
		  && !qApp->mainWidget()->isMinimized() )
	    pwid = qApp->mainWidget();
	if ( pwid ) {
	    QWlWindow *pw = find_window( pwid->winId(), FALSE );
	    if ( pw && pw->toplevel )
		xdg_toplevel_set_parent( win->toplevel, pw->toplevel );
	}
	if ( w )
	    set_size_limits( win, w );
	if ( wl_kde3_shell && wl_kde3_shell_version >= 2 && w ) {
	    win->k3 = kde3_shell_v1_get_toplevel( wl_kde3_shell, win->toplevel );
	    kde3_toplevel_v1_add_listener( win->k3, &k3_listener, win );
	    k3_describe( win, w );
	}
	if ( wl->decomgr ) {
	    // we draw the frame (QWSManager): ask for client side; KWin
	    // (kde3-shell) draws its own decorations: server side, except for
	    // a window without a frame (X11: _MOTIF_WM_HINTS without
	    // decorations, which KWin honours), a popup among them
	    bool frameless = w && ( w->testWFlags( Qt::WType_Popup ) || w->testWFlags( Qt::WX11BypassWM ) ||
				    ( w->testWFlags( Qt::WStyle_Customize ) &&
				      !w->testWFlags( Qt::WStyle_NormalBorder ) &&
				      !w->testWFlags( Qt::WStyle_DialogBorder ) ) );
	    win->deco = zxdg_decoration_manager_v1_get_toplevel_decoration( wl->decomgr, win->toplevel );
	    zxdg_toplevel_decoration_v1_set_mode( win->deco, wl_kde3_shell && !frameless
		? ZXDG_TOPLEVEL_DECORATION_V1_MODE_SERVER_SIDE : ZXDG_TOPLEVEL_DECORATION_V1_MODE_CLIENT_SIDE );
	}
	WLDBG( "map toplevel %d %dx%d", win->id, win->mw, win->mh );
    }
    wl_surface_commit( win->surface );     // no buffer: asks for the first configure
    if ( win->toplevel && wl_activation ) {
	const char *token = getenv( "XDG_ACTIVATION_TOKEN" );
	if ( token && *token ) {
	    WLDBG( "activate %d with the launcher's token", win->id );
	    xdg_activation_v1_activate( wl_activation, token, win->surface );
	    unsetenv( "XDG_ACTIVATION_TOKEN" );     // once, not for our children
	} else if ( wl->keywin ) {
	    request_activation( win );
	}
    }
    static uint map_counter = 0;
    win->map_order = ++map_counter;
    win->mapped = TRUE;
    win->configured = FALSE;
    flush_display();
}

static void unmap_window( QWlWindow *win )
{
    if ( !win->mapped )
	return;
    // popups opened from this one go first (xdg-shell requires it)
    QIntDictIterator<QWlWindow> it( wl->windows );
    for ( ; it.current(); ++it )
	if ( it.current()->parent == win && it.current()->mapped )
	    unmap_window( it.current() );
    if ( wl->ptrwin == win ) wl->ptrwin = 0;
    if ( wl->dndwin == win ) wl->dndwin = 0;
    if ( wl->keywin == win ) wl->keywin = 0;
    if ( WL_INTERNAL ) {
	HOST->unmap( HOST->data, win->id );
	win->mapped = win->configured = win->frame_pending = win->need_ack = FALSE;
	win->popup = win->grab = FALSE;
	win->parent = 0;
	return;
    }
    if ( win->frame_cb ) { wl_callback_destroy( win->frame_cb ); win->frame_cb = 0; }
    if ( win->deco ) { zxdg_toplevel_decoration_v1_destroy( win->deco ); win->deco = 0; }
    if ( win->k3 ) { kde3_toplevel_v1_destroy( win->k3 ); win->k3 = 0; }
    win->wm_id = 0;              // a new toplevel gets a new id
    if ( win->xpopup ) { xdg_popup_destroy( win->xpopup ); win->xpopup = 0; }
    if ( win->toplevel ) { xdg_toplevel_destroy( win->toplevel ); win->toplevel = 0; }
    if ( win->xsurface ) { xdg_surface_destroy( win->xsurface ); win->xsurface = 0; }
    if ( win->surface ) { wl_surface_destroy( win->surface ); win->surface = 0; }
    for ( int i = 0; i < 3; i++ )
	destroy_buffer( win->bufs[i] );
    win->mapped = win->configured = win->frame_pending = win->need_ack = FALSE;
    win->popup = win->grab = FALSE;
    win->parent = 0;
    win->cfg_w = win->cfg_h = 0;
    win->cfg_pending = FALSE;
    flush_display();
}

static void send_region( int id, const QRegion &exposed )
{
    // the array outlives the event: QRegion::rects() of X11 is a copy
    QMemArray<QRect> rects = exposed.rects();
    QWSRegionModifiedEvent event;
    event.simpleData.window = id;
    event.simpleData.nrectangles = rects.count();
    event.simpleData.is_ack = TRUE;
    event.setData( (char *)rects.data(), rects.count() * sizeof(QRect), FALSE );
    qt_client_enqueue( &event );
}

void QWSServer::request_region( int wid, QRegion region )
{
    QWlWindow *win = find_window( wid, TRUE );
    QWSRegionManager *rm = qt_fbdpy->regionManager();
    int idx = rm->find( wid );
    QWidget *w = QWidget::find( (WId)wid );
    if ( region.isEmpty() ) {
	WLDBG( "hide %d", wid );
	unmap_window( win );
	rm->set( idx, QRegion() );
	rm->commit();
	return;  // QWS sends no ack for an empty region
    }
    QRect br = region.boundingRect();
    bool moved = br.topLeft() != win->rect.topLeft();
    WLDBG( "region %d: %d,%d %dx%d", wid, br.x(), br.y(), br.width(), br.height() );
    resize_backing( win, br );
    win->rect = br;
    rm->set( idx, region );
    rm->commit();
    if ( !win->mapped ) {
	map_window( win, w );
    } else if ( WL_INTERNAL ) {
	HOST->geometry( HOST->data, win->id, br.x(), br.y(), br.width(), br.height() );
    } else if ( win->popup && moved && win->xpopup ) {
	// a popup moved by Qt (e.g. a combo list placed again): take it down
	// and up again (xdg_popup.reposition needs xdg_wm_base v3)
	unmap_window( win );
	map_window( win, w );
    }
    send_region( wid, region );
}

void QWSServer::move_region( const QWSRegionMoveCommand *cmd )
{
    QWlWindow *win = find_window( cmd->simpleData.windowid, FALSE );
    QWSRegionManager *rm = qt_fbdpy->regionManager();
    int idx = rm->find( cmd->simpleData.windowid );
    if ( !win || idx < 0 ) {
	send_region( cmd->simpleData.windowid, QRegion() );
	return;
    }
    QRegion r = rm->region( idx );
    r.translate( cmd->simpleData.dx, cmd->simpleData.dy );
    win->rect.moveBy( cmd->simpleData.dx, cmd->simpleData.dy );
    rm->set( idx, r );
    rm->commit();
    if ( WL_INTERNAL && win->mapped )
	HOST->geometry( HOST->data, win->id, win->rect.x(), win->rect.y(), win->mw, win->mh );
    if ( !WL_INTERNAL && win->popup && win->mapped && !wl_internal_move ) {
	// a popup really moves: map it again at the new place
	QWidget *w = QWidget::find( (WId)win->id );
	unmap_window( win );
	map_window( win, w );
	win->dirty = TRUE;
    }
    // The content does not change with a move in the virtual screen
    send_region( cmd->simpleData.windowid, QRegion() );
}

void QWSServer::destroy_region( const QWSRegionDestroyCommand *cmd )
{
    int id = cmd->simpleData.windowid;
    wl->hints.remove( id );
    QWlWindow *win = find_window( id, FALSE );
    if ( !win )
	return;
    unmap_window( win );
    QWSRegionManager *rm = qt_fbdpy->regionManager();
    int idx = rm->find( id );
    if ( idx >= 0 ) {
	rm->remove( idx );
	rm->commit();
    }
    free( win->mem );
    wl->windows.remove( id );
    for ( QWSInternalWindowInfo *i = wl->infos.first(); i; i = wl->infos.next() )
	if ( i->winid == id ) { wl->infos.remove(); break; }
    delete win;
    wl->props.removeProperties( id );
}

void QWSServer::request_focus( const QWSRequestFocusCommand *cmd )
{
    // Wayland gives the focus, a client can only ask for it (xdg-activation);
    // the focus events come from wl_keyboard.
    QWlWindow *win = find_window( cmd->simpleData.windowid, FALSE );
    if ( cmd->simpleData.flag && win && win->mapped && win->configured )
	request_activation( win );
}

void QWSServer::set_altitude( const QWSChangeAltitudeCommand *cmd )
{
    // stacking belongs to the compositor; ack so that the client goes on
    send_region( cmd->simpleData.windowid, QRegion() );
}

void QWSServer::set_identity( const QWSIdentifyCommand * ) {}

void QWSServer::name_region( const QWSRegionNameCommand *cmd )
{
    QWlWindow *win = find_window( cmd->simpleData.windowid, TRUE );
    win->title = cmd->caption;
    for ( QWSInternalWindowInfo *i = wl->infos.first(); i; i = wl->infos.next() )
	if ( i->winid == win->id ) i->name = cmd->name;
    if ( win->toplevel )
	xdg_toplevel_set_title( win->toplevel, win->title.utf8() );
}

QPtrList<QWSInternalWindowInfo> *QWSServer::windowList()
{
    return wl ? &wl->infos : 0;
}

void QWSServer::setMaxWindowRect( const QRect & ) {}

/*****************************************************************************
  Painting
 *****************************************************************************/

QGfx *qt_wl_widget_gfx( const QWidget *tlw, QPoint *origin, QSize *size )
{
    if ( !wl )
	return 0;
    QWlWindow *win = find_window( tlw->winId(), FALSE );
    if ( !win || !win->mem )
	return 0;
    *origin = win->rect.topLeft();
    *size = QSize( win->mw, win->mh );
    win->dirty = TRUE;
    return qt_screen->createGfx( win->mem, win->mw, win->mh, 32, win->mw * 4 );
}

QRect qt_wl_backing_rect( const QWidget *tlw )
{
    QWlWindow *win = wl ? find_window( tlw->winId(), FALSE ) : 0;
    if ( !win || !win->mem )
	return QRect();
    return QRect( win->rect.topLeft(), QSize( win->mw, win->mh ) );
}

static void commit_window( QWlWindow *win )
{
    if ( WL_INTERNAL ) {
	HOST->update( HOST->data, win->id, win->mem, win->mw, win->mh, win->mw * 4 );
	win->dirty = FALSE;
	return;
    }
    QWlBuffer *b = free_buffer( win );
    if ( !b )
	return;
    memcpy( b->data, win->mem, (size_t)win->mw * win->mh * 4 );
    if ( win->need_ack ) {
	xdg_surface_ack_configure( win->xsurface, win->cfg_serial );
	win->need_ack = FALSE;
    }
    xdg_surface_set_window_geometry( win->xsurface, 0, 0, win->mw, win->mh );
    wl_surface_attach( win->surface, b->buffer, 0, 0 );
    wl_surface_damage_buffer( win->surface, 0, 0, win->mw, win->mh );
    win->frame_cb = wl_surface_frame( win->surface );
    wl_callback_add_listener( win->frame_cb, &frame_listener, win );
    win->frame_pending = TRUE;
    wl_surface_commit( win->surface );
    b->busy = TRUE;
    win->dirty = FALSE;
}

// The size of the frame QWSManager draws around a top-level, for its
// current state (the decoration asks qt_wl_is_maximized)
static void frame_size( QWlWindow *win, QWidget *w, int &fw, int &fh )
{
    fw = fh = 0;
    if ( win->rect.size() == w->size() )
	return;                 // no frame (popup, WStyle_Customize...)
#ifndef QT_NO_QWS_MANAGER
    QRect g = w->geometry();
    QRect b = ( qt_wl_decoration().region( w, g ) + QRegion( g ) ).boundingRect();
    fw = b.width() - g.width();
    fh = b.height() - g.height();
#endif
}

// Apply the sizes the compositor asked for (outside any Wayland callback)
static void apply_configures()
{
    QIntDictIterator<QWlWindow> it( wl->windows );
    for ( ; it.current(); ++it ) {
	QWlWindow *win = it.current();
	if ( !win->cfg_pending || !win->toplevel )
	    continue;
	win->cfg_pending = FALSE;
	QWidget *w = QWidget::find( (WId)win->id );
	if ( !w )
	    continue;
	// surface = widget + frame (QWSManager decoration); the frame of the
	// new state (maximized: no border)
	int fw = 0, fh = 0;
	frame_size( win, w, fw, fh );
	int nw = QMAX( win->cfg_w - fw, 1 ), nh = QMAX( win->cfg_h - fh, 1 );
	WLDBG( "apply configure %d: widget %dx%d", win->id, nw, nh );
	w->resize( nw, nh );
    }
}

// Debug aid: kill -USR1 <pid> saves every mapped surface as a PNG into
// $QT_WAYLAND_DUMP (there is no screenshot API in a headless compositor)
static volatile sig_atomic_t dump_requested = 0;
static void dump_signal( int ) { dump_requested = 1; }

class QWlDumpTimer : public QObject
{
public:
    QWlDumpTimer() { startTimer( 200 ); }
protected:
    void timerEvent( QTimerEvent * ) {}   // only wakes the loop: qt_wl_flush dumps
};

static void dump_windows()
{
    static int serial = 0;
    const char *dir = getenv( "QT_WAYLAND_DUMP" );
    if ( !dir )
	return;
    serial++;
    QIntDictIterator<QWlWindow> it( wl->windows );
    for ( ; it.current(); ++it ) {
	QWlWindow *win = it.current();
	if ( !win->mapped || !win->mem )
	    continue;
	QImage img( win->mw, win->mh, 32 );
	for ( int y = 0; y < win->mh; y++ )
	    memcpy( img.scanLine( y ), win->mem + y*win->mw*4, win->mw*4 );
	QString fn = QString( "%1/dump%2-win%3%4-at%5,%6.png" ).arg( dir ).arg( serial )
		     .arg( win->id ).arg( win->popup ? "-popup" : "" )
		     .arg( win->rect.x() ).arg( win->rect.y() );
	img.save( fn, "PNG" );
	qDebug( "Qt/Wayland: saved %s", fn.latin1() );
    }
}

void qt_wl_flush()
{
    if ( !wl )
	return;
    // events already read from the socket (by a roundtrip) wait in the
    // queue: the socket notifier would not see them
    if ( wl->display && wl_display_dispatch_pending( wl->display ) > 0 )
	apply_configures();
    if ( dump_requested ) {
	dump_requested = 0;
	dump_windows();
    }
    QIntDictIterator<QWlWindow> it( wl->windows );
    for ( ; it.current(); ++it ) {
	QWlWindow *win = it.current();
	if ( win->mapped && win->configured && win->dirty && !win->frame_pending &&
	     !win->cfg_pending && win->mem )
	    commit_window( win );
    }
    flush_display();
}

// QApplication::syncX() on Wayland: what was painted goes out and the
// compositor has seen it (a roundtrip)
void qt_wl_sync()
{
    if ( !wl )
	return;
    qt_wl_flush();
    if ( wl->display )
	wl_display_roundtrip( wl->display );
}

/*****************************************************************************
  Frame actions (QWSManager)
 *****************************************************************************/

void qt_wl_begin_move( QWidget *tlw )
{
    QWlWindow *win = find_window( tlw->winId(), FALSE );
    if ( win && win->toplevel ) {
	xdg_toplevel_move( win->toplevel, wl->seat, wl->ptr_serial );
	wl->grabwin = win;
    }
    wl->buttons = 0;  // the compositor takes the pointer: no release for us
}

void qt_wl_begin_resize( QWidget *tlw, int r )
{
    QWlWindow *win = find_window( tlw->winId(), FALSE );
    if ( !win || !win->toplevel )
	return;
    uint e = XDG_TOPLEVEL_RESIZE_EDGE_NONE;
    switch ( r ) {
    case QWSDecoration::Top: e = XDG_TOPLEVEL_RESIZE_EDGE_TOP; break;
    case QWSDecoration::Bottom: e = XDG_TOPLEVEL_RESIZE_EDGE_BOTTOM; break;
    case QWSDecoration::Left: e = XDG_TOPLEVEL_RESIZE_EDGE_LEFT; break;
    case QWSDecoration::Right: e = XDG_TOPLEVEL_RESIZE_EDGE_RIGHT; break;
    case QWSDecoration::TopLeft: e = XDG_TOPLEVEL_RESIZE_EDGE_TOP_LEFT; break;
    case QWSDecoration::TopRight: e = XDG_TOPLEVEL_RESIZE_EDGE_TOP_RIGHT; break;
    case QWSDecoration::BottomLeft: e = XDG_TOPLEVEL_RESIZE_EDGE_BOTTOM_LEFT; break;
    case QWSDecoration::BottomRight: e = XDG_TOPLEVEL_RESIZE_EDGE_BOTTOM_RIGHT; break;
    }
    xdg_toplevel_resize( win->toplevel, wl->seat, wl->ptr_serial, e );
    wl->grabwin = win;
    wl->buttons = 0;
}

void qt_wl_minimize( QWidget *tlw )
{
    QWlWindow *win = find_window( tlw->winId(), FALSE );
    if ( win && win->toplevel )
	xdg_toplevel_set_minimized( win->toplevel );
}

void qt_wl_toggle_maximize( QWidget *tlw )
{
    QWlWindow *win = find_window( tlw->winId(), FALSE );
    if ( !win || !win->toplevel )
	return;
    if ( win->maximized )
	xdg_toplevel_unset_maximized( win->toplevel );
    else
	xdg_toplevel_set_maximized( win->toplevel );
}

bool qt_wl_is_maximized( const QWidget *tlw )
{
    QWlWindow *win = wl ? find_window( tlw->winId(), FALSE ) : 0;
    return win && win->maximized;
}

/*****************************************************************************
  Cursors (cursor-shape-v1; the compositor draws them)
 *****************************************************************************/

static uint shape_for( int qtshape )
{
    switch ( qtshape ) {
    case Qt::CrossCursor: return WP_CURSOR_SHAPE_DEVICE_V1_SHAPE_CROSSHAIR;
    case Qt::WaitCursor: return WP_CURSOR_SHAPE_DEVICE_V1_SHAPE_WAIT;
    case Qt::IbeamCursor: return WP_CURSOR_SHAPE_DEVICE_V1_SHAPE_TEXT;
    case Qt::SizeVerCursor: return WP_CURSOR_SHAPE_DEVICE_V1_SHAPE_NS_RESIZE;
    case Qt::SizeHorCursor: return WP_CURSOR_SHAPE_DEVICE_V1_SHAPE_EW_RESIZE;
    case Qt::SizeBDiagCursor: return WP_CURSOR_SHAPE_DEVICE_V1_SHAPE_NESW_RESIZE;
    case Qt::SizeFDiagCursor: return WP_CURSOR_SHAPE_DEVICE_V1_SHAPE_NWSE_RESIZE;
    case Qt::SizeAllCursor: return WP_CURSOR_SHAPE_DEVICE_V1_SHAPE_MOVE;
    case Qt::SplitVCursor: return WP_CURSOR_SHAPE_DEVICE_V1_SHAPE_ROW_RESIZE;
    case Qt::SplitHCursor: return WP_CURSOR_SHAPE_DEVICE_V1_SHAPE_COL_RESIZE;
    case Qt::PointingHandCursor: return WP_CURSOR_SHAPE_DEVICE_V1_SHAPE_POINTER;
    case Qt::ForbiddenCursor: return WP_CURSOR_SHAPE_DEVICE_V1_SHAPE_NOT_ALLOWED;
    case Qt::WhatsThisCursor: return WP_CURSOR_SHAPE_DEVICE_V1_SHAPE_HELP;
    case Qt::BusyCursor: return WP_CURSOR_SHAPE_DEVICE_V1_SHAPE_PROGRESS;
    case Qt::BlankCursor: return 0;
    default: return WP_CURSOR_SHAPE_DEVICE_V1_SHAPE_DEFAULT;
    }
}

// Cursor names of the freedesktop cursor spec (the cursor-shape-v1 names),
// with the old X11 names for older themes
static const char * const *cursor_names( uint shape )
{
    static const char * const dflt[] = { "default", "left_ptr", 0 };
    static const char * const text[] = { "text", "xterm", 0 };
    static const char * const pointer[] = { "pointer", "hand2", "hand1", 0 };
    static const char * const wait[] = { "wait", "watch", 0 };
    static const char * const progress[] = { "progress", "left_ptr_watch", "watch", 0 };
    static const char * const cross[] = { "crosshair", "cross", 0 };
    static const char * const ns[] = { "ns-resize", "sb_v_double_arrow", "v_double_arrow", 0 };
    static const char * const ew[] = { "ew-resize", "sb_h_double_arrow", "h_double_arrow", 0 };
    static const char * const nesw[] = { "nesw-resize", "fd_double_arrow", "bottom_left_corner", 0 };
    static const char * const nwse[] = { "nwse-resize", "bd_double_arrow", "bottom_right_corner", 0 };
    static const char * const move[] = { "move", "fleur", 0 };
    static const char * const row[] = { "row-resize", "sb_v_double_arrow", 0 };
    static const char * const col[] = { "col-resize", "sb_h_double_arrow", 0 };
    static const char * const no[] = { "not-allowed", "crossed_circle", 0 };
    static const char * const help[] = { "help", "question_arrow", 0 };
    switch ( shape ) {
    case WP_CURSOR_SHAPE_DEVICE_V1_SHAPE_TEXT: return text;
    case WP_CURSOR_SHAPE_DEVICE_V1_SHAPE_POINTER: return pointer;
    case WP_CURSOR_SHAPE_DEVICE_V1_SHAPE_WAIT: return wait;
    case WP_CURSOR_SHAPE_DEVICE_V1_SHAPE_PROGRESS: return progress;
    case WP_CURSOR_SHAPE_DEVICE_V1_SHAPE_CROSSHAIR: return cross;
    case WP_CURSOR_SHAPE_DEVICE_V1_SHAPE_NS_RESIZE: return ns;
    case WP_CURSOR_SHAPE_DEVICE_V1_SHAPE_EW_RESIZE: return ew;
    case WP_CURSOR_SHAPE_DEVICE_V1_SHAPE_NESW_RESIZE: return nesw;
    case WP_CURSOR_SHAPE_DEVICE_V1_SHAPE_NWSE_RESIZE: return nwse;
    case WP_CURSOR_SHAPE_DEVICE_V1_SHAPE_MOVE: return move;
    case WP_CURSOR_SHAPE_DEVICE_V1_SHAPE_ROW_RESIZE: return row;
    case WP_CURSOR_SHAPE_DEVICE_V1_SHAPE_COL_RESIZE: return col;
    case WP_CURSOR_SHAPE_DEVICE_V1_SHAPE_NOT_ALLOWED: return no;
    case WP_CURSOR_SHAPE_DEVICE_V1_SHAPE_HELP: return help;
    default: return dflt;
    }
}

// Bitmap cursors (QCursor( bitmap, mask )): ARGB images the client
// defined (QWSDisplay::defineCursor), by id
struct QWlCursorImage {
    QWlBuffer buf;
    int hx, hy;
    ~QWlCursorImage() { destroy_buffer( buf ); }
};
static QIntDict<QWlCursorImage> *cursor_images = 0;

static void define_cursor( int id, int w, int h, int hx, int hy, const uchar *argb, int len )
{
    if ( w <= 0 || h <= 0 || len < w * h * 4 || !wl->shm || WL_INTERNAL )
	return;
    if ( !cursor_images ) {
	cursor_images = new QIntDict<QWlCursorImage>;
	cursor_images->setAutoDelete( TRUE );
    }
    QWlCursorImage *img = new QWlCursorImage;
    memset( &img->buf, 0, sizeof(img->buf) );
    if ( !create_buffer( img->buf, w, h, WL_SHM_FORMAT_ARGB8888 ) ) {
	delete img;
	return;
    }
    memcpy( img->buf.data, argb, w * h * 4 );
    img->hx = hx;
    img->hy = hy;
    cursor_images->replace( id, img );
}

static void set_custom( int id )
{
    if ( WL_INTERNAL ) {
	// bitmap cursors are not handed over (yet): the default arrow
	HOST->cursor( HOST->data, "default" );
	return;
    }
    QWlCursorImage *img = cursor_images ? cursor_images->find( id ) : 0;
    wl->custom = img ? id : 0;
    if ( !img || !wl->pointer || !wl->enter_serial )
	return;
    if ( !wl->csurface )
	wl->csurface = wl_compositor_create_surface( wl->compositor );
    wl_pointer_set_cursor( wl->pointer, wl->enter_serial, wl->csurface, img->hx, img->hy );
    wl_surface_set_buffer_scale( wl->csurface, 1 );
    wl_surface_attach( wl->csurface, img->buf.buffer, 0, 0 );
    wl_surface_damage_buffer( wl->csurface, 0, 0, img->buf.w, img->buf.h );
    wl_surface_commit( wl->csurface );
}

static void set_shape( uint shape )
{
    wl->shape = shape;
    wl->custom = 0;
    if ( WL_INTERNAL ) {
	HOST->cursor( HOST->data, shape ? cursor_names( shape )[0] : 0 );
	return;
    }
    if ( !wl->pointer || !wl->enter_serial )
	return;
    if ( !shape ) {
	wl_pointer_set_cursor( wl->pointer, wl->enter_serial, 0, 0, 0 );   // hidden
	return;
    }
    if ( wl->shapedev ) {
	wp_cursor_shape_device_v1_set_shape( wl->shapedev, wl->enter_serial, shape );
	return;
    }
    // no cursor-shape-v1: an image of the cursor theme ($XCURSOR_THEME,
    // $XCURSOR_SIZE) on a surface of our own
    if ( !wl->ctheme ) {
	const char *size = getenv( "XCURSOR_SIZE" );
	int sz = size && atoi( size ) > 0 ? atoi( size ) : 24;
	wl->ctheme = wl_cursor_theme_load( getenv( "XCURSOR_THEME" ), sz * wl->out_scale, wl->shm );
	if ( !wl->ctheme )
	    return;
	wl->csurface = wl_compositor_create_surface( wl->compositor );
    }
    wl_cursor *c = 0;
    for ( const char * const *n = cursor_names( shape ); *n && !c; n++ )
	c = wl_cursor_theme_get_cursor( wl->ctheme, *n );
    if ( !c || !c->image_count )
	return;
    wl_cursor_image *img = c->images[0];
    wl_buffer *buf = wl_cursor_image_get_buffer( img );
    if ( !buf )
	return;
    int sc = wl->out_scale > 0 ? wl->out_scale : 1;
    wl_pointer_set_cursor( wl->pointer, wl->enter_serial, wl->csurface,
			   img->hotspot_x / sc, img->hotspot_y / sc );
    wl_surface_set_buffer_scale( wl->csurface, sc );
    wl_surface_attach( wl->csurface, buf, 0, 0 );
    wl_surface_damage_buffer( wl->csurface, 0, 0, img->width, img->height );
    wl_surface_commit( wl->csurface );
}

/*****************************************************************************
  Pointer
 *****************************************************************************/

static void send_mouse( QWlWindow *win )
{
    if ( !win )
	return;
    QWSMouseEvent event;
    event.simpleData.window = win->id;
    event.simpleData.x_root = win->rect.x() + (int)wl->px;
    event.simpleData.y_root = win->rect.y() + (int)wl->py;
    event.simpleData.state = wl->buttons | wl->mods;
    event.simpleData.time = qt_wl_time();
    QWSServer::mousePosition = QPoint( event.simpleData.x_root, event.simpleData.y_root );
    qt_client_enqueue( &event );
}

static void end_grab_op();

static void enter_window( QWlWindow *win, double x, double y )
{
    if ( wl->grabwin )
	end_grab_op();
    wl->ptrwin = win;
    wl->px = x;
    wl->py = y;
    WLDBG( "enter %d at %.1f,%.1f", wl->ptrwin ? wl->ptrwin->id : 0, wl->px, wl->py );
    if ( wl->custom )
	set_custom( wl->custom );
    else
	set_shape( wl->shape );
    send_mouse( wl->ptrwin );
}

static void pointer_enter( void *, wl_pointer *, uint32_t serial, wl_surface *s,
			   wl_fixed_t x, wl_fixed_t y )
{
    wl->enter_serial = serial;
    if ( wl->grabwin )
	end_grab_op();
    wl->ptrwin = s ? (QWlWindow*)wl_surface_get_user_data( s ) : 0;
    wl->px = wl_fixed_to_double( x );
    wl->py = wl_fixed_to_double( y );
    WLDBG( "enter %d at %.1f,%.1f", wl->ptrwin ? wl->ptrwin->id : 0, wl->px, wl->py );
    if ( wl->custom )
	set_custom( wl->custom );
    else
	set_shape( wl->shape );
    send_mouse( wl->ptrwin );
}
static void pointer_motion( void *, wl_pointer *, uint32_t, wl_fixed_t x, wl_fixed_t y )
{
    if ( wl->grabwin )
	end_grab_op();
    wl->px = wl_fixed_to_double( x );
    wl->py = wl_fixed_to_double( y );
    send_mouse( wl->ptrwin );
}
static void pointer_button( void *, wl_pointer *, uint32_t serial, uint32_t,
			    uint32_t button, uint32_t state )
{
    int b = button == BTN_LEFT ? Qt::LeftButton :
	    button == BTN_RIGHT ? Qt::RightButton :
	    button == BTN_MIDDLE ? Qt::MidButton : 0;
    if ( !b )
	return;
    if ( wl->grabwin )
	end_grab_op();
    wl->ptr_serial = wl->input_serial = serial;
    if ( state == WL_POINTER_BUTTON_STATE_PRESSED ) {
	// popup grabs need the serial of the press (mutter: the implicit
	// grab's serial), not of a later enter or release
	wl->grab_serial = wl->press_serial = serial;
	wl->buttons |= b;
    } else {
	wl->buttons &= ~b;
    }
    send_mouse( wl->ptrwin );
}

// Run a function outside the Wayland listeners, from the event loop
class QWlDeferred : public QWlOnce
{
public:
    QWlDeferred( void (*f)() ) : fn( f ) {}
protected:
    void run() { fn(); }
private:
    void (*fn)();
};

extern void qt_wl_pointer_left();       // qapplication_qws.cpp: Leave to the widget

static void pointer_leave( void *, wl_pointer *, uint32_t, wl_surface *s )
{
    QWlWindow *win = s ? (QWlWindow*)wl_surface_get_user_data( s ) : 0;
    WLDBG( "leave %d", win ? win->id : 0 );
    if ( win && win == wl->ptrwin ) {
	wl->ptrwin = 0;
	if ( !wl->buttons )
	    new QWlDeferred( qt_wl_pointer_left );
    }
}

extern bool qt_wl_wheel( QWidget *, const QPoint &, int, int, int );   // qapplication_qws.cpp

// QWS has no wheel event: a QWheelEvent goes to the widget under the
// pointer directly (outside the listener), as on X11
class QWlWheel : public QWlOnce
{
public:
    QWlWheel( int i, const QPoint &g, int d, int s, Qt::Orientation o )
	: id( i ), gp( g ), delta( d ), state( s ), orient( o ) {}
    int id; QPoint gp; int delta, state; Qt::Orientation orient;
protected:
    void run() {
	QWidget *tlw = QWidget::find( (WId)id );
	QWidget *modal = QApplication::activeModalWidget();
	QWidget *popup = QApplication::activePopupWidget();
	if ( tlw && popup && tlw != popup )
	    tlw = 0;            // a popup is open: the rest of the application waits
	else if ( tlw && modal && !popup && tlw != modal )
	    tlw = 0;            // blocked by a modal dialog
	QWidget *w = tlw ? tlw->childAt( tlw->mapFromGlobal( gp ), TRUE ) : 0;
	if ( !w ) w = tlw;
	bool taken = w && qt_wl_wheel( w, gp, delta, state, orient );
	WLDBG( "wheel to %s: %s", w ? w->className() : "-", taken ? "taken" : "ignored" );
    }
};

// Scrolling arrives in parts between two wl_pointer.frame events: a wheel
// gives value120 (120 per notch, less with high resolution wheels), a
// touchpad (finger) or a trackpoint (continuous) gives pixels.  Qt 3
// counts 120 per notch, 3 lines of about 16 pixels: 2.5 per pixel.
static struct {
    double value[2];
    int value120[2];
    bool has120[2], stop[2];
    uint source;
    double acc[2];
} wl_axis;
static uint wl_seat_version = 0;

static void deliver_wheel( int delta, int axis )
{
    if ( !wl->ptrwin || !delta )
	return;
    QPoint gp( wl->ptrwin->rect.x() + (int)wl->px, wl->ptrwin->rect.y() + (int)wl->py );
    WLDBG( "wheel %d %s", delta, axis ? "horizontal" : "vertical" );
    new QWlWheel( wl->ptrwin->id, gp, delta, wl->buttons | wl->mods,
		  axis ? Qt::Horizontal : Qt::Vertical );
}

static void axis_flush()
{
    for ( int a = 0; a < 2; a++ ) {
	if ( wl_axis.has120[a] ) {
	    deliver_wheel( -wl_axis.value120[a], a );
	} else if ( wl_axis.value[a] != 0 ) {
	    if ( wl_axis.source == WL_POINTER_AXIS_SOURCE_WHEEL ||
		 wl_axis.source == WL_POINTER_AXIS_SOURCE_WHEEL_TILT ) {
		// a wheel without discrete steps (old seat): 10 per notch
		deliver_wheel( (int)( -wl_axis.value[a] * 12 ), a );
	    } else {
		wl_axis.acc[a] -= wl_axis.value[a] * 2.5;
		if ( QABS( wl_axis.acc[a] ) >= 24 ) {
		    int d = (int)wl_axis.acc[a];
		    wl_axis.acc[a] -= d;
		    deliver_wheel( d, a );
		}
	    }
	}
	if ( wl_axis.stop[a] )
	    wl_axis.acc[a] = 0;
	wl_axis.value[a] = 0;
	wl_axis.value120[a] = 0;
	wl_axis.has120[a] = wl_axis.stop[a] = FALSE;
    }
    wl_axis.source = WL_POINTER_AXIS_SOURCE_WHEEL;
}

static void pointer_axis( void *, wl_pointer *, uint32_t, uint32_t axis, wl_fixed_t value )
{
    if ( axis > 1 )
	return;
    wl_axis.value[axis] += wl_fixed_to_double( value );
    if ( wl_seat_version < 5 )
	axis_flush();           // no frames: every event stands alone
}
static void pointer_frame( void *, wl_pointer * )
{
    axis_flush();
}
static void pointer_axis_source( void *, wl_pointer *, uint32_t source )
{
    wl_axis.source = source;
}
static void pointer_axis_stop( void *, wl_pointer *, uint32_t, uint32_t axis )
{
    if ( axis <= 1 )
	wl_axis.stop[axis] = TRUE;
}
static void pointer_axis_discrete( void *, wl_pointer *, uint32_t axis, int32_t discrete )
{
    if ( axis > 1 )
	return;
    wl_axis.value120[axis] += discrete * 120;
    wl_axis.has120[axis] = TRUE;
}
static void pointer_axis_value120( void *, wl_pointer *, uint32_t axis, int32_t v120 )
{
    if ( axis > 1 )
	return;
    wl_axis.value120[axis] += v120;
    wl_axis.has120[axis] = TRUE;
}
static void pointer_axis_direction( void *, wl_pointer *, uint32_t, uint32_t ) {}
static const wl_pointer_listener pointer_listener = {
    pointer_enter, pointer_leave, pointer_motion, pointer_button, pointer_axis,
    pointer_frame, pointer_axis_source, pointer_axis_stop, pointer_axis_discrete,
    pointer_axis_value120, pointer_axis_direction
#ifdef WL_POINTER_WARP_SINCE_VERSION
    , 0                         // warp: wl_seat version 11, not bound
#endif
};

/*****************************************************************************
  Keyboard
 *****************************************************************************/

static int qt_key_for( xkb_keysym_t sym, uint unicode )
{
    switch ( sym ) {
    case XKB_KEY_Escape: return Qt::Key_Escape;
    case XKB_KEY_Tab: return Qt::Key_Tab;
    case XKB_KEY_ISO_Left_Tab: return Qt::Key_BackTab;
    case XKB_KEY_BackSpace: return Qt::Key_BackSpace;
    case XKB_KEY_Return: return Qt::Key_Return;
    case XKB_KEY_KP_Enter: return Qt::Key_Enter;
    case XKB_KEY_Insert: case XKB_KEY_KP_Insert: return Qt::Key_Insert;
    case XKB_KEY_Delete: case XKB_KEY_KP_Delete: return Qt::Key_Delete;
    case XKB_KEY_Pause: return Qt::Key_Pause;
    case XKB_KEY_Print: return Qt::Key_Print;
    case XKB_KEY_Home: case XKB_KEY_KP_Home: return Qt::Key_Home;
    case XKB_KEY_End: case XKB_KEY_KP_End: return Qt::Key_End;
    case XKB_KEY_Left: case XKB_KEY_KP_Left: return Qt::Key_Left;
    case XKB_KEY_Up: case XKB_KEY_KP_Up: return Qt::Key_Up;
    case XKB_KEY_Right: case XKB_KEY_KP_Right: return Qt::Key_Right;
    case XKB_KEY_Down: case XKB_KEY_KP_Down: return Qt::Key_Down;
    case XKB_KEY_Prior: case XKB_KEY_KP_Prior: return Qt::Key_Prior;
    case XKB_KEY_Next: case XKB_KEY_KP_Next: return Qt::Key_Next;
    case XKB_KEY_Shift_L: case XKB_KEY_Shift_R: return Qt::Key_Shift;
    case XKB_KEY_Control_L: case XKB_KEY_Control_R: return Qt::Key_Control;
    case XKB_KEY_Alt_L: case XKB_KEY_Alt_R: return Qt::Key_Alt;
    case XKB_KEY_Meta_L: case XKB_KEY_Meta_R: return Qt::Key_Meta;
    case XKB_KEY_Super_L: return Qt::Key_Super_L;
    case XKB_KEY_Super_R: return Qt::Key_Super_R;
    case XKB_KEY_ISO_Level3_Shift: return Qt::Key_unknown;   // AltGr: no Qt key
    case XKB_KEY_Caps_Lock: return Qt::Key_CapsLock;
    case XKB_KEY_Num_Lock: return Qt::Key_NumLock;
    case XKB_KEY_Scroll_Lock: return Qt::Key_ScrollLock;
    case XKB_KEY_Menu: return Qt::Key_Menu;
    }
    if ( sym >= XKB_KEY_F1 && sym <= XKB_KEY_F35 )
	return Qt::Key_F1 + (sym - XKB_KEY_F1);
    if ( unicode >= 0x20 && unicode < 0xffff && unicode != 0x7f ) {
	ushort u = QChar( (ushort)unicode ).upper().unicode();
	return u < 0x1000 ? (int)u : (int)Qt::Key_unknown;
    }
    return Qt::Key_unknown;
}

static bool swallowed( uint32_t key, bool take )
{
    for ( int i = 0; i < 8; i++ )
	if ( wl->swallowed[i] == key + 1 ) {
	    if ( take ) wl->swallowed[i] = 0;
	    return TRUE;
	}
    return FALSE;
}

static void swallow( uint32_t key )
{
    for ( int i = 0; i < 8; i++ )
	if ( !wl->swallowed[i] ) { wl->swallowed[i] = key + 1; return; }
}

static void send_key( uint32_t key, bool press, bool repeat )
{
    if ( !wl->xkbstate || !wl->keywin )
	return;
    xkb_keycode_t kc = key + 8;
    xkb_keysym_t sym = xkb_state_key_get_one_sym( wl->xkbstate, kc );
    uint unicode = xkb_state_key_get_utf32( wl->xkbstate, kc );
    if ( !press && swallowed( key, TRUE ) )
	return;                 // its press went into a compose sequence
    if ( press && !repeat && wl->cstate &&
	 xkb_compose_state_feed( wl->cstate, sym ) == XKB_COMPOSE_FEED_ACCEPTED ) {
	switch ( xkb_compose_state_get_status( wl->cstate ) ) {
	case XKB_COMPOSE_COMPOSING:
	    WLDBG( "key %u sym 0x%x: composing", key, sym );
	    swallow( key );
	    return;
	case XKB_COMPOSE_CANCELLED:
	    xkb_compose_state_reset( wl->cstate );
	    swallow( key );
	    return;
	case XKB_COMPOSE_COMPOSED: {
	    char buf[16];
	    xkb_compose_state_get_utf8( wl->cstate, buf, sizeof(buf) );
	    QString t = QString::fromUtf8( buf );
	    sym = xkb_compose_state_get_one_sym( wl->cstate );
	    unicode = t.length() ? t[0].unicode() : 0;
	    xkb_compose_state_reset( wl->cstate );
	    WLDBG( "composed u+%04x", unicode );
	    break;
	}
	default:
	    break;
	}
    }
    if ( unicode > 0xffff ) unicode = 0;      // QWS key events carry UCS-2
    // Ctrl+D: the text is the control code xkb gives (0x04, as X11's
    // XLookupString: a terminal sends it), the key Qt::Key_D from the
    // key's own character (shortcuts)
    uint keychar = unicode;
    if ( (wl->mods & Qt::ControlButton) && unicode < 0x20 ) {
	uint u = xkb_keysym_to_utf32( sym );
	if ( u >= 0x20 && u < 0xffff )
	    keychar = u;
    }
    QWSKeyEvent event;
    event.simpleData.window = wl->keywin->id;
    event.simpleData.unicode = (ushort)unicode;
    event.simpleData.keycode = (ushort)qt_key_for( sym, keychar );
    event.simpleData.modifiers = wl->mods;
    event.simpleData.is_press = press;
    event.simpleData.is_auto_repeat = repeat;
    WLDBG( "key %u sym 0x%x u+%04x qt 0x%x %s%s", key, sym, unicode,
	   event.simpleData.keycode, press ? "press" : "release", repeat ? " repeat" : "" );
    qt_client_enqueue( &event );
}

class QWlRepeater : public QObject
{
public:
    int timer;
    QWlRepeater() : timer( 0 ) {}
    void start( int ms ) { stop(); timer = startTimer( ms ); }
    void stop() { if ( timer ) killTimer( timer ); timer = 0; }
protected:
    void timerEvent( QTimerEvent * ) {
	if ( !wl->repeat_key ) { stop(); return; }
	if ( wl->repeat_rate > 0 )
	    start( 1000 / wl->repeat_rate );
	send_key( wl->repeat_key, FALSE, TRUE );
	send_key( wl->repeat_key, TRUE, TRUE );
    }
};
static QWlRepeater *repeater = 0;

static void keyboard_keymap( void *, wl_keyboard *, uint32_t format, int32_t fd, uint32_t size )
{
    if ( format != WL_KEYBOARD_KEYMAP_FORMAT_XKB_V1 ) {
	close( fd );
	return;
    }
    char *map = (char*)mmap( 0, size, PROT_READ, MAP_PRIVATE, fd, 0 );
    close( fd );
    if ( map == MAP_FAILED )
	return;
    xkb_keymap *km = xkb_keymap_new_from_string( wl->xkb, map, XKB_KEYMAP_FORMAT_TEXT_V1,
						 XKB_KEYMAP_COMPILE_NO_FLAGS );
    munmap( map, size );
    if ( !km )
	return;
    if ( wl->xkbstate ) xkb_state_unref( wl->xkbstate );
    if ( wl->keymap ) xkb_keymap_unref( wl->keymap );
    wl->keymap = km;
    wl->xkbstate = xkb_state_new( km );
    if ( !wl->ctable ) {
	// the compose table of the locale (~/.XCompose, $XCOMPOSEFILE too)
	const char *loc = getenv( "LC_ALL" );
	if ( !loc || !*loc ) loc = getenv( "LC_CTYPE" );
	if ( !loc || !*loc ) loc = getenv( "LANG" );
	if ( !loc || !*loc || !strcmp( loc, "C" ) || !strcmp( loc, "POSIX" ) )
	    loc = "en_US.UTF-8";
	wl->ctable = xkb_compose_table_new_from_locale( wl->xkb, loc, XKB_COMPOSE_COMPILE_NO_FLAGS );
	if ( wl->ctable )
	    wl->cstate = xkb_compose_state_new( wl->ctable, XKB_COMPOSE_STATE_NO_FLAGS );
    }
}

static void send_focus( QWlWindow *win, bool get )
{
    if ( !win )
	return;
    QWSFocusEvent event;
    event.simpleData.window = win->id;
    event.simpleData.get_focus = get;
    qt_client_enqueue( &event );
}

static void keyboard_enter( void *, wl_keyboard *, uint32_t serial, wl_surface *s, wl_array * )
{
    wl->input_serial = serial;
    QWlWindow *win = s ? (QWlWindow*)wl_surface_get_user_data( s ) : 0;
    // keyboard focus on a popup: Qt keeps the focus in its window
    while ( win && win->popup && win->parent )
	win = win->parent;
    wl->keywin = win;
    if ( win == wl->pending_out )
	wl->pending_out = 0;
    send_focus( win, TRUE );
}
static void keyboard_leave( void *, wl_keyboard *, uint32_t, wl_surface *s )
{
    QWlWindow *win = s ? (QWlWindow*)wl_surface_get_user_data( s ) : 0;
    if ( wl->cstate )
	xkb_compose_state_reset( wl->cstate );
    memset( wl->swallowed, 0, sizeof(wl->swallowed) );
    wl->repeat_key = 0;
    if ( repeater ) repeater->stop();
    if ( win && !win->popup ) {
	// mutter takes the keyboard while it moves or resizes the window: the
	// title bar would turn inactive for that time; the focus out waits
	// until the grab ends (the pointer comes back to us)
	if ( win == wl->grabwin )
	    wl->pending_out = win;
	else
	    send_focus( win, FALSE );
	if ( wl->keywin == win )
	    wl->keywin = 0;
    }
}

// The compositor's move/resize ended: a held back focus out goes now,
// unless the focus came back to that window
static void flush_pending_out()
{
    if ( wl && wl->pending_out && wl->pending_out != wl->keywin && !wl->grabwin ) {
	send_focus( wl->pending_out, FALSE );
	wl->pending_out = 0;
    }
}

static void end_grab_op()
{
    // the keyboard enter usually follows the pointer's: decide later
    wl->grabwin = 0;
    if ( wl->pending_out )
	new QWlDeferred( flush_pending_out );
}
static void keyboard_key( void *, wl_keyboard *, uint32_t serial, uint32_t, uint32_t key,
			  uint32_t state )
{
    bool press = state == WL_KEYBOARD_KEY_STATE_PRESSED;
    if ( press )
	wl->input_serial = wl->grab_serial = serial;
    send_key( key, press, FALSE );
    if ( press && wl->keymap && xkb_keymap_key_repeats( wl->keymap, key + 8 ) &&
	 wl->repeat_rate > 0 && repeater ) {
	wl->repeat_key = key;
	repeater->start( wl->repeat_delay );
    } else if ( !press && key == wl->repeat_key ) {
	wl->repeat_key = 0;
	if ( repeater ) repeater->stop();
    }
}
static void keyboard_modifiers( void *, wl_keyboard *, uint32_t, uint32_t dep, uint32_t lat,
				uint32_t lck, uint32_t group )
{
    if ( !wl->xkbstate )
	return;
    xkb_state_update_mask( wl->xkbstate, dep, lat, lck, 0, 0, group );
    int m = 0;
    if ( xkb_state_mod_name_is_active( wl->xkbstate, XKB_MOD_NAME_SHIFT, XKB_STATE_MODS_EFFECTIVE ) > 0 )
	m |= Qt::ShiftButton;
    if ( xkb_state_mod_name_is_active( wl->xkbstate, XKB_MOD_NAME_CTRL, XKB_STATE_MODS_EFFECTIVE ) > 0 )
	m |= Qt::ControlButton;
    if ( xkb_state_mod_name_is_active( wl->xkbstate, XKB_MOD_NAME_ALT, XKB_STATE_MODS_EFFECTIVE ) > 0 )
	m |= Qt::AltButton;
    if ( xkb_state_mod_name_is_active( wl->xkbstate, XKB_MOD_NAME_LOGO, XKB_STATE_MODS_EFFECTIVE ) > 0 )
	m |= Qt::MetaButton;
    wl->mods = m;
}
static void keyboard_repeat( void *, wl_keyboard *, int32_t rate, int32_t delay )
{
    wl->repeat_rate = rate;
    wl->repeat_delay = delay;
}
static const wl_keyboard_listener keyboard_listener = {
    keyboard_keymap, keyboard_enter, keyboard_leave, keyboard_key,
    keyboard_modifiers, keyboard_repeat
};

/*****************************************************************************
  Clipboard (wl_data_device) and primary selection (primary-selection-v1)

  Copy: QClipboard::setData keeps the QMimeSource (qclipboard_qws.cpp) and
  calls qt_wl_clipboard_set, which offers its formats in a data source
  (text also under the usual X11 names); the compositor asks for the data
  with send.  Paste: the offer of the current selection is a QMimeSource
  whose encodedData() reads the pipe from the other client.  While we own
  a selection QClipboard answers from its own source, never through the
  compositor.  The two protocols are the same in shape: one set of code,
  with the requests of each behind a few function pointers.
 *****************************************************************************/

extern QMimeSource *qt_clipboard_source( int mode );    // qclipboard_qws.cpp
extern void qt_clipboard_lost( int mode );
extern void qt_clipboard_changed( int mode );
static void qt_clipboard_lost_clipboard() { qt_clipboard_lost( 0 ); }
static void qt_clipboard_lost_primary() { qt_clipboard_lost( 1 ); }
static void qt_clipboard_changed_clipboard() { qt_clipboard_changed( 0 ); }
static void qt_clipboard_changed_primary() { qt_clipboard_changed( 1 ); }

static const char *text_aliases[] = { "text/plain;charset=utf-8", "UTF8_STRING",
				      "text/plain", "TEXT", "STRING", 0 };

struct QWlSelection {
    int mode;                   // QClipboard::Clipboard / Selection
    void *source;               // wl_data_source / zwp_primary_selection_source_v1 we offer
    void *offer;                // the offer of the current selection
    QStrList *mimes;            // its types
    QStrList *new_mimes;        // types of the offer being announced
    void *new_offer;
    QWlSelection( int m ) : mode( m ), source( 0 ), offer( 0 ), mimes( 0 ),
			    new_mimes( 0 ), new_offer( 0 ) {}
};
static QWlSelection wl_clip( 0 ), wl_prim( 1 );
static zwp_primary_selection_device_manager_v1 *wl_pmgr = 0;
static zwp_primary_selection_device_v1 *wl_pdev = 0;

static QCString qt_format_for( const char *mime )
{
    QCString m( mime );
    if ( m == "UTF8_STRING" || m.lower() == "text/plain;charset=utf-8" )
	return "text/plain;charset=UTF-8";
    if ( m == "TEXT" || m == "STRING" )
	return "text/plain";
    return m;
}

// The data of a selection or a drag to another client
static void write_data( int fd, const QByteArray &data )
{
    // the reader is another client: blocking writes are fine
    fcntl( fd, F_SETFL, fcntl( fd, F_GETFL ) & ~O_NONBLOCK );
    uint done = 0;
    while ( done < data.size() ) {
	ssize_t n = write( fd, data.data() + done, data.size() - done );
	if ( n < 0 && errno == EINTR )
	    continue;
	if ( n <= 0 )
	    break;
	done += n;
    }
    close( fd );
}

// The data of a source in the type the other client asked for (a text
// alias: the text of the source)
static QByteArray source_data( QMimeSource *src, const char *mime )
{
    QByteArray data;
    if ( src ) {
	QCString f = qt_format_for( mime );
	data = src->encodedData( f );
	if ( data.isEmpty() && f.left( 10 ) == "text/plain" )
	    data = src->encodedData( "text/plain" );
    }
    return data;
}

// The compositor wants our data for another client
static void selection_send( QWlSelection *sel, const char *mime, int fd )
{
    QByteArray data = source_data( qt_clipboard_source( sel->mode ), mime );
    WLDBG( "%s: send %s, %d bytes", sel->mode ? "primary" : "clipboard", mime, data.size() );
    write_data( fd, data );
}

static void selection_lost( QWlSelection *sel )
{
    WLDBG( "%s: lost", sel->mode ? "primary" : "clipboard" );
    sel->source = 0;
    if ( sel->mode )
	new QWlDeferred( qt_clipboard_lost_primary );
    else
	new QWlDeferred( qt_clipboard_lost_clipboard );
}

// wl_data_source
static void source_target( void *, wl_data_source *, const char * ) {}
static void source_send( void *, wl_data_source *, const char *mime, int32_t fd )
{
    selection_send( &wl_clip, mime, fd );
}
static void source_cancelled( void *, wl_data_source *src )
{
    wl_data_source_destroy( src );
    if ( src == wl_clip.source )
	selection_lost( &wl_clip );
}
static void source_dnd_drop( void *, wl_data_source * ) {}
static void source_dnd_finished( void *, wl_data_source * ) {}
static void source_action( void *, wl_data_source *, uint32_t ) {}
static const wl_data_source_listener source_listener = {
    source_target, source_send, source_cancelled, source_dnd_drop, source_dnd_finished,
    source_action
};

// zwp_primary_selection_source_v1
static void psource_send( void *, zwp_primary_selection_source_v1 *, const char *mime, int32_t fd )
{
    selection_send( &wl_prim, mime, fd );
}
static void psource_cancelled( void *, zwp_primary_selection_source_v1 *src )
{
    zwp_primary_selection_source_v1_destroy( src );
    if ( src == wl_prim.source )
	selection_lost( &wl_prim );
}
static const zwp_primary_selection_source_v1_listener psource_listener = {
    psource_send, psource_cancelled
};

static QStrList offered_types( QMimeSource *src )
{
    QStrList l( TRUE );
    bool text = FALSE;
    const char *f;
    for ( int i = 0; ( f = src->format( i ) ); i++ ) {
	if ( !qstrnicmp( f, "text/plain", 10 ) )
	    text = TRUE;
	else
	    l.append( f );
    }
    if ( text )
	for ( int i = 0; text_aliases[i]; i++ )
	    l.append( text_aliases[i] );
    return l;
}

void qt_wl_clipboard_set( QMimeSource *src, int mode )
{
    if ( !wl )
	return;
    if ( mode == 0 && wl->ddev ) {
	if ( wl_clip.source )
	    wl_data_source_destroy( (wl_data_source*)wl_clip.source );
	wl_data_source *ws = 0;
	if ( src ) {
	    ws = wl_data_device_manager_create_data_source( wl->ddm );
	    wl_data_source_add_listener( ws, &source_listener, 0 );
	    QStrList l = offered_types( src );
	    for ( const char *m = l.first(); m; m = l.next() )
		wl_data_source_offer( ws, m );
	}
	wl_clip.source = ws;
	// a null source clears the selection
	wl_data_device_set_selection( wl->ddev, ws, wl->input_serial );
    } else if ( mode == 1 && wl_pdev ) {
	if ( wl_prim.source )
	    zwp_primary_selection_source_v1_destroy( (zwp_primary_selection_source_v1*)wl_prim.source );
	zwp_primary_selection_source_v1 *ps = 0;
	if ( src ) {
	    ps = zwp_primary_selection_device_manager_v1_create_source( wl_pmgr );
	    zwp_primary_selection_source_v1_add_listener( ps, &psource_listener, 0 );
	    QStrList l = offered_types( src );
	    for ( const char *m = l.first(); m; m = l.next() )
		zwp_primary_selection_source_v1_offer( ps, m );
	}
	wl_prim.source = ps;
	zwp_primary_selection_device_v1_set_selection( wl_pdev, ps, wl->input_serial );
    }
    flush_display();
    WLDBG( "%s: set (serial %u)", mode ? "primary" : "clipboard", wl->input_serial );
}

bool qt_wl_clipboard_owned( int mode )
{
    return ( mode ? wl_prim.source : wl_clip.source ) != 0;
}

bool qt_wl_has_primary()
{
    return wl_pdev != 0;
}

static QByteArray receive_data( void *offer, bool primary, QStrList *mimes, const char *fmt );

// The types of another client's offer as Qt sees them: in its order,
// except that the UTF-8 text type comes first. QTextDrag::decode() takes
// the first text/ type, and GTK offers "text/plain" (ASCII, the rest
// escaped) before "text/plain;charset=utf-8" (X11: UTF8_STRING is chosen)
static const char *offer_format( QStrList *mimes, int i )
{
    int n = mimes->count(), utf8 = -1;
    for ( int k = 0; k < n && utf8 < 0; k++ ) {
	const char *m = mimes->at( k );
	if ( !qstricmp( m, "text/plain;charset=utf-8" ) || !qstrcmp( m, "UTF8_STRING" ) )
	    utf8 = k;
    }
    if ( i < 0 || i >= n )
	return 0;
    if ( utf8 < 0 )
	return mimes->at( i );
    if ( i == 0 )
	return !qstrcmp( mimes->at( utf8 ), "UTF8_STRING" ) ? "text/plain;charset=UTF-8"
							   : mimes->at( utf8 );
    return mimes->at( i <= utf8 ? i - 1 : i );
}

// The selection of another client as a QMimeSource
class QWlOfferSource : public QMimeSource
{
public:
    QWlOfferSource( QWlSelection *s ) : sel( s ) {}
    const char *format( int i ) const {
	if ( !sel->offer || !sel->mimes )
	    return 0;
	return offer_format( sel->mimes, i );
    }
    QByteArray encodedData( const char *fmt ) const;
private:
    QWlSelection *sel;
};

QByteArray QWlOfferSource::encodedData( const char *fmt ) const
{
    if ( !sel->offer || !sel->mimes )
	return QByteArray();
    return receive_data( sel->offer, sel->mode, sel->mimes, fmt );
}

// Read the data of an offer (selection, primary selection or drag) in the
// type asked for, or a text alias of it, through a pipe
static QByteArray receive_data( void *offer, bool primary, QStrList *mimes, const char *fmt )
{
    QByteArray res;
    // the offered type: as asked, or a text alias of it
    const char *mime = 0;
    for ( const char *m = mimes->first(); m && !mime; m = mimes->next() )
	if ( !qstricmp( m, fmt ) )
	    mime = m;
    if ( !mime && !qstrnicmp( fmt, "text/plain", 10 ) ) {
	bool utf8 = QCString( fmt ).lower().contains( "utf-8" ) || !qstricmp( fmt, "text/plain" );
	for ( int i = 0; text_aliases[i] && !mime; i++ )
	    if ( utf8 || i >= 2 )
		for ( const char *m = mimes->first(); m && !mime; m = mimes->next() )
		    if ( !qstricmp( m, text_aliases[i] ) )
			mime = m;
    }
    if ( !mime )
	return res;
    int p[2];
    if ( pipe2( p, O_CLOEXEC ) < 0 )
	return res;
    if ( primary )
	zwp_primary_selection_offer_v1_receive( (zwp_primary_selection_offer_v1*)offer, mime, p[1] );
    else
	wl_data_offer_receive( (wl_data_offer*)offer, mime, p[1] );
    close( p[1] );
    flush_display();
    char buf[4096];
    for ( ;; ) {
	pollfd pfd = { p[0], POLLIN, 0 };
	int r = poll( &pfd, 1, 2000 );
	if ( r < 0 && errno == EINTR )
	    continue;
	if ( r <= 0 )
	    break;              // the other client does not answer
	ssize_t n = read( p[0], buf, sizeof(buf) );
	if ( n < 0 && errno == EINTR )
	    continue;
	if ( n <= 0 )
	    break;
	uint old = res.size();
	res.resize( old + n );
	memcpy( res.data() + old, buf, n );
    }
    close( p[0] );
    WLDBG( "%s: received %s, %d bytes", primary ? "primary" : "data offer", mime, res.size() );
    return res;
}

QMimeSource *qt_wl_clipboard_offer( int mode )
{
    static QWlOfferSource *clip = 0, *prim = 0;
    QWlSelection *sel = mode ? &wl_prim : &wl_clip;
    if ( !sel->offer )
	return 0;
    QWlOfferSource *&o = mode ? prim : clip;
    if ( !o )
	o = new QWlOfferSource( sel );
    return o;
}

// A new offer: its types follow, then selection (or a drag) names it
static void new_offer( QWlSelection *sel, void *offer )
{
    delete sel->new_mimes;
    sel->new_mimes = new QStrList( TRUE );
    sel->new_offer = offer;
}

static void offer_type( QWlSelection *sel, void *offer, const char *mime )
{
    if ( sel->new_mimes && offer == sel->new_offer )
	sel->new_mimes->append( mime );
}

static void set_selection( QWlSelection *sel, void *offer, void (*destroy)( void * ) )
{
    if ( sel->offer )
	destroy( sel->offer );
    sel->offer = offer;
    delete sel->mimes;
    sel->mimes = 0;
    if ( offer && offer == sel->new_offer ) {
	sel->mimes = sel->new_mimes;
	sel->new_mimes = 0;
	sel->new_offer = 0;
    }
    WLDBG( "%s: selection %p, %d types%s", sel->mode ? "primary" : "clipboard", offer,
	   sel->mimes ? (int)sel->mimes->count() : 0, sel->source ? " (ours)" : "" );
    if ( !sel->source )
	new QWlDeferred( sel->mode ? qt_clipboard_changed_primary : qt_clipboard_changed_clipboard );
}

static void destroy_data_offer( void *o ) { wl_data_offer_destroy( (wl_data_offer*)o ); }
static void destroy_primary_offer( void *o )
{
    zwp_primary_selection_offer_v1_destroy( (zwp_primary_selection_offer_v1*)o );
}

// wl_data_offer, wl_data_device
static void offer_offer( void *, wl_data_offer *o, const char *mime )
{
    offer_type( &wl_clip, o, mime );
}
/*****************************************************************************
  Drag and drop, target side: the drag offers of wl_data_device go into a
  queue that qdnd_wl.cpp works off outside the listeners (QWlDeferred);
  each event names its offer, the handle qdnd_wl.cpp answers through
  (qt_wl_dnd_answer, _data, _finish, _release)
 *****************************************************************************/

struct QWlDndOffer {
    wl_data_offer *offer;
    QStrList *mimes;
    uint serial;                // of the enter: for accept
    uint src_actions;           // what the source allows
    uint action;                // what the compositor chose
    bool accepted;              // our last answer
};

struct QWlDndEvent {
    int type;                   // QWlDndEnter...
    QWlDndOffer *o;
    int winid;
    QPoint pos;                 // virtual screen coordinates
};

static QPtrList<QWlDndEvent> dnd_queue;
static QWlDndOffer *dnd_offer = 0;     // the drag over us, as received
static uint new_src_actions = 0;       // source actions of the offer being announced
static bool dnd_scheduled = FALSE;
extern void qt_wl_dnd_dispatch();      // qdnd_wl.cpp

static void dnd_run()
{
    dnd_scheduled = FALSE;
    qt_wl_dnd_dispatch();
}

static void dnd_post( int type, QWlDndOffer *o, int winid, const QPoint &pos )
{
    QWlDndEvent *last = dnd_queue.getLast();
    if ( type == 1 && last && last->type == 1 && last->o == o ) {
	last->pos = pos;        // motion: only the latest one counts
	return;
    }
    QWlDndEvent *e = new QWlDndEvent;
    e->type = type;
    e->o = o;
    e->winid = winid;
    e->pos = pos;
    dnd_queue.append( e );
    if ( !dnd_scheduled ) {
	dnd_scheduled = TRUE;
	new QWlDeferred( dnd_run );
    }
}

// qdnd_wl.cpp: the next drag event (0 enter, 1 motion, 2 leave, 3 drop)
bool qt_wl_dnd_next( int *type, void **offer, int *winid, QPoint *pos )
{
    QWlDndEvent *e = dnd_queue.take( 0 );
    if ( !e )
	return FALSE;
    *type = e->type;
    *offer = e->o;
    *winid = e->winid;
    *pos = e->pos;
    delete e;
    return TRUE;
}

uint qt_wl_dnd_actions( void *offer, uint *src_actions )
{
    QWlDndOffer *o = (QWlDndOffer*)offer;
    *src_actions = o->src_actions;
    return o->action;
}

const char *qt_wl_dnd_format( void *offer, int n )
{
    QWlDndOffer *o = (QWlDndOffer*)offer;
    if ( !o || !o->mimes )
	return 0;
    return offer_format( o->mimes, n );
}

QByteArray qt_wl_dnd_data( void *offer, const char *fmt )
{
    QWlDndOffer *o = (QWlDndOffer*)offer;
    if ( !o || !o->offer || !o->mimes )
	return QByteArray();
    return receive_data( o->offer, FALSE, o->mimes, fmt );
}

// accept or refuse (actions 0) the drag where it is now
void qt_wl_dnd_answer( void *offer, bool accept, uint actions, uint preferred )
{
    QWlDndOffer *o = (QWlDndOffer*)offer;
    if ( !o || !o->offer )
	return;
    const char *mime = accept && o->mimes ? o->mimes->getFirst() : 0;
    o->accepted = accept && mime;
    wl_data_offer_accept( o->offer, o->serial, o->accepted ? mime : 0 );
    if ( wl_data_offer_get_version( o->offer ) >= 3 )
	wl_data_offer_set_actions( o->offer, o->accepted ? actions : 0,
				   o->accepted ? preferred : 0 );
    flush_display();
}

// the drag left or was dropped: the offer goes (finished if the drop was taken)
void qt_wl_dnd_release( void *offer, bool finish )
{
    QWlDndOffer *o = (QWlDndOffer*)offer;
    if ( !o )
	return;
    if ( o->offer ) {
	if ( finish && o->accepted && o->action &&
	     wl_data_offer_get_version( o->offer ) >= 3 )
	    wl_data_offer_finish( o->offer );
	wl_data_offer_destroy( o->offer );
	flush_display();
    }
    if ( dnd_offer == o )
	dnd_offer = 0;
    delete o->mimes;
    delete o;
}

static void offer_source_actions( void *, wl_data_offer *o, uint32_t actions )
{
    QWlDndOffer *d = (QWlDndOffer*)wl_data_offer_get_user_data( o );
    if ( d )
	d->src_actions = actions;
    else if ( o == wl_clip.new_offer )
	new_src_actions = actions;
}
static void offer_action( void *, wl_data_offer *o, uint32_t action )
{
    QWlDndOffer *d = (QWlDndOffer*)wl_data_offer_get_user_data( o );
    if ( d )
	d->action = action;
}
static const wl_data_offer_listener offer_listener = {
    offer_offer, offer_source_actions, offer_action
};

static void ddev_data_offer( void *, wl_data_device *, wl_data_offer *offer )
{
    new_offer( &wl_clip, offer );
    new_src_actions = 0;
    wl_data_offer_add_listener( offer, &offer_listener, 0 );
}
static void ddev_enter( void *, wl_data_device *, uint32_t serial, wl_surface *s, wl_fixed_t x,
			wl_fixed_t y, wl_data_offer *offer )
{
    QWlWindow *win = s ? (QWlWindow*)wl_surface_get_user_data( s ) : 0;
    if ( dnd_offer ) {
	// no leave came for the last one
	dnd_post( 2, dnd_offer, 0, QPoint() );
	dnd_offer = 0;
    }
    if ( !offer )
	return;                 // a drag without data (a client's own)
    QWlDndOffer *o = new QWlDndOffer;
    o->offer = offer;
    o->mimes = 0;
    if ( offer == wl_clip.new_offer ) {
	o->mimes = wl_clip.new_mimes;
	wl_clip.new_mimes = 0;
	wl_clip.new_offer = 0;
    }
    if ( !o->mimes )
	o->mimes = new QStrList( TRUE );
    o->serial = serial;
    o->src_actions = new_src_actions;
    o->action = 0;
    o->accepted = FALSE;
    wl_data_offer_set_user_data( offer, o );
    dnd_offer = o;
    QPoint pos( wl_fixed_to_int( x ), wl_fixed_to_int( y ) );
    if ( win )
	pos += win->rect.topLeft();
    WLDBG( "dnd: offer over %d, %d,%d, %d types, actions %u", win ? win->id : 0, pos.x(), pos.y(),
	   o->mimes->count(), o->src_actions );
    wl->dndwin = win;
    dnd_post( 0, o, win ? win->id : 0, pos );
}
static void ddev_leave( void *, wl_data_device * )
{
    WLDBG( "dnd leave" );
    if ( dnd_offer )
	dnd_post( 2, dnd_offer, 0, QPoint() );
    dnd_offer = 0;
    wl->dndwin = 0;
}
static void ddev_motion( void *, wl_data_device *, uint32_t, wl_fixed_t x, wl_fixed_t y )
{
    if ( !dnd_offer || !wl->dndwin )
	return;
    QPoint pos = wl->dndwin->rect.topLeft() + QPoint( wl_fixed_to_int( x ), wl_fixed_to_int( y ) );
    dnd_post( 1, dnd_offer, wl->dndwin->id, pos );
}
static void ddev_drop( void * , wl_data_device * )
{
    WLDBG( "dnd drop" );
    if ( dnd_offer )
	dnd_post( 3, dnd_offer, wl->dndwin ? wl->dndwin->id : 0, QPoint() );
    dnd_offer = 0;              // qdnd_wl.cpp releases it after the drop
    wl->dndwin = 0;
}

/*****************************************************************************
  Drag and drop, source side (QDragManager::drag on Wayland, qdnd_wl.cpp)
 *****************************************************************************/

extern void qt_wl_dnd_source_event( int what, uint action );	// qdnd_wl.cpp
extern QMimeSource *qt_wl_dnd_source_object();
static wl_data_source *dnd_source = 0;
static wl_surface *dnd_icon = 0;
static QWlBuffer dnd_icon_buf;

static void dnd_source_done( wl_data_source *src )
{
    wl_data_source_destroy( src );
    if ( src == dnd_source )
	dnd_source = 0;
    if ( dnd_icon ) {
	wl_surface_destroy( dnd_icon );
	dnd_icon = 0;
    }
    destroy_buffer( dnd_icon_buf );
}

// the events: 0 target (action: 1 a type was accepted), 1 action,
// 2 dropped, 3 finished, 4 cancelled
static void dsource_target( void *, wl_data_source *, const char *mime )
{
    qt_wl_dnd_source_event( 0, mime ? 1 : 0 );
}
static void dsource_send( void *, wl_data_source *, const char *mime, int32_t fd )
{
    QByteArray data = source_data( qt_wl_dnd_source_object(), mime );
    WLDBG( "dnd: send %s, %d bytes", mime, data.size() );
    write_data( fd, data );
}
static void dsource_cancelled( void *, wl_data_source *src )
{
    WLDBG( "dnd: cancelled" );
    bool ours = src == dnd_source;
    dnd_source_done( src );
    if ( ours )
	qt_wl_dnd_source_event( 4, 0 );
}
static void dsource_dnd_drop( void *, wl_data_source * )
{
    WLDBG( "dnd: dropped" );
    qt_wl_dnd_source_event( 2, 0 );
}
static void dsource_dnd_finished( void *, wl_data_source *src )
{
    WLDBG( "dnd: finished" );
    bool ours = src == dnd_source;
    dnd_source_done( src );
    if ( ours )
	qt_wl_dnd_source_event( 3, 0 );
}
static void dsource_action( void *, wl_data_source *, uint32_t action )
{
    WLDBG( "dnd: action %u", action );
    qt_wl_dnd_source_event( 1, action );
}
static const wl_data_source_listener dsource_listener = {
    dsource_target, dsource_send, dsource_cancelled, dsource_dnd_drop, dsource_dnd_finished,
    dsource_action
};

// Start a drag of src from the window of origin (with the serial of the
// last button press); icon: shown under the pointer with its hot spot
bool qt_wl_dnd_start( QMimeSource *src, uint actions, QWidget *origin, const QImage &icon,
		      const QPoint &hot )
{
    QWlWindow *win = wl && wl->ddev && origin
		     ? find_window( origin->topLevelWidget()->winId(), FALSE ) : 0;
    if ( !win || !win->surface || !wl->press_serial )
	return FALSE;
    if ( dnd_source )
	dnd_source_done( dnd_source );
    dnd_source = wl_data_device_manager_create_data_source( wl->ddm );
    wl_data_source_add_listener( dnd_source, &dsource_listener, 0 );
    QStrList l = offered_types( src );
    for ( const char *m = l.first(); m; m = l.next() )
	wl_data_source_offer( dnd_source, m );
    if ( wl_data_source_get_version( dnd_source ) >= 3 )
	wl_data_source_set_actions( dnd_source, actions );
    if ( !icon.isNull() && create_buffer( dnd_icon_buf, icon.width(), icon.height(),
					  WL_SHM_FORMAT_ARGB8888 ) ) {
	// premultiplied ARGB
	QImage img = icon.convertDepth( 32 );
	bool alpha = img.hasAlphaBuffer();
	for ( int y = 0; y < img.height(); y++ ) {
	    const QRgb *in = (const QRgb *)img.scanLine( y );
	    uint *out = (uint *)( dnd_icon_buf.data + y * img.width() * 4 );
	    for ( int x = 0; x < img.width(); x++ ) {
		QRgb p = in[x];
		uint a = alpha ? qAlpha( p ) : 255;
		out[x] = ( a << 24 ) | ( ( qRed( p ) * a / 255 ) << 16 ) |
			 ( ( qGreen( p ) * a / 255 ) << 8 ) | ( qBlue( p ) * a / 255 );
	    }
	}
	dnd_icon = wl_compositor_create_surface( wl->compositor );
    }
    wl_data_device_start_drag( wl->ddev, dnd_source, win->surface, dnd_icon, wl->press_serial );
    if ( dnd_icon ) {
	wl_surface_attach( dnd_icon, dnd_icon_buf.buffer, -hot.x(), -hot.y() );
	wl_surface_damage( dnd_icon, 0, 0, icon.width(), icon.height() );
	wl_surface_commit( dnd_icon );
    }
    WLDBG( "dnd: start, %d types, actions %u, serial %u", l.count(), actions, wl->press_serial );
    wl->buttons = 0;            // the compositor has the pointer: no release for us
    flush_display();
    return TRUE;
}

static void ddev_selection( void *, wl_data_device *, wl_data_offer *offer )
{
    set_selection( &wl_clip, offer, destroy_data_offer );
}
static const wl_data_device_listener ddev_listener = {
    ddev_data_offer, ddev_enter, ddev_leave, ddev_motion, ddev_drop, ddev_selection
};

// zwp_primary_selection_offer_v1, zwp_primary_selection_device_v1
static void poffer_offer( void *, zwp_primary_selection_offer_v1 *o, const char *mime )
{
    offer_type( &wl_prim, o, mime );
}
static const zwp_primary_selection_offer_v1_listener poffer_listener = { poffer_offer };

static void pdev_data_offer( void *, zwp_primary_selection_device_v1 *,
			     zwp_primary_selection_offer_v1 *offer )
{
    new_offer( &wl_prim, offer );
    zwp_primary_selection_offer_v1_add_listener( offer, &poffer_listener, 0 );
}
static void pdev_selection( void *, zwp_primary_selection_device_v1 *,
			    zwp_primary_selection_offer_v1 *offer )
{
    set_selection( &wl_prim, offer, destroy_primary_offer );
}
static const zwp_primary_selection_device_v1_listener pdev_listener = {
    pdev_data_offer, pdev_selection
};

/*****************************************************************************
  Seat, output, registry
 *****************************************************************************/

static void seat_caps( void *, wl_seat *seat, uint32_t caps )
{
    if ( (caps & WL_SEAT_CAPABILITY_POINTER) && !wl->pointer ) {
	wl->pointer = wl_seat_get_pointer( seat );
	wl_pointer_add_listener( wl->pointer, &pointer_listener, 0 );
	if ( wl->cursormgr )
	    wl->shapedev = wp_cursor_shape_manager_v1_get_pointer( wl->cursormgr, wl->pointer );
    }
    if ( wl->ddm && !wl->ddev ) {
	wl->ddev = wl_data_device_manager_get_data_device( wl->ddm, seat );
	wl_data_device_add_listener( wl->ddev, &ddev_listener, 0 );
    }
    if ( wl_pmgr && !wl_pdev ) {
	wl_pdev = zwp_primary_selection_device_manager_v1_get_device( wl_pmgr, seat );
	zwp_primary_selection_device_v1_add_listener( wl_pdev, &pdev_listener, 0 );
    }
    if ( (caps & WL_SEAT_CAPABILITY_KEYBOARD) && !wl->keyboard ) {
	wl->keyboard = wl_seat_get_keyboard( seat );
	wl_keyboard_add_listener( wl->keyboard, &keyboard_listener, 0 );
    }
}
static void seat_name( void *, wl_seat *, const char * ) {}
static const wl_seat_listener seat_listener = { seat_caps, seat_name };

/*****************************************************************************
  The outputs: QDesktopWidget's screens
 *****************************************************************************/

static void output_geometry( void *, wl_output *, int32_t, int32_t, int32_t, int32_t, int32_t,
			     const char *, const char *, int32_t ) {}
static void output_mode( void *data, wl_output *, uint32_t flags, int32_t w, int32_t h, int32_t )
{
    QWlOutput *o = (QWlOutput*)data;
    if ( flags & WL_OUTPUT_MODE_CURRENT ) {
	o->mode_w = w;
	o->mode_h = h;
	wl->layout_dirty = TRUE;
    }
}
static void output_done( void *, wl_output * ) { wl->layout_dirty = TRUE; }
static void output_scale( void *data, wl_output *output, int32_t s )
{
    ((QWlOutput*)data)->scale = s;
    if ( output == wl->output )
	wl->out_scale = s;
    wl->layout_dirty = TRUE;
}
static void output_name( void *, wl_output *, const char * ) {}
static void output_desc( void *, wl_output *, const char * ) {}
static const wl_output_listener output_listener = {
    output_geometry, output_mode, output_done, output_scale, output_name, output_desc
};

static void xdg_output_position( void *data, zxdg_output_v1 *, int32_t x, int32_t y )
{
    QWlOutput *o = (QWlOutput*)data;
    o->logical.moveTopLeft( QPoint( x, y ) );
    wl->layout_dirty = TRUE;
}
static void xdg_output_size( void *data, zxdg_output_v1 *, int32_t w, int32_t h )
{
    QWlOutput *o = (QWlOutput*)data;
    o->logical.setSize( QSize( w, h ) );
    wl->layout_dirty = TRUE;
}
// (version 3: wl_output.done ends a change, xdg_output.done is not sent)
static void xdg_output_done( void *, zxdg_output_v1 * ) { wl->layout_dirty = TRUE; }
static void xdg_output_name( void *, zxdg_output_v1 *, const char * ) {}
static void xdg_output_desc( void *, zxdg_output_v1 *, const char * ) {}
static const zxdg_output_v1_listener xdg_output_listener = {
    xdg_output_position, xdg_output_size, xdg_output_done, xdg_output_name, xdg_output_desc
};

static void watch_xdg_output( QWlOutput *o )
{
    if ( !wl->xoutmgr || o->xdg )
	return;
    o->xdg = zxdg_output_manager_v1_get_xdg_output( wl->xoutmgr, o->output );
    zxdg_output_v1_add_listener( o->xdg, &xdg_output_listener, o );
}

static void add_output( wl_registry *reg, uint32_t name, uint32_t version )
{
    QWlOutput *o = new QWlOutput;
    o->name = name;
    o->output = (wl_output*)wl_registry_bind( reg, name, &wl_output_interface, QMIN( version, 4u ) );
    o->xdg = 0;
    o->mode_w = o->mode_h = 0;
    o->scale = 1;
    wl_output_add_listener( o->output, &output_listener, o );
    wl->outputs.append( o );
    if ( !wl->output )
	wl->output = o->output;
    watch_xdg_output( o );
    wl->layout_dirty = TRUE;
}

static void remove_output( uint32_t name )
{
    for ( QWlOutput *o = wl->outputs.first(); o; o = wl->outputs.next() ) {
	if ( o->name != name )
	    continue;
	if ( o->xdg )
	    zxdg_output_v1_destroy( o->xdg );
	if ( wl_output_get_version( o->output ) >= WL_OUTPUT_RELEASE_SINCE_VERSION )
	    wl_output_release( o->output );
	else
	    wl_output_destroy( o->output );
	bool first = o->output == wl->output;
	wl->outputs.remove();   // (auto-delete)
	if ( first ) {
	    QWlOutput *f = wl->outputs.first();
	    wl->output = f ? f->output : 0;
	    wl->out_scale = f ? f->scale : 1;
	}
	wl->layout_dirty = TRUE;
	return;
    }
}

// The outputs' geometries in the layout, as QDesktopWidget's screens: left
// to right, then top to bottom (as X11's RandR monitors without a primary)
static QValueList<QRect> output_layout()
{
    QValueList<QRect> l;
    int x = 0;  // without xdg-output: side by side
    for ( QWlOutput *o = wl->outputs.first(); o; o = wl->outputs.next() ) {
	QRect r = o->logical;
	if ( !r.isValid() ) {
	    int sc = o->scale > 0 ? o->scale : 1;
	    r = QRect( x, 0, o->mode_w / sc, o->mode_h / sc );
	}
	if ( r.width() <= 0 || r.height() <= 0 )
	    continue;   // (not described yet)
	x = QMAX( x, r.right() + 1 );
	QValueList<QRect>::Iterator it = l.begin();
	while ( it != l.end() && ( (*it).x() < r.x() || ( (*it).x() == r.x() && (*it).y() <= r.y() ) ) )
	    ++it;
	l.insert( it, r );
    }
    return l;
}

// After the events of a dispatch: the layout again if an output changed.
// None left (all unplugged, a lid closed): the last layout stays, as X11's
// root window keeps its size, until one comes back.
static void apply_outputs( bool announce )
{
    if ( !wl->layout_dirty )
	return;
    wl->layout_dirty = FALSE;
    QValueList<QRect> l = output_layout();
    if ( l.isEmpty() || l == wl->screens )
	return;
    WLDBG( "outputs: %d", (int)l.count() );
    wl->screens = l;
    QRect all;
    for ( QValueList<QRect>::ConstIterator it = l.begin(); it != l.end(); ++it )
	all |= *it;
    wl->out_w = all.right() + 1;    // (from 0, 0: the root window of X11)
    wl->out_h = all.bottom() + 1;
    if ( announce && wl->layout_ready && qApp )
	qt_wl_screens_changed();
}

int qt_wl_screens( QRect **rects )
{
    if ( !wl || wl->screens.isEmpty() ) {
	// the internal platform (the host's layout), or nothing known yet
	*rects = new QRect[1];
	(*rects)[0] = QRect( 0, 0, wl ? wl->out_w : 1920, wl ? wl->out_h : 1080 );
	return 1;
    }
    int n = wl->screens.count();
    *rects = new QRect[n];
    int i = 0;
    for ( QValueList<QRect>::ConstIterator it = wl->screens.begin(); it != wl->screens.end(); ++it )
	(*rects)[i++] = *it;
    return n;
}

QSize qt_wl_layout_size()
{
    return wl ? QSize( wl->out_w, wl->out_h ) : QSize( 1920, 1080 );
}

/*
  Screenshots: QPixmap::grabWindow() of the screen (the desktop window) on
  Wayland, through ext-image-copy-capture-v1: each output a session, a
  frame into a wl_shm buffer, the outputs put together at their places in
  the layout.  The objects live on an event queue of their own: waiting
  for the frame dispatches nothing of the application's (no input, no
  configure in the middle of a paint).
*/
struct QWlCapture {
    int w, h;                   // the buffer the compositor wants
    int fmt;                    // a wl_shm format we read (-1: none yet)
    bool done, stopped, ready, failed;
};

static void cap_buffer_size( void *d, ext_image_copy_capture_session_v1 *, uint32_t w, uint32_t h )
{
    QWlCapture *c = (QWlCapture*)d;
    c->w = w; c->h = h;
}
// the 32-bit formats we read: XRGB8888 best, then ARGB8888, then the BGR
// ones (wlroots' GLES2 renderer offers only XBGR8888)
static int cap_format_rank( uint32_t f )
{
    switch ( f ) {
    case WL_SHM_FORMAT_XRGB8888: return 4;
    case WL_SHM_FORMAT_ARGB8888: return 3;
    case WL_SHM_FORMAT_XBGR8888: return 2;
    case WL_SHM_FORMAT_ABGR8888: return 1;
    }
    return 0;
}
static void cap_shm_format( void *d, ext_image_copy_capture_session_v1 *, uint32_t f )
{
    QWlCapture *c = (QWlCapture*)d;
    if ( cap_format_rank( f ) > ( c->fmt < 0 ? 0 : cap_format_rank( c->fmt ) ) )
	c->fmt = f;
}
static void cap_dmabuf_device( void *, ext_image_copy_capture_session_v1 *, wl_array * ) {}
static void cap_dmabuf_format( void *, ext_image_copy_capture_session_v1 *, uint32_t, wl_array * ) {}
static void cap_done( void *d, ext_image_copy_capture_session_v1 * ) { ((QWlCapture*)d)->done = TRUE; }
static void cap_stopped( void *d, ext_image_copy_capture_session_v1 * ) { ((QWlCapture*)d)->stopped = TRUE; }
static const ext_image_copy_capture_session_v1_listener cap_session_listener = {
    cap_buffer_size, cap_shm_format, cap_dmabuf_device, cap_dmabuf_format, cap_done, cap_stopped
};
static void cap_transform( void *, ext_image_copy_capture_frame_v1 *, uint32_t ) {}
static void cap_damage( void *, ext_image_copy_capture_frame_v1 *, int32_t, int32_t, int32_t, int32_t ) {}
static void cap_time( void *, ext_image_copy_capture_frame_v1 *, uint32_t, uint32_t, uint32_t ) {}
static void cap_ready( void *d, ext_image_copy_capture_frame_v1 * ) { ((QWlCapture*)d)->ready = TRUE; }
static void cap_failed( void *d, ext_image_copy_capture_frame_v1 *, uint32_t ) { ((QWlCapture*)d)->failed = TRUE; }
static const ext_image_copy_capture_frame_v1_listener cap_frame_listener = {
    cap_transform, cap_damage, cap_time, cap_ready, cap_failed
};

// dispatches the queue until *flag (or something ends it); FALSE after
// 3 s without an answer
static bool cap_wait( wl_event_queue *q, const bool *flag, const bool *end1, const bool *end2 )
{
    QTime t;
    t.start();
    while ( !*flag && !*end1 && !( end2 && *end2 ) ) {
	if ( wl_display_dispatch_queue_pending( wl->display, q ) < 0 )
	    return FALSE;
	if ( *flag || *end1 || ( end2 && *end2 ) )
	    break;
	while ( wl_display_prepare_read_queue( wl->display, q ) != 0 )
	    wl_display_dispatch_queue_pending( wl->display, q );
	wl_display_flush( wl->display );
	int left = 3000 - t.elapsed();
	if ( left <= 0 ) {
	    wl_display_cancel_read( wl->display );
	    return FALSE;
	}
	pollfd p;
	p.fd = wl_display_get_fd( wl->display );
	p.events = POLLIN;
	if ( poll( &p, 1, left ) <= 0 ) {
	    wl_display_cancel_read( wl->display );
	    continue;
	}
	if ( wl_display_read_events( wl->display ) < 0 )
	    return FALSE;
    }
    return *flag;
}

// one output as an image (its buffer's pixels), or a null image
static QImage capture_output( QWlOutput *o )
{
    QImage img;
    wl_event_queue *q = wl_display_create_queue( wl->display );
    ext_output_image_capture_source_manager_v1 *srcmgr =
	(ext_output_image_capture_source_manager_v1*)wl_proxy_create_wrapper( wl->capsrcmgr );
    ext_image_copy_capture_manager_v1 *capmgr =
	(ext_image_copy_capture_manager_v1*)wl_proxy_create_wrapper( wl->capmgr );
    wl_shm *shm = (wl_shm*)wl_proxy_create_wrapper( wl->shm );
    wl_proxy_set_queue( (wl_proxy*)srcmgr, q );
    wl_proxy_set_queue( (wl_proxy*)capmgr, q );
    wl_proxy_set_queue( (wl_proxy*)shm, q );
    ext_image_capture_source_v1 *src =
	ext_output_image_capture_source_manager_v1_create_source( srcmgr, o->output );
    ext_image_copy_capture_session_v1 *session =
	ext_image_copy_capture_manager_v1_create_session( capmgr, src, 0 );
    QWlCapture c;
    c.w = c.h = 0; c.fmt = -1;
    c.done = c.stopped = c.ready = c.failed = FALSE;
    ext_image_copy_capture_session_v1_add_listener( session, &cap_session_listener, &c );
    if ( cap_wait( q, &c.done, &c.stopped, 0 ) && c.fmt >= 0 && c.w > 0 && c.h > 0 ) {
	int stride = c.w * 4, size = stride * c.h;
	int fd = memfd_create( "qt3-wl-capture", MFD_CLOEXEC );
	void *data = MAP_FAILED;
	if ( fd >= 0 && ftruncate( fd, size ) == 0 )
	    data = mmap( 0, size, PROT_READ|PROT_WRITE, MAP_SHARED, fd, 0 );
	if ( data != MAP_FAILED ) {
	    wl_shm_pool *pool = wl_shm_create_pool( shm, fd, size );
	    wl_buffer *buffer = wl_shm_pool_create_buffer( pool, 0, c.w, c.h, stride, c.fmt );
	    wl_shm_pool_destroy( pool );
	    ext_image_copy_capture_frame_v1 *frame = ext_image_copy_capture_session_v1_create_frame( session );
	    ext_image_copy_capture_frame_v1_add_listener( frame, &cap_frame_listener, &c );
	    ext_image_copy_capture_frame_v1_attach_buffer( frame, buffer );
	    ext_image_copy_capture_frame_v1_damage_buffer( frame, 0, 0, c.w, c.h );
	    ext_image_copy_capture_frame_v1_capture( frame );
	    if ( cap_wait( q, &c.ready, &c.failed, &c.stopped ) ) {
		// XRGB8888/ARGB8888: 0xAARRGGBB in a little-endian word, as
		// a 32-bit QImage; XBGR8888/ABGR8888: 0xAABBGGRR
		const bool bgr = c.fmt == WL_SHM_FORMAT_XBGR8888 || c.fmt == WL_SHM_FORMAT_ABGR8888;
		img.create( c.w, c.h, 32 );
		const uchar *row = (const uchar*)data;
		for ( int y = 0; y < c.h; y++, row += stride ) {
		    const Q_UINT32 *in = (const Q_UINT32*)row;
		    QRgb *out = (QRgb*)img.scanLine( y );
		    if ( bgr )
			for ( int x = 0; x < c.w; x++ ) {
			    const Q_UINT32 p = in[x];
			    out[x] = 0xff000000 | ( p & 0x0000ff00 ) | ( ( p & 0xff ) << 16 ) | ( ( p >> 16 ) & 0xff );
			}
		    else
			for ( int x = 0; x < c.w; x++ )
			    out[x] = in[x] | 0xff000000;
		}
	    }
	    ext_image_copy_capture_frame_v1_destroy( frame );
	    wl_buffer_destroy( buffer );
	    munmap( data, size );
	}
	if ( fd >= 0 )
	    close( fd );
    }
    ext_image_copy_capture_session_v1_destroy( session );
    ext_image_capture_source_v1_destroy( src );
    wl_proxy_wrapper_destroy( srcmgr );
    wl_proxy_wrapper_destroy( capmgr );
    wl_proxy_wrapper_destroy( shm );
    wl_display_roundtrip_queue( wl->display, q );
    wl_event_queue_destroy( q );
    return img;
}

// the part r of the layout (QDesktopWidget's coordinates), the outputs at
// their places, black between them; null without the protocol
QImage qt_wl_grab_screen( const QRect &r )
{
    if ( !wl || !wl->capsrcmgr || !wl->capmgr || !r.isValid() )
	return QImage();
    QImage result( r.width(), r.height(), 32 );
    result.fill( qRgb( 0, 0, 0 ) );
    bool any = FALSE;
    for ( QPtrListIterator<QWlOutput> it( wl->outputs ); it.current(); ++it ) {
	QWlOutput *o = it.current();
	QRect place = o->logical;
	if ( !place.isValid() || !place.intersects( r ) )
	    continue;
	QImage img = capture_output( o );
	if ( img.isNull() )
	    continue;
	if ( img.size() != place.size() )   // a scale: the layout's size
	    img = img.smoothScale( place.width(), place.height() );
	QRect part = place & r;
	for ( int y = part.top(); y <= part.bottom(); y++ ) {
	    const QRgb *in = (const QRgb*)img.scanLine( y - place.y() ) + ( part.x() - place.x() );
	    QRgb *out = (QRgb*)result.scanLine( y - r.y() ) + ( part.x() - r.x() );
	    memcpy( out, in, part.width() * sizeof( QRgb ) );
	}
	any = TRUE;
    }
    return any ? result : QImage();
}

static void registry_global( void *, wl_registry *reg, uint32_t name, const char *iface,
			     uint32_t version )
{
    if ( !strcmp( iface, wl_compositor_interface.name ) )
	wl->compositor = (wl_compositor*)wl_registry_bind( reg, name, &wl_compositor_interface, QMIN( version, 4u ) );
    else if ( !strcmp( iface, wl_shm_interface.name ) )
	wl->shm = (wl_shm*)wl_registry_bind( reg, name, &wl_shm_interface, 1 );
    else if ( !strcmp( iface, xdg_wm_base_interface.name ) ) {
	wl->wmbase = (xdg_wm_base*)wl_registry_bind( reg, name, &xdg_wm_base_interface, QMIN( version, 2u ) );
	xdg_wm_base_add_listener( wl->wmbase, &wm_base_listener, 0 );
    } else if ( !strcmp( iface, wl_seat_interface.name ) && !wl->seat ) {
	wl_seat_version = QMIN( version, 8u );     // 8: axis_value120
	wl->seat = (wl_seat*)wl_registry_bind( reg, name, &wl_seat_interface, wl_seat_version );
	wl_seat_add_listener( wl->seat, &seat_listener, 0 );
    } else if ( !strcmp( iface, wl_output_interface.name ) ) {
	add_output( reg, name, version );
    } else if ( !strcmp( iface, ext_output_image_capture_source_manager_v1_interface.name ) && !wl->capsrcmgr ) {
	wl->capsrcmgr = (ext_output_image_capture_source_manager_v1*)wl_registry_bind( reg, name,
	    &ext_output_image_capture_source_manager_v1_interface, 1 );
    } else if ( !strcmp( iface, ext_image_copy_capture_manager_v1_interface.name ) && !wl->capmgr ) {
	wl->capmgr = (ext_image_copy_capture_manager_v1*)wl_registry_bind( reg, name,
	    &ext_image_copy_capture_manager_v1_interface, 1 );
    } else if ( !strcmp( iface, zxdg_output_manager_v1_interface.name ) && !wl->xoutmgr ) {
	wl->xoutmgr = (zxdg_output_manager_v1*)wl_registry_bind( reg, name, &zxdg_output_manager_v1_interface,
								  QMIN( version, 3u ) );
	for ( QWlOutput *o = wl->outputs.first(); o; o = wl->outputs.next() )
	    watch_xdg_output( o );
    } else if ( !strcmp( iface, zxdg_decoration_manager_v1_interface.name ) )
	wl->decomgr = (zxdg_decoration_manager_v1*)wl_registry_bind( reg, name, &zxdg_decoration_manager_v1_interface, 1 );
    else if ( !strcmp( iface, wp_cursor_shape_manager_v1_interface.name ) &&
	      !getenv( "QT_WAYLAND_NO_CURSOR_SHAPE" ) )
	wl->cursormgr = (wp_cursor_shape_manager_v1*)wl_registry_bind( reg, name, &wp_cursor_shape_manager_v1_interface, 1 );
    else if ( !strcmp( iface, kde3_shell_v1_interface.name ) ) {
	wl_kde3_shell_version = QMIN( version, 4u );
	wl_kde3_shell = (kde3_shell_v1*)wl_registry_bind( reg, name, &kde3_shell_v1_interface,
							   wl_kde3_shell_version );
    }
    else if ( !strcmp( iface, xdg_activation_v1_interface.name ) )
	wl_activation = (xdg_activation_v1*)wl_registry_bind( reg, name, &xdg_activation_v1_interface, 1 );
    else if ( !strcmp( iface, zwp_primary_selection_device_manager_v1_interface.name ) )
	wl_pmgr = (zwp_primary_selection_device_manager_v1*)wl_registry_bind( reg, name, &zwp_primary_selection_device_manager_v1_interface, 1 );
    else if ( !strcmp( iface, wl_data_device_manager_interface.name ) )
	wl->ddm = (wl_data_device_manager*)wl_registry_bind( reg, name, &wl_data_device_manager_interface, QMIN( version, 3u ) );
}
static void registry_remove( void *, wl_registry *, uint32_t name )
{
    remove_output( name );
}
static const wl_registry_listener registry_listener = { registry_global, registry_remove };

/*****************************************************************************
  Event loop: the GLib loop has a source for the display fd
  (qeventloop_x11_glib.cpp); these are its calls into the server
 *****************************************************************************/

static void connection_lost()
{
    qWarning( "Qt/Wayland: lost the connection to the compositor (%s)", strerror( errno ) );
    if ( qApp )
	qApp->exit( 1 );
}

int qt_wl_server_fd()
{
    return wl && wl->display ? wl_display_get_fd( wl->display ) : -1;
}

// The display fd is readable: read and dispatch.
void qt_wl_read_events()
{
    if ( !wl || !wl->display )
	return;
    // -1: events are queued already (a roundtrip read them)
    if ( wl_display_prepare_read( wl->display ) == 0 &&
	 wl_display_read_events( wl->display ) < 0 ) {
	connection_lost();
	return;
    }
    if ( wl_display_dispatch_pending( wl->display ) < 0 ) {
	connection_lost();
	return;
    }
    apply_configures();
    apply_outputs( TRUE );
}

/*****************************************************************************
  The server's entry points
 *****************************************************************************/

void QWSServer::startup( int )
{
    if ( wl )
	return;
    wl_debug = getenv( "QT_WAYLAND_DEBUG" ) != 0;
    if ( getenv( "QT_WAYLAND_DUMP" ) )
	signal( SIGUSR1, dump_signal );
    wl = new QWlDisplay;
    wl->hints.setAutoDelete( TRUE );
    wl->display = WL_INTERNAL ? 0 : wl_display_connect( 0 );
    if ( !wl->display && !WL_INTERNAL )
	qFatal( "Qt/Wayland: cannot connect to the Wayland display (WAYLAND_DISPLAY=%s)",
		getenv( "WAYLAND_DISPLAY" ) ? getenv( "WAYLAND_DISPLAY" ) : "" );
    wl->registry = 0; wl->compositor = 0; wl->shm = 0; wl->wmbase = 0; wl->seat = 0;
    wl->pointer = 0; wl->keyboard = 0; wl->decomgr = 0; wl->cursormgr = 0; wl->shapedev = 0;
    wl->output = 0; wl->out_w = 1920; wl->out_h = 1080; wl->out_scale = 1;
    wl->outputs.setAutoDelete( TRUE );
    wl->xoutmgr = 0; wl->layout_dirty = FALSE; wl->layout_ready = FALSE;
    wl->ptrwin = wl->keywin = wl->grabwin = wl->pending_out = 0; wl->px = wl->py = 0; wl->buttons = wl->mods = 0;
    wl->ptr_serial = wl->input_serial = wl->enter_serial = wl->grab_serial = 0;
    wl->press_serial = 0; wl->dndwin = 0;
    wl->shape = WP_CURSOR_SHAPE_DEVICE_V1_SHAPE_DEFAULT; wl->ctheme = 0; wl->csurface = 0;
    wl->custom = 0;
    wl->ddm = 0; wl->ddev = 0; memset( wl->swallowed, 0, sizeof(wl->swallowed) );
    wl->xkb = xkb_context_new( XKB_CONTEXT_NO_FLAGS );
    wl->keymap = 0; wl->xkbstate = 0; wl->ctable = 0; wl->cstate = 0; wl->repeat_rate = 25; wl->repeat_delay = 600;
    // window ids: never valid XIDs (KDE code hands winId() to Xlib)
    wl->repeat_key = 0; wl->next_id = 0x20000000;
    wl->infos.setAutoDelete( TRUE );
    if ( WL_INTERNAL ) {
	// the host composes: its layout is our virtual screen
	wl->out_w = HOST->screen_width > 0 ? HOST->screen_width : 1920;
	wl->out_h = HOST->screen_height > 0 ? HOST->screen_height : 1080;
	qwsServer = new QWSServer;
	return;
    }
    wl->registry = wl_display_get_registry( wl->display );
    wl_registry_add_listener( wl->registry, &registry_listener, 0 );
    wl_display_roundtrip( wl->display );
    wl_display_roundtrip( wl->display );   // seat caps, output modes
    if ( !wl->compositor || !wl->shm || !wl->wmbase )
	qFatal( "Qt/Wayland: the compositor lacks wl_compositor, wl_shm or xdg_wm_base" );
    // the layout's size: the virtual screen (scaled outputs: logical)
    apply_outputs( FALSE );
    wl->layout_ready = TRUE;
    qwsServer = new QWSServer;
}

struct wl_display *qt_wayland_display()
{
    return wl ? wl->display : 0;
}

void QWSServer::closedown()
{
    if ( !wl )
	return;
    delete repeater; repeater = 0;
    flush_display();
    if ( wl->display )
	wl_display_disconnect( wl->display );
    delete wl; wl = 0;
    delete qwsServer; qwsServer = 0;
}

// The QWS client's commands that do not come as a direct call
void QWSServer::processEventQueue()
{
    if ( !wl )
	return;
    if ( !repeater && qApp ) {
	repeater = new QWlRepeater;
	if ( getenv( "QT_WAYLAND_DUMP" ) )
	    new QWlDumpTimer;
    }
    QPtrQueue<QWSCommand> *q = qt_get_server_queue();
    while ( !q->isEmpty() ) {
	QWSCommand *cmd = q->dequeue();
	switch ( cmd->type ) {
	case QWSCommand::Create: {
	    QWSCreationEvent event;
	    event.simpleData.objectid = wl->next_id++;
	    qt_client_enqueue( &event );
	    break;
	}
	case QWSCommand::RegionName:
	    qwsServer->name_region( (QWSRegionNameCommand*)cmd );
	    break;
	case QWSCommand::AddProperty: {
	    QWSAddPropertyCommand *c = (QWSAddPropertyCommand*)cmd;
	    wl->props.addProperty( c->simpleData.windowid, c->simpleData.property );
	    break;
	}
	case QWSCommand::SetProperty: {
	    QWSSetPropertyCommand *c = (QWSSetPropertyCommand*)cmd;
	    if ( wl->props.setProperty( c->simpleData.windowid, c->simpleData.property,
					c->simpleData.mode, c->data, c->rawLen ) ) {
		QWSPropertyNotifyEvent ev;
		ev.simpleData.window = c->simpleData.windowid;
		ev.simpleData.property = c->simpleData.property;
		ev.simpleData.state = QWSPropertyNotifyEvent::PropertyNewValue;
		qt_client_enqueue( &ev );
	    }
	    break;
	}
	case QWSCommand::RemoveProperty: {
	    QWSRemovePropertyCommand *c = (QWSRemovePropertyCommand*)cmd;
	    wl->props.removeProperty( c->simpleData.windowid, c->simpleData.property );
	    break;
	}
	case QWSCommand::GetProperty: {
	    QWSGetPropertyCommand *c = (QWSGetPropertyCommand*)cmd;
	    char *data = 0; int len = -1;
	    if ( !wl->props.getProperty( c->simpleData.windowid, c->simpleData.property, data, len ) )
		len = -1;
	    QWSPropertyReplyEvent ev;
	    ev.simpleData.window = c->simpleData.windowid;
	    ev.simpleData.property = c->simpleData.property;
	    ev.simpleData.len = len;
	    ev.setData( data, QMAX( len, 0 ) );
	    qt_client_enqueue( &ev );
	    break;
	}
	case QWSCommand::SelectCursor: {
	    QWSSelectCursorCommand *c = (QWSSelectCursorCommand*)cmd;
	    if ( c->simpleData.id > Qt::LastCursor && cursor_images &&
		 cursor_images->find( c->simpleData.id ) )
		set_custom( c->simpleData.id );
	    else
		set_shape( shape_for( c->simpleData.id ) );
	    break;
	}
	case QWSCommand::DefineCursor: {
	    QWSDefineCursorCommand *c = (QWSDefineCursorCommand*)cmd;
	    define_cursor( c->simpleData.id, c->simpleData.width, c->simpleData.height,
			   c->simpleData.hotX, c->simpleData.hotY, c->data, c->rawLen );
	    break;
	}
	default:
	    // identify, grabs, focus, sound, QCop, IM: nothing to do (yet)
	    break;
	}
	delete cmd;
    }
}

/*****************************************************************************
  The internal platform's input (qplatform_p.h): the host's calls, the same
  paths as the wl_pointer and wl_keyboard listeners
 *****************************************************************************/

void qt3_internal_pointer_enter( int id, double x, double y )
{
    if ( !wl || !WL_INTERNAL )
	return;
    enter_window( find_window( id, FALSE ), x, y );
}

void qt3_internal_pointer_motion( double x, double y )
{
    if ( !wl || !WL_INTERNAL )
	return;
    wl->px = x;
    wl->py = y;
    send_mouse( wl->ptrwin );
}

void qt3_internal_pointer_button( int button, int pressed )
{
    if ( !wl || !WL_INTERNAL )
	return;
    int b = button == 1 ? Qt::LeftButton : button == 2 ? Qt::RightButton :
	    button == 3 ? Qt::MidButton : 0;
    if ( !b )
	return;
    if ( pressed )
	wl->buttons |= b;
    else
	wl->buttons &= ~b;
    send_mouse( wl->ptrwin );
}

void qt3_internal_pointer_leave( int id )
{
    if ( !wl || !WL_INTERNAL )
	return;
    QWlWindow *win = find_window( id, FALSE );
    if ( win && win == wl->ptrwin ) {
	wl->ptrwin = 0;
	if ( !wl->buttons )
	    new QWlDeferred( qt_wl_pointer_left );
    }
}

void qt3_internal_pointer_wheel( int delta, int horizontal )
{
    if ( !wl || !WL_INTERNAL )
	return;
    deliver_wheel( delta, horizontal ? 1 : 0 );
}

void qt3_internal_keyboard_keymap( const char *keymap )
{
    if ( !wl || !WL_INTERNAL || !keymap )
	return;
    xkb_keymap *km = xkb_keymap_new_from_string( wl->xkb, keymap, XKB_KEYMAP_FORMAT_TEXT_V1,
						 XKB_KEYMAP_COMPILE_NO_FLAGS );
    if ( !km )
	return;
    if ( wl->xkbstate ) xkb_state_unref( wl->xkbstate );
    if ( wl->keymap ) xkb_keymap_unref( wl->keymap );
    wl->keymap = km;
    wl->xkbstate = xkb_state_new( km );
}

void qt3_internal_keyboard_enter( int id )
{
    if ( !wl || !WL_INTERNAL )
	return;
    QWlWindow *win = find_window( id, FALSE );
    while ( win && win->popup && win->parent )
	win = win->parent;
    wl->keywin = win;
    send_focus( win, TRUE );
}

void qt3_internal_keyboard_leave( int id )
{
    if ( !wl || !WL_INTERNAL )
	return;
    QWlWindow *win = find_window( id, FALSE );
    if ( win && !win->popup ) {
	send_focus( win, FALSE );
	if ( wl->keywin == win )
	    wl->keywin = 0;
    }
}

void qt3_internal_keyboard_key( unsigned int key, int pressed )
{
    if ( !wl || !WL_INTERNAL )
	return;
    // the host repeats keys itself (wlr_keyboard): no repeater here
    send_key( key, pressed, FALSE );
}

void qt3_internal_keyboard_modifiers( unsigned int depressed, unsigned int latched,
				      unsigned int locked, unsigned int group )
{
    if ( !wl || !WL_INTERNAL )
	return;
    keyboard_modifiers( 0, 0, 0, depressed, latched, locked, group );
}
