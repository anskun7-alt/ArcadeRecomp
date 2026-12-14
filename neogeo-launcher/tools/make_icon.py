#!/usr/bin/env python3
"""Draws the application icon: a black arcade stick in three-quarter view, in the style of 16-bit pixel art.

The pad is modelled as a few simple solids (case with a recessed dish and button channel, four buttons, two
small pills, shaft, ball, cable), ray-cast on a 128x128 grid with a fixed light, quantised to a small palette
per material and outlined, then scaled 2x with nearest neighbour to 256x256. Original artwork, no text or logos.

usage: tools/make_icon.py [packaging/neogeo-launcher.png]     (needs Pillow and numpy)
"""
import math
import os
import sys

import numpy as np
from PIL import Image

N = 128
OUT = sys.argv[1] if len(sys.argv) > 1 else os.path.join(os.path.dirname(__file__), '..', 'packaging', 'neogeo-launcher.png')

# ---- model (units: x to the right, y to the back, z up; the case spans x 0..W, y 0..D) ----
W, D, R_CORNER = 100.0, 66.0, 5.0
def ztop(y): return 10.0 + 3.0 * y / D                    # slightly wedge-shaped: higher at the back

DISH_C, DISH_R = (23.0, 38.0), 15.0
BUTTONS = [(47.0, 11.5), (58.5, 22.0), (71.0, 28.5), (84.0, 31.5)]  # A..D along a rising curve
BTN_R, CH_R = 4.8, 7.8                                    # button radius, half width of the channel
PILLS = [(50.0, 53.0), (64.0, 48.0)]                      # select, start
PILL_HALF, PILL_R = 3.2, 2.4
SHAFT_R, BALL_R = 1.7, 8.5
BALL_C = (DISH_C[0], DISH_C[1], ztop(DISH_C[1]) + 20.0)
CABLE = [(W - 4, D - 16, 4.5), (W + 6, D - 14, 4.5), (W + 14, D - 8, 4.0), (W + 30, D + 2, 4.0)]
CABLE_R = 1.6

# ---- camera: orthographic, turned so the front edge falls to the right and the right side shows ----
TH, PH = math.radians(-17), math.radians(36)
ct, st, cp, sp = math.cos(TH), math.sin(TH), math.cos(PH), math.sin(PH)
DIR = np.array([cp * st, cp * ct, -sp])                   # viewing direction in model space
V = -DIR
L = np.array([-0.55, -0.45, 0.70]); L /= np.linalg.norm(L)
HV = (L + V) / np.linalg.norm(L + V)


def project(x, y, z):
    xr, yr = x * ct - y * st, x * st + y * ct
    return xr, yr * sp + z * cp                           # screen x, screen height


pts = [project(x, y, z) for x in (0, W) for y in (0, D) for z in (0, ztop(y))]
pts += [project(BALL_C[0], BALL_C[1], BALL_C[2] + BALL_R + 1)]
xs, hs = [p[0] for p in pts], [p[1] for p in pts]
S = (N - 10) / max(max(xs) - min(xs), max(hs) - min(hs))
OX = (N - (max(xs) - min(xs)) * S) / 2 - min(xs) * S
OY = (N + (max(hs) - min(hs)) * S) / 2 + min(hs) * S + 3

# per-pixel rays
I, J = np.meshgrid(np.arange(N) + 0.5, np.arange(N) + 0.5)
XR, VV = (I - OX) / S, (OY - J) / S


def at(t):
    yr = VV * sp + t * cp
    z = VV * cp - t * sp
    return XR * ct + yr * st, -XR * st + yr * ct, z


# ---- surfaces ----
def seg_dist(px_, py_, a, b):
    ax, ay = a; bx, by = b
    vx, vy = bx - ax, by - ay
    u = np.clip(((px_ - ax) * vx + (py_ - ay) * vy) / (vx * vx + vy * vy), 0, 1)
    return np.hypot(px_ - ax - u * vx, py_ - ay - u * vy)


def channel_dist(x, y):
    return np.minimum.reduce([seg_dist(x, y, BUTTONS[k], BUTTONS[k + 1]) for k in range(3)])


def recess(x, y):
    rd = np.hypot(x - DISH_C[0], y - DISH_C[1]) / DISH_R
    dish = np.where(rd < 1, 1.8 * (1 - rd * rd), 0)
    ch = 2.4 * np.clip((CH_R - channel_dist(x, y)) / 0.9, 0, 1)
    return np.maximum(dish, ch)


def height(x, y): return ztop(y) - recess(x, y)


