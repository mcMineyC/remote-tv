#!/bin/bash
set -euo pipefail

ROOT="$(CDPATH= cd -- "$(dirname -- "$0")/.." && pwd)"
IP="${1:-}"
SSH_HELPER="$ROOT/../JellyfinTV/tools/atv.sh"
BIN="$ROOT/build/remote-tv-armv7"
PLIST="$ROOT/com.remotetv.daemon.plist"

if [ -z "$IP" ]; then
    echo "usage: $0 <apple-tv-ip>" >&2
    exit 2
fi
if [ ! -x "$BIN" ]; then
    echo "Build first: make" >&2
    exit 1
fi
if [ ! -x "$SSH_HELPER" ]; then
    echo "JellyfinTV SSH helper missing: $SSH_HELPER" >&2
    exit 1
fi

export ATV_PASSWORD="${ATV_PASSWORD:-alpine}"

"$SSH_HELPER" "$IP" \
    'mkdir -p /usr/local/bin /usr/local/share/remotetv /Library/LaunchDaemons /var/mobile/Library/Caches'
cat "$BIN" | "$SSH_HELPER" "$IP" 'cat > /usr/local/bin/remote-tv'
cat "$ROOT/web/index.html" | "$SSH_HELPER" "$IP" 'cat > /usr/local/share/remotetv/index.html'
cat "$PLIST" | "$SSH_HELPER" "$IP" \
    'cat > /Library/LaunchDaemons/com.remotetv.daemon.plist'

"$SSH_HELPER" "$IP" '
  set -e
  chown root:wheel /usr/local/bin/remote-tv /usr/local/share/remotetv/index.html
  chmod 755 /usr/local/bin/remote-tv
  chmod 644 /usr/local/share/remotetv/index.html
  /usr/bin/ldid -S /usr/local/bin/remote-tv
  chown root:wheel /Library/LaunchDaemons/com.remotetv.daemon.plist
  chmod 644 /Library/LaunchDaemons/com.remotetv.daemon.plist
  touch /var/mobile/Library/Caches/jfdebug
  launchctl unload /Library/LaunchDaemons/com.remotetv.daemon.plist >/dev/null 2>&1 || true
  launchctl load /Library/LaunchDaemons/com.remotetv.daemon.plist
'

echo "Installed and loaded com.remotetv.daemon; launchd will keep it running at boot."
echo "Remote page: http://$IP:8080/"
