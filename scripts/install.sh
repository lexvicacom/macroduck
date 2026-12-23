#!/bin/sh
set -eu

REPO="${MACRODUCK_REPO:-lexvicacom/macroduck}"
VERSION="${MACRODUCK_VERSION:-latest}"
INSTALL_DIR="${MACRODUCK_INSTALL_DIR:-$HOME/.local/bin}"

os_raw="$(uname -s)"
arch_raw="$(uname -m)"

case "$os_raw" in
  Linux)  plat_os="linux" ;;
  Darwin) plat_os="osx" ;;
  *)
    echo "error: unsupported OS '$os_raw' (use scripts/install.ps1 on Windows)" >&2
    exit 1
    ;;
esac

case "$arch_raw" in
  x86_64|amd64)   plat_arch="amd64" ;;
  arm64|aarch64)  plat_arch="arm64" ;;
  *)
    echo "error: unsupported architecture '$arch_raw'" >&2
    exit 1
    ;;
esac

if [ "$plat_os" = "osx" ] && [ "$plat_arch" = "amd64" ]; then
  echo "error: prebuilt macOS binaries are only published for Apple Silicon (osx-arm64); build from source on Intel Macs." >&2
  exit 1
fi

asset="macroduck-${plat_os}-${plat_arch}"
if [ "$VERSION" = "latest" ]; then
  tag_url="https://github.com/${REPO}/releases/tag/"
  release_url="$(curl -fsSL -H 'Cache-Control: no-cache' -o /dev/null -w '%{url_effective}' \
    "https://github.com/${REPO}/releases/latest")"
  case "$release_url" in
    "$tag_url"?*) VERSION="${release_url#"$tag_url"}" ;;
    *)
      echo "error: could not resolve the latest release tag for ${REPO}" >&2
      exit 1
      ;;
  esac
fi
base_url="https://github.com/${REPO}/releases/download/${VERSION}"

tmp_dir="$(mktemp -d)"
trap 'rm -rf "$tmp_dir"' EXIT

cat <<'BANNER'
       __
   ___( o)>   MacroDuck
   \ <_. )    Quackaging your macros.
    `---'

BANNER

echo "Downloading ${asset} (${VERSION}) from ${REPO}..."
curl -fsSL "${base_url}/${asset}" -o "${tmp_dir}/${asset}"

if curl -fsSL "${base_url}/SHA256SUMS.txt" -o "${tmp_dir}/SHA256SUMS.txt" 2>/dev/null; then
  expected="$(awk -v name="$asset" '$2 == name || $2 == "*" name { print $1; exit }' "${tmp_dir}/SHA256SUMS.txt")"
  if [ -n "$expected" ]; then
    actual=""
    if command -v sha256sum >/dev/null 2>&1; then
      actual="$(sha256sum "${tmp_dir}/${asset}" | awk '{ print $1 }')"
    elif command -v shasum >/dev/null 2>&1; then
      actual="$(shasum -a 256 "${tmp_dir}/${asset}" | awk '{ print $1 }')"
    fi
    if [ -n "$actual" ] && [ "$actual" != "$expected" ]; then
      echo "error: SHA-256 mismatch for ${asset}" >&2
      echo "  expected: ${expected}" >&2
      echo "  actual:   ${actual}" >&2
      exit 1
    fi
    if [ -n "$actual" ]; then
      echo "Verified SHA-256 checksum."
    fi
  fi
fi

mkdir -p "$INSTALL_DIR"
chmod 755 "${tmp_dir}/${asset}"
mv "${tmp_dir}/${asset}" "${INSTALL_DIR}/macroduck"

echo "Installed macroduck to ${INSTALL_DIR}/macroduck"

case ":${PATH}:" in
  *":${INSTALL_DIR}:"*) ;;
  *)
    echo ""
    echo "Note: ${INSTALL_DIR} is not in your PATH. Add it with:"
    echo "  export PATH=\"${INSTALL_DIR}:\$PATH\""
    ;;
esac
