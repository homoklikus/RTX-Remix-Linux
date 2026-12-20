#!/usr/bin/env python3
"""Prints the MessageChannel notifications of a running native (Linux) Remix renderer.

The native runtime sends each notification as one datagram "<name> <wParam> <lParam>\\n" to the
abstract Unix socket @RemixMessageChannelClient (dxvk-remix src/util/util_messagechannel_linux.cpp).
This script binds that name, the role the Remix Bridge has on Windows, and prints what arrives,
for example "UWM_REMIX_UIACTIVE_MSG 1 0" when the Remix menu opens.

Usage: remix_message_channel_listen.py [--count N] [--timeout SECONDS]
"""
import argparse
import socket
import sys
import time


def main() -> int:
    ap = argparse.ArgumentParser(description=__doc__.splitlines()[0])
    ap.add_argument("--count", type=int, default=0, help="stop after N messages (0 = run until Ctrl+C)")
    ap.add_argument("--timeout", type=float, default=0.0, help="stop after this many seconds (0 = no limit)")
    args = ap.parse_args()
    s = socket.socket(socket.AF_UNIX, socket.SOCK_DGRAM)
    try:
        s.bind("\0RemixMessageChannelClient")
    except OSError as exc:
        print(f"cannot bind @RemixMessageChannelClient: {exc}", file=sys.stderr)
        return 2
    if args.timeout:
        s.settimeout(0.5)
    deadline = time.time() + args.timeout if args.timeout else None
    received = 0
    try:
        while True:
            if deadline and time.time() > deadline:
                break
            try:
                data = s.recv(256)
            except socket.timeout:
                continue
            print(data.decode("utf-8", "replace").rstrip("\n"), flush=True)
            received += 1
            if args.count and received >= args.count:
                break
    except KeyboardInterrupt:
        pass
    finally:
        s.close()
    return 0 if received or not args.count else 1


if __name__ == "__main__":
    sys.exit(main())
