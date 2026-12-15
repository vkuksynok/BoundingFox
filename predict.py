"""Run a local Ultralytics detection checkpoint on images."""
import argparse
import hashlib
import json
import sys
from pathlib import Path

import numpy as np
from PIL import Image
from ultralytics import YOLO


def load(model_path):
    digest = hashlib.sha256()
    with open(model_path, "rb") as checkpoint:
        for chunk in iter(lambda: checkpoint.read(1024 * 1024), b""):
            digest.update(chunk)
    model = YOLO(model_path)
    if model.task != "detect":
        raise ValueError("Select an Ultralytics object detection checkpoint.")
    return model, digest.hexdigest()


def predict(model, digest, image_path, confidence):
    # The Qt editor uses the stored pixel orientation.
    with Image.open(image_path) as source:
        image = np.ascontiguousarray(np.asarray(source.convert("RGB"))[:, :, ::-1])
    result = model.predict(source=image, conf=confidence, verbose=False)[0]
    boxes = []
    for xyxy, category, score in zip(result.boxes.xyxy.cpu().tolist(), result.boxes.cls.cpu().tolist(),
                                     result.boxes.conf.cpu().tolist()):
        model_id = int(category)
        identity = [digest, model_id, [round(coordinate, 2) for coordinate in xyxy]]
        boxes.append({
            "key": hashlib.sha256(json.dumps(identity).encode()).hexdigest(),
            "id": model_id,
            "name": result.names[model_id],
            "confidence": score,
            "xyxy": xyxy,
        })
    return {"size": list(result.orig_shape), "boxes": boxes}


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--batch", action="store_true")
    parser.add_argument("--conf", type=float, default=0.25)
    parser.add_argument("model")
    parser.add_argument("source", help="Image path or batch manifest")
    parser.add_argument("output")
    args = parser.parse_args()
    if not 0 <= args.conf <= 1:
        parser.error("--conf must be between 0 and 1")
    model, digest = load(args.model)
    if not args.batch:
        Path(args.output).write_text(json.dumps(predict(model, digest, args.source, args.conf)))
        return

    with open(args.source, encoding="utf-8") as manifest, open(args.output, "w", encoding="utf-8", buffering=1) as output:
        names = model.names
        output.write(json.dumps({"classes": [{"id": key, "name": name} for key, name in names.items()]}) + "\n")
        if sys.stdin.readline().strip() != "start":
            return
        for index, line in enumerate(manifest):
            source, = json.loads(line)
            try:
                prediction = predict(model, digest, source, args.conf)
            except OSError as error:
                prediction = {"error": str(error)}
            prediction["index"] = index
            output.write(json.dumps(prediction) + "\n")


if __name__ == "__main__":
    main()
