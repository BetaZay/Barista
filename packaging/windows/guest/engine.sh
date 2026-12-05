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
if [ "$pair" = true ] && [ "${DRCD_REGULATORY_COUNTRY:-}" = US ] && [ "${DRCD_AP_CHANNEL:-}" = 149 ]; then
    case "$iface" in
        ''|*/*|.|..) ;;
        *)
            device=$(readlink -f "/sys/class/net/$iface/device")
            case "$device" in
                */vhci_hcd.*/*)
                    driver=$(readlink -f "$device/driver")
                    if [ "${driver##*/}" = rtw88_8821au ] &&
                       [ "$(cat "$device/../idVendor")" = 2357 ] &&
                       [ "$(cat "$device/../idProduct")" = 011e ]; then
                        export DRCD_PAIR_WINDOW_SECONDS=180 DRCD_PAIR_CHANNEL_SWEEP=0
                    fi
                    ;;
            esac
            ;;
    esac
fi
if [ -r /etc/barista/gamepad-video-qp ]; then
    IFS= read -r qp < /etc/barista/gamepad-video-qp
    case "$qp" in
        28|30|32) export DRCD_GAMEPAD_QP="$qp" ;;
    esac
fi
exec "$0.guest" "$@"
