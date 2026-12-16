"""Verify only the private, freshly staged export using the selected training environment."""
import json
import sys
from pathlib import Path

from ultralytics.data.dataset import YOLODataset
from ultralytics.data.utils import check_det_dataset


def verify(root, expected):
    config = check_det_dataset(root / "data.yaml", autodownload=False)
    if config["names"] != {int(k): v for k, v in expected.items()}:
        raise ValueError("Class names or IDs changed while loading the YAML.")
    for split in ("train", "val", "test"):
        directory = root / "images" / split
        if not directory.exists():
            continue
        files = {path.resolve() for path in directory.rglob("*") if path.is_file()}
        dataset = YOLODataset(img_path=config[split], data=config, augment=False, imgsz=640, cache=False)
        if {Path(p).resolve() for p in dataset.im_files} != files or len(dataset.labels) != len(files):
            raise ValueError(f"{split} image list differs from the exported dataset.")
        for path, label in zip(dataset.im_files, dataset.labels):
            path = Path(path).resolve()
            txt = (root / "labels" / split / path.relative_to(directory)).with_suffix(".txt")
            rows = [list(map(float, s.split())) for s in txt.read_text().splitlines()]
            actual = [[int(c[0]), *box.tolist()] for c, box in zip(label["cls"], label["bboxes"])]
            if len(rows) != len(actual) or any(
                abs(a - b) > 1e-6 for row, loaded in zip(rows, actual) for a, b in zip(row, loaded)
            ):
                raise ValueError(f"Annotation mismatch for {path.name}")
        # A cache referencing the temporary directory must not travel with the published files.
        (root / "labels" / f"{split}.cache").unlink(missing_ok=True)


if __name__ == "__main__":
    verify(Path(sys.argv[1]).resolve(), json.loads(Path(sys.argv[2]).read_text(encoding="utf-8")))
