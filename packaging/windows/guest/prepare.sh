#!/bin/sh
set -eu
export DEBIAN_FRONTEND=noninteractive
trap 'poweroff' EXIT
seed=$(mktemp -d)
mount -o ro /dev/disk/by-label/cidata "$seed"
if [ -f /opt/barista-test/package-version ]; then
    version=$(cat /opt/barista-test/package-version)
    package="$seed/barista.deb"
    test "$(dpkg-deb -f "$package" Package)" = barista
    test "$(dpkg-deb -f "$package" Architecture)" = amd64
    test "$(dpkg-deb -f "$package" Version)" = "$version"
    # Limit package resolution to the selected, signed Ubuntu archive snapshot.
    apt_snapshot() {
        apt-get -o Dir::Etc::sourcelist=/opt/barista-test/ubuntu.sources \
            -o Dir::Etc::sourceparts=- -o Acquire::Languages=none -o Acquire::Retries=3 "$@"
    }
    apt_snapshot -o APT::Update::Error-Mode=any update
    apt_snapshot install -y --no-install-recommends "$package" linux-image-virtual-hwe-24.04 \
        linux-tools-generic-hwe-24.04 linux-firmware-realtek linux-firmware-mediatek wireless-regdb
    test "$(dpkg-query -W -f='${Version}' barista)" = "$version"
else
    sh /opt/barista-test/install.sh stable
    apt-get install -y --no-install-recommends linux-image-virtual-hwe-24.04 linux-tools-generic-hwe-24.04 \
        linux-firmware-realtek linux-firmware-mediatek wireless-regdb
fi
if [ -f /opt/barista-test/package-version ] || [ -f "$seed/barista-engine" ]; then
    sh /opt/barista-test/home-menu-assets.sh
    engine=$(dpkg-query -L barista | grep '/barista-engine$')
    source=$engine
    if [ -f "$seed/barista-engine" ]; then source="$seed/barista-engine"; fi
    install -m 0755 "$source" "$engine.guest"
    install -m 0755 /opt/barista-test/engine.sh "$engine"
fi
umount "$seed"
rmdir "$seed"
systemctl enable barista-guest-check.service
# cloud-init has finished provisioning. Subsequent offline boots should
# never probe metadata services or require the seed ISO again.
touch /etc/cloud/cloud-init.disabled
apt-get clean
fstrim /
echo 'BARISTA prepare OK' > /dev/ttyS1
