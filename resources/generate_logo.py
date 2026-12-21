#!/usr/bin/env python3
"""Generate the LazyCoder brand mark (entangled photon-pair arcs) everywhere.

One parametric design, rendered to:
  logo.svg            black silhouette (transparent) -> app brand icon, tinted by Qt
  loading-mark.svg    Qt-safe white variant -> boot overlay mask
  app-icon.svg        tile variant (black rounded square) -> hicolor scalable icon
  app.png             512 tile (black + white arcs) -> window icon / hicolor
  mark.png            512 transparent white mark      -> sidebar / auth brand
  brand/*             white website kit (svg, favicon, png sizes)

Run: python3 resources/generate_logo.py   (requires Pillow)
"""
import math
import os

from PIL import Image, ImageChops, ImageDraw, ImageFilter

HERE = os.path.dirname(os.path.abspath(__file__))
SIZE = 512
CENTER = SIZE / 2.0
R0 = 160.0            # arc centreline radius
WMAX = 104.0          # max arc thickness
SWEEP = 132.0         # degrees per arc (two 48-degree gaps)
START_A = -68.0       # degrees, screen coords (y down): top-right tip of arc A
SEGMENTS = 72


def arc_points(start_deg, width_scale=1.0):
    """(outer, inner) point lists for one tapered crescent arc."""
    outer, inner = [], []
    for i in range(SEGMENTS + 1):
        t = i / SEGMENTS
        theta = math.radians(start_deg - SWEEP * t)
        w = WMAX * width_scale * (math.sin(math.pi * t) ** 0.55)
        ro, ri = R0 + w / 2.0, R0 - w / 2.0
        outer.append((CENTER + ro * math.cos(theta), CENTER + ro * math.sin(theta)))
        inner.append((CENTER + ri * math.cos(theta), CENTER + ri * math.sin(theta)))
    return outer, inner


def arc_polygon(start_deg, width_scale=1.0):
    outer, inner = arc_points(start_deg, width_scale)
    return outer + inner[::-1]


def knot_point(start_deg, t=0.42):
    theta = math.radians(start_deg - SWEEP * t)
    return (CENTER + R0 * math.cos(theta), CENTER + R0 * math.sin(theta))


def svg_path(start_deg, width_scale=1.0):
    pts = arc_polygon(start_deg, width_scale)
    d = "M" + "L".join(f"{x:.1f} {y:.1f}" for x, y in pts) + "Z"
    return d


def render_arcs(scale=4, with_grain=True):
    """Render the transparent mark at scale*512 with glow layers (PIL)."""
    s = SIZE * scale

    def poly(start_deg, width_scale=1.0):
        return [(x * scale, y * scale) for x, y in arc_polygon(start_deg, width_scale)]

    img = Image.new("RGBA", (s, s), (0, 0, 0, 0))

    # Wide halo.
    halo = Image.new("RGBA", (s, s), (0, 0, 0, 0))
    hd = ImageDraw.Draw(halo)
    for start in (START_A, START_A - 180.0):
        hd.polygon(poly(start, 1.12), fill=(167, 139, 250, 165))
    halo = halo.filter(ImageFilter.GaussianBlur(34 * scale))
    img = Image.alpha_composite(img, halo)

    # Body.
    body = Image.new("RGBA", (s, s), (0, 0, 0, 0))
    bd = ImageDraw.Draw(body)
    for start in (START_A, START_A - 180.0):
        bd.polygon(poly(start), fill=(124, 58, 237, 245))
    body = body.filter(ImageFilter.GaussianBlur(7 * scale))
    img = Image.alpha_composite(img, body)

    # Bright core.
    core = Image.new("RGBA", (s, s), (0, 0, 0, 0))
    cd = ImageDraw.Draw(core)
    for start in (START_A, START_A - 180.0):
        cd.polygon(poly(start, 0.66), fill=(237, 233, 254, 125))
    core = core.filter(ImageFilter.GaussianBlur(9 * scale))
    img = Image.alpha_composite(img, core)

    # Bright knots where each arc is thickest.
    knots = Image.new("RGBA", (s, s), (0, 0, 0, 0))
    kd = ImageDraw.Draw(knots)
    for start in (START_A, START_A - 180.0):
        kx, ky = knot_point(start)
        r = 58 * scale
        kd.ellipse([kx * scale - r, ky * scale - r, kx * scale + r, ky * scale + r],
                   fill=(221, 214, 254, 115))
    knots = knots.filter(ImageFilter.GaussianBlur(18 * scale))
    img = Image.alpha_composite(img, knots)

    if with_grain:
        # Photon grain clipped to the arc silhouette.
        mask = Image.new("L", (s, s), 0)
        md = ImageDraw.Draw(mask)
        for start in (START_A, START_A - 180.0):
            md.polygon(poly(start), fill=255)
        mask = mask.filter(ImageFilter.GaussianBlur(2 * scale))
        noise = Image.effect_noise((s, s), 34).convert("RGBA")
        noise.putalpha(mask.point(lambda a: int(a * 0.32)))
        img = Image.alpha_composite(img, noise)

    return img.resize((SIZE, SIZE), Image.LANCZOS)


