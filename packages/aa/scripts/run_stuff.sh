#!/bin/sh
# SPDX-FileCopyrightText: 2026 The SCOURGE Project contributors
# SPDX-License-Identifier: AGPL-3.0-only
# AA_BOOTSTRAP_PAYLOAD_REV=1
# Install the dormant Android Auto Bluetooth bootstrap.
#
# Default: only the target-ABI shim is installed; vbtd is not restarted and the
# shim is not armed.  If an `aa_arm` marker is present at the stick root, the
# vendor /etc/setup_bt_patchram.sh is backed up and patched for a trial boot: a
# wrapper arms the shim, and both the wrapper and a watchdog fall back to the
# stock vbtd and restore the boot script if it does not stay alive.
set -u
PATH="${AA_PATH:-/bin:/sbin:/usr/bin:/usr/sbin}"
USB_DIR="${USB_DIR:-/media/usb}"
STICK_ROOT="${SCOURGE_STICK_DIR:-}"
if [ -z "$STICK_ROOT" ] && [ -f "$USB_DIR/run_stuff.sh" ]; then STICK_ROOT="$USB_DIR"; fi
PAYLOAD="$USB_DIR/payload"
RW_DIR="${AA_RW_DIR:-/rw_data/aa}"
ETC_DIR="${AA_ETC_DIR:-/etc}"
LOG="$RW_DIR/install.log"
OUT="$USB_DIR/run_stuff_result.txt"

mkdir -p "$RW_DIR/bt" "$RW_DIR/bin" "$RW_DIR/lib" "$RW_DIR/backup" 2>/dev/null
: > "$LOG" 2>/dev/null

log() { echo "$(date -u 2>/dev/null) $*" >> "$LOG" 2>/dev/null; }
result() {
    {
        echo "AA_BOOTSTRAP"
        echo "time=$(date -u 2>/dev/null)"
        echo "$@"
    } > "$OUT" 2>&1
    cp -f "$OUT" "$RW_DIR/install_result.txt" 2>/dev/null
}
fail() { log "FAIL: $*"; result "status=FAIL" "error=$*"; exit 1; }

if [ -f "$PAYLOAD/lib/install_io.sh" ]; then
    # shellcheck disable=SC1090
    . "$PAYLOAD/lib/install_io.sh"
    trap 'io_restore_root' EXIT
fi

log "=== AA bootstrap install start ==="
[ -f "$PAYLOAD/bin/libaa_bootstrap.so" ] || fail "payload missing bin/libaa_bootstrap.so"

tls_identity=none
tls_source="$PAYLOAD/aa/tls"
if [ -e "$tls_source/headunit.crt" ] || [ -e "$tls_source/headunit.key" ]; then
    [ -s "$tls_source/headunit.crt" ] && [ -s "$tls_source/headunit.key" ] || fail "incomplete TLS identity payload"
    mkdir -p "$RW_DIR/tls" || fail "cannot create TLS identity directory"
    tls_cert_tmp="$RW_DIR/tls/.headunit.crt.$$"
    tls_key_tmp="$RW_DIR/tls/.headunit.key.$$"
    cp -f "$tls_source/headunit.crt" "$tls_cert_tmp" || fail "cannot stage TLS certificate"
    cp -f "$tls_source/headunit.key" "$tls_key_tmp" || fail "cannot stage TLS private key"
    chmod 644 "$tls_cert_tmp" || fail "cannot set TLS certificate mode"
    chmod 600 "$tls_key_tmp" || fail "cannot protect TLS private key"
    mv -f "$tls_cert_tmp" "$RW_DIR/tls/headunit.crt" || fail "cannot install TLS certificate"
    mv -f "$tls_key_tmp" "$RW_DIR/tls/headunit.key" || fail "cannot install TLS private key"
    tls_identity=installed
    log "installed external head-unit TLS identity; key permissions=600"
fi

tls_compat=disabled
tls_compat_marker="$RW_DIR/AASDK_COMPAT"
tls_compat_installed="$RW_DIR/AASDK_COMPAT_INSTALLED"
if [ -f "$STICK_ROOT/aa_aasdk_compat" ] || [ -f "$USB_DIR/aa_aasdk_compat" ]; then
    if [ ! -f "$tls_compat_marker" ]; then
        : > "$tls_compat_marker" || fail "cannot enable AASDK TLS compatibility marker"
        chmod 600 "$tls_compat_marker" 2>/dev/null || true
        : > "$tls_compat_installed" || fail "cannot record AASDK marker ownership"
    fi
    tls_compat=enabled
