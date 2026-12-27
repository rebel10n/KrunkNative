#!/usr/bin/env python3
"""
Unified 3-way desktop benchmark harness for KrunkNative, Krunker Rust Desktop,
and rays-nova (Electron 12 / Chrome 88).

Supports:
  - Paired, rotated rounds (A-B-C, B-C-A, C-A-B)
  - Hardware GPU uncapped FPS (1280x720, 1920x1080, 2560x1440)
  - Chromebook 2-core llvmpipe/SwiftShader software profile (1366x768)
  - Budget laptop 4-core llvmpipe/SwiftShader software profile (1280x720)
  - Multi-map offline scaling for KrunkNative (1920x1080 uncapped)
  - Full frame pacing (avg, peak, 1% low, 0.1% low, p50/p95/p99/max, stddev)
  - Startup latency (launch to first presented frame)
  - Process-tree memory/thread/process/disk footprint
  - CPU efficiency (FPS per CPU-core-second)
  - Remote execution over SSH (host-bench) and local execution (devbox)
"""

import argparse
import base64
import csv
import hashlib
import json
import math
import os
import shlex
import socket
import statistics
import struct
import subprocess
import sys
import time
import urllib.request
from datetime import datetime, timezone
from pathlib import Path
from typing import Any, Dict, List, Optional, Tuple


SSH_OPTS = [
    "-o", "ControlMaster=no",
    "-o", "ControlPath=none",
    "-o", "ConnectTimeout=10",
]

MAPS = [
    "00_burg",
    "02_sandstorm",
    "03_subzero",
    "01_littletown",
    "10_kanji",
]

