#!/usr/bin/env bash
# Produce one seed from this run's tested DEB for both Windows CI jobs.
set -euo pipefail
deb=${1:?missing Debian package}
inputs=${2:?missing native build witness}
output=${3:?missing provisioning directory}

[[ $(dpkg-deb -f "$deb" Package) == barista ]]
[[ $(dpkg-deb -f "$deb" Architecture) == amd64 ]]
deb_version=$(dpkg-deb -f "$deb" Version)
[[ ${deb_version%-*} == "$BARISTA_VERSION" ]]
info=$(dpkg-deb --fsys-tarfile "$deb" | tar -xO ./usr/share/barista/build-info)
grep -Fx "version=$BARISTA_VERSION" <<< "$info"
grep -Fx "revision=$GITHUB_SHA" <<< "$info"

/usr/bin/python3 scripts/windows-guest-smoke.py seed --package "$deb" \
    --build-inputs "$inputs" --version "$BARISTA_VERSION" --source "$GITHUB_SHA" --output "$output"
