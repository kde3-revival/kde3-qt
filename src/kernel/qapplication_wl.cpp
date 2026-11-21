/****************************************************************************
**
** Qt3 with the platform chosen at run time: the Wayland back end of
** QApplication (start-up, clean-up, the QWS display and its in-process
** "server" connection).  Ported from qapplication_qws.cpp of the
** wayland-proto branch onto the X11 class layout: the public ABI is the
** X11 one, so the X11 statics of QPaintDevice are filled with a fake
** TrueColor 32 bpp screen (DPI 96): X11 code that only reads them (QColor,
** font sizes, depth checks in applications) keeps working; only the
** Display stays NULL.  XRender is off.
**
** This file is part of the kde3-revival Qt fork; GPL v2 or v3.
**
****************************************************************************/

#include "qplatformdefs.h"
#include "qapplication.h"
#include "private/qapplication_p.h"
#include "qwidget.h"
#include "qpaintdevice.h"
#include "qcolor.h"
#include "qfont.h"
#include "qcursor.h"
#include "qpainter.h"
#include "qpixmapcache.h"
#include "qptrqueue.h"
#include "qvaluelist.h"
#include "qguardedptr.h"
#include "qbitmap.h"
#include "qdatetime.h"
#include "qwsevent_qws.h"
#include "qwscommand_qws.h"
#include "qwsproperty_qws.h"
#include "qgfx_qws.h"
#include "qwsregionmanager_qws.h"
#include "qwindowsystem_qws.h"
#include "qwsdisplay_qws.h"
#include "qplatform_p.h"
#if defined(QT_THREAD_SUPPORT)
#include "qthread.h"
#endif

#include <X11/Xlib.h>
#include <X11/Xutil.h>
#include <wayland-client.h>
#include <stdlib.h>
#include <string.h>
#include <locale.h>

extern bool qt_use_xrender;			// qapplication_x11.cpp
extern bool qt_is_gui_used;			// qapplication.cpp

/*****************************************************************************
  QWS display (one process: the "server" is qwindowsystem_wayland.cpp)
 *****************************************************************************/

const int qwsSharedRamSize = 100 * 1024;

extern void qt_setMaxWindowRect( const QRect &r );	// qapplication.cpp
static bool servermaxrect = FALSE;			// set to TRUE once

bool qws_screen_is_interlaced = FALSE;
bool qws_sw_cursor = FALSE;
const char *qws_display_spec = ":0";
int qws_display_id = 0;
int qws_client_id = 0;
int *qt_last_x = 0;
int *qt_last_y = 0;
WId qt_last_cursor = 0xffffffff;
QWidget *qt_pressGrab = 0;
QWidget *qt_mouseGrb = 0;
bool qws_overrideCursor = FALSE;
QWSDisplay *qt_fbdpy = 0;			// QWS `display'
static const char *wl_appName = 0;		// application name (identify)
#define appName wl_appName

static void setMaxWindowRect( const QRect &r )
{
    QRect tr = qt_screen->mapFromDevice( r,
	qt_screen->mapToDevice( QSize( qt_screen->width(), qt_screen->height() ) ) );
    qt_setMaxWindowRect( tr );
}

static QPtrQueue<QWSEvent> incoming;
static QPtrQueue<QWSCommand> outgoing;
void qt_client_enqueue(const QWSEvent *event )
{
    QWSEvent *copy = QWSEvent::factory( event->type );
    copy->copyFrom( event );
    incoming.enqueue( copy );
}

QPtrQueue<QWSCommand> *qt_get_server_queue()
{
    return &outgoing;
}

void qt_server_enqueue( const QWSCommand *command )
{
    QWSCommand *copy = QWSCommand::factory( command->type );
    copy->copyFrom( command );
    outgoing.enqueue( copy );
}

class QWSDisplay::Data {
public:
    Data()
    {
	init();
    }

