#!/usr/bin/env bash
set -e

SCRIPT_DIR="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
REPO_ROOT="$(cd "$SCRIPT_DIR/../.." && pwd)"
cd "$REPO_ROOT"

VERSION="${1:-2.0.0}"
DIST_DIR="$REPO_ROOT/dist/linux"
PKG_DIR="$DIST_DIR/Classic_Vienna_290_Linux_v${VERSION}"

echo "=========================================================="
echo " Packaging Classic Vienna 290 Linux Distribution v${VERSION}"
echo "=========================================================="

VST3_SRC=$(find "build/ClassicVienna290_artefacts/Release" "build/ClassicVienna290_artefacts" -name "Classic Vienna 290.vst3" -type d 2>/dev/null | head -n 1)
STANDALONE_SRC=$(find "build/ClassicVienna290_artefacts/Release" "build/ClassicVienna290_artefacts" -name "Classic Vienna 290" -type f 2>/dev/null | head -n 1)

if [ -z "$VST3_SRC" ] || [ ! -d "$VST3_SRC" ]; then
    echo "ERROR: Classic Vienna 290.vst3 was not found in build/ClassicVienna290_artefacts!"
    ls -laR build/ClassicVienna290_artefacts 2>/dev/null || true
    exit 1
fi

if [ -z "$STANDALONE_SRC" ] || [ ! -f "$STANDALONE_SRC" ]; then
    echo "ERROR: Classic Vienna 290 standalone executable was not found in build/ClassicVienna290_artefacts!"
    ls -laR build/ClassicVienna290_artefacts 2>/dev/null || true
    exit 1
fi

echo "Found Linux artifacts:"
echo " - VST3:       $VST3_SRC"
echo " - Standalone: $STANDALONE_SRC"

rm -rf "$PKG_DIR"
mkdir -p "$PKG_DIR"

cp -R "$VST3_SRC" "$PKG_DIR/Classic Vienna 290.vst3"
cp "$STANDALONE_SRC" "$PKG_DIR/Classic Vienna 290"
chmod +x "$PKG_DIR/Classic Vienna 290"
cp packaging/common/README_INSTALL.txt "$PKG_DIR/README.txt"
cp "$SCRIPT_DIR/uninstall.sh" "$PKG_DIR/uninstall.sh"
chmod +x "$PKG_DIR/uninstall.sh"
if [ -f "assets/icons/exported/png/classic_290_512.png" ]; then
    cp "assets/icons/exported/png/classic_290_512.png" "$PKG_DIR/classic_290.png"
fi
if [ -f "assets/Classic 290.svg" ]; then
    cp "assets/Classic 290.svg" "$PKG_DIR/classic_290.svg"
fi

cat << 'INSTALL_EOF' > "$PKG_DIR/install.sh"
#!/usr/bin/env bash
set -e

SCRIPT_DIR="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
echo "=========================================================="
echo " Installing Classic Vienna 290 (Linux)"
echo " by Signal Forge Audio Labs"
echo "=========================================================="

# 1. Install VST3 plugin
DEST_VST3="$HOME/.vst3"
mkdir -p "$DEST_VST3"
echo "[1/4] Installing VST3 plugin to $DEST_VST3/Classic Vienna 290.vst3 ..."
rm -rf "$DEST_VST3/Bosendorfer Imperial 290.vst3"
rm -rf "$DEST_VST3/Classic Vienna 290.vst3"
cp -R "$SCRIPT_DIR/Classic Vienna 290.vst3" "$DEST_VST3/"
chmod -R 755 "$DEST_VST3/Classic Vienna 290.vst3"

# 2. Install Standalone binary
DEST_BIN="$HOME/.local/bin"
mkdir -p "$DEST_BIN"
echo "[2/4] Installing standalone executable to $DEST_BIN/classic-vienna-290 ..."
rm -f "$DEST_BIN/classic-vienna-290" "$DEST_BIN/bosendorfer-imperial-290"
cp "$SCRIPT_DIR/Classic Vienna 290" "$DEST_BIN/classic-vienna-290"
chmod 755 "$DEST_BIN/classic-vienna-290"
ln -sf "$DEST_BIN/classic-vienna-290" "$DEST_BIN/bosendorfer-imperial-290"

