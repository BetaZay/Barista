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

# WHPX can expose user shadow stacks without reliably switching their state
# between tasks (QEMU #5031). This can kill PID 1 and freeze the GamePad.
# Both provisioning and offline backend updates run this in the guest.
if [ -f /opt/barista-test/package-version ]; then
    install -d /etc/default/grub.d
    printf '%s\n' 'GRUB_CMDLINE_LINUX="${GRUB_CMDLINE_LINUX:-} nousershstk"' \
        > /etc/default/grub.d/99-barista-whpx.cfg
    update-grub
fi