REMOTE_WORKER_SCRIPT = r"""
import base64, glob, hashlib, json, os, shutil, signal, socket, struct, subprocess, sys, tempfile, time, urllib.request

cfg = json.loads(sys.argv[1])
client = cfg["client"]
width = int(cfg["width"])
height = int(cfg["height"])
duration = float(cfg["duration"])
warmup = float(cfg["warmup"])
sw = bool(cfg["software"])
cpus = cfg.get("cpus")
lp_threads = cfg.get("lp_threads")
map_name = cfg.get("map_name", "00_burg")
out_csv = cfg["out_csv"]
cdp_port = int(cfg.get("cdp_port", 9333))
home = os.path.expanduser("~")
hook_so = cfg.get("hook_so") or os.path.join(home, "krunk-bench/hook/libbench_frametime.so")

def get_tree_pids(root_pid):
    children_map = {}
    for entry in os.listdir("/proc"):
        if not entry.isdigit():
            continue
        pid = int(entry)
        try:
            with open(f"/proc/{pid}/stat", "r") as f:
                s = f.read()
            rparen = s.rfind(")")
            fields = s[rparen+2:].split()
            ppid = int(fields[1])
            children_map.setdefault(ppid, []).append(pid)
        except Exception:
            continue
    seen = set()
    stack = [root_pid]
    while stack:
        p = stack.pop()
        if p in seen:
            continue
        seen.add(p)
        for c in children_map.get(p, []):
            stack.append(c)
    return sorted(seen)

def sample_tree(root_pid):
    pids = get_tree_pids(root_pid)
    rss_kb = 0
    threads = 0
    cpu_ticks = 0
    alive = 0
    for pid in pids:
        try:
            with open(f"/proc/{pid}/status", "r") as f:
                for line in f:
                    if line.startswith("VmRSS:"):
                        rss_kb += int(line.split()[1])
                    elif line.startswith("Threads:"):
                        threads += int(line.split()[1])
            with open(f"/proc/{pid}/stat", "r") as f:
                s = f.read()
            rparen = s.rfind(")")
            fields = s[rparen+2:].split()
            cpu_ticks += int(fields[11]) + int(fields[12])
            alive += 1
        except Exception:
            continue
    return {"rss_mib": rss_kb / 1024.0, "threads": threads, "procs": alive, "cpu_ticks": cpu_ticks}

def ws_connect(ws_url):
    assert ws_url.startswith("ws://")
    rest = ws_url[5:]
    host_port, path = rest.split("/", 1)
    path = "/" + path
    host, port = host_port.split(":")
    sock = socket.create_connection((host, int(port)), timeout=5)
    key = base64.b64encode(os.urandom(16)).decode()
    req = (
        f"GET {path} HTTP/1.1\r\n"
        f"Host: {host_port}\r\n"
        f"Upgrade: websocket\r\n"
        f"Connection: Upgrade\r\n"
        f"Sec-WebSocket-Key: {key}\r\n"
        f"Sec-WebSocket-Version: 13\r\n\r\n"
    )
    sock.sendall(req.encode())
    buf = b""
    while b"\r\n\r\n" not in buf:
        chunk = sock.recv(4096)
        if not chunk:
            raise RuntimeError("ws handshake EOF")
        buf += chunk
    return sock

def ws_send(sock, text):
    payload = text.encode("utf-8")
    mask = os.urandom(4)
    hdr = bytearray([0x81])
    n = len(payload)
    if n < 126:
        hdr.append(0x80 | n)
    elif n < 65536:
        hdr.append(0x80 | 126)
        hdr.extend(struct.pack("!H", n))
    else:
        hdr.append(0x80 | 127)
        hdr.extend(struct.pack("!Q", n))
    hdr.extend(mask)
    masked = bytes(b ^ mask[i % 4] for i, b in enumerate(payload))
    sock.sendall(bytes(hdr) + masked)

def ws_recv(sock, timeout=10.0):
    sock.settimeout(timeout)
    def recvn(k):
        out = b""
        while len(out) < k:
            c = sock.recv(k - len(out))
            if not c:
                raise RuntimeError("ws EOF")
            out += c
        return out
    b0, b1 = recvn(2)
    n = b1 & 0x7F
    if n == 126:
        n = struct.unpack("!H", recvn(2))[0]
    elif n == 127:
        n = struct.unpack("!Q", recvn(8))[0]
    if b1 & 0x80:
        mask = recvn(4)
        data = bytes(b ^ mask[i % 4] for i, b in enumerate(recvn(n)))
    else:
        data = recvn(n)
    return data.decode("utf-8", errors="replace")

def cdp_eval(sock, msg_id, expr, timeout=20.0):
    ws_send(sock, json.dumps({
        "id": msg_id,
        "method": "Runtime.evaluate",
        "params": {"expression": expr, "awaitPromise": True, "returnByValue": True},
    }))
    deadline = time.monotonic() + timeout
    while time.monotonic() < deadline:
        raw = ws_recv(sock, timeout=max(0.5, deadline - time.monotonic()))
        try:
            msg = json.loads(raw)
        except Exception:
            continue
        if msg.get("id") == msg_id:
            return msg
    raise RuntimeError("cdp_eval timeout")

def wrap_taskset(cmd, cpus):
    if cpus:
        return ["taskset", "-c", str(cpus)] + cmd
    return cmd

for old in glob.glob(out_csv.replace(".csv", "") + "*.csv"):
    try:
        os.remove(old)
    except Exception:
        pass

env = os.environ.copy()
clk_tck = os.sysconf(os.sysconf_names["SC_CLK_TCK"])
weston_proc = None
weston_dir = None
app_proc = None
log_path = out_csv + ".log"
samples = []
cpu_start_ticks = 0
cpu_end_ticks = 0
measure_wall_s = 0.0
chosen_csv = None
capture_method = ""
backend_label = ""
workload_label = ""
startup_override_ms = None
error_msg = None

t_launch = time.monotonic()
try:
    if client == "krunknative":
        kn_dir = cfg.get("kn_dir") or os.path.join(home, "krunk-bench/krunknative")
        kn_bin = cfg.get("kn_bin") or os.path.join(kn_dir, "client_bin")
        lib_dir = os.path.join(kn_dir, "lib")
        if os.path.isdir(lib_dir):
            env["LD_LIBRARY_PATH"] = lib_dir
        env["LD_PRELOAD"] = hook_so
        env["BENCH_FRAMETIME_CSV"] = out_csv
        env["BENCH_FRAMETIME_GLFENCESYNC"] = "1"
        env["BENCH_FRAMETIME_LOG"] = "1"
        env["KRUNKNATIVE_HEADLESS"] = "1"
        env["KRUNKNATIVE_WINDOW_SIZE"] = f"{width}x{height}"
        env["KRUNKNATIVE_FRAME_CAP"] = "0"
        env["KRUNKNATIVE_VSYNC"] = "0"
        env["KRUNKNATIVE_FPS_LOG"] = "1"
        if sw:
            env["KRUNKNATIVE_EGL_DEVICE"] = str(cfg.get("egl_device", "mesa"))
            env["LIBGL_ALWAYS_SOFTWARE"] = "1"
            if lp_threads:
                env["LP_NUM_THREADS"] = str(lp_threads)
            backend_label = f"egl-headless/llvmpipe({lp_threads or 'auto'}t)"
        else:
            env["KRUNKNATIVE_EGL_DEVICE"] = "nvidia"
            backend_label = "egl-headless/nvidia"
        capture_method = "ld_preload:glFenceSync"
        workload_label = f"offline_map:{map_name}"
        cmd = wrap_taskset([kn_bin, "--offline", "--map", f"official/{map_name}"], cpus)
        app_proc = subprocess.Popen(cmd, cwd=kn_dir, env=env, stdout=open(log_path, "w"), stderr=subprocess.STDOUT, start_new_session=True)

        time.sleep(warmup)
        s0 = sample_tree(app_proc.pid)
        cpu_start_ticks = s0["cpu_ticks"]
        t0 = time.monotonic()
        samples.append(s0)
        end_t = t0 + duration
        while time.monotonic() < end_t:
            if app_proc.poll() is not None:
                break
            time.sleep(0.4)
            samples.append(sample_tree(app_proc.pid))
        s1 = sample_tree(app_proc.pid)
        cpu_end_ticks = s1["cpu_ticks"]
        measure_wall_s = max(0.001, time.monotonic() - t0)
        samples.append(s1)

    elif client == "krunker-rust":
        kr_dir = os.path.join(home, "krunk-bench/krunker-rust")
        kr_run = os.path.join(kr_dir, "run")
        weston_dir = tempfile.mkdtemp(prefix="weston-bench.")
        sock_name = f"wb-{os.getpid()}-{int(time.time())}"
        w_env = os.environ.copy()
        w_env["XDG_RUNTIME_DIR"] = weston_dir
        weston_proc = subprocess.Popen(
            ["weston", "--backend=headless", f"--socket={sock_name}", f"--width={width}", f"--height={height}", "--idle-time=0"],
            env=w_env, stdout=open(log_path + ".weston", "w"), stderr=subprocess.STDOUT, start_new_session=True
        )
        time.sleep(1.0)
        env["XDG_RUNTIME_DIR"] = weston_dir
        env["WAYLAND_DISPLAY"] = sock_name
        env["LD_PRELOAD"] = hook_so
        env["BENCH_FRAMETIME_CSV"] = out_csv
        env["BENCH_FRAMETIME_PER_PID"] = "1"
        env["BENCH_FRAMETIME_LOG"] = "1"
        if sw:
            env["LIBGL_ALWAYS_SOFTWARE"] = "1"
            env["VK_ICD_FILENAMES"] = "/usr/share/vulkan/icd.d/lvp_icd.x86_64.json"
            if lp_threads:
                env["LP_NUM_THREADS"] = str(lp_threads)
            backend_label = f"vulkan-sw/llvmpipe({lp_threads or 'auto'}t)-weston"
        else:
            backend_label = "vulkan/wayland-weston"
        capture_method = "ld_preload:vkQueuePresentKHR"
        workload_label = "live_menu_scene"
        cmd = wrap_taskset([os.path.join(kr_dir, "krunker")], cpus)
        t_launch = time.monotonic()
        app_proc = subprocess.Popen(cmd, cwd=kr_run, env=env, stdout=open(log_path, "w"), stderr=subprocess.STDOUT, start_new_session=True)

        time.sleep(warmup)
        s0 = sample_tree(app_proc.pid)
        cpu_start_ticks = s0["cpu_ticks"]
        t0 = time.monotonic()
        samples.append(s0)
        end_t = t0 + duration
        while time.monotonic() < end_t:
            if app_proc.poll() is not None:
                break
            time.sleep(0.4)
            samples.append(sample_tree(app_proc.pid))
        s1 = sample_tree(app_proc.pid)
        cpu_end_ticks = s1["cpu_ticks"]
        measure_wall_s = max(0.001, time.monotonic() - t0)
        samples.append(s1)

    elif client == "rays-nova":
        rn_bin = os.path.join(home, "krunk-bench/rays-nova/squashfs-root/rays_nova")
        rn_flags = [
            "xvfb-run", "-a", "-s", f"-screen 0 {width}x{height}x24",
            rn_bin,
            "--no-sandbox",
            "--disable-frame-rate-limit",
            "--disable-gpu-vsync",
            f"--remote-debugging-port={cdp_port}",
        ]
        if sw:
            rn_flags.extend(["--use-gl=swiftshader", "--enable-unsafe-swiftshader"])
            if lp_threads:
                env["LP_NUM_THREADS"] = str(lp_threads)
            backend_label = f"electron12-swiftshader/xvfb"
        else:
            rn_flags.extend(["--use-gl=egl"])
            backend_label = "electron12-egl/xvfb"
        capture_method = "cdp:requestAnimationFrame"
        cmd = wrap_taskset(rn_flags, cpus)
        t_launch = time.monotonic()
        app_proc = subprocess.Popen(cmd, env=env, stdout=open(log_path, "w"), stderr=subprocess.STDOUT, start_new_session=True)

        # Wait up to 20s for krunker.io page target (or fall back to splash.html if offline).
        target = None
        wait_deadline = time.monotonic() + 20.0
        splash_target = None
        while time.monotonic() < wait_deadline:
            if app_proc.poll() is not None:
                break
            try:
                data = json.loads(urllib.request.urlopen(f"http://127.0.0.1:{cdp_port}/json", timeout=2).read().decode())
                for d in data:
                    u = d.get("url", "")
                    if "krunker.io" in u and d.get("type") == "page" and d.get("webSocketDebuggerUrl"):
                        target = d
                        break
                    if "splash.html" in u and d.get("webSocketDebuggerUrl"):
                        splash_target = d
                if target:
                    break
            except Exception:
                pass
            time.sleep(0.5)

        if not target and splash_target:
            target = splash_target
            workload_label = "electron_splash_fallback"
        elif target:
            workload_label = "live_krunker_io_menu"
        else:
            raise RuntimeError("No CDP page target found for rays-nova")

        startup_override_ms = (time.monotonic() - t_launch) * 1000.0
        time.sleep(warmup)

        sock = ws_connect(target["webSocketDebuggerUrl"])
        try:
            s0 = sample_tree(app_proc.pid)
            cpu_start_ticks = s0["cpu_ticks"]
            t0 = time.monotonic()
            samples.append(s0)

            ms_dur = int(duration * 1000)
            expr = f'''
            new Promise((resolve) => {{
                const stamps = [];
                const tStart = performance.now();
                function tick(now) {{
                    stamps.push(now);
                    if (now - tStart >= {ms_dur}) {{
                        resolve({{stamps, href: location.href, innerW: window.innerWidth, innerH: window.innerHeight}});
                    }} else {{
                        requestAnimationFrame(tick);
                    }}
                }}
                requestAnimationFrame(tick);
            }})
            '''
            ws_send(sock, json.dumps({
                "id": 1,
                "method": "Runtime.evaluate",
                "params": {"expression": expr, "awaitPromise": True, "returnByValue": True},
            }))
            deadline = time.monotonic() + duration + 10.0
            eval_res = None
            while time.monotonic() < deadline:
                samples.append(sample_tree(app_proc.pid))
                try:
                    raw = ws_recv(sock, timeout=0.5)
                    msg = json.loads(raw)
                    if msg.get("id") == 1:
                        eval_res = msg
                        break
                except socket.timeout:
                    continue
                except Exception:
                    break
            s1 = sample_tree(app_proc.pid)
            cpu_end_ticks = s1["cpu_ticks"]
            measure_wall_s = max(0.001, time.monotonic() - t0)
            samples.append(s1)

            if eval_res:
                val = eval_res.get("result", {}).get("result", {}).get("value", {})
                stamps = val.get("stamps", [])
                if stamps:
                    with open(out_csv, "w") as f:
                        f.write("frame_idx,timestamp_ns,dt_ns,api,since_start_ms\n")
                        prev_ns = 0
                        for i, ms in enumerate(stamps):
                            ns = int(ms * 1e6)
                            dt = (ns - prev_ns) if i > 0 and ns >= prev_ns else 0
                            prev_ns = ns
                            f.write(f"{i},{ns},{dt},raf,{(startup_override_ms or 0.0) + (ms - stamps[0]):.3f}\n")
                    chosen_csv = out_csv
        finally:
            try:
                sock.close()
            except Exception:
                pass
    else:
        raise RuntimeError(f"Unknown client: {client}")
except Exception as e:
    error_msg = repr(e)
finally:
    if app_proc is not None and app_proc.poll() is None:
        try:
            os.killpg(app_proc.pid, signal.SIGTERM)
            app_proc.wait(timeout=5)
        except Exception:
            try:
                os.killpg(app_proc.pid, signal.SIGKILL)
            except Exception:
                pass
    if weston_proc is not None and weston_proc.poll() is None:
        try:
            os.killpg(weston_proc.pid, signal.SIGTERM)
            weston_proc.wait(timeout=3)
        except Exception:
            try:
                os.killpg(weston_proc.pid, signal.SIGKILL)
            except Exception:
                pass
    if weston_dir and weston_dir.startswith("/tmp/weston-bench."):
        shutil.rmtree(weston_dir, ignore_errors=True)

if not chosen_csv:
    candidates = sorted(glob.glob(out_csv.replace(".csv", "") + "*.csv"))
    best = None
    best_n = -1
    for c in candidates:
        if c.endswith(".log"):
            continue
        try:
            with open(c, "r") as f:
                n = sum(1 for _ in f) - 1
            if n > best_n:
                best_n = n
                best = c
        except Exception:
            continue
    chosen_csv = best

rss_vals = [s["rss_mib"] for s in samples if s["rss_mib"] > 0]
thr_vals = [s["threads"] for s in samples if s["threads"] > 0]
prc_vals = [s["procs"] for s in samples if s["procs"] > 0]
cpu_core_s = max(0.0, (cpu_end_ticks - cpu_start_ticks) / float(clk_tck)) if cpu_end_ticks >= cpu_start_ticks else 0.0

result = {
    "chosen_csv": chosen_csv,
    "backend": backend_label,
    "workload": workload_label,
    "capture_method": capture_method,
    "startup_override_ms": startup_override_ms,
    "rss_mean_mib": round(sum(rss_vals)/len(rss_vals), 2) if rss_vals else 0.0,
    "rss_peak_mib": round(max(rss_vals), 2) if rss_vals else 0.0,
    "threads_max": max(thr_vals) if thr_vals else 0,
    "procs_max": max(prc_vals) if prc_vals else 0,
    "cpu_core_seconds": round(cpu_core_s, 3),
    "measure_wall_s": round(measure_wall_s, 3),
    "error": error_msg,
}
print(json.dumps(result))
"""


