#!/bin/sh
# The service starts this launcher with its own environment on each session.
pair=false
iface=
last=
for arg do
    if [ "$last" = --interface ]; then iface=$arg; fi
    if [ "$arg" = --pair ]; then pair=true; fi
    last=$arg
done

is_guest_nano() {
    case "$iface" in
        ''|*/*|.|..) return 1 ;;
    esac
    device=$(readlink -f "/sys/class/net/$iface/device") || return 1
    case "$device" in
        */vhci_hcd.*/*) ;;
        *) return 1 ;;
    esac
    driver=$(readlink -f "$device/driver") || return 1
    [ "${driver##*/}" = rtw88_8821au ] &&
        [ "$(cat "$device/../idVendor")" = 2357 ] &&
        [ "$(cat "$device/../idProduct")" = 011e ]
}

if [ "$pair" = true ]; then
    if [ "${DRCD_REGULATORY_COUNTRY:-}" = US ] && [ "${DRCD_AP_CHANNEL:-}" = 149 ] && is_guest_nano; then
        export DRCD_PAIR_WINDOW_SECONDS=180 DRCD_PAIR_CHANNEL_SWEEP=0
    fi
elif is_guest_nano; then
    # Avoid periodic format-only ticks on this adapter. Requested recovery stays enabled.
    export DRCD_PERIODIC_IDR="${DRCD_PERIODIC_IDR-0}"
fi
if [ -r /etc/barista/gamepad-video-qp ]; then
    IFS= read -r qp < /etc/barista/gamepad-video-qp
    case "$qp" in
        28|30|32) export DRCD_GAMEPAD_QP="$qp" ;;
    esac
fi
exec "$0.guest" "$@"