# 3. Install Uninstaller script
echo "[3/4] Installing uninstaller to $DEST_BIN/classic-vienna-290-uninstall ..."
if [ -f "$SCRIPT_DIR/uninstall.sh" ]; then
    cp "$SCRIPT_DIR/uninstall.sh" "$DEST_BIN/classic-vienna-290-uninstall"
    chmod 755 "$DEST_BIN/classic-vienna-290-uninstall"
fi

# Ensure default ALSA audio output configuration exists for Standalone
SETTINGS_FILE="$HOME/.config/Classic Vienna 290.settings"
mkdir -p "$HOME/.config"
if [ ! -f "$SETTINGS_FILE" ] || grep -q 'name="audioSetup" val=""' "$SETTINGS_FILE" 2>/dev/null; then
    cat > "$SETTINGS_FILE" << 'SETTINGS_EOF'
<?xml version="1.0" encoding="UTF-8"?>

<PROPERTIES>
  <VALUE name="windowX" val="460"/>
  <VALUE name="windowY" val="180"/>
  <VALUE name="audioSetup">
    <DEVICESETUP deviceType="ALSA" audioOutputDeviceName="default" audioInputDeviceName=""
                 audioDeviceRate="44100.0" audioDeviceBufferSize="512" audioDeviceOutChans="11"/>
  </VALUE>
  <VALUE name="shouldMuteInput" val="1"/>
</PROPERTIES>
SETTINGS_EOF
fi

# 4. Install launcher icons & create desktop shortcut
DESKTOP_DIR="$HOME/Desktop"
APPS_DIR="$HOME/.local/share/applications"
ICON_PNG_DIR="$HOME/.local/share/icons/hicolor/512x512/apps"
ICON_SVG_DIR="$HOME/.local/share/icons/hicolor/scalable/apps"
mkdir -p "$APPS_DIR" "$ICON_PNG_DIR" "$ICON_SVG_DIR"
rm -f "$APPS_DIR/bosendorfer-imperial-290.desktop" "$DESKTOP_DIR/Bosendorfer_Imperial_290.desktop"

ICON_FIELD="audio-card"
if [ -f "$SCRIPT_DIR/classic_290.png" ]; then
    cp "$SCRIPT_DIR/classic_290.png" "$ICON_PNG_DIR/classic_290.png"
    ICON_FIELD="classic_290"
fi
if [ -f "$SCRIPT_DIR/classic_290.svg" ]; then
    cp "$SCRIPT_DIR/classic_290.svg" "$ICON_SVG_DIR/classic_290.svg"
    ICON_FIELD="classic_290"
fi
if command -v gtk-update-icon-cache >/dev/null 2>&1; then
    gtk-update-icon-cache -f -t "$HOME/.local/share/icons/hicolor" 2>/dev/null || true
fi

cat << DESKTOP_EOF > "$APPS_DIR/classic-vienna-290.desktop"
[Desktop Entry]
Version=1.0
Type=Application
Name=Classic Vienna 290
Comment=Concert Grand Piano
Exec=$DEST_BIN/classic-vienna-290
Icon=$ICON_FIELD
Terminal=false
Categories=AudioVideo;Audio;Music;
StartupNotify=true
DESKTOP_EOF
chmod +x "$APPS_DIR/classic-vienna-290.desktop"

if [ -d "$DESKTOP_DIR" ]; then
    cp "$APPS_DIR/classic-vienna-290.desktop" "$DESKTOP_DIR/Classic_Vienna_290.desktop"
    chmod +x "$DESKTOP_DIR/Classic_Vienna_290.desktop"
    gio set "$DESKTOP_DIR/Classic_Vienna_290.desktop" metadata::trusted true 2>/dev/null || true
fi

echo "[4/4] Created Desktop and Application menu shortcuts."
echo "=========================================================="
echo " Installation complete!"
echo " - VST3:        $DEST_VST3/Classic Vienna 290.vst3"
echo " - Standalone:  $DEST_BIN/classic-vienna-290"
echo " - Uninstaller: $DEST_BIN/classic-vienna-290-uninstall"
echo "=========================================================="
INSTALL_EOF
chmod +x "$PKG_DIR/install.sh"

