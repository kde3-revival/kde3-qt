/****************************************************************************
**
** Qt3 with the platform chosen at run time: the private members of
** QDragManager for the Wayland back end (qdnd_wl.cpp).  Included inside
** the class body of QDragManager when Qt itself is built (QT_WL_BACKEND):
** only non-virtual member functions; the X11 functions call these first
** thing on Wayland (QT_WL_DISPATCH).
**
** This file is part of the kde3-revival Qt fork; GPL v2 or v3.
**
****************************************************************************/

// no include guard: part of the class body of QDragManager

private:
    bool drag_wl( QDragObject *o, QDragObject::DragMode mode );
    void cancel_wl( bool deleteSource );
    friend void qt_wl_dnd_dispatch();
    friend void qt_wl_dnd_source_event( int what, uint action );
