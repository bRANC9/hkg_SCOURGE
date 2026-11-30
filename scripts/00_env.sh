#!/bin/bash
# SPDX-FileCopyrightText: 2026 The SCOURGE Project contributors
# SPDX-License-Identifier: AGPL-3.0-only
# 00_env.sh — create the Python venv used by the build tools.
#
# Build dependencies (deliberately small — no Ghidra needed for builds):
#   pycryptodome, deflate (libdeflate bindings), cryptography.
#   PyQt5 is OPTIONAL (only for the .qm runtime sanity check).
set -euo pipefail
HERE="$(cd "$(dirname "$0")" && pwd)"
source "$HERE/lib.sh"

VENV="${SCOURGE_ROOT}/.venv"
command -v python3 >/dev/null 2>&1 || { echo "python3 is required" >&2; exit 1; }
created_venv=0
if [ ! -x "$VENV/bin/python" ]; then
    python3 -m venv "$VENV"
    created_venv=1
fi
PYTHON="$VENV/bin/python"
missing=()
"$PYTHON" -c 'import Crypto' >/dev/null 2>&1 || missing+=(pycryptodome)
"$PYTHON" -c 'import deflate' >/dev/null 2>&1 || missing+=(deflate)
"$PYTHON" -c 'import cryptography' >/dev/null 2>&1 || missing+=(cryptography)
if [ "${#missing[@]}" -gt 0 ]; then
    if ! "$PYTHON" -m pip --version >/dev/null 2>&1; then
        "$PYTHON" -m ensurepip --upgrade
    fi
    echo "installing missing build packages: ${missing[*]}"
    "$PYTHON" -m pip install --quiet "${missing[@]}"
else
    echo "required build packages already present; reusing $VENV"
fi
# PyQt5 is optional: preserve the first-venv attempt, then skip repeated downloads.
# Set SCOURGE_INSTALL_PYQT5=1 to retry or opt in later.
if "$PYTHON" -c 'import PyQt5' >/dev/null 2>&1; then
    echo "PyQt5 already present (optional .qm check enabled)"
elif [ "$created_venv" = 1 ] || [ "${SCOURGE_INSTALL_PYQT5:-0}" = 1 ]; then
    if ! "$PYTHON" -m pip --version >/dev/null 2>&1; then
        "$PYTHON" -m ensurepip --upgrade
    fi
    "$PYTHON" -m pip install --quiet PyQt5 || echo "(PyQt5 not installed — optional .qm check will be skipped)"
else
    echo "PyQt5 absent (optional; set SCOURGE_INSTALL_PYQT5=1 to install)"
fi

"$VENV/bin/python" - <<'PY'
import Crypto, deflate, cryptography
print("pycryptodome", Crypto.__version__)
print("deflate", deflate.__version__)
print("cryptography", cryptography.__version__)
try:
    import PyQt5  # noqa
    print("PyQt5 ok (optional .qm check enabled)")
except Exception:
    print("(PyQt5 absent — optional .qm check disabled)")
PY
echo "venv ready: $VENV"
