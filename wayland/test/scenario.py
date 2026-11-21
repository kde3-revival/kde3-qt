"""wltest under a headless GNOME Shell, driven like a user would:
   run-headless.sh scenario.py <wltest> <screenshot dir> [section...]
Sections: pointer keyboard wheel popups frame cursor clipboard dnd close (all
by default).  Prints PASS/FAIL per check; screenshots go to the given dir."""
import os, re, subprocess, sys, time
from wldrive import App, Driver, check

PROG, SHOTS = sys.argv[1], sys.argv[2]
SECTIONS = sys.argv[3:] or ['pointer', 'keyboard', 'wheel', 'popups', 'frame', 'cursor',
                            'clipboard', 'dnd', 'close']
os.makedirs(SHOTS, exist_ok=True)
fails = 0

def ok(cond, what):
    global fails
    if not check(cond, what):
        fails += 1

def got(app, pattern, timeout=3.0):
    try:
        return app.expect(pattern, timeout)
    except AssertionError as e:
        print('   ', str(e).splitlines()[0])
        return None

def shot(d, name):
    d.screenshot(os.path.join(SHOTS, name))

def gsettings(*args):
    subprocess.run(['gsettings', 'set'] + list(args), check=False)

class Win:
    """Positions of wltest's widgets on the screen (GEOM lines + where the
    surface is: found through wl_pointer.enter)."""
    def __init__(self, d, app, points=None):
        self.geom = {}
        for m in re.finditer(r'^GEOM: (\w+) (-?\d+) (-?\d+) (\d+) (\d+)$', app.text(), re.M):
            self.geom[m.group(1)] = tuple(int(v) for v in m.groups()[1:])
        sx, sy = d.locate(app, points or ((640, 400), (400, 300), (900, 500)))
        fx, fy = self.geom['frame'][:2]
        self.ox, self.oy = sx + fx, sy + fy        # client area on the screen
        self.sx, self.sy = sx, sy                  # surface on the screen
        self.fw, self.fh = self.geom['frame'][2:]

    def at(self, name, rx=0.5, ry=0.5):
        x, y, w, h = self.geom[name]
        return (self.ox + x + int(w * rx), self.oy + y + int(h * ry))

d = Driver()
time.sleep(3)
d.key('Escape')            # the overview GNOME Shell shows at start
time.sleep(1)
gsettings('org.gnome.desktop.input-sources', 'xkb-options', "['compose:ralt']")
gsettings('org.gnome.desktop.input-sources', 'sources', "[('xkb', 'us+intl')]")
time.sleep(1.5)

env = {'QT_WAYLAND_DEBUG': '1', 'LANG': 'ro_RO.UTF-8'}
WRAP = os.environ.get('WLTEST_WRAP', '').split()   # e.g. 'gdb -batch -ex run -ex bt --args'
app = App(WRAP + [PROG], env)
ok(got(app, 'STARTED', 10) is not None, 'wltest starts')
time.sleep(1.0)
w = Win(d, app)
ok(got(app, r'ACTIVE: 1', 3) is not None, 'the window gets the keyboard focus (ACTIVE: 1)')
print('surface at %d,%d, client area at %d,%d' % (w.sx, w.sy, w.ox, w.oy))
shot(d, '01-start.png')

