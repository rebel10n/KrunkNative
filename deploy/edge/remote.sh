#!/usr/bin/env bash
# Runs ON edge (172.16.5.10), piped over ssh by .github/workflows/deploy-kru.yml:
#   ssh root@edge bash -s -- <command> [args] < deploy/edge/remote.sh
# Every command that changes what is live checks that the result answers, and puts the previous
# version back when it does not. Touches only the KrunkNative pages release tree, kn_brain and
# libhw_krunknative.so: never /etc/holywisp, openresty or net-bridge.
set -euo pipefail

PAGES=/opt/krunknative-pages
BRAIN_BIN=/opt/krunknative-brain/bin
HW_SO=/usr/lib/holywisp/apps/libhw_krunknative.so
KEEP_RELEASES=3

log() { echo "[edge] $*"; }

# 200 from a loopback vhost through holyWisp (TLS terminated there, so -k and --resolve).
http_code() {
    curl -sk --max-time 8 -o /dev/null -w '%{http_code}' --resolve "$1:443:127.0.0.1" "https://$1$2" || true
}

# matchmaker answers ok:true with at least one listed server
matchmaker_ok() {
    curl -sk --max-time 8 --resolve matchmaker.krunk.io:443:127.0.0.1 https://matchmaker.krunk.io/servers |
        python3 -c 'import sys,json; d=json.load(sys.stdin); sys.exit(0 if d.get("ok") and len(d.get("servers", [])) >= 1 else 1)' 2>/dev/null
}

pages_rollback() {
    local prev
    prev=$(cat "$PAGES/.previous" 2>/dev/null || true)
    if [ -n "$prev" ] && [ -d "$prev" ]; then
        ln -sfn "$prev" "$PAGES/current"
        log "pages rolled back to $prev"
    else
        log "pages: no previous release to roll back to"
    fi
}

# pages-activate <rev>: gzip_static copies, require kn-config.json, switch the symlink, remember the old one
pages_activate() {
    local rev=$1 dir="$PAGES/releases/$1" cur
    [ -s "$dir/kn-config.json" ] || { log "release $rev has no kn-config.json"; exit 1; }
    find "$dir" -type f -size +1k \( -name '*.wasm' -o -name '*.data' -o -name '*.js' -o -name '*.css' -o -name '*.html' \
        -o -name '*.json' -o -name '*.svg' -o -name '*.txt' -o -name '*.webmanifest' \) -exec gzip -k -9 -n -f {} +
    cur=$(readlink -f "$PAGES/current" || true)
    # re-publishing the live release must not make it its own rollback target
    if [ -n "$cur" ] && [ "$cur" != "$(readlink -f "$dir")" ]; then echo "$cur" >"$PAGES/.previous"; fi
    ln -sfn "$dir" "$PAGES/current"
    log "pages current -> $dir"
}

# pages-smoke: kn-config.json 200 and a listed server (the finder needs a poll cycle after a brain restart)
pages_smoke() {
    local ok=0
    [ "$(http_code krunk.io /kn-config.json)" = 200 ] || ok=1
    [ "$(http_code krunk.io /)" = 200 ] || ok=1
    if [ $ok = 0 ]; then
        local i
        for i in 1 2 3 4 5 6; do
            if matchmaker_ok; then ok=0; break; fi
            ok=1
            sleep 10
        done
    fi
    if [ $ok != 0 ]; then
        log "smoke failed (krunk.io/kn-config.json, krunk.io/ or matchmaker /servers)"
        pages_rollback
        exit 1
    fi
    log "smoke ok"
}