    ~Data()
    {
	delete rgnMan; rgnMan = 0;
	free( sharedRam ); sharedRam = 0;
	qt_screen->disconnect();
	delete qt_screen; qt_screen = 0;
    }

    void flush()
    {
    }

    //####public data members

    QWSRegionManager *rgnMan;
    uchar *sharedRam;
    int sharedRamSize;

private:
    QPtrList<QWSEvent> queue;

    QWSConnectedEvent* connected_event;
    QWSMouseEvent* mouse_event;
    QWSRegionModifiedEvent *region_event;
    QWSRegionModifiedEvent *region_ack;
    QPoint region_offset;
    int region_offset_window;
    QWSEvent* current_event;
    QValueList<int> unused_identifiers;
    int mouse_event_count;
    void (*mouseFilter)(QWSMouseEvent *);

    enum { VariableEvent=-1 };
public:
    bool queueNotEmpty()
    {
	return mouse_event||region_event||queue.count() > 0;
    }
    QWSEvent *dequeue()
    {
	QWSEvent *r;
	if ( queue.count() ) {
	    r = queue.first(); queue.removeFirst();
	} else if ( mouse_event ) {
	    r = mouse_event;
	    mouse_event = 0;
	    mouse_event_count = 0;
	} else {
	    r = region_event;
	    region_event = 0;
	}
	return r;
    }

    QWSEvent *peek() {
	return queue.first();
    }
    bool directServerConnection() { return TRUE; }
    void fillQueue();
    void waitForConnection();
    void waitForRegionAck();
    void waitForCreation();
    void offsetPendingExpose( int, const QPoint & );
    void translateExpose( QWSRegionModifiedEvent *re, const QPoint &p )
    {
	for ( int i = 0; i < re->simpleData.nrectangles; i++ )
	    re->rectangles[i].moveBy(p.x(), p.y());
    }
    void init();
    void create()
    {
	QWSCreateCommand cmd;
	    qt_server_enqueue( &cmd );
    }

    void sendCommand( QWSCommand & cmd )
    {
	    qt_server_enqueue( &cmd );
    }


    QWSEvent *readMore();



    int takeId()
    {
	// top up bag
	create();
	if ( !unused_identifiers.count() ) {
	    // We have to wait!
	    for (int o=0; o<30; o++)
		create();
	    waitForCreation();
	}
	QValueList<int>::Iterator head = unused_identifiers.begin();
	int i = *head;
	unused_identifiers.remove(head);
	return i;
    }

    void setMouseFilter( void (*filter)(QWSMouseEvent*) )
    {
	mouseFilter = filter;
    }
};

void QWSDisplay::Data::init()
{
    connected_event = 0;
    region_ack = 0;
    mouse_event = 0;
    region_event = 0;
    region_offset_window = 0;
    current_event = 0;
    mouse_event_count = 0;
    mouseFilter = 0;

    sharedRamSize = qwsSharedRamSize;

    {
	// the in-process server
	QScreen *s = qt_get_screen( qws_display_id, qws_display_spec );
	sharedRamSize += s->memoryNeeded(qws_display_spec);

	sharedRam=(uchar *)malloc(sharedRamSize);
	// Need to zero index count at end of block, might as well zero
	// the rest too
	memset(sharedRam,0,sharedRamSize);

	QWSIdentifyCommand cmd;
	cmd.setId(appName);
	qt_server_enqueue( &cmd );
    }
    setMaxWindowRect(QRect(0,0,qt_screen->width(),qt_screen->height()));
    int mouseoffset = 0;

    // Allow some memory for the graphics driver too
    //### Note that sharedRamSize() has side effects; it must be called
    //### once, and only once, and before initDevice()
    sharedRamSize -= qt_screen->sharedRamSize(sharedRam+sharedRamSize);

    {
	//QWS server process
	qt_screen->initDevice();
    }


    sharedRamSize -= mouseoffset;
    sharedRamSize -= sizeof(int);
    qt_last_x = (int *)(sharedRam + sharedRamSize);
    sharedRamSize -= sizeof(int);
    qt_last_y = (int *)(sharedRam + sharedRamSize);

    // the font glyph cache (QMemoryManager) of QWS is not used: fonts
    // come from the X11 font engine classes (runtime-platform step 5)
    rgnMan = new QWSRegionManager( QString::null, 0 );
}


