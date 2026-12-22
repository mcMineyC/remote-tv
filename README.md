# RemoteTV

Native C++ HTTP/WebSocket remote daemon for JellyfinTV on Apple TV 3 (ARMv7, iOS 8). Daemon uses JellyfinTV's existing `jfdebug` IPC: it writes `key <action>` or `snap` to `/var/mobile/Library/Caches/jfcmd`, then waits for `jfcmd.done`. JellyfinTV's `JFDbgRun` performs the BackRow event press/release and screenshot capture in the UI process.

## Build and install

Requires Xcode Command Line Tools and the patched iPhoneOS 9.3 SDK. `tools/setup-sdk.sh` fetches it into `vendor/sdk`; without that, `make` uses `../JellyfinTV/vendor/sdk` if it exists.

```sh
make
ATV_PASSWORD=alpine tools/install.sh <apple-tv-ip>
```

Or use `make install IP=<apple-tv-ip>`. Installer deploys the ARMv7 binary and page, signs the binary on-device, enables the `jfdebug` marker, and loads `/Library/LaunchDaemons/com.remotetv.daemon.plist`. `RunAtLoad` starts it at boot; `KeepAlive` restarts it if it exits.

## Debian release

Push a version tag (`git tag v1.0.0 && git push origin v1.0.0`) to run `.github/workflows/release.yml`. It builds `RemoteTV_1.0.0.deb` on a GitHub-hosted macOS runner and attaches it to a release; a suffix (`v1.0.0-beta1`) makes it a prerelease. `packaging/build-deb.sh 1.0.0` builds the same package locally, into `out/`. Package installation signs the binary and loads the launchd job; removing the package unloads it.

## Remote

Open `http://<apple-tv-ip>:8080/` from a browser on the same trusted network. WebSocket endpoint is `/ws`. Send plain-text commands (`up`, `down`, `left`, `right`, `menu`, `playpause`, `select`, `cap`) or JSON such as `{"command":"up"}`. Successful `cap` replies include an absolute `imageUrl` served from `/captures/latest.jpg`.

HTTP and WebSocket are unencrypted and unauthenticated. Use only on a trusted LAN.

## Build checks

```sh
make clean && make
make host
plutil -lint com.remotetv.daemon.plist
```
