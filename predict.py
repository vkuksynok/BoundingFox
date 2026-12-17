"""Run a local Ultralytics detection checkpoint on images."""
import argparse
import hashlib
import io
import json
import sys
from pathlib import Path

import numpy as np


def load(model_path):
    from ultralytics import YOLO

    digest = hashlib.sha256()
    with open(model_path, "rb") as checkpoint:
        for chunk in iter(lambda: checkpoint.read(1024 * 1024), b""):
            digest.update(chunk)
    model = YOLO(model_path)
    if model.task != "detect":
        raise ValueError("Select an Ultralytics object detection checkpoint.")
    return model, digest.hexdigest()


def predict(model, digest, image_path, confidence, expected=None, upright=False):
    from PIL import Image, ImageOps

    data = Path(image_path).read_bytes()
    if expected is not None and (not expected or hashlib.sha256(data).hexdigest() != expected):
        raise OSError("Source image has changed")
    with Image.open(io.BytesIO(data)) as source:
        if upright:
            source = ImageOps.exif_transpose(source)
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
    parser.add_argument("--video", help="Extract a new dataset before batch prediction")
    parser.add_argument("--frames", type=Path)
    parser.add_argument("--frames-only", action="store_true")
    parser.add_argument("--exclude-videos", type=Path)
    parser.add_argument("--step", type=int, default=30)
    parser.add_argument("--threshold", type=int, default=20)
    parser.add_argument("--conf", type=float, default=0.25)
    parser.add_argument("model")
    parser.add_argument("source", help="Image path or batch manifest")
    parser.add_argument("output")
    args = parser.parse_args()
    if not 0 <= args.conf <= 1:
        parser.error("--conf must be between 0 and 1")
    if args.video and not (args.batch and args.frames):
        parser.error("--video requires --batch and --frames")
    if args.frames_only and not (args.video and args.exclude_videos):
        parser.error("--frames-only requires an existing project and --video")
    if args.video:
        from video_frames import extract, file_digest

        video_digest = file_digest(args.video)
        if args.exclude_videos and video_digest in args.exclude_videos.read_text(encoding="ascii").splitlines():
            Path(args.output).write_text(json.dumps({"duplicate": True}) + "\n", encoding="utf-8")
            return
    if not args.frames_only:
        model, digest = load(args.model)
    if not args.batch:
        Path(args.output).write_text(json.dumps(predict(model, digest, args.source, args.conf)))
        return

    with open(args.output, "w", encoding="utf-8", buffering=1) as output:
        header = {}
        if not args.frames_only:
            names = model.names
            header = {"digest": digest, "classes": [{"id": key, "name": name} for key, name in names.items()]}

        if args.video:
            def progress(counts):
                output.write(json.dumps({"extracting": counts}) + "\n")

            header["video"] = extract(args.video, args.frames, args.step, args.threshold, progress)
            info = {"video": str(Path(args.video).resolve()), "videoHash": video_digest}
            (args.frames / "video.json").write_text(json.dumps(info), encoding="utf-8")
            if not args.exclude_videos:
                # Only a new project needs a source YAML. Existing project classes stay intact.
                dataset = {"train": "images/train", "names": model.names}
                (args.frames / "data.yaml").write_text(json.dumps(dataset, ensure_ascii=False), encoding="utf-8")
        output.write(json.dumps(header) + "\n")
        if args.frames_only or sys.stdin.readline().strip() != "start":
            return
        # Qt publishes the project and builds the manifest in database order.
        with open(args.source, encoding="utf-8") as manifest:
            for index, line in enumerate(manifest):
                source, *metadata = json.loads(line)
                try:
                    prediction = predict(model, digest, source, args.conf, *metadata)
                except OSError as error:
                    prediction = {"error": str(error)}
                prediction["index"] = index
                output.write(json.dumps(prediction) + "\n")


if __name__ == "__main__":
    main()
