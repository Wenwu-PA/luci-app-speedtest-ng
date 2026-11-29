#!/usr/bin/env bash
set -euo pipefail
cd -- "$(dirname -- "$0")"
export JOBS=8
bash build.sh ipk
mapfile -t files < <(find dist -maxdepth 1 -type f -name 'luci-app-speedtest-ng-plus*0.1.13*.ipk')
[[ ${#files[@]} == 1 ]] || { echo "Expected exactly one v0.1.13 IPK" >&2; exit 1; }
ssh ax6000 'set -eu
umask 077
d=$(mktemp -d /tmp/ngplus-update.XXXXXX)
trap '\''rm -rf "$d"'\'' EXIT
cat > "$d/ngplus.ipk"
if [ -d /var/run/speedtest-ng-plus ]; then
 (flock -n 9) 9>/var/run/speedtest-ng-plus/lock || { echo "Stop the running speed test before updating" >&2; exit 1; }
fi
opkg install "$d/ngplus.ipk"
/usr/bin/speedtest-ng-plus --selftest
if [ -f /etc/config/forkop ]; then /usr/share/speedtest-ng-plus/setup-forkop; fi
rm -f /tmp/luci-indexcache*
rm -f /var/run/speedtest-ng-plus/status.json /var/run/speedtest-ng-plus/cancel
/etc/init.d/rpcd restart
printf "Speedtest by Wenwu 0.1.13 ready\n"
' < "${files[0]}"
