#!/bin/sh
set -eu
export DEBIAN_FRONTEND=noninteractive
trap 'poweroff' EXIT
sh /opt/barista-test/install.sh stable
apt-get install -y --no-install-recommends linux-image-virtual-hwe-24.04 linux-tools-generic-hwe-24.04 \
    linux-firmware-realtek linux-firmware-mediatek wireless-regdb
systemctl enable barista-guest-check.service
# cloud-init has finished provisioning. Subsequent offline boots should
# never probe metadata services or require the seed ISO again.
touch /etc/cloud/cloud-init.disabled
apt-get clean
fstrim /
echo 'BARISTA prepare OK' > /dev/ttyS1