def rect_edge(x, y):
    """offset from the inner rounded-rectangle core and the distance into the case from its edge"""
    dx = x - np.clip(x, R_CORNER, W - R_CORNER)
    dy = y - np.clip(y, R_CORNER, D - R_CORNER)
    return dx, dy, R_CORNER - np.hypot(dx, dy)


def inside_case(x, y, z):
    return (rect_edge(x, y)[2] >= 0) & (z >= 0) & (z <= height(x, y))


def button_top(d): return 1.6 - 0.6 * (d / BTN_R) ** 2


def inside_button(x, y, z, c):
    d = np.hypot(x - c[0], y - c[1])
    return (d <= BTN_R) & (z >= ztop(c[1]) - 2.6) & (z <= ztop(c[1]) + button_top(d))


def pill_dist(x, y, c):
    return np.hypot(x - np.clip(x, c[0] - PILL_HALF, c[0] + PILL_HALF), y - c[1])


def inside_pill(x, y, z, c):
    return (pill_dist(x, y, c) <= PILL_R) & (z >= ztop(c[1]) - 1) & (z <= ztop(c[1]) + 1.2)


def inside_shaft(x, y, z):
    return (np.hypot(x - DISH_C[0], y - DISH_C[1]) <= SHAFT_R) & (z >= ztop(DISH_C[1]) - 3) & (z <= BALL_C[2])


def inside_ball(x, y, z):
    return (x - BALL_C[0]) ** 2 + (y - BALL_C[1]) ** 2 + (z - BALL_C[2]) ** 2 <= BALL_R ** 2


def cable_near(x, y, z):
    best = np.full(x.shape, 1e9); nx = np.zeros_like(x); ny = np.zeros_like(x); nz = np.zeros_like(x)
    for a, b in zip(CABLE, CABLE[1:]):
        a, b = np.array(a), np.array(b)
        v = b - a
        u = np.clip(((x - a[0]) * v[0] + (y - a[1]) * v[1] + (z - a[2]) * v[2]) / v.dot(v), 0, 1)
        qx, qy, qz = x - a[0] - u * v[0], y - a[1] - u * v[1], z - a[2] - u * v[2]
        dd = np.sqrt(qx * qx + qy * qy + qz * qz)
        m = dd < best
        best = np.where(m, dd, best); nx = np.where(m, qx, nx); ny = np.where(m, qy, ny); nz = np.where(m, qz, nz)
    return best, nx, ny, nz


SOLIDS = ['case', 'button0', 'button1', 'button2', 'button3', 'pill0', 'pill1', 'shaft', 'ball', 'cable']


def inside(name, x, y, z):
    if name == 'case': return inside_case(x, y, z)
    if name.startswith('button'): return inside_button(x, y, z, BUTTONS[int(name[-1])])
    if name.startswith('pill'): return inside_pill(x, y, z, PILLS[int(name[-1])])
    if name == 'shaft': return inside_shaft(x, y, z)
    if name == 'ball': return inside_ball(x, y, z)
    return cable_near(x, y, z)[0] <= CABLE_R


# ---- ray march: first hit per pixel ----
hit = np.full((N, N), -1)
T = np.full((N, N), np.inf)
HX, HY, HZ = np.zeros((N, N)), np.zeros((N, N)), np.zeros((N, N))
for t in np.arange(-120, 120, 0.12):
    todo = hit < 0
    if not todo.any(): break
    x, y, z = at(t)
    for k, name in enumerate(SOLIDS):
        m = todo & inside(name, x, y, z)
        if m.any():
            hit[m] = k; T[m] = t; HX[m] = x[m]; HY[m] = y[m]; HZ[m] = z[m]
            todo &= ~m

# ---- normals ----
def norm(nx, ny, nz):
    l = np.sqrt(nx * nx + ny * ny + nz * nz) + 1e-9
    return nx / l, ny / l, nz / l


NX, NY, NZ = np.zeros((N, N)), np.zeros((N, N)), np.ones((N, N))
x, y, z = HX, HY, HZ
# case: top surface (height field with a rounded rim) or the vertical wall
e = 0.25
hx = (height(x + e, y) - height(x - e, y)) / (2 * e)
hy = (height(x, y + e) - height(x, y - e)) / (2 * e)
dx, dy, into = rect_edge(x, y)
od = np.hypot(dx, dy) + 1e-9
rim = np.clip((1.8 - into) / 1.8, 0, 1) * 2.0
is_top = z > height(x, y) - 0.35
tnx, tny, tnz = norm(-hx + dx / od * rim, -hy + dy / od * rim, np.ones_like(x))
wnx, wny, wnz = norm(dx, dy, np.zeros_like(x))
m = hit == 0
NX[m] = np.where(is_top, tnx, wnx)[m]; NY[m] = np.where(is_top, tny, wny)[m]; NZ[m] = np.where(is_top, tnz, wnz)[m]
for k, c in enumerate(BUTTONS):
    m = hit == 1 + k
    d = np.hypot(x - c[0], y - c[1])
    on_top = z > ztop(c[1]) + button_top(d) - 0.3
    a, b, cc = norm(1.2 * (x - c[0]) / BTN_R ** 2, 1.2 * (y - c[1]) / BTN_R ** 2, np.ones_like(x))
    sa, sb, sc = norm(x - c[0], y - c[1], np.zeros_like(x))
    NX[m] = np.where(on_top, a, sa)[m]; NY[m] = np.where(on_top, b, sb)[m]; NZ[m] = np.where(on_top, cc, sc)[m]