def save_tile(path, mark_rgba):
    tile = Image.new("RGBA", (SIZE, SIZE), (0, 0, 0, 0))
    td = ImageDraw.Draw(tile)
    td.rounded_rectangle([2, 2, SIZE - 3, SIZE - 3], radius=114, fill=(0, 0, 0, 255))
    tile = Image.alpha_composite(tile, mark_rgba)
    tile.save(path)
    return tile


def render_arcs_white(scale=4, with_grain=True):
    """Render the transparent mark in white (same geometry, monochrome)."""
    s = SIZE * scale

    def poly(start_deg, width_scale=1.0):
        return [(x * scale, y * scale) for x, y in arc_polygon(start_deg, width_scale)]

    img = Image.new("RGBA", (s, s), (0, 0, 0, 0))

    # Wide halo (soft white glow).
    halo = Image.new("RGBA", (s, s), (0, 0, 0, 0))
    hd = ImageDraw.Draw(halo)
    for start in (START_A, START_A - 180.0):
        hd.polygon(poly(start, 1.12), fill=(255, 255, 255, 140))
    halo = halo.filter(ImageFilter.GaussianBlur(34 * scale))
    img = Image.alpha_composite(img, halo)

    # Body (white).
    body = Image.new("RGBA", (s, s), (0, 0, 0, 0))
    bd = ImageDraw.Draw(body)
    for start in (START_A, START_A - 180.0):
        bd.polygon(poly(start), fill=(255, 255, 255, 245))
    body = body.filter(ImageFilter.GaussianBlur(7 * scale))
    img = Image.alpha_composite(img, body)

    # Bright core (near-white).
    core = Image.new("RGBA", (s, s), (0, 0, 0, 0))
    cd = ImageDraw.Draw(core)
    for start in (START_A, START_A - 180.0):
        cd.polygon(poly(start, 0.66), fill=(255, 255, 255, 160))
    core = core.filter(ImageFilter.GaussianBlur(9 * scale))
    img = Image.alpha_composite(img, core)

    # Bright knots where each arc is thickest.
    knots = Image.new("RGBA", (s, s), (0, 0, 0, 0))
    kd = ImageDraw.Draw(knots)
    for start in (START_A, START_A - 180.0):
        kx, ky = knot_point(start)
        r = 58 * scale
        kd.ellipse([kx * scale - r, ky * scale - r, kx * scale + r, ky * scale + r],
                   fill=(255, 255, 255, 150))
    knots = knots.filter(ImageFilter.GaussianBlur(18 * scale))
    img = Image.alpha_composite(img, knots)

    if with_grain:
        # Photon grain clipped to the arc silhouette.
        mask = Image.new("L", (s, s), 0)
        md = ImageDraw.Draw(mask)
        for start in (START_A, START_A - 180.0):
            md.polygon(poly(start), fill=255)
        mask = mask.filter(ImageFilter.GaussianBlur(2 * scale))
        noise = Image.effect_noise((s, s), 34).convert("RGBA")
        noise.putalpha(mask.point(lambda a: int(a * 0.32)))
        img = Image.alpha_composite(img, noise)

    return img.resize((SIZE, SIZE), Image.LANCZOS)


