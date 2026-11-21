"""Run shell commands inside run-headless.sh (Wayland: $WAYLAND_DISPLAY,
X11: $DISPLAY with --xwayland :N); prints their output and exit status.
   run-headless.sh [--xwayland :84] runcmd.py 'cmd1' ['cmd2' ...]"""
import subprocess, sys, time
time.sleep(1)
rc = 0
for cmd in sys.argv[1:]:
    print('$ ' + cmd, flush=True)
    try:
        r = subprocess.run(cmd, shell=True, timeout=300)
        print('exit %d' % r.returncode, flush=True)
        rc |= r.returncode != 0
    except subprocess.TimeoutExpired:
        print('TIMEOUT', flush=True)
        rc = 1
sys.exit(rc)
