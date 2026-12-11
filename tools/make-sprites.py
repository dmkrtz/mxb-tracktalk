# Generates the overlay's own sprites for MXB TrackTalk (white + alpha, tinted by the game with the quad colour):
#   corner.tga  - a quarter disc (the rounded corner of a panel: top left; the plugin rotates it for the other corners)
#   keycap.tga  - a rounded square outline (the push-to-talk key)
# Uncompressed 32-bit TGA, bottom-left origin (like MXBMRP3's textures). Usage: python make-sprites.py <out folder>
import math, struct, sys, os

N = 64
SS = 4   # supersampling per axis (smooth edges)


def tga(path, f):
    rows = []
    for y in range(N):
        row = b''
        for x in range(N):
            a = 0
            for sy in range(SS):
                for sx in range(SS):
                    a += f(x + (sx + 0.5) / SS, y + (sy + 0.5) / SS)
            a = int(round(255 * a / (SS * SS)))
            row += bytes((255, 255, 255, a))
        rows.append(row)
    rows.reverse()   # bottom-left origin
    hdr = struct.pack('<BBBHHBHHHHBB', 0, 0, 2, 0, 0, 0, 0, 0, N, N, 32, 0x08)
    open(path, 'wb').write(hdr + b''.join(rows))


def corner(x, y):   # disc centered at the bottom-right corner (image coordinates, y down), radius N
    return 1 if math.hypot(N - x, N - y) <= N else 0


def rrect_sdf(x, y, half, r):   # signed distance to a rounded square centered in the image
    qx = abs(x - N / 2) - (half - r); qy = abs(y - N / 2) - (half - r)
    return math.hypot(max(qx, 0), max(qy, 0)) + min(max(qx, qy), 0) - r


def keycap(x, y):
    d = rrect_sdf(x, y, N / 2 - 2, 12)
    return 1 if -5 <= d <= 0 else 0


out = sys.argv[1] if len(sys.argv) > 1 else '.'
os.makedirs(out, exist_ok=True)
tga(os.path.join(out, 'corner.tga'), corner)
tga(os.path.join(out, 'keycap.tga'), keycap)
print('ok')

def ring(x, y):   # circle outline (the "speaking" ring around an avatar)
    d = math.hypot(x - N / 2, y - N / 2)
    return 1 if N / 2 - 5 <= d <= N / 2 - 0.5 else 0


def seg(px, py, ax, ay, bx, by):   # distance to a line segment
    dx, dy = bx - ax, by - ay
    t = max(0, min(1, ((px - ax) * dx + (py - ay) * dy) / (dx * dx + dy * dy)))
    return math.hypot(px - ax - t * dx, py - ay - t * dy)


def mic(x, y):   # filled capsule, U-shaped holder, stem and base
    if rrect_mic(x, y) <= 0: return 1
    if abs(math.hypot(x - 32, y - 30) - 17) <= 2.6 and y >= 30: return 1
    if seg(x, y, 32, 47, 32, 55) <= 2.6: return 1
    if seg(x, y, 22, 56, 42, 56) <= 2.6: return 1
    return 0


def rrect_mic(x, y):
    qx = abs(x - 32) - 0; qy = abs(y - 22) - 9
    return math.hypot(max(qx, 0), max(qy, 0)) + min(max(qx, qy), 0) - 9


def mic_off(x, y):   # the microphone, struck through (with a gap around the stroke)
    d = seg(x, y, 10, 8, 54, 58)
    if d <= 3: return 1
    if d <= 6.5: return 0
    return mic(x, y)


tga(os.path.join(out, 'ring.tga'), ring)
tga(os.path.join(out, 'mic-off.tga'), mic_off)
print('ok2')