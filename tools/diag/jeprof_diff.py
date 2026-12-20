#!/usr/bin/env python3
"""Growth between two jemalloc heap profiles (heap_v2, prof.dump), by allocation stack.

No jeprof needed: the profiles are parsed here, sampled counts are unsampled the way jeprof does
(1 / (1 - exp(-avg_size / sample_period))), addresses are mapped to libraries through the profile's
MAPPED_LIBRARIES section and named with addr2line (-f -C).

Usage: jeprof_diff.py OLD.prof NEW.prof [--top 25] [--frames 10] [--by-lib]
Prints: total growth, growth by library of the first frame outside the allocator, and the top stacks.
"""
import argparse
import bisect
import collections
import math
import re
import subprocess

SKIP = re.compile(r"(libjemalloc|libstdc\+\+|libc\.so|ld-linux|libgcc_s)")


def parse(path):
    stacks = {}
    maps = []
    period = 1 << 19
    with open(path, encoding="utf-8", errors="replace") as f:
        lines = f.read().splitlines()
    m = re.match(r"heap_v2/(\d+)", lines[0])
    if m:
        period = int(m.group(1))
    i = 1
    in_maps = False
    stack = None
    while i < len(lines):
        line = lines[i]
        i += 1
        if line.startswith("MAPPED_LIBRARIES:"):
            in_maps = True
            continue
        if in_maps:
            parts = line.split()
            if len(parts) >= 6 and "x" in parts[1]:
                lo, hi = (int(x, 16) for x in parts[0].split("-"))
                maps.append((lo, hi, int(parts[2], 16), " ".join(parts[5:])))
            continue
        if line.startswith("@"):
            stack = tuple(int(x, 16) for x in line[1:].split())
            continue
        if stack is not None and line.strip().startswith("t*:"):
            objs, nbytes = re.match(r"\s*t\*:\s*(\d+):\s*(\d+)", line).groups()
            objs, nbytes = int(objs), int(nbytes)
            if objs:
                avg = nbytes / objs
                scale = 1.0 / (1.0 - math.exp(-avg / period))
                stacks[stack] = stacks.get(stack, 0.0) + nbytes * scale
            stack = None
    maps.sort()
    return stacks, maps


class Symbolizer:
    def __init__(self, maps):
        self.maps = maps
        self.starts = [m[0] for m in maps]
        self.loads = {}
        self.cache = {}

    def locate(self, addr):
        k = bisect.bisect_right(self.starts, addr) - 1
        if k < 0:
            return None
        lo, hi, off, lib = self.maps[k]
        if addr >= hi:
            return None
        return lib, addr - lo + off

    def vaddr(self, lib, fileoff):
        if lib not in self.loads:
            segs = []
            try:
                out = subprocess.run(["readelf", "-lW", lib], capture_output=True, text=True, timeout=30).stdout
                for line in out.splitlines():
                    p = line.split()
                    if p and p[0] == "LOAD":
                        segs.append((int(p[1], 16), int(p[2], 16), int(p[4], 16)))
            except Exception:  # noqa: BLE001
                pass
            self.loads[lib] = segs
        for p_off, p_vaddr, p_filesz in self.loads[lib]:
            if p_off <= fileoff < p_off + max(p_filesz, 1):
                return fileoff - p_off + p_vaddr
        return fileoff

    def resolve(self, addrs):
        by_lib = collections.defaultdict(list)
        for a in addrs:
            if a in self.cache:
                continue
            loc = self.locate(a - 1)  # return address -> call site
            if loc is None:
                self.cache[a] = ("?", f"0x{a:x}")
                continue
            lib, off = loc
            by_lib[lib].append((a, self.vaddr(lib, off)))
        for lib, items in by_lib.items():
            names = []
            try:
                out = subprocess.run(["addr2line", "-f", "-C", "-e", lib] + [f"0x{v:x}" for _, v in items],
                                     capture_output=True, text=True, timeout=120).stdout.splitlines()
                names = out[0::2]
            except Exception:  # noqa: BLE001
                pass
            short = lib.rsplit("/", 1)[-1]
            for idx, (a, v) in enumerate(items):
                n = (names[idx] + f" [+0x{v:x}]") if idx < len(names) and names[idx] != "??" else f"+0x{v:x}"
                self.cache[a] = (short, n)

    def name(self, a):
        return self.cache.get(a, ("?", f"0x{a:x}"))


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("old")
    ap.add_argument("new")
    ap.add_argument("--top", type=int, default=25)
    ap.add_argument("--frames", type=int, default=10)
    args = ap.parse_args()
    old, _ = parse(args.old)
    new, maps = parse(args.new)
    diff = {s: new.get(s, 0.0) - old.get(s, 0.0) for s in set(old) | set(new)}
    total = sum(diff.values())
    sym = Symbolizer(maps)
    top = sorted(diff.items(), key=lambda kv: -kv[1])
    wanted = set()
    for s, _ in top[:2000]:
        wanted.update(s[:args.frames + 6])
    sym.resolve(wanted)

    def owner(stack):
        for a in stack:
            lib, n = sym.name(a)
            if not SKIP.search(lib) and "operator new" not in n and "malloc" not in n:
                return lib, n
        return sym.name(stack[0])

    print(f"total growth {total / 1048576:+.1f} MiB  (old {sum(old.values()) / 1048576:.1f} MiB, new {sum(new.values()) / 1048576:.1f} MiB)")
    by_lib = collections.Counter()
    by_fn = collections.Counter()
    for s, d in diff.items():
        lib, n = owner(s) if s[:args.frames + 6] and all(a in sym.cache for a in s[:3]) else ("unresolved", "")
        by_lib[lib] += d
        by_fn[(lib, n.split(" [+0x")[0])] += d
    print("\nby library (first frame outside the allocator):")
    for lib, d in by_lib.most_common(15):
        print(f"  {d / 1048576:+9.2f} MiB  {lib}")
    print("\nby function:")
    for (lib, n), d in by_fn.most_common(20):
        print(f"  {d / 1048576:+9.2f} MiB  {lib}  {n[:150]}")
    print("\ntop stacks:")
    for s, d in top[:args.top]:
        if d <= 0:
            break
        print(f"\n  {d / 1048576:+.2f} MiB")
        for a in s[:args.frames]:
            lib, n = sym.name(a)
            base, _, off = n.partition(" [+0x")
            print(f"      {lib:32.32s} {base[:110]}" + (f" [+0x{off}" if off else ""))


if __name__ == "__main__":
    main()
