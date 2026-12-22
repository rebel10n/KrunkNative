#!/usr/bin/env python3
"""Run independent test commands in parallel and report only failures."""

import concurrent.futures
import subprocess
import sys
import time


def run_one(cmd: str) -> tuple[str, int, str, float]:
    t0 = time.monotonic()
    res = subprocess.run(
        cmd,
        shell=True,
        stdout=subprocess.PIPE,
        stderr=subprocess.STDOUT,
        text=True,
    )
    return cmd, res.returncode, res.stdout, time.monotonic() - t0


def main() -> int:
    if len(sys.argv) < 3:
        print("usage: run_tests_parallel.py <jobs> <cmd>...", file=sys.stderr)
        return 2
    jobs = max(1, int(sys.argv[1]))
    cmds = sys.argv[2:]
    t0 = time.monotonic()
    fails = []
    skipped = 0
    timings = []
    with concurrent.futures.ThreadPoolExecutor(max_workers=jobs) as ex:
        for cmd, rc, out, dt in ex.map(run_one, cmds):
            timings.append((dt, cmd))
            if rc == 77:
                skipped += 1
            elif rc != 0:
                fails.append((cmd, rc, out, dt))
                print(f"FAIL ({rc}, {dt:.2f}s): {cmd}\n{out}", flush=True)
    elapsed = time.monotonic() - t0
    slow = ", ".join(f"{dt:.2f}s {cmd}" for dt, cmd in sorted(timings, reverse=True)[:3])
    passed = len(cmds) - len(fails) - skipped
    print(f"test suite: {passed}/{len(cmds)} passed, {skipped} skipped in {elapsed:.2f}s (jobs={jobs}); slowest: {slow}")
    return 1 if fails else 0


if __name__ == "__main__":
    raise SystemExit(main())
