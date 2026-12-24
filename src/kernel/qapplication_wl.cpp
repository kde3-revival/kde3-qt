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

#include "qwsconfig_wl_p.h" // first: the QWS configuration of the Wayland back end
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
#include "qobjectlist.h"
#include "qwidgetlist.h"
#include "qwidget_wl_p.h"
#include "qwsmanager_qws.h"
#if defined(QT_THREAD_SUPPORT)
#include "qthread.h"
#endif

#include <X11/Xlib.h>
#include <X11/Xutil.h>
#include <wayland-client.h>
// X.h (for the fake visual) defines names of Qt's events
#undef KeyPress
#undef KeyRelease
#undef AnyButton
#undef None
#include <stdlib.h>
#include <string.h>
#include <locale.h>

extern bool qt_use_xrender;			// qapplication_x11.cpp
extern bool qt_is_gui_used;			// qapplication.cpp

/*****************************************************************************
  QWS display (one process: the "server" is qwindowsystem_wayland.cpp)
 *****************************************************************************/

const int qwsSharedRamSize = 100 * 1024;

// the frame of the top-levels (QWSManager): qwsdecoration_wayland.cpp
static QWSDecoration *wl_decoration = 0;

QWSDecoration &qt_wl_decoration()
{
    return *wl_decoration;
}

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

static bool wl_regionRequest = FALSE;	// the frame is exposed with the window

