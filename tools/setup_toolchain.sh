#!/usr/bin/env bash
# Installs the ESP-IDF + esp-matter toolchain used by this project (macOS).
# Versions pinned to Espressif's recommended pairing for esp-matter release/v1.6.1.
set -euo pipefail

ESP_ROOT="${ESP_ROOT:-$HOME/esp}"
IDF_VERSION="v6.0.2"
MATTER_BRANCH="release/v1.6.1"
PYTHON_BIN="${PYTHON_BIN:-python3.10}"

echo "==> Host prerequisites"
brew install cmake ninja dfu-util ccache

# Make install.sh pick a well-supported Python rather than the newest one on PATH.
SHIM_DIR="$(mktemp -d)"
ln -s "$(command -v "$PYTHON_BIN")" "$SHIM_DIR/python3"
ln -s "$(command -v "$PYTHON_BIN")" "$SHIM_DIR/python"
export PATH="$SHIM_DIR:$PATH"
echo "Using $(python3 --version)"

mkdir -p "$ESP_ROOT"
cd "$ESP_ROOT"

echo "==> ESP-IDF $IDF_VERSION"
if [ ! -d esp-idf ]; then
  git clone --depth 1 --branch "$IDF_VERSION" --recursive --shallow-submodules --jobs 8 \
    https://github.com/espressif/esp-idf.git
fi
(cd esp-idf && ./install.sh esp32c6)

echo "==> esp-matter $MATTER_BRANCH"
# shellcheck disable=SC1091
source "$ESP_ROOT/esp-idf/export.sh"
if [ ! -d esp-matter ]; then
  git clone --depth 1 --branch "$MATTER_BRANCH" https://github.com/espressif/esp-matter.git
  (cd esp-matter && git submodule update --init --depth 1 --jobs 8)
  (cd esp-matter/connectedhomeip/connectedhomeip && ./scripts/checkout_submodules.py --platform esp32 darwin --shallow)
fi
(cd esp-matter && ./install.sh --no-host-tool)

echo
echo "Done. In each new shell:"
echo "  source tools/esp-env.sh"
