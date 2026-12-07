#!/bin/sh
set -eu

ROOT="$(CDPATH= cd -- "$(dirname -- "$0")" && pwd)"
VERSION="${1:-}"
STAGE="$ROOT/dist/package-root"

if [ -z "$VERSION" ]; then
    echo "usage: $0 VERSION" >&2
    exit 2
fi
case "$VERSION" in
    [0-9]*) ;;
    *)
        echo "version must start with a digit: $VERSION" >&2
        exit 2
        ;;
esac
case "$VERSION" in
    *[!0-9A-Za-z.+:~-]*)
        echo "invalid Debian package version: $VERSION" >&2
        exit 2
        ;;
esac

for file in \
    "$ROOT/build/remote-tv-armv7" \
    "$ROOT/web/index.html" \
    "$ROOT/com.remotetv.daemon.plist" \
    "$ROOT/packaging/postinst" \
    "$ROOT/packaging/prerm"
do
    if [ ! -f "$file" ]; then
        echo "missing package input: $file" >&2
        exit 1
    fi
done

rm -rf "$STAGE"
mkdir -p \
    "$STAGE/DEBIAN" \
    "$STAGE/usr/local/bin" \
    "$STAGE/usr/local/share/remotetv" \
    "$STAGE/Library/LaunchDaemons"
cp "$ROOT/build/remote-tv-armv7" "$STAGE/usr/local/bin/remote-tv"
cp "$ROOT/web/index.html" "$STAGE/usr/local/share/remotetv/index.html"
cp "$ROOT/com.remotetv.daemon.plist" \
    "$STAGE/Library/LaunchDaemons/com.remotetv.daemon.plist"
sed "s/@VERSION@/$VERSION/" "$ROOT/packaging/control" > "$STAGE/DEBIAN/control"
cp "$ROOT/packaging/postinst" "$STAGE/DEBIAN/postinst"
cp "$ROOT/packaging/prerm" "$STAGE/DEBIAN/prerm"
chmod 755 \
    "$STAGE/DEBIAN/postinst" \
    "$STAGE/DEBIAN/prerm" \
    "$STAGE/usr/local/bin/remote-tv"
chmod 644 \
    "$STAGE/usr/local/share/remotetv/index.html" \
    "$STAGE/Library/LaunchDaemons/com.remotetv.daemon.plist"

echo "Staged Debian package root at $STAGE"