def run_ssh(host: str, command: str, timeout: int = 120) -> subprocess.CompletedProcess:
    if host == "local":
        return subprocess.run(["bash", "-lc", command], capture_output=True, text=True, timeout=timeout)
    return subprocess.run(["ssh", *SSH_OPTS, host, command], capture_output=True, text=True, timeout=timeout)


def collect_host_info(host: str) -> Dict[str, Any]:
    probe = r"""
python3 - << 'PY'
import hashlib, json, os, subprocess

def sh(cmd):
    try:
        return subprocess.check_output(cmd, shell=True, text=True, stderr=subprocess.DEVNULL).strip()
    except Exception:
        return ""

bins = {
    "krunknative": os.path.expanduser("~/krunk-bench/krunknative/client_bin"),
    "krunker-rust": os.path.expanduser("~/krunk-bench/krunker-rust/krunker"),
    "rays-nova": os.path.expanduser("~/krunk-bench/rays-nova/squashfs-root/rays_nova"),
}
install_dirs = {
    "krunknative": os.path.expanduser("~/krunk-bench/krunknative"),
    "krunker-rust": os.path.expanduser("~/krunk-bench/krunker-rust"),
    "rays-nova": os.path.expanduser("~/krunk-bench/rays-nova/squashfs-root"),
}
# Local devbox fallback if krunk-bench not staged
if not os.path.exists(bins["krunknative"]) and os.path.exists("/home/dev/src/KrunkNative/cmake-build-release/client_bin"):
    bins["krunknative"] = "/home/dev/src/KrunkNative/cmake-build-release/client_bin"
    install_dirs["krunknative"] = "/home/dev/src/KrunkNative/cmake-build-release"

bin_info = {}
for name, path in bins.items():
    if os.path.exists(path):
        h = hashlib.sha256()
        with open(path, "rb") as f:
            for chunk in iter(lambda: f.read(1024*1024), b""):
                h.update(chunk)
        sz = os.path.getsize(path)
        du_out = sh(f"du -sm '{install_dirs[name]}' | cut -f1")
        bin_info[name] = {
            "path": path,
            "size_bytes": sz,
            "install_mib": int(du_out) if du_out.isdigit() else None,
            "sha256": h.hexdigest(),
        }

print(json.dumps({
    "hostname": sh("hostname"),
    "kernel": sh("uname -r"),
    "cpu_model": sh("lscpu | awk -F: '/Model name/{gsub(/^ +/,\"\",$2); print $2; exit}'"),
    "cpu_threads": int(sh("nproc") or 0),
    "loadavg": sh("cat /proc/loadavg"),
    "mem_total_mib": int(sh("free -m | awk '/Mem:/{print $2}'") or 0),
    "mem_avail_mib": int(sh("free -m | awk '/Mem:/{print $7}'") or 0),
    "gpu": sh("nvidia-smi --query-gpu=name,driver_version,memory.total,temperature.gpu --format=csv,noheader") or "none",
    "binaries": bin_info,
}))
PY
"""
    cp = run_ssh(host, probe, timeout=60)
    if cp.returncode != 0:
        return {"host": host, "error": cp.stderr.strip()}
    info = json.loads(cp.stdout.strip().splitlines()[-1])
    info["host"] = host
    return info


