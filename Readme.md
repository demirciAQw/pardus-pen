# Pardus Pen

## Akıllı tahtaya kurulum (ETAP 23)

**etapadmin** hesabıyla gir ve Pardus Kalem'i kapat. [Sürüm sayfasından](https://github.com/demirciAQw/pardus-pen/releases/tag/v4.4.0-derskaydi1) adında `etap23` geçen paketi indir, **İndirilenler** klasöründe uçbirim aç, şunu yapıştır:

```
sudo apt install ./pardus-pen_*etap23*.deb && sudo apt-mark hold pardus-pen
```

**Ya da** hiçbir şey indirmeden, herhangi bir uçbirime şunu yapıştır (paketi kendisi indirir ve kurar):

```
wget -O /tmp/pardus-pen_etap23.deb "https://github.com/demirciAQw/pardus-pen/releases/download/v4.4.0-derskaydi1/pardus-pen_4.4.0%2Bderskaydi1_pardus23-etap23_amd64.deb" && sudo apt install /tmp/pardus-pen_etap23.deb && sudo apt-mark hold pardus-pen
```

Uçbirimde yapıştırma: **Ctrl+Shift+V**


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
