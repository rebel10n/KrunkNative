#!/usr/bin/env python3
"""Stage dist/web for GitHub Pages, Cloudflare Pages, or owned nginx hosting (deploy/pages/README.md).

Copies the web build without assets/ (game content stays on the asset origins: see
README "Asset origins"), renames client.{js,wasm,data} to client.<hash>.* (one content
hash over the three, so a page can never pair a stale client.js with a new wasm), fills in
the loader.js <meta> knobs of every page (the apps in subdirectories too: strike/, the Krunker
Strike app, gets its root-relative values through "../") and writes 404.html (unknown paths are 404s, not
an SPA fallback). --ga-id puts Google Analytics into every page (ga.py).

--asset-origins name=URL,... with --asset-origin NAME (and --asset-fallback NAME) writes
kn-config.json, which loader.js reads before boot: the asset origin is then a run-time
setting of the published site (no client build). Without them only kn-asset-base is set.
--asset-shards deploy/asset-shards.json adds that file's origins (dl, <shard>-dev, <shard> once
live) and its "asset_split" (asset_shards.py page_split): on the default shard's URL, the page
loads the other shards' directories from their hosts (README "Asset CDN"). --asset-dl overrides
the file's download host.

--target cloudflare: _headers (immutable hashed files; Pages revalidates everything else)
  and _redirects (/assets/* -> the asset origin); Pages limits 20k files / 25 MiB each.
--target github: no _headers / _redirects (GitHub Pages ignores both and serves every file
  with max-age=600); a CNAME file (--cname; informational, a workflow deployment takes the
  custom domain from the repository's Pages settings); --keep-from URL also ships the
  client.<hash>.* files of the build that site serves now, so a page a browser still has
  cached for those 10 minutes finds its client after the deploy. Limits 1 GB, 100 MB a file.
--target nginx: no Pages-specific files; --keep-from keeps the previous public build's
  hashed client files while the owned host is staged (nginx handles its cache headers).

usage: stage.py <dist/web> <out dir> --brain URL [--asset-base URL | --asset-origins n=URL,... --asset-origin n
                [--asset-fallback n] [--asset-shards FILE] [--asset-dl URL]]
                [--bridge URL] [--rtc URL|off] [--wt URL|off] [--ga-id G-...|off]
                [--target cloudflare|github] [--cname HOST] [--keep-from URL]
"""
import argparse
import hashlib
import html
import json
import os
import re
import shutil
import subprocess
import sys
import urllib.request

import asset_shards
import ga

CLIENT_FILES = ("client.js", "client.wasm", "client.data")
KNOBS = ("kn-build", "kn-asset-base", "kn-config", "kn-brain", "kn-knet", "kn-wisp", "kn-bridge", "kn-rtc", "kn-wt")
CONFIG_FILE = "kn-config.json"
NAME_RE = re.compile(r"^[a-z][a-z0-9_-]{0,31}$")
URL_RE = re.compile(r"^https?://[^\s\"'<>]+/$")
BASE_RE = re.compile(r"<base\s[^>]*href=", re.I)
LIMITS = {"cloudflare": (20000, 25 * 1024 * 1024, None), "github": (None, 100 * 1000 * 1000, 1000 * 1000 * 1000),
          "nginx": (None, None, None)}

# Pages' default for everything else (pages, js/, css/, img/, windows/) is
# "public, max-age=0, must-revalidate" + ETag: always revalidated, never stale.
HEADERS_HEAD = "# deploy/pages/stage.py: content-hashed client files never change\n"


NOT_FOUND_PAGE = """<!doctype html>
<html lang="en"><head><meta charset="utf-8"><title>404 Not Found</title></head>
<body style="background:#000;color:#fff;font-family:sans-serif;text-align:center;margin-top:20vh">
<h1>404 Not Found</h1><p><a href="/" style="color:#2196F3">krunk.io</a></p></body></html>
"""


