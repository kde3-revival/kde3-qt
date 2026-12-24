/****************************************************************************
**
** Qt3 with the platform chosen at run time: drag and drop on Wayland
** (the counterpart of qdnd_x11.cpp).
**
** Source: QDragManager::drag() offers the formats of the QDragObject in a
** wl_data_source (the text formats as the usual aliases, as for the
** clipboard), starts the drag with the serial of the button press and
** waits in a local event loop until the compositor says the drop was
** finished or cancelled.  The compositor moves the pointer, shows the
** icon (the drag object's pixmap) and picks the action; drag() returns
** TRUE for a move the source has to complete (a Qt widget of this process
** that took the move itself, as on X11, makes it FALSE).
**
** Target: the drag offers of wl_data_device (qwindowsystem_wayland.cpp)
** become QDragEnterEvent, QDragMoveEvent, QDragLeaveEvent and QDropEvent
** for the widget under the pointer that accepts drops, as in
** qt_handle_xdnd_position/drop of X11; the answer goes back as
** wl_data_offer.accept and set_actions.  QDropEvent::encodedData() reads
** the offer through a pipe; for a drag of this very process (there is one
** drag per seat: ours while we drag) straight from the QDragObject.
**
** This file is part of the kde3-revival Qt fork; GPL v2 or v3.
**
****************************************************************************/

#include "qwsconfig_wl_p.h" // first: the QWS configuration of the Wayland back end
#include "qapplication.h"

#ifndef QT_NO_DRAGANDDROP

#include "qwidget.h"
#include "qdragobject.h"
#include "qguardedptr.h"
#include "qobjectlist.h"
#include "qimage.h"
#include "qevent.h"

// qwindowsystem_wayland.cpp
extern bool qt_wl_dnd_start( QMimeSource *src, uint actions, QWidget *origin, const QImage &icon,
			     const QPoint &hot );
extern bool qt_wl_dnd_next( int *type, void **offer, int *winid, QPoint *pos );
extern uint qt_wl_dnd_actions( void *offer, uint *src_actions );
extern const char *qt_wl_dnd_format( void *offer, int n );
extern QByteArray qt_wl_dnd_data( void *offer, const char *fmt );
extern void qt_wl_dnd_answer( void *offer, bool accept, uint actions, uint preferred );
extern void qt_wl_dnd_release( void *offer, bool finish );
extern void qt_wl_drag_ended();			// qapplication_wl.cpp

extern QDragManager *qt_dnd_manager;		// qdragobject.cpp

// wl_data_device_manager.dnd_action
enum { WlCopy = 1, WlMove = 2, WlAsk = 4 };

static QDropEvent::Action wl_to_qt( uint a )
{
    return a & WlMove ? QDropEvent::Move : QDropEvent::Copy;
}

static uint qt_to_wl( QDropEvent::Action a )
{
    return a == QDropEvent::Move ? WlMove : WlCopy;
}

/*****************************************************************************
  Source
 *****************************************************************************/

static QDragObject *wl_drag_object = 0;	// the drag in progress (ours)
static bool wl_drag_running = FALSE;		// drag_wl waits in its loop
static bool wl_drag_dropped = FALSE;
static bool wl_drag_finished = FALSE;
static uint wl_drag_action = 0;		// the action the compositor chose
static bool wl_drag_local_move = FALSE;	// a widget of ours took the move

// What the source listener sends (0 once the object is gone)
QMimeSource *qt_wl_dnd_source_object()
{
    return wl_drag_object;
}

// From the source listener (qwindowsystem_wayland.cpp): 0 target, 1 action,
// 2 dropped, 3 finished, 4 cancelled
void qt_wl_dnd_source_event( int what, uint action )
{
    switch ( what ) {
    case 1:
	wl_drag_action = action;
	break;
    case 2:
	wl_drag_dropped = TRUE;
	break;
    case 3:
	wl_drag_finished = TRUE;
	// fall through
    case 4:
	if ( wl_drag_running ) {
	    wl_drag_running = FALSE;
	    qApp->exit_loop();
	}
	break;
    default:
	break;
    }
}

