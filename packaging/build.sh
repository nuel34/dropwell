#!/bin/sh
# Builds, tests and packages Dropwell for the distribution it runs on. Meant for
# a throwaway container, as root, since it installs what it needs:
#   podman run --rm -v "$PWD:/src:ro" -v "$PWD/dist:/out" debian:13 /src/packaging/build.sh
# The package is left in /out.
set -eu
src=$(cd "$(dirname "$0")/.." && pwd)
out=${OUT:-/out}
version=$(sed -n 's/^project(dropwell VERSION \([0-9.]*\).*/\1/p' "$src/CMakeLists.txt")
test -n "$version"
summary='Install apps on Linux by dragging them into a folder'
. /etc/os-release

build() {
    # The checkout is read-only and may hold files from another system.
    id builder >/dev/null 2>&1 || useradd -m builder
    mkdir -p /build/tree
    tar -C "$src" --exclude=./build --exclude=./dist --exclude=./.git -c . | tar -C /build/tree -x
    chown -R builder /build
    export CXXFLAGS='-O2 -fstack-protector-strong -D_FORTIFY_SOURCE=2' LDFLAGS='-Wl,-z,relro,-z,now'
    cd /build/tree
    # The tests, as someone without rights and then the app itself.
    runuser -u builder -- env LANG=C.UTF-8 bin/test
    runuser -u builder -- cmake -S . -B build/package -DCMAKE_BUILD_TYPE=Release -DBUILD_TESTING=OFF -DCMAKE_INSTALL_PREFIX=/usr
    runuser -u builder -- cmake --build build/package -j"$(nproc)" --target dropwell
    DESTDIR=/build/package cmake --install build/package --strip
}

case $ID in
debian|ubuntu)
    export DEBIAN_FRONTEND=noninteractive
    apt-get update -q
    qml='qml6-module-qtquick-controls, qml6-module-qtquick-layouts, qml6-module-qtquick-shapes, qml6-module-qtquick-window, qml6-module-qtquick-templates, qml6-module-qtqml-workerscript'
    apt-get install -qy --no-install-recommends g++ make cmake dpkg-dev file curl ca-certificates desktop-file-utils \
        qt6-base-dev qt6-declarative-dev qt6-svg-plugins $(echo "$qml" | tr -d ,) fonts-dejavu-core \
        squashfs-tools tar xz-utils gzip unzip
    build
    root=/build/package
    mkdir -p "$root/DEBIAN" "$root/usr/share/doc/dropwell" debian
    mv "$root/usr/share/licenses/dropwell/LICENSE" "$root/usr/share/doc/dropwell/copyright"
    rm -r "$root/usr/share/licenses"
    # Finds the packages that the libraries in use come from.
    printf 'Source: dropwell\n\nPackage: dropwell\nArchitecture: any\n' > debian/control
    libraries=$(dpkg-shlibdeps -O "$root/usr/bin/dropwell" | sed -n 's/^shlibs:Depends=//p')
    test -n "$libraries"
    cat > "$root/DEBIAN/control" <<CONTROL
Package: dropwell
Version: $version-1~$ID$VERSION_ID
Section: utils
Priority: optional
Architecture: $(dpkg --print-architecture)
Maintainer: nuel34 <nuel34@users.noreply.github.com>
Installed-Size: $(du -sk "$root/usr" | cut -f1)
Depends: $libraries, $qml, qt6-svg-plugins, squashfs-tools, tar, unzip, xdg-utils, xz-utils
Recommends: qt6-wayland
Homepage: https://github.com/nuel34/dropwell
Description: $summary
CONTROL
    dpkg-deb --root-owner-group --build "$root" \
        "$out/dropwell_$version-1~$ID${VERSION_ID}_$(dpkg --print-architecture).deb"
    ;;
fedora)
    dnf -qy install --setopt=install_weak_deps=False gcc-c++ make cmake rpm-build curl util-linux desktop-file-utils \
        qt6-qtbase-devel qt6-qtdeclarative-devel qt6-qtsvg dejavu-sans-fonts squashfs-tools tar xz gzip unzip
    build
    cat > dropwell.spec <<SPEC
Name: dropwell
Version: $version
Release: 1.fc$VERSION_ID
Summary: $summary
License: MIT
URL: https://github.com/nuel34/dropwell
Requires: qt6-qtdeclarative, qt6-qtsvg, squashfs-tools, tar, unzip, xz, xdg-utils, hicolor-icon-theme
Recommends: qt6-qtwayland
%description
$summary.
%install
cp -a /build/package/. %{buildroot}/
%files
/usr/bin/dropwell
/usr/share/applications/dropwell.desktop
/usr/share/icons/hicolor/scalable/apps/dropwell.svg
/usr/share/folio/plugins/dropwell
%license /usr/share/licenses/dropwell
SPEC
    rpmbuild -bb --define "_rpmdir $out" --define "_build_name_fmt %%{NAME}-%%{VERSION}-%%{RELEASE}.%%{ARCH}.rpm" \
        --define 'debug_package %{nil}' dropwell.spec
    ;;
arch)
    pacman -Syu --noconfirm --needed base-devel cmake qt6-base qt6-declarative qt6-svg ttf-dejavu curl \
        desktop-file-utils hicolor-icon-theme squashfs-tools tar unzip xdg-utils xz
    build
    # makepkg refuses to run as root.
    install -d -o builder /build/arch
    install -o builder -m644 packaging/arch/PKGBUILD /build/arch/PKGBUILD
    (cd /build/arch && DROPWELL_VERSION="$version" runuser -u builder -- makepkg)
    cp /build/arch/*.pkg.tar.zst "$out"
    ;;
*)
    echo "No package is made for $ID" >&2
    exit 1
    ;;
esac
