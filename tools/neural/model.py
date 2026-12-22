"""Neural appearance enhancer of the RTX Remix Linux port (stage 9 study; independent work, not DLSS).

One-step generator, run once per frame after conventional path tracing:
  inputs   rendered frame (sRGB), G-buffer (albedo, world normal, log depth: 7 channels) and the
           previous enhanced frame warped to the current one with the runtime's motion vectors
  output   rendered frame + learned residual (bounded), so the result stays tied to the render
Structure: a small U-Net on the colour path; a G-buffer encoder produces per-scale scale/shift
(FiLM / spatially adaptive modulation, the idea of Richter et al. 2021, EPE) so that changes follow
materials and geometry instead of image statistics alone.
Discriminator: patch discriminator (hinge loss) trained to tell real CC0 photographs from enhanced
renders: the learned appearance prior is what makes the enhancer generative (not a fixed filter)."""
import torch
import torch.nn as nn
import torch.nn.functional as F


def warp(img, mv):
    """Backward warp: mv (pixels, current -> previous) gives where each pixel was in the previous frame."""
    n, _, h, w = img.shape
    ys, xs = torch.meshgrid(torch.arange(h, device=img.device), torch.arange(w, device=img.device), indexing="ij")
    gx = (xs[None] + mv[:, 0]) / (w - 1) * 2 - 1
    gy = (ys[None] + mv[:, 1]) / (h - 1) * 2 - 1
    return F.grid_sample(img, torch.stack([gx, gy], -1), mode="bilinear", padding_mode="border", align_corners=True)


class GBufferEncoder(nn.Module):
    def __init__(self, cin, widths):
        super().__init__()
        self.stages = nn.ModuleList()
        c = cin
        for w in widths:
            self.stages.append(nn.Sequential(nn.Conv2d(c, w, 3, padding=1), nn.LeakyReLU(0.2), nn.Conv2d(w, 2 * w, 3, padding=1)))
            c = w * 2
        self.widths = widths

    def forward(self, g):
        mods = []
        x = g
        for i, stage in enumerate(self.stages):
            if i:
                x = F.avg_pool2d(x, 2)
            y = stage(x)
            scale, shift = y.chunk(2, 1)
            mods.append((scale, shift))
            x = y
        return mods


class Block(nn.Module):
    def __init__(self, cin, cout):
        super().__init__()
        self.c1 = nn.Conv2d(cin, cout, 3, padding=1)
        self.c2 = nn.Conv2d(cout, cout, 3, padding=1)
        self.norm = nn.InstanceNorm2d(cout, affine=False)

    def forward(self, x, mod):
        y = F.leaky_relu(self.c1(x), 0.2)
        y = self.norm(self.c2(y))
        scale, shift = mod
        return F.leaky_relu(y * (1 + scale) + shift, 0.2)


class Enhancer(nn.Module):
    def __init__(self, widths=(32, 64, 96), max_residual=0.35):
        super().__init__()
        self.enc_g = GBufferEncoder(7, widths)
        self.down = nn.ModuleList()
        c = 3 + 3  # frame + warped previous output
        for w in widths:
            self.down.append(Block(c, w))
            c = w
        self.up = nn.ModuleList()
        for i in range(len(widths) - 1, 0, -1):
            self.up.append(Block(widths[i] + widths[i - 1], widths[i - 1]))
        self.out = nn.Conv2d(widths[0], 3, 3, padding=1)
        self.max_residual = max_residual

    def forward(self, frame, gbuf, prev_warped):
        mods = self.enc_g(gbuf)
        x = torch.cat([frame, prev_warped], 1)
        skips = []
        for i, blk in enumerate(self.down):
            if i:
                x = F.avg_pool2d(x, 2)
            x = blk(x, mods[i])
            skips.append(x)
        for j, blk in enumerate(self.up):
            i = len(self.down) - 2 - j
            x = F.interpolate(x, size=skips[i].shape[-2:], mode="bilinear", align_corners=False)
            x = blk(torch.cat([x, skips[i]], 1), mods[i])
        res = torch.tanh(self.out(x)) * self.max_residual
        return (frame + res).clamp(0, 1)


class PatchDiscriminator(nn.Module):
    def __init__(self, width=64):
        super().__init__()
        sn = nn.utils.spectral_norm
        self.net = nn.Sequential(
            sn(nn.Conv2d(3, width, 4, 2, 1)), nn.LeakyReLU(0.2),
            sn(nn.Conv2d(width, width * 2, 4, 2, 1)), nn.LeakyReLU(0.2),
            sn(nn.Conv2d(width * 2, width * 4, 4, 2, 1)), nn.LeakyReLU(0.2),
            sn(nn.Conv2d(width * 4, width * 4, 3, 1, 1)), nn.LeakyReLU(0.2),
            sn(nn.Conv2d(width * 4, 1, 3, 1, 1)))

    def forward(self, x):
        return self.net(x * 2 - 1)
