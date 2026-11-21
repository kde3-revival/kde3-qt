/****************************************************************************
**
** Qt3 with the platform chosen at run time: the private members of
** QPixmap for the Wayland back end (qpixmap_wl.cpp).  Included inside the
** class body of QPixmap when Qt itself is built (QT_WL_BACKEND): only
** non-virtual member functions; the X11 functions call these first thing
** on Wayland (QT_WL_DISPATCH).
**
** This file is part of the kde3-revival Qt fork; GPL v2 or v3.
**
****************************************************************************/

// no include guard: part of the class body of QPixmap

public:
    QGfx *graphicsContext_wl() const;
    uchar *scanLine_wl( int i ) const { return data->wl.bits + i * data->wl.bpl; }
    int bytesPerLine_wl() const { return data->wl.bpl; }
    QRgb *clut_wl() const { return data->wl.clut; }
    int numCols_wl() const { return data->wl.numcols; }

private:
    void init_wl( int w, int h, int d, bool bitmap, Optimization optim );
    void deref_wl();
    void initBits_wl( int w, int h, const uchar *bits, bool isXbitmap );
    void fill_wl( const QColor &fillColor );
    int metric_wl( int m ) const;
    QImage convertToImage_wl() const;
    bool convertFromImage_wl( const QImage &img, int conversion_flags );
    static QPixmap grabWindow_wl( WId window, int x, int y, int w, int h );
    QPixmap xForm_wl( const QWMatrix &matrix ) const;
    bool hasAlpha_wl() const;
    bool hasAlphaChannel_wl() const;
    friend void qt_wl_bitBlt( QPaintDevice *, int, int, const QPaintDevice *,
			      int, int, int, int, Qt::RasterOp, bool );
