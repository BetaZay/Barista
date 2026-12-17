#!/usr/bin/env bash
# Reuse the tested Release package. No sudo, package installation or FUSE needed.
set -euo pipefail
umask 022

if [[ $# != 2 || $(uname -m) != x86_64 ]]; then
    echo "Usage on Ubuntu 24.04 x86_64: bash $0 path/to/barista.deb output-directory" >&2
    exit 2
fi
here=$(cd "$(dirname "$0")" && pwd)
deb=$(realpath "$1")
mkdir -p "$2"
dest=$(realpath "$2")
BARISTA_APPIMAGE_TOOLS=${BARISTA_APPIMAGE_TOOLS:+$(realpath "$BARISTA_APPIMAGE_TOOLS")}
work=$(mktemp -d)
trap 'rm -rf -- "$work"' EXIT
cd "$work"

if [[ $(dpkg-deb -f "$deb" Package) != barista || $(dpkg-deb -f "$deb" Architecture) != amd64 ]]; then
    echo "Expected a Barista amd64 DEB" >&2
    exit 1
fi
dpkg-deb -x "$deb" package
version=$(sed -n 's/^version=//p' package/usr/share/barista/build-info)
[[ $version =~ ^[0-9]+\.[0-9]+\.[0-9]+$ && $(dpkg-deb -f "$deb" Version) == "$version"-* ]]
image="Barista-$version-x86_64.AppImage"

# Pin both deployer and runtime. In particular, never let a deployer fetch
# a mutable "continuous" runtime. A local cache supports offline rebuilds.
fetch() {
    local name=$1 url=$2 digest=$3
    if [[ -n ${BARISTA_APPIMAGE_TOOLS:-} ]]; then
        cp "$BARISTA_APPIMAGE_TOOLS/$name" "$name"
    else
        curl -fsSL --proto '=https' --proto-redir '=https' --retry 3 -o "$name" "$url"
    fi
    printf '%s  %s\n' "$digest" "$name" | sha256sum --check
}
fetch linuxdeploy-x86_64.AppImage \
    https://github.com/linuxdeploy/linuxdeploy/releases/download/1-alpha-20251107-1/linuxdeploy-x86_64.AppImage \
    c20cd71e3a4e3b80c3483cef793cda3f4e990aca14014d23c544ca3ce1270b4d
fetch runtime-x86_64 \
    https://github.com/AppImage/type2-runtime/releases/download/20251108/runtime-x86_64 \
    2fca8b443c92510f1483a883f60061ad09b46b978b2631c807cd873a47ec260d
fetch runtime.LICENSE \
    https://raw.githubusercontent.com/AppImage/type2-runtime/20251108/LICENSE \
    aa154fc9070614bbe7921f89db11efd1dba7a1f3a41685958110e2230f9c0ca1
chmod +x linuxdeploy-x86_64.AppImage

# Load Qt libraries and plugins from the same build, including dynamically
# loaded X11, Wayland and HTTPS backends that are invisible to ldd.
app=$work/AppDir
plugins=$(qmake6 -query QT_INSTALL_PLUGINS)
mkdir -p "$app/usr/bin" "$app/usr/plugins"
cp package/usr/bin/{barista,barista-cli} "$app/usr/bin/"
install -Dm755 "$here/AppRun" "$app/AppRun"
printf '[Paths]\nPrefix=..\nPlugins=plugins\n' > "$app/usr/bin/qt.conf"
(
    cd "$plugins"
    cp --parents platforms/{libqoffscreen,libqxcb,libqwayland-egl,libqwayland-generic}.so \
        imageformats/*.so iconengines/libqsvgicon.so tls/libqopensslbackend.so \
        platforminputcontexts/*.so wayland-decoration-client/*.so \
        wayland-graphics-integration-client/libqt-plugin-wayland-egl.so \
        wayland-shell-integration/*.so xcbglintegrations/*.so "$app/usr/plugins/"
)

# Stage only the radio service, its assets and system policies for an
# optional read-only systemd extension. It must never run from the user mount.
ext=$work/extension
service=$ext/usr/libexec/barista
mkdir -p "$ext/usr/lib/extension-release.d" "$service/lib"
(
    cd package
    cp -a --parents usr/lib/systemd/system/barista.service usr/lib/udev/rules.d/70-barista-motion.rules \
        usr/share/dbus-1/{system-services/org.barista.Service1.service,system.d/org.barista.Service1.conf} \
        usr/share/polkit-1/actions/org.barista.manage-session.policy \
        usr/share/barista usr/share/licenses/barista "$ext/"
)
printf 'ID=_any\nARCHITECTURE=x86-64\nSYSEXT_SCOPE=system\nSYSEXT_ID=barista\nSYSEXT_VERSION_ID=%s\n' \
    "$version" > "$ext/usr/lib/extension-release.d/extension-release.barista"
cp package/usr/libexec/barista/{barista-engine,barista-service,barista-hostapd} "$app/usr/bin/"

# linuxdeploy patches RUNPATH and collects the shared library closure.
# PipeWire must use the host's matching SPA modules and configuration.
deps=()
for dir in "$app"/usr/plugins/*; do deps+=(--deploy-deps-only "$dir"); done
./linuxdeploy-x86_64.AppImage --appimage-extract-and-run --appdir "$app" \
    "${deps[@]}" --exclude-library 'libpipewire-0.3.so*'
id=org.barista.Barista
desktop-file-validate "package/usr/share/applications/$id.desktop"
install -Dm644 "package/usr/share/applications/$id.desktop" "$app/usr/share/applications/$id.desktop"
install -Dm644 "package/usr/share/pixmaps/$id.png" "$app/usr/share/pixmaps/$id.png"
ln -s "usr/share/applications/$id.desktop" "$app/$id.desktop"
ln -s "usr/share/pixmaps/$id.png" "$app/$id.png"
ln -s "$id.png" "$app/.DirIcon"

# Preserve the trusted absolute paths from the native package. Only copy the
# service's dependencies into its private directory, never over system libraries.
for exe in barista-engine barista-service barista-hostapd; do
    ldd "$app/usr/bin/$exe" > "$exe.deps"
    if grep -F 'not found' "$exe.deps"; then exit 1; fi
    while read -r soname; do
        if [[ -f $app/usr/lib/$soname ]]; then
            cp -L "$app/usr/lib/$soname" "$service/lib/"
        fi
    done < <(awk '$2 == "=>" {print $1}' "$exe.deps")
    mv "$app/usr/bin/$exe" "$service/"
    patchelf --set-rpath "\$ORIGIN/lib" "$service/$exe"
done
printf '[Paths]\nPrefix=.\nPlugins=plugins\n' > "$service/qt.conf"
install -Dm644 "$here/../../LICENSE" "$app/usr/share/licenses/barista/LICENSE"
install -m644 package/usr/share/barista/Figtree-OFL.txt runtime.LICENSE "$app/usr/share/licenses/barista/"
cp package/usr/share/licenses/barista/Jost-OFL.txt "$app/usr/share/licenses/barista/"
install -Dm644 package/usr/share/barista/build-info "$app/usr/share/barista/build-info"

# All files in the extension are root-owned in the filesystem image. No
# install scripts run on launch. Extraction is also available without FUSE.
opts=(-noappend -all-root -no-xattrs -no-progress -comp zstd -processors 4)
mksquashfs "$ext" "$app/barista.raw" "${opts[@]}"
mksquashfs "$app" desktop.squashfs "${opts[@]}"
cat runtime-x86_64 desktop.squashfs > "$image"
install -m755 "$image" "$dest/$image"
