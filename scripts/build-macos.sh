#!/bin/bash
set -euo pipefail

repo_root="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"
build_dir="${MANGOHUD_BUILD_DIR:-${repo_root}/build-macos}"
venv_dir="${MANGOHUD_PYTHON_ENV:-${repo_root}/.venv-macos-build}"
python_bin="${PYTHON3:-python3}"

if [[ "$(uname -s)" != "Darwin" || "$(uname -m)" != "x86_64" ]]; then
    echo "build-macos.sh requires an Intel x86_64 macOS host" >&2
    exit 2
fi
if [[ ! -x /Library/Developer/CommandLineTools/usr/bin/clang ]]; then
    echo "Apple Command Line Tools are required at /Library/Developer/CommandLineTools" >&2
    exit 2
fi
for tool in meson ninja "$python_bin"; do
    command -v "$tool" >/dev/null || {
        echo "Required tool not found: $tool" >&2
        exit 2
    }
done

export DEVELOPER_DIR=/Library/Developer/CommandLineTools
export SDKROOT="$(xcrun --sdk macosx --show-sdk-path)"
export PATH="/Library/Developer/CommandLineTools/usr/bin:$PATH"

# Isolate pinned, pure-Python Meson generator dependencies with this build
# directory. --only-binary prevents pip from compiling MarkupSafe from source.
if [[ ! -x "${venv_dir}/bin/python" ]]; then
    mkdir -p "$(dirname "$venv_dir")"
    "$python_bin" -m venv "$venv_dir"
fi
"${venv_dir}/bin/python" -m pip install \
    --disable-pip-version-check --only-binary=:all: \
    -r "${repo_root}/scripts/requirements-macos.txt"
export PATH="${venv_dir}/bin:$PATH"

if [[ -f "${build_dir}/build.ninja" ]]; then
    meson setup --wipe "$build_dir" "$repo_root" \
        -Dbuildtype=release \
        -Dwith_x11=disabled -Dwith_wayland=disabled -Dwith_dbus=disabled \
        -Dwith_nvml=disabled -Dwith_xnvctrl=disabled \
        -Dmangoapp=false -Dmangohudctl=false -Dwith_mangohud_next=false \
        -Dwith_server=false -Dmangoplot=disabled -Dinclude_doc=false
else
    meson setup "$build_dir" "$repo_root" \
        -Dbuildtype=release \
        -Dwith_x11=disabled -Dwith_wayland=disabled -Dwith_dbus=disabled \
        -Dwith_nvml=disabled -Dwith_xnvctrl=disabled \
        -Dmangoapp=false -Dmangohudctl=false -Dwith_mangohud_next=false \
        -Dwith_server=false -Dmangoplot=disabled -Dinclude_doc=false
fi
ninja -C "$build_dir"

echo "BUILD_MACOS=PASS"
echo "BUILD_DIR=${build_dir}"
