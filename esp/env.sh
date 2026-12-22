#!/usr/bin/env bash
# Helper to activate ESP-IDF with the installed Python environment.
# Picks the newest idf6.0 python env under ~/.espressif (the exact Python
# minor version depends on what was on the machine when install.sh ran).
_idf_env=$(ls -d "$HOME/.espressif/python_env"/idf6.0_py3*_env 2>/dev/null | sort -V | tail -1)
if [ -n "$_idf_env" ]; then
    export IDF_PYTHON_ENV_PATH="$_idf_env"
fi
unset _idf_env
# Make export.sh work under POSIX sh (Debian dash runs Make recipes with
# /bin/sh): export.sh locates ESP-IDF via bash's BASH_SOURCE, or via an
# explicit IDF_PATH + IDF_PATH_FORCE when sourced from another shell.
export IDF_PATH="${IDF_PATH:-$HOME/esp-idf}"
if [ -z "${BASH_SOURCE-}" ]; then
    export IDF_PATH_FORCE=1
fi
# shellcheck disable=SC1091
. "$IDF_PATH/export.sh"
