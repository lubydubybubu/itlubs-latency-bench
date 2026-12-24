"""Small ngspice driver shared by run.py: deck parameter substitution, model selection, result loading."""
import os
import re
import shutil
import subprocess
import tempfile

import numpy as np

HERE = os.path.dirname(os.path.abspath(__file__))
DECKS = os.path.join(HERE, "decks")
GENERIC = os.path.join(HERE, "models", "generic")
VENDOR = os.path.join(HERE, "models", "vendor")

# vendor file name -> subckt it provides (TI models, fetched by fetch_models.sh, never committed)
VENDOR_FILES = {"TLV3501": "tlv3501.lib", "OPA365": "OPA365.lib", "TMUX1101": "tmux1101.lib"}


def vendor_available(part):
    return os.path.exists(os.path.join(VENDOR, VENDOR_FILES[part]))


def models_inc(use_vendor):
    """Text of models.inc.  Decks call the *_W wrappers so a corner parameter (tpd, ron) is
    ignored, not an error, when the vendor model has no such parameter."""
    lines = [f".include {os.path.join(GENERIC, 'discretes.lib')}"]
    used = {}
    for part in ("TLV3501", "OPA365"):
        if use_vendor and vendor_available(part):
            lines.append(f".include {os.path.join(VENDOR, VENDOR_FILES[part])}")
            used[part] = "vendor"
        else:
            lines.append(f".include {os.path.join(GENERIC, part + '.lib')}")
            used[part] = "generic"
    tlv_call = ("X1 inp inm shdn vp vn out TLV3501" if used["TLV3501"] == "vendor"
                else "X1 inp inm shdn vp vn out TLV3501 params: tpd={tpd}")
    lines += [".subckt TLV3501_W inp inm shdn vp vn out params: tpd=4.5n", tlv_call, ".ends"]
    # TI's TMUX1101 model only works at VDD = 5 V +-2 % and has no Ron corners: the corner
    # sweep always uses the generic model; run.py cross-checks it against TI's at 5 V.
    if use_vendor == "tmux" and vendor_available("TMUX1101"):
        lines.append(f".include {os.path.join(VENDOR, VENDOR_FILES['TMUX1101'])}")
        lines += [".subckt TMUX1101_W s d sel vdd gnd params: ron=1.8 ttran=12n",
                  "X1 s d sel vdd gnd TMUX1101", ".ends"]
        used["TMUX1101"] = "vendor"
    else:
        lines.append(f".include {os.path.join(GENERIC, 'TMUX1101.lib')}")
        lines += [".subckt TMUX1101_W s d sel vdd gnd params: ron=1.8 ttran=12n",
                  "X1 s d sel vdd gnd TMUX1101 params: ron={ron} ttran={ttran}", ".ends"]
        used["TMUX1101"] = "generic"
    return "\n".join(lines) + "\n", used


def render(deck, params=None, temp=None, tran=None, extra=None):
    """Return deck text with `.param name=value` entries, `.temp` and the `tran` line replaced."""
    text = open(os.path.join(DECKS, deck)).read()
    params = dict(params or {})
    out = []
    for line in text.splitlines():
        if line.lower().startswith(".param "):
            def sub(m):
                k = m.group(1)
                return f"{k}={params.pop(k)}" if k in params else m.group(0)
            line = re.sub(r"(\w+)=(\{[^}]*\}|\S+)", sub, line)
        elif line.lower().startswith(".temp") and temp is not None:
            line = f".temp {temp}"
        elif line.strip().lower().startswith("tran ") and tran is not None:
            line = "tran " + " ".join(str(x) for x in tran)
        out.append(line)
    if params:
        raise KeyError(f"{deck}: unknown parameters {sorted(params)}")
    text = "\n".join(out) + "\n"
    for a, b in (extra or {}).items():
        if a not in text:
            raise KeyError(f"{deck}: text to replace not found: {a!r}")
        text = text.replace(a, b)
    return text


def load_wrdata(path):
    with open(path) as f:
        header = f.readline().split()
    data = np.loadtxt(path, skiprows=1, ndmin=2)
    return {name.lower(): data[:, i] for i, name in enumerate(header)}


def si(v):
    """'30m' -> 0.03 (ngspice suffixes f p n u m k meg g)"""
    v = str(v).strip().lower()
    for suf, k in (("meg", 1e6), ("f", 1e-15), ("p", 1e-12), ("n", 1e-9), ("u", 1e-6), ("m", 1e-3),
                   ("k", 1e3), ("g", 1e9)):
        if v.endswith(suf):
            return float(v[:-len(suf)]) * k
    return float(v)


def run(deck, params=None, temp=None, tran=None, use_vendor=True, extra=None, keep=None, timeout=600):
    """Run one deck; return (vectors dict, models used).  keep: copy the run dir there.
    With `tran` given, a run that stops short of its stop time (ngspice "timestep too small" in
    batch mode still writes the vectors so far) is retried with a smaller maximum step (/2, /4)
    and is an error if it still stops short."""
    if tran is not None and len(tran) > 3:
        for k in (1, 2, 4):
            tr = tuple(tran[:3]) + (f"{si(tran[3]) / k:g}",) + tuple(tran[4:])
            vec, used = _run(deck, params, temp, tr, use_vendor, extra, keep, timeout)
            if vec["time"][-1] >= si(tran[1]) * (1 - 1e-6):
                return vec, used
        raise RuntimeError(f"{deck} {params}: transient stopped at {vec['time'][-1]:.6g} s of {tran[1]}")
    return _run(deck, params, temp, tran, use_vendor, extra, keep, timeout)


def _run(deck, params, temp, tran, use_vendor, extra, keep, timeout):
    d = tempfile.mkdtemp(prefix="sim_")
    try:
        inc, used = models_inc(use_vendor)
        with open(os.path.join(d, "models.inc"), "w") as f:
            f.write(inc)
        with open(os.path.join(d, ".spiceinit"), "w") as f:
            f.write("set ngbehavior=psa\n")  # TI models use PSpice syntax
        with open(os.path.join(d, "deck.cir"), "w") as f:
            f.write(render(deck, params, temp, tran, extra))
        p = subprocess.run(["ngspice", "-b", "deck.cir"], cwd=d, capture_output=True, text=True,
                           timeout=timeout)
        outp = os.path.join(d, "out.dat")
        if not os.path.exists(outp):
            raise RuntimeError(f"{deck} {params}: ngspice failed\n{p.stdout[-3000:]}\n{p.stderr[-3000:]}")
        vec = load_wrdata(outp)
        if keep:
            shutil.copytree(d, keep, dirs_exist_ok=True)
        return vec, used
    finally:
        shutil.rmtree(d, ignore_errors=True)


def cross(t, y, level, direction, t_from=0.0):
    """First time y crosses level in direction ('rise'/'fall') after t_from (linear interp), or None."""
    m = t >= t_from
    t, y = t[m], y[m]
    if direction == "rise":
        idx = np.nonzero((y[:-1] < level) & (y[1:] >= level))[0]
    else:
        idx = np.nonzero((y[:-1] > level) & (y[1:] <= level))[0]
    if len(idx) == 0:
        return None
    i = idx[0]
    return float(t[i] + (level - y[i]) * (t[i + 1] - t[i]) / (y[i + 1] - y[i]))


def at(t, y, t0):
    return float(np.interp(t0, t, y))


# numpy >= 2 renamed trapz to trapezoid; Ubuntu 24.04's python3-numpy is 1.26
trapz = getattr(np, "trapezoid", None) or np.trapz
