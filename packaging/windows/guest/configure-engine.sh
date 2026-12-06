#!/bin/sh
set -eu
sh /opt/barista-test/home-menu-assets.sh
engine=$(dpkg-query -L barista | grep '/barista-engine$')
source=${1:-$engine}
if cmp -s "$source" /opt/barista-test/engine.sh; then
    echo 'Expected the installed engine binary before applying the guest launcher.' >&2
    exit 1
fi
install -m 0755 "$source" "$engine.guest"
install -m 0755 /opt/barista-test/engine.sh "$engine"
