"""Compare two terrain ranges at a fixed camera. Requires Pillow and NumPy.

Run without arguments for the packaged captures, or pass one or more
LeWorld.exe paths to measure a local build. Water animation is not frozen.
"""
from pathlib import Path
import subprocess
import sys
import tempfile

import numpy as np
from PIL import Image


def measure(ref, mid):
    def rgb(path):
        with Image.open(path) as image:
            return np.asarray(image, dtype=np.int16)[:, :, :3]

    delta = np.abs(rgb(ref) - rgb(mid))
    if delta.shape != (720, 1280, 3):
        raise ValueError(f"Unexpected size {delta.shape}")
    for name, region in (("frame", delta), ("cliff", delta[410:700, 15:410])):
        largest = region.max(axis=2)
        print(f"{name} mean_abs_rgb={region.mean():.3f} "
              f"max_channel_gt25={(largest > 25).sum()} "
              f"max_channel_gt50={(largest > 50).sum()}")


def capture(exe):
    with tempfile.TemporaryDirectory() as folder:
        paths = []
        for distance in (288, 64):
            image = Path(folder) / f"{distance}.png"
            subprocess.run([str(Path(exe).resolve()), "--seed", "742", "--view", "3",
                            "--no-hud", "--no-trees", "--stud-mode", "4",
                            "--brick-range", str(distance), "--shot", str(image),
                            "--report", str(image.with_suffix(".txt"))],
                           cwd=folder, check=True)
            paths.append(image)
        measure(*paths)


if __name__ == "__main__":
    if len(sys.argv) > 1:
        for path in sys.argv[1:]:
            print(path)
            capture(path)
    else:
        folder = Path(__file__).resolve().parents[1] / "results" / "visual"
        for label in ("old", "new"):
            print(label)
            measure(folder / f"{label}ref.png", folder / f"{label}mid.png")