QWSEvent* QWSDisplay::Data::readMore()
{
    return incoming.dequeue();
}


void QWSDisplay::Data::fillQueue()
{
    QWSServer::processEventQueue();
    QWSEvent *e = readMore();
    while ( e ) {
	if ( e->type == QWSEvent::Connected ) {
	    connected_event = (QWSConnectedEvent *)e;
	    return;
	} else if ( e->type == QWSEvent::Creation ) {
	    QWSCreationEvent *ce = (QWSCreationEvent*)e;
	    unused_identifiers.append(ce->simpleData.objectid);
	    delete e;
	} else if ( e->type == QWSEvent::Mouse ) {
	    if ( !qt_screen ) {
		delete e;
	    } else {
		QWSMouseEvent *me = (QWSMouseEvent*)e;
		if ( mouseFilter )
		    mouseFilter(me);
		if ( mouse_event ) {
		    if ( (mouse_event->window() != e->window ()
			  || mouse_event->simpleData.state !=
			  me->simpleData.state )) {
			queue.append( mouse_event );
			mouse_event_count = 0;
		    } else if ( mouse_event_count == 1 ) {
			// make sure the position of the press is not
			// compressed away.
			queue.append( mouse_event );
		    } else {
			delete mouse_event;
		    }
		}
		QSize s( qt_screen->deviceWidth(), qt_screen->deviceHeight() );
		QPoint p(me->simpleData.x_root, me->simpleData.y_root);
		p = qt_screen->mapFromDevice( p, s );
		me->simpleData.x_root = p.x();
		me->simpleData.y_root = p.y();
		mouse_event = me;
		mouse_event_count++;
	    }
	} else if ( e->type == QWSEvent::RegionModified ) {
	    QWSRegionModifiedEvent *re = (QWSRegionModifiedEvent *)e;
	    if ( re->simpleData.is_ack ) {
		region_ack = re;
		region_offset = QPoint();
		region_offset_window = 0;
	    } else {
		if ( region_offset_window == re->window() && !region_offset.isNull() ) {
//		    qDebug( "Rgn Adjust a %d, %d", region_offset.x(), region_offset.y() );
		    translateExpose( re, region_offset );
		}
		if ( (!region_event || re->window() == region_event->window() ) ) {
		    if ( region_event ) {
			QRegion r1;
			r1.setRects( re->rectangles, re->simpleData.nrectangles );
			QRegion r2;
			r2.setRects( region_event->rectangles,
				region_event->simpleData.nrectangles );
			QRegion ur( r1 + r2 );
			region_event->setData( (char *)ur.rects().data(),
				ur.rects().count() * sizeof(QRect), TRUE );
			region_event->simpleData.nrectangles = ur.rects().count();
			delete e;
		    } else {
			region_event = re;
		    }
		} else {
		    queue.append(e);
		}
	    }
	} else if ( e->type==QWSEvent::MaxWindowRect && !servermaxrect && qt_screen ) {
	    // Process this ASAP, in case new widgets are created (startup)
	    servermaxrect=TRUE;
	    setMaxWindowRect(((QWSMaxWindowRectEvent*)e)->simpleData.rect);
	    delete e;
	} else {
	    queue.append(e);
	}
	e = readMore();
    }
}

