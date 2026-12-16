"""Exercise the published pixels, labels and class mapping through the CLI."""
import os
from pathlib import Path
import subprocess
import sys
import tempfile

try:
    from PIL import Image, ImageOps, ImageDraw
except ImportError:
    sys.exit(77)

app = Path(sys.argv[1]).resolve()
env = dict(os.environ, QT_QPA_PLATFORM="offscreen", QT_FORCE_STDERR_LOGGING="1")


def run(*args, expected=True):
    result = subprocess.run([app, *args], env=env, capture_output=True, timeout=60)
    assert (result.returncode == 0) == expected, (args, result.stderr)
    return result.stderr


with tempfile.TemporaryDirectory() as tmp:
    root = Path(tmp)
    src = root / "data"
    yaml = src / "data.yaml"
    for split in ("train", "val"):
        (src / "images" / split).mkdir(parents=True)
        (src / "labels" / split).mkdir(parents=True)
    yaml.write_text('train: images/train\nval: images/val\nnames: ["001", "true"]\n')
    images = src / "images/train"
    labels = src / "labels/train"
    for orientation in range(2, 9):
        im = Image.new("RGB", (160, 80))
        ImageDraw.Draw(im).rectangle((0, 0, 39, 39), fill="white")
        exif = Image.Exif()
        exif[274] = orientation
        im.save(images / f"{orientation}.jpg", exif=exif)
        (labels / f"{orientation}.txt").write_text("0 0.125 0.25 0.25 0.5\n" * 2)
    Image.new("RGB", (40, 40), "blue").save(src / "images/val/test.gif")
    (src / "labels/val/test.txt").write_text("1 0.5 0.5 0.5 0.5\n")

    for upright in (False, True):
        for orientation in range(2,9):
            with Image.open(images / f"{orientation}.jpg") as im:
                pixels = ImageOps.exif_transpose(im) if upright else im
                l, t, r, b = pixels.convert("L").point(lambda x: 255 if x > 128 else 0).getbbox()
                w, h = pixels.size
                row = f"0 {(l+r)/(2*w)} {(t+b)/(2*h)} {(r-l)/w} {(b-t)/h}\n"
                (labels / f"{orientation}.txt").write_text(row * 2)
        db = root / f"project-{upright}.sqlite"
        out = root / f"out-{upright}"
        run("--import-upright" if upright else "--import", yaml, db)
        verify = ["--verify", sys.argv[2]] if len(sys.argv) > 2 else []
        run("--export", db, out, *verify)
        assert not list(out.rglob("*.cache"))
        for orientation in range(2, 9):
            with Image.open(out / f"images/train/{orientation}.png") as im:
                assert im.getexif().get(274,1) == 1
                l,t,r,b = im.convert("L").point(lambda x: 255 if x > 128 else 0).getbbox()
                w,h = im.size
            rows = (out / f"labels/train/{orientation}.txt").read_text().splitlines()
            assert len(rows) == 1
            assert list(map(float,rows[0].split())) == [0,(l+r)/(2*w),(t+b)/(2*h),(r-l)/w,(b-t)/h]
        contents = (out / "data.yaml").read_text()
        assert '"001"' in contents and '"true"' in contents
        assert (out / "images/val/test.png").exists()

    yaml.write_text("train: images/train\nnames: {0: cat, 3: dog}\n")
    (labels / "2.txt").write_text("3 0.5 0.5 1 1\n")
    db = root / "sparse.sqlite"
    run("--import", yaml, db)
    run("--export", db, root / "sparse", expected=False)
    assert not (root / "sparse").exists()
    run("--export", db, root / "dense", "--remap")
    assert (root / "dense/labels/train/2.txt").read_text().startswith("1 ")
    assert "val:" not in (root / "dense/data.yaml").read_text()
    Image.new("RGB", (160,80), "blue").save(images / "2.jpg")
    run("--export", db, root / "changed", "--remap", expected=False)
    assert not (root / "changed").exists()
    assert not list(root.glob(".yolo-export-*"))