for k, c in enumerate(PILLS):
    m = hit == 5 + k
    qx, qy = x - np.clip(x, c[0] - PILL_HALF, c[0] + PILL_HALF), y - c[1]
    a, b, cc = norm(qx, qy, np.full_like(x, 1.4))
    NX[m] = a[m]; NY[m] = b[m]; NZ[m] = cc[m]
m = hit == 7
a, b, cc = norm(x - DISH_C[0], y - DISH_C[1], np.zeros_like(x))
NX[m] = a[m]; NY[m] = b[m]; NZ[m] = cc[m]
m = hit == 8
a, b, cc = norm(x - BALL_C[0], y - BALL_C[1], z - BALL_C[2])
NX[m] = a[m]; NY[m] = b[m]; NZ[m] = cc[m]
m = hit == 9
_, a, b, cc = cable_near(x, y, z)
a, b, cc = norm(a, b, cc)
NX[m] = a[m]; NY[m] = b[m]; NZ[m] = cc[m]

# ---- shading and palettes ----
BLACK_PLASTIC = [(9, 9, 12), (17, 17, 22), (26, 26, 33), (36, 36, 45), (48, 48, 59), (63, 63, 76), (84, 84, 100),
                 (116, 116, 134)]
GREY_PLASTIC = [(26, 26, 33), (40, 40, 50), (56, 56, 69), (74, 74, 90), (94, 94, 112), (118, 118, 138),
                (150, 150, 170), (196, 196, 214)]
GLINT = (236, 238, 248)
OUTLINE = (4, 4, 7)

diff = np.clip(NX * L[0] + NY * L[1] + NZ * L[2], 0, 1)
spec = np.clip(NX * HV[0] + NY * HV[1] + NZ * HV[2], 0, 1)
img = np.zeros((N, N, 4), np.uint8)
for k, name in enumerate(SOLIDS):
    m = hit == k
    if not m.any(): continue
    grey = name.startswith('button') or name.startswith('pill')
    pal = GREY_PLASTIC if grey else BLACK_PLASTIC
    shade = 0.12 + 0.66 * diff
    if name == 'case':
        # the recesses lie in their own shadow a little
        shade = shade - 0.22 * np.clip((recess(x, y) - 0.3) / 2.1, 0, 1)
        # polished bevel: a bright line along the top edges that face the light (front and left)
        facing = np.clip(-(dx * 0.55 + dy * 0.8) / od, 0, 1)
        shade = shade + np.where(is_top & (into < 1.6), 0.45 * facing, 0)
    if name == 'ball':
        shade = shade + 0.35 * spec ** 6
    if grey:
        shade = shade + 0.25 * spec ** 8
    idx = np.clip(np.round(shade * (len(pal) - 1)), 0, len(pal) - 1).astype(int)
    col = np.array(pal)[idx]
    if name == 'ball':
        g = spec ** 60 > 0.5
        col[g] = GLINT
    img[m, :3] = col[m]
    img[m, 3] = 255

# ---- outlines: around the silhouette, and on the far side wherever one part stands in front of another ----
out = np.zeros((N, N), bool)
hp = np.pad(hit, 1, constant_values=-1)
tp = np.pad(T, 1, constant_values=np.inf)
for dy_, dx_ in ((0, 1), (0, -1), (1, 0), (-1, 0)):
    hq = hp[1 + dy_:1 + dy_ + N, 1 + dx_:1 + dx_ + N]
    tq = tp[1 + dy_:1 + dy_ + N, 1 + dx_:1 + dx_ + N]
    # this pixel is empty and borders the pad
    out |= (hit < 0) & (hq >= 0)
    # this pixel belongs to a part further away than its neighbour
    out |= (hit >= 0) & (hq >= 0) & (hq != hit) & (T > tq + 1.5)
img[out] = OUTLINE + (255,)

Image.fromarray(img, 'RGBA').resize((N * 2, N * 2), Image.NEAREST).save(OUT)
print(OUT)