def set_meta(page, name, value):
    tag = '<meta name="%s" content="%s">' % (name, html.escape(value, quote=True))
    pattern = re.compile(r'<meta\s+name="%s"[^>]*>' % re.escape(name), re.I)
    if pattern.search(page):
        return pattern.sub(lambda _m: tag, page, count=1)
    anchor = re.search(r"<meta\s+charset[^>]*>", page, re.I) or re.search(r"<head[^>]*>", page, re.I)
    if not anchor:
        sys.exit("stage.py: page without <head>")
    return page[:anchor.end()] + "\n" + tag + page[anchor.end():]


def game_pages(out):
    """Every page that boots the client (loads js/loader.js): the top-level ones and the apps in
    subdirectories (strike/index.html, the Krunker Strike app: platform/web/pwa.py)."""
    found = []
    for d, dirs, files in os.walk(out):
        dirs[:] = sorted(n for n in dirs if not os.path.islink(os.path.join(d, n)))
        for name in sorted(files):
            path = os.path.join(d, name)
            if name.endswith(".html") and not os.path.islink(path):
                with open(path, encoding="utf-8") as f:
                    if "js/loader.js" in f.read():
                        found.append(path)
    return found


def page_value(page, path, out, knob, value):
    """A knob's value for this page. The client files, kn-config.json and (with no asset host) the
    game content sit at the site root: a page in a subdirectory reaches them through "../" unless
    its <base href> already points at the root (pwa.py's generated Strike page)."""
    depth = os.path.relpath(path, out).count(os.sep)
    if not depth or BASE_RE.search(page):
        return value
    up = "../" * depth
    if knob == "kn-config" and value:
        return up + value
    if knob == "kn-asset-base" and not value:
        return up
    return value


def asset_config(args):
    """(kn-asset-base URL, kn-config.json dict or None) from the asset options."""
    if not args.asset_origins:
        return args.asset_base, None
    origins = {}
    for item in args.asset_origins.split(","):
        name, sep, url = item.strip().partition("=")
        url = url.strip()
        if not url:  # name= : an origin that is not set up (yet)
            continue
        url = url if url.endswith("/") else url + "/"
        if not sep or not NAME_RE.match(name) or not URL_RE.match(url):
            sys.exit("stage.py: --asset-origins entry %r is not name=https://host/path/" % item)
        origins[name] = url
    split = None
    if args.asset_shards:
        try:
            with open(args.asset_shards) as f:
                cfg = json.load(f)
            if args.asset_dl:
                cfg["download"] = args.asset_dl if args.asset_dl.endswith("/") else args.asset_dl + "/"
            shards = asset_shards.Shards(cfg)
        except (OSError, ValueError) as e:
            sys.exit("stage.py: --asset-shards %s: %s" % (args.asset_shards, e))
        for name, url in shards.page_origins().items():
            origins.setdefault(name, url)
        split = shards.page_split()
    if args.asset_origin not in origins:
        sys.exit("stage.py: --asset-origin %r is not one of %s" % (args.asset_origin, sorted(origins)))
    fallback = args.asset_fallback or ""
    if fallback and fallback not in origins:
        sys.exit("stage.py: --asset-fallback %r is not one of %s" % (fallback, sorted(origins)))
    if fallback == args.asset_origin:
        fallback = ""
    config = {"asset_origin": args.asset_origin, "asset_fallback": fallback, "asset_origins": origins}
    if split:
        config["asset_split"] = split
    return origins[args.asset_origin], config


def fetch(url, timeout):
    # urllib's default User-Agent is refused by Cloudflare's bot filter (403)
    req = urllib.request.Request(url, headers={"User-Agent": "KrunkNative-pages-stage/1"})
    with urllib.request.urlopen(req, timeout=timeout) as r:
        return r.read()