bool QDragManager::drag_wl( QDragObject *o, QDragObject::DragMode mode )
{
    if ( object == o || !o || !o->parent() || wl_drag_running )
	return FALSE;

    uint actions;
    switch ( mode ) {
    case QDragObject::DragCopy:
    case QDragObject::DragLink:
	actions = WlCopy;
	break;
    case QDragObject::DragMove:
	actions = WlMove;
	break;
    default:
	actions = WlCopy | WlMove;
	break;
    }
    QImage icon;
    QPoint hot;
    QPixmap pm = o->pixmap();
    if ( !pm.isNull() ) {
	icon = pm.convertToImage();
	hot = o->pixmapHotSpot();
    }

    object = o;
    dragSource = (QWidget *)o->parent();
    QDragObject::setTarget( 0 );
    wl_drag_object = o;
    wl_drag_dropped = wl_drag_finished = wl_drag_local_move = FALSE;
    wl_drag_action = 0;
    if ( !qt_wl_dnd_start( o, actions, dragSource, icon, hot ) ) {
	wl_drag_object = 0;
	object = 0;
	dragSource = 0;
	return FALSE;
    }
    qt_wl_drag_ended();		// the compositor has the button now

    QGuardedPtr<QDragObject> guard( o );
    wl_drag_running = TRUE;
    qApp->enter_loop();		// until finished or cancelled
    wl_drag_running = FALSE;

    bool moved = wl_drag_finished && ( wl_drag_action & WlMove ) && !wl_drag_local_move;
    wl_drag_object = 0;
    object = 0;
    dragSource = 0;
    // the drag object is ours to delete, as on X11 once the drop is over
    if ( guard )
	delete (QDragObject *)guard;
    return moved;
}

// ~QDragObject of the object being dragged (or a new drag)
void QDragManager::cancel_wl( bool deleteSource )
{
    if ( object && object == wl_drag_object ) {
	wl_drag_object = 0;
	if ( deleteSource )
	    delete object;
    }
    object = 0;
}

/*****************************************************************************
  Target
 *****************************************************************************/

static void *wl_target_offer = 0;		// the offer the events below are about
static QGuardedPtr<QWidget> wl_target_widget;	// gets the drag events
static QPoint wl_target_pos;			// in its coordinates
static bool wl_target_answerwas = FALSE;
static QDropEvent::Action wl_target_action = QDropEvent::Copy;

// the child of tlw at the global position p; p becomes local to it
static QWidget *wl_find_child( QWidget *tlw, QPoint &p )
{
    QWidget *w = tlw;
    p = w->mapFromGlobal( p );
    bool done = FALSE;
    while ( !done ) {
	done = TRUE;
	if ( w->children() ) {
	    QObjectListIt it( *w->children() );
	    it.toLast();
	    QObject *o;
	    while ( ( o = it.current() ) ) {
		--it;
		if ( o->isWidgetType() && ((QWidget*)o)->isVisible() &&
		     ((QWidget*)o)->geometry().contains( p ) && !((QWidget*)o)->isTopLevel() ) {
		    w = (QWidget *)o;
		    done = FALSE;
		    p = w->mapFromParent( p );
		    break;
		}
	    }
	}
    }
    return w;
}

// QDropEvent::encodedData and format on Wayland
QByteArray qt_wl_drop_data( const char *format )
{
    if ( wl_drag_object ) {
	// our own drag: the data without the compositor
	QByteArray data = wl_drag_object->encodedData( format );
	if ( data.isEmpty() && !qstrnicmp( format, "text/plain", 10 ) )
	    data = wl_drag_object->encodedData( "text/plain" );
	return data;
    }
    return qt_wl_dnd_data( wl_target_offer, format );
}

const char *qt_wl_drop_format( int n )
{
    if ( wl_drag_object )
	return wl_drag_object->format( n );
    return qt_wl_dnd_format( wl_target_offer, n );
}

static void wl_leave_target()
{
    if ( wl_target_widget ) {
	QDragLeaveEvent e;
	QApplication::sendEvent( wl_target_widget, &e );
    }
    wl_target_widget = 0;
}

