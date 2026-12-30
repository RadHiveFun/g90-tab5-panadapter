# Source from a G90 project root in Bash or Zsh. An existing IDF setup wins.
if [ ! -f main/CMakeLists.txt ] || [ ! -f tools/dependencies.cmake ]; then
    echo "Run source tools/env.sh from the Tab5 G90 project root." >&2
    return 1
fi
if [ -z "${IDF_PATH:-}" ] && [ -f ../../../toolchains/esp-idf-v5.5.5/export.sh ]; then
    export IDF_PATH="$(cd ../../../toolchains/esp-idf-v5.5.5 && pwd)"
    export IDF_TOOLS_PATH="${IDF_TOOLS_PATH:-$(cd ../../../toolchains/.espressif-v5.5.5 && pwd)}"
    export IDF_PYTHON_ENV_PATH="${IDF_PYTHON_ENV_PATH:-$IDF_TOOLS_PATH/python_env/idf5.5_py3.14_env}"
fi
if [ ! -f "${IDF_PATH:-}/export.sh" ]; then
    echo "Set IDF_PATH to the ESP-IDF v5.5.5 installation first." >&2
    return 1
fi
export IDF_TARGET=esp32p4 PYTHONDONTWRITEBYTECODE=1 IDF_COMPONENT_CHECK_NEW_VERSION=0
export TMPDIR="$PWD/build-g90/tmp"
mkdir -p "$TMPDIR" || return 1
if [ -z "${TAB5_ARCHIVES:-}" ] && [ -d ../../Tab5/public/build-v2.3.1/_deps ]; then
    export TAB5_ARCHIVES="$(cd ../../Tab5/public/build-v2.3.1/_deps && pwd)"
fi
. "$IDF_PATH/export.sh"