elif [ -f "$tls_compat_marker" ]; then
    tls_compat=preexisting
fi

sessiond=none
if [ -e "$PAYLOAD/bin/aa_sessiond" ]; then
    # The HU may mount USB media with noexec; the daemon is copied to /rw_data and chmodded there.
    [ -f "$PAYLOAD/bin/aa_sessiond" ] && [ -s "$PAYLOAD/bin/aa_sessiond" ] || fail "target aa_sessiond payload missing or empty"
    sessiond_tmp="$RW_DIR/bin/.aa_sessiond.$$"
    cp -f "$PAYLOAD/bin/aa_sessiond" "$sessiond_tmp" || fail "cannot stage target aa_sessiond"
    chmod 755 "$sessiond_tmp" || fail "cannot set target aa_sessiond mode"
    mv -f "$sessiond_tmp" "$RW_DIR/bin/aa_sessiond" || fail "cannot install target aa_sessiond"
    sessiond=installed
    log "installed target aa_sessiond dormant; no process started"
elif [ -x "$RW_DIR/bin/aa_sessiond" ]; then
    sessiond=preserved
fi

# An armed unit may already have the shim mapped by running processes.
# Never truncate that inode; publish a verified new file in the same directory.
shim_payload="$PAYLOAD/bin/libaa_bootstrap.so"
shim_path="$RW_DIR/bt/libaa_bootstrap.so"
shim_digest() (
    digest=$(md5sum "$1") || exit 1
    printf '%s\n' "${digest%% *}"
)
replace_shim() (
    staged=$(mktemp "$RW_DIR/bt/.libaa_bootstrap.XXXXXX") || exit 1
    trap 'rm -f "$staged"' EXIT
    cp -f "$shim_payload" "$staged" &&
        [ "$(shim_digest "$staged")" = "$md5_after" ] &&
        chmod 755 "$staged" &&
        mv -f "$staged" "$shim_path"
)
[ ! -d "$shim_path" ] || fail "libaa_bootstrap.so destination is a directory"
md5_after=$(shim_digest "$shim_payload") || fail "cannot read payload libaa_bootstrap.so"
md5_before=""
if [ -f "$shim_path" ]; then
    md5_before=$(shim_digest "$shim_path") || fail "cannot read installed libaa_bootstrap.so"
fi
if [ "$md5_before" = "$md5_after" ]; then
    chmod 755 "$shim_path" || fail "cannot set installed libaa_bootstrap.so mode"
    log "shim unchanged; keeping the installed file"
else
    replace_shim || fail "cannot stage and replace libaa_bootstrap.so"
    log "shim verified and replaced atomically"
fi
# vbtd runs with SMACK64EXEC=App::bluetooth.  A shim labelled "_" cannot be
# mapped by that subject, and the loader silently falls back to stock vbtd.
if command -v chsmack >/dev/null 2>&1; then
    chsmack -a App::bluetooth "$shim_path" || fail "cannot label the AA shim for vbtd"
fi

[ -f "$PAYLOAD/docs/README.txt" ] && cp -f "$PAYLOAD/docs/README.txt" "$RW_DIR/README.txt" 2>/dev/null || true
for helper in aa-vbtd-wrapper.sh aa-disarm.sh aa-arm-now.sh aa-popup-choice.sh; do
    [ -f "$PAYLOAD/bin/$helper" ] || fail "payload missing bin/$helper"
    cp -f "$PAYLOAD/bin/$helper" "$RW_DIR/bin/$helper" || fail "cannot copy $helper"
    chmod 755 "$RW_DIR/bin/$helper" 2>/dev/null || true
done
# The wireless probe is a diagnostic, not part of the install contract: an older
# payload without it must not fail the stage.
if [ -f "$PAYLOAD/bin/aa_wireless_probe.sh" ]; then
    cp -f "$PAYLOAD/bin/aa_wireless_probe.sh" "$RW_DIR/bin/aa_wireless_probe.sh" \
        && chmod 755 "$RW_DIR/bin/aa_wireless_probe.sh" 2>/dev/null || true
    log "aa_wireless_probe.sh installed to $RW_DIR/bin"
