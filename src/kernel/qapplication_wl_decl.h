/****************************************************************************
**
** Qt3 with the platform chosen at run time: the private members of
** QApplication for the Wayland back end (qapplication_wl.cpp).  Included
** inside the class body of QApplication when Qt itself is built
** (QT_WL_BACKEND): only non-virtual member functions, so the layout and
** the ABI of QApplication are those of X11.
**
** This file is part of the kde3-revival Qt fork; GPL v2 or v3.
**
****************************************************************************/

// no include guard: part of the class body of QApplication

private:
    // the QWS events of the in-process server (qwsProcessEvent on QWS)
    int processEvent_wl( QWSEvent *event );
    void openPopup_wl( QWidget *popup );
    void closePopup_wl( QWidget *popup );
    static QWidget *widgetAt_wl( int x, int y, bool child );
    static QWidget *findChildWidget_wl( const QWidget *p, const QPoint &pos );
    static QWidget *findWidget_wl( const QObjectList &list, const QPoint &pos, bool rec );
    friend class QETWidgetWl;
    friend int qt_wl_process_events( int flags );
    // the outputs changed (hotplug)
    void screensChanged_wl();
    friend void qt_wl_screens_changed();
