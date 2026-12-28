"""HD textures for the Vita out of the player's own game (finding 299): what DHD_TEXTURE_DUMP wrote (<name>.tex), made two or four times
larger by Real-ESRGAN, as <name>.p8: 256 colours and a byte a pixel, with every smaller level, so that the console only reads them.
The pictures come from the game: they stay out of the repository and of the package.

python port/vita/make_textures.py DUMP OUT --model RealESRGAN_x4plus.pth     (needs torch, numpy, Pillow and scipy)

The file: "DHP8", width, height, levels (32 bits each), 256 colours (RGBA, alpha in GS units: 128 opaque), the levels one after the other."""
import argparse, struct
from pathlib import Path
import numpy as np
import torch
import torch.nn as nn
import torch.nn.functional as F
from PIL import Image
from scipy import ndimage

DEVICE = 'mps' if torch.backends.mps.is_available() else 'cuda' if torch.cuda.is_available() else 'cpu'
PAD = 16


class Dense(nn.Module):
    def __init__(self):
        super().__init__()
        for i in range(5):
            setattr(self, f'conv{i + 1}', nn.Conv2d(64 + 32 * i, 32 if i < 4 else 64, 3, 1, 1))

    def forward(self, x):
        all = [x]
        for i in range(4):
            all.append(F.leaky_relu(getattr(self, f'conv{i + 1}')(torch.cat(all, 1)), 0.2))
        return self.conv5(torch.cat(all, 1)) * 0.2 + x


class Block(nn.Module):
    def __init__(self):
        super().__init__()
        self.rdb1, self.rdb2, self.rdb3 = Dense(), Dense(), Dense()

    def forward(self, x):
        return self.rdb3(self.rdb2(self.rdb1(x))) * 0.2 + x


class Net(nn.Module):
    """Real-ESRGAN's x4plus network (RRDBNet; BSD-3-Clause, Xintao Wang), as its weights name it."""
    def __init__(self):
        super().__init__()
        self.conv_first = nn.Conv2d(3, 64, 3, 1, 1)
        self.body = nn.Sequential(*[Block() for _ in range(23)])
        for name in ('conv_body', 'conv_up1', 'conv_up2', 'conv_hr'):
            setattr(self, name, nn.Conv2d(64, 64, 3, 1, 1))
        self.conv_last = nn.Conv2d(64, 3, 3, 1, 1)

    def forward(self, x):
        x = self.conv_first(x)
        x = x + self.conv_body(self.body(x))
        for up in (self.conv_up1, self.conv_up2):
            x = F.leaky_relu(up(F.interpolate(x, scale_factor=2, mode='nearest')), 0.2)
        return self.conv_last(F.leaky_relu(self.conv_hr(x), 0.2))


def repeats(rgb, axis):
    """Whether the picture goes on at its other side: the step across is like those inside."""
    a = np.moveaxis(rgb.astype(float), axis, 0)
    steps = np.abs(np.diff(a, axis=0)).mean(axis=(1, 2))
    return np.abs(a[0] - a[-1]).mean() <= 2 * steps.mean() + 2


def padded(a, wraps):
    for axis in (0, 1):
        side = [(0, 0)] * a.ndim
        side[axis] = (PAD, PAD)
        a = np.pad(a, side, mode='wrap' if wraps[axis] else 'edge')
    return a


def resized(a, w, h):
    """Each channel on its own (float), with Lanczos."""
    return np.stack([np.asarray(Image.fromarray(a[..., i].astype(np.float32), 'F').resize((w, h), Image.LANCZOS)) for i in range(a.shape[2])], 2)


def larger(net, rgba, by):
    h, w = rgba.shape[:2]
    rgb, alpha = rgba[..., :3], rgba[..., 3:].astype(np.float32)
    if alpha.min() < 8 < alpha.max():   # the colour that nobody sees would come in at a leaf's edge: the nearest seen one
        far, near = ndimage.distance_transform_edt(alpha[..., 0] < 8, return_indices=True)
        rgb = np.where((far < 4)[..., None], rgb[near[0], near[1]], rgb)   # further off as it was: some draws show it
    wraps = [repeats(rgba, 0), repeats(rgba, 1)]
    small = padded(rgb, wraps).astype(np.float32)
    H, W = small.shape[:2]
    with torch.no_grad():
        x = torch.from_numpy(small / 255).permute(2, 0, 1)[None].to(DEVICE)
        big = net(x)[0].permute(1, 2, 0).clamp(0, 1).cpu().numpy() * 255
    big = resized(big, W * by, H * by) if by != 4 else big
    for _ in range(2):   # made small again it is the game's own picture: its colours and grain stay
        big = big + 0.8 * resized(small - resized(big, W, H), W * by, H * by)
    a = resized(padded(alpha, wraps), W * by, H * by)
    if np.mean((alpha < 8) | (alpha > 120)) > 0.9 and alpha.min() < 8 < alpha.max():
        a = (a - 64) * 2 + 64   # a cut-out: a crisp edge
    out = np.concatenate([big, a], 2)[PAD * by:-PAD * by, PAD * by:-PAD * by]
    out[..., :3] = out[..., :3].clip(0, 255)
    out[..., 3] = out[..., 3].clip(alpha.min(), alpha.max())
    return out


