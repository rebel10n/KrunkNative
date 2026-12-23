#!/bin/sh
set -eu

BASE="${KRUNKER_BASE:-https://krunk.io}"
DL="${KRUNKER_DL:-https://rust.krunk.io/download/files}"

say() { printf '%s\n' "$*"; }
die() { printf 'error: %s\n' "$*" >&2; exit 1; }

command -v curl >/dev/null || die "curl is required"

case "$(uname -s)" in
  Darwin) os=macos ;;
  Linux) os=linux ;;
  *) die "unsupported OS $(uname -s); download Krunker from $DL/" ;;
esac
case "$(uname -m)" in
  arm64 | aarch64) arch=arm64 ;;
  x86_64 | amd64) arch=x64 ;;
  *) die "unsupported CPU $(uname -m); download Krunker from $DL/" ;;
esac
if [ "$os" = macos ] && [ "$arch" = x64 ] && [ "$(sysctl -in sysctl.proc_translated 2>/dev/null || true)" = 1 ]; then
  arch=arm64
fi

manifest="$(curl -fsSL "$DL/manifest.json")" || die "could not fetch $DL/manifest.json"
entry="$(printf '%s' "$manifest" | tr -d '\n' | tr '{}' '\n\n' | grep "\"launcher-$os-$arch[.\"]\|-launcher-$os-$arch[.\"]" | head -n 1)"
[ -n "$entry" ] || die "no launcher published for $os-$arch"
file="$(printf '%s' "$entry" | sed -n 's/.*"file": *"\([^"]*\)".*/\1/p')"
sum="$(printf '%s' "$entry" | sed -n 's/.*"sha256": *"\([^"]*\)".*/\1/p')"
[ -n "$file" ] || die "malformed manifest"

tmp="$(mktemp -d "${TMPDIR:-/tmp}/krunker-install.XXXXXX")"
trap 'rm -rf "$tmp"' EXIT INT TERM

say "Downloading $file"
curl -fL --progress-bar "$DL/$file" -o "$tmp/$file"

if [ -n "$sum" ]; then
  if command -v sha256sum >/dev/null; then
    got="$(sha256sum "$tmp/$file" | cut -d' ' -f1)"
  else
    got="$(shasum -a 256 "$tmp/$file" | cut -d' ' -f1)"
  fi
  [ "$got" = "$sum" ] || die "checksum mismatch for $file"
fi

if [ "$os" = macos ]; then
  dest="${KRUNKER_APP_DIR:-$HOME/Applications}"
  mkdir -p "$dest"
  ditto -x -k "$tmp/$file" "$tmp/app"
  app="$(cd "$tmp/app" && ls -d *.app | head -n 1)"
  [ -n "$app" ] || die "no app in $file"
  rm -rf "$dest/$app"
  mv "$tmp/app/$app" "$dest/$app"
  xattr -dr com.apple.quarantine "$dest/$app" 2>/dev/null || true
  say "Installed $dest/$app"
  if [ "${KRUNKER_NO_LAUNCH:-0}" != 1 ]; then
    open "$dest/$app"
  fi
else
  bin="${KRUNKER_BIN_DIR:-${XDG_BIN_HOME:-$HOME/.local/bin}}"
  mkdir -p "$bin"
  install -m 755 "$tmp/$file" "$bin/krunker"
  "$bin/krunker" --desktop-entry || say "Could not add Krunker to the applications menu."
  say "Installed $bin/krunker"
  case ":$PATH:" in
    *":$bin:"*) ;;
    *) say "Add $bin to your PATH to run 'krunker' from a terminal." ;;
  esac
  if [ "${KRUNKER_NO_LAUNCH:-0}" != 1 ]; then
    nohup "$bin/krunker" >/dev/null 2>&1 &
  fi
fi
say "Krunker downloads the game on first launch and keeps it up to date."
