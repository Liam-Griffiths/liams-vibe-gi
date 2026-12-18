"""Exercise the headless Vulkan frame graph and GI cache with the Cornell scene."""
import subprocess
import sys
import tempfile
from pathlib import Path


def render(output, builds, *args, scene=1):
    result = subprocess.run(
        [sys.argv[1], "--headless", str(output), "--width", "320", "--height", "200",
         "--scene", str(scene), "--quality", "0", "--frames", "3", *args],
        stdout=subprocess.PIPE, stderr=subprocess.STDOUT, text=True,
    )
    if (result.returncode or "Validation Error" in result.stdout or "VUID-" in result.stdout
            or f"3 frames, {builds} GI builds" not in result.stdout):
        raise RuntimeError(result.stdout)
    header, size, maximum, pixels = output.read_bytes().split(b"\n", 3)
    if (header, size, maximum) != (b"P6", b"320 200", b"255") or len(pixels) != 320 * 200 * 3:
        raise ValueError("Malformed Vulkan capture")
    if max(pixels) - min(pixels) < 10:
        raise ValueError(f"Empty Vulkan capture for {args}")
    return pixels


with tempfile.TemporaryDirectory() as directory:
    target = Path(directory) / "frame.ppm"
    cached = render(target, 1)
    moving = render(target, 3, "--move-light")
    direct = render(target, 0, "--no-gi")
    indirect = render(target, 1, "--indirect")
    if len({cached, moving, direct, indirect}) != 4:
        raise ValueError("Expected distinct captures for each lighting mode")

    # The central diffuse sphere has no key or sky illumination in Split Light.
    split = render(target, 1, scene=4)
    off = render(target, 0, "--no-gi", scene=4)
    center = (100 * 320 + 160) * 3
    if max(off[center:center + 3]) > 2 or min(split[center:center + 3]) < 5:
        raise ValueError("Expected only bounced panel light on the central sphere")

    rooms = {cached, split}
    for scene in (2, 3, 5, 6, 8):
        pixels = render(target, 1, scene=scene)
        if pixels in rooms:
            raise ValueError(f"Duplicate demo scene {scene}")
        rooms.add(pixels)

    fireplace = render(target, 1, scene=9)
    clear = render(target, 1, "--no-haze", scene=9)
    diffuse = render(target, 1, "--no-light", scene=9)
    if sum(a > b + 3 for a, b in zip(fireplace, clear)) < 500:
        raise ValueError("Missing sun shafts in Fireplace Room")

    # Cross the projected window frame on the floor, below the left arch.
    def floor_strip(image, start, end):
        row = 183 * 320
        return image[3 * (row + start):3 * (row + end):3]

    pane = min(floor_strip(clear, 140, 147))
    bar = min(floor_strip(clear, 150, 155))
    if pane < bar + 35 or pane < max(floor_strip(diffuse, 140, 147)) + 60:
        raise ValueError("Expected sunlight and a distinct mullion shadow on the floor")
