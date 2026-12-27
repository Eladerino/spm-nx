"""Builds the per-controller button prompt textures (UserData/button_icons/<xbox|playstation|nintendo>).

Each Wii Remote button picture in the game (1, 2, A, +, -, 1+2, the "Use Tippi" remote) is redrawn with the matching
controller button from Kenney's Input Prompts (CC0, tools/button-art), set in the game's own black button ring, on
top of the HD texture pack's artwork, and saved at the pack's 4x size under the game texture's own name. Also writes
controller.png (the Controls screen picture) and remote/ (the Controls screen's 3D Wii Remote, made transparent).
The game picks the set for the controller in use (aurora texture_replacement.cpp, virtual_remote.cpp).

    python tools/make-button-icons.py [--src <8x PNG pack Interface folder>] [--out Play/UserData/button_icons]
    python tools/make-button-icons.py --composite [--out <dir>]
        Only the runtime compositor's overlays (nintendo composite/): one transparent PNG per
        disc/face prompt texture holding just the new button art at the texture's own size, plus
        composite.txt. The game draws each overlay over the texture it already has (its own, or
        the HD pack's replacement), so those prompts need no pack artwork to ship. --clean emits
        these too; this mode is for generating them on their own.
    python tools/make-button-icons.py --clean [--out <dir>]
        Only the Switch package's set: the nintendo files that come from the vendored CC0 art alone
        (controller.png, ui/, panel.txt, the sideways boot texture), plus the Controls screen's
        marker textures as transparent files (a marker only reports that the game drew it; the
        Controls panel draws the labels itself), and the prompt texture whose picture is drawn
        from scratch: the shake icon (the text-box glyphs ride the compositor like the discs).
        No HD pack is needed and the composites into the pack's artwork are never made in this mode.
Needs ImageMagick (magick) to render the SVGs.
"""
import argparse
import os
import shutil
import subprocess
import sys
import tempfile

from PIL import Image, ImageChops, ImageDraw, ImageFilter

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
ART = os.path.join(ROOT, "tools", "button-art")

# Wii button -> Kenney SVG per style (tools/button-art/<style>/<name>.svg), following the default controls.
# Nintendo pads keep the game's own + and - (the same symbols).
STYLES = {
    "xbox": {"2": "xbox_button_color_a", "1": "xbox_button_color_b", "A": "xbox_button_color_y",
             "+": "xbox_button_menu", "-": "xbox_button_view", "stick": "xbox_stick_r", "stick_l": "xbox_stick_l", "shake": "xbox_rb",
             "controller": "controller_xboxseries"},
    "playstation": {"2": "playstation_button_color_cross", "1": "playstation_button_color_circle",
                    "A": "playstation_button_color_triangle", "+": "playstation5_button_options",
                    "-": "playstation5_button_create", "stick": "playstation_stick_r", "stick_l": "playstation_stick_l", "shake": "playstation_trigger_r1",
                    "controller": "controller_playstation5"},
    "nintendo": {"2": "switch_button_b", "1": "switch_button_x", "A": "switch_button_y", "stick": "switch_stick_r", "stick_l": "switch_stick_l", "shake": "switch_button_r",
                 "controller": "controller_switch_pro"},
}

