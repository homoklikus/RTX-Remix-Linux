#!/usr/bin/env python3
"""Trains the neural appearance enhancer (model.py) on rendered sequences and CC0 real photographs.
Usage: train.py <sequences dir> <real crops dir> <out dir> [steps] [--holdout N]
Losses (per step, two consecutive frames, same random crop):
  adversarial   hinge loss against a patch discriminator trained on real photographs
  structure     edges (Sobel of luminance) and low-pass colour stay close to the render
  temporal      enhanced frame t vs enhanced frame t-1 warped with motion vectors (masked where the
                render itself disagrees after warping: disocclusions, moving lights)
  residual      small L1 penalty on the change, so nothing is added without a reason"""
import argparse, json, os, random, time
import torch
import torch.nn.functional as F
from dataset import RealCrops, sequences
from model import Enhancer, PatchDiscriminator, warp

ap = argparse.ArgumentParser()
ap.add_argument("seq"); ap.add_argument("real"); ap.add_argument("out")
ap.add_argument("steps", type=int, nargs="?", default=20000)
ap.add_argument("--holdout", type=int, default=2)
ap.add_argument("--crop", type=int, default=160)
ap.add_argument("--batch", type=int, default=8)
ap.add_argument("--w-struct", type=float, default=4.0)
ap.add_argument("--w-temp", type=float, default=6.0)
ap.add_argument("--w-res", type=float, default=0.5)
args = ap.parse_args()
os.makedirs(args.out, exist_ok=True)
torch.manual_seed(9); random.seed(9)
dev = "cuda"
seqs = sequences(args.seq)
train_seqs = seqs[:-args.holdout] if args.holdout else seqs
json.dump({"train": [s.path for s in train_seqs], "holdout": [s.path for s in seqs[len(train_seqs):]], "args": vars(args)},
          open(os.path.join(args.out, "split.json"), "w"), indent=1)
real = RealCrops(args.real, args.crop)
G, D = Enhancer().to(dev), PatchDiscriminator().to(dev)
og = torch.optim.Adam(G.parameters(), 2e-4, betas=(0.5, 0.99))
od = torch.optim.Adam(D.parameters(), 2e-4, betas=(0.5, 0.99))
scaler = torch.amp.GradScaler()
cache = {}


def frame(seq, f):
    key = (seq.path, f)
    if key not in cache:
        if len(cache) > 3000:
            cache.pop(next(iter(cache)))
        cache[key] = seq.load(f)
    return cache[key]


def lum(x):
    return (0.2126 * x[:, 0:1] + 0.7152 * x[:, 1:2] + 0.0722 * x[:, 2:3])


SOBEL = torch.tensor([[1, 0, -1], [2, 0, -2], [1, 0, -1]], dtype=torch.float32, device=dev)
SOBEL = torch.stack([SOBEL, SOBEL.t()])[:, None]


def edges(x):
    return F.conv2d(lum(x), SOBEL, padding=1)


def batch():
    a, b = [], []
    for _ in range(args.batch):
        s = random.choice(train_seqs)
        i = random.randint(1, len(s.frames) - 1)
        prev, cur = frame(s, s.frames[i - 1]), frame(s, s.frames[i])
        h, w = cur[0].shape[-2:]
        c = args.crop
        y, x = random.randint(0, h - c), random.randint(0, w - c)
        a.append([t[:, y:y + c, x:x + c] for t in prev]); b.append([t[:, y:y + c, x:x + c] for t in cur])
    st = lambda L, k: torch.stack([v[k] for v in L]).to(dev)
    return [st(a, k) for k in range(3)], [st(b, k) for k in range(3)]


log = open(os.path.join(args.out, "train.log"), "a")
t0 = time.time()
for step in range(1, args.steps + 1):
    (f0, g0, m0), (f1, g1, m1) = batch()
    with torch.autocast("cuda", dtype=torch.float16):
        with torch.no_grad():
            o0 = G(f0, g0, f0)
        o1 = G(f1, g1, warp(o0, m1))
        # discriminator
        r = real.batch(args.batch, dev)
        ld = F.relu(1 - D(r)).mean() + F.relu(1 + D(o1.detach())).mean()
    od.zero_grad(set_to_none=True); scaler.scale(ld).backward(); scaler.step(od)
    with torch.autocast("cuda", dtype=torch.float16):
        adv = -D(o1).mean()
        struct = (edges(o1) - edges(f1)).abs().mean() + (F.avg_pool2d(o1, 8) - F.avg_pool2d(f1, 8)).abs().mean()
        render_consistency = (f1 - warp(f0, m1)).abs().mean(1, keepdim=True)
        mask = (render_consistency < 0.05).float()
        temp = ((o1 - warp(o0, m1)).abs() * mask).sum() / (mask.sum() * 3 + 1)
        res = (o1 - f1).abs().mean()
        lg = adv + args.w_struct * struct + args.w_temp * temp + args.w_res * res
    og.zero_grad(set_to_none=True); scaler.scale(lg).backward(); scaler.step(og); scaler.update()
    if step % 200 == 0 or step == 1:
        msg = (f"step {step} d {ld.item():.3f} adv {adv.item():.3f} struct {struct.item():.4f} temp {temp.item():.4f} "
               f"res {res.item():.4f} {time.time() - t0:.0f}s")
        print(msg, flush=True); log.write(msg + "\n"); log.flush()
    if step % 2000 == 0 or step == args.steps:
        torch.save({"G": G.state_dict(), "D": D.state_dict(), "step": step}, os.path.join(args.out, "checkpoint.pt"))
print("done")
