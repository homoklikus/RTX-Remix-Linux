#!/usr/bin/env python3
"""Tone maps the CC0 HDR panoramas (same filmic curve as the study's renders are compared with) and
cuts perspective crops around the horizon (no equirectangular distortion) as the real-image set.
Usage: prepare_real.py <in dir with hdri/> <out dir> [crops per panorama] [size]"""
import glob, math, os, sys
import cv2
import numpy as np

src, out = sys.argv[1], sys.argv[2]
per, size = int(sys.argv[3]) if len(sys.argv) > 3 else 24, int(sys.argv[4]) if len(sys.argv) > 4 else 256
os.makedirs(out, exist_ok=True)
rng = np.random.default_rng(9)


def filmic(x):  # ACES fit (Narkowicz), then sRGB
    a, b, c, d, e = 2.51, 0.03, 2.43, 0.59, 0.14
    y = np.clip((x * (a * x + b)) / (x * (c * x + d) + e), 0, 1)
    return np.where(y <= 0.0031308, 12.92 * y, 1.055 * np.power(y, 1 / 2.4) - 0.055)


def crop(pano, yaw, pitch, fov, size):
    h, w = pano.shape[:2]
    f = 0.5 * size / math.tan(math.radians(fov) / 2)
    xs, ys = np.meshgrid(np.arange(size) - size / 2 + 0.5, np.arange(size) - size / 2 + 0.5)
    d = np.stack([xs, -ys, np.full_like(xs, f)], -1)
    d /= np.linalg.norm(d, axis=-1, keepdims=True)
    cp, sp, cy, sy = math.cos(pitch), math.sin(pitch), math.cos(yaw), math.sin(yaw)
    y1 = d[..., 1] * cp + d[..., 2] * sp
    z1 = -d[..., 1] * sp + d[..., 2] * cp
    x2 = d[..., 0] * cy + z1 * sy
    z2 = -d[..., 0] * sy + z1 * cy
    lon, lat = np.arctan2(x2, z2), np.arcsin(np.clip(y1, -1, 1))
    mx = ((lon / (2 * math.pi) + 0.5) * w).astype(np.float32)
    my = ((0.5 - lat / math.pi) * h).astype(np.float32)
    return cv2.remap(pano, mx, my, cv2.INTER_LINEAR, borderMode=cv2.BORDER_WRAP)


n = 0
for path in sorted(glob.glob(os.path.join(src, "hdri", "*.hdr"))):
    pano = cv2.imread(path, cv2.IMREAD_UNCHANGED)[..., ::-1].astype(np.float32)
    lum = 0.2126 * pano[..., 0] + 0.7152 * pano[..., 1] + 0.0722 * pano[..., 2]
    band = lum[int(lum.shape[0] * 0.3):int(lum.shape[0] * 0.7)]
    exposure = 0.18 / max(1e-4, float(np.exp(np.log(band + 1e-4).mean())))
    base = os.path.splitext(os.path.basename(path))[0]
    for k in range(per):
        img = crop(pano, rng.uniform(-math.pi, math.pi), rng.uniform(-0.35, 0.25), rng.uniform(50, 80), size)
        ldr = (filmic(img * exposure * rng.uniform(0.6, 1.6)) * 255 + 0.5).astype(np.uint8)
        cv2.imwrite(os.path.join(out, f"{base}_{k:02d}.png"), ldr[..., ::-1])
        n += 1
print("crops", n)
