/****************************************************************************
**
** Qt3 with the platform chosen at run time: the private members of
** QWidget for the Wayland back end (qwidget_wl.cpp).  Included inside the
** class body of QWidget when Qt itself is built (QT_WL_BACKEND): only
** non-virtual member functions, so the layout and the ABI of QWidget are
** those of X11.  The X11 functions call the *_wl ones first thing on
** Wayland (QT_WL_DISPATCH).
**
** This file is part of the kde3-revival Qt fork; GPL v2 or v3.
**
****************************************************************************/

// no include guard: part of the class body of QWidget

public:
    // the Wayland state of the widget (regions, mask, frame), created on
    // first use; hung from QWExtra
    QWidgetWlData *wl() const;
    // kwin_wayland (kde3-shell): the compositor placed the top-level, its
    // frame has these extents; the application chose its position
    void setFrameFromCompositor_wl( int x, int y, int l, int t, int r, int b );
    bool hasUserPosition_wl() const;
    QGfx *graphicsContext_wl( bool clip_children = TRUE ) const;
    unsigned char *scanLine_wl( int i ) const;
    int bytesPerLine_wl() const;

    // the QWS region bookkeeping (qwidget_qws.cpp)
    void updateOverlappingChildren() const;
    void setChildrenAllocatedDirty();
    void setChildrenAllocatedDirty( const QRegion &r, const QWidget *dirty = 0 );
    bool isAllocatedRegionDirty() const;
    void updateRequestedRegion( const QPoint &gpos );
    QRegion requestedRegion() const;
    QRegion allocatedRegion() const;
    QRegion paintableRegion() const;
    void updateGraphicsContext( QGfx *qgfx_qws, bool clip_children ) const;
#ifndef QT_NO_CURSOR
    void updateCursor( const QRegion &r ) const;
#endif

private:
    void create_wl( WId window, bool initializeWindow, bool destroyOldWindow );
    void destroy_wl( bool destroyWindow, bool destroySubWindows );
    void reparentSys_wl( QWidget *parent, WFlags f, const QPoint &p, bool showIt );
    QPoint mapToGlobal_wl( const QPoint &pos ) const;
    QPoint mapFromGlobal_wl( const QPoint &pos ) const;
    void setMicroFocusHint_wl( int x, int y, int width, int height, bool text, QFont * );
    void setBackgroundColorDirect_wl( const QColor &color );
    void setBackgroundPixmapDirect_wl( const QPixmap &pixmap );
    void setBackgroundEmpty_wl();
#ifndef QT_NO_CURSOR
    void setCursor_wl( const QCursor &cursor );
    void unsetCursor_wl();
#endif
    void setCaption_wl( const QString &caption );
    void setIcon_wl( const QPixmap &unscaledPixmap );
    void setIconText_wl( const QString &iconText );
    void grabMouse_wl();
#ifndef QT_NO_CURSOR
    void grabMouse_wl( const QCursor &cursor );
#endif
    void releaseMouse_wl();
    void grabKeyboard_wl();
    void releaseKeyboard_wl();
    static QWidget *mouseGrabber_wl();
    static QWidget *keyboardGrabber_wl();
    void setActiveWindow_wl();
    void update_wl();
    void update_wl( int x, int y, int w, int h );
    void repaint_wl( int x, int y, int w, int h, bool erase );
    void repaint_wl( const QRegion &reg, bool erase );
    void showWindow_wl();
    void hideWindow_wl();
    void setWindowState_wl( uint newstate );
    void raise_wl();
    void lower_wl();
    void stackUnder_wl( QWidget *w );
    void internalSetGeometry_wl( int x, int y, int w, int h, bool isMove );
    void setMinimumSize_wl( int minw, int minh );
    void setMaximumSize_wl( int maxw, int maxh );
    void setSizeIncrement_wl( int w, int h );
    void setBaseSize_wl( int basew, int baseh );
    void erase_wl( int x, int y, int w, int h );
    void erase_wl( const QRegion &reg );
    void scroll_wl( int dx, int dy );
    void scroll_wl( int dx, int dy, const QRect &r );
    void drawText_wl( int x, int y, const QString &str );
    int metric_wl( int m ) const;
    void createSysExtra_wl();
    void deleteSysExtra_wl();
    void createTLSysExtra_wl();
    void deleteTLSysExtra_wl();
    bool acceptDrops_wl() const;
    void setAcceptDrops_wl( bool on );
    void setMask_wl( const QRegion &region );
    void setMask_wl( const QBitmap &bitmap );
    void clearMask_wl();
    void setName_wl( const char *name );
    void resetInputContext_wl();
    void updateFrameStrut_wl() const;
    void setMouseTracking_wl( bool enable );
    friend class QWSManager;
    friend class QETWidgetWl;		// qapplication_wl.cpp: the event translation