# Textures (Interface/ of the 8x pack) and where their buttons are: (button, cx, cy, search radius) in fractions of
# the width/height. "disc" = a round button with a dark ring; "glyph" = a grey symbol on white (the icons inside text
# boxes); "face" = a symbol on a 3D button's top face; "tippi" = the "Use Tippi" picture.
TEXTURES = [
    ("tex1_152x144_eba7359cd27cf8b6_5.png", "disc", [("A", 0.23, 0.207, 0.12)]),
    ("tex1_152x48_26571db98021534d_5.png", "disc", [("-", 0.848, 0.52, 0.08)]),
    ("tex1_152x48_36da3dfecc7fc2ef_5.png", "disc", [("+", 0.152, 0.50, 0.08)]),
    ("tex1_176x168_6208c1ec2d692b4f_5.png", "disc", [("2", 0.409, 0.159, 0.10)]),
    ("tex1_200x152_8394740b60e9c228_5.png", "disc", [("1", 0.24, 0.547, 0.08)]),
    ("tex1_208x48_3566a7d381dc2f35_5.png", "disc", [("1", 0.115, 0.50, 0.045), ("2", 0.321, 0.50, 0.045)]),
    ("tex1_40x40_1d6fdad80b7dcd8a_14.png", "disc", [("-", 0.5, 0.5, 0.5)]),
    ("tex1_40x40_c4a6d5884f8e8519_5.png", "plaindisc", [("1", 0.5, 0.5, 0.5)]),
    ("tex1_40x40_341c9fd2189acc61_5.png", "plaindisc", [("2", 0.5, 0.5, 0.5)]),
    # The animated press prompts (wicon.bin's ICON_BTN_1_PRESSING and
    # ICON_BTN_2_PRESSING): two stages of 16 frames each, the skirted up pose
    # and the flat pressed pose, over the same button art as the plain discs
    # above (wicon.tpl stores each pose twice under the one hash). The A pair
    # below is the same animation, already covered. Each pose is a whole
    # button, so a disc covers it outright; spots are measured per pose from
    # the art's own silhouette (the pressed pose sits lower, as the game
    # draws it), radius from the silhouette's half width like the title disc.
    ("tex1_40x40_9385da9c84917672_5.png", "disc", [("1", 0.49, 0.475, 0.45)]),
    ("tex1_40x40_7cdc488c8aac0ffe_5.png", "disc", [("1", 0.49, 0.525, 0.45)]),
    ("tex1_40x40_6b099107b1c20a06_5.png", "disc", [("2", 0.49, 0.5, 0.45)]),
    ("tex1_40x40_4cd31df78a31c8d4_5.png", "disc", [("2", 0.49, 0.537, 0.45)]),
    ("tex1_48x48_42bca1c8ab4b3dfb_5.png", "disc", [("A", 0.5, 0.5, 0.5)]),
    # The title screen's own "Press 2" disc (its title TPL instance, not the menu discs):
    # spot and radius measured from the title dump's art (opaque bbox 3,3 to 44,43 of 48).
    ("tex1_48x48_169f2321518eafa5_5.png", "disc", [("2", 0.49, 0.48, 0.44)]),
    ("tex1_40x40_21ecf92a70736554_14.png", "glyph", [("1", 0.5, 0.5, 0.5)]),
    ("tex1_40x40_db14bc3d6c7b16a5_14.png", "glyph", [("2", 0.5, 0.5, 0.5)]),
    ("tex1_40x40_e73bd2aadadde9d9_14.png", "glyph", [("A", 0.5, 0.5, 0.5)]),
    ("tex1_56x56_4986da0fff2e544e_5.png", "face", [("A", 0.507, 0.453, 0.15)]),
    ("tex1_56x56_ff3270a64a8b87b2_5.png", "face", [("A", 0.507, 0.385, 0.15)]),
    ("tex1_56x72_38dcf921a993679a_5.png", "disc", [("2", 0.504, 0.368, 0.30)]),
    ("tex1_168x136_42b4c0a037f4bbee_5.png", "tippi", [("stick", 0, 0, 0)]),
    # <icon PAD> (wicon.tpl #0), the whole remote in "Shake [remote] to recover!" and the other shake prompts (also
    # "Point"/"Tilt", rarer): the shake button instead, or a controller player can't tell what to press.
    ("tex1_96x40_61b1a30a17d36df5_5.png", "shake", [("shake", 0.5, 0.5, 0.5)]),
    ("tex1_248x184_fd844c6227d275cf_5.png", "none", []),  # the Controls screen's "Move" bubble (arrow cut only)
    ("tex1_248x200_55ef64a9d7e806f7_5.png", "none", []),
]

# Marker numbers (button_icons/<style>/marker<N>): the game reports whether these are drawn. 1 = the Controls screen's
# 3D Wii Remote (hidden): with a controller in use the game shows its own controls panel there (settings_overlay.cpp);
# 2-6 = that screen's Move, Flip, Jump, Use a Pixl, Use Tippi bubbles: the panel lists the actions the game shows.
MARKERS = {"tex1_248x184_fd844c6227d275cf_5.png": 2, "tex1_248x200_55ef64a9d7e806f7_5.png": 2,
           "tex1_152x144_eba7359cd27cf8b6_5.png": 3, "tex1_176x168_6208c1ec2d692b4f_5.png": 4,
           "tex1_200x152_8394740b60e9c228_5.png": 5, "tex1_168x136_42b4c0a037f4bbee_5.png": 6}

# Prompt textures whose render never reads the pack artwork it replaces: "glyph" paints the whole
# texture white before drawing, "shake" builds a new transparent picture, "plaindisc" redraws its
# white disc whole, so all three come out the same from a blank canvas at the pack's size. Of
# these only "shake" still ships as a finished picture in the clean set: its picture has to
# *replace* the Wii Remote pictogram (an overlay can only draw over the base, never erase it),
# so it stays a static file, correct for the default bindings. The glyphs and plaindiscs ship as
# compositor overlays instead (COMPOSITE_KINDS), so the runtime can draw their letters from the
# player's live bindings. Every other kind draws on the artwork itself (disc, face, tippi) or is
# the artwork (none), so those stay full-set only.
PROMPT_CLEAN_KINDS = ("shake",)

# Where each action's button is on the controller picture (fractions of controller.png): Move = left stick, Flip = top
# face button, Jump = bottom, Use a Pixl = the 1 button's, Use Tippi = right stick. The panel's callouts point there.
BUTTON_SPOTS = {
    "xbox": {"move": (0.267, 0.266), "flip": (0.722, 0.193), "jump": (0.722, 0.426), "pixl": (0.803, 0.31),
             "tippi": (0.58, 0.514)},
    "playstation": {"move": (0.358, 0.499), "flip": (0.792, 0.242), "jump": (0.792, 0.422), "pixl": (0.853, 0.333),
                    "tippi": (0.641, 0.499)},
    "nintendo": {"move": (0.236, 0.28), "flip": (0.682, 0.31), "jump": (0.763, 0.397), "pixl": (0.763, 0.222),
                 "tippi": (0.621, 0.513)},
}

