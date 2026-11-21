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

#include "qwindowsystem_qws.h"
#include "qwsdisplay_qws.h"
#include "qwsregionmanager_qws.h"
#include "qwsproperty_qws.h"
#include "qwsdecoration_qws.h"
#include "qgfx_qws.h"
#include "qapplication.h"
#include "qwidget.h"
#include "qwidgetlist.h"
#include "qobjectlist.h"
#include "qsocketnotifier.h"
#include "qintdict.h"
#include "qptrqueue.h"
#include "qcursor.h"
#include "qevent.h"
#include "qimage.h"
#include <signal.h>

#include <wayland-client.h>
#include <xkbcommon/xkbcommon.h>
#include "xdg-shell-client-protocol.h"
#include "xdg-decoration-unstable-v1-client-protocol.h"
#include "cursor-shape-v1-client-protocol.h"

#include <sys/mman.h>
#include <sys/time.h>
#include <unistd.h>
#include <fcntl.h>
#include <string.h>
#include <stdlib.h>
#include <stdio.h>
#include <errno.h>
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
    QWlBuffer bufs[3];
    wl_callback *frame_cb;
    QString title;

    QWlWindow( int i ) : id( i ), popup( FALSE ), grab( FALSE ), surface( 0 ), xsurface( 0 ),
	toplevel( 0 ), xpopup( 0 ), deco( 0 ), parent( 0 ), mem( 0 ), mw( 0 ), mh( 0 ),
	mapped( FALSE ), configured( FALSE ), dirty( FALSE ), frame_pending( FALSE ),
	cfg_serial( 0 ), need_ack( FALSE ), cfg_w( 0 ), cfg_h( 0 ), cfg_pending( FALSE ),
	maximized( FALSE ), activated( FALSE ), resizing( FALSE ), frame_cb( 0 )
    { memset( bufs, 0, sizeof(bufs) ); }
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
    wl_output *output;
    int out_w, out_h, out_scale;

    QIntDict<QWlWindow> windows;
    QWlWindow *ptrwin, *keywin;
    double px, py;
    int buttons;                // Qt button state
    int mods;                   // Qt modifier state (ShiftButton...)
    uint ptr_serial, input_serial, enter_serial;
    uint shape;                 // current cursor shape
    xkb_context *xkb;
    xkb_keymap *keymap;
    xkb_state *xkbstate;
    int repeat_rate, repeat_delay;
    uint repeat_key;
    int next_id;
    QWSPropertyManager props;
    QPtrList<QWSInternalWindowInfo> infos;
};

static QWlDisplay *wl = 0;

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
    bool supportsDepth( int dd ) const { return dd == 32; }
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

static bool create_buffer( QWlBuffer &b, int w, int h )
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
    b.buffer = wl_shm_pool_create_buffer( pool, 0, w, h, stride, WL_SHM_FORMAT_XRGB8888 );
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

