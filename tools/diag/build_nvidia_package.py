#!/usr/bin/env python3
"""Builds the NVIDIA driver report package (stage 5). Nothing is sent anywhere.

Collects, into <out>/ (default .data/nvidia-report-package-<date>):
  README.md                 the English report (docs/nvidia-driver-crash-report-en.md, anonymised)
  CLASSIFICATION.md         driver / upstream / port / external-library separation of the findings
  startup/, memory/         stage 7 start-up compile-safety study and Toolkit memory soak
  reproducer/               tools/native/tests/driver_init_stress.cpp, its shaders and run script
  reproducer-memory/        plain Vulkan reproducer of the host memory retained per device lifecycle
                            by ray tracing pipeline compilation, its recipe and results (stage 6)
  backtraces/<pid>.txt      thread stacks of every systemd-coredump record with the libnvidia
                            signature (core-info texts from .data/diag/cores, anonymised);
                            core dumps themselves are NOT copied
  statistics/               crash loop tables and statistics
  validation/               validation-layer log excerpts of the run that crashed under validation
  environment.txt           GPU, driver, kernel, distribution, Vulkan ICDs (no host or user names)
  reproducer-submit-memory/ stage 8: host memory per vkQueueSubmit (A7), plain Vulkan reproducer,
                            results, allocation owners, Kit heap profiles and Vulkan object counts
  PRIVACY-CHECK.txt         remaining matches of the privacy patterns (must be empty)
Anonymisation: project root -> <project>, home -> <home>, user and host names -> <user>/<host>,
e-mail addresses, IPv4 addresses, long hex tokens and environment-variable dumps are removed.
Usage: build_nvidia_package.py <project root> [out]
"""
import datetime
import glob
import os
import re
import shutil
import socket
import subprocess
import sys

root = os.path.abspath(sys.argv[1])
out = sys.argv[2] if len(sys.argv) > 2 else os.path.join(root, ".data", "nvidia-report-package-" + datetime.date.today().strftime("%Y%m%d"))
user = os.environ.get("USER") or os.path.basename(os.path.expanduser("~"))
host = socket.gethostname()
home = os.path.expanduser("~")

RULES = [
    (re.escape(root), "<project>"),
    (re.escape(home), "<home>"),
    (r"/media/[^/\s]+/[^\s'\"]*?(?=/\.data|/tools|/sources)", "<project>"),
    (r"\b%s\b" % re.escape(user), "<user>"),
    (r"\b%s\b" % re.escape(host), "<host>"),
    (r"[A-Za-z0-9._%+-]+@[A-Za-z0-9.-]+\.[A-Za-z]{2,}", "<email>"),
    (r"\b(?:\d{1,3}\.){3}\d{1,3}\b", "<ip>"),
    (r"\b(?:ghp|gho|ghs|xox[abp]|sk|pk|AKIA)[A-Za-z0-9_\-]{12,}\b", "<token>"),
    (r"(Boot ID|Machine ID|Hostname|Command Line|Environment|Mount|Owner UID|Unit|Slice|Session|"
     r"Owner|Timestamp|Storage|Size on Disk|Message)[^\n]*", r"\1: <removed>"),
]
PRIVACY = [re.escape(user), re.escape(host), re.escape(home), r"/media/", r"@[A-Za-z0-9-]+\.", r"\bBOOT_ID\b"]


def anonymise(text):
    for pat, rep in RULES:
        text = re.sub(pat, rep, text)
    return text


def write(path, text):
    os.makedirs(os.path.dirname(path), exist_ok=True)
    with open(path, "w") as f:
        f.write(anonymise(text))


os.makedirs(out, exist_ok=True)
write(os.path.join(out, "README.md"), open(os.path.join(root, "docs", "nvidia-driver-crash-report-en.md")).read())
cls = os.path.join(root, "docs", "nvidia-findings-classification-en.md")
if os.path.exists(cls):
    write(os.path.join(out, "CLASSIFICATION.md"), open(cls).read())

