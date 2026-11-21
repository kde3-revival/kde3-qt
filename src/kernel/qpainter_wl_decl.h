/****************************************************************************
**
** Qt3 with the platform chosen at run time: the private members of
** QPainter for the Wayland back end (qpainter_wl.cpp).  Included inside
** the class body of QPainter when Qt itself is built (QT_WL_BACKEND): only
** non-virtual member functions, so the layout and the ABI of QPainter are
** those of X11.
**
** On Wayland begin() sets the flag WlDev; the X11 primitives test it inside
** their existing testf(ExtDev|VxF|WxF) masks (no new test on the X11
** path), begin/end/destroy and the clip functions dispatch on qt_wayland.
** The QGfx of the painter lives in QPainterPrivate (d), which only the
** Wayland back end allocates.
**
** This file is part of the kde3-revival Qt fork; GPL v2 or v3.
**
****************************************************************************/

// no include guard: part of the class body of QPainter

private:
    QGfx *gfx_wl() const;
    bool begin_wl( const QPaintDevice *pd, bool unclipped );
    bool end_wl();
    void destroy_wl();
    void updatePen_wl();
    void updateBrush_wl();
    void setBackgroundColor_wl( const QColor &c );
    void setBackgroundMode_wl( BGMode m );
    void setRasterOp_wl( RasterOp r );
    void setBrushOrigin_wl( int x, int y );
    void setClipping_wl( bool enable );
    void initGfx_wl();
    void drawPolyInternal_wl( const QPointArray &a, bool close = TRUE );
    void drawPoint_wl( int x, int y );
    void drawPoints_wl( const QPointArray &a, int index, int npoints );
    void moveTo_wl( int x, int y );
    void lineTo_wl( int cx, int cy, int x, int y );
    void drawLine_wl( int x1, int y1, int x2, int y2 );
    void drawRect_wl( int x, int y, int w, int h );
    bool drawWinFocusRect_wl( int x, int y, int w, int h );
    void drawRoundRect_wl( int x, int y, int w, int h, int xRnd, int yRnd );
    void drawEllipse_wl( int x, int y, int w, int h );
    void drawArc_wl( int x, int y, int w, int h, int a, int alen );
    void drawPie_wl( int x, int y, int w, int h, int a, int alen );
    void drawChord_wl( int x, int y, int w, int h, int a, int alen );
    void drawLineSegments_wl( const QPointArray &a, int index, int nlines );
    void drawPolyline_wl( const QPointArray &a, int index, int npoints );
    void drawPolygon_wl( const QPointArray &a, bool winding, int index, int npoints );
    void drawCubicBezier_wl( const QPointArray &a, int index );
    void drawPixmap_wl( int x, int y, const QPixmap &pixmap, int sx, int sy, int sw, int sh );
    void drawTiledPixmap_wl( int x, int y, int w, int h, const QPixmap &pixmap, int sx, int sy );
    void drawTextItem_wl( int x, int y, const QTextItem &ti, int textFlags );
    void drawGlyphsFT_wl( class QFontEngineFT *fe, int x, int y, const class QTextEngine *engine,
			  const struct QScriptItem *si, int textFlags );
    void drawBoxes_wl( class QFontEngineBox *fe, int x, int y, const class QTextEngine *engine,
		       const struct QScriptItem *si, int textFlags );
    friend class QFontEngineFT;
    friend class QWSManager;		// the frame: QGfx region of the decoration
    friend void qwsUpdateActivePainters();
    friend void qt_draw_transformed_rect_wl( QPainter *p, int x, int y, int w, int h, bool fill );
    friend void qt_draw_background_wl( QPainter *p, int x, int y, int w, int h );
