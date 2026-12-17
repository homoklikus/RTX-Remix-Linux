#!/usr/bin/env python3
"""Compare two sets of generated shader headers (C arrays of SPIR-V words).

Usage: compare_spirv_sets.py SPIRV_DIS DIR_A DIR_B OUT_DIR [--only NAME ...]

For every *.h present in both directories (rtx_shaders/ and the top level) the
SPIR-V modules are extracted and classified:
  identical      byte-identical modules
  same-code      identical after removing debug instructions (OpSource, OpLine,
                 OpName, OpString, ...) and renumbering result ids by first use
  differs        anything else; for these the script writes the canonical
                 disassembly of both sides and reports the differences in
                 capabilities, extensions, execution modes, decorations,
                 opcode histogram and the first differing canonical line.
Results: OUT_DIR/summary.txt, OUT_DIR/summary.json, OUT_DIR/diff/<name>.{a,b}.txt
"""
import collections
import json
import os
import re
import subprocess
import sys
import tempfile

ARRAY_RE = re.compile(r"\[\]\s*=\s*\{(.*?)\};", re.S)
HEX_RE = re.compile(r"0x[0-9a-fA-F]+")
DEBUG_OPS = {"OpSource", "OpSourceContinued", "OpSourceExtension", "OpLine",
             "OpNoLine", "OpName", "OpMemberName", "OpString",
             "OpModuleProcessed"}
ID_RE = re.compile(r"%[A-Za-z0-9_]+")


def words_of(path):
    text = open(path, encoding="utf-8", errors="replace").read()
    mods = []
    for m in ARRAY_RE.finditer(text):
        mods.append([int(h, 16) for h in HEX_RE.findall(m.group(1))])
    return mods


def disassemble(spirv_dis, words):
    with tempfile.NamedTemporaryFile(suffix=".spv", delete=False) as f:
        f.write(b"".join(w.to_bytes(4, "little") for w in words))
        name = f.name
    try:
        out = subprocess.run([spirv_dis, "--raw-id", "--no-header", "--no-color", name],
                             capture_output=True, text=True)
        if out.returncode != 0:
            return None, out.stderr.strip()
        return out.stdout.splitlines(), None
    finally:
        os.unlink(name)


def opname(line):
    parts = line.split()
    if not parts:
        return ""
    if len(parts) > 2 and parts[1] == "=":
        return parts[2]
    return parts[0]


def canonical(lines):
    """Debug-free disassembly with result ids renumbered by first appearance."""
    kept = [l.strip() for l in lines if l.strip() and opname(l.strip()) not in DEBUG_OPS]
    # Decorations that only name things for debugging are kept; they affect code.
    ids = {}

    def sub(m):
        k = m.group(0)
        if k not in ids:
            ids[k] = "%%%d" % len(ids)
        return ids[k]

    return [ID_RE.sub(sub, l) for l in kept]


def features(canon):
    f = {"cap": set(), "ext": set(), "mode": set(), "deco": collections.Counter(),
         "ops": collections.Counter()}
    for l in canon:
        op = opname(l)
        f["ops"][op] += 1
        p = l.split()
        if op == "OpCapability":
            f["cap"].add(p[1])
        elif op == "OpExtension":
            f["ext"].add(p[1])
        elif op in ("OpExecutionMode", "OpExecutionModeId"):
            f["mode"].add(" ".join(p[2:]))
        elif op in ("OpDecorate", "OpMemberDecorate"):
            f["deco"][p[-1] if op == "OpDecorate" and len(p) == 3 else " ".join(p[2 + (op == "OpMemberDecorate"):])] += 1
    return f


def headers(d):
    res = {}
    for sub in ("", "rtx_shaders"):
        base = os.path.join(d, sub)
        if not os.path.isdir(base):
            continue
        for n in os.listdir(base):
            if n.endswith(".h"):
                res[os.path.join(sub, n)] = os.path.join(base, n)
    return res


