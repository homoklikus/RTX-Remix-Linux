#!/usr/bin/env python3
"""Downloads CC0 HDR panoramas from Poly Haven (https://polyhaven.com, all assets CC0) as the real-world
image set of the neural appearance study (stage 9). Writes <out>/hdri/<id>.hdr and <out>/MANIFEST.tsv
(id, name, authors, license, md5). Usage: fetch_cc0_hdri.py <out> [count] [resolution: 1k|2k]
Only assets in natural or artificial "real" scene categories are taken (no studio-only sets)."""
import hashlib, json, os, sys, time, urllib.request

out, count, res = sys.argv[1], int(sys.argv[2]) if len(sys.argv) > 2 else 200, sys.argv[3] if len(sys.argv) > 3 else "2k"
os.makedirs(os.path.join(out, "hdri"), exist_ok=True)
UA = {"User-Agent": "rtx-remix-linux-port/neural-study (CC0 dataset download)"}


def get(url, timeout=60):
    req = urllib.request.Request(url, headers=UA)
    with urllib.request.urlopen(req, timeout=timeout) as r:
        return r.read()


assets = json.loads(get("https://api.polyhaven.com/assets?t=hdris"))
ids = sorted(i for i, a in assets.items() if not {"studio"} & set(a.get("categories", [])))
manifest = os.path.join(out, "MANIFEST.tsv")
done = set()
if os.path.exists(manifest):
    done = {l.split("\t")[0] for l in open(manifest, encoding="utf-8")}
else:
    open(manifest, "w", encoding="utf-8").write("id\tname\tauthors\tlicense\tmd5\n")
n = len(done - {"id"})
for aid in ids:
    if n >= count:
        break
    if aid in done:
        continue
    try:
        files = json.loads(get(f"https://api.polyhaven.com/files/{aid}"))
        f = files["hdri"][res]["hdr"]
        data = get(f["url"], timeout=300)
        md5 = hashlib.md5(data).hexdigest()
        if md5 != f.get("md5", md5):
            print("md5 mismatch", aid); continue
        open(os.path.join(out, "hdri", aid + ".hdr"), "wb").write(data)
        a = assets[aid]
        with open(manifest, "a", encoding="utf-8") as m:
            m.write(f"{aid}\t{a.get('name', aid)}\t{', '.join(a.get('authors', {}))}\tCC0 1.0 (Poly Haven)\t{md5}\n")
        n += 1
        print(f"{n}/{count} {aid} {len(data) // 1024} KiB", flush=True)
        time.sleep(0.2)
    except Exception as exc:  # noqa: BLE001
        print("skip", aid, exc, flush=True)
print("done", n)
