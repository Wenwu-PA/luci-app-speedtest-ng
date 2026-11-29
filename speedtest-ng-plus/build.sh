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
work=$(mktemp -d "${TMPDIR:-/tmp}/stng-sdk.XXXXXX")
cache=${XDG_CACHE_HOME:-$HOME/.cache}/speedtest-ng-plus; mkdir -p "$cache"
cache=$(realpath "$cache")
log="$cache/build-$format-$(date -u +%Y%m%dT%H%M%S)-$$.log"
# Capture the full build, including dependency errors before the final make message.
exec > >(tee "$log") 2>&1
trap 'rc=$?; if (( rc == 0 )); then rm -rf -- "$work"; else printf "\nBuild failed (%s). Full log: %s\nSDK retained: %s/sdk\n" "$rc" "$log" "$work" >&2; fi' EXIT
printf 'Build log: %s\n' "$log"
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
# SDK 24.10 uses a plain base definition; 25.12 uses --root=package.
# Parse the name after options; keep all SDK flags and revision suffixes.
feed_rows() {
  awk -v wanted="$1" '
    $1 ~ /^src-/ {
      i=2
      while (i<=NF && $i ~ /^--/) i++
      if (i+1<=NF && (wanted=="" ? ($i=="base" || $i=="packages" || $i=="luci") : $i==wanted)) print
    }' "$2"
}
feed_spec() {
  awk -v wanted="$1" '
    $1 ~ /^src-/ {
      i=2
      while (i<=NF && $i ~ /^--/) i++
      if ($i==wanted) { print $(i+1); exit }
    }' "$2"
}
feed_rows "" feeds.conf.default > "$work/feeds.original"
sed \
  -e 's|https://git.openwrt.org/openwrt/openwrt.git|https://github.com/openwrt/openwrt.git|' \
  -e 's|https://git.openwrt.org/feed/packages.git|https://github.com/openwrt/packages.git|' \
  -e 's|https://git.openwrt.org/project/luci.git|https://github.com/openwrt/luci.git|' \
  "$work/feeds.original" > "$work/feeds.github"
# Keep the SDK's official upstream as a fallback, not a different branch.
for feed in base packages luci; do
  spec=$(feed_spec "$feed" "$work/feeds.original")
  [[ -n "$spec" ]] || { echo "Missing SDK feed definition: $feed" >&2; exit 1; }
  ready=false
  for source in github original github original; do
    cp "$work/feeds.$source" feeds.conf
    echo "Updating $feed using $source"
    if GIT_CONFIG_COUNT=1 GIT_CONFIG_KEY_0=http.version GIT_CONFIG_VALUE_0=HTTP/1.1 ./scripts/feeds update "$feed" &&
       [[ -d feeds/$feed/.git && -s feeds/$feed.index ]] &&
       git -C "feeds/$feed" rev-parse --verify HEAD >/dev/null; then
      if [[ "$spec" != *^* ]] || [[ $(git -C "feeds/$feed" rev-parse HEAD) == "$(git -C "feeds/$feed" rev-parse --verify "${spec##*^}^{commit}" 2>/dev/null)" ]]; then
        ready=true
        break
      fi
    fi
    echo "Feed $feed incomplete ($source); trying alternate upstream" >&2
    rm -rf -- "feeds/$feed" "feeds/$feed.tmp"
    rm -f -- "feeds/$feed.index" "feeds/$feed.targetindex"
    sleep 2
  done
  [[ "$ready" == true ]] || { echo "Unable to load required feed: $feed (both upstreams tried)" >&2; exit 1; }
done
./scripts/feeds install libcurl libjson-c flock luci-base ca-bundle ucode ucode-mod-fs libnl-tiny libucode rpcd-mod-ucode
# A missing base feed can silently leave runtime dependencies unresolved.
for dep in ucode libnl-tiny; do
  [[ -f package/feeds/base/$dep/Makefile ]] || { echo "Missing required base package: $dep" >&2; exit 1; }
done
[[ -f feeds/luci/modules/luci-base/Makefile ]] || { echo "LuCI base missing" >&2; exit 1; }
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
make -j"${JOBS:-4}" package/luci-app-speedtest-ng-plus/compile V=s BUILD_LOG=1
mapfile -t files < <(find bin/packages -type f -name "luci-app-speedtest-ng-plus*.$format")
[[ ${#files[@]} = 1 ]] || { echo "Expected one package, found ${#files[@]}"; exit 1; }
cp "${files[0]}" "$out/"
(cd "$out" && sha256sum "$(basename "${files[0]}")" > "SHA256SUMS-$format")
echo "Package: $out/$(basename "${files[0]}")"
