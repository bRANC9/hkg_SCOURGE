# SPDX-FileCopyrightText: 2026 The SCOURGE Project contributors
# SPDX-License-Identifier: AGPL-3.0-only
# TARGET: Gen5W_L 260128 / BusyBox ash. Sourced only after manifest verification.
# Call io_init before writes, io_restore_root from the installer's EXIT trap.
# Helpers use subshells so their variables cannot clobber callers' src/dst/f.

io_root_options() (
    # Vendor BusyBox awk aborts on this path (V6 car readback). Keep the
    # safety-critical mount parser in ash; never interpret parser failure as ro.
    #
    # Fields are split with \`set --\` on the shell's own whitespace handling, not
    # with IFS=' ' read: the kernel pads some rows with runs of spaces, and a
    # single-space IFS turned the mount point into the filesystem name. That is
    # what "cannot identify root mount" was on the car - the table was fine.
    [ -r "$IO_MOUNTS" ] || { log "ERROR: cannot read mount table: $IO_MOUNTS"; return 1; }
    found=""
    seen=""
    while IFS= read -r line; do
        [ -n "$line" ] || continue
        # shellcheck disable=SC2086  # intentional word splitting of the row
        set -- $line
        [ "$#" -ge 4 ] || continue
        [ "$2" = "$IO_ROOT" ] || continue
        options=$4
        [ -z "$seen" ] || { log "ERROR: ambiguous root mount: $IO_ROOT"; return 1; }
        seen=1
        case ",$options," in
            *,ro,*) case ",$options," in *,rw,*) log "ERROR: conflicting root mount options"; return 1;; esac ;;
            *,rw,*) : ;;
            *) log "ERROR: malformed root mount options ($IO_ROOT): $options"; return 1 ;;
        esac
        found=$options
    done < "$IO_MOUNTS"
    [ -n "$found" ] || {
        log "ERROR: root mount not found: $IO_ROOT (table head below)"
        # Bounded: enough to see the shape, never a 200-line dump into a log
        # that the owner has to read on a phone.
        head -n 8 "$IO_MOUNTS" 2>/dev/null | while IFS= read -r row; do log "  mounts| $row"; done
        return 1
    }
    printf '%s\n' "$found"
)

io_init() {
    IO_ROOT=${INSTALL_IO_ROOT:-/}
    IO_MOUNTS=${INSTALL_IO_MOUNTS:-/proc/mounts}
    IO_ACTIVE=0
    IO_ORIGINAL_OPTIONS=$(io_root_options) || return 1
    IO_ACTIVE=1
    ASSET_WARNINGS=0
    log "root mount before install: $IO_ORIGINAL_OPTIONS"
}

io_ensure_rw() {
    IO_CURRENT_OPTIONS=$(io_root_options) || return 1
    case ",$IO_CURRENT_OPTIONS," in
        *,rw,*) return 0 ;;
    esac
    log "root is not writable; remounting $IO_ROOT rw"
    mount -o remount,rw "$IO_ROOT" >> "$LOG" 2>&1 || return 1
    IO_CURRENT_OPTIONS=$(io_root_options) || return 1
    case ",$IO_CURRENT_OPTIONS," in *,rw,*) return 0 ;; esac
    log "ERROR: root still not rw after remount"
    return 1
}

io_settle_root() (
    # Two successive writable probes reduce the boot-time remount race.
    # They cannot prevent a later remount: every copy also retries/verifies.
    tries=0
    stable=0
    probe=""
    trap '[ -z "$probe" ] || { io_ensure_rw && rm -f "$probe" 2>/dev/null; } || true' EXIT
    while [ "$tries" -lt 30 ]; do
        tries=$((tries + 1))
        if io_ensure_rw; then
            if [ -n "$probe" ]; then
                rm -f "$probe" 2>>"$LOG" || { stable=0; sleep 1; continue; }
            fi
            probe=$(mktemp "$IO_ROOT/.scourge-write.XXXXXX" 2>>"$LOG") || probe=""
            if [ -n "$probe" ] && printf 'probe\n' > "$probe" 2>>"$LOG"; then
                stable=$((stable + 1))
                rm -f "$probe" 2>>"$LOG" || { stable=0; sleep 1; continue; }
                probe=""
                if [ "$stable" -ge 2 ]; then
                    log "root writable and settled (attempt=$tries)"
                    return 0
                fi
            else
                stable=0
            fi
        else
            stable=0
        fi
        sleep 1
    done
    log "ERROR: root did not settle writable within 30 attempts"
    return 1
)

io_restore_root() {
    [ "${IO_ACTIVE:-0}" = 1 ] || return 0
    case ",$IO_ORIGINAL_OPTIONS," in
        *,ro,*) mount -o remount,ro "$IO_ROOT" >> "$LOG" 2>&1 || {
            log "WARNING: could not restore original read-only root state"; return 1;
        } ;;
    esac
}

