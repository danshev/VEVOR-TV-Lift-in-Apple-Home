# Source this (don't run it) to get idf.py + esp-matter in the current shell:
#   source tools/esp-env.sh
# Pins ESP-IDF to the Python 3.10 venv that setup_toolchain.sh created, since
# export.sh otherwise picks whatever newer python3 is first on PATH.
ESP_ROOT="${ESP_ROOT:-$HOME/esp}"
export IDF_PYTHON_ENV_PATH="$HOME/.espressif/python_env/idf6.0_py3.10_env"
. "$ESP_ROOT/esp-idf/export.sh" >/dev/null
. "$ESP_ROOT/esp-matter/export.sh" >/dev/null
echo "ESP-IDF $(idf.py --version 2>/dev/null) + esp-matter ready (target your C6 with: idf.py set-target esp32c6)"
