# Speedtest NG+ 0.1.4

Native C++17 speed tests with a lightweight LuCI front end. Derived from Speedtest NG, GPL-3.0-only. DIRECT and VPN are independent tests; the old comparison mode is retained only in the engine for compatibility and regression testing. History retains the last 50 measurements. Vector horizontal ASCII scale; failed status requests retain the last measurement and block duplicate starts until a fresh status arrives. Browser-only interpolation of real speed samples (up to 30 FPS); 250 ms status polling while active and 2 s at rest, one status request at a time. Each transfer phase uses repeated chunks for up to a nominal four-second measurement window, with caps of 300 MB download (Cloudflare) or 384 MiB (LibreSpeed) and 160 MB upload per test. A single slow request can exceed that window. The error journal is bounded in RAM and cleared by reboot; browser errors are session-local. Respects reduced motion and stops animation at rest.

## Build and install

GitHub Actions builds IPK for OpenWrt 24.10.4 and APK for 25.12.6, MediaTek Filogic. On an unprivileged x86-64 Linux host run `bash build.sh ipk`. To build and deploy to the SSH alias ax6000 run `bash update-router.sh`. Alternatively transfer an IPK from Actions and install with opkg, then run `/usr/share/speedtest-ng-plus/setup-forkop` once as root if Forkop is installed, restart rpcd and sign in again.

Forkop integration requires the enabled connection section `main` in Forkop 2.0.0. It adds two loopback-only Mixed inbounds at 27890 (direct) and 27891 (main). Existing working routes are reused without restart. Initial setup can restart Forkop once; rollback on failure. Tests never change routing. The direct path uses sing-box direct outbound. No WAN ports, DHCP or global routing exclusions are changed. If the proxy is unavailable the test fails closed. On other installations manual local SOCKS5 settings remain available.

Cloudflare and LibreSpeed HTTPS engines; automatic endpoint selection checks reachability. Different routes can reach different anycast locations even on the same hostname. HTTP latency and failed HTTP probes are not ICMP ping or packet loss. No Ookla in NG+ yet. Host tests: `g++ -std=c++17 -Os -Wall -Wextra -Werror src/main.cpp -lcurl -ljson-c -o /tmp/speedtest-ng-plus && python3 tests/integration.py /tmp/speedtest-ng-plus`.

Original project: https://github.com/vad-b/luci-app-speedtest-ng. See LICENSE.