def svg_master():
    ka, kb = knot_point(START_A), knot_point(START_A - 180.0)
    pa, pb = svg_path(START_A), svg_path(START_A - 180.0)
    ca, cb = svg_path(START_A, 0.66), svg_path(START_A - 180.0, 0.66)
    return f'''<svg xmlns="http://www.w3.org/2000/svg" viewBox="0 0 512 512" role="img" aria-label="LazyCoder">
  <title>LazyCoder</title>
  <desc>Two entangled photon arcs: a pair of luminous crescents in 180-degree rotational symmetry.</desc>
  <defs>
    <radialGradient id="knotA" gradientUnits="userSpaceOnUse" cx="{ka[0]:.1f}" cy="{ka[1]:.1f}" r="210">
      <stop offset="0" stop-color="#ffffff"/>
      <stop offset="0.38" stop-color="#ede9fe"/>
      <stop offset="0.72" stop-color="#a78bfa"/>
      <stop offset="1" stop-color="#7c3aed"/>
    </radialGradient>
    <radialGradient id="knotB" gradientUnits="userSpaceOnUse" cx="{kb[0]:.1f}" cy="{kb[1]:.1f}" r="210">
      <stop offset="0" stop-color="#ffffff"/>
      <stop offset="0.38" stop-color="#ede9fe"/>
      <stop offset="0.72" stop-color="#a78bfa"/>
      <stop offset="1" stop-color="#7c3aed"/>
    </radialGradient>
    <filter id="blur26" x="-60%" y="-60%" width="220%" height="220%"><feGaussianBlur stdDeviation="34"/></filter>
    <filter id="blur14" x="-60%" y="-60%" width="220%" height="220%"><feGaussianBlur stdDeviation="18"/></filter>
    <filter id="blur5" x="-60%" y="-60%" width="220%" height="220%"><feGaussianBlur stdDeviation="9"/></filter>
    <filter id="blur2" x="-60%" y="-60%" width="220%" height="220%"><feGaussianBlur stdDeviation="7"/></filter>
    <filter id="grain"><feTurbulence type="fractalNoise" baseFrequency="0.8" numOctaves="2" stitchTiles="stitch" result="n"/><feColorMatrix in="n" type="saturate" values="0"/></filter>
    <mask id="arcs">
      <path d="{pa}" fill="#ffffff"/>
      <path d="{pb}" fill="#ffffff"/>
    </mask>
  </defs>
  <g filter="url(#blur26)" opacity="0.55" fill="#a78bfa">
    <path d="{pa}"/>
    <path d="{pb}"/>
  </g>
  <g filter="url(#blur2)">
    <path d="{pa}" fill="url(#knotA)"/>
    <path d="{pb}" fill="url(#knotB)"/>
  </g>
  <g filter="url(#blur5)" opacity="0.55" fill="#c4b5fd">
    <path d="{ca}"/>
    <path d="{cb}"/>
  </g>
  <g filter="url(#blur14)" opacity="0.5" fill="#ede9fe">
    <circle cx="{ka[0]:.1f}" cy="{ka[1]:.1f}" r="58"/>
    <circle cx="{kb[0]:.1f}" cy="{kb[1]:.1f}" r="58"/>
  </g>
  <rect width="512" height="512" filter="url(#grain)" opacity="0.16" mask="url(#arcs)"/>
</svg>
'''


def svg_qt_safe():
    """Boot-overlay variant: alpha silhouette only (Qt SVG + DestinationIn tint)."""
    pa, pb = svg_path(START_A), svg_path(START_A - 180.0)
    ca, cb = svg_path(START_A, 0.66), svg_path(START_A - 180.0, 0.66)
    return f'''<svg xmlns="http://www.w3.org/2000/svg" viewBox="0 0 512 512">
  <defs>
    <filter id="b26" x="-60%" y="-60%" width="220%" height="220%"><feGaussianBlur stdDeviation="34"/></filter>
    <filter id="b5" x="-60%" y="-60%" width="220%" height="220%"><feGaussianBlur stdDeviation="9"/></filter>
    <filter id="b2" x="-60%" y="-60%" width="220%" height="220%"><feGaussianBlur stdDeviation="7"/></filter>
  </defs>
  <g filter="url(#b26)" opacity="0.55" fill="#ffffff"><path d="{pa}"/><path d="{pb}"/></g>
  <g filter="url(#b2)" fill="#ffffff"><path d="{pa}"/><path d="{pb}"/></g>
  <g filter="url(#b5)" fill="#ffffff"><path d="{ca}"/><path d="{cb}"/></g>
</svg>
'''


def svg_mark_black():
    """Transparent black silhouette for brandIconPixmap's black->foreground tint."""
    pa, pb = svg_path(START_A), svg_path(START_A - 180.0)
    ca, cb = svg_path(START_A, 0.66), svg_path(START_A - 180.0, 0.66)
    return f'''<svg xmlns="http://www.w3.org/2000/svg" viewBox="0 0 512 512">
  <defs>
    <filter id="b26" x="-60%" y="-60%" width="220%" height="220%"><feGaussianBlur stdDeviation="34"/></filter>
    <filter id="b5" x="-60%" y="-60%" width="220%" height="220%"><feGaussianBlur stdDeviation="9"/></filter>
    <filter id="b2" x="-60%" y="-60%" width="220%" height="220%"><feGaussianBlur stdDeviation="7"/></filter>
  </defs>
  <g filter="url(#b26)" opacity="0.55" fill="#000000"><path d="{pa}"/><path d="{pb}"/></g>
  <g filter="url(#b2)" fill="#000000"><path d="{pa}"/><path d="{pb}"/></g>
  <g filter="url(#b5)" fill="#000000"><path d="{ca}"/><path d="{cb}"/></g>
</svg>
'''