def keep_previous(out, build, live):
    """Copy the client.<hash>.* files the live site's index.html names (another build than
    this one) into out; a missing or unreachable site is not an error."""
    try:
        page = fetch(live, 30).decode("utf-8", "replace")
        m = re.search(r'<meta\s+name="kn-build"\s+content="([0-9a-f]{16})"', page)
        if not m or m.group(1) == build:
            print("stage.py: --keep-from %s: %s" % (live, "same build" if m else "no kn-build"))
            return
        old = m.group(1)
        for name in CLIENT_FILES:
            stem, ext = name.split(".", 1)
            file = "%s.%s.%s" % (stem, old, ext)
            data = fetch(live.rstrip("/") + "/" + file, 120)
            with open(os.path.join(out, file), "wb") as f:
                f.write(data)
        print("stage.py: kept the live build %s's client files" % old)
    except (OSError, ValueError) as e:
        print("stage.py: --keep-from %s: %s (not kept)" % (live, e))


_JS_REGEX_PREV = set("([{:;,=!?&|+-*~%^<>")
_JS_REGEX_KW = frozenset(("return", "case", "throw", "in", "of", "typeof", "void", "delete", "new", "else", "do", "yield", "await"))


def minify_css(src):
    # Strip comments while preserving string literals, then collapse whitespace/newlines.
    out, i, n = [], 0, len(src)
    while i < n:
        c = src[i]
        if c in ('"', "'"):
            q = c
            out.append(c)
            i += 1
            while i < n:
                ch = src[i]
                out.append(ch)
                i += 1
                if ch == "\\" and i < n:
                    out.append(src[i])
                    i += 1
                elif ch == q:
                    break
        elif c == "/" and i + 1 < n and src[i + 1] == "*":
            end = src.find("*/", i + 2)
            i = n if end < 0 else end + 2
        else:
            out.append(c)
            i += 1
    # Minify outside string literals so quoted content and calc() spacing stay intact.
    s = "".join(out)
    res, i, n = [], 0, len(s)
    buf = []

    def flush_css(chunk):
        chunk = re.sub(r"\s+", " ", chunk)
        chunk = re.sub(r"\s*([{};,>~])\s*", r"\1", chunk)
        # Strip whitespace after ":" only so descendant pseudo-selectors like ".logs ::selection" stay intact.
        chunk = re.sub(r":\s+", ":", chunk)
        chunk = chunk.replace(";}", "}")
        return chunk

    while i < n:
        c = s[i]
        if c in ('"', "'"):
            if buf:
                res.append(flush_css("".join(buf)))
                buf.clear()
            q = c
            lit = [c]
            i += 1
            while i < n:
                ch = s[i]
                lit.append(ch)
                i += 1
                if ch == "\\" and i < n:
                    lit.append(s[i])
                    i += 1
                elif ch == q:
                    break
            res.append("".join(lit))
        else:
            buf.append(c)
            i += 1
    if buf:
        res.append(flush_css("".join(buf)))
    return "".join(res).strip()


_JS_MINIFIER = None


def _detect_js_minifier():
    global _JS_MINIFIER
    if _JS_MINIFIER is None:
        if shutil.which("esbuild"):
            _JS_MINIFIER = "esbuild"
        elif shutil.which("terser"):
            _JS_MINIFIER = "terser"
        else:
            _JS_MINIFIER = "python"
    return _JS_MINIFIER


