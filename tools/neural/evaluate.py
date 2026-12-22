#!/usr/bin/env python3
"""Evaluates the enhancer on held-out sequences (recurrent, full frames) against the plain render.
Usage: evaluate.py <checkpoint dir> <real crops dir> [--frames N]
Metrics (printed as EVAL lines, also written to eval.json):
  KID to real photographs (Inception-v3 pool features, polynomial kernel; lower = closer to the real
      set): render vs enhanced. This is what the generative prior is for.
  structure SSIM of luminance, enhanced vs render (1 = unchanged layout).
  temporal error: mean |frame_t - warp(frame_t-1)| on pixels where the render is consistent, enhanced
      vs render (an enhancer must not add flicker).
  time: ms per 1920x1080 frame (fp16, after warm-up)."""
import argparse, json, os
import numpy as np
import torch
import torch.nn.functional as F
import torchvision
from PIL import Image
from dataset import RealCrops, Sequence
from model import Enhancer, warp

ap = argparse.ArgumentParser()
ap.add_argument("ckpt"); ap.add_argument("real"); ap.add_argument("--frames", type=int, default=200)
args = ap.parse_args()
dev = "cuda"
split = json.load(open(os.path.join(args.ckpt, "split.json")))
G = Enhancer().to(dev).eval()
G.load_state_dict(torch.load(os.path.join(args.ckpt, "checkpoint.pt"), map_location=dev)["G"])
inc = torchvision.models.inception_v3(weights="IMAGENET1K_V1").to(dev).eval()
inc.fc = torch.nn.Identity()


@torch.no_grad()
def feats(imgs):
    x = F.interpolate(imgs, size=(299, 299), mode="bilinear", align_corners=False)
    m = torch.tensor([0.485, 0.456, 0.406], device=dev)[None, :, None, None]
    s = torch.tensor([0.229, 0.224, 0.225], device=dev)[None, :, None, None]
    return inc((x - m) / s).double()


def kid(a, b):
    d = a.shape[1]
    k = lambda x, y: (x @ y.t() / d + 1) ** 3
    m, n = len(a), len(b)
    kxx, kyy, kxy = k(a, a), k(b, b), k(a, b)
    return ((kxx.sum() - kxx.diag().sum()) / (m * (m - 1)) + (kyy.sum() - kyy.diag().sum()) / (n * (n - 1)) - 2 * kxy.mean()).item()


def ssim(x, y):
    x, y = x.mean(1, keepdim=True), y.mean(1, keepdim=True)
    mu_x, mu_y = F.avg_pool2d(x, 7, 1, 3), F.avg_pool2d(y, 7, 1, 3)
    sx = F.avg_pool2d(x * x, 7, 1, 3) - mu_x ** 2
    sy = F.avg_pool2d(y * y, 7, 1, 3) - mu_y ** 2
    sxy = F.avg_pool2d(x * y, 7, 1, 3) - mu_x * mu_y
    c1, c2 = 0.01 ** 2, 0.03 ** 2
    return (((2 * mu_x * mu_y + c1) * (2 * sxy + c2)) / ((mu_x ** 2 + mu_y ** 2 + c1) * (sx + sy + c2))).mean().item()


renders, enhanced, s_list, t_r, t_e = [], [], [], [], []
os.makedirs(os.path.join(args.ckpt, "eval"), exist_ok=True)
with torch.no_grad():
    for sp in split["holdout"]:
        seq = Sequence(sp)
        prev_f = prev_o = None
        for n, f in enumerate(seq.frames[:args.frames]):
            fr, gb, mv = [t[None].to(dev) for t in seq.load(f)]
            o = G(fr, gb, fr if prev_o is None else warp(prev_o, mv))
            if prev_f is not None:
                mask = ((fr - warp(prev_f, mv)).abs().mean(1, keepdim=True) < 0.05).float()
                t_r.append((((fr - warp(prev_f, mv)).abs() * mask).sum() / (mask.sum() * 3 + 1)).item())
                t_e.append((((o - warp(prev_o, mv)).abs() * mask).sum() / (mask.sum() * 3 + 1)).item())
            s_list.append(ssim(o, fr))
            renders.append(feats(fr)); enhanced.append(feats(o))
            if n % 40 == 0:
                side = torch.cat([fr, o], -1)[0].permute(1, 2, 0).cpu().numpy()
                Image.fromarray((side * 255 + 0.5).astype(np.uint8)).save(
                    os.path.join(args.ckpt, "eval", f"{os.path.basename(sp)}_f{f:04d}.png"))
            prev_f, prev_o = fr, o
    real = RealCrops(args.real, 256)
    rf = torch.cat([feats(real.batch(50, dev)) for _ in range(10)])
    rr, ee = torch.cat(renders), torch.cat(enhanced)
    x = torch.rand(1, 3, 1080, 1920, device=dev).half(); g = torch.rand(1, 7, 1080, 1920, device=dev).half()
    Gh = G.half()
    for _ in range(5):
        Gh(x, g, x)
    torch.cuda.synchronize(); st = torch.cuda.Event(True); en = torch.cuda.Event(True); st.record()
    for _ in range(20):
        Gh(x, g, x)
    en.record(); torch.cuda.synchronize()
    ms = st.elapsed_time(en) / 20
res = {"frames": len(s_list), "kid_render_to_real": kid(rr, rf), "kid_enhanced_to_real": kid(ee, rf),
       "ssim_enhanced_vs_render": float(np.mean(s_list)), "temporal_render": float(np.mean(t_r)),
       "temporal_enhanced": float(np.mean(t_e)), "ms_1080p_fp16": ms}
json.dump(res, open(os.path.join(args.ckpt, "eval.json"), "w"), indent=1)
for k, v in res.items():
    print(f"EVAL {k} {v:.5f}" if isinstance(v, float) else f"EVAL {k} {v}")
