#!/usr/bin/env bash
set -euo pipefail
cd -- "$(dirname -- "$0")"
downgrade=${1:-}
[[ -z "$downgrade" || "$downgrade" == --force-downgrade ]] || { echo "Usage: update-router.sh [--force-downgrade]" >&2; exit 2; }
version=$(sed -n 's/^PKG_VERSION:=//p' Makefile)
release=$(sed -n 's/^PKG_RELEASE:=//p' Makefile)
[[ "$version" =~ ^[0-9]+\.[0-9]+\.[0-9]+$ && "$release" =~ ^[0-9]+$ ]] || { echo "Invalid package version" >&2; exit 1; }
expected="$version-r$release"
export JOBS=${JOBS:-8}
# A clean temporary output avoids accidentally installing stale artifacts.
out=$(mktemp -d)
trap 'rm -rf -- "$out"' EXIT
OUTPUT_DIR="$out" bash build.sh ipk
mapfile -t files < <(find "$out" -maxdepth 1 -type f -name 'luci-app-speedtest-ng-plus*.ipk')
[[ ${#files[@]} == 1 ]] || { echo "Expected exactly one IPK" >&2; exit 1; }
mkdir -p dist
cp "${files[0]}" "$out/SHA256SUMS-ipk" dist/
ssh ax6000 "set -eu
umask 077
d=\$(mktemp -d /tmp/ngplus-update.XXXXXX)
trap 'rm -rf \"\$d\"' EXIT
cat > \"\$d/ngplus.ipk\"
if [ -d /var/run/speedtest-ng-plus ]; then
 (flock -n 9) 9>/var/run/speedtest-ng-plus/lock || { echo 'Stop the running speed test before updating' >&2; exit 1; }
fi
opkg install $downgrade \"\$d/ngplus.ipk\"
installed=\$(opkg list-installed luci-app-speedtest-ng-plus | awk '\$1 == \"luci-app-speedtest-ng-plus\" {print \$3}')
[ \"\$installed\" = '$expected' ] || { printf 'Install mismatch: expected %s, installed %s\\n' '$expected' \"\$installed\" >&2; exit 1; }
/usr/bin/speedtest-ng-plus --selftest
if [ -f /etc/config/forkop ]; then /usr/share/speedtest-ng-plus/setup-forkop; fi
rm -f /tmp/luci-indexcache*
rm -f /var/run/speedtest-ng-plus/status.json /var/run/speedtest-ng-plus/cancel
/etc/init.d/rpcd restart
printf 'Speedtest by Wenwu %s ready\\n' \"\$installed\"
" < "${files[0]}"