def percentile(sorted_vals: List[float], p: float) -> float:
    if not sorted_vals:
        return 0.0
    if len(sorted_vals) == 1:
        return sorted_vals[0]
    k = (len(sorted_vals) - 1) * (p / 100.0)
    f = math.floor(k)
    c = math.ceil(k)
    if f == c:
        return sorted_vals[int(k)]
    return sorted_vals[f] * (c - k) + sorted_vals[c] * (k - f)


def parse_frametime_csv(path: Path, warmup_s: float) -> Dict[str, Any]:
    rows = []
    with open(path, "r") as f:
        reader = csv.DictReader(f)
        for r in reader:
            try:
                rows.append((
                    int(r["frame_idx"]),
                    int(r["timestamp_ns"]),
                    int(r["dt_ns"]),
                    r.get("api", ""),
                    float(r.get("since_start_ms", 0.0)),
                ))
            except Exception:
                continue
    if len(rows) < 2:
        return {
            "frames_total": len(rows),
            "frames_measured": 0,
            "duration_s": 0.0,
            "avg_fps": 0.0,
            "peak_fps": 0.0,
            "low_1pct_fps": 0.0,
            "low_01pct_fps": 0.0,
            "frametime_p50_ms": 0.0,
            "frametime_p95_ms": 0.0,
            "frametime_p99_ms": 0.0,
            "frametime_max_ms": 0.0,
            "frametime_std_ms": 0.0,
            "startup_ms": round(rows[0][4], 2) if rows else 0.0,
            "api": rows[0][3] if rows else "",
        }

    startup_ms = rows[0][4]
    t0_ns = rows[0][1]
    cutoff_ns = t0_ns + int(warmup_s * 1e9)
    measured = [r for r in rows if r[1] >= cutoff_ns and r[2] > 0]
    if len(measured) < 5:
        measured = [r for r in rows if r[2] > 0]

    dts_ms = [r[2] / 1e6 for r in measured]
    dts_sorted = sorted(dts_ms)
    dur_s = sum(r[2] for r in measured) / 1e9
    avg_fps = (len(measured) / dur_s) if dur_s > 0 else 0.0

    p01_ms = percentile(dts_sorted, 1.0)
    p50_ms = percentile(dts_sorted, 50.0)
    p95_ms = percentile(dts_sorted, 95.0)
    p99_ms = percentile(dts_sorted, 99.0)
    p999_ms = percentile(dts_sorted, 99.9)
    max_ms = dts_sorted[-1]
    std_ms = statistics.pstdev(dts_ms) if len(dts_ms) > 1 else 0.0

    return {
        "frames_total": len(rows),
        "frames_measured": len(measured),
        "duration_s": round(dur_s, 3),
        "avg_fps": round(avg_fps, 2),
        "peak_fps": round((1000.0 / p01_ms) if p01_ms > 0 else 0.0, 2),
        "low_1pct_fps": round((1000.0 / p99_ms) if p99_ms > 0 else 0.0, 2),
        "low_01pct_fps": round((1000.0 / p999_ms) if p999_ms > 0 else 0.0, 2),
        "frametime_p50_ms": round(p50_ms, 3),
        "frametime_p95_ms": round(p95_ms, 3),
        "frametime_p99_ms": round(p99_ms, 3),
        "frametime_max_ms": round(max_ms, 3),
        "frametime_std_ms": round(std_ms, 3),
        "startup_ms": round(startup_ms, 2),
        "api": measured[0][3] if measured else rows[0][3],
    }


