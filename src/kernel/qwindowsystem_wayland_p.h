/****************************************************************************
**
** Qt3 on Wayland (prototype): the in-process "window server" of the
** QWS-derived platform.  It replaces qwindowsystem_qws.{h,cpp}: the QWS
** client code (qapplication_qws.cpp, qwidget_qws.cpp, ...) still talks to
** a QWSServer, but this one does no region management of its own (every
** top-level is a wl_surface, the compositor composes them) and turns the
** QWS commands into Wayland requests and the Wayland events into QWS events.
**
** This file is part of the kde3-revival Qt fork; GPL v2 or v3.
**
****************************************************************************/

#ifndef QWINDOWSYSTEM_WAYLAND_P_H
#define QWINDOWSYSTEM_WAYLAND_P_H

#ifndef QT_H
#include "qptrlist.h"
#include "qregion.h"
#include "qwscommand_qws.h"
#include "qwsevent_qws.h"
#endif

class QWidget;
class QGfx;

class QWSInternalWindowInfo
{
public:
    int winid;
    unsigned int clientid;
    QString name;
};

class QWSServer
{
public:
    enum ServerFlags { DisableKeyboard = 0x01, DisableMouse = 0x02 };
    enum GUIMode { NoGui = FALSE, NormalGUI = TRUE, Server };

    static void startup( int flags );
    static void closedown();
    static void processEventQueue();
    static QPtrList<QWSInternalWindowInfo> *windowList();
    static void setMaxWindowRect( const QRect & );
    static QPoint mousePosition;

    void request_region( int wid, QRegion region );
    void move_region( const QWSRegionMoveCommand * );
    void destroy_region( const QWSRegionDestroyCommand * );
    void request_focus( const QWSRequestFocusCommand * );
    void set_altitude( const QWSChangeAltitudeCommand * );
    void set_identity( const QWSIdentifyCommand * );
    void name_region( const QWSRegionNameCommand * );
    void resetGfx() {}
    void refresh() {}
};

extern QWSServer *qwsServer;

// Used by the QWS client code
QGfx *qt_wl_widget_gfx( const QWidget *tlw, QPoint *origin, QSize *size );   // 0 if no buffer
void qt_wl_flush();
QRect qt_wl_backing_rect( const QWidget *tlw );   // the backing store, virtual screen coordinates                     // commit what was painted; before the loop sleeps
void qt_wl_begin_move( QWidget *tlw );
void qt_wl_begin_resize( QWidget *tlw, int qwsRegion );
void qt_wl_minimize( QWidget *tlw );
void qt_wl_toggle_maximize( QWidget *tlw );
bool qt_wl_is_maximized( const QWidget *tlw );
void qt_wl_update_size_limits( QWidget *tlw );	// min/max size changed
class QWSDecoration;
QWSDecoration &qt_wl_decoration();             // the frame QWSManager draws (qapplication_wl.cpp)

#endif
