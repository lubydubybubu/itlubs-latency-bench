#!/bin/sh
# Download the vendor SPICE models into models/vendor/ (git-ignored).
#
# The TI model files say "(C) Texas Instruments Incorporated. All rights reserved." and grant no
# redistribution right, so they are not committed; this script fetches them from ti.com.
# Nexperia (BUK9M15-60E), Littelfuse/Bourns (SMAJ) and Diodes (SS34) block scripted downloads
# (HTTP 403 from their CDNs); run.py uses the generic datasheet-fitted models in
# models/generic/discretes.lib for those parts.  See README.md, "Models".
set -eu
cd "$(dirname "$0")"
mkdir -p models/vendor
tmp=$(mktemp -d)
trap 'rm -rf "$tmp"' EXIT

fetch() {  # fetch <TI literature number> <member path in zip> <output name>
    curl -fsSL --retry 3 -A "Mozilla/5.0" -o "$tmp/$1.zip" "https://www.ti.com/lit/zip/$1"
    python3 -I - "$tmp/$1.zip" "$2" "models/vendor/$3" <<'PY'
import sys, zipfile
z = zipfile.ZipFile(sys.argv[1])
open(sys.argv[3], "wb").write(z.read(sys.argv[2]))
PY
    echo "models/vendor/$3  <- ti.com/lit/zip/$1 ($2)"
}

fetch SBOMBU5 tlv3501.lib tlv3501.lib                                   # TLV3501 PSpice model
fetch SBOC133 OPA365-PSpiceFiles/SCHEMATIC1/TransientAnalysis/OPA365.lib OPA365.lib  # OPA365 (PSpice syntax)
fetch SCDM242 TMUX1101-PSpiceFiles/tmux1101.lib tmux1101.lib            # TMUX1101 (valid at VDD 5 V)