# The Controls screen's 3D Wii Remote (its textures), hidden in every controller set; <style>/remote/ also tells the
# game to draw controller.png in its place (settings_overlay.cpp).
REMOTE_TEXTURES = [(256, 64, "ddc0097f76e8016b", 14), (256, 64, "a2fd9566973811d6", 14),   # only the remote's body:
                   (64, 32, "3b9919c664469aa9", 14), (80, 44, "c113b191224defc0", 14)]   # its button icons are used
                                                                                         # elsewhere too (issue #7)

_render_cache = {}


def render_svg(style, name, size):
    """Kenney SVG rendered to fit size x size, RGBA."""
    key = (style, name, size)
    if key not in _render_cache:
        with tempfile.TemporaryDirectory() as tmp:
            out = os.path.join(tmp, "r.png")
            subprocess.run(["magick", "-background", "none", "-density", "1200", os.path.join(ART, style, name + ".svg"),
                            "-resize", f"{size}x{size}", out], check=True)
            _render_cache[key] = Image.open(out).convert("RGBA").copy()
    return _render_cache[key]


def luma(p):
    return 0.299 * p[0] + 0.587 * p[1] + 0.114 * p[2]


def dark_bbox(img, cx, cy, r, threshold):
    """Bounding box of the dark (ring/letter) pixels in the window around (cx, cy)."""
    w, h = img.size
    px = img.load()
    x0, y0, x1, y1 = w, h, -1, -1
    for y in range(max(0, int(cy - r)), min(h, int(cy + r))):
        for x in range(max(0, int(cx - r)), min(w, int(cx + r))):
            p = px[x, y]
            if p[3] > 160 and luma(p) < threshold:
                x0, y0, x1, y1 = min(x0, x), min(y0, y), max(x1, x), max(y1, y)
    if x1 < 0:
        raise ValueError("no button found")
    return x0, y0, x1, y1


def holes(icon):
    """An icon's see-through details (a button's symbol, a controller's buttons): transparent pixels that the
    outside can't reach."""
    a = icon.getchannel("A").point(lambda v: 255 if v > 128 else 0)
    filled = a.copy()
    ImageDraw.floodfill(filled, (0, 0), 128)
    return filled.point(lambda v: 255 if v == 0 else 0)


def solid(color, mask):
    layer = Image.new("RGBA", mask.size, color)
    layer.putalpha(mask)
    return layer


# The printed letter's height as a fraction of its disc's diameter, one rule for every
# path that prints a letter (the composite discs, the plaindiscs, the text-box glyphs).
# Kenney's own letter is only about 31% of his icon, so at that share the letters read
# small next to the game's own prompt art, and B, his narrowest letter (16 wide against
# A's 20 at the same height), all but vanished in the title screen's big disc. Fitted to
# just under half the disc, every letter lands at the same size whatever its width, at
# the weight of the discs around it, with room to spare inside the ring's face (the
# face is 83% of the diameter, so the letter takes about 57% of it).
LETTER_FRACTION = 0.47

# A drawn disc sits this share of its radius below its TEXTURES spot. The spots centre a disc
# on the baked button, and the button rides high in its artwork (the falling prompt's button
# sits in the top half of a tall bubble), so a centred disc reads as perched at the top of the
# picture; the drop settles it into the art. The share is small enough that every baked letter
# in the table stays covered (the letters sit well inside their discs), and the letter is
# printed at the dropped centre, so disc and letter move together. texture_replacement.cpp
# mirrors this as kCompositeDiscDrop, so the runtime's binding-true discs sit exactly where
# the shipped ones do.
DISC_DROP = 0.185


def letter_image(style, name, height):
    """A button's letter as a mask, fitted to `height` px tall with its natural
    proportions: the icon's see-through letter (holes) cropped to its own bounds and
    scaled, so a narrow letter is not left smaller than a wide one. Rendered big and
    scaled down so the edges stay clean at the small sizes the discs print at."""
    mask = holes(render_svg(style, name, 512))
    letter = mask.crop(mask.getbbox())
    w = max(1, round(letter.width * height / letter.height))
    return letter.resize((w, max(1, round(height))), Image.LANCZOS)


def disc(img, box, style, name):
    """The game's look: a black ring, then Kenney's button, its symbol showing the ring's black through."""
    x0, y0, x1, y1 = box
    ImageDraw.Draw(img).ellipse(box, fill="#141414")
    ring = (x1 - x0) * 0.07
    img.alpha_composite(render_svg(style, name, int(round(x1 - x0 - 2 * ring))),
                        (int(round(x0 + ring)), int(round(y0 + ring))))


def tippi(img, style):
    """Use Tippi: cover the TV and the remote with tape from elsewhere in the picture, then put the stick there."""
    w, h = img.size
    src = img.copy()

    def patch(dst, frm):
        (dx0, dy0, dx1, dy1), (fx0, fy0, fx1, fy1) = dst, frm
        piece = src.crop((int(fx0 * w), int(fy0 * h), int(fx1 * w), int(fy1 * h)))
        img.paste(piece.resize((int((dx1 - dx0) * w), int((dy1 - dy0) * h)), Image.LANCZOS), (int(dx0 * w), int(dy0 * h)))

    patch((0.045, 0.29, 0.29, 0.535), (0.55, 0.705, 0.795, 0.93))   # the TV, from the long tape strip
    patch((0.11, 0.535, 0.225, 0.88), (0.62, 0.70, 0.735, 0.93))    # the remote and its red arrow
    size = int(0.24 * w)
    stick = render_svg(style, STYLES[style]["stick"], size)
    at = (int(0.168 * w - stick.width / 2), int(0.47 * h - stick.height / 2))
    a = stick.getchannel("A")
    img.alpha_composite(solid((20, 20, 20, 255), a), at)                     # dark stick
    img.alpha_composite(solid((255, 255, 255, 255), holes(stick)), at)       # its R and ring in white