void QWSDisplay::Data::offsetPendingExpose( int window, const QPoint &offset )
{
    if ( offset.isNull() )
	return;

    region_offset = offset;
    region_offset_window = window;

    QListIterator<QWSEvent> it(queue);
    for ( ; it.current(); ++it ) {
	QWSEvent *e = it.current();
	if ( e->type == QWSEvent::RegionModified ) {
	    QWSRegionModifiedEvent *re = (QWSRegionModifiedEvent *)e;
	    if ( !re->simpleData.is_ack && region_offset_window == re->window() ) {
//		qDebug( "Rgn Adjust b %d, %d", region_offset.x(), region_offset.y() );
		translateExpose( re, region_offset );
	    }
	}
    }

    if ( region_event && region_offset_window == region_event->window() ) {
//	qDebug( "Rgn Adjust c %d, %d", region_offset.x(), region_offset.y() );
	translateExpose( region_event, region_offset );
    }
}


void QWSDisplay::Data::waitForConnection()
{
    fillQueue();
    if ( connected_event )
	return;
    qWarning("No Qt/Embedded server appears to be running.");
    qWarning("If you want to run this program as a server,");
    qWarning("add the \"-qws\" command-line option.");
    exit(1);
}


void QWSDisplay::Data::waitForRegionAck()
{
    for (;;) {
	fillQueue();
	if ( region_ack )
	    break;
    }
    queue.prepend(region_ack);
    region_ack = 0;
}

void QWSDisplay::Data::waitForCreation()
{
    fillQueue();
    while ( unused_identifiers.count() == 0 ) {
	fillQueue();
    }
}


/*!
    \class QWSDisplay qwsdisplay_qws.h
    \brief The QWSDisplay class provides a display for QWS; it is an internal class.
    \internal
*/

QWSDisplay::QWSDisplay()
{
    d = new Data;
}

QWSDisplay::~QWSDisplay()
{
    delete d;
}

QGfx * QWSDisplay::screenGfx()
{
    return qt_screen->screenGfx();
}

QWSRegionManager *QWSDisplay::regionManager() const
{
    return d->rgnMan;
}

bool QWSDisplay::eventPending() const
{
    d->fillQueue();
    return d->queueNotEmpty();
}


/*
  Caller must delete return value!
 */
QWSEvent*  QWSDisplay::getEvent()
{
    d->fillQueue();
    Q_ASSERT(d->queueNotEmpty());
    QWSEvent* e = d->dequeue();

    return e;
}

uchar* QWSDisplay::frameBuffer() const { return qt_screen->base(); }
int QWSDisplay::width() const { return qt_screen->width(); }
int QWSDisplay::height() const { return qt_screen->height(); }
int QWSDisplay::depth() const { return qt_screen->depth(); }
int QWSDisplay::pixmapDepth() const { return qt_screen->pixmapDepth(); }
bool QWSDisplay::supportsDepth(int d) const { return qt_screen->supportsDepth(d); }
uchar *QWSDisplay::sharedRam() const { return d->sharedRam; }
int QWSDisplay::sharedRamSize() const { return d->sharedRamSize; }


void QWSDisplay::addProperty( int winId, int property )
{
    QWSAddPropertyCommand cmd;
    cmd.simpleData.windowid = winId;
    cmd.simpleData.property = property;
    d->sendCommand( cmd );
}

void QWSDisplay::setProperty( int winId, int property, int mode, const QByteArray &data )
{
    QWSSetPropertyCommand cmd;
    cmd.simpleData.windowid = winId;
    cmd.simpleData.property = property;
    cmd.simpleData.mode = mode;
    cmd.setData( data.data(), data.size() );
    d->sendCommand( cmd );
}

void QWSDisplay::setProperty( int winId, int property, int mode,
			      const char * data )
{
    QWSSetPropertyCommand cmd;
    cmd.simpleData.windowid = winId;
    cmd.simpleData.property = property;
    cmd.simpleData.mode = mode;
    cmd.setData( (char *)data, strlen(data) );
    d->sendCommand( cmd );
}


void QWSDisplay::removeProperty( int winId, int property )
{
    QWSRemovePropertyCommand cmd;
    cmd.simpleData.windowid = winId;
    cmd.simpleData.property = property;
    d->sendCommand( cmd );
}

/*
    It is the caller's responsibility to delete[] \a data.
 */
