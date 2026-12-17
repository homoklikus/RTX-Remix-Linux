#!/usr/bin/env python3
"""Statistics of start-up crash loops (results.tsv of offscreen_startup_crash_loop.sh).

Per configuration: runs, failures, rate with an exact (Clopper-Pearson) 95 % interval, failure
signatures. Pairwise: two-sided Fisher exact test. Sample size: runs per configuration needed to
tell the observed default rate from a rate of zero (and from half of it) with alpha 0.05 and
power 0.8 (normal approximation, arcsine transform).
Usage: crash_loop_stats.py results.tsv
"""
import collections
import math
import sys

from scipy.stats import beta, fisher_exact, norm

rows = [l.rstrip("\n").split("\t") for l in open(sys.argv[1]) if l.strip()]
hdr, data = rows[0], rows[1:]
by = collections.defaultdict(list)
for r in data:
    by[r[0]].append(r)


def ci(k, n):
    lo = 0.0 if k == 0 else beta.ppf(0.025, k, n - k + 1)
    hi = 1.0 if k == n else beta.ppf(0.975, k + 1, n - k)
    return lo, hi


print(f"{'config':14s} {'runs':>6s} {'fail':>5s} {'rate %':>8s} {'95% CI %':>16s}  signatures")
stats = {}
for c, rs in sorted(by.items()):
    n = len(rs)
    fails = [r for r in rs if r[2] != "0"]
    k = len(fails)
    lo, hi = ci(k, n)
    stats[c] = (k, n)
    sig = collections.Counter(r[4] for r in fails)
    print(f"{c:14s} {n:6d} {k:5d} {100 * k / n:8.3f} {100 * lo:7.3f}..{100 * hi:6.3f}  {dict(sig)}")

print("\nPairwise Fisher exact test (two-sided):")
cs = sorted(stats)
for i in range(len(cs)):
    for j in range(i + 1, len(cs)):
        (k1, n1), (k2, n2) = stats[cs[i]], stats[cs[j]]
        _, p = fisher_exact([[k1, n1 - k1], [k2, n2 - k2]])
        print(f"  {cs[i]} vs {cs[j]}: {k1}/{n1} vs {k2}/{n2}  p = {p:.4f}")


def n_needed(p1, p2, alpha=0.05, power=0.8):
    h = abs(2 * math.asin(math.sqrt(p1)) - 2 * math.asin(math.sqrt(p2)))
    if h == 0:
        return float("inf")
    return math.ceil(((norm.ppf(1 - alpha / 2) + norm.ppf(power)) / h) ** 2)


if "default" in stats and stats["default"][0] > 0:
    k, n = stats["default"]
    p = k / n
    print(f"\nRuns per configuration needed (alpha 0.05, power 0.8), default rate {100 * p:.3f} %:")
    print(f"  to tell it from 0 %: {n_needed(p, 1e-9)}   from {50 * p:.3f} %: {n_needed(p, p / 2)}"
          f"   from {25 * p:.3f} %: {n_needed(p, p / 4)}")
