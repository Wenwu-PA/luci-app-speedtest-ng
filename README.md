# Speedtest by Wenwu

Lightweight, native network speed testing for OpenWrt.

**DIRECT / VPN · C++17 · LuCI · Forkop**

Speedtest by Wenwu is a fork of [Speedtest NG](https://github.com/vad-b/luci-app-speedtest-ng) maintained by [Wenwu-PA](https://github.com/Wenwu-PA). It measures internet performance directly from the router, independently of the client browser.

## Features

- Independent DIRECT and VPN measurements through local Forkop routes.
- Native C++17 engine with libcurl and json-c.
- Four concurrent HTTPS upload streams, single-connection download.
- Cloudflare and nine public LibreSpeed endpoints, manual/custom server selection, automatic endpoint selection, and per-operator rate-limit handling.
- Animated six-row Vector ASCII gauge, automatic return to zero after a test, native LuCI themes, Russian and English UI.
- HTTP latency, jitter, failed probes, external IP, bounded history and JSON export.
- Bounded diagnostic journal in RAM. No resident measurement process.

## Screenshots

![Vector interface, v0.1.6 (before rebranding)](docs/images/ngplus-vector.webp)

## Installation

OpenWrt 24.10 (IPK) and 25.12 (APK), MediaTek Filogic / aarch64_cortex-a53 builds are provided as [GitHub Actions artifacts](https://github.com/Wenwu-PA/luci-app-speedtest-ng/actions/workflows/speedtest-ng-plus.yml). Select a successful build and download the matching artifact.

For OpenWrt 24.10, copy the IPK to the router and install with `opkg install /tmp/luci-app-speedtest-ng-plus_*.ipk`. If using Forkop 2.0.0 with a connection section named `main`, run `/usr/share/speedtest-ng-plus/setup-forkop` once, then `/etc/init.d/rpcd restart` and sign in to LuCI again.

Open **Network → Speedtest by Wenwu**.

## Build

On an unprivileged x86-64 Linux host:

```sh
cd speedtest-ng-plus
bash build.sh ipk
```

Use `bash build.sh apk` for the APK target. See [technical documentation](speedtest-ng-plus/README.md) for dependencies, route setup and tests.

## Measurement notes

The test runs on the router itself. HTTP latency is not ICMP ping; failed HTTP probes are not packet loss. Different routes may reach different Cloudflare locations. Throughput depends on the server, VPN protocol, router and connection. Speedtest by Wenwu is not an Ookla client.

## Upstream and license

The original Speedtest NG implementation remains in the repository; its documentation is preserved in [README.upstream.md](README.upstream.md). Speedtest by Wenwu is a separate package under [GPL-3.0](LICENSE).

