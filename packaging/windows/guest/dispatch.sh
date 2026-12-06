#!/bin/sh
set -eu
# A maintenance boot has an explicit host flag and never receives a pairing disk.
modprobe qemu_fw_cfg 2>/dev/null || true
if [ -e /sys/firmware/qemu_fw_cfg/by_name/opt/barista/update/raw ]; then
    trap 'poweroff' EXIT
    udevadm settle --timeout=15
    test ! -e /dev/disk/by-id/virtio-barista-state
    seed=$(mktemp -d)
    mount -o ro,nodev,nosuid,noexec /dev/disk/by-label/cidata "$seed"
    DEBIAN_FRONTEND=noninteractive /usr/bin/python3 /opt/barista-test/update.py "$seed"
    umount "$seed"
    sync
    echo 'BARISTA update OK' > /dev/ttyS1
    exit 0
fi
exec /bin/sh /opt/barista-test/check.sh
