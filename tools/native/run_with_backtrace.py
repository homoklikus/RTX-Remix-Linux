#!/usr/bin/env python3
"""Uruchamia komendę z limitem czasu i automatycznie zbiera backtrace.

Gdy proces przekroczy limit czasu, skrypt:
  1. zapisuje dump wszystkich wątków przez gdb (`thread apply all bt 40`)
     do <bt-prefix>.bt.txt (jeśli gdb jest dostępny),
  2. zapisuje stan wątków z /proc/<pid>/task/*/{comm,wchan,stat} do
     <bt-prefix>.threads.txt,
  3. kończy całą grupę procesów i zwraca kod 124 (jak timeout(1)).

Użycie:
  run_with_backtrace.py --timeout 300 --bt /path/test [--log /path/log] -- cmd args...

Gdy --log nie jest podane, stdout/stderr procesu trafiają na stdout/stderr
tego skryptu (można przekierować w powłoce).
"""
import argparse
import os
import pathlib
import shutil
import signal
import subprocess
import sys
import time


def save_thread_snapshot(pid: int, target: pathlib.Path) -> None:
    lines = []
    task_root = pathlib.Path(f"/proc/{pid}/task")
    try:
        tids = sorted(task_root.iterdir(), key=lambda p: int(p.name))
    except OSError:
        tids = []
    for tid_dir in tids:
        tid = tid_dir.name
        try:
            comm = (tid_dir / "comm").read_text().strip()
        except OSError:
            comm = "?"
        try:
            wchan = (tid_dir / "wchan").read_text().strip() or "running"
        except OSError:
            wchan = "?"
        try:
            status = (tid_dir / "status").read_text().splitlines()
            state = next((line for line in status if line.startswith("State:")), "")
        except OSError:
            state = ""
        lines.append(f"tid={tid} comm={comm} wchan={wchan} {state.strip()}")
    try:
        target.write_text("\n".join(lines) + ("\n" if lines else ""))
    except OSError:
        pass


def collect_backtrace(pid: int, prefix: pathlib.Path) -> None:
    prefix.parent.mkdir(parents=True, exist_ok=True)
    save_thread_snapshot(pid, pathlib.Path(str(prefix) + ".threads.txt"))
    gdb = shutil.which("gdb")
    bt_path = pathlib.Path(str(prefix) + ".bt.txt")
    if not gdb:
        bt_path.write_text("gdb nie jest zainstalowany; brak backtrace\n")
        return
    cmd = [
        gdb, "-q", "-batch",
        "-ex", "set pagination off",
        "-ex", "set confirm off",
        "-ex", "thread apply all bt 40",
        "-p", str(pid),
    ]
    try:
        with open(bt_path, "w", encoding="utf-8", errors="replace") as out:
            out.write(f"# timeout backtrace dla pid={pid} ({time.strftime('%Y-%m-%d %H:%M:%S')})\n")
            out.flush()
            subprocess.run(cmd, stdout=out, stderr=subprocess.STDOUT, timeout=45)
    except subprocess.TimeoutExpired:
        with open(bt_path, "a", encoding="utf-8") as out:
            out.write("\n# gdb przekroczyl limit czasu zbierania backtrace\n")
    except OSError as exc:
        bt_path.write_text(f"blad uruchomienia gdb: {exc}\n")


def main() -> int:
    parser = argparse.ArgumentParser(add_help=False)
    parser.add_argument("--timeout", type=float, default=300.0)
    parser.add_argument("--bt", dest="bt_prefix", default=None)
    parser.add_argument("--log", dest="log_path", default=None)
    parser.add_argument("--", dest="sep", nargs="?", const="__sep__")
    args, rest = parser.parse_known_args()
    if rest and rest[0] == "--":
        rest = rest[1:]
    if not rest:
        print(__doc__, file=sys.stderr)
        return 2

    log_file = None
    output = None
    if args.log_path:
        pathlib.Path(args.log_path).parent.mkdir(parents=True, exist_ok=True)
        log_file = open(args.log_path, "wb")
        output = log_file

    start = time.monotonic()
    try:
        proc = subprocess.Popen(rest, stdout=output, stderr=subprocess.STDOUT if output else None,
                                start_new_session=True)
        try:
            rc = proc.wait(timeout=args.timeout)
            return rc
        except subprocess.TimeoutExpired:
            elapsed = time.monotonic() - start
            prefix = pathlib.Path(args.bt_prefix) if args.bt_prefix else pathlib.Path(f"timeout-{proc.pid}")
            print(f"[run_with_backtrace] TIMEOUT po {elapsed:.1f}s (limit {args.timeout}s), pid={proc.pid}; "
                  f"zbieranie backtrace -> {prefix}*.txt", file=sys.stderr, flush=True)
            collect_backtrace(proc.pid, prefix)
            try:
                os.killpg(proc.pid, signal.SIGTERM)
            except ProcessLookupError:
                pass
            try:
                proc.wait(timeout=3)
            except subprocess.TimeoutExpired:
                try:
                    os.killpg(proc.pid, signal.SIGKILL)
                except ProcessLookupError:
                    pass
                try:
                    proc.wait(timeout=5)
                except subprocess.TimeoutExpired:
                    pass
            return 124
    except FileNotFoundError as exc:
        if output:
            output.write(f"Nie mozna uruchomic: {exc}\n".encode())
        else:
            print(f"Nie mozna uruchomic: {exc}", file=sys.stderr)
        return 127
    finally:
        if log_file is not None:
            log_file.close()


if __name__ == "__main__":
    sys.exit(main())
