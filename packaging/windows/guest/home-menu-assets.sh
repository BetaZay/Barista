#!/bin/sh
set -eu

# Debian owns the assets. An engine built with CMake's default prefix looks
# for the same files under /usr/local even when its executable is relocated.
assets=/usr/share/barista
for file in fonts/Jost-Regular.ttf fonts/Jost-SemiBold.ttf images/barista-logo-56.rgba sounds/ui.pcm; do
    if [ ! -s "$assets/$file" ]; then
        echo "Missing Barista Home Menu asset: $assets/$file" >&2
        exit 1
    fi
done
lookup=/usr/local/share/barista
if [ ! -e "$lookup" ] && [ ! -L "$lookup" ]; then
    install -d /usr/local/share
    ln -s "$assets" "$lookup"
fi
if [ "$(readlink -f "$lookup")" != "$assets" ]; then
    echo "Unexpected guest asset directory: $lookup" >&2
    exit 1
fi
