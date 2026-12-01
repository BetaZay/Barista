#!/bin/sh
set -eu
trap 'poweroff' EXIT
exec > /dev/ttyS1 2>&1
uname -r
dpkg-query -W barista
for driver in vhci_hcd rtw88_8821au mt76x2u; do
    modprobe "$driver"
    modinfo -F filename "$driver"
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