def _strip_js_comments_py(src):
    out, i, n = [], 0, len(src)
    prev_tok = ""
    while i < n:
        c = src[i]
        if c in ('"', "'"):
            q = c
            out.append(c)
            i += 1
            while i < n:
                ch = src[i]
                out.append(ch)
                i += 1
                if ch == "\\" and i < n:
                    out.append(src[i])
                    i += 1
                elif ch == q:
                    break
            prev_tok = "str"
        elif c == "`":
            out.append(c)
            i += 1
            while i < n:
                ch = src[i]
                out.append(ch)
                i += 1
                if ch == "\\" and i < n:
                    out.append(src[i])
                    i += 1
                elif ch == "`":
                    break
            prev_tok = "str"
        elif c == "/" and i + 1 < n and src[i + 1] == "/":
            end = src.find("\n", i + 2)
            i = n if end < 0 else end
        elif c == "/" and i + 1 < n and src[i + 1] == "*":
            end = src.find("*/", i + 2)
            chunk = src[i:n if end < 0 else end + 2]
            out.append("\n" if "\n" in chunk else " ")
            i = n if end < 0 else end + 2
        elif c == "/" and (not prev_tok or prev_tok in _JS_REGEX_PREV or prev_tok in _JS_REGEX_KW):
            out.append(c)
            i += 1
            in_cls = False
            while i < n:
                ch = src[i]
                out.append(ch)
                i += 1
                if ch == "\\" and i < n:
                    out.append(src[i])
                    i += 1
                elif ch == "[":
                    in_cls = True
                elif ch == "]":
                    in_cls = False
                elif ch == "/" and not in_cls:
                    break
            prev_tok = "re"
        elif c.isalpha() or c in ("_", "$"):
            j = i + 1
            while j < n and (src[j].isalnum() or src[j] in ("_", "$")):
                j += 1
            tok = src[i:j]
            out.append(tok)
            prev_tok = tok
            i = j
        elif c.isspace():
            out.append("\n" if c == "\n" else " ")
            i += 1
        else:
            out.append(c)
            prev_tok = c
            i += 1
    lines = [ln.strip() for ln in "".join(out).splitlines() if ln.strip()]
    return "\n".join(lines)


def minify_js(src):
    tool = _detect_js_minifier()
    if tool == "esbuild":
        r = subprocess.run(["esbuild", "--loader=js", "--minify"], input=src, text=True, capture_output=True)
        if r.returncode == 0 and r.stdout:
            return r.stdout.strip()
    elif tool == "terser":
        r = subprocess.run(["terser", "--compress", "--mangle"], input=src, text=True, capture_output=True)
        if r.returncode == 0 and r.stdout:
            return r.stdout.strip()
    return _strip_js_comments_py(src)


def minify_html(src):
    placeholders = []

    def hold(val):
        key = "\x00KNPH%d\x00" % len(placeholders)
        placeholders.append((key, val))
        return key

    def repl_script(m):
        attrs, body = m.group(1), m.group(2)
        if re.search(r"\bsrc\s*=", attrs, re.I):
            return hold(m.group(0))
        if re.search(r'type\s*=\s*["\']?application/(ld\+)?json', attrs, re.I):
            try:
                body = json.dumps(json.loads(body), separators=(",", ":"))
            except Exception:
                pass
            return hold("<script" + attrs + ">" + body + "</script>")
        return hold("<script" + attrs + ">" + minify_js(body) + "</script>")

    def repl_style(m):
        return hold("<style" + m.group(1) + ">" + minify_css(m.group(2)) + "</style>")

    def repl_pre(m):
        return hold(m.group(0))

    # Strip HTML comments first so literal "<script>" inside comments (e.g. strike/index.html)
    # cannot swallow real tags or leave an unclosed "<!--" that deletes subsequent boot scripts.
    src = re.sub(r"<!--(?!\[if).*?-->", "", src, flags=re.S)
    src = re.sub(r"<script([^>]*)>(.*?)</script>", repl_script, src, flags=re.I | re.S)
    src = re.sub(r"<style([^>]*)>(.*?)</style>", repl_style, src, flags=re.I | re.S)
    src = re.sub(r"<(pre|textarea)\b[^>]*>.*?</\1>", repl_pre, src, flags=re.I | re.S)
    # Collapse inter-tag newlines/indentation while keeping intentional single-line spaces between inline tags.
    src = re.sub(r">[ \t]*[\r\n]+\s*<", "><", src)
    src = re.sub(r"[ \t\r\n]+", " ", src).strip()
    for key, val in placeholders:
        src = src.replace(key, val)
    return src


