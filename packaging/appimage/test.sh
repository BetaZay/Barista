#!/usr/bin/env bash
# Exercise the actual artifact without a FUSE mount, system bus or hardware.
set -euo pipefail
if [[ $EUID == 0 || $# != 3 ]]; then
    echo "Run as an ordinary user: bash $0 image version path/to/barista_cli_test" >&2
    exit 2
fi
image=$(realpath "$1")
version=$2
cli_test=$(realpath "$3")
[[ $(basename "$image") == "Barista-$version-x86_64.AppImage" ]]
work=$(mktemp -d)
trap 'rm -rf -- "$work"' EXIT
export HOME=$work XDG_RUNTIME_DIR=$work/runtime XDG_CONFIG_HOME=$work/config
mkdir -m700 "$XDG_RUNTIME_DIR"
unset QT_PLUGIN_PATH LD_LIBRARY_PATH QT_QPA_PLATFORM_PLUGIN_PATH
cd "$work"

# Launch the binary exactly as downloaded (including its executable header).
[[ $("$image" --appimage-extract-and-run --version) == "Barista $version" ]]
QT_QPA_PLATFORM=offscreen "$image" --appimage-extract-and-run --smoke-test --smoke-about
"$image" --appimage-extract >/dev/null
mv squashfs-root "Barista AppDir"
cd "Barista AppDir"
desktop-file-validate org.barista.Barista.desktop
test -s .DirIcon
test -s usr/share/licenses/barista/LICENSE
test -s usr/share/licenses/barista/runtime.LICENSE
grep -Fx "version=$version" usr/share/barista/build-info
xvfb-run -a env QT_QPA_PLATFORM=xcb ./AppRun --smoke-test
dbus-run-session -- "$cli_test" "$PWD/usr/bin/barista-cli" "$PWD/AppRun"

# Check library resolution rather than accidentally testing against CI's Qt.
check_deps() {
    local file=$1
    ldd "$file" > "$work/deps"
    if grep -E 'not found|libQt6[^ ]+ => /(usr/)?lib/' "$work/deps"; then
        echo "Unresolved or host Qt dependency in $file" >&2
        exit 1
    fi
}
for binary in usr/bin/{barista,barista-cli} usr/plugins/{platforms,tls}/*.so; do
    check_deps "$binary"
done
test -e usr/plugins/platforms/libqwayland-generic.so
test -e usr/plugins/tls/libqopensslbackend.so

# Standalone systemd extension: no globally installed libraries, writable
# service files, symlinks to an AppImage mount, or GUI in the system layer.
unsquashfs -lln barista.raw > "$work/service.list"
awk '$2 != "0/0" || $1 !~ /^[-d]/ || $1 ~ /^.....w|^........w/ { print; bad=1 } END {exit bad}' "$work/service.list"
unsquashfs -no-progress -d "$work/extension" barista.raw >/dev/null
cd "$work/extension/usr"
test ! -e bin
test -z "$(find lib -name '*.so*' -print -quit)"
grep -Fx "SYSEXT_VERSION_ID=$version" lib/extension-release.d/extension-release.barista
grep -Fx "version=$version" share/barista/build-info
grep -Fx 'ExecStart=/usr/libexec/barista/barista-service' lib/systemd/system/barista.service
grep -Fx 'SystemdService=barista.service' share/dbus-1/system-services/org.barista.Service1.service
test -s share/dbus-1/system.d/org.barista.Service1.conf
test -s share/polkit-1/actions/org.barista.manage-session.policy
test -s lib/udev/rules.d/70-barista-motion.rules
for binary in libexec/barista/{barista-service,barista-engine,barista-hostapd}; do
    test -x "$binary"
    check_deps "$binary"
done
[[ $(libexec/barista/barista-service --version) == "barista-service $version" ]]
echo "Barista $version AppImage checks passed"