bool QWSDisplay::getProperty( int winId, int property, char *&data, int &len )
{
    QWSGetPropertyCommand cmd;
    cmd.simpleData.windowid = winId;
    cmd.simpleData.property = property;
    d->sendCommand( cmd );

    getPropertyLen = -2;
    getPropertyData = 0;

    while ( getPropertyLen == -2 )
	qApp->processEvents(); //########## USE an ACK event instead. That's dangerous!

    len = getPropertyLen;
    data = getPropertyData;

    getPropertyLen = -2;
    getPropertyData = 0;

    return len != -1;
}

void QWSDisplay::setAltitude(int winId, int alt, bool fixed )
{
    QWSChangeAltitudeCommand cmd;
    cmd.simpleData.windowid = winId;
    cmd.simpleData.altitude = alt;
    cmd.simpleData.fixed = fixed;
    if ( d->directServerConnection() ) {
	qwsServer->set_altitude( &cmd );
    } else {
	d->sendCommand( cmd );
    }
    d->waitForRegionAck();
}

void QWSDisplay::requestFocus(int winId, bool get)
{
    QWSRequestFocusCommand cmd;
    cmd.simpleData.windowid = winId;
    cmd.simpleData.flag = get;
    if ( d->directServerConnection() )
	qwsServer->request_focus( &cmd );
    else
	d->sendCommand( cmd );
}

void QWSDisplay::setIdentity(const QString &appName)
{
    QWSIdentifyCommand cmd;
    cmd.setId(appName);
    if ( d->directServerConnection() )
	qwsServer->set_identity( &cmd );
    else
	d->sendCommand( cmd );
}

void QWSDisplay::nameRegion(int winId, const QString& n, const QString &c)
{
    QWSRegionNameCommand cmd;
    cmd.simpleData.windowid = winId;
    cmd.setName(n, c);
    if ( d->directServerConnection() )
	qwsServer->name_region( &cmd );
    else
	d->sendCommand( cmd );
}

void QWSDisplay::requestRegion(int winId, QRegion r)
{
    qwsServer->request_region( winId, r );
    if ( !r.isEmpty() )
	d->waitForRegionAck();
}

void QWSDisplay::moveRegion( int winId, int dx, int dy )
{
    //UNUSED QETWidget *widget = (QETWidget*)QWidget::find( (WId)winId );

    QPoint p1 = qt_screen->mapToDevice( QPoint(0, 0),
		    QSize(qt_screen->width(), qt_screen->height()) );
    QPoint p2 = qt_screen->mapToDevice( QPoint(dx, dy),
		    QSize(qt_screen->width(), qt_screen->height()) );

    QWSRegionMoveCommand cmd;
    cmd.simpleData.windowid = winId;
    cmd.simpleData.dx = p2.x() - p1.x();
    cmd.simpleData.dy = p2.y() - p1.y();

    if ( d->directServerConnection() ) {
	qwsServer->move_region( &cmd );
    } else {
	d->sendCommand( cmd );
    }
    d->offsetPendingExpose( winId, QPoint(cmd.simpleData.dx, cmd.simpleData.dy) );
    d->waitForRegionAck();
}

void QWSDisplay::destroyRegion( int winId )
{
    QWSRegionDestroyCommand cmd;
    cmd.simpleData.windowid = winId;
    if ( d->directServerConnection() ) {
	qwsServer->destroy_region( &cmd );
    } else {
	d->sendCommand( cmd );
    }
}


int QWSDisplay::takeId()
{
    return d->takeId();
}

void QWSDisplay::setSelectionOwner( int winId, const QTime &time )
{
    QWSSetSelectionOwnerCommand cmd;
    cmd.simpleData.windowid = winId;
    cmd.simpleData.hour = time.hour();
    cmd.simpleData.minute = time.minute();
    cmd.simpleData.sec = time.second();
    cmd.simpleData.ms = time.msec();
    d->sendCommand( cmd );
}