cd "$DIST_DIR"
tar -czvf "Classic_Vienna_290_Linux_v${VERSION}.tar.gz" "Classic_Vienna_290_Linux_v${VERSION}"
zip -r "Classic_Vienna_290_Linux_v${VERSION}.zip" "Classic_Vienna_290_Linux_v${VERSION}"

# Build standalone uninstaller (.run)
RUN_UNINSTALLER="$DIST_DIR/Classic_Vienna_290_Linux_v${VERSION}_Uninstaller.run"
cp "$SCRIPT_DIR/uninstall.sh" "$RUN_UNINSTALLER"
chmod +x "$RUN_UNINSTALLER"

# Build self-extracting installable binary (.run)
RUN_INSTALLER="$DIST_DIR/Classic_Vienna_290_Linux_v${VERSION}_Installer.run"
cat << 'RUN_HEADER_EOF' > "$RUN_INSTALLER"
#!/usr/bin/env bash
set -e
echo "=========================================================="
echo " Classic Vienna 290 v2.0.0 Self-Extracting Installer"
echo " by Signal Forge Audio Labs"
echo "=========================================================="
TMP_EXTRACT="$(mktemp -d /tmp/classic_vienna_installer.XXXXXX)"
trap 'rm -rf "$TMP_EXTRACT"' EXIT
ARCHIVE_LINE=$(awk '/^__ARCHIVE_BELOW__/ {print NR + 1; exit 0; }' "$0")
tail -n +"$ARCHIVE_LINE" "$0" | tar -xz -C "$TMP_EXTRACT"
if [ "${1:-}" = "--uninstall" ] || [ "${1:-}" = "uninstall" ]; then
    shift
    bash "$TMP_EXTRACT/Classic_Vienna_290_Linux_v2.0.0/uninstall.sh" "$@"
else
    bash "$TMP_EXTRACT/Classic_Vienna_290_Linux_v2.0.0/install.sh" "$@"
fi
exit 0
__ARCHIVE_BELOW__
RUN_HEADER_EOF
cat "Classic_Vienna_290_Linux_v${VERSION}.tar.gz" >> "$RUN_INSTALLER"
chmod +x "$RUN_INSTALLER"

# Build Debian/Ubuntu/Mint installable package (.deb)
DEB_STAGE="$(mktemp -d /tmp/classic_vienna_deb_stage.XXXXXX)"
chmod 755 "$DEB_STAGE"
mkdir -p "$DEB_STAGE/DEBIAN"
chmod 755 "$DEB_STAGE/DEBIAN"
mkdir -p "$DEB_STAGE/usr/bin"
mkdir -p "$DEB_STAGE/usr/lib/vst3"
mkdir -p "$DEB_STAGE/usr/share/applications"
mkdir -p "$DEB_STAGE/usr/share/icons/hicolor/512x512/apps"
mkdir -p "$DEB_STAGE/usr/share/icons/hicolor/scalable/apps"

cp "$REPO_ROOT/$STANDALONE_SRC" "$DEB_STAGE/usr/bin/classic-vienna-290"
chmod 755 "$DEB_STAGE/usr/bin/classic-vienna-290"
cp "$SCRIPT_DIR/uninstall.sh" "$DEB_STAGE/usr/bin/classic-vienna-290-uninstall"
chmod 755 "$DEB_STAGE/usr/bin/classic-vienna-290-uninstall"
cp -R "$REPO_ROOT/$VST3_SRC" "$DEB_STAGE/usr/lib/vst3/Classic Vienna 290.vst3"
chmod -R 755 "$DEB_STAGE/usr/lib/vst3/Classic Vienna 290.vst3"

if [ -f "$REPO_ROOT/assets/icons/exported/png/classic_290_512.png" ]; then
    cp "$REPO_ROOT/assets/icons/exported/png/classic_290_512.png" "$DEB_STAGE/usr/share/icons/hicolor/512x512/apps/classic_290.png"
    chmod 644 "$DEB_STAGE/usr/share/icons/hicolor/512x512/apps/classic_290.png"
fi
if [ -f "$REPO_ROOT/assets/Classic 290.svg" ]; then
    cp "$REPO_ROOT/assets/Classic 290.svg" "$DEB_STAGE/usr/share/icons/hicolor/scalable/apps/classic_290.svg"
    chmod 644 "$DEB_STAGE/usr/share/icons/hicolor/scalable/apps/classic_290.svg"