else
    log "aa_wireless_probe.sh not in the payload (diagnostic skipped)"
fi
if [ -f "$PAYLOAD/lib/install_io.sh" ]; then
    cp -f "$PAYLOAD/lib/install_io.sh" "$RW_DIR/lib/install_io.sh" 2>/dev/null || true
fi

select_patched=no
popup_surface=-
if [ -f "$STICK_ROOT/aa_select" ] || [ -f "$USB_DIR/aa_select" ]; then
    [ -x "$RW_DIR/bin/aa-popup-choice.sh" ] || fail "aa_select requested but aa-popup-choice.sh is missing"
    if [ -f "$PAYLOAD/lib/install_io.sh" ]; then
        io_init || fail "cannot inspect the root mount for the popup patch"
        io_settle_root || fail "root did not become writable for the popup patch"
    fi
    if AA_RW_DIR="$RW_DIR" AA_ETC_DIR="$ETC_DIR" "$RW_DIR/bin/aa-popup-choice.sh" apply; then
        select_patched=yes
        # Report the actual AppProjection app surface patched. The DLT shows the
        # app asserting SSOSD with no SystemPopup notification row (rowCount=0).
        popup_surface=$(sed -n 's/.*surface=\([^ ]*\).*/\1/p' "$RW_DIR/popup.state" 2>/dev/null)
        [ -n "$popup_surface" ] || popup_surface=-
        log "Phone Projection chooser patched (surface=$popup_surface)"
    else
        fail "Phone Projection app chooser patch failed"
    fi
fi

armed=no
if [ -f "$STICK_ROOT/aa_arm" ] || [ -f "$USB_DIR/aa_arm" ] || [ -f "$RW_DIR/ARMED" ]; then
    boot_script="$ETC_DIR/setup_bt_patchram.sh"
    [ -f "$boot_script" ] || fail "aa_arm requested but $boot_script is missing"
    if [ -f "$PAYLOAD/lib/install_io.sh" ]; then
        # Reuse the initial mount state if the chooser already opened root RW.
        [ "${IO_ACTIVE:-0}" = 1 ] || io_init || fail "cannot inspect the root mount"
        io_settle_root || fail "root did not become writable"
    fi
    # The vendor vbtd can re-exec itself; an env-only LD_PRELOAD is then lost.
    # Keep a rootfs copy and load it globally so the re-exec inherits the shim.
    root_lib="${AA_ROOTFS_LIB_DIR:-/app/lib}"
    root_shim="$root_lib/libaa_bootstrap.so"
    if [ -f "$PAYLOAD/lib/install_io.sh" ]; then
        io_mkdir "$(dirname "$root_shim")" || fail "cannot create /app/lib"
        io_copy "$shim_path" "$root_shim" || fail "cannot install rootfs AA shim"
    else
        mkdir -p "$(dirname "$root_shim")" || fail "cannot create /app/lib"
        cp -f "$shim_path" "$root_shim" || fail "cannot install rootfs AA shim"
    fi
    chmod 755 "$root_shim" 2>/dev/null || true
    if command -v chsmack >/dev/null 2>&1; then
        # ld.so.preload loads this file into every process, so it must be
          # readable by every SMACK subject; keep the shared-object label neutral.
        chsmack -a _ "$root_shim" || fail "cannot label the rootfs AA shim"
    fi
    ld_preload="$ETC_DIR/ld.so.preload"
    # Load the rootfs copy globally.  The old /rw_data entry was removed: it
    # ran before /rw_data was mounted and every boot binary failed to preload.
      _ld_new="$RW_DIR/backup/ld.so.preload.scourge"
      if [ -f "$ld_preload" ]; then
        grep -vxF "$RW_DIR/bt/libaa_bootstrap.so" "$ld_preload" 2>/dev/null > "$_ld_new"
          _ld_rc=$?
        [ "$_ld_rc" -le 1 ] || fail "cannot filter $ld_preload"
      else
        : > "$_ld_new"
      fi
      grep -qxF "$root_shim" "$_ld_new" 2>/dev/null || printf '%s\n' "$root_shim" >> "$_ld_new"
      if [ -f "$PAYLOAD/lib/install_io.sh" ]; then
          io_copy "$_ld_new" "$ld_preload" || fail "cannot update $ld_preload"
      else
        cp -f "$_ld_new" "$ld_preload" || fail "cannot update $ld_preload"
      fi
    rm -f "$_ld_new"
    log "installed rootfs AA shim and global ld.so.preload entry: $root_shim"
    backup="$RW_DIR/backup/setup_bt_patchram.sh.orig"
    if [ ! -f "$backup" ]; then
        if grep -q 'SCOURGE AA bootstrap wrapper' "$boot_script" 2>/dev/null; then
            fail "$boot_script is already patched but no backup exists; refusing to overwrite the backup"
        fi
        if [ -f "$PAYLOAD/lib/install_io.sh" ]; then
            io_copy "$boot_script" "$backup" || fail "cannot back up $boot_script"
        else
            cp -f "$boot_script" "$backup" || fail "cannot back up $boot_script"
        fi
    fi
    if ! grep -q 'SCOURGE AA bootstrap wrapper' "$boot_script" 2>/dev/null; then
        line=$(grep -n '^exit 0' "$boot_script" 2>/dev/null | tail -n 1 | cut -d: -f1)
        [ -n "$line" ] || fail "cannot find exit 0 in $boot_script"
        temporary="$RW_DIR/backup/setup_bt_patchram.sh.new"
        head -n $((line - 1)) "$boot_script" > "$temporary" || fail "cannot read $boot_script"
        cat >> "$temporary" <<'EOF'