# Stage 7: start-up compile-safety study (Kit + HdRemix) and multi-hour Toolkit memory soak.
for src, dst, names in (
        (".data/diag/safety-100b-20261218", "startup", ["results.tsv", "stats.txt", "hdremix.sha256"]),
        (".data/diag/startup-compare3-20261218", "startup/stage6-comparison", ["results.tsv", "summary.txt"]),
        (".data/diag/stability-startup-20261218", "startup/stability-loop", ["runs.csv", "summary.txt"]),
        (".data/diag/memory-soak-20261218", "memory", ["summary.txt", "soak.txt", "gpu.csv", "environment.txt"]),
        (".data/diag/safety-recheck-20261219", "startup/recheck-20261219", ["results.tsv", "stats.txt", "summary.txt", "crash-stacks.txt"]),
        (".data/diag/memory-soak-attrib-20261219/remix-noedit", "memory/attribution/hdremix-noedit", ["summary.txt"]),
        (".data/diag/memory-soak-attrib-20261219/remix-edit", "memory/attribution/hdremix-edit", ["summary.txt"]),
        (".data/diag/memory-soak-attrib-20261219/storm-edit", "memory/attribution/storm-edit", ["summary.txt"]),
        (".data/diag/memory-soak-attrib-20261219/storm-noedit", "memory/attribution/storm-noedit", ["summary.txt"]),
        (".data/diag/sky-stencil-fix-20261219", "startup/application-sky-pipeline-bug", ["summary.txt"])):
    for nme in names:
        p = os.path.join(root, src, nme)
        if os.path.exists(p):
            write(os.path.join(out, dst, nme), open(p, errors="replace").read())

rep = os.path.join(out, "reproducer")
os.makedirs(rep, exist_ok=True)
for f in ["tools/native/tests/driver_init_stress.cpp", "tools/native/run_driver_init_stress.sh"]:
    p = os.path.join(root, f)
    if os.path.exists(p):
        write(os.path.join(rep, os.path.basename(f)), open(p).read())
for p in glob.glob(os.path.join(root, "tools/native/tests/driver_init_stress_shaders/*")):
    write(os.path.join(rep, "shaders", os.path.basename(p)), open(p).read())

# Stage 6: host memory retained per device lifecycle by ray tracing pipeline compilation, plain
# Vulkan reproducer (recipe = the RTX Remix ray tracing pipelines and their SPIR-V; open source).
mem = os.path.join(out, "reproducer-memory")
for f in ["tools/native/tests/rt_pipeline_leak_repro.cpp", "tools/diag/gfxr_rt_recipe.py", "tools/diag/rt_leak_repro_study.sh"]:
    p = os.path.join(root, f)
    if os.path.exists(p):
        write(os.path.join(mem, os.path.basename(f)), open(p).read())
rd = os.path.join(root, ".data/diag/rt-leak-repro-20261218")
for p in sorted(glob.glob(os.path.join(rd, "recipe", "*"))):
    os.makedirs(os.path.join(mem, "recipe"), exist_ok=True)
    if p.endswith(".txt"):
        write(os.path.join(mem, "recipe", os.path.basename(p)), open(p).read())
    else:
        shutil.copyfile(p, os.path.join(mem, "recipe", os.path.basename(p)))
for d in sorted(glob.glob(os.path.join(rd, "study-*"))):
    for f in ["SUMMARY.txt", "driver.txt"] + [os.path.basename(x) for x in glob.glob(os.path.join(d, "*.tsv"))]:
        p = os.path.join(d, f)
        if os.path.exists(p):
            write(os.path.join(mem, "results", os.path.basename(d) + "-" + f), open(p).read())
p = os.path.join(rd, "owners", "owners.txt")
if os.path.exists(p):
    write(os.path.join(mem, "results", "allocation-owners.txt"), open(p).read())
    for tag in ["cycle-20", "cycle-60"]:
        q = os.path.join(rd, "owners", tag + ".txt")
        if os.path.exists(q):  # top stacks only: the full dump lists every live allocation site
            write(os.path.join(mem, "results", "allocation-stacks-" + tag + ".txt"), "".join(open(q, errors="replace").readlines()[:400]))

# Stage 8: host memory grows with every vkQueueSubmit until vkDestroyDevice (A7). Plain Vulkan
# reproducer, its results and allocation owners, and the Kit evidence (heap profiles, live Vulkan
# object counts, main-loop limit).
sub = os.path.join(out, "reproducer-submit-memory")
for f in ["tools/diag/vk_gl_interop_repro.c", "docs/nvidia-driver-submit-memory-report-en.md"]:
    p = os.path.join(root, f)
    if os.path.exists(p):
        write(os.path.join(sub, os.path.basename(f)), open(p).read())
for f in glob.glob(os.path.join(root, "tools/diag/vk_object_count/*")):
    if os.path.isfile(f):
        write(os.path.join(sub, "vk_object_count_layer", os.path.basename(f)), open(f).read())