def minify_public_assets(root, include_html=True, html_only=False):
    for d, dirs, fs in os.walk(root):
        # Leave pre-minified vendored STomp ES modules/workers untouched.
        if os.path.basename(d) == "vendor" and "rt" in dirs:
            dirs.remove("rt")
        for name in fs:
            path = os.path.join(d, name)
            low = name.lower()
            if not html_only and low.endswith(".css"):
                with open(path, encoding="utf-8", errors="surrogateescape") as f:
                    src = f.read()
                out = minify_css(src)
                if out != src:
                    with open(path, "w", encoding="utf-8", errors="surrogateescape") as f:
                        f.write(out)
            elif not html_only and low.endswith(".js"):
                with open(path, encoding="utf-8", errors="surrogateescape") as f:
                    src = f.read()
                out = minify_js(src)
                if out != src:
                    with open(path, "w", encoding="utf-8", errors="surrogateescape") as f:
                        f.write(out)
            elif include_html and low.endswith(".html"):
                with open(path, encoding="utf-8", errors="surrogateescape") as f:
                    src = f.read()
                out = minify_html(src)
                if out != src:
                    with open(path, "w", encoding="utf-8", errors="surrogateescape") as f:
                        f.write(out)


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("dist")
    ap.add_argument("out")
    ap.add_argument("--asset-base", default="")
    ap.add_argument("--brain", default="")
    ap.add_argument("--knet", default="https://play.krunk.io/knet/", help='holyWisp 0-byte raw UDP /knet/ endpoint; "off" = disabled')
    ap.add_argument("--wisp", default="wss://play.krunk.io/wisp/", help='holyWisp Wisp v2 endpoint for worker-backed ads; "off" = disabled')
    ap.add_argument("--bridge", default="", help='legacy WebSocket URL; "" = same origin')
    ap.add_argument("--rtc", default="off", help='WebRTC gateway signaling URL (net-bridge/rtc); "off" = no WebRTC (no rtc.json fetch)')
    ap.add_argument("--wt", default="off", help='WebTransport relay URL; "off" = WebSocket only (no wt.json fetch)')
    ap.add_argument("--ga-id", default="off", help='GA4 measurement id (KN_GA_ID); "" or "off" = no analytics')
    ap.add_argument("--asset-origins", default="", help="name=URL,... the asset origins kn-config.json offers")
    ap.add_argument("--asset-origin", default="", help="the one of them the page uses")
    ap.add_argument("--asset-fallback", default="", help='the one a failed download is retried on; "" = none')
    ap.add_argument("--asset-shards", default="", help="deploy/asset-shards.json: its origins and split")
    ap.add_argument("--asset-dl", default="", help="the download host instead of the shard file's")
    ap.add_argument("--target", choices=("cloudflare", "github", "nginx"), default="cloudflare")
    ap.add_argument("--cname", default="", help="github: custom domain written to CNAME")
    ap.add_argument("--keep-from", default="", help="github: the live site, whose client files are kept")
    args = ap.parse_args()
    ga_id = ga.ga_id(args.ga_id)
    asset_base, config = asset_config(args)

    dist = os.path.abspath(args.dist)
    for name in CLIENT_FILES:
        if not os.path.isfile(os.path.join(dist, name)):
            sys.exit("stage.py: %s/%s missing: run `make web` first" % (dist, name))

    if os.path.exists(args.out):
        shutil.rmtree(args.out)
    shutil.copytree(dist, args.out, symlinks=False,
                    ignore=lambda d, names: ["assets"] if os.path.samefile(d, dist) and "assets" in names else [])
    minify_public_assets(args.out, include_html=False)

    digest = hashlib.sha256()
    for name in CLIENT_FILES:
        with open(os.path.join(args.out, name), "rb") as f:
            digest.update(name.encode() + b"\0" + f.read())
    build = digest.hexdigest()[:16]
    for name in CLIENT_FILES:
        stem, ext = name.split(".", 1)
        os.rename(os.path.join(args.out, name), os.path.join(args.out, "%s.%s.%s" % (stem, build, ext)))

    values = {"kn-build": build, "kn-asset-base": asset_base, "kn-config": CONFIG_FILE if config else "",
              "kn-brain": args.brain, "kn-knet": args.knet, "kn-wisp": args.wisp, "kn-bridge": args.bridge, "kn-rtc": args.rtc, "kn-wt": args.wt}
    shelf_path = os.path.join(args.out, "js", "kn-shelf.js")
    if os.path.isfile(shelf_path):
        with open(shelf_path, "rb") as f:
            shelf_ver = hashlib.sha256(f.read()).hexdigest()[:8]
    else:
        shelf_ver = build[:8]
    pages = 0
    for path in game_pages(args.out):
        with open(path, encoding="utf-8") as f:
            page = f.read()
        for knob in KNOBS:
            page = set_meta(page, knob, page_value(page, path, args.out, knob, values[knob]))
        page = re.sub(r'js/kn-shelf\.js(?:\?v=[a-zA-Z0-9_-]+)?', 'js/kn-shelf.js?v=%s' % shelf_ver, page)
        with open(path, "w", encoding="utf-8") as f:
            f.write(page)
        pages += 1
    ga.inject_dir(args.out, ga_id)
    minify_public_assets(args.out, include_html=True, html_only=True)

    if config:
        with open(os.path.join(args.out, CONFIG_FILE), "w") as f:
            json.dump(config, f, separators=(",", ":"), sort_keys=True)

    if args.target == "cloudflare":
        with open(os.path.join(args.out, "_headers"), "w") as f:
            f.write(HEADERS_HEAD)
            for name in CLIENT_FILES:
                stem, ext = name.split(".", 1)
                f.write("/%s.%s.%s\n  Cache-Control: public, max-age=31536000, immutable\n" % (stem, build, ext))
            f.write("/vendor/rt/*\n  Cache-Control: public, max-age=604800\n  Cross-Origin-Resource-Policy: same-origin\n")
            f.write("/sitemap.xml\n  Content-Type: application/xml; charset=utf-8\n")
        # Redirect /ads.txt to RevIQ and anything asking for /assets/ to the asset origin.
        redirects = ["/ads.txt https://rev.iq/krunk.io/ads.txt 302\n"]
        if asset_base:
            redirects.append("/assets/* %sassets/:splat 302\n" % asset_base)
        with open(os.path.join(args.out, "_redirects"), "w") as f:
            f.writelines(redirects)
    elif args.target == "github":
        if args.cname:
            with open(os.path.join(args.out, "CNAME"), "w") as f:
                f.write(args.cname + "\n")
        if args.keep_from:
            keep_previous(args.out, build, args.keep_from)
    elif args.keep_from:
        keep_previous(args.out, build, args.keep_from)

    # A missing file must be a 404, not a 200 index.html: without a top-level 404.html Pages
    # serves the site as an SPA (index.html for every unknown path), so a missing <img> (e.g.
    # an item preview the page asked this origin for) "loads" HTML instead of failing.
    # GitHub Pages answers unknown paths with it as well (status 404).
    with open(os.path.join(args.out, "404.html"), "w", encoding="utf-8") as f:
        f.write(NOT_FOUND_PAGE)

    max_files, max_size, max_total = LIMITS[args.target]
    sizes = [os.path.getsize(os.path.join(d, n)) for d, _ds, fs in os.walk(args.out) for n in fs]
    big = [os.path.join(d, n) for d, _ds, fs in os.walk(args.out) for n in fs
           if max_size and os.path.getsize(os.path.join(d, n)) > max_size]
    if (max_files and len(sizes) > max_files) or big or (max_total and sum(sizes) > max_total):
        sys.exit("stage.py: over the %s Pages limits (%d files, %d bytes, too large: %s)" % (args.target, len(sizes), sum(sizes), big))
    print("staged %s for %s: build %s, %d pages, %d files, %.1f MB, assets %s%s, analytics %s" % (
        args.out, args.target, build, pages, len(sizes), sum(sizes) / 1e6, asset_base or "(this origin)",
        " (kn-config.json: %s, fallback %s)" % (config["asset_origin"], config["asset_fallback"] or "none") if config else "",
        ga_id or "off"))


if __name__ == "__main__":
    main()
