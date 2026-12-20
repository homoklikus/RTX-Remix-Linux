#!/usr/bin/env python3
"""Requests a visible-set snapshot from a running native (Linux) Remix renderer.

Linux transport of the Agentic Remix "Visible Set Dump" (dxvk-remix documentation/AgenticRemix.md):
one datagram on the abstract Unix socket @RemixVisibleSetDump that holds the 64-bit request word of
the Windows contract, little-endian (request id in bits 0-31, flags in 32-39, detail in 40-47). The
renderer must run with rtx.visibleSetDump.enable = True (or RTX_VISIBLE_SET_DUMP_ENABLE=1).

The answer is written to remix-visible-set.json in the renderer's log folder. One log line
"RemixVisibleSet id=<id> {...}" names the file. With --log, this script waits for that line.

Usage:
  remix_visible_set_request.py [--id N] [--in-view] [--image] [--detail 0-3] [--log remix-dxvk.log]
"""
import argparse
import json
import os
import socket
import struct
import sys
import time


def main() -> int:
    ap = argparse.ArgumentParser(description=__doc__.splitlines()[0])
    ap.add_argument("--id", type=int, default=int(time.time()) & 0xFFFFFFFF, help="request id (uint32)")
    ap.add_argument("--in-view", action="store_true", help="list only what the main camera can see (flag 1)")
    ap.add_argument("--image", action="store_true", help="also save the surface-index image (flag 2)")
    ap.add_argument("--detail", type=int, default=0, choices=range(4), help="0 default, 1 summary, 2 standard, 3 full")
    ap.add_argument("--log", help="renderer log to watch for the answer line (remix-dxvk.log)")
    ap.add_argument("--timeout", type=float, default=10.0, help="seconds to wait for the answer with --log")
    args = ap.parse_args()

    flags = (1 if args.in_view else 0) | (2 if args.image else 0)
    word = (args.detail << 40) | (flags << 32) | (args.id & 0xFFFFFFFF)
    start = os.path.getsize(args.log) if args.log and os.path.exists(args.log) else 0

    s = socket.socket(socket.AF_UNIX, socket.SOCK_DGRAM)
    try:
        s.sendto(struct.pack("<Q", word), "\0RemixVisibleSetDump")
    except OSError as exc:
        print(f"no renderer is listening on @RemixVisibleSetDump: {exc}", file=sys.stderr)
        return 2
    finally:
        s.close()
    print(f"request id={args.id} flags={flags} detail={args.detail} sent")

    if not args.log:
        return 0
    marker = f"RemixVisibleSet id={args.id} "
    deadline = time.time() + args.timeout
    while time.time() < deadline:
        if os.path.exists(args.log):
            with open(args.log, "r", encoding="utf-8", errors="replace") as f:
                f.seek(start)
                for line in f:
                    i = line.find(marker)
                    if i >= 0:
                        answer = json.loads(line[i + len(marker):])
                        print(json.dumps(answer))
                        return 0 if "file" in answer else 1
        time.sleep(0.2)
    print("no answer within the timeout", file=sys.stderr)
    return 1


if __name__ == "__main__":
    sys.exit(main())