class QWlCloser : public QObject
{
public:
    QWlCloser( int i ) : id( i ) { startTimer( 0 ); }
    int id;
protected:
    void timerEvent( QTimerEvent * ) {
	QWidget *w = QWidget::find( (WId)id );
	if ( w )
	    w->close();
	delete this;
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

class QWlMover : public QObject
{
public:
    QWlMover( int i, const QPoint &d ) : id( i ), delta( d ) { startTimer( 0 ); }
    int id; QPoint delta;
protected:
    void timerEvent( QTimerEvent * ) {
	QWidget *w = QWidget::find( (WId)id );
	if ( w && w->isVisible() ) {
	    wl_internal_move = TRUE;
	    w->move( w->pos() + delta );
	    wl_internal_move = FALSE;
	}
	delete this;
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

static void resize_backing( QWlWindow *win, int w, int h )
{
    if ( w == win->mw && h == win->mh && win->mem )
	return;
    uchar *mem = (uchar*)calloc( (size_t)w * h, 4 );
    if ( win->mem ) {
	// keep what is there until it is painted again
	int cw = QMIN( w, win->mw ), ch = QMIN( h, win->mh );
	for ( int y = 0; y < ch; y++ )
	    memcpy( mem + y*w*4, win->mem + y*win->mw*4, cw*4 );
	free( win->mem );
    }
    win->mem = mem;
    win->mw = w;
    win->mh = h;
    win->dirty = TRUE;
}

// The window a popup is placed in: the parent widget's top-level, else the
// active popup, else the active window
static QWlWindow *popup_parent( QWidget *w )
{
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

static void map_window( QWlWindow *win, QWidget *w )
{
    win->surface = wl_compositor_create_surface( wl->compositor );
    wl_surface_set_user_data( win->surface, win );
    win->xsurface = xdg_wm_base_get_xdg_surface( wl->wmbase, win->surface );
    xdg_surface_add_listener( win->xsurface, &xsurface_listener, win );
    bool popup = w && ( w->testWFlags( Qt::WType_Popup ) ||
			( w->testWFlags( Qt::WStyle_Tool ) &&
			  !w->testWFlags( Qt::WStyle_NormalBorder ) &&
			  !w->testWFlags( Qt::WStyle_DialogBorder ) ) );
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
	if ( w->testWFlags( Qt::WType_Popup ) && wl->input_serial ) {
	    xdg_popup_grab( win->xpopup, wl->seat, wl->input_serial );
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
	if ( w && w->parentWidget() ) {
	    QWlWindow *pw = find_window( w->parentWidget()->topLevelWidget()->winId(), FALSE );
	    if ( pw && pw->toplevel )
		xdg_toplevel_set_parent( win->toplevel, pw->toplevel );
	}
	if ( w ) {
	    // limits of the surface = limits of the widget plus the frame
	    int fw = win->rect.width() - w->width(), fh = win->rect.height() - w->height();
	    QSize mn = w->minimumSize(), mx = w->maximumSize();
	    xdg_toplevel_set_min_size( win->toplevel, QMAX( mn.width(), 1 ) + fw,
				       QMAX( mn.height(), 1 ) + fh );
	    if ( mx.width() < QWIDGETSIZE_MAX || mx.height() < QWIDGETSIZE_MAX )
		xdg_toplevel_set_max_size( win->toplevel,
		    mx.width() < QWIDGETSIZE_MAX ? mx.width() + fw : 0,
		    mx.height() < QWIDGETSIZE_MAX ? mx.height() + fh : 0 );
	}
	if ( wl->decomgr ) {
	    // we draw the frame (QWSManager): ask for client side
	    win->deco = zxdg_decoration_manager_v1_get_toplevel_decoration( wl->decomgr, win->toplevel );
	    zxdg_toplevel_decoration_v1_set_mode( win->deco, ZXDG_TOPLEVEL_DECORATION_V1_MODE_CLIENT_SIDE );
	}
	WLDBG( "map toplevel %d %dx%d", win->id, win->mw, win->mh );
    }
    wl_surface_commit( win->surface );     // no buffer: asks for the first configure
    win->mapped = TRUE;
    win->configured = FALSE;
    wl_display_flush( wl->display );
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
    if ( wl->keywin == win ) wl->keywin = 0;
    if ( win->frame_cb ) { wl_callback_destroy( win->frame_cb ); win->frame_cb = 0; }
    if ( win->deco ) { zxdg_toplevel_decoration_v1_destroy( win->deco ); win->deco = 0; }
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
    wl_display_flush( wl->display );
}

static void send_region( int id, const QRegion &exposed )
{
    QWSRegionModifiedEvent event;
    event.simpleData.window = id;
    event.simpleData.nrectangles = exposed.rects().count();
    event.simpleData.is_ack = TRUE;
    event.setData( (char *)exposed.rects().data(),
		   exposed.rects().count() * sizeof(QRect), FALSE );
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
    win->rect = br;
    resize_backing( win, br.width(), br.height() );
    rm->set( idx, region );
    rm->commit();
    if ( !win->mapped ) {
	map_window( win, w );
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
    if ( win->popup && win->mapped && !wl_internal_move ) {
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

void QWSServer::request_focus( const QWSRequestFocusCommand * )
{
    // Wayland gives the focus, a client cannot take it (xdg-activation is
    // the way for a new window); the focus events come from wl_keyboard.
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

QGfx *qt_wl_widget_gfx( const QWidget *tlw, QPoint *origin )
{
    if ( !wl )
	return 0;
    QWlWindow *win = find_window( tlw->winId(), FALSE );
    if ( !win || !win->mem )
	return 0;
    *origin = win->rect.topLeft();
    win->dirty = TRUE;
    return qt_screen->createGfx( win->mem, win->mw, win->mh, 32, win->mw * 4 );
}

static void commit_window( QWlWindow *win )
{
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
	// surface = widget + frame (QWSManager decoration)
	int fw = win->rect.width() - w->width();
	int fh = win->rect.height() - w->height();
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
    wl_display_flush( wl->display );
}

/*****************************************************************************
  Frame actions (QWSManager)
 *****************************************************************************/

void qt_wl_begin_move( QWidget *tlw )
{
    QWlWindow *win = find_window( tlw->winId(), FALSE );
    if ( win && win->toplevel )
	xdg_toplevel_move( win->toplevel, wl->seat, wl->ptr_serial );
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
    default: return WP_CURSOR_SHAPE_DEVICE_V1_SHAPE_DEFAULT;
    }
}

static void set_shape( uint shape )
{
    wl->shape = shape;
    if ( wl->shapedev && wl->enter_serial )
	wp_cursor_shape_device_v1_set_shape( wl->shapedev, wl->enter_serial, shape );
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

static void pointer_enter( void *, wl_pointer *, uint32_t serial, wl_surface *s,
			   wl_fixed_t x, wl_fixed_t y )
{
    wl->enter_serial = serial;
    wl->ptrwin = s ? (QWlWindow*)wl_surface_get_user_data( s ) : 0;
    wl->px = wl_fixed_to_double( x );
    wl->py = wl_fixed_to_double( y );
    set_shape( wl->shape ? wl->shape : (uint)WP_CURSOR_SHAPE_DEVICE_V1_SHAPE_DEFAULT );
    send_mouse( wl->ptrwin );
}
static void pointer_leave( void *, wl_pointer *, uint32_t, wl_surface * )
{
    wl->ptrwin = 0;
}
static void pointer_motion( void *, wl_pointer *, uint32_t, wl_fixed_t x, wl_fixed_t y )
{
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
    wl->ptr_serial = serial;
    if ( state == WL_POINTER_BUTTON_STATE_PRESSED ) {
	wl->buttons |= b;
	wl->input_serial = serial;
    } else {
	wl->buttons &= ~b;
    }
    send_mouse( wl->ptrwin );
}

class QWlWheel : public QObject
{
public:
    QWlWheel( int i, const QPoint &g, int d, int s ) : id( i ), gp( g ), delta( d ), state( s )
    { startTimer( 0 ); }
    int id; QPoint gp; int delta, state;
protected:
    void timerEvent( QTimerEvent * ) {
	QWidget *tlw = QWidget::find( (WId)id );
	QWidget *w = tlw ? tlw->childAt( tlw->mapFromGlobal( gp ), TRUE ) : 0;
	if ( !w ) w = tlw;
	while ( w ) {
	    QWheelEvent e( w->mapFromGlobal( gp ), gp, delta, state );
	    QApplication::sendEvent( w, &e );
	    if ( e.isAccepted() || w->isTopLevel() )
		break;
	    w = w->parentWidget();
	}
	delete this;
    }
};

static void pointer_axis( void *, wl_pointer *, uint32_t, uint32_t axis, wl_fixed_t value )
{
    // QWS has no wheel event: deliver a QWheelEvent to the widget under
    // the pointer directly (outside the listener)
    if ( !wl->ptrwin || axis != WL_POINTER_AXIS_VERTICAL_SCROLL )
	return;
    QPoint gp( wl->ptrwin->rect.x() + (int)wl->px, wl->ptrwin->rect.y() + (int)wl->py );
    int delta = wl_fixed_to_double( value ) > 0 ? -120 : 120;
    new QWlWheel( wl->ptrwin->id, gp, delta, wl->buttons | wl->mods );
}
static void pointer_frame( void *, wl_pointer * ) {}
static void pointer_axis_source( void *, wl_pointer *, uint32_t ) {}
static void pointer_axis_stop( void *, wl_pointer *, uint32_t, uint32_t ) {}
static void pointer_axis_discrete( void *, wl_pointer *, uint32_t, int32_t ) {}
static const wl_pointer_listener pointer_listener = {
    pointer_enter, pointer_leave, pointer_motion, pointer_button, pointer_axis,
    pointer_frame, pointer_axis_source, pointer_axis_stop, pointer_axis_discrete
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
	return u < 0x1000 ? u : Qt::Key_unknown;
    }
    return Qt::Key_unknown;
}

static void send_key( uint32_t key, bool press, bool repeat )
{
    if ( !wl->xkbstate || !wl->keywin )
	return;
    xkb_keycode_t kc = key + 8;
    xkb_keysym_t sym = xkb_state_key_get_one_sym( wl->xkbstate, kc );
    uint unicode = xkb_state_key_get_utf32( wl->xkbstate, kc );
    if ( unicode > 0xffff ) unicode = 0;      // QWS key events carry UCS-2
    if ( (wl->mods & Qt::ControlButton) && unicode < 0x20 ) {
	// Ctrl+letter: Qt wants the letter (shortcuts), xkb gives the control code
	xkb_keysym_t ls = xkb_keysym_to_lower( sym );
	if ( ls >= 'a' && ls <= 'z' ) unicode = ls;
    }
    QWSKeyEvent event;
    event.simpleData.window = wl->keywin->id;
    event.simpleData.unicode = (ushort)unicode;
    event.simpleData.keycode = (ushort)qt_key_for( sym, unicode );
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
    send_focus( win, TRUE );
}
static void keyboard_leave( void *, wl_keyboard *, uint32_t, wl_surface *s )
{
    QWlWindow *win = s ? (QWlWindow*)wl_surface_get_user_data( s ) : 0;
    wl->repeat_key = 0;
    if ( repeater ) repeater->stop();
    if ( win && !win->popup ) {
	send_focus( win, FALSE );
	if ( wl->keywin == win )
	    wl->keywin = 0;
    }
}
static void keyboard_key( void *, wl_keyboard *, uint32_t serial, uint32_t, uint32_t key,
			  uint32_t state )
{
    bool press = state == WL_KEYBOARD_KEY_STATE_PRESSED;
    if ( press )
	wl->input_serial = serial;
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
    if ( (caps & WL_SEAT_CAPABILITY_KEYBOARD) && !wl->keyboard ) {
	wl->keyboard = wl_seat_get_keyboard( seat );
	wl_keyboard_add_listener( wl->keyboard, &keyboard_listener, 0 );
    }
}
static void seat_name( void *, wl_seat *, const char * ) {}
static const wl_seat_listener seat_listener = { seat_caps, seat_name };

static void output_geometry( void *, wl_output *, int32_t, int32_t, int32_t, int32_t, int32_t,
			     const char *, const char *, int32_t ) {}
static void output_mode( void *, wl_output *, uint32_t flags, int32_t w, int32_t h, int32_t )
{
    if ( flags & WL_OUTPUT_MODE_CURRENT ) {
	wl->out_w = w;
	wl->out_h = h;
    }
}
static void output_done( void *, wl_output * ) {}
static void output_scale( void *, wl_output *, int32_t s ) { wl->out_scale = s; }
static void output_name( void *, wl_output *, const char * ) {}
static void output_desc( void *, wl_output *, const char * ) {}
static const wl_output_listener output_listener = {
    output_geometry, output_mode, output_done, output_scale, output_name, output_desc
};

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
	wl->seat = (wl_seat*)wl_registry_bind( reg, name, &wl_seat_interface, QMIN( version, 5u ) );
	wl_seat_add_listener( wl->seat, &seat_listener, 0 );
    } else if ( !strcmp( iface, wl_output_interface.name ) && !wl->output ) {
	wl->output = (wl_output*)wl_registry_bind( reg, name, &wl_output_interface, QMIN( version, 4u ) );
	wl_output_add_listener( wl->output, &output_listener, 0 );
    } else if ( !strcmp( iface, zxdg_decoration_manager_v1_interface.name ) )
	wl->decomgr = (zxdg_decoration_manager_v1*)wl_registry_bind( reg, name, &zxdg_decoration_manager_v1_interface, 1 );
    else if ( !strcmp( iface, wp_cursor_shape_manager_v1_interface.name ) )
	wl->cursormgr = (wp_cursor_shape_manager_v1*)wl_registry_bind( reg, name, &wp_cursor_shape_manager_v1_interface, 1 );
}
static void registry_remove( void *, wl_registry *, uint32_t ) {}
static const wl_registry_listener registry_listener = { registry_global, registry_remove };

/*****************************************************************************
  Event loop: the display fd as a socket notifier (no moc needed: the
  notifier receives QEvent::SockAct itself)
 *****************************************************************************/

class QWlNotifier : public QSocketNotifier
{
public:
    QWlNotifier( int fd ) : QSocketNotifier( fd, QSocketNotifier::Read ) {}
    bool event( QEvent *e ) {
	if ( e->type() != QEvent::SockAct )
	    return QSocketNotifier::event( e );
	if ( wl_display_dispatch( wl->display ) < 0 ) {
	    qWarning( "Qt/Wayland: lost the connection to the compositor (%s)", strerror( errno ) );
	    qApp->exit( 1 );
	    return TRUE;
	}
	apply_configures();
	return TRUE;
    }
};
static QWlNotifier *notifier = 0;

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
    wl->display = wl_display_connect( 0 );
    if ( !wl->display )
	qFatal( "Qt/Wayland: cannot connect to the Wayland display (WAYLAND_DISPLAY=%s)",
		getenv( "WAYLAND_DISPLAY" ) ? getenv( "WAYLAND_DISPLAY" ) : "" );
    wl->registry = 0; wl->compositor = 0; wl->shm = 0; wl->wmbase = 0; wl->seat = 0;
    wl->pointer = 0; wl->keyboard = 0; wl->decomgr = 0; wl->cursormgr = 0; wl->shapedev = 0;
    wl->output = 0; wl->out_w = 1920; wl->out_h = 1080; wl->out_scale = 1;
    wl->ptrwin = wl->keywin = 0; wl->px = wl->py = 0; wl->buttons = wl->mods = 0;
    wl->ptr_serial = wl->input_serial = wl->enter_serial = 0; wl->shape = 0;
    wl->xkb = xkb_context_new( XKB_CONTEXT_NO_FLAGS );
    wl->keymap = 0; wl->xkbstate = 0; wl->repeat_rate = 25; wl->repeat_delay = 600;
    wl->repeat_key = 0; wl->next_id = 1;
    wl->infos.setAutoDelete( TRUE );
    wl->registry = wl_display_get_registry( wl->display );
    wl_registry_add_listener( wl->registry, &registry_listener, 0 );
    wl_display_roundtrip( wl->display );
    wl_display_roundtrip( wl->display );   // seat caps, output modes
    if ( !wl->compositor || !wl->shm || !wl->wmbase )
	qFatal( "Qt/Wayland: the compositor lacks wl_compositor, wl_shm or xdg_wm_base" );
    if ( wl->out_scale > 1 ) {
	wl->out_w /= wl->out_scale;
	wl->out_h /= wl->out_scale;
    }
    qwsServer = new QWSServer;
}

void QWSServer::closedown()
{
    if ( !wl )
	return;
    delete notifier; notifier = 0;
    delete repeater; repeater = 0;
    wl_display_flush( wl->display );
    wl_display_disconnect( wl->display );
    delete wl; wl = 0;
    delete qwsServer; qwsServer = 0;
}

// The QWS client's commands that do not come as a direct call
void QWSServer::processEventQueue()
{
    if ( !wl )
	return;
    if ( !notifier && qApp ) {
	notifier = new QWlNotifier( wl_display_get_fd( wl->display ) );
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
	    set_shape( shape_for( c->simpleData.id ) );
	    break;
	}
	default:
	    // identify, grabs, focus, sound, QCop, IM: nothing to do (yet)
	    break;
	}
	delete cmd;
    }
}