io_mkdir() (
    for attempt in 1 2 3; do
        io_ensure_rw && mkdir -p "$1" >> "$LOG" 2>&1 && return 0
        log "mkdir retry=$attempt path=$1 root=$(io_root_options)"
        sleep 1
    done
    return 1
)

io_copy() (
    source=$1
    target=$2
    [ ! -d "$target" ] || target="$target/$(basename "$source")"
    # The firmware may ship md5sum only as md5sum.coreutils; installers that
    # resolved MD5SUM_BIN for their manifest check must get the same binary
    # here or every copy fails on such a target.
    md5=${MD5SUM_BIN:-md5sum}
    expected=$($md5 "$source" 2>>"$LOG" | cut -d' ' -f1)
    [ -n "$expected" ] || return 1
    for attempt in 1 2 3; do
        actual=$($md5 "$target" 2>/dev/null | cut -d' ' -f1)
        [ "$actual" != "$expected" ] || return 0
        # Never explicitly unlink the destination: keeping its inode keeps
        # its SMACK attributes (cp -f may still replace a destination it
        # cannot open).  On EROFS retry after a remount, not after deletion.
        if io_ensure_rw && cp -f "$source" "$target" >> "$LOG" 2>&1; then
            actual=$($md5 "$target" 2>/dev/null | cut -d' ' -f1)
            [ "$actual" != "$expected" ] || return 0
        fi
        log "copy retry=$attempt src=$source dst=$target root=$(io_root_options)"
        sleep 1
    done
    ls -ld "$source" "$target" "$(dirname "$target")" >> "$LOG" 2>&1 || true
    log "ERROR: verified copy failed: $source -> $target"
    return 1
)

io_asset() {
    if ! io_mkdir "$(dirname "$2")" || ! io_copy "$1" "$2"; then
        log "WARNING: optional icon not installed: $1 -> $2"
        ASSET_WARNINGS=$((ASSET_WARNINGS + 1))
    fi
    return 0
}

# Private diagnostic snapshot of only the known UI files. Never copy config
# or credentials. Best-effort: a full stick must not invalidate an install.
io_capture_qml() (
    tree=$1
    output=$2
    mkdir -p "$output" || return 1
    for file in HomeScreen/QHMI_HomeScreenMain_Advanced.qml \
        HomeScreen/QHMI_HomeScreenMain_Wide.qml HomeScreen/Screen_HomeScreen_AllMenus.qml \
        HomeScreen/Screen_HomeScreen_Submenu_Setup.qml component/QCustomizedMenuListAllowEmpty.qml \
        component/BatteryTile.qml component/WifiTile.qml component/TweaksTile.qml component/RebootTile.qml component/Wifi1bTile.qml; do
        [ -f "$tree/$file" ] || continue
        mkdir -p "$output/$(dirname "$file")" || return 1
        cp "$tree/$file" "$output/$file" || return 1
    done
    (cd "$output" && find . -type f ! -name hashes.md5 -exec "${MD5SUM_BIN:-md5sum}" '{}' ';') > "$output/hashes.md5"
)

io_remove() (
    for attempt in 1 2 3; do
        io_ensure_rw && rm -f "$1" >> "$LOG" 2>&1 && return 0
        sleep 1
    done
    log "ERROR: remove failed: $1"
    return 1
)

io_append_line() (
    temporary=$(mktemp "$RW_DIR/.append.XXXXXX") || return 1
    trap 'rm -f "$temporary" 2>/dev/null || true' EXIT
    cat "$1" > "$temporary" || return 1
    [ -z "$(tail -c1 "$temporary")" ] || printf '\n' >> "$temporary"
    printf '%s\n' "$2" >> "$temporary" || return 1
    io_copy "$temporary" "$1"
)

# --- backup retention ---------------------------------------------------------
# Every installer writes one timestamped snapshot per run and keeps the first
# pre-install one as the restore point. That history is unbounded: the loader's
# md5 gate lives in /run (a tmpfs), so a stick left in the car re-runs on every
# power-on - measured on the car as 97% /rw_data (58 + 23 snapshots, docs/11).
# The contract below is the wifi package's, twice car-proven, in one place so a
# package cannot forget it: prune before allocating, always keep the restore
# point, keep the newest SCOURGE_BACKUP_KEEP snapshots.
SCOURGE_BACKUP_KEEP=${SCOURGE_BACKUP_KEEP:-2}

io_backup_latest_target() (
    # Canonical path of the restore point, or empty when there is not one.
    # readlink -f prints the target of a dangling symlink, so require a real dir.
    backup_root=${1:-}
    [ -n "$backup_root" ] || exit 0
    target=$(readlink -f "$backup_root/latest" 2>/dev/null)
    [ -n "$target" ] && [ -d "$target" ] || exit 0
    printf '%s\n' "$target"
)

