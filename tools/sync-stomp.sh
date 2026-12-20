#!/usr/bin/env bash
# Sync the minimal zero-SW @sysce/stomp runtime (DirectLoader + VDOM Worker +
# Transport Worker + HolyWisp TLS) into ui/vendor/rt/ under neutral names.
#
# Source precedence:
#   1. $STOMP_DIST (explicit override)
#   2. node_modules/@sysce/stomp/dist
#   3. ../powermouse/dist
set -euo pipefail

cd "$(dirname "$0")/.."

SRC="${STOMP_DIST:-}"
if [ -z "$SRC" ]; then
    if [ -d "node_modules/@sysce/stomp/dist" ]; then
        SRC="node_modules/@sysce/stomp/dist"
    elif [ -d "../powermouse/dist" ]; then
        SRC="../powermouse/dist"
    else
        echo "sync-stomp.sh: cannot find @sysce/stomp dist directory" >&2
        exit 1
    fi
fi

OUT="ui/vendor/rt"
rm -rf "$OUT"
mkdir -p "$OUT"

copy_file() {
    local from="$1"
    local to="$2"
    if [ ! -f "$SRC/$from" ]; then
        echo "sync-stomp.sh: missing $SRC/$from" >&2
        exit 1
    fi
    case "$to" in
        *.js|*.mjs)
            grep -v '^[[:space:]]*//# sourceMappingURL=' "$SRC/$from" > "$OUT/$to"
            ;;
        *)
            cp "$SRC/$from" "$OUT/$to"
            ;;
    esac
}

copy_file "controller.mjs"         "api.mjs"
copy_file "direct.mjs"             "dr.mjs"
copy_file "holywisp.mjs"           "hw.mjs"
copy_file "transportWorker.js"     "tw.js"
copy_file "vdomWorker.js"          "vd.js"
copy_file "core.wasm"              "rx.wasm"
copy_file "holywisp_tls.wasm"      "ht.wasm"
copy_file "holywisp_tls.simd.wasm" "hts.wasm"
copy_file "lowerer.wasm"           "lowerer.wasm"
copy_file "scopedCss.wasm"         "scopedCss.wasm"
copy_file "vdomCore.wasm"          "vdomCore.wasm"
copy_file "js2wasm.wasm"           "js2wasm.wasm"
copy_file "brotliDec.wasm"         "brotliDec.wasm"

echo "synced 13 files from $SRC -> $OUT"
ls -lh "$OUT"
