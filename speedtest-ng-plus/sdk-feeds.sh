#!/usr/bin/env bash
# OpenWrt SDK feeds: the public package path may point into a Git checkout.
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
feed_checkout() {
  local feed=$1 root
  [[ -d "feeds/$feed" && -s "feeds/$feed.index" ]] || return 1
  root=$(git -C "feeds/$feed" rev-parse --show-toplevel 2>/dev/null) || return 1
  case "$root" in
    "$(pwd -P)/feeds/$feed"|"$(pwd -P)/feeds/${feed}_root") printf '%s\n' "$root";;
    *) return 1;;
  esac
}
