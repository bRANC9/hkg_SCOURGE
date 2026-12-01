#!/bin/bash
# SPDX-FileCopyrightText: 2026 The SCOURGE Project contributors
# SPDX-License-Identifier: AGPL-3.0-only

# Mode C UI smoke: install the bundle from the host share (single payload or the
# composed combo, which runs the master installer), then evaluate EVERY page the
# install left in AppHomeScreen with qmlscene.
#
# Why the whole set and not just WifiPage: the pages are injected as instances INTO
# the live QHMI_HomeScreenMain_Advanced.qml, so a page or a component that does not
# load takes the entire home screen down (black screen), not just that page.  The
# check below therefore looks at the store, not the intent: every component a page
# names must exist next to it, the patched Advanced file must stay balanced, and a
# page must not produce a own-type QML error ("X is not a type").  Vendor-module
# import errors are expected in compat mode and are counted, not failed.
#
# This captures QML errors and the install outcome; it is not a screenshot of the
# page and it is not a car test.  The canonical page is HomeScreen/WifiPage.qml,
# which is how this probe started; the rest of the pages ride along.
set -u
export PATH=/bin:/sbin:/usr/bin:/usr/sbin:/app/bin:/usr/bin/qt5
export XDG_RUNTIME_DIR=/var/run/user/root
export LD_LIBRARY_PATH=/app/lib:/usr/lib
# Host-run courtesy: the installer beeps, and a laptop does not need to hear it.
export SCOURGE_NO_BEEP=1

mkdir -p /rw_data/var/run/user/root /rw_data/var/log
chmod 700 /rw_data/var/run/user/root
cp /etc/passwd.legacy /tmp/passwd 2>/dev/null || true
ln -sf /etc/shadow.Global /tmp/shadow 2>/dev/null || true

QML_ROOT=/app/share/AppHomeScreen/qml_eco3.0
COMBO=0
if [ ! -f /media/host/run_stuff.sh ]; then
    echo 'HARNESS_BLOCKED payload share missing; pass --share <bundle dir>'
    exit 77
fi
if [ -d /media/host/combo ]; then
    COMBO=1
    # The master reads MODE from the share or from the environment; a host share is
    # usually read-only, so the environment carries it.
    export SCOURGE_MODE=${SCOURGE_MODE:-all}
elif [ ! -d /media/host/payload ]; then
    echo 'HARNESS_BLOCKED share has neither payload/ nor combo/'
    exit 77
fi

USB_DIR=/media/host sh /media/host/run_stuff.sh >/tmp/install.log 2>&1 || true
echo '=== INSTALL RESULT ==='
tail -25 /media/host/run_stuff_result.txt 2>/dev/null || echo '(no run_stuff_result.txt)'
echo '=== INSTALL LOG (tail) ==='
tail -25 /tmp/install.log 2>&1

# A failed stage stops the combo at that stage, so the reason lives in the guest
# log, not in the result file: the share can be read-only and the stage cannot
# write its own result there.
echo '=== GUEST LOGS ==='
for f in /rw_data/combo/combo.log /rw_data/combo/stages.log /rw_data/combo.log /rw_data/stages.log; do
    [ -f "$f" ] || continue
    echo "--- $f (tail) ---"
    tail -50 "$f"
done
echo '--- /rw_data tree ---'
ls /rw_data 2>/dev/null | tr '\n' ' '; echo
for f in /rw_data/*/install.log /rw_data/*/*.log; do
    [ -f "$f" ] || continue
    echo "--- $f (tail) ---"
    tail -12 "$f"