def svg_tile():
    ka, kb = knot_point(START_A), knot_point(START_A - 180.0)
    pa, pb = svg_path(START_A), svg_path(START_A - 180.0)
    ca, cb = svg_path(START_A, 0.66), svg_path(START_A - 180.0, 0.66)
    return f'''<svg xmlns="http://www.w3.org/2000/svg" viewBox="0 0 512 512" role="img" aria-label="LazyCoder">
  <defs>
    <radialGradient id="knotA" gradientUnits="userSpaceOnUse" cx="{ka[0]:.1f}" cy="{ka[1]:.1f}" r="210">
      <stop offset="0" stop-color="#ffffff"/><stop offset="0.5" stop-color="#f2f2f2"/><stop offset="1" stop-color="#bdbdbd"/>
    </radialGradient>
    <radialGradient id="knotB" gradientUnits="userSpaceOnUse" cx="{kb[0]:.1f}" cy="{kb[1]:.1f}" r="210">
      <stop offset="0" stop-color="#ffffff"/><stop offset="0.5" stop-color="#f2f2f2"/><stop offset="1" stop-color="#bdbdbd"/>
    </radialGradient>
    <filter id="blur26" x="-60%" y="-60%" width="220%" height="220%"><feGaussianBlur stdDeviation="34"/></filter>
    <filter id="blur14" x="-60%" y="-60%" width="220%" height="220%"><feGaussianBlur stdDeviation="18"/></filter>
    <filter id="blur5" x="-60%" y="-60%" width="220%" height="220%"><feGaussianBlur stdDeviation="9"/></filter>
    <filter id="blur2" x="-60%" y="-60%" width="220%" height="220%"><feGaussianBlur stdDeviation="7"/></filter>
    <clipPath id="tile"><rect x="2" y="2" width="508" height="508" rx="114"/></clipPath>
  </defs>
  <rect x="2" y="2" width="508" height="508" rx="114" fill="#000000"/>
  <g clip-path="url(#tile)">
    <g filter="url(#blur26)" opacity="0.55" fill="#ffffff"><path d="{pa}"/><path d="{pb}"/></g>
    <g filter="url(#blur2)"><path d="{pa}" fill="url(#knotA)"/><path d="{pb}" fill="url(#knotB)"/></g>
    <g filter="url(#blur5)" opacity="0.55" fill="#ffffff"><path d="{ca}"/><path d="{cb}"/></g>
    <g filter="url(#blur14)" opacity="0.5" fill="#ffffff">
      <circle cx="{ka[0]:.1f}" cy="{ka[1]:.1f}" r="58"/><circle cx="{kb[0]:.1f}" cy="{kb[1]:.1f}" r="58"/>
    </g>
  </g>
</svg>
'''


def main():
    brand = os.path.join(HERE, "brand")
    os.makedirs(brand, exist_ok=True)

    master = svg_mark_black()
    for name in ("logo.svg",):
        with open(os.path.join(HERE, name), "w") as fh:
            fh.write(master)
    for name in ("brand/logo.svg", "brand/favicon.svg"):
        with open(os.path.join(HERE, name), "w") as fh:
            fh.write(svg_qt_safe())
    with open(os.path.join(HERE, "loading-mark.svg"), "w") as fh:
        fh.write(svg_qt_safe())
    with open(os.path.join(HERE, "app-icon.svg"), "w") as fh:
        fh.write(svg_tile())

    mark = render_arcs_white()
    mark.save(os.path.join(HERE, "mark.png"))
    mark.save(os.path.join(brand, "logo-512.png"))
    # Tiled app icon: white arcs on a black tile (brand app icon).
    white_mark = render_arcs_white()
    tile = save_tile(os.path.join(HERE, "app.png"), white_mark)
    tile.save(os.path.join(brand, "app-icon-512.png"))
    for px in (180, 32, 16):
        mark.resize((px, px), Image.LANCZOS).save(os.path.join(brand, f"logo-{px}.png"))
    print("logo assets written to", HERE)


if __name__ == "__main__":
    main()
