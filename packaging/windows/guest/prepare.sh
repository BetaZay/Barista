#!/bin/sh
set -eu
export DEBIAN_FRONTEND=noninteractive
trap 'poweroff' EXIT
sh /opt/barista-test/install.sh stable
apt-get install -y --no-install-recommends linux-generic-hwe-24.04 linux-tools-generic-hwe-24.04 linux-firmware wireless-regdb
systemctl enable barista-guest-check.service
echo 'BARISTA prepare OK' > /dev/ttyS1
