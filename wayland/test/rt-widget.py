"""rtwidget (a top-level without text) on X11 (rootful Xwayland :N) and
natively on Wayland, the same binary:
   run-headless.sh --xwayland :84 rt-widget.py <rtwidget> <shotdir> [x11|wayland ...]
Checks that it paints, finds the window through its MOVE trace, clicks the
top-level and a child (PRESS, the dot and the cross are painted), hovers
the children (their cursors: pointing hand, I-beam, a bitmap cursor),
types keys (KEY), sets and restores the wait override cursor, and takes
screenshots (with the pointer) on the way."""
import os, sys, time
from wldrive import App, Driver, check

PROG, SHOTS = sys.argv[1], sys.argv[2]
PLATFORMS = sys.argv[3:] or ['x11', 'wayland']
os.makedirs(SHOTS, exist_ok=True)
d = Driver()
time.sleep(3)
d.key('Escape')            # GNOME Shell's overview at start
time.sleep(1)
fails = 0


def locate(app):
    """The screen position of the top-level's (0,0), from its MOVE trace."""
    pts = [(640, 400), (400, 300), (900, 500), (300, 200), (200, 150), (500, 250)]
    for (x, y) in pts:
        d.move(1, 1)
        time.sleep(0.2)
        since = app.mark()
        d.move(x, y)
        try:
            m = app.expect(r'MOVE (-?\d+) (-?\d+)', 1.0, since)
        except AssertionError:
            continue
        return (x - int(m.group(1)), y - int(m.group(2)))
    raise AssertionError('window not found under the pointer')


def shot(plat, name):
    fn = os.path.join(SHOTS, 'w-%s-%s.png' % (plat, name))
    d.screenshot(fn)
    return fn


for plat in PLATFORMS:
    env = {'QT3_PLATFORM': plat}
    if plat == 'wayland':
        env['DISPLAY'] = ''
    app = App([PROG], env, log='rtwidget-%s.log' % plat)
    try:
        app.expect('STARTED', 10)
        started = True
    except AssertionError as e:
        print(str(e)[:600])
        started = False
    fails += not check(started, '%s: rtwidget paints' % plat)
    if not started:
        app.close()
        continue
    time.sleep(1)
    try:
        ox, oy = locate(app)
        found = True
    except AssertionError as e:
        print(e)
        found = False
    fails += not check(found, '%s: pointer motion reaches the window' % plat)
    if found:
        print('%s: window at %d,%d' % (plat, ox, oy))
        # a click on the top-level: PRESS/RELEASE, a red dot is painted
        app.mark()
        d.click(ox + 250, oy + 112)
        try:
            app.expect(r'PRESS top 250 112 1', 3)
            app.expect(r'RELEASE top 250 112 1', 3)
            ok = True
        except AssertionError as e:
            print(str(e)[:400])
            ok = False
        fails += not check(ok, '%s: click on the top-level' % plat)
        # the children: enter, press (a cross is painted)
        for name, cx in (('red', 60), ('green', 160)):
            app.mark()
            d.move(ox + cx, oy + 180, steps=4)
            time.sleep(0.3)
            d.click(ox + cx, oy + 180)
            try:
                app.expect(r'PRESS %s 40 30 1' % name, 3)
                ok = True
            except AssertionError as e:
                print(str(e)[:400])
                ok = False
            fails += not check(ok, '%s: click on the %s child' % (plat, name))
        # hover: the pointing hand over red, the bitmap cursor over blue
        d.move(ox + 60, oy + 190, steps=3)
        time.sleep(0.5)
        shot(plat, 'hand')
        d.move(ox + 260, oy + 180, steps=3)
        time.sleep(0.5)
        shot(plat, 'bitmap-cursor')
        # keys: the top-level has the focus after the click on it
        d.click(ox + 250, oy + 112)
        time.sleep(0.3)
        app.mark()
        d.type('ab')
        try:
            app.expect(r'KEY 65 a', 3)
            app.expect(r'KEY 66 b', 3)
            ok = True
        except AssertionError as e:
            print(str(e)[:400])
            ok = False
        fails += not check(ok, '%s: key presses' % plat)
        # the wait override cursor over the red child, then restored
        d.move(ox + 60, oy + 190, steps=3)
        d.type('w')
        time.sleep(0.5)
        shot(plat, 'wait')
        d.type('r')
        time.sleep(0.5)
        shot(plat, 'restored')
        app.mark()
        d.type('q')
        time.sleep(1)
        fails += not check(app.p.poll() is not None, '%s: quits on q' % plat)
    app.close()
    print('---- %s log tail' % plat)
    print('\n'.join(app.text().splitlines()[-6:]))
print('FAILS: %d' % fails)
sys.exit(1 if fails else 0)