def levels_of(a):
    """The picture and its halves down to a side of 8; a colour counts as much as its alpha."""
    all = [a]
    while min(all[-1].shape[:2]) >= 16:
        b = all[-1]
        q = np.stack([b[0::2, 0::2], b[1::2, 0::2], b[0::2, 1::2], b[1::2, 1::2]])
        weight = q[..., 3:] + 1e-3
        all.append(np.concatenate([(q[..., :3] * weight).sum(0) / weight.sum(0), q[..., 3:].mean(0)], 2))
    return all


def indexed(all):
    """The 256 colours of all the levels (k-means) and each level's bytes."""
    points = torch.from_numpy(np.concatenate([l.reshape(-1, 4) for l in all])).float().to(DEVICE)
    points[:, 3] *= 2
    some = points[torch.randperm(len(points), generator=torch.Generator().manual_seed(1))[:32768].to(DEVICE)]
    centres = some[:256].clone() if len(some) >= 256 else some
    for _ in range(24):
        at = torch.cdist(some, centres).argmin(1)
        count = torch.zeros(len(centres), device=DEVICE).index_add_(0, at, torch.ones(len(some), device=DEVICE))
        sums = torch.zeros_like(centres).index_add_(0, at, some)
        fresh = sums / count.clamp(min=1)[:, None]
        far = torch.cdist(some, centres).min(1).values
        empty = (count == 0).nonzero()[:, 0]
        if len(empty):
            fresh[empty] = some[far.topk(len(empty)).indices]
        centres = fresh
    palette = centres.clone()
    palette[:, 3] /= 2
    palette = palette.round().clamp(0, 255).byte().cpu().numpy()
    at = torch.cat([torch.cdist(p, centres).argmin(1) for p in points.split(65536)]).byte().cpu().numpy()
    return palette, at


def main():
    p = argparse.ArgumentParser(description=__doc__.split('\n\n')[0])
    p.add_argument('dump', type=Path)
    p.add_argument('out', type=Path)
    p.add_argument('--model', type=Path, required=True)
    p.add_argument('--png', type=Path, help='a folder for before and after, to look at')
    a = p.parse_args()
    net = Net()
    net.load_state_dict(torch.load(a.model, map_location='cpu', weights_only=True)['params_ema'])
    net = net.eval().to(DEVICE)
    a.out.mkdir(parents=True, exist_ok=True)
    made = size = 0
    for file in sorted(a.dump.glob('*.tex')):
        to = a.out / (file.stem + '.p8')
        data = file.read_bytes()
        w, h = struct.unpack_from('<II', data)
        psm = int(file.stem.split('-')[-1], 16) & 63
        if to.exists() or max(w, h) > 256 or min(w, h) < 16 or psm in (0x24, 0x2C):   # the menus' font has its own (font_sharp.c)
            continue
        rgba = np.frombuffer(data, np.uint8, w * h * 4, 8).reshape(h, w, 4)
        if rgba.reshape(-1, 4).max(0).astype(int).max() == 0 or (np.ptp(rgba[..., :3]) < 4 and np.ptp(rgba[..., 3]) < 4):
            continue
        big = larger(net, rgba, 4 if max(w, h) <= 64 else 2)
        all = levels_of(big)
        palette, bytes_ = indexed(all)
        palette = np.concatenate([palette, np.zeros((256 - len(palette), 4), np.uint8)])
        to.write_bytes(struct.pack('<4sIII', b'DHP8', big.shape[1], big.shape[0], len(all)) + palette.tobytes() + bytes_.tobytes())
        made += 1; size += to.stat().st_size
        if a.png:
            a.png.mkdir(parents=True, exist_ok=True)
            seen = palette[bytes_[:big.shape[0] * big.shape[1]]].reshape(big.shape)[..., :3]
            before = Image.fromarray(rgba[..., :3]).resize((big.shape[1], big.shape[0]), Image.BILINEAR)
            both = Image.new('RGB', (big.shape[1] * 2, big.shape[0]))
            both.paste(before, (0, 0)); both.paste(Image.fromarray(seen), (big.shape[1], 0))
            both.save(a.png / (file.stem + '.png'))
    print(f'{made} textures made, {size / 1e6:.1f} MB')


if __name__ == '__main__':
    main()