dr = os.path.join(root, ".data/diag/stage8-20261220/driver-repro")
for f in ["submit-2000.txt", "submit-200.txt", "import-100.txt", "submit-destroy.txt", "jeprof-diff-5-35.txt", "driver.txt"]:
    p = os.path.join(dr, f)
    if os.path.exists(p):
        write(os.path.join(sub, "results", f), open(p, errors="replace").read())
mi = os.path.join(root, ".data/diag/stage8-20261220/memory-isolation")
for d, names in (("F-je-nostage", ["summary.txt", "soak.txt", "jeprof-diff-001-004.txt"]),
                 ("G-je-noviewport", ["summary.txt", "soak.txt", "jeprof-diff-001-004.txt"]),
                 ("H-vkcount-nostage", ["summary.txt", "soak.txt", "vkcount.txt"]),
                 ("I-vkcount-nostage-mainloop60", ["soak.txt", "vkcount.txt"])):
    for nme in names:
        p = os.path.join(mi, d, nme)
        if os.path.exists(p):
            write(os.path.join(sub, "kit-evidence", d, nme), open(p, errors="replace").read())

n = 0
for p in sorted(glob.glob(os.path.join(root, ".data/diag/cores/coredump-info.*.txt"))):
    t = open(p, errors="replace").read()
    # only cores whose crashing thread (first stack) faults inside an NVIDIA driver library
    m = re.search(r"Stack trace of thread \d+:\s*\n\s*#0[^\n]*", t)
    if not m or "libnvidia-" not in m.group(0):
        continue
    # keep only the signal line and the stacks
    keep = []
    for line in t.splitlines():
        s = line.strip()
        if s.startswith(("Signal:", "Stack trace of thread", "#")) or not s:
            keep.append(line)
    write(os.path.join(out, "backtraces", os.path.basename(p).replace("coredump-info.", "")), "\n".join(keep) + "\n")
    n += 1

st = os.path.join(out, "statistics")
for d in ["crash-loop-2000-20261217", "crash-loop-long-20261217", "crash-loop-20261217"]:
    for f in ["results.tsv", "statistics.txt"]:
        p = os.path.join(root, ".data/diag", d, f)
        if os.path.exists(p):
            write(os.path.join(st, d + "-" + f), open(p).read())

v = os.path.join(root, ".data/diag/lifecycle-rss-20261217/validation/out.log")
if os.path.exists(v):
    lines = open(v, errors="replace").read().splitlines()
    sel = [l for l in lines if re.search(r"Validation|VUID|VK_DEBUG_REPORT|SCENARIO|RESOURCE|layer", l)]
    write(os.path.join(out, "validation", "lifecycle-validation-excerpt.txt"),
          "Validation-layer run that crashed in the driver (core 716734). Lines mentioning the layer:\n" + "\n".join(sel[:400]) + "\n")


def sh(cmd):
    try:
        return subprocess.run(cmd, shell=True, capture_output=True, text=True, timeout=30).stdout
    except Exception as e:  # noqa: BLE001
        return str(e)


env = "\n".join([
    "GPU / driver / VBIOS: " + sh("nvidia-smi --query-gpu=name,driver_version,vbios_version,memory.total --format=csv,noheader").strip(),
    "Kernel: " + sh("uname -r").strip(),
    "Distribution: " + sh(". /etc/os-release; echo $PRETTY_NAME").strip(),
    "Kernel module: " + sh("cat /proc/driver/nvidia/version | head -1").strip(),
    "CPU: " + sh("grep -m1 'model name' /proc/cpuinfo | cut -d: -f2").strip(),
    "Vulkan ICD manifests: " + sh("ls /usr/share/vulkan/icd.d").replace("\n", " ").strip(),
    "Session: KDE Plasma (kwin_wayland) with Xwayland",
])
write(os.path.join(out, "environment.txt"), env + "\n")

hits = []
for dp, _, fs in os.walk(out):
    for f in fs:
        if f == "PRIVACY-CHECK.txt":
            continue
        t = open(os.path.join(dp, f), errors="replace").read()
        for pat in PRIVACY:
            for m in re.finditer(pat, t):
                hits.append(f"{os.path.relpath(os.path.join(dp, f), out)}: {pat}: ...{t[max(0, m.start() - 30):m.end() + 30]!r}...")
with open(os.path.join(out, "PRIVACY-CHECK.txt"), "w") as f:
    f.write("Privacy patterns: user name, host name, home directory, /media/, e-mail, boot id.\n")
    f.write("Matches: %d\n" % len(hits))
    f.write("\n".join(hits) + "\n")
print(f"package: {out}\nbacktraces: {n}\nprivacy matches: {len(hits)}")
