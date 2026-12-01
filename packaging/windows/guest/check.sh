#!/bin/sh
set -eu
trap 'poweroff' EXIT
exec > /dev/ttyS1 2>&1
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
busctl --system call org.barista.Service1 /org/barista/Service1 org.barista.Service1 GetStatus >/dev/null
echo 'BARISTA check OK'
if [ -e /dev/virtio-ports/org.barista.status.1 ]; then
    timeout 30 python3 /opt/barista-test/status.py
fi
