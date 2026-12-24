/****************************************************************************
**
** Qt3 with the platform chosen at run time: QClipboard on Wayland
** (qclipboard_qws.cpp of the prototype).
**
** The clipboard is wl_data_device's selection, the selection (Mode
** Selection) the primary selection of primary-selection-v1, both kept by
** the in-process server (qwindowsystem_wayland.cpp).  setData() keeps the
** QMimeSource here and offers its formats; while we own a selection,
** data() answers from that source without the compositor; otherwise data()
** is the other client's offer, read through a pipe.  The server tells us
** when another client takes a selection (qt_clipboard_lost) or offers a
** new one (qt_clipboard_changed): QClipboard emits dataChanged() or
** selectionChanged() as on X11.
**
** This file is part of the kde3-revival Qt fork; GPL v2 or v3.
**
****************************************************************************/

#include "qwsconfig_wl_p.h" // first: the QWS configuration of the Wayland back end
#include "qclipboard.h"

#ifndef QT_NO_CLIPBOARD

#include "qapplication.h"
#include "qmime.h"

extern void qt_wl_clipboard_set( QMimeSource *src, int mode );	// qwindowsystem_wayland.cpp
extern bool qt_wl_clipboard_owned( int mode );
extern bool qt_wl_has_primary();
extern QMimeSource *qt_wl_clipboard_offer( int mode );

// what we offer: [0] the clipboard, [1] the primary selection
static QMimeSource *wl_source[2] = { 0, 0 };
static bool wl_cleanup_added = FALSE;

static void qt_wl_clipboard_cleanup()
{
    for ( int i = 0; i < 2; i++ ) {
	delete wl_source[i];
	wl_source[i] = 0;
    }
}

static inline int wl_index( QClipboard::Mode mode )
{
    return mode == QClipboard::Selection ? 1 : 0;
}

static void wl_set_source( int i, QMimeSource *src )
{
    if ( wl_source[i] != src )
	delete wl_source[i];
    wl_source[i] = src;
    if ( !wl_cleanup_added ) {
	wl_cleanup_added = TRUE;
	qAddPostRoutine( qt_wl_clipboard_cleanup );
    }
}

// ~QMimeSource of a source we keep (it is being deleted elsewhere)
void qt_clipboard_cleanup_mime_source_wl( QMimeSource *src )
{
    for ( int i = 0; i < 2; i++ )
	if ( wl_source[i] == src )
	    wl_source[i] = 0;
}

// The server: what we offer to the other clients
QMimeSource *qt_clipboard_source( int mode )
{
    return wl_source[mode ? 1 : 0];
}

// The server: another client took the selection or offered a new one
void qt_clipboard_changed( int mode )
{
    if ( !qApp )
	return;
    QClipboard *cb = QApplication::clipboard();
    if ( mode )
	emit cb->selectionChanged();
    else
	emit cb->dataChanged();
}

void qt_clipboard_lost( int mode )
{
    wl_set_source( mode ? 1 : 0, 0 );
    qt_clipboard_changed( mode );
}

// What data() gives while there is nothing: X11's QClipboardWatcher is
// never NULL either, and applications call provides() on it unchecked
class QWlEmptyMimeSource : public QMimeSource
{
public:
    const char *format( int ) const { return 0; }
    QByteArray encodedData( const char * ) const { return QByteArray(); }
};

static QMimeSource *wl_empty_source()
{
    static QWlEmptyMimeSource *empty = 0;
    if ( !empty )
	empty = new QWlEmptyMimeSource;
    return empty;
}

QMimeSource *QClipboard::data_wl( Mode mode ) const
{
    if ( mode == Selection && !qt_wl_has_primary() )
	return wl_empty_source();
    int i = wl_index( mode );
    QMimeSource *src = qt_wl_clipboard_owned( i ) ? wl_source[i] : qt_wl_clipboard_offer( i );
    return src ? src : wl_empty_source();
}

void QClipboard::setData_wl( QMimeSource *src, Mode mode )
{
    if ( mode == Selection && !qt_wl_has_primary() ) {
	delete src;
	return;
    }
    int i = wl_index( mode );
    wl_set_source( i, src );
    qt_wl_clipboard_set( src, i );
    if ( mode == Selection )
	emit selectionChanged();
    else
	emit dataChanged();
}

bool QClipboard::event_wl( QEvent *e )
{
    return QObject::event( e );
}

bool QClipboard::supportsSelection_wl() const
{
    return qt_wl_has_primary();
}

bool QClipboard::owns_wl( Mode mode ) const
{
    return qt_wl_clipboard_owned( wl_index( mode ) );
}

#endif // QT_NO_CLIPBOARD
