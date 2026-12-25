"""Makes the launcher icons from the one picture there is (that of the iPhone app). Run it by hand after the picture has changed.

Android 8 and later cut an icon of 108 dp to a shape of 72 dp in the middle, and put one that has no such layers, small, on a white plate.
So the picture itself fills the shape: ART dp wide, moved by SHIFT because its subject lies left of the middle and a little low. Around it, where
only moving launchers look, it goes on mirrored and blurred."""
import os

import numpy as np
from PIL import Image, ImageFilter

HERE = os.path.dirname(os.path.abspath(__file__))
SOURCE = os.path.join(HERE, "../maitetsu_ios/Assets.xcassets/AppIcon.appiconset/icon.png")
RES = os.path.join(HERE, "app/src/main/res")
DENSITIES = {"mdpi": 1, "hdpi": 1.5, "xhdpi": 2, "xxhdpi": 3, "xxxhdpi": 4}
CANVAS, SHAPE, ART, SHIFT = 108, 72, 78, (3, -1.5)
BIG = 8  # points of the working picture for one dp


def layer(source):
    art = source.resize((ART * BIG,) * 2, Image.LANCZOS)
    left, top = (round(((CANVAS - ART) / 2 + s) * BIG) for s in SHIFT)
    full = CANVAS * BIG
    around = ((top, full - top - ART * BIG), (left, full - left - ART * BIG), (0, 0))
    canvas = Image.fromarray(np.pad(np.asarray(art), around, mode="symmetric")).filter(ImageFilter.GaussianBlur(3 * BIG))
    canvas.paste(art, (left, top))
    return canvas


def main():
    source = Image.open(SOURCE).convert("RGB")
    front = layer(source)
    for name, scale in DENSITIES.items():
        folder = os.path.join(RES, "mipmap-" + name)
        os.makedirs(folder, exist_ok=True)
        front.resize((round(CANVAS * scale),) * 2, Image.LANCZOS).save(os.path.join(folder, "ic_launcher_foreground.png"), optimize=True)
        # Android 7 shows this one as it is.
        source.resize((round(48 * scale),) * 2, Image.LANCZOS).save(os.path.join(folder, "ic_launcher.png"), optimize=True)


if __name__ == "__main__":
    main()
