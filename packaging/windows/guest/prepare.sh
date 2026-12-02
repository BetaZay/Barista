#!/bin/sh
set -eu
export DEBIAN_FRONTEND=noninteractive
trap 'poweroff' EXIT
sh /opt/barista-test/install.sh stable
seed=$(mktemp -d)
mount -o ro /dev/disk/by-label/cidata "$seed"
if [ -f "$seed/barista-engine" ]; then
    sh /opt/barista-test/home-menu-assets.sh
    engine=$(dpkg-query -L barista | grep '/barista-engine$')
    install -m 0755 "$seed/barista-engine" "$engine.guest"
    install -m 0755 /opt/barista-test/engine.sh "$engine"
fi
umount "$seed"
rmdir "$seed"
apt-get install -y --no-install-recommends linux-image-virtual-hwe-24.04 linux-tools-generic-hwe-24.04 \
    linux-firmware-realtek linux-firmware-mediatek wireless-regdb
systemctl enable barista-guest-check.service
# cloud-init has finished provisioning. Subsequent offline boots should
# never probe metadata services or require the seed ISO again.
touch /etc/cloud/cloud-init.disabled
apt-get clean
fstrim /
echo 'BARISTA prepare OK' > /dev/ttyS1