void QWSDisplay::convertSelection( int winId, int selectionProperty, const QString &mimeTypes )
{
#ifndef QT_NO_QWS_PROPERTIES
    // ### we need the atom/property thingy like in X here
    addProperty( winId, QT_QWS_PROPERTY_CONVERTSELECTION );
    setProperty( winId, QT_QWS_PROPERTY_CONVERTSELECTION,
		 (int)QWSPropertyManager::PropReplace, QCString( mimeTypes.latin1() ) );
#endif
    QWSConvertSelectionCommand cmd;
    cmd.simpleData.requestor = winId;
    cmd.simpleData.selection = selectionProperty;
    cmd.simpleData.mimeTypes = QT_QWS_PROPERTY_CONVERTSELECTION;
    d->sendCommand( cmd );
}

void QWSDisplay::defineCursor(int id, const QBitmap &curs, const QBitmap &mask,
			    int hotX, int hotY)
{
    QImage cursImg = curs.convertToImage();
    QImage maskImg = mask.convertToImage();

    QWSDefineCursorCommand cmd;
    cmd.simpleData.width = curs.width();
    cmd.simpleData.height = curs.height();
    cmd.simpleData.hotX = hotX;
    cmd.simpleData.hotY = hotY;
    cmd.simpleData.id = id;

    int dataLen = cursImg.numBytes();

    unsigned char *data = new unsigned char [dataLen*2];
    memcpy(data, cursImg.bits(), dataLen);
    memcpy(data + dataLen, maskImg.bits(), dataLen);

    cmd.setData( (char*)data, dataLen*2 );
    delete [] data;
    d->sendCommand( cmd );
}




void QWSDisplay::setCaption( QWidget *w, const QString &c )
{
    if ( w->isTopLevel() ) {
	nameRegion( w->winId(), w->name(), c );
	// TODO (step 6, QWSManager): repaint the decoration
    }
}

void QWSDisplay::selectCursor( QWidget *w, unsigned int cursId )
{
    if (cursId != qt_last_cursor)
    {
	QWidget *top = w->topLevelWidget();
	qt_last_cursor = cursId;
	QWSSelectCursorCommand cmd;
	cmd.simpleData.windowid = top->winId();
	cmd.simpleData.id = cursId;
	d->sendCommand( cmd );
	d->flush();
    }
}

void QWSDisplay::grabMouse( QWidget *w, bool grab )
{
    QWidget *top = w->topLevelWidget();
    QWSGrabMouseCommand cmd;
    cmd.simpleData.windowid = top->winId();
    cmd.simpleData.grab = grab;
    d->sendCommand( cmd );
    d->flush();
}

void QWSDisplay::grabKeyboard( QWidget *w, bool grab )
{
    QWidget *top = w->topLevelWidget();
    QWSGrabKeyboardCommand cmd;
    cmd.simpleData.windowid = top->winId();
    cmd.simpleData.grab = grab;
    d->sendCommand( cmd );
    d->flush();
}

QPtrList<QWSWindowInfo> * QWSDisplay::windowList()
{
    QPtrList<QWSWindowInfo> * ret=new QPtrList<QWSWindowInfo>;
    ret->setAutoDelete(true);
    if(d->directServerConnection()) {
	QPtrList<QWSInternalWindowInfo> * qin=QWSServer::windowList();
	QWSInternalWindowInfo * qwi;
	for(qwi=qin->first();qwi!=0;qwi=qin->next()) {
	    QWSWindowInfo * tmp=new QWSWindowInfo();
	    tmp->winid=qwi->winid;
	    tmp->clientid=qwi->clientid;
	    tmp->name=QString(qwi->name);
	    ret->append(tmp);
	}
	delete qin;
    }
    return ret;
}

void QWSDisplay::setRawMouseEventFilter( void (*filter)(QWSMouseEvent *) )
{
    if ( qt_fbdpy )
	qt_fbdpy->d->setMouseFilter( filter );
}

#undef appName