def run_one(host: str, cfg: Dict[str, Any], local_raw_dir: Path, run_tag: str) -> Dict[str, Any]:
    remote_csv = f"/tmp/kb_{run_tag}.csv" if host != "local" else str(local_raw_dir / f"{run_tag}.csv")
    cfg_full = dict(cfg)
    cfg_full["out_csv"] = remote_csv
    cmd = f"python3 -c {shlex.quote(REMOTE_WORKER_SCRIPT)} {shlex.quote(json.dumps(cfg_full))}"
    cp = run_ssh(host, cmd, timeout=int(cfg["duration"] + cfg["warmup"] + 60))
    row: Dict[str, Any] = {
        "run_tag": run_tag,
        "host": host,
        "category": cfg["category"],
        "scenario": cfg["scenario"],
        "round": cfg["round"],
        "client": cfg["client"],
        "width": cfg["width"],
        "height": cfg["height"],
        "software": cfg["software"],
        "cpus": cfg.get("cpus") or "all",
        "lp_threads": cfg.get("lp_threads") or "",
        "map_name": cfg.get("map_name", ""),
    }
    if cp.returncode != 0 or not cp.stdout.strip():
        row["error"] = (cp.stderr or cp.stdout or "worker failed").strip()[-300:]
        return row
    try:
        w = json.loads(cp.stdout.strip().splitlines()[-1])
    except Exception as e:
        row["error"] = f"bad worker json: {e} :: {cp.stdout[-200:]}"
        return row

    row.update({
        "backend": w.get("backend", ""),
        "workload": w.get("workload", ""),
        "capture_method": w.get("capture_method", ""),
        "rss_mean_mib": w.get("rss_mean_mib", 0.0),
        "rss_peak_mib": w.get("rss_peak_mib", 0.0),
        "threads_max": w.get("threads_max", 0),
        "procs_max": w.get("procs_max", 0),
        "cpu_core_seconds": w.get("cpu_core_seconds", 0.0),
        "measure_wall_s": w.get("measure_wall_s", 0.0),
        "error": w.get("error"),
    })

    local_csv = local_raw_dir / f"{run_tag}.csv"
    chosen = w.get("chosen_csv")
    if chosen:
        if host != "local":
            scp = subprocess.run(["scp", *SSH_OPTS, f"{host}:{chosen}", str(local_csv)], capture_output=True, text=True)
            if scp.returncode != 0:
                row["error"] = f"scp failed: {scp.stderr.strip()}"
                return row
        elif Path(chosen) != local_csv:
            Path(local_csv).write_bytes(Path(chosen).read_bytes())
        stats = parse_frametime_csv(local_csv, 0.0 if cfg["client"] == "rays-nova" else cfg["warmup"])
        row.update(stats)
        if w.get("startup_override_ms") is not None:
            row["startup_ms"] = round(w["startup_override_ms"], 2)
        if row["cpu_core_seconds"] > 0 and row.get("avg_fps", 0) > 0:
            row["fps_per_cpu_core_s"] = round(row["avg_fps"] / row["cpu_core_seconds"], 2)
        else:
            row["fps_per_cpu_core_s"] = 0.0
        row["raw_csv"] = str(local_csv.relative_to(local_raw_dir.parent))
    else:
        row["avg_fps"] = 0.0
        if not row.get("error"):
            row["error"] = "no frametime csv captured"
    return row