void QWSDisplay::requestRegion(int winId, QRegion r)
{
    wl_regionRequest = TRUE;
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

// Wayland: the cursor goes to the server as ARGB32 pixels (X11 semantics:
// bitmap 1 = black, 0 = white, mask 0 = transparent)
void QWSDisplay::defineCursor(int id, const QBitmap &curs, const QBitmap &mask,
			    int hotX, int hotY)
{
    QImage cursImg = curs.convertToImage();
    QImage maskImg = mask.convertToImage();
    int w = curs.width(), h = curs.height();
    if ( w <= 0 || h <= 0 || mask.width() != w || mask.height() != h )
	return;

    QWSDefineCursorCommand cmd;
    cmd.simpleData.width = w;
    cmd.simpleData.height = h;
    cmd.simpleData.hotX = hotX;
    cmd.simpleData.hotY = hotY;
    cmd.simpleData.id = id;

    QMemArray<Q_UINT32> argb( w * h );
    for ( int y = 0; y < h; y++ )
	for ( int x = 0; x < w; x++ ) {
	    bool opaque = qGray( maskImg.pixel( x, y ) ) < 128;
	    bool black = qGray( cursImg.pixel( x, y ) ) < 128;
	    argb[y * w + x] = !opaque ? 0 : black ? 0xff000000 : 0xffffffff;
	}
    cmd.setData( (char*)argb.data(), w * h * 4 );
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
  Event translation: the QWS events of the in-process server become Qt
  events (qapplication_qws.cpp of the prototype: QApplication::
  qwsProcessEvent and QETWidget, here processEvent_wl and QETWidgetWl)
 *****************************************************************************/

extern bool qt_tryAccelEvent( QWidget*, QKeyEvent* );	// qaccel.cpp
extern bool qt_tryModalHelper( QWidget *widget, QWidget **rettop ); // qapplication.cpp
extern bool qt_modal_state();				// qapplication_x11.cpp
extern void qt_set_paintevent_clipping( QPaintDevice* dev, const QRegion& region );
extern void qt_clear_paintevent_clipping();
extern void qwsUpdateActivePainters();			// qpainter_wl.cpp

static int	mouseButtonPressed   = 0;	// last mouse button pressed
static int	mouseButtonPressTime = 0;	// when was a button pressed
static short	mouseXPos, mouseYPos;		// mouse position in act window
static int	mouse_x_root = -1;
static int	mouse_y_root = -1;
static int	mouse_state = 0;

static QWidget *popupButtonFocus = 0;
static QWidget *popupOfPopupButtonFocus = 0;
static bool	popupCloseDownMode = FALSE;
static bool	popupGrabOk = FALSE;
static int	openPopupCount = 0;
static QGuardedPtr<QWidget> *mouseInWidget = 0;
static QGuardedPtr<QWidget> *activeBeforePopup = 0; // focus handling with popups
static QWidget *wl_button_down = 0;		// widget got last button-down

// A drag (qdnd_wl.cpp) took the pointer with a button down: the compositor
// keeps the release, as the X11 drag manager eats it
void qt_wl_drag_ended()
{
    mouse_state &= ~Qt::MouseButtonMask;
    wl_button_down = 0;
    qt_pressGrab = 0;
}

class QETWidgetWl : public QWidget		// event translator widget
{
public:
    void setWState( WFlags f )		{ QWidget::setWState(f); }
    void clearWState( WFlags f )	{ QWidget::clearWState(f); }
    bool translateMouseEvent( const QWSMouseEvent *, int oldstate );
    bool translateKeyEvent( const QWSKeyEvent *, bool grab );
    bool translateRegionModifiedEvent( const QWSRegionModifiedEvent * );
#ifndef QT_NO_WHEELEVENT
    bool translateWheelEvent( int global_x, int global_y, int delta, int state, Orientation );
#endif
    void repaintHierarchy( QRegion r, bool post );
    void repaintDecoration( QRegion r, bool post );

    bool raiseOnClick()
    {
	// With limited windowmanagement/taskbar/etc., raising big windows
	// (eg. spreadsheet) over the top of everything else (eg. calculator)
	// is just annoying.
	return !isMaximized() && !isFullScreen();
    }
};

// The pointer left our surfaces (wl_pointer.leave): the widget it was in
// gets its Leave, and the cursor is set again when it comes back
void qt_wl_pointer_left()
{
    if ( !mouseInWidget || QWidget::mouseGrabber() || wl_button_down )
	return;
    if ( *mouseInWidget ) {
	QEvent leave( QEvent::Leave );
	QApplication::sendEvent( *mouseInWidget, &leave );
	(*mouseInWidget) = 0;
    }
    qt_last_cursor = 0xffffffff;
}

#ifndef QT_NO_WHEELEVENT
// wl_pointer axis: as on X11, to the widget under the pointer (w), up its
// parents (QApplication::notify), then to the focus widget
bool QETWidgetWl::translateWheelEvent( int global_x, int global_y, int delta, int state,
				       Orientation orient )
{
    {
	QWidget* popup = qApp->activePopupWidget();
	if ( popup && topLevelWidget() != popup )
	    popup->close();
	QWheelEvent e( mapFromGlobal(QPoint( global_x, global_y)),
		       QPoint(global_x, global_y), delta, state, orient );
	if ( QApplication::sendSpontaneousEvent( this, &e ) )
	    return TRUE;
    }
    QWidget *w = this;
    if ( w != qApp->focusWidget() && ( w = qApp->focusWidget() ) ) {
	QWidget* popup = qApp->activePopupWidget();
	if ( popup && w != popup )
	    popup->hide();
	QWheelEvent e( mapFromGlobal(QPoint( global_x, global_y)),
		       QPoint(global_x, global_y), delta, state, orient );
	if ( QApplication::sendSpontaneousEvent( w, &e ) )
	    return TRUE;
    }
    return FALSE;
}
#endif

bool qt_wl_wheel( QWidget *w, const QPoint &gp, int delta, int state, int orient )
{
#ifndef QT_NO_WHEELEVENT
    return ((QETWidgetWl*)w)->translateWheelEvent( gp.x(), gp.y(), delta, state,
						   (Qt::Orientation)orient );
#else
    return FALSE;
#endif
}

/*****************************************************************************
  Routines to find a Qt widget from a screen position
 *****************************************************************************/

QWidget *QApplication::findWidget_wl( const QObjectList& list,
				      const QPoint &pos, bool rec )
{
    QWidget *w;
    QObjectListIt it( list );
    it.toLast();
    QSize s( qt_screen->width(), qt_screen->height() );
    while ( it.current() ) {
	if ( it.current()->isWidgetType() ) {
	    w = (QWidget*)it.current();
	    if ( w->isVisible() && w->geometry().contains(pos)
		 && w->requestedRegion().contains( qt_screen->mapToDevice( w->mapToGlobal(w->mapFromParent(pos)), s ) ) ) {
		if ( !rec )
		    return w;
		QWidget *c = findChildWidget_wl( w, w->mapFromParent(pos) );
		return c ? c : w;
	    }
	}
	--it;
    }
    return 0;
}

QWidget *QApplication::findChildWidget_wl( const QWidget *p, const QPoint &pos )
{
    if ( p->children() )
	return findWidget_wl( *p->children(), pos, TRUE );
    return 0;
}

QWidget *QApplication::widgetAt_wl( int x, int y, bool child )
{
    QWidgetList *list = topLevelWidgets();
    if ( !list )
	return 0;
    QPoint pos( x, y );
    QSize s( qt_screen->width(), qt_screen->height() );
    QWidget *found = 0;
    QWidgetListIt it( *list );
    it.toLast();
    while ( it.current() ) {
	QWidget *w = it.current();
	--it;
	if ( w == QApplication::desktop() )
	    continue;
	if ( w->isVisible() && w->geometry().contains(pos)
	     && w->allocatedRegion().contains( qt_screen->mapToDevice( w->mapToGlobal(w->mapFromParent(pos)), s ) ) ) {
	    found = w;
	    if ( child ) {
		QWidget *c = findChildWidget_wl( w, w->mapFromParent(pos) );
		if ( c )
		    found = c;
	    }
	    break;
	}
    }
    delete list;
    return found;
}

/*****************************************************************************
  Cursors: the override cursor and QWidget's cursor on Wayland
 *****************************************************************************/

#ifndef QT_NO_CURSOR
// the cursor of the widget under the pointer, or of the grabber, again
static void qt_wl_reselect_cursor()
{
    if ( !qt_fbdpy )
	return;
    QWidget *w = QWidget::mouseGrabber();
    if ( !w && qt_last_x )
	w = QApplication::widgetAt( *qt_last_x, *qt_last_y, TRUE );
    if ( !w ) {
	qt_last_cursor = 0xffffffff;		// set again when the pointer moves
	return;
    }
    QCursor *oc = QApplication::overrideCursor();
    if ( oc ) {
	qt_fbdpy->selectCursor( w, (int)oc->handle() );
	return;
    }
    // the first widget with a cursor of its own, as in processEvent_wl
    QWidget *pw = w;
    while ( pw && !pw->testWState( Qt::WState_OwnCursor ) )
	pw = pw->parentWidget();
    if ( pw && pw->isEnabled() )
	qt_fbdpy->selectCursor( w, (int)pw->cursor().handle() );
    else
	qt_fbdpy->selectCursor( w, Qt::ArrowCursor );
}

// the pointer position (the last mouse event the server sent)
QPoint qt_wl_cursor_pos()
{
    return qt_last_x ? QPoint( *qt_last_x, *qt_last_y ) : QPoint();
}

// QCursor::update() on Wayland: the id the server knows the cursor by;
// the standard shapes are their own ids, bitmap cursors are defined
// with a new one (as on QWS)
unsigned long qt_wl_cursor_id( int shape, const QBitmap *bm, const QBitmap *mask,
			       int hotX, int hotY )
{
    static int nextCursorId = Qt::BitmapCursor + 1;
    if ( shape != Qt::BitmapCursor )
	return shape;
    int id = nextCursorId++;
    if ( qt_fbdpy && bm && mask )
	qt_fbdpy->defineCursor( id, *bm, *mask, hotX, hotY );
    return id;
}

// QApplication::setOverrideCursor() and restoreOverrideCursor() have
// changed the stack (qapplication_x11.cpp)
void qt_wl_override_cursor_changed()
{
    qws_overrideCursor = QApplication::overrideCursor() != 0;
    qt_wl_reselect_cursor();
}

// qt_x11_enforce_cursor() (qwidget_x11.cpp): the cursor of w changed
void qt_wl_enforce_cursor( QWidget * )
{
    qt_wl_reselect_cursor();
}
#endif

/*****************************************************************************
  The event dispatcher
 *****************************************************************************/

int QApplication::processEvent_wl( QWSEvent* event )
{
    int oldstate = -1;
    bool isMove = FALSE;
    if ( event->type == QWSEvent::Mouse ) {
	QWSMouseEvent::SimpleData &mouse = event->asMouse()->simpleData;
	isMove = mouse_x_root != mouse.x_root || mouse_y_root != mouse.y_root;
	oldstate = mouse_state;
	mouse_x_root = mouse.x_root;
	mouse_y_root = mouse.y_root;
	mouse_state = mouse.state;
    }

    if ( event->type == QWSEvent::PropertyReply ) {
	QWSPropertyReplyEvent *e = (QWSPropertyReplyEvent*)event;
	int len = e->simpleData.len;
	char *data;
	if ( len <= 0 ) {
	    data = 0;
	} else {
	    data = new char[len];
	    memcpy( data, e->data, len ) ;
	}
	qt_fbdpy->getPropertyLen = len;
	qt_fbdpy->getPropertyData = data;
	return 0;
    }

    QETWidgetWl *widget = (QETWidgetWl*)QWidget::find( (WId)event->window() );

    QETWidgetWl *keywidget=0;
    bool grabbed=FALSE;
    if ( event->type==QWSEvent::Key ) {
	keywidget = (QETWidgetWl*)QWidget::keyboardGrabber();
	if ( keywidget ) {
	    grabbed = TRUE;
	} else {
	    if ( focus_widget && focus_widget->isVisible() )
		keywidget = (QETWidgetWl*)focus_widget;
	    else if ( widget )
		keywidget = (QETWidgetWl*)widget->topLevelWidget();
	}
    } else if ( event->type==QWSEvent::MaxWindowRect ) {
	servermaxrect=TRUE;
	QRect r = ((QWSMaxWindowRectEvent*)event)->simpleData.rect;
	setMaxWindowRect(r);
	return 0;
    } else if ( widget && event->type==QWSEvent::Mouse ) {
	// The mouse event is to one of my top-level widgets
	// which one?
	const int btnMask = LeftButton | RightButton | MidButton;
	QPoint p(event->asMouse()->simpleData.x_root,
		 event->asMouse()->simpleData.y_root);
	int mouseButtonState = event->asMouse()->simpleData.state & btnMask;
	static int btnstate = 0;

	QETWidgetWl *w = (QETWidgetWl*)QWidget::mouseGrabber();
	if ( w && !mouseButtonState && qt_pressGrab == w )
	    qt_pressGrab = 0;
	if ( !w )
	    w = (QETWidgetWl*)QWSManager::grabbedMouse();
	if (w) {
	    // Our mouse is grabbed - send it.
	    widget = w;
	    btnstate = mouseButtonState;
	} else {
	    static QWidget *gw = 0;
	    // Three jobs to do here:
	    // 1. find the child widget this event belongs to.
	    // 2. make sure the cursor is correct.
	    // 3. handle implicit mouse grab due to button press.
	    w = widget; // w is the widget the cursor is in.
	    QSize s( qt_screen->width(), qt_screen->height() );
	    QPoint dp = qt_screen->mapToDevice( p, s );
	    if ( widget->wl()->alloc_region.contains(dp) ) {
		// Find the child widget that the cursor is in.
		w = (QETWidgetWl*)findChildWidget_wl(widget, widget->mapFromParent(p));
		w = w ? (QETWidgetWl*)w : widget;
#ifndef QT_NO_CURSOR
		// Update Cursor.
		if ( !gw || gw != w || qt_last_cursor == 0xffffffff ) {
		    QCursor *curs = app_cursor;
		    QWidget *pw = w;
		    // If this widget has no cursor set, try parent.
		    while ( !curs && pw ) {
			if ( pw->testWState(WState_OwnCursor) )
			    curs = (QCursor*)&pw->cursor();
			else
			    pw = pw->parentWidget();
		    }
		    if ( !qws_overrideCursor ) {
			if (curs)
			    qt_fbdpy->selectCursor(widget, (int)curs->handle());
			else
			    qt_fbdpy->selectCursor(widget, ArrowCursor);
		    }
		}
#endif
		gw = w;
	    } else {
		// This event is not for any of our widgets
		gw = 0;
	    }
	    if ( mouseButtonState && !btnstate ) {
		// The server has grabbed the mouse for us.
		// Remember which of my widgets has it.
		qt_pressGrab = w;
		if ( !widget->isActiveWindow() &&
		     ( !qt_modal_state() || QApplication::activeModalWidget() == widget ) &&
		     !widget->testWFlags(WStyle_NoBorder|WStyle_Tool) ) {
		    widget->setActiveWindow();
		    if ( widget->raiseOnClick() )
			widget->raise();
		}
	    }
	    btnstate = mouseButtonState;
	    widget = w;
	}
    }

    if ( !widget ) {				// don't know this window
	if ( !QWidget::mouseGrabber() && !QWSManager::grabbedMouse() )
	    qt_last_cursor = 0xffffffff; // cursor can be changed by another application

	QWidget* popup = QApplication::activePopupWidget();
	if ( popup ) {
	    // Danger - make sure we don't lock the server
	    switch ( event->type ) {
	    case QWSEvent::Mouse:
	    case QWSEvent::Key:
		do {
		    popup->close();
		} while ( (popup = qApp->activePopupWidget()) );
		return 1;
	    }
	}
	if ( mouseInWidget && *mouseInWidget ) {
	    QEvent leave( QEvent::Leave );
	    QApplication::sendSpontaneousEvent( *mouseInWidget, &leave );
	    (*mouseInWidget) = 0;
	}
	return -1;
    }

    if ( qt_modal_state() ) {			// modal event handling
	QWidget *top = 0;
	if ( !qt_tryModalHelper( widget, &top ) ) {
	    bool block_event = FALSE;
	    bool paint_event = FALSE;
	    switch ( event->type ) {
	    // the compositor's keyboard focus is not blocked (as on X11,
	    // qt_try_modal): a window that gets it while a modal widget is
	    // up (KIO's NetAccess, a dialog closing) must become active
	    case QWSEvent::Mouse:		// disallow mouse/key events
	    case QWSEvent::Key:
		block_event = TRUE;
		break;
	    case QWSEvent::RegionModified:
		paint_event = TRUE;
		break;
	    }
	    if ( top && top->parentWidget() == 0 && (block_event || paint_event) )
		top->raise();
	    if ( block_event )
		return 1;
	}
    }

    if ( !mouseInWidget )
	mouseInWidget = new QGuardedPtr<QWidget>;

    switch ( event->type ) {

    case QWSEvent::Mouse: {			// mouse event
	QWSMouseEvent *me = event->asMouse();
	QWSMouseEvent::SimpleData &mouse = me->simpleData;

	//  Translate a QWS event into separate move
	// and press/release events
	// Beware of reentrancy: we can enter a modal state
	// inside translateMouseEvent

	if ( isMove ) {
	    QWSMouseEvent move = *me;
	    move.simpleData.state = oldstate;
	    widget->translateMouseEvent( &move, oldstate );
	}
	if ( (mouse.state&MouseButtonMask) != (oldstate&MouseButtonMask) ) {
	    widget->translateMouseEvent( me, oldstate );
	}
	if ( wl_button_down && ( mouse_state & MouseButtonMask ) == 0 )
	    wl_button_down = 0;

	break;
    }
    case QWSEvent::Key:				// keyboard event
	if ( keywidget ) // should always exist
	    keywidget->translateKeyEvent( (QWSKeyEvent*)event, grabbed );
	break;

    case QWSEvent::RegionModified:
	widget->translateRegionModifiedEvent( (QWSRegionModifiedEvent*)event );
	break;

    case QWSEvent::Focus:
	if ( ((QWSFocusEvent*)event)->simpleData.get_focus ) {
	    if ( widget == (QWidget *)desktop() )
		return TRUE; // not interesting
	    if ( inPopupMode() ) {
		//someone might have deleted or hidden the old focus widget
		if ( !activeBeforePopup )
		    activeBeforePopup = new QGuardedPtr<QWidget>;
		if ( !*activeBeforePopup || !(*activeBeforePopup)->isVisible() ) {
		    (*activeBeforePopup) = widget;
		    // the window that's going to be active gets an active frame
		    // although the popup is active: lie to the decoration
		    QWidget *save_active_window = active_window;
		    active_window = widget;
		    ((QETWidgetWl *)widget)->repaintDecoration(desktop()->rect(), FALSE);
		    active_window = save_active_window;
		}
		// otherwise, it was just some delayed focus event to ignore
		break;
	    }
	    setActiveWindow(widget);
	    if ( active_window )
		((QETWidgetWl *)active_window)->repaintDecoration(desktop()->rect(), FALSE);

	    QWidget *w = widget->focusWidget();
	    while ( w && w->focusProxy() )
		w = w->focusProxy();
	    if ( w && w->isFocusEnabled() )
		w->setFocus();
	    else
		widget->focusNextPrevChild( TRUE );
	    if ( !focus_widget ) {
		if ( widget->focusWidget() )
		    widget->focusWidget()->setFocus();
		else
		    widget->topLevelWidget()->setFocus();
	    }
	} else {	// lost focus
	    if ( widget == (QWidget *)desktop() )
		return TRUE; // not interesting
	    if ( focus_widget && !inPopupMode() ) {
		QETWidgetWl *old = (QETWidgetWl *)active_window;
		setActiveWindow(0);
		qt_last_cursor = 0xffffffff;
		if (old)
		    old->repaintDecoration(desktop()->rect(), FALSE);
	    }
	}
	break;

    case QWSEvent::WindowOperation:
	if ( (QWidget *)widget == desktop() )
	    return TRUE;
	switch ( ((QWSWindowOperationEvent *)event)->simpleData.op ) {
	    case QWSWindowOperationEvent::Show:
		widget->show();
		break;
	    case QWSWindowOperationEvent::Hide:
		widget->hide();
		break;
	    case QWSWindowOperationEvent::ShowMaximized:
		widget->showMaximized();
		break;
	    case QWSWindowOperationEvent::ShowMinimized:
		widget->showMinimized();
		break;
	    case QWSWindowOperationEvent::ShowNormal:
		widget->showNormal();
		break;
	    case QWSWindowOperationEvent::Close:
		widget->close();
		break;
	}
	break;
    default:
	break;
    }

    return 0;
}

/*****************************************************************************
  Popup widget mechanism
 *****************************************************************************/

void QApplication::openPopup_wl( QWidget *popup )
{
    openPopupCount++;
    if ( !popupWidgets ) {			// create list
	popupWidgets = new QWidgetList;
	Q_CHECK_PTR( popupWidgets );
	if ( !activeBeforePopup )
	    activeBeforePopup = new QGuardedPtr<QWidget>;
	(*activeBeforePopup) = active_window;

	/* only grab if you are the first/parent popup */
	qt_fbdpy->grabMouse( popup, TRUE );
	qt_fbdpy->grabKeyboard( popup, TRUE );
	popupGrabOk = TRUE;
    }
    popupWidgets->append( popup );		// add to end of list

    // popups are not focus-handled by the window system (the first
    // popup grabbed the keyboard), so we have to do that manually: A
    // new popup gets the focus
    QFocusEvent::setReason( QFocusEvent::Popup );
    active_window = popup;
    if (active_window->focusWidget())
	active_window->focusWidget()->setFocus();
    else
	active_window->setFocus();
    QFocusEvent::resetReason();
}

void QApplication::closePopup_wl( QWidget *popup )
{
    if ( !popupWidgets )
	return;

    popupWidgets->removeRef( popup );
    if (popup == popupOfPopupButtonFocus) {
	popupButtonFocus = 0;
	popupOfPopupButtonFocus = 0;
    }
    if ( popupWidgets->count() == 0 ) {		// this was the last popup
	popupCloseDownMode = TRUE;		// control mouse events
	delete popupWidgets;
	popupWidgets = 0;
	if ( popupGrabOk ) {	// grabbing not disabled
	    qt_fbdpy->grabMouse( popup, FALSE );
	    qt_fbdpy->grabKeyboard( popup, FALSE );
	    popupGrabOk = FALSE;
	}

	active_window = activeBeforePopup ? (QWidget*)(*activeBeforePopup) : 0;
	// restore the former active window immediately, although
	// we'll get a focusIn later
	if ( active_window ) {
	    QFocusEvent::setReason( QFocusEvent::Popup );
	    if ( active_window->focusWidget() )
		active_window->focusWidget()->setFocus();
	    else
		active_window->setFocus();
	    QFocusEvent::resetReason();
	}
    } else {
	// popups are not focus-handled by the window system (the
	// first popup grabbed the keyboard), so we have to do that
	// manually: A popup was closed, so the previous popup gets
	// the focus.
	QFocusEvent::setReason( QFocusEvent::Popup );
	active_window = popupWidgets->getLast();
	if (active_window->focusWidget())
	    active_window->focusWidget()->setFocus();
	else
	    active_window->setFocus();
	QFocusEvent::resetReason();
    }
}

/*****************************************************************************
  Mouse, keyboard and expose translation
 *****************************************************************************/

static const int AnyButton = (Qt::LeftButton | Qt::MidButton | Qt::RightButton );

bool QETWidgetWl::translateMouseEvent( const QWSMouseEvent *event, int oldstate )
{
    QPoint pos;
    QPoint globalPos;
    int	   button = 0;

    const QWSMouseEvent::SimpleData &mouse = event->simpleData;
    pos = mapFromGlobal(QPoint( mouse.x_root, mouse.y_root ));
    if ( qt_last_x ) {
	*qt_last_x=mouse.x_root;
	*qt_last_y=mouse.y_root;
    }
    globalPos.rx() = mouse.x_root;
    globalPos.ry() = mouse.y_root;

    QEvent::Type type = QEvent::None;

    if ( mouse.state == oldstate ) {
	// mouse move
	type = QEvent::MouseMove;
    } else if ( (mouse.state&AnyButton) != (oldstate&AnyButton) ) {
	int old_state = oldstate;
	for ( button = LeftButton; !type && button <= MidButton; button<<=1 ) {
	    if ( (mouse.state&button) != (old_state&button) ) {
		// button press or release
		if ( mouse.state&button ) { //button press
		    wl_button_down = QApplication::findChildWidget_wl( this, pos );	//magic for masked widgets
		    if ( !wl_button_down || !wl_button_down->testWFlags(WMouseNoMask) )
			wl_button_down = this;
		    if ( mouseButtonPressed == button &&
			 (long)mouse.time -(long)mouseButtonPressTime
			       < QApplication::doubleClickInterval() &&
			 QABS(mouse.x_root - mouseXPos) < 5 &&
			 QABS(mouse.y_root - mouseYPos) < 5 ) {
			type = QEvent::MouseButtonDblClick;
			mouseButtonPressTime -= 2000;	// no double-click next time
		    } else {
			type = QEvent::MouseButtonPress;
			mouseButtonPressTime = mouse.time;
		    }
		    mouseButtonPressed = button;	// save event params for
		    mouseXPos = globalPos.x();		// future double click tests
		    mouseYPos = globalPos.y();
		} else {				// mouse button released
		    type = QEvent::MouseButtonRelease;
		}
		old_state ^= button;
	    }
	}
	button >>= 1;
    }

    if ( type == 0 ) {				// event consumed
	return FALSE; //EXIT in the normal case
    }

    if ( qApp->inPopupMode() ) {			// in popup mode
	QWidget *popup = qApp->activePopupWidget();
	// in X11, this would be the window we are over.
	// in QWS this is the top level popup.  to allow mouse
	// events to other widgets, need to go through qApp->popupWidgets.
	QWidgetListIt it(*(qApp->popupWidgets));
	QSize s( qt_screen->width(), qt_screen->height() );
	QPoint dp = qt_screen->mapToDevice( globalPos, s );
	for (; it.current(); ++it) {
	    QWidget *w = it.current();
	    if ( w->testWFlags(WType_Popup) && w->wl()->alloc_region.contains(dp) ) {
		popup = w;
		break;
	    }
	}
	pos = popup->mapFromGlobal( globalPos );
	bool releaseAfter = FALSE;
	QWidget *popupChild  = QApplication::findChildWidget_wl( popup, pos );
	QWidget *popupTarget = popupChild ? popupChild : popup;

	if (popup != popupOfPopupButtonFocus){
	    popupButtonFocus = 0;
	    popupOfPopupButtonFocus = 0;
	}

	if ( !popupTarget->isEnabled() ) {
	    return FALSE; //EXIT special case
	}

	switch ( type ) {
	    case QEvent::MouseButtonPress:
	    case QEvent::MouseButtonDblClick:
		popupButtonFocus = popupChild;
		popupOfPopupButtonFocus = popup;
		break;
	    case QEvent::MouseButtonRelease:
		releaseAfter = TRUE;
		break;
	    default:
		break;				// nothing for mouse move
	}

	int oldOpenPopupCount = openPopupCount;

	if ( popupButtonFocus ) {
	    QMouseEvent e( type, popupButtonFocus->mapFromGlobal(globalPos),
			   globalPos, button, oldstate );
	    QApplication::sendSpontaneousEvent( popupButtonFocus, & e );
	    if ( releaseAfter ) {
		popupButtonFocus = 0;
		popupOfPopupButtonFocus = 0;
	    }
	} else if ( popupChild ) {
	    QMouseEvent e( type, popupChild->mapFromGlobal(globalPos),
			   globalPos, button, oldstate );
	    QApplication::sendSpontaneousEvent( popupChild, & e );
	} else {
	    QMouseEvent e( type, pos, globalPos, button, oldstate );
	    QApplication::sendSpontaneousEvent( popup, & e );
	}
	if ( type == QEvent::MouseButtonPress && button == RightButton && ( openPopupCount == oldOpenPopupCount ) ) {
	    QWidget *popupEvent = popup;
	    if(popupButtonFocus)
		popupEvent = popupButtonFocus;
	    else if(popupChild)
		popupEvent = popupChild;
	    QContextMenuEvent e( QContextMenuEvent::Mouse, pos, globalPos, oldstate );
	    QApplication::sendSpontaneousEvent( popupEvent, &e );
	}

	if ( releaseAfter )
	    wl_button_down = 0;

    } else { //qApp not in popup mode
	QWidget *widget = this;
	QWidget *w = QWidget::mouseGrabber();
	if ( !w && wl_button_down )
	    w = wl_button_down;
	if ( w && w != this ) {
	    widget = w;
	    pos = mapToGlobal( pos );
	    pos = w->mapFromGlobal( pos );
	}

	if ( popupCloseDownMode ) {
	    popupCloseDownMode = FALSE;
	    if ( testWFlags(WType_Popup) )	// ignore replayed event
		return TRUE; //EXIT
	}

	if ( type == QEvent::MouseButtonRelease &&
	     (mouse.state & (~button) & ( LeftButton |
				    MidButton |
				    RightButton)) == 0 ) {
	    wl_button_down = 0;
	}

	int oldOpenPopupCount = openPopupCount;

	QMouseEvent e( type, pos, globalPos, button, oldstate );
	QWSManager *man = widget->isTopLevel() ? widget->wl()->qwsManager : 0;
	if ( man && ( man->region().contains( globalPos ) || QWSManager::grabbedMouse() ) ) {
	    // the frame
	    if ( *mouseInWidget ) {
		QEvent leave( QEvent::Leave );
		QApplication::sendSpontaneousEvent( *mouseInWidget, &leave );
		(*mouseInWidget) = 0;
	    }
	    QApplication::sendSpontaneousEvent( man, &e );
	    return TRUE;
	}
	if ( widget != (*mouseInWidget) ) {
	    if ( *mouseInWidget ) {
		QEvent leave( QEvent::Leave );
		QApplication::sendSpontaneousEvent( *mouseInWidget, &leave );
	    }
	    QEvent enter( QEvent::Enter );
	    QApplication::sendSpontaneousEvent( widget, &enter );
	    (*mouseInWidget) = widget;
	}
	QApplication::sendSpontaneousEvent( widget, &e );
	if ( type == QEvent::MouseButtonPress && button == RightButton && ( openPopupCount == oldOpenPopupCount ) ) {
	    QContextMenuEvent e( QContextMenuEvent::Mouse, pos, globalPos, oldstate );
	    QApplication::sendSpontaneousEvent( widget, &e );
	}
    }
    return TRUE;
}


bool QETWidgetWl::translateKeyEvent( const QWSKeyEvent *event, bool grab )
{
    int	   code = -1;
    int	   state = event->simpleData.modifiers;

    if ( !isEnabled() )
	return TRUE;

    QEvent::Type type = event->simpleData.is_press ?
	QEvent::KeyPress : QEvent::KeyRelease;
    bool    autor = event->simpleData.is_auto_repeat;
    QString text;
    char   ascii = 0;
    if ( event->simpleData.unicode ) {
	QChar ch(event->simpleData.unicode );
	if ( ch.unicode() != 0xffff )
	    text += ch;
	ascii = ch.latin1();
    }
    code = event->simpleData.keycode;

    Q_UNUSED( grab );
#ifndef QT_NO_ACCEL
    if ( type == QEvent::KeyPress && !grab ) {
	// send accel events if the keyboard is not grabbed
	QKeyEvent a( type, code, ascii, state, text, autor, int(text.length()) );
	if ( qt_tryAccelEvent( this, &a ) )
	    return TRUE;
    }
#endif

    QKeyEvent e( type, code, ascii, state, text, autor, int(text.length()) );
    return QApplication::sendSpontaneousEvent( this, &e );
}

void QETWidgetWl::repaintHierarchy(QRegion r, bool post)
{
    r &= geometry();
    if (r.isEmpty())
	return;
    r.translate(-crect.x(),-crect.y());

    if ( post ) {
	QApplication::postEvent(this,new QPaintEvent(r,
		    !testWFlags(QWidget::WRepaintNoErase) ) );
    } else {
	erase(r);

	QPaintEvent e( r );
	setWState( WState_InPaintEvent );
	qt_set_paintevent_clipping( this, r);
	QApplication::sendEvent( this, &e );
	qt_clear_paintevent_clipping();
	clearWState( WState_InPaintEvent );
    }

    if ( children() ) {
	QObjectListIt it(*children());
	QObject *obj;
	while ( (obj=it.current()) ) {
	    ++it;
	    if ( obj->isWidgetType() ) {
		QETWidgetWl* w = (QETWidgetWl*)obj;
		if ( w->isVisible() )
		    w->repaintHierarchy(r, post);
	    }
	}
    }
}

void QETWidgetWl::repaintDecoration(QRegion r, bool post)
{
    QWSManager *man = testWFlags(WType_TopLevel) ? wl()->qwsManager : 0;
    if ( !man )
	return;
    r &= man->region();
    r.translate(-crect.x(),-crect.y());
    if ( post ) {
	QApplication::postEvent( man, new QPaintEvent( clipRegion(), TRUE ) );
    } else {
	QPaintEvent e(r, FALSE);
	setWState( WState_InPaintEvent );
	qt_set_paintevent_clipping( this, r );
	QApplication::sendEvent( man, &e );
	qt_clear_paintevent_clipping();
	clearWState( WState_InPaintEvent );
    }
}

bool QETWidgetWl::translateRegionModifiedEvent( const QWSRegionModifiedEvent *event )
{
    QWSRegionManager *rgnMan = qt_fbdpy->regionManager();
    QWidgetWlData *wd = wl();

    if ( wd->alloc_region_index < 0 ) {
	wd->alloc_region_index = rgnMan->find( winId() );

	if ( wd->alloc_region_index < 0 ) {
	    return FALSE;
	}
    }

    QRegion extraExposed;

    QWSDisplay::grab();
    int revision = *rgnMan->revision( wd->alloc_region_index );
    if ( revision != wd->alloc_region_revision ) {
	wd->alloc_region_revision = revision;
	QRegion newRegion = rgnMan->region( wd->alloc_region_index );
	QWSDisplay::ungrab();
	if ( testWFlags(WType_TopLevel) && wd->qwsManager ) {
	    if ( event->simpleData.nrectangles && wl_regionRequest ) {
		extraExposed = wd->decor_allocated_region;
		QSize s( qt_screen->deviceWidth(), qt_screen->deviceHeight() );
		extraExposed = qt_screen->mapFromDevice( extraExposed, s );
		extraExposed &= geometry();
	    }
	    QRegion mr( wd->qwsManager->region() );
	    mr = qt_screen->mapToDevice( mr, QSize(qt_screen->width(), qt_screen->height()) );
	    wd->decor_allocated_region = newRegion & mr;
	    newRegion -= mr;
	}
	wd->alloc_region = newRegion;

	// set children's allocated region dirty
	const QObjectList *c = children();
	if ( c ) {
	    QObjectListIt it(*c);
	    QObject* ch;
	    while ((ch=it.current())) {
		++it;
		if ( ch->isWidgetType() ) {
		    ((QWidget *)ch)->wl()->alloc_region_dirty = TRUE;
		}
	    }
	}

	wd->paintable_region_dirty = TRUE;
    } else {
	QWSDisplay::ungrab();
    }

    if ( event->simpleData.nrectangles )
    {
	QRegion exposed;
	exposed.setRects( event->rectangles, event->simpleData.nrectangles );
	QSize s( qt_screen->deviceWidth(), qt_screen->deviceHeight() );
	exposed = qt_screen->mapFromDevice( exposed, s );
	qwsUpdateActivePainters();
	repaintDecoration( exposed, FALSE );
	exposed |= extraExposed;
	repaintHierarchy( exposed, FALSE );
    }
    wl_regionRequest = FALSE;
    return TRUE;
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
	if ( qApp )
	    qApp->processEvent_wl( event );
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
    wl_decoration = QWSManager::newDefaultDecoration();

    // fonts: fontconfig and the FreeType engine (qfontengine_ft.cpp), the
    // fontconfig code of the X11 font database without the X server
    extern bool qt_has_xft;
    extern bool qt_ft_init();
    qt_has_xft = qt_ft_init();

    QColor::initialize();
    QFont::initialize();
    QCursor::initialize();
    QPainter::initialize();
#if defined(QT_THREAD_SUPPORT)
    QThread::initialize();
#endif

    // the settings of qtconfig/KDE (~/.qt/qtrc: font, palette, style,
    // effects...) as qt_set_x11_resources() applies them on X11, and the
    // same default font when there are none
    QApplication::setEffectEnabled( Qt::UI_General, FALSE );
    QApplication::setEffectEnabled( Qt::UI_AnimateMenu, FALSE );
    QApplication::setEffectEnabled( Qt::UI_FadeMenu, FALSE );
    QApplication::setEffectEnabled( Qt::UI_AnimateCombo, FALSE );
    QApplication::setEffectEnabled( Qt::UI_AnimateTooltip, FALSE );
    QApplication::setEffectEnabled( Qt::UI_FadeTooltip, FALSE );
    QApplication::setEffectEnabled( Qt::UI_AnimateToolBox, FALSE );
    if ( QApplication::desktopSettingsAware() )
	QApplication::x11_apply_settings();
    extern bool qt_app_has_font;			// qapplication.cpp
    if ( !qt_app_has_font ) {
	int ptsz = (int)( ( ( QPaintDevice::x11AppDpiY() >= 95 ? 17. : 12. ) *
			    72. / (float)QPaintDevice::x11AppDpiY() ) + 0.5 );
	QApplication::setFont( QFont( "Helvetica", ptsz ) );
    }
}

class QDesktopWidgetPrivate;
extern int qt_desktopwidget_screens_changed( QDesktopWidgetPrivate *d, bool reread,
					     const QRect *old, int oldCount );	// qdesktopwidget_x11.cpp
extern QRect qt_maxWindowRect;						// qapplication.cpp

// An output came, went or changed (qwindowsystem_wayland.cpp)
void qt_wl_screens_changed()
{
    if ( qApp )
	qApp->screensChanged_wl();
}

/*
  The outputs changed at run time (hotplug, a new mode, the layout): as a
  RandR change on X11, the desktop widget takes the layout's size (from
  0, 0), QDesktopWidget its screens again, resized() and workAreaResized()
  tell the first screen that changed.  The windows stay where they are:
  the compositor moves those of an output gone (and the maximized ones).
*/
void QApplication::screensChanged_wl()
{
    QDesktopWidget *dw = desktop();
    int oldCount = dw->numScreens();
    QRect *old = new QRect[ oldCount ];
    for ( int i = 0; i < oldCount; ++i )
	old[i] = dw->screenGeometry( i );
    QSize oldSize( dw->size() );
    dw->crect.setSize( qt_wl_layout_size() );
    bool sizeChanged = dw->size() != oldSize;
    if ( sizeChanged ) {
	QResizeEvent e( dw->size(), oldSize );	// (QDesktopWidget reads its screens)
	QApplication::sendEvent( dw, &e );
    }
    int changed = qt_desktopwidget_screens_changed( dw->d, !sizeChanged, old, oldCount );
    delete [] old;
    // the size Qt limits windows to (not re-maximized: the compositor's)
    qt_maxWindowRect = QRect( QPoint( 0, 0 ), dw->size() );
    if ( sizeChanged || changed >= 0 ) {
	int s = changed >= 0 ? changed : 0;
	emit dw->resized( s );
	emit dw->workAreaResized( s );
    }
}

void qt_cleanup_wl()
{
    QFont::cleanup();
    QColor::cleanup();
#if defined(QT_THREAD_SUPPORT)
    QThread::cleanup();
#endif
    delete wl_decoration;
    wl_decoration = 0;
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
