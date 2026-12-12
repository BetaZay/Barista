#!/bin/sh
set -eu
trap 'poweroff' EXIT
exec > /dev/ttyS1 2>&1
# Verify the booted kernel, including on a base created by an older installer.
# Keep successful checks silent so the offline report starts with uname -r.
if [ -f /opt/barista-test/package-version ]; then
    if ! grep -qw nousershstk /proc/cmdline || grep -qw user_shstk /proc/cpuinfo; then
        echo 'Barista guest failed the WHPX shadow stack compatibility check.'
        exit 1
    fi
fi
if [ -e /sys/firmware/qemu_fw_cfg/by_name/opt/barista/control/raw ] || [ -e /dev/virtio-ports/org.barista.control.1 ]; then
    state=/dev/disk/by-id/virtio-barista-state
    udevadm settle --timeout=15
    test -b "$state"
    dev=$(basename "$(readlink -f "$state")")
    test "$(cat "/sys/class/block/$dev/serial")" = barista-state
    test "$(blockdev --getsize64 "$state")" = 67108864
    fs_type=$(blkid -p -s TYPE -o value "$state" || true)
    if [ -z "$fs_type" ]; then
        # A new state disk is exactly 64 MiB of zeroes. Never format a damaged
        # filesystem or an unrelated disk with an unrecognized signature.
        cmp -s -n 67108864 "$state" /dev/zero
        mkfs.ext4 -q -L barista-state "$state"
    else
        test "$fs_type" = ext4
        test "$(blkid -p -s LABEL -o value "$state")" = barista-state
    fi
    systemctl stop barista.service
    store=/run/barista-guest-state
    install -d -m 0700 "$store"
    mount -t ext4 -o nodev,nosuid,noexec "$state" "$store"
    for name in barista drcd; do
        install -d -m 0700 "$store/$name" "/var/lib/$name"
        mount --bind "$store/$name" "/var/lib/$name"
    done
    systemctl start barista.service
    if [ -e /sys/firmware/qemu_fw_cfg/by_name/opt/barista/media-token/raw ]; then
        python3 /opt/barista-test/media.py &
    fi
    python3 /opt/barista-test/status.py --control
    systemctl stop barista.service
    sync
    exit $?
fi
if [ -e /sys/firmware/qemu_fw_cfg/by_name/opt/barista/busid/raw ]; then
    python3 /opt/barista-test/radio.py
    exit $?
fi
uname -r
dpkg-query -W barista
for driver in vhci_hcd rtw88_8821au mt76x2u; do
    modprobe "$driver"
    modinfo -F filename "$driver"
done
modprobe --resolve-alias 'usb:v2357p011Ed0200dc00dsc00dp00icFFiscFFipFFin00' | grep -Fx rtw88_8821au
for module in rtw88_8821a mt76x2u; do
    firmware=$(modinfo -F firmware "$module")
    test -n "$firmware"
    for name in $firmware; do
        test -f "/lib/firmware/$name" || test -f "/lib/firmware/$name.zst" || test -f "/lib/firmware/$name.xz" || {
            echo "Missing firmware: $name"
            exit 1
        }
        echo "Firmware present: $name"
    done
done
usbip version
engine=$(dpkg-query -L barista | grep '/barista-engine$')
hostapd=$(dpkg-query -L barista | grep '/barista-hostapd$')
test -x "$hostapd"
"$engine" --help >/dev/null
systemctl start barista.service
version=
if [ -f /opt/barista-test/package-version ]; then version=$(cat /opt/barista-test/package-version); fi
python3 /opt/barista-test/status.py --verify-runtime "$version"
echo 'BARISTA check OK'
if [ -e /dev/virtio-ports/org.barista.status.1 ]; then
    timeout 30 python3 /opt/barista-test/status.py
fi