def compute_medians(rows: List[Dict[str, Any]]) -> List[Dict[str, Any]]:
    groups: Dict[Tuple[str, str, str], List[Dict[str, Any]]] = {}
    for r in rows:
        if r.get("frames_measured", 0) > 0:
            key = (r["category"], r["scenario"], r["client"])
            groups.setdefault(key, []).append(r)

    metrics = [
        "avg_fps", "peak_fps", "low_1pct_fps", "low_01pct_fps",
        "frametime_p50_ms", "frametime_p95_ms", "frametime_p99_ms",
        "frametime_max_ms", "frametime_std_ms", "startup_ms",
        "rss_mean_mib", "rss_peak_mib", "threads_max", "procs_max",
        "cpu_core_seconds", "fps_per_cpu_core_s",
    ]
    summary = []
    for (cat, scen, client), items in sorted(groups.items()):
        entry: Dict[str, Any] = {
            "category": cat,
            "scenario": scen,
            "client": client,
            "rounds": len(items),
            "host": items[0].get("host", ""),
            "width": items[0].get("width"),
            "height": items[0].get("height"),
            "software": items[0].get("software"),
            "backend": items[0].get("backend", ""),
            "workload": items[0].get("workload", ""),
            "capture_method": items[0].get("capture_method", ""),
        }
        for m in metrics:
            vals = [x[m] for x in items if m in x and x[m] is not None]
            entry[m] = round(statistics.median(vals), 3) if vals else 0.0
        summary.append(entry)
    return summary