def main():
    spirv_dis, a_dir, b_dir, out = sys.argv[1:5]
    only = set(sys.argv[sys.argv.index("--only") + 1:]) if "--only" in sys.argv else None
    os.makedirs(os.path.join(out, "diff"), exist_ok=True)
    ha, hb = headers(a_dir), headers(b_dir)
    names = sorted(set(ha) & set(hb))
    if only:
        names = [n for n in names if os.path.basename(n)[:-2] in only]
    result = {"only_a": sorted(set(ha) - set(hb)), "only_b": sorted(set(hb) - set(ha)),
              "modules": {}}
    counts = collections.Counter()
    for n in names:
        ma, mb = words_of(ha[n]), words_of(hb[n])
        entry = {"modules_a": len(ma), "modules_b": len(mb)}
        if ma == mb:
            entry["class"] = "identical"
        elif len(ma) != len(mb) or not ma:
            entry["class"] = "differs"
            entry["reason"] = "module count"
        else:
            cls = "same-code"
            for i, (wa, wb) in enumerate(zip(ma, mb)):
                if wa == wb:
                    continue
                la, ea = disassemble(spirv_dis, wa)
                lb, eb = disassemble(spirv_dis, wb)
                if la is None or lb is None:
                    cls = "differs"
                    entry["reason"] = "disassembly failed: %s %s" % (ea, eb)
                    break
                ca, cb = canonical(la), canonical(lb)
                if ca == cb:
                    continue
                cls = "differs"
                fa, fb = features(ca), features(cb)
                entry["words"] = [len(wa), len(wb)]
                entry["instructions"] = [len(ca), len(cb)]
                entry["cap"] = [sorted(fa["cap"] - fb["cap"]), sorted(fb["cap"] - fa["cap"])]
                entry["ext"] = [sorted(fa["ext"] - fb["ext"]), sorted(fb["ext"] - fa["ext"])]
                entry["mode"] = [sorted(fa["mode"] - fb["mode"]), sorted(fb["mode"] - fa["mode"])]
                dd = {k: fb["deco"][k] - fa["deco"][k] for k in set(fa["deco"]) | set(fb["deco"])
                      if fb["deco"][k] != fa["deco"][k]}
                entry["decorations_b_minus_a"] = dict(sorted(dd.items()))
                od = {k: fb["ops"][k] - fa["ops"][k] for k in set(fa["ops"]) | set(fb["ops"])
                      if fb["ops"][k] != fa["ops"][k]}
                entry["opcodes_b_minus_a"] = dict(sorted(od.items(), key=lambda kv: -abs(kv[1]))[:25])
                first = next((j for j, (x, y) in enumerate(zip(ca, cb)) if x != y), min(len(ca), len(cb)))
                entry["first_difference"] = [first, ca[first] if first < len(ca) else None,
                                             cb[first] if first < len(cb) else None]
                stem = n.replace("/", "_")[:-2] + ("" if len(ma) == 1 else "_%d" % i)
                open(os.path.join(out, "diff", stem + ".a.txt"), "w").write("\n".join(ca) + "\n")
                open(os.path.join(out, "diff", stem + ".b.txt"), "w").write("\n".join(cb) + "\n")
                break
            entry["class"] = cls
        counts[entry["class"]] += 1
        result["modules"][n] = entry
    result["counts"] = dict(counts)
    json.dump(result, open(os.path.join(out, "summary.json"), "w"), indent=1, sort_keys=True)
    with open(os.path.join(out, "summary.txt"), "w") as f:
        f.write("A=%s\nB=%s\nheaders compared: %d\n" % (a_dir, b_dir, len(names)))
        for k in ("identical", "same-code", "differs"):
            f.write("%-10s %d\n" % (k, counts[k]))
        f.write("only in A: %d, only in B: %d\n\n" % (len(result["only_a"]), len(result["only_b"])))
        for n, e in result["modules"].items():
            if e["class"] == "differs":
                f.write("%s: words %s instr %s cap %s ext %s mode %s\n  opcodes(B-A) %s\n  first %s\n" % (
                    n, e.get("words"), e.get("instructions"), e.get("cap"), e.get("ext"),
                    e.get("mode"), e.get("opcodes_b_minus_a"), e.get("first_difference", e.get("reason"))))
    print(open(os.path.join(out, "summary.txt")).read()[:4000])


if __name__ == "__main__":
    main()