def sideways_picture(picture):
    """The boot screen "Hold the Wii Remote sideways." (its line reads "Enjoy New Super Paper Bros!", dvd.cpp): its
    hands-and-remote texture (464x288) becomes the controller in use, at the 4x size of the HD pack."""
    canvas = Image.new("RGBA", (464 * 4, 288 * 4), (0, 0, 0, 0))
    pic = picture.copy()
    pic.thumbnail((int(canvas.width * 0.8), int(canvas.height * 0.85)), Image.LANCZOS)
    canvas.alpha_composite(pic, ((canvas.width - pic.width) // 2, (canvas.height - pic.height) // 2))
    return canvas


SIDEWAYS_TEXTURE = "tex1_464x288_36a6f13147d63352_14.png"


def controller_picture(style, name=None):
    """Kenney's flat controller: white body, dark buttons, black outline, like the game's paper cut-outs."""
    pic = render_svg(style, name or STYLES[style]["controller"], 1100)
    a = pic.getchannel("A").point(lambda v: 255 if v > 128 else 0)
    detail = holes(pic)
    pad = 24
    out = Image.new("RGBA", (pic.width + 2 * pad, pic.height + 2 * pad), (0, 0, 0, 0))

    def layer(mask, color, grow=0):
        m = Image.new("L", out.size, 0)
        m.paste(mask, (pad, pad))
        if grow:
            m = m.filter(ImageFilter.MaxFilter(grow))
        out.alpha_composite(solid(color, m))

    layer(ImageChops.lighter(a, detail), (20, 20, 20, 255), 25)  # outline
    layer(detail, (64, 64, 70, 255))                              # buttons and sticks
    layer(a, (250, 250, 250, 255))                                # body
    return out.crop(out.getchannel("A").getbbox())


def render(src, kind, buttons, style, names=None):
    img = Image.open(src).convert("RGBA")
    w, h = img.size
    changed = kind == "none"  # unchanged art, only there to be reported (a marker)
    for button, fx, fy, fr in buttons:
        name = (names or {}).get(button, STYLES[style].get(button)) if button else None
        if name is None:
            continue
        if kind == "tippi":
            tippi(img, style)
        elif kind == "shake":  # the button alone, centred, dark with a white letter (the prompts sit on white boxes)
            img = Image.new("RGBA", (w, h), (0, 0, 0, 0))
            icon = render_svg(style, name, int(h * 0.92))
            at = ((w - icon.width) // 2, (h - icon.height) // 2)
            img.alpha_composite(solid((20, 20, 20, 255), icon.getchannel("A")), at)
            img.alpha_composite(solid((255, 255, 255, 255), holes(icon)), at)
        elif kind == "plaindisc":  # a lone white disc on transparency (the in-menu 1/2 discs): redrawn whole
            img = Image.new("RGBA", (w, h), (0, 0, 0, 0))
            draw = ImageDraw.Draw(img)
            m = w * 0.04
            ring = w * 0.085
            draw.ellipse([m, m, w - m, h - m], fill="#141414")
            draw.ellipse([m + ring, m + ring, w - m - ring, h - m - ring], fill="#FFFFFF")
            # The letter in ink, fitted to LETTER_FRACTION of the disc (letter_image): at
            # the size these chips render in text a small letter all but vanishes on the
            # game's white boxes.
            letter = letter_image(style, name, (w - 2 * m) * LETTER_FRACTION)
            img.alpha_composite(solid((20, 20, 20, 255), letter),
                                ((w - letter.width) // 2, (h - letter.height) // 2))
        elif kind == "disc":
            x0, y0, x1, y1 = dark_bbox(img, fx * w, fy * h, fr * max(w, h), 150 if button in "+-" else 90)
            pad = (x1 - x0) * 0.05
            disc(img, (x0 - pad, y0 - pad, x1 + pad, y1 + pad), style, name)
        elif kind == "glyph":  # symbol on white, like the game's own, but in ink: the grey
            # (156) letter washed out at text size, the same as the plaindiscs. The letter
            # is fitted to LETTER_FRACTION of the texture (letter_image), the texture
            # standing in for the disc, so the glyphs match the discs' letters.
            ImageDraw.Draw(img).rectangle([0, 0, w, h], fill="#FFFFFF")
            letter = letter_image(style, name, w * LETTER_FRACTION)
            img.alpha_composite(solid((20, 20, 20, 255), letter),
                                ((w - letter.width) // 2, (h - letter.height) // 2))
        else:  # face: paint the old symbol out with the face colour, then the new symbol squashed onto the face
            x0, y0, x1, y1 = dark_bbox(img, fx * w, fy * h, fr * max(w, h), 110)
            px = img.load()
            light = [px[x, y] for y in range(int(y0), int(y1)) for x in range(int(x0), int(x1)) if luma(px[x, y]) > 170]
            fill = tuple(sorted(light, key=luma)[len(light) // 2]) if light else (230, 232, 236, 255)
            m = (x1 - x0) * 0.12
            ImageDraw.Draw(img).ellipse([x0 - m, y0 - m, x1 + m, y1 + m], fill=fill)
            size = int(max(x1 - x0, y1 - y0) * 1.5)
            sym = holes(render_svg(style, name, size))
            squash = max(0.45, min(1.0, (y1 - y0) / max(1, x1 - x0)))
            sym = sym.resize((sym.width, max(1, int(sym.height * squash))), Image.LANCZOS)
            cx, cy = (x0 + x1) / 2, (y0 + y1) / 2
            img.alpha_composite(solid((46, 46, 46, 255), sym), (int(cx - sym.width / 2), int(cy - sym.height / 2)))
        changed = True
    return img if changed else None


# Kinds whose new button art can be drawn without the pack artwork and so can ride the runtime
# compositor (texture_replacement.cpp): the overlay holds only the new art on transparency and the
# game draws it over the texture it already has. "tippi" is not one of them: tippi() covers the TV
# and the remote with tape sampled from the picture itself, so the cover is the game's own art,
# which no shipped overlay may carry (and a static picture cannot express "copy this part there").
# "glyph" and "plaindisc" ride it too: their overlays are drawn whole (an opaque white square for
# a glyph, a full disc for a plaindisc), which covers the guest's own glyph/disc underneath.
COMPOSITE_KINDS = ("disc", "face", "glyph", "plaindisc")

# Per-button art the runtime compositor draws letters from, so a prompt can show the button the
# action is *currently* bound to instead of the default baked into an overlay: for each SDL
# gamepad token (positional names, the panel's ui/buttons set), the Kenney file whose printed
# letter sits at that seat on a Nintendo pad. letters/ holds the letter fitted the discs' way
# (letter_image); faces/ holds the whole icon's holes, the face prompts' symbol. A binding whose
# primary token has no entry here (a stick direction, L, ZL, a stick click) keeps the baked
# overlay, which is the default binding's letter. ZR reads ZR from its own Kenney file, never
# R: its two-letter mask is wider than a face letter, and at LETTER_FRACTION it still fits
# inside a disc's inner face (checked when the file joined the vendored set).
COMPOSITE_TOKENS = {"a": "switch_button_b", "b": "switch_button_a", "x": "switch_button_y",
                    "y": "switch_button_x", "rightshoulder": "switch_button_r",
                    "righttrigger": "switch_button_zr"}


def render_overlay(kind, buttons, style, w, h):
    """Only the new button art for one prompt texture, on a transparent canvas at the texture's own
    (1x) size, positioned from the TEXTURES spots. The disc path draws the ring and button where
    render() looks for the old one: centred on the spot, the spot's search radius as the radius.
    The face path draws the symbol at render()'s size for it (1.5x the search window's diameter),
    centred on the spot; render() squashes it by the old symbol's shape, which only the pack
    artwork knows, so the overlay's symbol is unsquashed. Returns None when the style has no
    button for any of the texture's buttons (nintendo keeps the game's own + and -, so their
    discs get no overlay)."""
    img = Image.new("RGBA", (w, h), (0, 0, 0, 0))
    drew = False
    for button, fx, fy, fr in buttons:
        name = STYLES[style].get(button) if button else None
        if name is None:
            continue
        if kind == "disc":
            r = fr * max(w, h)
            cx, cy = fx * w, fy * h + DISC_DROP * r
            # Drawn the plaindisc way (one ink ring, white face, the letter in ink) rather
            # than disc(): Kenney's button brings a thick border of its own, which stacked
            # with disc()'s ring to about 17-20% of the diameter against the plaindiscs'
            # roughly 10, and the two kinds sit side by side in the game's menus.
            # The ellipses are drawn on a 4x layer and scaled down, which feathers the rim
            # the way the runtime's feathered fill does (texture_replacement.cpp): a hard
            # 1x ellipse stair-steps against the artwork under it at display size. The
            # layer's clear pixels carry the ink colour so the scale-down cannot pull
            # black into the feather. The outer ellipse is drawn half a pixel large: an
            # area-true scale-down reaches full coverage half a pixel inside the edge it
            # draws, so the half pixel puts the shipped disc's full coverage where the
            # runtime's feather puts its own, and the edge's half-coverage contour stays
            # on the true circle either way.
            ss = 4
            layer = Image.new("RGBA", (w * ss, h * ss), (20, 20, 20, 0))
            d = ImageDraw.Draw(layer)
            band = 2 * r * 0.085
            d.ellipse([ss * (cx - r - 0.5), ss * (cy - r - 0.5), ss * (cx + r + 0.5), ss * (cy + r + 0.5)],
                      fill="#141414")
            d.ellipse([ss * (cx - r + band), ss * (cy - r + band), ss * (cx + r - band), ss * (cy + r - band)],
                      fill="#FFFFFF")
            img.alpha_composite(layer.resize((w, h), Image.BILINEAR))
            letter = letter_image(style, name, 2 * r * LETTER_FRACTION)
            img.alpha_composite(solid((20, 20, 20, 255), letter),
                                (int(cx - letter.width / 2), int(cy - letter.height / 2)))
        elif kind == "face":
            size = int(3 * fr * max(w, h))
            sym = holes(render_svg(style, name, size))
            img.alpha_composite(solid((46, 46, 46, 255), sym),
                                (int(fx * w - sym.width / 2), int(fy * h - sym.height / 2)))
        elif kind == "glyph":
            # The whole texture is the glyph's white box: paint it opaque, then the letter
            # in ink fitted the discs' way, exactly as render()'s glyph path draws it.
            img = Image.new("RGBA", (w, h), (255, 255, 255, 255))
            letter = letter_image(style, name, w * LETTER_FRACTION)
            img.alpha_composite(solid((20, 20, 20, 255), letter),
                                ((w - letter.width) // 2, (h - letter.height) // 2))
        elif kind == "plaindisc":
            # render()'s plaindisc redraw at the texture's own size: ink ring, white face,
            # the letter in ink fitted to LETTER_FRACTION of the disc.
            d = ImageDraw.Draw(img)
            m = w * 0.04
            ring = w * 0.085
            d.ellipse([m, m, w - m, h - m], fill="#141414")
            d.ellipse([m + ring, m + ring, w - m - ring, h - m - ring], fill="#FFFFFF")
            letter = letter_image(style, name, (w - 2 * m) * LETTER_FRACTION)
            img.alpha_composite(solid((20, 20, 20, 255), letter),
                                ((w - letter.width) // 2, (h - letter.height) // 2))
        drew = True
    return img if drew else None


def build_composites(out, style="nintendo"):
    """<out>/composite/: one overlay per prompt texture in COMPOSITE_KINDS, plus composite.txt,
    for the runtime compositor. Each manifest line is the filename, the kind, and one
    <button>:<cx>:<cy>:<radius> spec per button the texture holds (fractions, from TEXTURES):
    the runtime compositor (texture_replacement.cpp) reads the specs to draw that button's
    letter from the player's live bindings, falling back to the shipped overlay (drawn here
    with the default bindings) when a binding has no per-button art. letters/ and faces/ hold
    the per-token masks it draws from (COMPOSITE_TOKENS), white with the mask in alpha.
    Drawn from the vendored Kenney art alone, like the clean set, so the Switch package ships
    them and no HD pack is involved. The per-token masks are the nintendo set's: the vendored Xbox
    and PlayStation art covers the default bindings only, so those styles ship the overlays alone."""
    comp = os.path.join(out, "composite")
    os.makedirs(comp, exist_ok=True)
    lines = []
    for name, kind, buttons in TEXTURES:
        if kind not in COMPOSITE_KINDS:
            continue
        w, h = (int(v) for v in name.split("_")[1].split("x"))
        img = render_overlay(kind, buttons, style, w, h)
        if img is None:
            continue
        img.save(os.path.join(comp, name))
        specs = " ".join(f"{b}:{fx:g}:{fy:g}:{fr:g}" for b, fx, fy, fr in buttons if b)
        lines.append(f"{name} {kind}" + (f" {specs}" if specs else ""))
    with open(os.path.join(comp, "composite.txt"), "w", encoding="ascii") as f:
        for line in lines:
            print(line, file=f)
    for sub, mask in () if style != "nintendo" else (("letters", lambda n: letter_image(style, n, 96)),
                      ("faces", lambda n: holes(render_svg(style, n, 128)))):
        folder = os.path.join(comp, sub)
        os.makedirs(folder, exist_ok=True)
        for token, name in COMPOSITE_TOKENS.items():
            m = mask(name)
            art = Image.new("RGBA", m.size, (255, 255, 255, 255))
            art.putalpha(m)
            art.save(os.path.join(folder, token + ".png"))
    print(f"{style} (composite): {len(lines)} overlays -> {comp}")


def panel_and_ui(out, style, icon_names=None, spots=None):
    """panel.txt (where each action's button sits on controller.png) and ui/ (the Controls panel's
    per-action icons). controller.png must already be saved in out. Pure Kenney, so the clean set
    uses this too. icon_names and spots override single actions' glyphs and picture positions."""
    spots = {**BUTTON_SPOTS[style], **(spots or {})}
    with open(os.path.join(out, "panel.txt"), "w", encoding="ascii") as f:
        # <action> <x> <y>: where the action's button is, in fractions of controller.png
        for name, (fx, fy) in spots.items():
            print(name, fx, fy, file=f)
        # Stylish move (shake) = the right shoulder: the top of the picture's outline above x = 0.78.
        pad = Image.open(os.path.join(out, "controller.png"))
        x = int(pad.width * 0.78)
        top = next(y for y in range(pad.height) if pad.getpixel((x, y))[3] > 128)
        stylish_y = round(top / pad.height + 0.02, 3)
        print("stylish", 0.78, stylish_y, file=f)
    # The panel's button icons, one per action.
    os.makedirs(os.path.join(out, "ui"), exist_ok=True)
    icons = {"move": "stick_l", "flip": "A", "jump": "2", "pixl": "1", "tippi": "stick", "stylish": "shake"}
    for action, button in icons.items():
        name = (icon_names or {}).get(action, STYLES[style][button])
        render_svg(style, name, 128).save(os.path.join(out, "ui", action + ".png"))
    if style == "nintendo":
        # Per-button art for the panel's dynamic callouts and the Options binding table
        # (DrawControlsPanel and DrawOptionsMenu in settings_overlay.cpp, through the one
        # token map in controls_model.h): one icon per input the vendored Kenney set can
        # draw truthfully, plus buttons.txt saying where a button sits on controller.png
        # where the picture actually shows it, so a callout can follow the player's own
        # bindings instead of the defaults. The names are SDL's positional ones (a = south,
        # b = east, x = west, y = north) and each picture is the Switch letter printed at that
        # seat, each rendered from its Kenney file (the A file joined the vendored set from
        # the same pack, 1.5; its B/X/Y files are byte-identical to the ones already here, and
        # the shoulder, trigger, system, D-pad and stick files joined it the same way,
        # byte-identical copies of the pack's Vector set). leftstick/rightstick stay the plain
        # sticks (the panel's seats and Move); the clicks a binding token means are the
        # separate _press files, and the stick directions carry Kenney's own arrows. The art
        # is white with see-through details (a D-pad direction's arm is red), so the runtime
        # draws it on an ink chip and never tints it past a fade's alpha. No file here means
        # no truthful art (misc1, paddles, touchpad): those inputs keep their text label.
        button_icons = {"a": "switch_button_b", "b": "switch_button_a", "x": "switch_button_y",
                        "y": "switch_button_x",
                        "leftshoulder": "switch_button_l", "rightshoulder": "switch_button_r",
                        "lefttrigger": "switch_button_zl", "righttrigger": "switch_button_zr",
                        "back": "switch_button_minus", "start": "switch_button_plus",
                        "guide": "switch_button_home",
                        "dpad": "switch_dpad", "dpup": "switch_dpad_up",
                        "dpdown": "switch_dpad_down", "dpleft": "switch_dpad_left",
                        "dpright": "switch_dpad_right",
                        "leftstick": "switch_stick_l", "rightstick": "switch_stick_r",
                        "leftstick_press": "switch_stick_l_press",
                        "rightstick_press": "switch_stick_r_press",
                        "leftstick_up": "switch_stick_l_up", "leftstick_down": "switch_stick_l_down",
                        "leftstick_left": "switch_stick_l_left",
                        "leftstick_right": "switch_stick_l_right",
                        "rightstick_up": "switch_stick_r_up",
                        "rightstick_down": "switch_stick_r_down",
                        "rightstick_left": "switch_stick_r_left",
                        "rightstick_right": "switch_stick_r_right"}
        os.makedirs(os.path.join(out, "ui", "buttons"), exist_ok=True)
        for token, name in button_icons.items():
            render_svg(style, name, 128).save(os.path.join(out, "ui", "buttons", token + ".png"))
        # Seats the Pro picture actually shows. The D-pad centre is measured from the
        # generated picture's own detail cut-outs (the cross component, x 0.298-0.416,
        # y 0.427-0.600; the same measurement reproduces the stick and face spots above),
        # and all four directions share it, as on the handheld slab. L, ZL, ZR, Plus, Minus
        # and Home are not in this picture, so they get no spot and no leader line; ZR used
        # to borrow R's spot and art, and does neither now.
        button_spots = {"a": (0.763, 0.397), "b": (0.843, 0.310), "x": (0.682, 0.310), "y": (0.763, 0.222),
                        "rightshoulder": (0.78, stylish_y),
                        "leftstick": spots["move"], "rightstick": spots["tippi"],
                        "dpup": (0.357, 0.514), "dpdown": (0.357, 0.514),
                        "dpleft": (0.357, 0.514), "dpright": (0.357, 0.514)}
        with open(os.path.join(out, "buttons.txt"), "w", encoding="ascii") as f:
            # <sdl button name> <x> <y>: where that button is, in fractions of controller.png
            for token, (fx, fy) in button_spots.items():
                print(token, fx, fy, file=f)


def build_clean(out_root, style="nintendo"):
    """The Switch package's set (the nintendo style only) and the Android app's (all three): everything that needs nothing but the
    vendored CC0 art in tools/button-art. The composites into the HD pack's artwork are never made
    here, so no pack is required and no game art ships. What it buys: the boot screen's sideways
    picture becomes the Switch controller, marker1 hides the Controls screen's 3D remote, the
    markers 2-6 report that screen's action bubbles, and the Controls panel's own files are in
    place, so the panel opens over the screen and lists the actions itself. It also buys
    the in-game prompt textures whose renders never touch the pack artwork (PROMPT_CLEAN_KINDS:
    the shake icon), so those prompts show Switch buttons.

    The marker textures ship transparent because a marker is only a trip signal: the game draws
    the texture on the Controls screen, Aurora reports that it was drawn, and the panel then
    covers the whole screen and draws the labels. The full mode instead copies the pack's
    artwork into the marker2 files and redraws the 3-6 bubbles from it; that is game art, so it
    stays out of the package, and those textures are simply not missed under the panel.

    The panel data follows the defaults in virtual_remote.cpp directly: the Switch pad layer
    reports buttons by position (switch/sdl3_shim/sdl3_shim_gamepad.c), and the Nintendo
    defaults (the Nov 1 decision) put Wii A (Flip) on the pad's west button, printed Y, and
    Wii 1 (Use a Pixl) on its north button, printed X, the feel of the port's first release.
    Jump's picture is unchanged (Wii 2 is the pad's B and A alike; the panel points at B)."""
    out = os.path.join(out_root, style)
    shutil.rmtree(out, ignore_errors=True)
    os.makedirs(os.path.join(out, "marker1"), exist_ok=True)
    for w, h, hsh, fmt in REMOTE_TEXTURES:
        Image.new("RGBA", (w, h), (0, 0, 0, 0)).save(os.path.join(out, "marker1", f"tex1_{w}x{h}_{hsh}_{fmt}.png"))
    for name, marker in MARKERS.items():
        if marker < 2:
            continue
        w, h = (int(v) for v in name.split("_")[1].split("x"))
        os.makedirs(os.path.join(out, f"marker{marker}"), exist_ok=True)
        Image.new("RGBA", (w, h), (0, 0, 0, 0)).save(os.path.join(out, f"marker{marker}", name))
    controller_picture(style).save(os.path.join(out, "controller.png"))
    sideways_picture(Image.open(os.path.join(out, "controller.png"))).save(os.path.join(out, SIDEWAYS_TEXTURE))
    panel_and_ui(out, style)
    # The pack-independent prompt textures (PROMPT_CLEAN_KINDS): rendered from a blank canvas at
    # the pack's 8x size and saved at 4x under their own names, like the full set, so the in-game
    # prompts they belong to (the shake prompt's icon) show Switch buttons in the package too.
    # Its picture follows STYLES directly, which follows virtual_remote.cpp's Nintendo defaults
    # (Wii 1 = north, printed X; Wii A = west, printed Y), while the pad layer reports buttons
    # by position underneath either way.
    for name, kind, buttons in TEXTURES:
        if kind not in PROMPT_CLEAN_KINDS:
            continue
        w, h = (int(v) for v in name.split("_")[1].split("x"))
        with tempfile.TemporaryDirectory() as tmp:
            blank = os.path.join(tmp, name)
            Image.new("RGBA", (w * 8, h * 8), (0, 0, 0, 0)).save(blank)
            img = render(blank, kind, buttons, style)
        img = img.resize((img.width // 2, img.height // 2), Image.LANCZOS)
        img.save(os.path.join(out, name))
    # The disc, face, glyph and plaindisc prompts still cannot ship as pictures (their renders
    # draw on the pack's artwork, or must follow the player's bindings), so they ship as
    # overlays for the runtime compositor instead: composite/ holds only the new buttons, and
    # the game draws them over its own textures at runtime.
    build_composites(out, style)
    print(f"{style} (clean): -> {out}")


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--src", default=os.path.join(ROOT, "Play", "UserData", "texture_pack_png_8x", "R8PE01", "Interface"))
    ap.add_argument("--out", default=os.path.join(ROOT, "Play", "UserData", "button_icons"))
    ap.add_argument("--clean", action="store_true",
                    help="only the Switch package's clean set (nintendo, from the vendored CC0 art; no --src pack)")
    ap.add_argument("--styles", default="nintendo",
                    help="with --clean: which sets, comma-separated (the Android app takes xbox,playstation,nintendo)")
    ap.add_argument("--composite", action="store_true",
                    help="only the runtime compositor's overlays (nintendo composite/; no --src pack)")
    args = ap.parse_args()
    if args.composite:
        out = os.path.join(args.out, "nintendo")
        os.makedirs(out, exist_ok=True)
        build_composites(out)
        return
    if args.clean:
        for style in args.styles.split(","):
            build_clean(args.out, style)
        return
    for style in STYLES:
        out = os.path.join(args.out, style)
        shutil.rmtree(out, ignore_errors=True)
        for m in range(1, 7):
            os.makedirs(os.path.join(out, f"marker{m}"), exist_ok=True)
        n = 0
        for name, kind, buttons in TEXTURES:
            img = render(os.path.join(args.src, name), kind, buttons, style)
            if img is None:
                continue
            img = img.resize((img.width // 2, img.height // 2), Image.LANCZOS)  # 4x, like the HD pack in use
            img.save(os.path.join(out, f"marker{MARKERS[name]}" if name in MARKERS else "", name))
            n += 1
        for w, h, hsh, fmt in REMOTE_TEXTURES:
            Image.new("RGBA", (w, h), (0, 0, 0, 0)).save(os.path.join(out, "marker1", f"tex1_{w}x{h}_{hsh}_{fmt}.png"))
        controller_picture(style).save(os.path.join(out, "controller.png"))
        sideways_picture(Image.open(os.path.join(out, "controller.png"))).save(os.path.join(out, SIDEWAYS_TEXTURE))
        panel_and_ui(out, style)
        print(f"{style}: {n} textures -> {out}")
    # For players without a controller (button_icons/common, looked up after a style's own set): the boot screen
    # shows a keyboard instead of the hands holding a Wii Remote.
    common = os.path.join(args.out, "common")
    shutil.rmtree(common, ignore_errors=True)
    os.makedirs(common)
    sideways_picture(controller_picture("common", "keyboard")).save(os.path.join(common, SIDEWAYS_TEXTURE))
    print(f"common: -> {common}")


if __name__ == "__main__":
    sys.exit(main())
