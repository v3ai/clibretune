#!/usr/bin/env python3
"""gen_logo.py - write the clibretune logo: a tachometer (white arc, red redline, red needle) on a
dark rounded tile.  The same geometry is drawn by the app at run time (src/app/app_icon.c); keep
the two in step.

    tools/gen_logo.py            writes assets/logo/clibretune.svg (full, for 48 px and up) and
                                 assets/logo/clibretune-small.svg (no ticks, heavier strokes, for
                                 16-32 px), and site/favicon.svg (the small one); then builds
                                 tools/gen_ico.c with the app's renderer and writes
                                 assets/logo/clibretune.ico (the Windows .exe icon)
The web UI's favicon (src/gui/be_web.c) is the small SVG as string literals: update it too
(tests/test_web.c compares the two).
"""
import math
import os
import shutil
import subprocess

S = 512
BG, FG, RED = "#0e0f11", "#ecebe8", "#e0442b"
CX, CY, R = 256, 306, 168          # gauge centre and arc radius in a 512 tile
START, END, REDLINE = 200, -20, 25  # arc from 200 deg (lower left) clockwise to -20 deg; red from 25
NEEDLE = 58                         # needle angle, degrees (0 = right, counterclockwise)


def pt(deg, rad):
    a = math.radians(deg)
    return CX + rad * math.cos(a), CY - rad * math.sin(a)


def arc(d0, d1, rad):
    x0, y0 = pt(d0, rad)
    x1, y1 = pt(d1, rad)
    large = 1 if abs(d0 - d1) > 180 else 0
    return "M%.1f %.1fA%d %d 0 %d 1 %.1f %.1f" % (x0, y0, rad, rad, large, x1, y1)


def logo(small):
    w_arc, w_needle, hub = (56, 44, 42) if small else (40, 30, 30)
    out = ['<svg xmlns="http://www.w3.org/2000/svg" viewBox="0 0 %d %d">' % (S, S),
           '<rect width="%d" height="%d" rx="112" fill="%s"/>' % (S, S, BG),
           '<path d="%s" fill="none" stroke="%s" stroke-width="%d" stroke-linecap="round"/>'
           % (arc(START, REDLINE, R), FG, w_arc),
           '<path d="%s" fill="none" stroke="%s" stroke-width="%d" stroke-linecap="round"/>'
           % (arc(REDLINE, END, R), RED, w_arc)]
    if not small:
        for i in range(9):
            d = START - (START - END) * i / 8.0
            x0, y0 = pt(d, R - 34)
            x1, y1 = pt(d, R - (62 if i % 2 == 0 else 50))
            out.append('<path d="M%.1f %.1fL%.1f %.1f" stroke="%s" stroke-width="%d" '
                       'stroke-linecap="round"/>'
                       % (x0, y0, x1, y1, RED if d <= REDLINE + 0.1 else FG, 14 if i % 2 == 0 else 10))
    nx, ny = pt(NEEDLE, R - (52 if small else 36))
    out.append('<path d="M%d %dL%.1f %.1f" stroke="%s" stroke-width="%d" stroke-linecap="round"/>'
               % (CX, CY, nx, ny, RED, w_needle))
    out.append('<circle cx="%d" cy="%d" r="%d" fill="%s"/>' % (CX, CY, hub, FG))
    out.append('</svg>\n')
    return "\n".join(out)


def main():
    root = os.path.join(os.path.dirname(os.path.abspath(__file__)), "..")
    d = os.path.join(root, "assets", "logo")
    os.makedirs(d, exist_ok=True)
    open(os.path.join(d, "clibretune.svg"), "w").write(logo(False))
    open(os.path.join(d, "clibretune-small.svg"), "w").write(logo(True))
    open(os.path.join(root, "site", "favicon.svg"), "w").write(logo(True))
    cc = os.environ.get("CC") or shutil.which("cc") or shutil.which("gcc")
    if not cc:
        print("gen_logo: no C compiler, assets/logo/clibretune.ico not rewritten")
        return
    os.makedirs(os.path.join(root, "build"), exist_ok=True)
    exe = os.path.join(root, "build", "gen_ico")
    subprocess.check_call([cc, "-O2", "-I" + os.path.join(root, "src"),
                           os.path.join(root, "tools", "gen_ico.c"),
                           os.path.join(root, "src", "app", "app_icon.c"), "-lm", "-o", exe])
    subprocess.check_call([exe, os.path.join(d, "clibretune.ico")])
    subprocess.check_call([exe, "--png", "256", os.path.join(d, "clibretune-256.png")])


if __name__ == "__main__":
    main()