# SCOURGE AA bootstrap wrapper
_aa_base="${AA_RW_DIR:-/rw_data/aa}"
# The boot script can run before /rw_data is mounted; without this wait the
# ARMED marker is invisible and the stock vbtd starts without the shim.
_aa_wait=0
while [ ! -f "$_aa_base/ARMED" ] && [ "$_aa_wait" -lt 20 ]; do
    sleep 1
    _aa_wait=$((_aa_wait + 1))
done
if [ -f "$_aa_base/ARMED" ]; then
    "$_aa_base/bin/aa-vbtd-wrapper.sh" "${VBTD_FILE}" "${VBTD_FILE_LINK}" 2>/dev/null || true
fi
EOF
        tail -n +$line "$boot_script" >> "$temporary" || fail "cannot read $boot_script"
        if [ -f "$PAYLOAD/lib/install_io.sh" ]; then
            io_copy "$temporary" "$boot_script" || fail "cannot patch $boot_script"
        else
            cp -f "$temporary" "$boot_script" || fail "cannot patch $boot_script"
        fi
        chmod 755 "$boot_script" 2>/dev/null || true
        rm -f "$temporary"
        log "patched $boot_script for trial arm"
    elif ! grep -q '_aa_wait=' "$boot_script" 2>/dev/null; then
          # Upgrade the older wrapper in place.  Without the mount wait it runs
        # before /rw_data and silently leaves the stock vbtd in place.
        _upgrade="$RW_DIR/backup/setup_bt_patchram.sh.upgrade"
        {
            sed -n '1,/^_aa_base=/p' "$boot_script"
            printf '%s\n'                   '_aa_wait=0'                   'while [ ! -f "$_aa_base/ARMED" ] && [ "$_aa_wait" -lt 20 ]; do'                   '    sleep 1'                   '    _aa_wait=$((_aa_wait + 1))'                   'done'
            sed -n '/^_aa_base=/,$p' "$boot_script" | tail -n +2
        } > "$_upgrade" || fail "cannot stage $boot_script upgrade"
        if [ -f "$PAYLOAD/lib/install_io.sh" ]; then
            io_copy "$_upgrade" "$boot_script" || fail "cannot upgrade $boot_script"
        else
            cp -f "$_upgrade" "$boot_script" || fail "cannot upgrade $boot_script"
        fi
        chmod 755 "$boot_script" 2>/dev/null || true
        rm -f "$_upgrade"
        log "upgraded existing AA wrapper with mount wait"
    fi
    was_armed=no
    [ -f "$RW_DIR/ARMED" ] && was_armed=yes
    : > "$RW_DIR/ARMED"
    if [ "$was_armed" = no ]; then
        echo 0 > "$RW_DIR/tries"
    fi
    armed=yes
fi

if [ "$armed" = yes ]; then
    cat > "$RW_DIR/ACTIVATION.txt" <<'EOF'
AA bootstrap is installed in TRIAL mode.

