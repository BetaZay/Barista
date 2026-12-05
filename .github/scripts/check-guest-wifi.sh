#!/bin/sh
# Run inside the read-only, provisioned guest filesystem. The caller supplies
# the kernel release from that guest's successful offline boot.
set -eu
: "${GUEST_KERNEL:?missing booted guest kernel release}"

check_radio() {
    driver=$1
    chip=$2
    # Several Realtek USB modules bind the device but their chip module
    # declares the firmware. Check that the kernel actually links the two.
    deps=$(modprobe --set-version "$GUEST_KERNEL" --show-depends "$driver")
    printf '%s\n' "$deps" | grep -F "/$chip.ko" >/dev/null
    aliases=$(modinfo -k "$GUEST_KERNEL" -F alias "$driver")
    printf '%s\n' "$aliases" | grep '^usb:' >/dev/null
    firmware=$(modinfo -k "$GUEST_KERNEL" -F firmware "$chip")
    test -n "$firmware"
    for name in $firmware; do
        if ! test -f "/lib/firmware/$name" && ! test -f "/lib/firmware/$name.zst" && ! test -f "/lib/firmware/$name.xz"; then
            echo "$driver requires missing firmware $name" >&2
            return 1
        fi
        echo "$driver: $name"
    done
}

# USB families represented in Vanilla's wireless compatibility reports.
check_radio rtw88_8821au rtw88_8821a
check_radio rtw88_8812au rtw88_8812a
check_radio rtw88_8814au rtw88_8814a
check_radio rtw88_8821cu rtw88_8821c
check_radio rtw88_8822bu rtw88_8822b
check_radio rtw89_8852bu rtw89_8852b
check_radio rtw89_8852cu rtw89_8852c
check_radio mt76x0u mt76x0u
check_radio mt76x2u mt76x2u
check_radio rt2800usb rt2800usb