io_backup_prune() (
    # $1 = backup root, $2 = how many newest snapshots to keep (default above).
    backup_root=${1:-}
    keep=${2:-$SCOURGE_BACKUP_KEEP}
    case "$keep" in ''|*[!0-9]*) keep=$SCOURGE_BACKUP_KEEP ;; esac
    [ -d "$backup_root" ] || exit 0
    restore_point=$(io_backup_latest_target "$backup_root")
    count=0
    freed=0
    for snapshot in $(ls -d "$backup_root"/20* 2>/dev/null | sort -r); do
        [ -d "$snapshot" ] || continue
        case "$snapshot" in
            "$backup_root"/[0-9][0-9][0-9][0-9][0-9][0-9][0-9][0-9]T[0-9][0-9][0-9][0-9][0-9][0-9]Z*) ;;
            *) continue ;;
        esac
        count=$((count + 1))
        [ "$count" -le "$keep" ] && continue
        # The caller's path spelling may differ from the canonical one; compare
        # canonical forms so a trailing slash cannot hide the restore point.
        if [ -n "$restore_point" ] &&
           [ "$(readlink -f "$snapshot" 2>/dev/null)" = "$restore_point" ]; then
            continue
        fi
        kilobytes=$(du -sk "$snapshot" 2>/dev/null | cut -f1)
        rm -rf "$snapshot" || exit 1
        freed=$((freed + ${kilobytes:-0}))
    done
    if [ -n "$restore_point" ] && [ ! -d "$restore_point" ]; then
        log "ERROR: restore point vanished while pruning: $restore_point"
        exit 1
    fi
    [ "$freed" -gt 0 ] && log "prune: freed $freed KB (kept restore point + $keep snapshots)"
    exit 0
)

io_backup_begin() {
    # $1 = backup root, $2 = optional stamp. Prunes first, then allocates a fresh
    # snapshot directory in IO_BACKUP_DIR. Returns non-zero when it cannot.
    _backup_root=${1:-}
    _backup_stamp=${2:-}
    [ -n "$_backup_root" ] || return 1
    [ -n "$_backup_stamp" ] || _backup_stamp=$(date -u +%Y%m%dT%H%M%SZ 2>/dev/null)
    [ -n "$_backup_stamp" ] || _backup_stamp=manual
    mkdir -p "$_backup_root" 2>/dev/null || return 1
    io_backup_prune "$_backup_root" || return 1
    IO_BACKUP_DIR="$_backup_root/$_backup_stamp"
    _backup_suffix=0
    while [ -e "$IO_BACKUP_DIR" ] || [ -L "$IO_BACKUP_DIR" ]; do
        _backup_suffix=$((_backup_suffix + 1))
        [ "$_backup_suffix" -le 100 ] || return 1
        IO_BACKUP_DIR="$_backup_root/$_backup_stamp.$$.$_backup_suffix"
    done
    mkdir -m 700 -p "$IO_BACKUP_DIR" 2>/dev/null || return 1
    return 0
}

io_backup_set_latest() {
    # $1 = backup root, $2 = snapshot. Points the restore point at the snapshot.
    # The CALLER owns the policy: battery/tweaks pass it only when the live file
    # is not ours yet, because a reinstall must not repoint the restore point at
    # an already patched file.
    _latest_root=${1:-}
    _latest_dir=${2:-}
    [ -n "$_latest_root" ] && [ -n "$_latest_dir" ] || return 1
    [ -d "$_latest_dir" ] || return 1
    ln -sfn "$_latest_dir" "$_latest_root/latest" 2>/dev/null || return 1
    return 0
}

io_backup_ensure_latest() {
    # $1 = backup root, $2 = snapshot. Sets the restore point only when there is
    # no usable one yet - the "never lose the first pre-install state" form.
    _ensure_root=${1:-}
    _ensure_dir=${2:-}
    [ -n "$_ensure_root" ] && [ -n "$_ensure_dir" ] || return 1
    [ -d "$_ensure_dir" ] || return 1
    [ -n "$(io_backup_latest_target "$_ensure_root")" ] && return 0
    io_backup_set_latest "$_ensure_root" "$_ensure_dir"
}

io_restore_entry() (
    source=$1
    target=$2
    if [ -L "$source" ]; then
        link=$(readlink "$source") || return 1
        [ "$(readlink "$target" 2>/dev/null)" != "$link" ] || return 0
        temporary=""
        trap '[ -z "$temporary" ] || rm -f "$temporary" 2>/dev/null || true' EXIT
        for attempt in 1 2 3; do
            if io_ensure_rw; then
                temporary=$(mktemp "$(dirname "$target")/.scourge-link.XXXXXX") || return 1
                rm -f "$temporary" || return 1
                if cp -pP "$source" "$temporary" >> "$LOG" 2>&1 &&
                   mv -f "$temporary" "$target" >> "$LOG" 2>&1 &&
                   [ "$(readlink "$target")" = "$link" ]; then
                    temporary=""
                    return 0
                fi
            fi
            sleep 1
        done
        return 1
    fi
    io_copy "$source" "$target" || return 1
    mode=$(stat -c%a "$source") || return 1
    owner=$(stat -c%u:%g "$source") || return 1
    chmod "$mode" "$target" >> "$LOG" 2>&1 || return 1
    chown "$owner" "$target" >> "$LOG" 2>&1 || return 1
)
