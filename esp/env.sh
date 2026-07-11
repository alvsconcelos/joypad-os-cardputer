#!/usr/bin/env bash
# Helper to activate ESP-IDF with the installed Python environment.
# Picks the newest idf6.0 python env under ~/.espressif (the exact Python
# minor version depends on what was on the machine when install.sh ran).
_idf_env=$(ls -d "$HOME/.espressif/python_env"/idf6.0_py3*_env 2>/dev/null | sort -V | tail -1)
if [ -n "$_idf_env" ]; then
    export IDF_PYTHON_ENV_PATH="$_idf_env"
fi
unset _idf_env
source "$HOME/esp-idf/export.sh"
