#!/usr/bin/env python3
"""Builds the NVIDIA driver report package. Nothing is sent anywhere.

Stage 9: one folder per report, each complete on its own (report with instructions, minimal
reproducer, measurements, environment). Collects, into <out>/ (default
.data/nvidia-report-package-<date>):
  README.md                     index (docs/nvidia/README.md)
  CLASSIFICATION.md             driver / upstream / port / external-library separation of the findings
  reports/A1/                   sporadic SIGSEGV in a driver-created thread after device creation
    REPORT.md                   docs/nvidia/A1-driver-thread-crash-en.md
    reproducer/                 tools/native/tests/driver_init_stress.cpp, its shaders and run script
    startup/, statistics/       start-up compile-safety studies (stage 7) and crash loop tables
    idle-series-stage9/         stage 9 series on the idle machine, with and without the device pool
    backtraces/<pid>.txt        thread stacks of every systemd-coredump record with the libnvidia
                                signature (core-info texts, anonymised); core dumps are NOT copied
    validation/                 validation-layer log excerpt of the run that crashed under validation
  reports/A3/                   host memory of ray tracing pipeline compilation kept after vkDestroyDevice
    REPORT.md, reproducer/ (rt_pipeline_leak_repro.cpp, recipe), results/
  reports/A7/                   host memory per vkQueueSubmit until vkDestroyDevice
    REPORT.md, reproducer/ (vk_gl_interop_repro.c, Vulkan object count layer), results/,
    kit-evidence/ (stage 8 heap profiles and object counts), toolkit-memory/ (stage 7 soak),
    main-loop-limit-stage9/ (Toolkit main-loop limit: submissions, power, latency)
  reports/<id>/environment.txt  GPU, driver, kernel, distribution, Vulkan ICDs (no host or user names)
  PRIVACY-CHECK.txt             remaining matches of the privacy patterns (must be empty)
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
A1 = os.path.join(out, "reports", "A1")
A3 = os.path.join(out, "reports", "A3")
A7 = os.path.join(out, "reports", "A7")
write(os.path.join(out, "README.md"), open(os.path.join(root, "docs", "nvidia", "README.md")).read())
for d, f in ((A1, "A1-driver-thread-crash-en.md"), (A3, "A3-device-destroy-leak-en.md"), (A7, "A7-submit-memory-en.md")):
    write(os.path.join(d, "REPORT.md"), open(os.path.join(root, "docs", "nvidia", f)).read())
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
            base = A7 if dst.startswith("memory") else A1
            dst2 = dst.replace("memory", "toolkit-memory", 1) if dst.startswith("memory") else dst
            write(os.path.join(base, dst2, nme), open(p, errors="replace").read())

# Stage 9: A1 series on the idle machine, 40 Toolkit sessions with the device pool and 40 without.
for tag in ("a1-pool", "a1-nopool", "a1-nopool-b"):
    d = os.path.join(root, ".data/diag/stage9-20261222", tag)
    for nme in ("results.tsv", "stats.txt", "summary.txt", "driver.txt"):
        p = os.path.join(d, nme)
        if os.path.exists(p):
            write(os.path.join(A1, "idle-series-stage9", tag + "-" + nme), open(p, errors="replace").read())

# Stage 9: Toolkit main-loop limit (submissions per second, power, latency) for A7.
d = os.path.join(root, ".data/diag/stage9-20261222")
p = os.path.join(d, "mll-eval.log")
if os.path.exists(p):
    lines = [l for l in open(p, errors="replace") if re.match(r"(MLL|SAMPLE|==)", l)]
    write(os.path.join(A7, "main-loop-limit-stage9", "measurements.txt"),
          "Toolkit main-loop limit, 120 s steady state per setting (tools/tests/run_main_loop_limit_eval.sh).\n"
          "limit=0 means no limit. submits_per_s comes from the Vulkan object count layer.\n\n" + "".join(lines))
# Stage 9: 2 h memory runs (Toolkit with/without pool and limit; native renderers without GL interop).
for tag in ("limit60-nopool", "pool-unlimited", "default-both"):
    p = os.path.join(d, "memory-" + tag, "summary.txt")
    if os.path.exists(p):
        write(os.path.join(A7, "memory-stage9", tag + "-summary.txt"), open(p, errors="replace").read())
for tag in ("offscreen", "windowed"):
    p = os.path.join(d, "memory-" + tag + ".log")
    if os.path.exists(p):
        write(os.path.join(A7, "memory-stage9", "renderer-" + tag + ".txt"),
              "Native renderer, pure Vulkan (no GL interop), 2 h:\n" + open(p, errors="replace").read())
    q = os.path.join(d, "memory-" + tag, "vkcount.txt")
    if os.path.exists(q):
        write(os.path.join(A7, "memory-stage9", "renderer-" + tag + "-vkcount.txt"), open(q, errors="replace").read())
for p in sorted(glob.glob(os.path.join(d, "mll-eval", "limit-*", "vkcount.txt"))):
    write(os.path.join(A7, "main-loop-limit-stage9", os.path.basename(os.path.dirname(p)) + "-vkcount.txt"), open(p, errors="replace").read())

rep = os.path.join(A1, "reproducer")
os.makedirs(rep, exist_ok=True)
for f in ["tools/native/tests/driver_init_stress.cpp", "tools/native/run_driver_init_stress.sh"]:
    p = os.path.join(root, f)
    if os.path.exists(p):
        write(os.path.join(rep, os.path.basename(f)), open(p).read())
for p in glob.glob(os.path.join(root, "tools/native/tests/driver_init_stress_shaders/*")):
    write(os.path.join(rep, "shaders", os.path.basename(p)), open(p).read())

# Stage 6: host memory retained per device lifecycle by ray tracing pipeline compilation, plain
# Vulkan reproducer (recipe = the RTX Remix ray tracing pipelines and their SPIR-V; open source).
mem = os.path.join(A3, "reproducer")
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
            write(os.path.join(A3, "results", os.path.basename(d) + "-" + f), open(p).read())
p = os.path.join(rd, "owners", "owners.txt")
if os.path.exists(p):
    write(os.path.join(A3, "results", "allocation-owners.txt"), open(p).read())
    for tag in ["cycle-20", "cycle-60"]:
        q = os.path.join(rd, "owners", tag + ".txt")
        if os.path.exists(q):  # top stacks only: the full dump lists every live allocation site
            write(os.path.join(A3, "results", "allocation-stacks-" + tag + ".txt"), "".join(open(q, errors="replace").readlines()[:400]))

# Stage 8: host memory grows with every vkQueueSubmit until vkDestroyDevice (A7). Plain Vulkan
# reproducer, its results and allocation owners, and the Kit evidence (heap profiles, live Vulkan
# object counts, main-loop limit).
sub = A7
for f in ["tools/diag/vk_gl_interop_repro.c"]:
    p = os.path.join(root, f)
    if os.path.exists(p):
        write(os.path.join(sub, "reproducer", os.path.basename(f)), open(p).read())
for f in glob.glob(os.path.join(root, "tools/diag/vk_object_count/*")):
    if os.path.isfile(f):
        write(os.path.join(sub, "reproducer", "vk_object_count_layer", os.path.basename(f)), open(f).read())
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
    write(os.path.join(A1, "backtraces", os.path.basename(p).replace("coredump-info.", "")), "\n".join(keep) + "\n")
    n += 1

st = os.path.join(A1, "statistics")
for d in ["crash-loop-2000-20261217", "crash-loop-long-20261217", "crash-loop-20261217"]:
    for f in ["results.tsv", "statistics.txt"]:
        p = os.path.join(root, ".data/diag", d, f)
        if os.path.exists(p):
            write(os.path.join(st, d + "-" + f), open(p).read())

v = os.path.join(root, ".data/diag/lifecycle-rss-20261217/validation/out.log")
if os.path.exists(v):
    lines = open(v, errors="replace").read().splitlines()
    sel = [l for l in lines if re.search(r"Validation|VUID|VK_DEBUG_REPORT|SCENARIO|RESOURCE|layer", l)]
    write(os.path.join(A1, "validation", "lifecycle-validation-excerpt.txt"),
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
for d in (A1, A3, A7):
    write(os.path.join(d, "environment.txt"), env + "\n")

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