// enter or motion at the global position gp over the top-level tlw
static void wl_position( QWidget *tlw, const QPoint &gp )
{
    QPoint p = gp;
    QWidget *c = tlw ? wl_find_child( tlw, p ) : 0;
    while ( c && !c->acceptDrops() && !c->isTopLevel() ) {
	p = c->mapToParent( p );
	c = c->parentWidget();
    }
    uint src_actions = 0;
    uint action = qt_wl_dnd_actions( wl_target_offer, &src_actions );
    // what the source asks for: the compositor's choice once there is one,
    // else move for our own drags (as X11), copy if it may
    QDropEvent::Action requested;
    if ( action )
	requested = wl_to_qt( action );
    else if ( wl_drag_object && ( src_actions & WlMove ) )
	requested = QDropEvent::Move;
    else
	requested = ( src_actions & WlCopy ) || !src_actions ? QDropEvent::Copy : QDropEvent::Move;
    QDropEvent::Action accepted_action = requested;

    if ( !c || !c->acceptDrops() ) {
	wl_leave_target();
	qt_wl_dnd_answer( wl_target_offer, FALSE, 0, 0 );
	return;
    }

    QDragMoveEvent me( p );
    me.setAction( requested );
    if ( c != wl_target_widget ) {
	wl_target_answerwas = FALSE;
	wl_leave_target();
	wl_target_widget = c;
	wl_target_pos = p;
	QDragEnterEvent de( p );
	de.setAction( requested );
	QApplication::sendEvent( c, &de );
	if ( de.isAccepted() ) {
	    me.accept( de.answerRect() );
	    if ( !de.isActionAccepted() )	// only as a copy (move if we del)
		accepted_action = QDropEvent::Copy;
	    else
		me.acceptAction( TRUE );
	} else {
	    me.ignore( de.answerRect() );
	}
    } else if ( wl_target_answerwas ) {
	me.accept();
	me.acceptAction( wl_target_action == requested );
    }
    if ( !wl_target_widget )
	return;				// gone in the enter event
    wl_target_pos = p;
    QApplication::sendEvent( c, &me );
    wl_target_answerwas = me.isAccepted();
    if ( me.isAccepted() && !me.isActionAccepted() )
	accepted_action = QDropEvent::Copy;
    wl_target_action = accepted_action;
    if ( me.isAccepted() ) {
	// a copy is always fine; a move only if the widget took the action
	uint acts = WlCopy | ( me.isActionAccepted() ? WlMove : 0 );
	if ( !( src_actions & acts ) && ( src_actions & WlMove ) )
	    acts |= WlMove;		// a move-only source: we copy, it deletes
	qt_wl_dnd_answer( wl_target_offer, TRUE, acts, qt_to_wl( accepted_action ) );
    } else {
	qt_wl_dnd_answer( wl_target_offer, FALSE, 0, 0 );
    }
}

static void wl_drop()
{
    QGuardedPtr<QWidget> c = wl_target_widget;
    wl_target_widget = 0;
    bool taken = FALSE;
    if ( c ) {
	uint src_actions = 0;
	uint action = qt_wl_dnd_actions( wl_target_offer, &src_actions );
	if ( wl_drag_object )
	    QDragObject::setTarget( c );
	QDropEvent de( wl_target_pos );
	de.setAction( action ? wl_to_qt( action ) : wl_target_action );
	QApplication::sendEvent( c, &de );
	taken = de.isAccepted();
	if ( taken && wl_drag_object && de.isActionAccepted() && de.action() == QDropEvent::Move )
	    wl_drag_local_move = TRUE;	// the widget moved it (X11: no delete by the source)
    }
    qt_wl_dnd_release( wl_target_offer, taken );
    wl_target_offer = 0;
}

// The drag events the server queued (qt_wl_dnd_next): 0 enter, 1 motion,
// 2 leave, 3 drop
void qt_wl_dnd_dispatch()
{
    int type, winid;
    void *offer;
    QPoint pos;
    while ( qt_wl_dnd_next( &type, &offer, &winid, &pos ) ) {
	if ( type == 0 ) {
	    wl_target_offer = offer;
	    wl_target_answerwas = FALSE;
	}
	if ( offer != wl_target_offer ) {
	    // events of an offer we no longer follow
	    if ( type == 2 || type == 3 )
		qt_wl_dnd_release( offer, FALSE );
	    continue;
	}
	switch ( type ) {
	case 0:
	case 1: {
	    QWidget *tlw = QWidget::find( (WId)winid );
	    if ( tlw && !tlw->isTopLevel() )
		tlw = tlw->topLevelWidget();
	    wl_position( tlw, pos );
	    break;
	}
	case 2:
	    wl_leave_target();
	    qt_wl_dnd_release( offer, FALSE );
	    wl_target_offer = 0;
	    break;
	case 3:
	    wl_drop();
	    break;
	}
    }
}

#endif // QT_NO_DRAGANDDROP