An aa_arm marker was present, so /etc/setup_bt_patchram.sh now starts vbtd
through the AA wrapper on the next boot.  The wrapper falls back to the stock
vbtd and restores the original boot script if vbtd does not stay alive, and it
disarms after two failed boots.

The shim is not started by this install.  Reboot (or restart vbtd) to test.
Restore with run_stuff_restore.sh; it removes the marker, the shim and the
boot-script patch.
EOF
else
    cat > "$RW_DIR/ACTIVATION.txt" <<'EOF'
AA bootstrap is installed dormant.

Nothing was armed and vbtd was not restarted.  The stock Bluetooth stack is
still the only owner of SDP and RFCOMM.

If no trial is active (no `aa_arm` and no `ARMED`), the shim stays installed but
dormant.  Enable it on a later stick run with an empty `aa_arm` file at the stick
root.  Manual activation environment (parked car only):
  AA_BOOTSTRAP_RUN=1
  AA_BOOTSTRAP_ENDPOINT=/rw_data/wifi/aa_endpoint.conf
  AA_BOOTSTRAP_LOG=/rw_data/aa/aa_bootstrap.log
  LD_PRELOAD=/rw_data/aa/bt/libaa_bootstrap.so
EOF
fi
if [ "$sessiond" = installed ]; then
    printf '\nThe target aa_sessiond was installed; it starts only after phone WPP and a ready AP.\n' >> "$RW_DIR/ACTIVATION.txt"
fi
if [ "$tls_compat" = enabled ]; then
    printf 'AASDK compatibility is explicitly enabled; phone-server certificate verification is disabled.\n' >> "$RW_DIR/ACTIVATION.txt"
fi

for f in aa_guard.log aa_bootstrap.log aa_arm_now.log; do
    [ ! -f "$RW_DIR/$f" ] || cp -f "$RW_DIR/$f" "$USB_DIR/$f" 2>/dev/null || true
done

log "installed: $RW_DIR/bt/libaa_bootstrap.so md5=$md5_after previous=${md5_before:-none} armed=$armed"
result "status=OK" "shim=$RW_DIR/bt/libaa_bootstrap.so" "md5=$md5_after" "armed=$armed" "select=$select_patched" "popup_surface=$popup_surface" "tls_identity=$tls_identity" "tls_compat=$tls_compat" "sessiond=$sessiond"

reboot_requested=no
armed_now=no
if [ "$armed" = yes ]; then
    for candidate in "$STICK_ROOT/aa_reboot" "$USB_DIR/aa_reboot"; do
        [ -f "$candidate" ] || continue
        mv "$candidate" "$candidate.done" 2>/dev/null || rm -f "$candidate" 2>/dev/null || true
        if [ -f "$candidate" ]; then
            log "aa_reboot could not be consumed; refusing to request a reboot"
        elif [ -x "$RW_DIR/bin/aa-arm-now.sh" ]; then
            if AA_RW_DIR="$RW_DIR" AA_ETC_DIR="$ETC_DIR" "$RW_DIR/bin/aa-arm-now.sh"; then
                armed_now=yes
                log "aa_reboot: vbtd restarted with the shim; no reboot needed"
            else
                reboot_requested=yes
                log "aa_reboot: immediate arm failed; asking the master for a reboot"
            fi
        else
            reboot_requested=yes
            log "aa_reboot: aa-arm-now helper missing; asking the master for a reboot"
        fi
        break
    done
fi
if [ "$reboot_requested" = yes ]; then
    : > "$RW_DIR/reboot_requested"
    sync 2>/dev/null || true
    result "status=OK" "shim=$RW_DIR/bt/libaa_bootstrap.so" "md5=$md5_after" "armed=yes" "select=$select_patched" "popup_surface=$popup_surface" "tls_identity=$tls_identity" "tls_compat=$tls_compat" "sessiond=$sessiond" "reboot=requested"
    log "aa_reboot: combo master will reboot after all stages"
elif [ "$armed_now" = yes ]; then
    result "status=OK" "shim=$RW_DIR/bt/libaa_bootstrap.so" "md5=$md5_after" "armed=yes" "select=$select_patched" "popup_surface=$popup_surface" "tls_identity=$tls_identity" "tls_compat=$tls_compat" "sessiond=$sessiond" "reboot=no"
fi
log "=== AA bootstrap install done ==="