def rotated(clients: List[str], round_idx: int) -> List[str]:
    if not clients:
        return []
    k = round_idx % len(clients)
    return clients[k:] + clients[:k]


def main() -> int:
    ap = argparse.ArgumentParser()
    ap.add_argument("--host", default="host-bench")
    ap.add_argument("--rounds", type=int, default=3)
    ap.add_argument("--duration", type=float, default=8.0)
    ap.add_argument("--warmup", type=float, default=2.0)
    ap.add_argument("--out-dir", default="/home/dev/src/KrunkNative/bench/results/2026-12-27")
    ap.add_argument("--clients", default="krunknative,krunker-rust,rays-nova")
    ap.add_argument("--categories", default="cat1,cat2,cat3,cat4,cat9")
    args = ap.parse_args()

    out_dir = Path(args.out_dir)
    raw_dir = out_dir / "raw"
    raw_dir.mkdir(parents=True, exist_ok=True)
    clients = [c.strip() for c in args.clients.split(",") if c.strip()]
    cats = set(c.strip() for c in args.categories.split(",") if c.strip())
    if "all" in cats:
        cats = {"cat1", "cat2", "cat3", "cat4", "cat9"}

    print(f"[bench] Collecting host metadata for {args.host}...")
    host_start = collect_host_info(args.host)
    devbox_start = collect_host_info("local") if "cat9" in cats else None

    all_rows: List[Dict[str, Any]] = []

    def exec_scenario(host: str, category: str, scenario: str, width: int, height: int,
                      software: bool, client_list: List[str], cpus=None, lp_threads=None,
                      map_name: str = "00_burg", extra: Optional[Dict[str, Any]] = None):
        for r in range(args.rounds):
            order = rotated(client_list, r)
            for c in order:
                tag = f"{scenario}_r{r+1}_{c}"
                cfg = {
                    "category": category,
                    "scenario": scenario,
                    "round": r + 1,
                    "client": c,
                    "width": width,
                    "height": height,
                    "software": software,
                    "cpus": cpus,
                    "lp_threads": lp_threads,
                    "map_name": map_name,
                    "duration": args.duration,
                    "warmup": args.warmup,
                }
                if extra:
                    cfg.update(extra)
                print(f"[bench] {category}/{scenario} round {r+1}/{args.rounds} client={c} ({width}x{height} sw={software})", flush=True)
                row = run_one(host, cfg, raw_dir, tag)
                all_rows.append(row)
                if row.get("error"):
                    print(f"   -> ERROR: {row['error']}", flush=True)
                else:
                    print(
                        f"   -> avg={row.get('avg_fps')} fps | 1%={row.get('low_1pct_fps')} | "
                        f"p50={row.get('frametime_p50_ms')}ms | startup={row.get('startup_ms')}ms | "
                        f"rss={row.get('rss_peak_mib')}MiB | cpu={row.get('cpu_core_seconds')}s",
                        flush=True,
                    )

    if "cat1" in cats:
        for w, h in [(1280, 720), (1920, 1080), (2560, 1440)]:
            exec_scenario(args.host, "cat1_rtx_uncapped", f"rtx_{w}x{h}", w, h, False, clients)

    if "cat2" in cats:
        exec_scenario(args.host, "cat2_chromebook_sw", "chromebook_1366x768_2c", 1366, 768, True, clients, cpus="1,2", lp_threads=2)

    if "cat3" in cats:
        exec_scenario(args.host, "cat3_budget_sw", "budget_1280x720_4c", 1280, 720, True, clients, cpus="1-4", lp_threads=4)

    if "cat4" in cats and "krunknative" in clients:
        for m in MAPS:
            exec_scenario(args.host, "cat4_multimap", f"kn_1080p_{m}", 1920, 1080, False, ["krunknative"], map_name=m)

    if "cat9" in cats and "krunknative" in clients:
        devbox_kn_bin = "/home/dev/src/KrunkNative/cmake-build-release/client_bin"
        if Path(devbox_kn_bin).exists():
            devbox_extra = {
                "kn_dir": "/home/dev/src/KrunkNative",
                "kn_bin": devbox_kn_bin,
                "hook_so": "/home/dev/src/KrunkNative/bench/libbench_frametime.so",
                "egl_device": "1",
            }
            exec_scenario("local", "cat9_devbox_sw", "devbox_chromebook_1280x720_2c", 1280, 720, True, ["krunknative"], cpus="1,2", lp_threads=2, extra=devbox_extra)
            exec_scenario("local", "cat9_devbox_sw", "devbox_budget_1280x720_4c", 1280, 720, True, ["krunknative"], cpus="1-4", lp_threads=4, extra=devbox_extra)

    host_end = collect_host_info(args.host)
    devbox_end = collect_host_info("local") if "cat9" in cats else None

    medians = compute_medians(all_rows)
    out_json = out_dir / "results.json"
    out_csv = out_dir / "results.csv"

    payload = {
        "generated_at": datetime.now(timezone.utc).isoformat(),
        "config": {
            "host": args.host,
            "rounds": args.rounds,
            "duration_s": args.duration,
            "warmup_s": args.warmup,
            "clients": clients,
            "categories": sorted(cats),
        },
        "host_start": host_start,
        "host_end": host_end,
        "devbox_start": devbox_start,
        "devbox_end": devbox_end,
        "medians": medians,
        "rounds": all_rows,
    }
    out_json.write_text(json.dumps(payload, indent=2))

    csv_fields = [
        "category", "scenario", "round", "client", "host", "width", "height",
        "software", "cpus", "lp_threads", "map_name", "backend", "workload",
        "capture_method", "api", "frames_total", "frames_measured", "duration_s",
        "avg_fps", "peak_fps", "low_1pct_fps", "low_01pct_fps",
        "frametime_p50_ms", "frametime_p95_ms", "frametime_p99_ms",
        "frametime_max_ms", "frametime_std_ms", "startup_ms",
        "rss_mean_mib", "rss_peak_mib", "threads_max", "procs_max",
        "cpu_core_seconds", "fps_per_cpu_core_s", "raw_csv", "error",
    ]
    with open(out_csv, "w", newline="") as f:
        w = csv.DictWriter(f, fieldnames=csv_fields, extrasaction="ignore")
        w.writeheader()
        for r in all_rows:
            w.writerow(r)

    print(f"[bench] Wrote {out_json} and {out_csv} ({len(all_rows)} rows, {len(medians)} scenario medians).")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
