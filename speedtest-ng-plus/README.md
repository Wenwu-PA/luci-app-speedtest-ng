# Speedtest NG+ · 0.1.0 alpha

Native LuCI speed measurements over DIRECT and an explicit VPN proxy, for OpenWrt.
Inspired by [vad-b/luci-app-speedtest-ng](https://github.com/vad-b/luci-app-speedtest-ng) (GPL-3.0-only). This is an additive package designed for a fork; the original package remains intact and retains Ookla/speedtestcpp. NG+ uses an independent C++17/libcurl engine for Cloudflare and LibreSpeed so both routes are explicitly controllable. It does not yet integrate Ookla, upstream scheduling, or upstream history import.

## Features

- DIRECT, VPN, sequential comparison (not parallel, so the routes do not compete).
- Native LuCI JS, theme inheritance, responsive layout, ASCII speedometer only, Russian/English labels.
- HTTP download/upload, median HTTP latency, mean absolute successive latency difference (jitter), failed HTTP probes, exit IP, Cloudflare POP.
- Single active test, cancellation, TLS verification, proxy DNS via SOCKS5h, no automatic DIRECT fallback on VPN error.
- 50 MB download + 16 MB upload per successful route (LibreSpeed backend may return 50 MiB); bounded receive size and timeouts. Compare uses roughly 132 MB payload total plus protocol overhead. One persistent HTTP connection where the server supports it, no throughput-sized allocation.
- Last 50 result records in `/etc/speedtest-ng-plus-history.json`; atomic write per result. Volatile live status in `/var/run/speedtest-ng-plus`. No service running when idle; status polled from LuCI only while page open.
- No firewall/DHCP/WireGuard/Forkop modifications by this package. No WAN listener. Uses existing LuCI login. Root/admin access only; do not grant the write ACL to untrusted accounts.

## Build on GitHub Actions (recommended)

1. Fork `vad-b/luci-app-speedtest-ng` in GitHub. Copy `speedtest-ng-plus/` and `.github/workflows/speedtest-ng-plus.yml` from the distributed overlay into the root of the fork. Do not replace upstream files.
2. Commit/push these paths. Enable Actions on the fork if disabled. In Actions, run **Build Speedtest NG+**. Artifacts will contain the package and checksum, if the build succeeds.
3. For Redmi AX6000/OpenWrt 24.10.4 use the `ipk` artifact (`mediatek/filogic`, aarch64_cortex-a53). For 25.12.6 use `apk`. Never install an APK on 24.10.

Local alternative (Linux x86_64, unprivileged user, Internet): `./build.sh ipk` or `./build.sh apk`. The script downloads the official SDK, verifies its pinned SHA-256, builds off-router and removes its temporary SDK tree. The archive is cached in `~/.cache/speedtest-ng-plus`. Target SDK packages and live device tests are **not yet verified**.

Install a successfully built IPK (from PC with working VPN):

```fish
scp ./luci-app-speedtest-ng-plus_*.ipk ax6000:/tmp/
ssh ax6000 'opkg install /tmp/luci-app-speedtest-ng-plus_*.ipk && rm -f /tmp/luci-app-speedtest-ng-plus_*.ipk'
```

Open LuCI → Network → Speedtest NG+. If menu does not appear, refresh LuCI session or clear its menu cache. Package dependency resolution may require working OpenWrt feeds; do not use force-depends. No update to OpenWrt required.

## Configure Forkop once (no automatic changes)

In Forkop 2.0.0 **Settings → Network → Exclude devices from routing**, select **System** (`routing_excluded_ips` contains `@system`). This prevents direct tests from being transparently proxied. It also applies to other programs running on the router, not LAN clients. The helper refuses DIRECT/Compare with a Forkop config present until this exclusion is configured. Do not change the existing LAN policies.

In **VPN server**, create a **Mixed** server named `speedtest-local`:

- Listen address: `127.0.0.1` (not `::`, not the LAN/WAN address).
- Port: `17890` (or another unused local port).
- Open port/WAN: disabled.
- Authentication: enabled; add a local username/password in the server's clients list.
- Routing: **via section**, choose `main` (or the user's actual VPN section). Do not choose Direct or shared rules. No client route override.

Apply once using the native Forkop UI, then enter the same port and credentials under NG+ Settings. No additional core is started. Do not publish proxy credentials. Verify the active listener is on loopback only, then run Compare. Check the reported external IPs against your expected routes. Same-IP results produce a warning; a VPN-only run proves SOCKS use, not the downstream exit identity by itself. See [Forkop server documentation](https://ushan0v.github.io/forkop/servers/) and [settings](https://ushan0v.github.io/forkop/settings/).

## Choose test server

Cloudflare uses `https://speed.cloudflare.com` (`/cdn-cgi/trace`, `/__down`, `/__up`). If the ISP blocks Cloudflare directly, DIRECT fails honestly; it cannot measure the direct connection to that server. Select LibreSpeed and supply an HTTPS URL to a working PHP-compatible backend directory containing `getIP.php`, `empty.php`, `garbage.php` (no trailing query/fragment). Use a server reachable both ways to compare. See [LibreSpeed backend documentation](https://github.com/librespeed/speedtest/blob/master/doc.md) and [Cloudflare measurement engine](https://github.com/cloudflare/speedtest). NG+ reports its own HTTP measurement methodology, not an identical implementation of the browser benchmark. Failed HTTP probes are **not** ICMP/UDP packet loss. The latency includes HTTP response time and occasional connection setup. It is not a loaded-latency/bufferbloat test yet.

## Offline development tests

```sh
g++ -std=c++17 -Os -Wall -Wextra -Werror src/main.cpp -lcurl -ljson-c -o /tmp/speedtest-ng-plus
/tmp/speedtest-ng-plus --selftest
python3 tests/integration.py /tmp/speedtest-ng-plus
node --check htdocs/luci-static/resources/view/speedtest-ng-plus/index.js
sh -n root/usr/share/speedtest-ng-plus/helper
```

Tests use local TLS servers and a SOCKS5 relay with distinct synthetic exit IPs. No third-party traffic generated. Actual tested host binary (Linux x86_64, shared libraries): about 39 KiB stripped; measured peak RSS about 9.6 MiB with local TLS comparison. These numbers are not AX6000 benchmarks. C++ engine tests, JS syntax, shell syntax passed; LuCI runtime, OpenWrt SDK compile, actual public endpoints and Forkop on hardware still need validation.

## License

GPL-3.0-only. Upstream attribution retained in this README. No upstream code overwritten by the overlay.
