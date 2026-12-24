"""Save a board without letting pcbnew rewrite the project file.

pcbnew's BOARD.Save() also rewrites itlubs-bench.kicad_pro and drops sections it
does not own (the schematic ERC exclusions), so the project file is restored
byte for byte after every save done by the scripts in this directory."""
import os
import re

# Board outline: board-local mm = KiCad mm - (OX, OY).  v0.9 was W x H from (0, 0); v1.0 grew the
# board upward by a 22 mm strip for the built-in reference device, v1.1 by 13 mm (U27 moved into the
# free top-left corner of the v0.9 area), so the outline runs from y = Y0 (the new top edge) to H.
# Every v0.9 coordinate stays the same.
OX, OY = 100.0, 70.0
W, H = 84.0, 72.0
Y0 = -13.0


def save_board(board, path):
    pro = os.path.splitext(path)[0] + ".kicad_pro"
    keep = open(pro).read() if os.path.exists(pro) else None
    board.Save(path)
    if keep is not None:
        with open(pro, "w") as f:
            f.write(keep)


def remove_uuids(path, uuids):
    """delete tracks / vias by uuid from the .kicad_pcb text (pcbnew Remove() is fragile from SWIG)"""
    txt = open(path).read()
    for u in uuids:
        k = txt.find(f'(uuid "{u}")')
        if k < 0:
            continue
        a = max(txt.rfind("\n\t(segment", 0, k), txt.rfind("\n\t(via", 0, k), txt.rfind("\n\t(arc", 0, k))
        b = txt.find("\n\t)", k)
        if a < 0 or b < 0:
            continue
        txt = txt[:a] + txt[b + 3:]
    open(path, "w").write(txt)


_SEG = re.compile(r'\n\t\(segment\s+\(start ([-\d.]+) ([-\d.]+)\)\s+\(end ([-\d.]+) ([-\d.]+)\)\s+'
                  r'\(width ([\d.]+)\)\s+(?:\(locked yes\)\s+)?\(layer "([^"]+)"\)\s+\(net (\d+)\)\s+'
                  r'\(uuid "([^"]+)"\)')


def _cross(o, a, b):
    return (a[0] - o[0]) * (b[1] - o[1]) - (a[1] - o[1]) * (b[0] - o[0])


def _conflict(p, q, eps=1e-6):
    """p properly crosses q, or p lies collinear inside q (a backtracking stub)."""
    a, b, c, d = p[:2], p[2:4], q[:2], q[2:4]
    d1, d2, d3, d4 = _cross(c, d, a), _cross(c, d, b), _cross(a, b, c), _cross(a, b, d)
    if d1 * d2 < -eps and d3 * d4 < -eps:
        return True
    if abs(d1) < eps and abs(d2) < eps:
        lo = (min(c[0], d[0]) - 1e-4, min(c[1], d[1]) - 1e-4)
        hi = (max(c[0], d[0]) + 1e-4, max(c[1], d[1]) + 1e-4)
        return all(lo[0] <= x <= hi[0] and lo[1] <= y <= hi[1] for x, y in (a, b))
    return False


def dedupe_segments(path):
    """Delete zero-length segments, exact duplicate segments (same ends, layer and net; the widest stays), segments
    lying inside a longer same-net segment, and segments crossing an earlier same-net segment
    on the same layer.  Overlapping / crossing fixed wires make Freerouting's net
    normalization hang ("The normalization of net ... failed")."""
    segs = []
    for m in _SEG.finditer(open(path).read()):
        x0, y0, x1, y1, w, layer, net, uuid = m.groups()
        segs.append(((float(x0), float(y0), float(x1), float(y1)), float(w), layer, net, uuid))
    # widest, then longest first: of an exact duplicate the widest copy stays, and a short
    # stub is tested against the longer segment it lies in
    order = sorted(range(len(segs)), key=lambda i: (-segs[i][1], -abs(segs[i][0][2] - segs[i][0][0])
                                                    - abs(segs[i][0][3] - segs[i][0][1]), i))
    kept, drop = [], []
    for i in order:
        g, _w, layer, net, uuid = segs[i]
        if abs(g[2] - g[0]) + abs(g[3] - g[1]) < 1e-3 or any(l2 == layer and n2 == net and _conflict(g, g2) for g2, _w2, l2, n2, _u in kept):
            drop.append(uuid)
        else:
            kept.append(segs[i])
    remove_uuids(path, drop)
    return len(drop)
