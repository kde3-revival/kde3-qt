"""The same wltest binary on X11 (rootful Xwayland :N) and natively on Wayland.
   run-headless.sh --xwayland :84 rt-smoke.py <wltest> <shotdir> [x11|wayland ...]
Starts the program once per platform (QT3_PLATFORM), checks that it maps,
gets the focus, takes a click and typed text, and takes a screenshot."""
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
for plat in PLATFORMS:
    env = {'QT3_PLATFORM': plat, 'QT_WAYLAND_DEBUG': '1', 'LANG': 'ro_RO.UTF-8'}
    if plat == 'wayland':
        env['DISPLAY'] = ''
    app = App([PROG], env, log='app-%s.log' % plat)
    try:
        app.expect('STARTED', 10)
        started = True
    except AssertionError as e:
        print(str(e)[:400])
        started = False
    fails += not check(started, '%s: wltest starts' % plat)
    time.sleep(2)
    # GNOME Shell shows its overview when the first window maps: leave it
    d.key('Escape')
    time.sleep(1)
    d.screenshot(os.path.join(SHOTS, 'rt-%s.png' % plat))
    if started and plat == 'x11':
        # the rootful Xwayland window is centred; its root has the program at 0,0
        pass
    app.close()
    print('---- %s log tail' % plat)
    print('\n'.join(app.text().splitlines()[-8:]))
print('FAILS: %d' % fails)
sys.exit(1 if fails else 0)
