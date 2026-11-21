/****************************************************************************
**
** Qt3 with the platform chosen at run time: the private members of
** QClipboard for the Wayland back end (qclipboard_wl.cpp).  Included
** inside the class body of QClipboard when Qt itself is built
** (QT_WL_BACKEND): only non-virtual member functions; the X11 functions
** call these first thing on Wayland (QT_WL_DISPATCH).
**
** This file is part of the kde3-revival Qt fork; GPL v2 or v3.
**
****************************************************************************/

// no include guard: part of the class body of QClipboard

private:
    QMimeSource *data_wl( Mode mode ) const;
    void setData_wl( QMimeSource *src, Mode mode );
    bool event_wl( QEvent *e );
    bool supportsSelection_wl() const;
    bool owns_wl( Mode mode ) const;
    friend void qt_clipboard_changed( int mode );
