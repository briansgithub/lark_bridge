#!/bin/bash
# Native (no Docker) firmware build for WSL, mirroring build_firmware.py's container steps.
# usage: build_native_wsl.sh <s31|output> [release|test]
# Needs ESP-IDF checkouts at ~/esp/idf-<tag> installed for the target chip
# (see lark_bridge-evidence/20261203-sniff-crash/tools/setup_idf_wsl.sh).
set -euo pipefail
target="${1:?usage: build_native_wsl.sh <s31|output> [release|test]}"
image="${2:-release}"
firmware="$(cd "$(dirname "$0")/.." && pwd)"
repo="$(cd "$firmware/.." && pwd)"
# A git worktree created on Windows stores "gitdir: C:/..." in .git; translate it for WSL git.
if [ -f "$repo/.git" ] && grep -q '^gitdir: [A-Za-z]:' "$repo/.git"; then
    repo_git_dir="$(wslpath -u "$(sed 's/^gitdir: //' "$repo/.git" | tr -d '\r')")"
fi
repo_git() {
    if [ -n "${repo_git_dir:-}" ]; then
        GIT_DIR="$repo_git_dir" GIT_WORK_TREE="$repo" git "$@"
    else
        git -C "$repo" "$@"
    fi
}
read -r tag commit chip preview < <(python3 - "$firmware/toolchain.lock.json" "$target" <<'PY'
import json, sys
c = json.load(open(sys.argv[1]))[sys.argv[2]]
print(c["esp_idf_tag"], c["esp_idf_commit"], c["target"], int(bool(c.get("preview_target"))))
PY
)
export IDF_PATH="$HOME/esp/idf-$tag"
export IDF_TOOLS_PATH="${IDF_TOOLS_PATH:-$HOME/.espressif}"
if [ "$(git -C "$IDF_PATH" rev-parse HEAD)" != "$commit" ]; then
    echo "IDF at $IDF_PATH is not the pinned commit $commit" >&2
    exit 1
fi
# shellcheck disable=SC1091
. "$IDF_PATH/export.sh" >/dev/null

# Windows-side git can pass these in (WSL git may not read newer repo extensions).
if [ -n "${LB_SOURCE_COMMIT:-}" ]; then
    source_commit="$LB_SOURCE_COMMIT"
    dirty="${LB_SOURCE_DIRTY:-1}"
else
    source_commit="$(repo_git rev-parse HEAD)"
    dirty=0
    [ -n "$(repo_git status --porcelain=v1 --untracked-files=all)" ] && dirty=1
fi
version="${source_commit:0:12}"
[ "$dirty" = 1 ] && version+="-dirty"
defaults="sdkconfig.defaults"
if [ "$image" = test ]; then version+="-test"; defaults+=";sdkconfig.test"; fi
# Optional extra defaults file(s) for experiments, e.g. LB_EXTRA_DEFAULTS=sdkconfig.sniff-on
if [ -n "${LB_EXTRA_DEFAULTS:-}" ]; then defaults+=";$LB_EXTRA_DEFAULTS"; version+="-exp"; fi
export IDF_TARGET="$chip" PROJECT_VER="$version" LARKBRIDGE_SOURCE_COMMIT="$source_commit" \
       LARKBRIDGE_SOURCE_DIRTY="$dirty" LARKBRIDGE_IMAGE_KIND="$image"

cd "$firmware/$target"
preview_flag=()
if [ "$preview" = 1 ]; then preview_flag=(--preview); fi
idf.py -D PROJECT_VER="$PROJECT_VER" -D SDKCONFIG_DEFAULTS="$defaults" "${preview_flag[@]}" set-target "$chip"
idf.py build
idf.py size
python "$firmware/tools/build_manifest.py" "$target"
