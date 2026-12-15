"""Bake pale refrozen lake ice and windblown snow from native 4K CC0 materials."""
import numpy as np
from PIL import Image, ImageFilter


def source_maps():
    return ("Ice002_4K-JPG_Color.jpg", "Ice002_4K-JPG_NormalDX.jpg",
            "Ice002_4K-JPG_Roughness.jpg", "snow_02_diff_4k.jpg", "snow_02_nor_dx_4k.jpg")


def periodic_blur(gray, radius):
    # Work at low resolution and wrap the filter across all four texture edges.
    small = np.asarray(gray.resize((512, 512), Image.Resampling.LANCZOS))
    border = 3 * radius
    wrap = Image.fromarray(np.pad(small, border, mode="wrap")).filter(ImageFilter.GaussianBlur(radius))
    return wrap.crop((border, border, border+512, border+512)).resize(gray.size, Image.Resampling.BICUBIC)


def bake(folder, out, texconv, compress):
    color, ice_norm, rough, snow, snow_norm = [Image.open(folder/n) for n in source_maps()]
    if any(im.size != (4096, 4096) for im in (color, ice_norm, rough, snow, snow_norm)):
        raise ValueError("The lake material requires the original 4K maps")
    gray = color.convert("L")
    snow = snow.convert("L")
    # Remove the large basins in the source scans before mixing their crystal
    # detail. A dark basin in the diffuse or gloss reads as a landmark at every
    # repeat, even if most of the surrounding surface is white.
    rough = rough.convert("L")
    ice_mean, snow_mean, rough_mean = (periodic_blur(im, 3) for im in (gray, snow, rough))
    normal_means = [tuple(periodic_blur(ch, 3) for ch in im.split()[:2])
                    for im in (ice_norm, snow_norm)]
    w,h = color.size
    diffuse = Image.new("RGB", (w,h))
    normals = Image.new("RGBA", (w,h))
    for y in range(0,h,128):
        box = (0,y,w,min(h,y+128))
        def channel(im):
            return np.asarray(im.crop(box), dtype=np.float32)
        grain = channel(gray) - channel(ice_mean)
        frost = channel(snow) - channel(snow_mean)
        rough_detail = channel(rough) - channel(rough_mean)
        value = np.clip(196 + grain*.32 + frost*.72, 164, 222)
        rgb = np.stack((value, value+1, value+2), axis=-1)
        diffuse.paste(Image.fromarray(np.rint(rgb).astype(np.uint8)), box[:2])

        # Broad bands of tilted normals or glossy patches reintroduce the same
        # dark marks when the sun moves. Keep the faceted response at grain scale.
        xy = np.zeros((*grain.shape, 2), dtype=np.float32)
        for normal, mean, weight in zip((ice_norm, snow_norm), normal_means, (.48, .28)):
            xy += (channel(normal)[..., :2] - np.stack([channel(c) for c in mean], axis=-1)) * (weight/127.5)
        normal = np.concatenate((xy, np.ones_like(xy[..., :1])), axis=-1)
        normal /= np.linalg.norm(normal, axis=2, keepdims=True)
        gloss = np.clip(65 - rough_detail*.54 - frost*.35, 42, 90)
        rgba = np.concatenate(((normal+1)*127.5, gloss[...,None]),axis=2)
        normals.paste(Image.fromarray(np.uint8(np.clip(rgba,0,255))),box[:2])
    compress(diffuse, "ice_clear_d", "BC7_UNORM_SRGB", texconv, out)
    compress(normals, "ice_clear_n", "BC7_UNORM", texconv, out)
