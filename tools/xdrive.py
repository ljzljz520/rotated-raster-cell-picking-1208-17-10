#!/usr/bin/env python3
"""Drive the native viewer with real X11 input events via XTest.

Usage: xdrive.py :99

Clicks a grid of points, zooms with the wheel, rotates with r, performs a drag,
then presses q so the app writes its recorded session. Coordinates are in the
viewer's 1000x760 window as placed by the window manager (top-left origin).
"""
import ctypes
import sys
import time

DISPLAY = sys.argv[1] if len(sys.argv) > 1 else ':99'

# The container has libX11 but libXtst only in the extracted Xvfb bundle.
_X11 = ctypes.CDLL('/usr/lib/aarch64-linux-gnu/libX11.so.6')
import glob
_xtst = glob.glob('/tmp/xvfbdeb/root/usr/lib/**.so.6'.replace('**', '*'))
_xtst = [p for p in _xtst if 'libXtst' in p]
_xtst_lib = ctypes.CDLL(_xtst[0] if _xtst else 'libXtst.so.6')

_X11.XOpenDisplay.restype = ctypes.c_void_p
_X11.XDefaultRootWindow.restype = ctypes.c_ulong
_X11.XFlush.argtypes = [ctypes.c_void_p]
_X11.XKeysymToKeycode.argtypes = [ctypes.c_void_p, ctypes.c_ulong]
_X11.XKeysymToKeycode.restype = ctypes.c_uint
_xtst_lib.XTestFakeMotionEvent.argtypes = [ctypes.c_void_p, ctypes.c_int,
                                           ctypes.c_int, ctypes.c_int, ctypes.c_ulong]
_xtst_lib.XTestFakeButtonEvent.argtypes = [ctypes.c_void_p, ctypes.c_uint,
                                           ctypes.c_int, ctypes.c_ulong]
_xtst_lib.XTestFakeKeyEvent.argtypes = [ctypes.c_void_p, ctypes.c_uint,
                                        ctypes.c_int, ctypes.c_ulong]

d = _X11.XOpenDisplay(DISPLAY.encode())
if not d:
    sys.exit(f'cannot open display {DISPLAY}')
disp = ctypes.c_void_p(d)


def move(x, y):
    _xtst_lib.XTestFakeMotionEvent(disp, -1, x, y, 0)
    _X11.XFlush(disp)
    time.sleep(0.04)


def click(x, y):
    move(x, y)
    _xtst_lib.XTestFakeButtonEvent(disp, 1, 1, 0)
    _X11.XFlush(disp)
    time.sleep(0.04)
    _xtst_lib.XTestFakeButtonEvent(disp, 1, 0, 0)
    _X11.XFlush(disp)
    time.sleep(0.07)


def wheel(x, y, up):
    move(x, y)
    b = 4 if up else 5
    _xtst_lib.XTestFakeButtonEvent(disp, b, 1, 0)
    _xtst_lib.XTestFakeButtonEvent(disp, b, 0, 0)
    _X11.XFlush(disp)
    time.sleep(0.08)


def key(ks):
    kc = _X11.XKeysymToKeycode(disp, ks)
    _xtst_lib.XTestFakeKeyEvent(disp, kc, 1, 0)
    _xtst_lib.XTestFakeKeyEvent(disp, kc, 0, 0)
    _X11.XFlush(disp)
    time.sleep(0.1)


# A spread of clicks across the sheet.
for pt in [(560, 330), (600, 360), (500, 300), (450, 400), (640, 420)]:
    click(*pt)
# Zoom in twice.
for _ in range(3):
    wheel(540, 350, True)
for pt in [(520, 340), (560, 380)]:
    click(*pt)
# Rotate.
for _ in range(6):
    key(114)  # 'r'
click(560, 330)
# Drag.
move(470, 360)
_xtst_lib.XTestFakeButtonEvent(disp, 1, 1, 0)
_X11.XFlush(disp)
for i in range(1, 10):
    move(470 + i * 8, 360 + i * 4)
_xtst_lib.XTestFakeButtonEvent(disp, 1, 0, 0)
_X11.XFlush(disp)
time.sleep(0.1)
# Quit so the session is flushed.
key(ord('q'))
print('xdrive: done')
