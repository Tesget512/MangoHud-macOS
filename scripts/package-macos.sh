#!/bin/bash
set -euo pipefail

repo_root="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"
build_dir="${MANGOHUD_BUILD_DIR:-${repo_root}/build-macos}"
package_dir="${MANGOHUD_PACKAGE_DIR:-${repo_root}/dist/MangoHud-macos-layer}"
binary="${build_dir}/src/libMangoHud.dylib"
manifest="${build_dir}/src/MangoHud.x86_64.json"

if [[ ! -f "$binary" || ! -f "$manifest" ]]; then
    echo "Build output missing; run scripts/build-macos.sh first" >&2
    exit 2
fi

rm -rf "$package_dir"
mkdir -p "$package_dir/explicit_layer.d"
cp "$binary" "$package_dir/explicit_layer.d/libMangoHud.dylib"
cp "$manifest" "$package_dir/explicit_layer.d/MangoHud.x86_64.json"

MANIFEST="$package_dir/explicit_layer.d/MangoHud.x86_64.json" \
    /usr/bin/python3 -c '
import json, os
path = os.environ["MANIFEST"]
data = json.load(open(path, encoding="utf-8"))
data["layer"]["library_path"] = "./libMangoHud.dylib"
with open(path, "w", encoding="utf-8") as manifest:
    json.dump(data, manifest, indent=4)
    manifest.write("\n")
'

log_file="${package_dir}/otool-L.txt"
otool -L "$package_dir/explicit_layer.d/libMangoHud.dylib" | tee "$log_file"
if grep -Eiq 'Metal\.framework|MoltenVK|D3DMetal|/usr/local/|/opt/homebrew/' "$log_file"; then
    echo "RELEASE_HYGIENE=FAIL" >&2
    exit 1
fi

MANIFEST="$package_dir/explicit_layer.d/MangoHud.x86_64.json" \
LIBRARY="$package_dir/explicit_layer.d/libMangoHud.dylib" \
    /usr/bin/python3 -c '
import ctypes, json, os
manifest = json.load(open(os.environ["MANIFEST"], encoding="utf-8"))
assert manifest["layer"]["library_path"] == "./libMangoHud.dylib"
ctypes.CDLL(os.environ["LIBRARY"], mode=os.RTLD_NOW)
'

echo "ZERO_METAL_LINKAGE=PASS"
echo "RELEASE_HYGIENE=PASS"
echo "RTLD_NOW=PASS"
echo "PACKAGE_DIR=${package_dir}"
