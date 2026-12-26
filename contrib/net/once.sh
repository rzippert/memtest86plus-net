#!/bin/sh
# SPDX-License-Identifier: GPL-2.0
# Boot Memtest86+ exactly once from an installed Linux, then return to the normal system.
# For UEFI systems with GRUB (written for Debian and Ubuntu) and Secure Boot disabled.
#
#   once.sh install <mt86plus file> "<boot options>"    set up, but do not arm
#   once.sh arm                                          the next boot runs Memtest86+
#   once.sh disarm | status | remove
#
# Nothing is written to the UEFI variables or to the existing boot files. GRUB clears the
# mark set by "arm", and checks that it is cleared, before it starts Memtest86+. If that or
# starting Memtest86+ fails, GRUB continues with the normal default entry.
set -eu
ESP=${ESP:-/boot/efi} GRUB_DIR=${GRUB_DIR:-/boot/grub}
DIR=$ESP/EFI/memtest ENV=$ESP/EFI/memtest/once.env CFG=$GRUB_DIR/custom.cfg MARK="# memtest86+ once.sh"

die() { echo "once.sh: $*" >&2; exit 1; }
installed() { [ -f "$CFG" ] && head -1 "$CFG" | grep -qF "$MARK"; }
[ $# = 0 ] || [ "$(id -u)" = 0 ] || die "must be run as root"

case ${1:-} in
install)
    [ $# = 3 ] || die 'usage: once.sh install <mt86plus file> "<boot options>"'
    [ -f "$2" ] || die "no such file: $2"
    case $3 in *[!A-Za-z0-9=,._\ -]*) die "unsupported character in the boot options" ;; esac
    if [ -z "${ONCE_TEST:-}" ]; then
        [ -d /sys/firmware/efi ] || die "this system was not started by UEFI"
        mountpoint -q "$ESP" || die "$ESP is not mounted"
        [ "$(findmnt -no FSTYPE "$ESP")" = vfat ] || die "$ESP is not a FAT filesystem"
        ! mokutil --sb-state 2>/dev/null | grep -qi "SecureBoot enabled" || die "Secure Boot is enabled, and this build is not signed"
        ESP_UUID=$(findmnt -no UUID "$ESP")
    fi
    [ -n "${ESP_UUID:-}" ] || die "could not find the UUID of $ESP"
    grep -q "custom.cfg" "$GRUB_DIR/grub.cfg" || die "$GRUB_DIR/grub.cfg does not load custom.cfg"
    [ ! -e "$CFG" ] || installed || die "$CFG exists and was not written by this script"
    mkdir -p "$DIR"
    cp "$2" "$DIR/mt86.efi"
    grub-editenv "$ENV" create
    grub-editenv "$ENV" set mt_once=0
    tmp=$(mktemp "$GRUB_DIR/custom.cfg.XXXXXX")     # mode 600: the options may contain the password
    cat > "$tmp" <<CONFIG
$MARK
search --no-floppy --fs-uuid --set=mt_esp $ESP_UUID
if [ -s (\$mt_esp)/EFI/memtest/once.env ]; then
  set mt_once=none
  load_env --file (\$mt_esp)/EFI/memtest/once.env mt_once
  if [ "\$mt_once" = "1" ]; then
    set mt_once=0
    save_env --file (\$mt_esp)/EFI/memtest/once.env mt_once
    set mt_once=unknown
    load_env --file (\$mt_esp)/EFI/memtest/once.env mt_once
    if [ "\$mt_once" = "0" ]; then
      menuentry "Memtest86+ (once)" --id mt_once {
        linux (\$mt_esp)/EFI/memtest/mt86.efi $3
      }
      set default=mt_once
      set fallback=0
    fi
  fi
fi
CONFIG
    if ! grub-script-check "$tmp"; then rm -f "$tmp"; die "the generated configuration is not valid"; fi
    mv "$tmp" "$CFG"
    sync
    echo "Installed. Run '$0 arm' and reboot to start Memtest86+ once."
    case " $3 " in *" maxpasses="*) ;; *) echo "Note: without maxpasses=<n>, it runs until you stop it." ;; esac ;;
arm)
    installed || die "not installed"
    [ -f "$DIR/mt86.efi" ] || die "$DIR/mt86.efi is missing"
    grub-editenv "$ENV" set mt_once=1; sync
    echo "Armed: the next boot runs Memtest86+, the one after that is a normal one." ;;
disarm)
    installed || die "not installed"
    grub-editenv "$ENV" set mt_once=0; sync; echo "Disarmed." ;;
status)
    installed || { echo "not installed"; exit 0; }
    if grub-editenv "$ENV" list | grep -qx mt_once=1; then echo "installed, armed"; else echo "installed, not armed"; fi ;;
remove)
    installed || die "not installed"
    rm -f "$CFG" "$ENV" "$DIR/mt86.efi"; rmdir "$DIR" 2>/dev/null || true; sync; echo "Removed." ;;
*)  sed -n '3,14s/^# \{0,1\}//p' "$0"; exit 1 ;;
esac
