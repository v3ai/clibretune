#!/bin/sh
# make_appimage.sh - package a Linux build as an AppImage: one file that runs like the plain
# binary and carries the logo, so file managers show it (Linux Mint's xapp thumbnailer, and
# others that read an AppImage's .DirIcon), and AppImage integration tools can add a menu entry.
#
#   tools/make_appimage.sh BINARY RUNTIME OUT.AppImage
#
# BINARY   build/clibretune for the target architecture
# RUNTIME  the AppImage type 2 runtime for that architecture: a static ELF that mounts (or, with
#          --appimage-extract-and-run, unpacks) the squashfs appended to it and starts AppRun.
#          The release workflow downloads a pinned version and checks its SHA-256.
#
# The image holds AppRun -> usr/bin/clibretune, the desktop file, the logo as .DirIcon and
# clibretune.png (256 px from the app's own renderer, assets/logo) and the scalable SVG.
# Needs mksquashfs (squashfs-tools).
set -e
if [ $# -ne 3 ]; then
    echo "usage: tools/make_appimage.sh BINARY RUNTIME OUT.AppImage" >&2
    exit 2
fi
bin=$1
runtime=$2
out=$3
root=$(cd "$(dirname "$0")/.." && pwd)
work=$(mktemp -d "${TMPDIR:-/tmp}/clibretune-appimage.XXXXXX")
trap 'rm -rf "$work"' EXIT INT TERM

app=$work/AppDir
mkdir -p "$app/usr/bin" "$app/usr/share/applications" \
    "$app/usr/share/icons/hicolor/256x256/apps" "$app/usr/share/icons/hicolor/scalable/apps"
cp "$bin" "$app/usr/bin/clibretune"
chmod 755 "$app/usr/bin/clibretune"
ln -s usr/bin/clibretune "$app/AppRun"
cp "$root/packaging/linux/clibretune.desktop" "$app/clibretune.desktop"
cp "$root/packaging/linux/clibretune.desktop" "$app/usr/share/applications/clibretune.desktop"
cp "$root/assets/logo/clibretune-256.png" "$app/clibretune.png"
cp "$root/assets/logo/clibretune-256.png" "$app/.DirIcon"
cp "$root/assets/logo/clibretune-256.png" "$app/usr/share/icons/hicolor/256x256/apps/clibretune.png"
cp "$root/assets/logo/clibretune.svg" "$app/usr/share/icons/hicolor/scalable/apps/clibretune.svg"

# gzip: every AppImage runtime and every squashfs reader (thumbnailers included) knows it
mksquashfs "$app" "$work/fs.squashfs" -root-owned -noappend -comp gzip -no-progress -quiet
cat "$runtime" "$work/fs.squashfs" > "$out.tmp"
chmod 755 "$out.tmp"
mv -f "$out.tmp" "$out"
echo "make_appimage: $out ($(wc -c < "$out" | tr -d ' ') bytes)"
