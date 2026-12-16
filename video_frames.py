"""Select video frames independently of detections, in one sequential pass."""
import argparse
import hashlib
import json
import math
import time
from pathlib import Path

import cv2
import numpy as np


def file_digest(path):
    digest = hashlib.sha256()
    with open(path, "rb") as stream:
        for chunk in iter(lambda: stream.read(1024 * 1024), b""):
            digest.update(chunk)
    return digest.hexdigest()


def changes(previous, current, limit):
    """Estimate global and local change, discounting small coherent camera pans."""
    delta = cv2.absdiff(previous, current).max(axis=2)
    global_change = delta.mean()
    peak = cv2.resize(delta, (12, 9), interpolation=cv2.INTER_AREA).max()
    if peak < limit and global_change < limit * 0.5:
        return False, False
    if global_change >= limit * 0.5:
        patch = current[6:-6, 8:-8]
        if cv2.cvtColor(patch, cv2.COLOR_BGR2GRAY).std() > 12:
            matches = cv2.matchTemplate(previous, patch, cv2.TM_SQDIFF_NORMED)
            score, _, (x, y), _ = cv2.minMaxLoc(matches)
            if score < 0.04 and (x, y) != (8, 6):
                aligned = previous[y:y + patch.shape[0], x:x + patch.shape[1]]
                if cv2.absdiff(aligned, patch).mean() < limit * 0.35:
                    return False, False
    return global_change >= limit, peak >= limit or global_change >= limit * 0.5


def write_jpeg(path, frame):
    ok, data = cv2.imencode(".jpg", frame, [cv2.IMWRITE_JPEG_QUALITY, 95])
    if not ok or path.write_bytes(data.tobytes()) != data.nbytes:
        raise OSError(f"Cannot save {path}")
    return data.nbytes


def extract(video, directory, step, threshold, progress=None, preview=False):
    """Keep cut boundaries, short changes and regular samples without duplicates."""
    if step < 0 or not 1 <= threshold <= 100:
        raise ValueError("Invalid frame interval or scene threshold.")
    if not Path(video).is_file():
        raise ValueError(f"Video file does not exist: {video}")
    folder = Path(directory) / "images" / "train"
    folder.mkdir(parents=True)
    capture = cv2.VideoCapture(str(video))
    decoded = scenes = saved = start = sample_bytes = 0
    last_saved = -1
    previous = thumbnail = None
    local_change = False
    last_update = time.monotonic()

    def save(index, frame):
        nonlocal last_saved, saved, sample_bytes
        if index <= last_saved:
            return
        if not preview or saved < 12:
            path = folder / f"s{scenes:08d}_f{index:010d}.jpg"
            sample_bytes += write_jpeg(path, frame)
        last_saved = index
        saved += 1

    def counts():
        return {"decoded": decoded, "scenes": scenes, "saved": saved}

    try:
        if not capture.isOpened():
            raise ValueError(f"Cannot open video: {video}")
        reported = capture.get(cv2.CAP_PROP_FRAME_COUNT)
        while True:
            ok, frame = capture.read()
            if not ok:
                break
            current = cv2.resize(frame, (96, 54), interpolation=cv2.INTER_AREA)
            cut, changed = (True, False) if thumbnail is None else changes(thumbnail, current, 255 * threshold / 100)
            if cut:
                if previous is not None:
                    save(decoded - 1, previous)
                scenes += 1
                start = decoded
                save(decoded, frame)
            else:
                # The start of a local change may be the only frame with an object.
                # Keep the end as well when the motion stops, without saving a whole pan.
                if local_change and not changed:
                    save(decoded - 1, previous)
                if (changed and not local_change) or (step and (decoded - start) % step == 0):
                    save(decoded, frame)
            local_change = changed and not cut
            previous, thumbnail = frame, current
            decoded += 1
            if progress and time.monotonic() - last_update >= 0.25:
                progress(counts())
                last_update = time.monotonic()
        if not decoded:
            raise ValueError(f"No decodable frames in {video}")
        save(decoded - 1, previous)
        result = counts()
        if preview:
            result["bytes"] = round(sample_bytes * saved / min(12, saved))
        if math.isfinite(reported) and round(reported) > decoded:
            result["reported"] = round(reported)
        return result
    finally:
        capture.release()


def neighbors(video, directory, index, digest):
    if file_digest(video) != digest:
        raise ValueError("The selected video differs from the original recording.")
    folder = Path(directory) / "images" / "train"
    folder.mkdir(parents=True)
    capture = cv2.VideoCapture(str(video))
    try:
        # Sequential decoding also works with containers that cannot seek precisely.
        for i in range(index + 6):
            if not capture.grab():
                break
            if i >= index - 5:
                ok, frame = capture.retrieve()
                if not ok:
                    raise ValueError(f"Cannot decode frame {i}")
                write_jpeg(folder / f"f{i:010d}.jpg", frame)
    finally:
        capture.release()
    if not (folder / f"f{index:010d}.jpg").exists():
        raise ValueError("Cannot decode the requested frame.")
    return {"center": index}


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("video")
    parser.add_argument("directory", type=Path)
    parser.add_argument("--step", type=int, default=30)
    parser.add_argument("--threshold", type=int, default=20)
    parser.add_argument("--frame", type=int)
    parser.add_argument("--digest")
    args = parser.parse_args()
    if args.frame is None:
        info = extract(args.video, args.directory, args.step, args.threshold, preview=True)
    else:
        info = neighbors(args.video, args.directory, args.frame, args.digest)
    (args.directory / "result.json").write_text(json.dumps(info), encoding="utf-8")