done
for f in /rw_data/*/run_stuff_result.txt; do
    [ -f "$f" ] || continue
    echo "--- $f ---"
    tail -6 "$f"
done

pages=""
for f in "$QML_ROOT"/HomeScreen/*Page.qml; do
    [ -f "$f" ] || continue
    pages="$pages $(basename "$f")"
done
pages=${pages:-}
pages=${pages# }
if [ -z "$pages" ]; then
    echo 'HARNESS_FAIL wifi-install (no *Page.qml installed)'
    exit 1
fi
echo "installed pages: $pages"

ADV="$QML_ROOT/HomeScreen/QHMI_HomeScreenMain_Advanced.qml"
if [ -f "$ADV" ]; then
    opens=$(tr -cd '{' < "$ADV" | wc -c)
    closes=$(tr -cd '}' < "$ADV" | wc -c)
    echo "advanced: braces {=$opens }=$closes"
    if [ "$opens" != "$closes" ]; then
        echo 'HARNESS_FAIL wifi-install (patched Advanced file is unbalanced -> home screen cannot load)'
        exit 1
    fi
    for p in $pages; do
        type=${p%.qml}
        if grep -q "$type[[:space:]]*{" "$ADV" 2>/dev/null; then
            echo "advanced references $type"
        elif [ "$COMBO" = 1 ]; then
            echo "note: $type is installed but not injected into Advanced"
        fi
    done
else
    echo 'note: no Advanced file in this image'
fi

missing=0
for p in $pages; do
    for type in $(grep -oE '^[[:space:]]*[A-Z][A-Za-z0-9_]*[[:space:]]*\{' "$QML_ROOT/HomeScreen/$p" 2>/dev/null |
                  tr -d ' {' | sort -u); do
        case "$type" in
            S*|*Tile|SCanModel|WifiButton|TweaksButton|BatteryTile|AmbientTile) ;;
            *) continue ;;
        esac
        if [ ! -f "$QML_ROOT/component/$type.qml" ] && [ ! -f "$QML_ROOT/component/common/$type.qml" ]; then
            echo "MISSING COMPONENT: $type (needed by $p)"
            missing=1
        fi
    done
done
if [ "$missing" != 0 ]; then
    echo 'HARNESS_FAIL wifi-install (a page names a component that was not installed)'
    exit 1
fi
echo 'HARNESS_CHECK wifi-install PASS'

export QML2_IMPORT_PATH="$QML_ROOT:/app/share/AppHomeScreen"
parsed=0
own_errors=0
for p in $pages; do
    log=/tmp/qml-$p.log
    ( QT_QPA_PLATFORM=offscreen QT_QUICK_BACKEND=software \
        /usr/bin/qt5/qmlscene --quit "$QML_ROOT/HomeScreen/$p" >"$log" 2>&1 || true ) 2>/dev/null
    grep -Eq 'qml:' "$log" && parsed=$((parsed + 1))
    errs=$(grep -aE 'is not a type|Cannot assign to non-existent|is not defined|Syntax error|Expected token|Cannot read property' "$log" 2>/dev/null | head -4)
    vendor=$(grep -acE 'HMIEVENTS|AppHome_Enum|ConstantModel|defineModel' "$log" 2>/dev/null || echo 0)
    if [ -n "$errs" ]; then
        own_errors=$((own_errors + 1))
        echo "QML ERROR in $p:"
        printf '%s\n' "$errs"
    else
        echo "qml ok: $p (vendor-module lines: $vendor)"
    fi
done

echo '=== QML SUMMARY ==='
echo "pages=$parsed own_errors=$own_errors"
grep -aEi 'error|warning' /tmp/qml-*.log 2>/dev/null | grep -avE 'HMIEVENTS|AppHome_Enum|ConstantModel|defineModel' | tail -15 || true

if [ "$parsed" = 0 ]; then
    echo 'HARNESS_FAIL wifi-qml (no QML output captured)'
    exit 1
fi
if [ "$own_errors" != 0 ]; then
    echo 'HARNESS_FAIL wifi-qml (a page does not resolve its own types)'
    exit 1
fi
echo 'HARNESS_CHECK wifi-qml PASS'
echo 'HARNESS_CHECK wifi-ui PASS'
