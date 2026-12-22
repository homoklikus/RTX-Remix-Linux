#!/usr/bin/env python3
"""Outside sampler for run_main_loop_limit_eval.sh: waits for 'MLL steady begin' in kit.log, then
until 'MLL steady end' measures REST /status and MCP tools/list latency, CPU time and RSS of the Kit
process, GPU power, and the vkQueueSubmit rate from the object-count layer. Prints one SAMPLE line."""
import json, os, re, subprocess, sys, time, urllib.request

D = sys.argv[1]
LOG = os.path.join(D, "kit.log")


def text():
    try:
        return open(LOG, errors="replace").read()
    except OSError:
        return ""


def kit_pid():
    out = subprocess.run(["pgrep", "-n", "-x", "kit"], capture_output=True, text=True).stdout.split()
    return int(out[0]) if out else None


def proc(pid):
    with open(f"/proc/{pid}/stat") as f:
        fields = f.read().rsplit(")", 1)[1].split()
    cpu = (int(fields[11]) + int(fields[12])) / os.sysconf("SC_CLK_TCK")
    rss = int(open(f"/proc/{pid}/status").read().split("VmRSS:")[1].split()[0])
    return cpu, rss


def power():
    try:
        return float(subprocess.run(["nvidia-smi", "--query-gpu=power.draw", "--format=csv,noheader,nounits"],
                                    capture_output=True, text=True, timeout=5).stdout.split()[0])
    except Exception:  # noqa: BLE001
        return float("nan")


def submits():
    try:
        last = open(os.path.join(D, "vkcount.txt")).read().strip().splitlines()[-1]
        return int(re.search(r"QueueSubmit=(\d+)", last).group(1)), int(re.search(r"t=(\d+)", last).group(1))
    except Exception:  # noqa: BLE001
        return None, None


def timed(url, payload=None, headers=None):
    req = urllib.request.Request(url, data=json.dumps(payload).encode() if payload else None,
                                 headers={"Content-Type": "application/json", **(headers or {})},
                                 method="POST" if payload else "GET")
    t0 = time.perf_counter()
    with urllib.request.urlopen(req, timeout=10) as r:
        r.read()
        hdr = dict(r.headers)
    return (time.perf_counter() - t0) * 1000, hdr


def pct(v, q):
    v = sorted(v)
    return v[min(len(v) - 1, int(q * (len(v) - 1) + 0.5))] if v else float("nan")


deadline = time.time() + 1100
while "MLL steady begin" not in text():
    if time.time() > deadline or "MLL error" in text():
        print("SAMPLE no steady phase"); sys.exit(1)
    time.sleep(1)
pid = kit_pid()
cpu0, rss0 = proc(pid); t0 = time.time(); s0, st0 = submits()
rest, mcp, pw = [], [], []
mcp_headers = {"Accept": "application/json, text/event-stream"}
try:
    _, h = timed("http://127.0.0.1:18014/mcp/", {"jsonrpc": "2.0", "id": 1, "method": "initialize", "params": {
        "protocolVersion": "2024-11-05", "capabilities": {}, "clientInfo": {"name": "mll", "version": "1"}}}, mcp_headers)
    sid = h.get("Mcp-Session-Id") or h.get("mcp-session-id")
    if sid:
        mcp_headers["Mcp-Session-Id"] = sid
except Exception as exc:  # noqa: BLE001
    print("MCP init failed", exc)
i = 0
cpu1, rss1, t1, (s1, st1) = cpu0, rss0, t0, (s0, st0)
while "MLL steady end" not in text():
    try:
        cpu1, rss1 = proc(pid); t1 = time.time(); s1, st1 = submits()
    except Exception:  # noqa: BLE001
        break
    try:
        rest.append(timed("http://127.0.0.1:8011/status")[0])
    except Exception:  # noqa: BLE001
        pass
    if i % 3 == 0:
        try:
            mcp.append(timed("http://127.0.0.1:18014/mcp/", {"jsonrpc": "2.0", "id": 10 + i, "method": "tools/list", "params": {}}, mcp_headers)[0])
        except Exception:  # noqa: BLE001
            pass
    pw.append(power())
    i += 1
    time.sleep(1)
dt = max(1e-6, t1 - t0)
sub_rate = (s1 - s0) / (st1 - st0) if s0 is not None and s1 is not None and st1 > st0 else float("nan")
pw = [p for p in pw if p == p]
print(f"SAMPLE seconds={dt:.0f} rest_ms p50={pct(rest, .5):.1f} p95={pct(rest, .95):.1f} n={len(rest)} "
      f"mcp_ms p50={pct(mcp, .5):.1f} p95={pct(mcp, .95):.1f} n={len(mcp)} cpu_cores={(cpu1 - cpu0) / dt:.2f} "
      f"gpu_w={sum(pw) / max(1, len(pw)):.1f} rss_mb_start={rss0 / 1024:.0f} rss_mb_per_h={(rss1 - rss0) / 1024 / dt * 3600:.0f} "
      f"submits_per_s={sub_rate:.0f}")