fi

cat << 'DEB_DESKTOP_EOF' > "$DEB_STAGE/usr/share/applications/classic-vienna-290.desktop"
[Desktop Entry]
Version=1.0
Type=Application
Name=Classic Vienna 290
Comment=Concert Grand Piano
Exec=/usr/bin/classic-vienna-290
Icon=classic_290
Terminal=false
Categories=AudioVideo;Audio;Music;
StartupNotify=true
DEB_DESKTOP_EOF

cat << 'DEB_POSTRM_EOF' > "$DEB_STAGE/DEBIAN/postrm"
#!/bin/sh
set -e
if [ "$1" = "remove" ] || [ "$1" = "purge" ]; then
    rm -rf "/usr/lib/vst3/Classic Vienna 290.vst3"
    if command -v update-desktop-database >/dev/null 2>&1; then
        update-desktop-database /usr/share/applications 2>/dev/null || true
    fi
fi
exit 0
DEB_POSTRM_EOF
chmod 755 "$DEB_STAGE/DEBIAN/postrm"

INSTALLED_KB=$(du -sk "$DEB_STAGE/usr" | cut -f1)
cat << DEB_CONTROL_EOF > "$DEB_STAGE/DEBIAN/control"
Package: classic-vienna-290
Version: ${VERSION}
Section: sound
Priority: optional
Architecture: amd64
Installed-Size: ${INSTALLED_KB}
Maintainer: Signal Forge Audio Labs <support@sfalabs.digital>
Description: Classic Vienna 290 Concert Grand by Signal Forge Audio Labs
 97-Key Concert Grand Piano Rompler with dual-microphone convolution and room IRs.
 Includes both the Standalone application and the VST3 plugin.
DEB_CONTROL_EOF

DEB_OUT="$DIST_DIR/classic-vienna-290_${VERSION}_amd64.deb"
if command -v dpkg-deb >/dev/null 2>&1; then
    dpkg-deb --root-owner-group --build "$DEB_STAGE" "$DEB_OUT"
else
    python3 - "$DEB_STAGE" "$DEB_OUT" << 'PY_DEB_EOF'
import os, sys, tarfile, time

stage_dir, deb_path = sys.argv[1], sys.argv[2]
control_tar = os.path.join(stage_dir, "control.tar.gz")
data_tar = os.path.join(stage_dir, "data.tar.gz")

def reset_tarinfo(ti):
    ti.uid = ti.gid = 0
    ti.uname = ti.gname = "root"
    return ti

with tarfile.open(control_tar, "w:gz") as tf:
    tf.add(os.path.join(stage_dir, "DEBIAN", "control"), arcname="./control", filter=reset_tarinfo)
    postrm_path = os.path.join(stage_dir, "DEBIAN", "postrm")
    if os.path.exists(postrm_path):
        tf.add(postrm_path, arcname="./postrm", filter=reset_tarinfo)

with tarfile.open(data_tar, "w:gz") as tf:
    tf.add(os.path.join(stage_dir, "usr"), arcname="./usr", filter=reset_tarinfo)

def ar_member(name, data):
    hdr = f"{name:<16}{int(time.time()):<12}0     0     100644  {len(data):<10}`\n".encode("ascii")
    pad = b"\n" if len(data) % 2 == 1 else b""
    return hdr + data + pad

with open(deb_path, "wb") as f:
    f.write(b"!<arch>\n")
    f.write(ar_member("debian-binary", b"2.0\n"))
    with open(control_tar, "rb") as cf:
        f.write(ar_member("control.tar.gz", cf.read()))
    with open(data_tar, "rb") as df:
        f.write(ar_member("data.tar.gz", df.read()))
PY_DEB_EOF
fi
rm -rf "$DEB_STAGE"

echo "=========================================================="
echo " Linux packages created:"
echo " - $RUN_INSTALLER"
echo " - $RUN_UNINSTALLER"
echo " - $DEB_OUT"
echo " - $DIST_DIR/Classic_Vienna_290_Linux_v${VERSION}.tar.gz"
echo " - $DIST_DIR/Classic_Vienna_290_Linux_v${VERSION}.zip"
echo "=========================================================="
