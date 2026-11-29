#!/usr/bin/env bash
set -euo pipefail
source "$(cd -- "$(dirname -- "$0")/.." && pwd)/sdk-feeds.sh"
work=$(mktemp -d)
trap 'rm -rf -- "$work"' EXIT
cd "$work"
cat > feeds.conf.default <<'CONFIG'
src-git --root=package base https://git.openwrt.org/openwrt/openwrt.git^123456
src-git packages https://git.openwrt.org/feed/packages.git^abcdef
src-git luci https://git.openwrt.org/project/luci.git;openwrt-25.12
src-git routing https://git.openwrt.org/feed/routing.git
CONFIG
[[ $(feed_rows "" feeds.conf.default | wc -l) -eq 3 ]]
[[ $(feed_spec base feeds.conf.default) == 'https://git.openwrt.org/openwrt/openwrt.git^123456' ]]
[[ $(feed_spec packages feeds.conf.default) == 'https://git.openwrt.org/feed/packages.git^abcdef' ]]
# Both SDK URL conventions must produce two genuinely distinct sources.
feed_rows "" feeds.conf.default > selected
feed_mirrors selected original github
[[ $(feed_spec packages original) == 'https://git.openwrt.org/feed/packages.git^abcdef' ]]
[[ $(feed_spec packages github) == 'https://github.com/openwrt/packages.git^abcdef' ]]
feed_mirrors github original2 github2
cmp original original2
cmp github github2
grep -q '^src-git --root=package base ' github2
[[ $(feed_spec luci original2) == 'https://git.openwrt.org/project/luci.git;openwrt-25.12' ]]
mkdir -p feeds/base_root/package feeds/packages
for repo in feeds/base_root feeds/packages; do
  git init -q "$repo"
  git -C "$repo" -c user.name=Test -c user.email=test@example.invalid commit -q --allow-empty -m fixture
done
ln -s base_root/package feeds/base
printf 'index\n' > feeds/base.index
printf 'index\n' > feeds/packages.index
[[ $(feed_checkout base) == "$(pwd -P)/feeds/base_root" ]]
[[ $(feed_checkout packages) == "$(pwd -P)/feeds/packages" ]]
# Legacy base feed (24.10) is a plain checkout.
rm feeds/base
mv feeds/base_root feeds/base
[[ $(feed_checkout base) == "$(pwd -P)/feeds/base" ]]
rm feeds/base.index
! feed_checkout base
echo 'PASS: both SDK feed layouts and missing index rejection'
