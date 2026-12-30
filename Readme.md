# Pardus Pen

## Akıllı tahtaya kurulum (ETAP 23)

```
DEB="$(ls -t "$(xdg-user-dir DOWNLOAD)"/pardus-pen_*etap23*.deb | head -n 1)" && T="$(mktemp -d)" && chmod 755 "$T" && dpkg-deb -R "$DEB" "$T/p" && sed -i 's/, *qt6-svg-plugins//' "$T/p/DEBIAN/control" && dpkg-deb --root-owner-group -b "$T/p" "$T/pardus-pen.deb" && sudo apt install -y --allow-downgrades "$T/pardus-pen.deb" && sudo apt-mark hold pardus-pen && echo "KURULUM TAMAM"
```

> **Bu çatal otomatik ders kaydı ekler.** Ayrıntılar: [DERS-KAYDI.md](DERS-KAYDI.md)
Simple qt based pen application

## Features
* Pen, marker, eraser tools
* Line spline, circle drawing
* Color selection
* Thickness selection
* Pen preview
* White, black, transparent backgrounds
* Square, line, none overlays
* Multiple pages
* Undo, redo buttons
* Screenshot
* Clear, exit confirm dialogs
* Minimize button
* Multi touch support
* Gfx tablet support
* Movable floating toolbox

## How to build
### Installing Dependencies
For debian:

`apt install meson ninja-build libarchive-dev pkgconf qt6-base-dev libqt6svg6-dev libpoppler-qt6-dev`

For archlinux:

`pacman -Syu meson ninja pkgconf libarchive qt6-base qt6-tools poppler-qt6`

For alpine:

`apk add meson ninja-build qt6-qtbase-dev qt6-qttools-dev libarchive-dev poppler-qt6-dev g++ bash`

### Building
```
meson setup build
ninja -C build
```

### Installing
```
ninja -C build install
```

## How to create deb package
### Installing Dependencies
```
apt install -yq meson devscripts
```
### Create Deb Package
```
# run as root
mk-build-deps -ir
# run as user
dpkg-buildpackage -us -uc
```
