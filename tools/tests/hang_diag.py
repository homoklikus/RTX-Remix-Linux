"""Stage 7: stack dump of the running Kit process when a viewport capture times out.

One Toolkit start in 40 (safety-recheck, 19 Dec) never initialised the HdRemix delegate and the
capture timed out, with no runtime log line and no stack to show where it waited. On a timeout
the tests call dump_stacks(): gdb attaches to this process (allowed with kernel.yama.ptrace_scope
0 for a child of the same user; nothing is changed globally), writes "thread apply all bt" to
<out>/hang-stacks-<tag>.txt and detaches. Diagnosis only; the test still fails.
"""
import os
import subprocess


def dump_stacks(out_dir: str, tag: str) -> str:
    path = os.path.join(out_dir, f"hang-stacks-{tag}.txt")
    try:
        with open(path, "w", encoding="utf-8") as f:
            subprocess.run(["gdb", "-q", "-batch", "-p", str(os.getpid()), "-ex", "set pagination off",
                            "-ex", "thread apply all bt 30"], stdout=f, stderr=subprocess.STDOUT, timeout=180,
                           check=False)
        print(f"PROBE hang stacks written: {path}", flush=True)
    except Exception as exc:  # pylint: disable=broad-except
        print(f"PROBE hang stacks failed: {exc}", flush=True)
    return path
