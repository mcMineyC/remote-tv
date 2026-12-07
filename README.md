# RemoteTV

Native C++ HTTP/WebSocket remote daemon for JellyfinTV on Apple TV 3 (ARMv7, iOS 8). Daemon uses JellyfinTV's existing `jfdebug` IPC: it writes `key <action>` or `snap` to `/var/mobile/Library/Caches/jfcmd`, then waits for `jfcmd.done`. JellyfinTV's `JFDbgRun` performs the BackRow event press/release and screenshot capture in the UI process.

## Build and install

Requires Xcode Command Line Tools and JellyfinTV's iPhoneOS 9.3 SDK. `make` uses `vendor/iPhoneOS9.3.sdk` when present, otherwise `../JellyfinTV/vendor/sdk/iPhoneOS9.3.sdk`.

```sh
make
ATV_PASSWORD=alpine tools/install.sh <apple-tv-ip>
```

Or use `make install IP=<apple-tv-ip>`. Installer deploys the ARMv7 binary and page, signs the binary on-device, enables the `jfdebug` marker, and loads `/Library/LaunchDaemons/com.remotetv.daemon.plist`. `RunAtLoad` starts it at boot; `KeepAlive` restarts it if it exits.

## Debian release

`./stage-package.sh VERSION` stages the ARMv7 daemon, web page, launchd job, and package scripts. Push a `v*` tag to run `.github/workflows/release-deb.yml`; it builds on a self-hosted macOS runner with the iPhoneOS 9.3 SDK, then publishes `remote-tv_VERSION_iphoneos-arm.deb`. Package installation signs the binary and loads launchd job; removing package unloads it.

## Remote

Open `http://<apple-tv-ip>:8080/` from a browser on the same trusted network. WebSocket endpoint is `/ws`. Send plain-text commands (`up`, `down`, `left`, `right`, `menu`, `playpause`, `select`, `cap`) or JSON such as `{"command":"up"}`. Successful `cap` replies include an absolute `imageUrl` served from `/captures/latest.jpg`.

HTTP and WebSocket are unencrypted and unauthenticated. Use only on a trusted LAN.

## Build checks

```sh
make clean && make
make host
plutil -lint com.remotetv.daemon.plist
```
