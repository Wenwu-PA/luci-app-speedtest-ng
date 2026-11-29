#!/usr/bin/env bash
# SPDX-License-Identifier: GPL-3.0-only
# Build off-router on a Linux x86_64 host, or via the included GitHub workflow.
set -euo pipefail
case "${1:-ipk}" in
  ipk) version=24.10.4; gcc=13.3.0; format=ipk; sha=b9762b8e1c8e114b0e6a252b98e94e6e4a1d2496beb9f6044c26227a8d78dee0;;
  apk) version=25.12.6; gcc=14.3.0; format=apk; sha=1c04ac47bdfc361d6aab299eb520d570e368013dedcb8d29cf39dc7168ae642e;;
  *) echo 'Usage: build.sh ipk|apk'; exit 2;;
esac
[[ $(id -u) != 0 && $(uname -m) == x86_64 ]] || { echo 'Use an unprivileged x86_64 Linux user'; exit 1; }
source_dir=$(cd -- "$(dirname -- "$0")" && pwd)
out=${OUTPUT_DIR:-$source_dir/dist}; mkdir -p "$out"; out=$(realpath "$out")
work=$(mktemp -d "${TMPDIR:-/tmp}/stng-sdk.XXXXXX"); trap 'rm -rf -- "$work"' EXIT
cache=${XDG_CACHE_HOME:-$HOME/.cache}/speedtest-ng-plus; mkdir -p "$cache"
name=openwrt-sdk-$version-mediatek-filogic_gcc-${gcc}_musl.Linux-x86_64.tar.zst
archive=$cache/$name
url=https://downloads.openwrt.org/releases/$version/targets/mediatek/filogic/$name
if [[ ! -f $archive ]] || ! printf '%s  %s\n' "$sha" "$archive" | sha256sum -c --status; then
  curl --http1.1 -fsSL --show-error --retry 4 --retry-all-errors --retry-delay 2 --connect-timeout 20 --max-time 600 "$url" -o "$work/sdk.tar.zst"
  printf '%s  %s\n' "$sha" "$work/sdk.tar.zst" | sha256sum -c
  mv "$work/sdk.tar.zst" "$archive"
fi
mkdir -p "$work/sdk"; tar --zstd -xf "$archive" -C "$work/sdk" --strip-components=1
cd "$work/sdk"
./scripts/feeds update -a
./scripts/feeds install libcurl libjson-c flock luci-base ca-bundle ucode
mkdir -p package/luci-app-speedtest-ng-plus
cp -a "$source_dir"/{Makefile,src,root,htdocs} package/luci-app-speedtest-ng-plus/
cat > .config <<'CONFIG'
CONFIG_ALL_NONSHARED=n
CONFIG_ALL_KMODS=n
CONFIG_ALL=n
CONFIG_AUTOREMOVE=n
CONFIG_SIGNED_PACKAGES=n
CONFIG_PACKAGE_luci-app-speedtest-ng-plus=m
CONFIG
make defconfig
make -j"${JOBS:-4}" package/luci-app-speedtest-ng-plus/compile V=s
mapfile -t files < <(find bin/packages -type f -name "luci-app-speedtest-ng-plus*.$format")
[[ ${#files[@]} = 1 ]] || { echo "Expected one package, found ${#files[@]}"; exit 1; }
cp "${files[0]}" "$out/"
(cd "$out" && sha256sum "$(basename "${files[0]}")" > "SHA256SUMS-$format")
echo "Package: $out/$(basename "${files[0]}")"