/*****************************************************************************
  Hooks of the server (qwindowsystem_wayland.cpp) into the input and
  clipboard code; TODO (runtime-platform step 6): port the event
  translation (QETWidget) and qclipboard_qws.cpp
 *****************************************************************************/

class QMimeSource;

void qt_wl_pointer_left()
{
}

bool qt_wl_wheel( QWidget *, const QPoint &, int, int, int )
{
    return FALSE;
}

QMimeSource *qt_clipboard_source( int )
{
    return 0;
}

void qt_clipboard_lost( int )
{
}

void qt_clipboard_changed( int )
{
}


/*****************************************************************************
  The event loop's Wayland source (qeventloop_x11_glib.cpp)
 *****************************************************************************/

extern int qt_wl_server_fd();			// qwindowsystem_wayland.cpp
extern void qt_wl_read_events();

int qt_wl_fd()
{
    return qt_wl_server_fd();
}

// Before the loop polls: commit what was painted, flush the requests;
// TRUE if QWS events wait
bool qt_wl_prepare()
{
    if ( !qt_fbdpy )
	return FALSE;
    qt_wl_flush();
    return qt_fbdpy->eventPending();
}

// The display fd is readable
void qt_wl_read()
{
    qt_wl_read_events();
}

bool qt_wl_events_pending()
{
    return qt_fbdpy && qt_fbdpy->eventPending();
}

// Delivers the queued QWS events; returns how many
int qt_wl_process_events( int flags )
{
    Q_UNUSED( flags );
    int n = 0;
    while ( qt_fbdpy && qt_fbdpy->eventPending() ) {
	QWSEvent *event = qt_fbdpy->getEvent();
	// TODO (runtime-platform step 6): QApplication::qwsProcessEvent of
	// the prototype (the QETWidget event translation)
	delete event;
	n++;
    }
    return n;
}


/*****************************************************************************
  Start-up and clean-up
 *****************************************************************************/

static Visual wl_visual;                        // the fake X11 visual
static int wl_depth[1] = { 32 };
static int wl_cells[1] = { 256 };
static Qt::HANDLE wl_root[1] = { 0 };
static Qt::HANDLE wl_cmap[1] = { 0 };
static bool wl_defcmap[1] = { FALSE };
static void *wl_vis[1] = { &wl_visual };
static bool wl_defvis[1] = { FALSE };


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

    // the in-process server: the Wayland connection, the screen
    qt_is_gui_used = TRUE;
    wl_appName = qAppName();
    QWSServer::startup( 0 );
    incoming.setAutoDelete( TRUE );
    outgoing.setAutoDelete( TRUE );
    qt_fbdpy = new QWSDisplay;

    QColor::initialize();
    QFont::initialize();
    QCursor::initialize();
    QPainter::initialize();
#if defined(QT_THREAD_SUPPORT)
    QThread::initialize();
#endif
}

void qt_wl_screens( int *count, QRect **rects, QRect **workareas )
{
    // TODO: one screen per wl_output (the server binds only the first)
    *count = 1;
    delete [] *rects;
    *rects = new QRect[1];
    (*rects)[0] = QRect( 0, 0, qt_screen->width(), qt_screen->height() );
    delete [] *workareas;
    *workareas = new QRect[1];
}

void qt_cleanup_wl()
{
    QFont::cleanup();
    QColor::cleanup();
#if defined(QT_THREAD_SUPPORT)
    QThread::cleanup();
#endif
    QWSServer::closedown();
    delete qt_fbdpy;
    qt_fbdpy = 0;
    QPaintDevice::x_appdepth_arr = 0;
    QPaintDevice::x_appcells_arr = 0;
    QPaintDevice::x_approotwindow_arr = 0;
    QPaintDevice::x_appcolormap_arr = 0;
    QPaintDevice::x_appdefcolormap_arr = 0;
    QPaintDevice::x_appvisual_arr = 0;
    QPaintDevice::x_appdefvisual_arr = 0;
    QPaintDevice::x_appvisual = 0;
}
