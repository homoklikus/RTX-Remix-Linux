"""Loads the study's rendered sequences (render_dataset.sh) and the real-image crops (prepare_real.py).

Per frame t of a sequence: color (displayed sRGB image, 0..1), albedo (RGB), normal (world, decoded
from the runtime's octahedral R32_UINT encoding), depth (log-normalised linear view Z) and motion
(screen-space motion vectors in pixels, from frame t to t-1)."""
import glob
import os
import random

import numpy as np
import torch
from PIL import Image

FMT = {64: "a2b10g10r10", 98: "u32", 100: "f32", 83: "rg16f"}


def _index(raw_dir):
    idx = {}
    for line in open(os.path.join(raw_dir, "index.tsv")):
        f, name, fmt, w, h, _d, _e = line.split("\t")
        idx[(int(f), name)] = (int(fmt), int(w), int(h))
    return idx


def _oct_decode(u32):
    x = (u32 & 0xFFFF).astype(np.uint16).view(np.int16).astype(np.float32) / 32767.0
    y = (u32 >> 16).astype(np.uint16).view(np.int16).astype(np.float32) / 32767.0
    z = 1.0 - np.abs(x) - np.abs(y)
    t = np.clip(-z, 0, None)
    x = x + np.where(x >= 0, -t, t)
    y = y + np.where(y >= 0, -t, t)
    n = np.stack([x, y, z], -1)
    return n / np.maximum(np.linalg.norm(n, axis=-1, keepdims=True), 1e-6)


def _load_raw(raw_dir, idx, frame, name):
    fmt, w, h = idx[(frame, name)]
    data = np.fromfile(os.path.join(raw_dir, f"f{frame:03d}_{name}.raw"), dtype=np.uint32 if fmt in (64, 98) else
                       (np.float32 if fmt == 100 else np.float16))
    if fmt == 64:
        v = data.reshape(h, w)
        return np.stack([(v & 1023), (v >> 10) & 1023, (v >> 20) & 1023], -1).astype(np.float32) / 1023.0
    if fmt == 98:
        return _oct_decode(data.reshape(h, w))
    if fmt == 100:
        return data.reshape(h, w, 1)
    return data.reshape(h, w, 2).astype(np.float32)


class Sequence:
    def __init__(self, path):
        self.path = path
        self.raw = os.path.join(path, "raw")
        self.idx = _index(self.raw)
        self.frames = sorted(f for (f, n) in self.idx if n == "m_primaryAlbedo"
                             and os.path.exists(os.path.join(path, f"frame_f{f:04d}.png")))

    def load(self, f):
        color = np.asarray(Image.open(os.path.join(self.path, f"frame_f{f:04d}.png")).convert("RGB"), np.float32) / 255
        alb = _load_raw(self.raw, self.idx, f, "m_primaryAlbedo")
        nrm = _load_raw(self.raw, self.idx, f, "m_primaryWorldShadingNormal")
        z = _load_raw(self.raw, self.idx, f, "m_primaryLinearViewZ")
        z = np.log1p(np.clip(np.abs(z), 0, 1e4)) / np.log1p(1e4)
        mv = _load_raw(self.raw, self.idx, f, "m_primaryScreenSpaceMotionVector")
        h, w = color.shape[:2]
        gb = torch.from_numpy(np.concatenate([alb, nrm * 0.5 + 0.5, z], -1)).permute(2, 0, 1)  # 7 channels
        mv = torch.from_numpy(mv).permute(2, 0, 1)
        if gb.shape[-2:] != (h, w):
            # The runtime renders the G-buffer at the upscaler's input resolution: bring it to the
            # displayed resolution (nearest, no mixing of normals/depth across edges); motion
            # vectors are in render pixels, so they are scaled too.
            sy, sx = h / gb.shape[-2], w / gb.shape[-1]
            gb = torch.nn.functional.interpolate(gb[None], size=(h, w), mode="nearest")[0]
            mv = torch.nn.functional.interpolate(mv[None], size=(h, w), mode="nearest")[0]
            mv[0] *= sx
            mv[1] *= sy
        return torch.from_numpy(color).permute(2, 0, 1), gb, mv


def sequences(root, min_mean=0.05):
    """Rendered sequences; ones whose middle frame is nearly black (the stage 5 "interior" room
    without its lights in this camera set-up) are skipped and listed on stdout."""
    out = []
    for p in sorted(glob.glob(os.path.join(root, "seq*"))):
        if not os.path.exists(os.path.join(p, "raw", "index.tsv")):
            continue
        s = Sequence(p)
        if not s.frames:
            continue
        mid = s.frames[len(s.frames) // 2]
        mean = float(np.asarray(Image.open(os.path.join(p, f"frame_f{mid:04d}.png")).convert("RGB"), np.float32).mean() / 255)
        if mean < min_mean:
            print(f"skip {os.path.basename(p)} (mean {mean:.3f})")
            continue
        out.append(s)
    return out


class RealCrops:
    def __init__(self, root, size):
        self.files = sorted(glob.glob(os.path.join(root, "*.png")))
        self.size = size

    def batch(self, n, device):
        out = []
        for p in random.sample(self.files, n):
            img = np.asarray(Image.open(p).convert("RGB"), np.float32) / 255
            s = self.size
            y, x = random.randint(0, img.shape[0] - s), random.randint(0, img.shape[1] - s)
            out.append(torch.from_numpy(img[y:y + s, x:x + s]).permute(2, 0, 1))
        return torch.stack(out).to(device)