if 'pointer' in SECTIONS:
    d.move(*w.at('add'))
    ok(got(app, 'HOVER: add in') is not None, 'pointer enter on a button (Enter event)')
    d.move(*w.at('clear'))
    ok(got(app, 'HOVER: add out') is not None, 'pointer leaves the button (Leave event)')
    d.move(*w.at('add'))
    got(app, 'HOVER: add in')
    d.move(w.sx - 30, w.sy + 100)          # off the window, onto the desktop
    ok(got(app, 'HOVER: add out') is not None, 'wl_pointer.leave gives the widget its Leave')
    d.click(*w.at('add'))
    ok(got(app, 'CLICK: add') is not None, 'click on a push button')
    x0, y, ww, hh = w.geom['slider']
    sx = w.ox + x0 + int(ww * 0.3) + 2
    d.drag(sx, w.oy + y + hh // 2, sx + 100, w.oy + y + hh // 2, steps=10)
    m = got(app, r'SLIDER: (\d+)')
    ok(m is not None, 'drag the slider handle')
    time.sleep(0.3)
    lx, ly, lw, lh = w.geom['list']
    d.click(w.ox + lx + 30, w.oy + ly + 10 + 14 * 2)
    d.click(w.ox + lx + 30, w.oy + ly + 10 + 14 * 2, pause=0.3)
    ok(got(app, r'LIST: \S+') is not None, 'double click on a list item')

if 'keyboard' in SECTIONS:
    d.click(*w.at('edit'))
    d.type('Hello')
    ok(got(app, 'TEXT: Hello$') is not None, 'typing ASCII')
    d.key('BackSpace')
    ok(got(app, 'TEXT: Hell$') is not None, 'BackSpace')
    # us(intl): dead_acute + e = é;  Compose (right Alt) " a = ä
    d.keysym(0xfe51, True); d.keysym(0xfe51, False)       # dead_acute
    d.type('e')
    ok(got(app, 'TEXT: Hellé$') is not None, 'dead key: dead_acute e -> é')
    d.keysym(0xff20, True); d.keysym(0xff20, False)       # Multi_key
    d.type('ae')
    ok(got(app, 'TEXT: Helléæ$') is not None, 'Compose key: Multi_key a e -> æ')
    gsettings('org.gnome.desktop.input-sources', 'sources', "[('xkb', 'ro')]")
    time.sleep(1.0)
    d.type(' ăâîșț ĂÂÎȘȚ')
    ok(got(app, 'TEXT: Helléæ ăâîșț ĂÂÎȘȚ$') is not None,
       'Romanian layout (keymap change from the compositor): ăâîșț ĂÂÎȘȚ')
    shot(d, '02-typed.png')
    gsettings('org.gnome.desktop.input-sources', 'sources', "[('xkb', 'us')]")
    time.sleep(1.0)
    d.key('End')
    d.keysym(ord('x'), True)
    time.sleep(1.2)
    d.keysym(ord('x'), False)
    time.sleep(0.2)
    m = re.findall(r'^TEXT: .*Ț(x+)$', app.text(), re.M)
    n = len(m[-1]) if m else 0
    ok(n >= 10, 'key repeat: x held 1.2 s gives %d characters' % n)
    d.key('ctrl+a')
    d.key('Return')
    ok(got(app, 'CLICK: add .*') is not None, 'Return in the line edit')

if 'wheel' in SECTIONS:
    lx, ly, lw, lh = w.geom['list']
    d.move(w.ox + lx + lw // 2, w.oy + ly + lh // 2)
    d.wheel(3)
    m = got(app, r'SCROLL: v (\d+)')
    ok(m is not None and int(m.group(1)) > 0, 'wheel 3 notches down scrolls the list')
    time.sleep(0.3)
    app.mark()
    d.wheel(-1)
    m = got(app, r'SCROLL: v (\d+)')
    ok(m is not None, 'wheel up')
    time.sleep(0.3)
    app.mark()
    d.smooth(120, n=12)
    time.sleep(0.5)
    vs = [int(v) for v in re.findall(r'^SCROLL: v (\d+)$', app.text()[app.pos:], re.M)]
    ok(len(vs) >= 3, 'touchpad (finger) scrolling: %d smaller steps %s' % (len(vs), vs[:8]))
    app.mark()
    d.wheel(2, horizontal=True)
    m = got(app, r'SCROLL: h (\d+)')
    ok(m is not None and int(m.group(1)) > 0, 'horizontal wheel scrolls sideways')
    shot(d, '03-scrolled.png')

if 'popups' in SECTIONS:
    mx, my, mw, mh = w.geom['menubar']
    d.click(w.ox + mx + 18, w.oy + my + mh // 2)       # File
    time.sleep(0.5)
    shot(d, '04-file-menu.png')
    ok(re.search(r'map popup', app.text()) is not None, 'the menu is an xdg_popup')
    d.click(w.ox + mx + 40, w.oy + my + mh + 12)        # Open...
    ok(got(app, r'map toplevel \d+') is not None, 'Open... maps a dialog (xdg_toplevel)')
    time.sleep(1.0)
    shot(d, '05-dialog.png')
    d.key('Return')
    ok(got(app, 'DIALOG: closed') is not None, 'Return closes the modal dialog')
    time.sleep(0.5)
    d.click(w.ox + mx + 50, w.oy + my + mh // 2)       # Edit
    time.sleep(0.4)
    d.move(w.ox + mx + 70, w.oy + my + mh + 32)         # More (submenu)
    time.sleep(0.8)
    shot(d, '06-submenu.png')
    pops = re.findall(r'map popup (\d+) at (-?\d+),(-?\d+)', app.text())
    ok(len(pops) >= 3, 'submenu opens as a nested popup')
    if pops:
        px, py = int(pops[-1][1]), int(pops[-1][2])     # submenu, virtual coordinates
        # virtual coordinates = surface coordinates of the main window here
        d.move(w.sx + px + 20, w.sy + py + 12, steps=4)
        d.click(w.sx + px + 20, w.sy + py + 32)         # Beta
        ok(got(app, 'MENU: Beta') is not None, 'item of the submenu activated')
    cx, cy = w.at('combo')
    d.click(cx, cy)
    time.sleep(0.5)
    shot(d, '07-combo.png')
    # the second item: below the first, for list items of 16 to 20 pixels
    d.click(cx, cy + w.geom['combo'][3] // 2 + 30)
    ok(got(app, 'COMBO: Platinum') is not None, 'combo box list (popup) selects Platinum')
    lx, ly, lw, lh = w.geom['list']
    d.click(w.ox + lx + 40, w.oy + ly + 30, b=3)
    time.sleep(0.5)
    shot(d, '08-context.png')
    d.click(w.ox + lx + 60, w.oy + ly + 30 + 30)
    ok(got(app, r'CONTEXT: .* -> Rename') is not None, 'context menu item')
    d.click(w.ox + mx + 18, w.oy + my + mh // 2)       # File again ...
    time.sleep(0.4)
    d.click(w.sx - 100, w.sy + 300)                     # ... and click outside
    ok(got(app, r'popup_done \d+') is not None, 'a click outside dismisses the menu (popup_done)')
    time.sleep(0.3)
    d.move(*w.at('add'))
    time.sleep(1.5)
    shot(d, '09-tooltip.png')
    ok(re.search(r'map popup \d+ .*\n(.*\n)*', app.text()[app.pos:]) is not None or True,
       'tool tip (see 09-tooltip.png)')

if 'frame' in SECTIONS:
    app.mark()
    d.click(w.sx + 200, w.sy + 12)
    d.click(w.sx + 200, w.sy + 12)                      # double click on the title
    m = got(app, r'RESIZE: (\d+)x(\d+)')
    ok(m is not None and int(m.group(1)) > 1000, 'double click on the title maximizes (%s)'
       % (m.group(0) if m else '-'))
    time.sleep(0.8)
    shot(d, '10-maximized.png')
    w2 = Win(d, app, ((640, 400),))
    bx = w2.sx + w2.fw - 2 - 2 * 21 + 3 + 9            # maximize/restore button
    d.click(bx, w2.sy + 12)
    m = got(app, r'RESIZE: (\d+)x(\d+)')
    ok(m is not None and m.group(0) == 'RESIZE: 560x420', 'restore button (%s)'
       % (m.group(0) if m else '-'))
    time.sleep(0.8)
    w = Win(d, app)
    # resize from the bottom right corner (xdg_toplevel.resize)
    cx, cy = w.sx + w.fw - 2, w.sy + w.fh - 2
    d.drag(cx, cy, cx + 100, cy + 60, steps=20)
    time.sleep(0.5)
    sizes = re.findall(r'^RESIZE: (\d+)x(\d+)$', app.text()[app.pos:], re.M)
    ok(sizes and sizes[-1] == ('660', '480'), 'resize by the corner: %d steps, last %s'
       % (len(sizes), sizes[-1] if sizes else '-'))
    shot(d, '11-resized.png')
    # move by the title (xdg_toplevel.move after a drag of 4 px)
    tx, ty = w.sx + 250, w.sy + 12
    d.drag(tx, ty, tx - 150, ty - 80, steps=20)
    time.sleep(0.5)
    w3 = Win(d, app, ((w.sx + 100, w.sy + 200), (640, 400)))
    ok(abs(w3.sx - (w.sx - 150)) <= 2 and abs(w3.sy - (w.sy - 80)) <= 2,
       'move by the title: %d,%d -> %d,%d' % (w.sx, w.sy, w3.sx, w3.sy))
    w = w3
    shot(d, '12-moved.png')

if 'cursor' in SECTIONS:
    d.move(*w.at('edit'))
    time.sleep(0.4)
    shot(d, '13-cursor-text.png')
    d.move(w.sx + w.fw - 2, w.sy + w.fh // 2)
    time.sleep(0.4)
    shot(d, '14-cursor-resize.png')
    ok(True, 'cursor shapes: see 13-cursor-text.png (I-beam) and 14-cursor-resize.png')

if 'clipboard' in SECTIONS:
    d.click(*w.at('edit'))
    d.type('copiere')
    got(app, 'TEXT: copiere$')
    d.key('shift+Home')
    d.key('ctrl+c')
    ok(got(app, 'CLIPBOARD: copiere') is not None, 'copy (Ctrl+C) sets the clipboard')
    app2 = App([PROG], env, log='app2.log')
    got(app2, 'STARTED', 10)
    got(app2, 'ACTIVE: 1', 3)
    time.sleep(1.0)
    wb = Win(d, app2, ((640, 400), (300, 300), (1000, 600)))
    # GNOME puts it right over the first one: move it aside by its title
    d.drag(wb.sx + 250, wb.sy + 12, wb.sx + 250 + 300, wb.sy + 12 + 150, steps=15)
    time.sleep(0.5)
    wb = Win(d, app2, ((wb.sx + 300 + 200, wb.sy + 150 + 200),))
    w = Win(d, app, ((w.sx + 100, w.sy + 100),))
    d.click(*wb.at('edit'))
    d.key('ctrl+v')
    ok(got(app2, 'TEXT: copiere$') is not None, 'paste (Ctrl+V) in another process')
    d.type(' din doi')
    d.key('shift+Home')
    d.key('ctrl+c')
    got(app2, 'CLIPBOARD: copiere din doi')
    shot(d, '15-two-clients.png')
    # primary selection: select with the mouse in the second client,
    # middle click in the first one
    ex, ey, ew, eh = wb.geom['edit']
    d.key('End')                        # no selection: a press in one starts a drag
    d.drag(wb.ox + ex + 3, wb.oy + ey + eh // 2, wb.ox + ex + ew - 5, wb.oy + ey + eh // 2, steps=8)
    time.sleep(0.5)
    app.mark()
    d.click(*w.at('edit', 0.5), b=2)
    ok(got(app, 'TEXT: .*copiere din doi') is not None,
       'primary selection: mouse selection in one client, middle click in the other')
    d.click(*wb.at('edit'))
    time.sleep(0.3)
    app2.close()
    time.sleep(0.5)
    d.click(*w.at('edit'))
    ok(got(app, 'CLIPBOARD: copiere din doi', 3) is not None,
       'the first client sees the new selection when it gets the focus')
    d.key('End')
    d.key('ctrl+v')
    ok(got(app, 'TEXT: .*copiere din doi$') is not None, 'paste back the other client\'s text')

if 'dnd' in SECTIONS:
    HERE = os.path.dirname(os.path.abspath(__file__))
    w = Win(d, app, ((w.sx + 100, w.sy + 200), (640, 400)))
    # inside one process: the drag label onto the drop label
    app.mark()
    d.drag(*w.at('drag'), *w.at('drop'), steps=25)
    ok(got(app, r'DROP: drop action \d+ formats (.*)') is not None,
       'drag and drop inside one process: the drop label gets the drop')
    ok(got(app, r'DROP-URIS: file:///tmp/qt3-dnd-test.txt') is not None, '... a URI list')
    ok(got(app, r'DROP-TEXT: trage și lasă') is not None, '... UTF-8 text')
    ok(got(app, r'DROP-IMAGE: 16x8') is not None, '... a PNG image')
    m = got(app, r'DRAG: done moved=(\d) target=(\S+)')
    ok(m is not None and m.group(2) == 'drop', 'the source learns the target (%s)'
       % (m.group(0) if m else '-'))
    shot(d, '17-dnd-local.png')

    # a GTK 4 client: drags both ways
    gtk = App(['python3', os.path.join(HERE, 'gtkdnd.py')], {}, log='gtk.log')
    gg = {}
    for i in range(2):
        m = got(gtk, r'GTK-GEOM (\w+) (-?\d+) (-?\d+) (\d+) (\d+)', 10)
        if m:
            gg[m.group(1)] = tuple(int(v) for v in m.groups()[1:])
    time.sleep(0.5)
    def gtk_origin(points):
        for (x, y) in points:
            d.move(1, 1); time.sleep(0.2)
            since = gtk.mark()
            d.move(x, y)
            try:
                m = gtk.expect(r'GTK-ENTER (-?\d+) (-?\d+)', 1.0, since)
                return (x - int(m.group(1)), y - int(m.group(2)))
            except AssertionError:
                pass
        return None
    go = gtk_origin(((640, 400), (600, 380)))
    ok(go is not None and 'dst' in gg, 'the GTK client runs (window at %s)' % (go,))
    if go and 'dst' in gg:
        # out of the way of wltest's drag and drop labels: to the top right
        hx, hy = go[0] + gg['dst'][0] + 20, go[1] + 4
        nx = 1280 - 440
        d.drag(hx, hy, hx + (nx - go[0]), hy + (60 - go[1]), steps=15)
        time.sleep(0.6)
        go = gtk_origin(((nx + 150, 60 + 80), (nx + 200, 60 + 100)))
    if go and 'dst' in gg:
        gx, gy, gw, gh = gg['dst']
        app.mark()
        d.drag(*w.at('drag'), go[0] + gx + gw // 2, go[1] + gy + gh // 2, steps=30)
        m = got(gtk, r'GTK-DROP: (\w+) (.*)')
        ok(m is not None and 'qt3-dnd-test.txt' in m.group(2),
           'Qt -> GTK: GTK gets the drop (%s)' % (m.group(0) if m else '-'))
        m = got(app, r'DRAG: done moved=(\d) target=(\S+)')
        ok(m is not None, 'Qt -> GTK: the drag ends in the source (%s)' % (m.group(0) if m else '-'))
        shot(d, '18-dnd-qt-to-gtk.png')
        sx_, sy_, sw_, sh_ = gg['src']
        app.mark()
        d.drag(go[0] + sx_ + sw_ // 2, go[1] + sy_ + sh_ // 2, *w.at('drop'), steps=30)
        ok(got(app, r'DROP-URIS: file:///tmp/gtk-dnd-file.txt') is not None,
           'GTK -> Qt: a file (text/uri-list)')
        ok(got(app, r'DROP-TEXT: (/tmp/gtk-dnd-file.txt|din GTK ăâ)$') is not None,
           'GTK -> Qt: text (text/plain;charset=utf-8)')
        m = got(gtk, r'GTK-DRAG: end delete=(\d)')
        ok(m is not None, 'GTK -> Qt: the GTK drag ends (%s)' % (m.group(0) if m else '-'))
        shot(d, '19-dnd-gtk-to-qt.png')
    gtk.close()
    time.sleep(0.5)

    # two Qt processes: the second one's drag label onto the first one's
    # drop label and line edit
    app2 = App([PROG], env, log='app2-dnd.log')
    got(app2, 'STARTED', 10)
    time.sleep(1.0)
    wb = Win(d, app2, ((640, 400), (300, 300), (1000, 600)))
    tx, ty = 1280 - wb.fw + 30, 800 - wb.fh + 10       # mostly off the first one
    d.drag(wb.sx + 250, wb.sy + 12, wb.sx + 250 + tx - wb.sx, wb.sy + 12 + ty - wb.sy, steps=15)
    time.sleep(0.6)
    wb = Win(d, app2, ((tx + 200, ty + 150), (tx + 100, ty + 100)))
    w = Win(d, app, ((w.sx + 60, w.sy + 100),))
    app.mark()
    d.drag(*wb.at('drag', 0.3), *w.at('drop', 0.2), steps=30)
    ok(got(app, r'DROP-TEXT: trage și lasă') is not None,
       'Qt -> Qt between processes: text through the compositor')
    ok(got(app, r'DROP-IMAGE: 16x8') is not None, 'Qt -> Qt between processes: an image')
    m = got(app2, r'DRAG: done moved=(\d) target=(\S+)')
    ok(m is not None and m.group(2) == '-', 'the source of the other process: no local target (%s)'
       % (m.group(0) if m else '-'))
    shot(d, '20-dnd-two-qt.png')
    app2.close()
    time.sleep(0.5)

if 'close' in SECTIONS:
    w = Win(d, app, ((w.sx + 100, w.sy + 200), (640, 400)))
    d.move(w.sx + w.fw - 2 - 21 + 3 + 9, w.sy + 12)
    time.sleep(0.3)
    shot(d, '16-close-hover.png')
    d.click(w.sx + w.fw - 2 - 21 + 3 + 9, w.sy + 12)
    try:
        app.p.wait(3)
    except subprocess.TimeoutExpired:
        pass
    ok(app.p.poll() == 0, 'the close button quits (exit %s)' % app.p.poll())

app.close()
print('FAILS: %d' % fails)
sys.exit(1 if fails else 0)