# pages-prune: keep the live release, its rollback target and the newest $KEEP_RELEASES
pages_prune() {
    local keep rel
    keep="$(readlink -f "$PAGES/current")"$'\n'"$(cat "$PAGES/.previous" 2>/dev/null || true)"
    keep+=$'\n'"$(ls -1dt "$PAGES"/releases/*/ | head -n "$KEEP_RELEASES" | sed 's:/$::' | xargs -r -n1 readlink -f)"
    for rel in "$PAGES"/releases/*/; do
        rel=$(readlink -f "${rel%/}")
        if ! grep -qxF "$rel" <<<"$keep"; then
            log "prune $rel"
            rm -rf "$rel"
        fi
    done
}

# swap_binary <path> <sha256> <restart units...>: verify the staged <path>.new, keep <path>.prev, restart, health-check
swap_binary() {
    local path=$1 sha=$2 got
    shift 2
    got=$(sha256sum "$path.new" | awk '{print $1}')
    [ "$got" = "$sha" ] || { log "$path.new sha mismatch ($got != $sha)"; rm -f "$path.new"; exit 1; }
    chmod 755 "$path.new"
    [ -e "$path" ] && cp -a "$path" "$path.prev"
    mv -f "$path.new" "$path"
    systemctl restart "$@"
}

revert_binary() {
    local path=$1
    shift
    if [ -e "$path.prev" ]; then
        mv -f "$path.prev" "$path"
        systemctl restart "$@"
        log "$path reverted to the previous build"
    fi
}

wait_active() {
    local unit i all
    for i in 1 2 3 4 5 6 7 8; do
        all=1
        for unit in "$@"; do systemctl is-active --quiet "$unit" || all=0; done
        [ $all = 1 ] && return 0
        sleep 2
    done
    return 1
}

# so-swap <sha256>: libhw_krunknative.so; restart holyWisp only after the sha check, revert on a bad health answer
so_swap() {
    swap_binary "$HW_SO" "$1" abulxt-edge-wisp.service
    sleep 3
    if wait_active abulxt-edge-wisp.service && [ "$(http_code krunk.io /_kn/health)" = 200 ]; then
        log "libhw_krunknative.so live ($1)"
    else
        log "libhw_krunknative.so unhealthy"
        revert_binary "$HW_SO" abulxt-edge-wisp.service
        exit 1
    fi
}

# brain-swap <sha256> [migrate-sha256]: kn_brain (+ kn_migrate); coord and finder, revert when they do not answer
brain_swap() {
    local sha=$1 msha=${2:-}
    if [ -n "$msha" ] && [ -e "$BRAIN_BIN/kn_migrate.new" ]; then
        [ "$(sha256sum "$BRAIN_BIN/kn_migrate.new" | awk '{print $1}')" = "$msha" ] || { log "kn_migrate sha mismatch"; exit 1; }
        chmod 755 "$BRAIN_BIN/kn_migrate.new"
        [ -e "$BRAIN_BIN/kn_migrate" ] && cp -a "$BRAIN_BIN/kn_migrate" "$BRAIN_BIN/kn_migrate.prev"
        mv -f "$BRAIN_BIN/kn_migrate.new" "$BRAIN_BIN/kn_migrate"
    fi
    swap_binary "$BRAIN_BIN/kn_brain" "$sha" kn-brain-coord.service kn-brain-finder.service
    local i ok=1
    for i in 1 2 3 4 5 6 7 8 9 10; do
        if curl -s --max-time 4 -o /dev/null -f http://127.0.0.1:8083/mm/status &&
           curl -s --max-time 4 -o /dev/null -f http://127.0.0.1:8082/servers; then ok=0; break; fi
        sleep 3
    done
    if [ $ok != 0 ]; then
        log "kn_brain unhealthy"
        revert_binary "$BRAIN_BIN/kn_brain" kn-brain-coord.service kn-brain-finder.service
        [ -e "$BRAIN_BIN/kn_migrate.prev" ] && mv -f "$BRAIN_BIN/kn_migrate.prev" "$BRAIN_BIN/kn_migrate"
        exit 1
    fi
    log "kn_brain live ($sha)"
}

cmd=${1:-}
shift || true
case "$cmd" in
    pages-activate) pages_activate "$@" ;;
    pages-smoke) pages_smoke ;;
    pages-prune) pages_prune ;;
    pages-rollback) pages_rollback ;;
    so-swap) so_swap "$@" ;;
    brain-swap) brain_swap "$@" ;;
    *) echo "usage: remote.sh pages-activate REV | pages-smoke | pages-prune | pages-rollback | so-swap SHA | brain-swap SHA [MSHA]" >&2; exit 2 ;;
esac
