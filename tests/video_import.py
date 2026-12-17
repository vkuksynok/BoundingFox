"""Use real video decoding and a deterministic detector that misses short scenes."""
import os
from pathlib import Path
import subprocess
import sys
import tempfile
from unittest.mock import patch

try:
    import cv2
    import numpy as np
    import PIL
except ImportError as error:
    print("Video test requires OpenCV, NumPy and Pillow:", error)
    sys.exit(77)

sys.path.insert(0, str(Path(__file__).resolve().parents[1]))
from video_frames import extract, neighbors, file_digest


MODEL = """
from types import SimpleNamespace

class Tensor(list):
    def cpu(self):
        return self
    def tolist(self):
        return self

class YOLO:
    task = "detect"
    names = {0: "target"}
    def __init__(self, path):
        pass
    def predict(self, source, conf, verbose):
        assert conf == 0.4
        n = int(source[:, :, 2].mean() > 200)
        boxes = SimpleNamespace(xyxy=Tensor([[1, 2, 20, 25]] * n), cls=Tensor([0] * n), conf=Tensor([0.9] * n))
        return [SimpleNamespace(boxes=boxes, orig_shape=source.shape[:2], names=self.names)]
"""

with tempfile.TemporaryDirectory() as directory:
    root = Path(directory)
    video = root / "short scenes.avi"
    writer = cv2.VideoWriter(str(video), cv2.VideoWriter_fourcc(*"MJPG"), 25, (96, 64))
    assert writer.isOpened()
    for color, length in [((0, 0, 255), 6), ((255, 0, 0), 1), ((0, 255, 0), 2), ((0, 0, 0), 1)]:
        for _ in range(length):
            writer.write(np.full((64, 96, 3), color, np.uint8))
    writer.release()

    # Same basename and overlapping frame numbers, but a different recording.
    second = root / "other" / video.name
    second.parent.mkdir()
    writer = cv2.VideoWriter(str(second), cv2.VideoWriter_fourcc(*"MJPG"), 25, (96, 64))
    assert writer.isOpened()
    for color in [(20, 20, 230)] * 5 + [(180, 0, 0)]:
        writer.write(np.full((64, 96, 3), color, np.uint8))
    writer.release()
    assert extract(video, root / "boundaries", 0, 20) == {"scenes": 4, "decoded": 10, "saved": 6}
    assert extract(video, root / "every", 1, 20)["saved"] == 10
    preview = extract(video,root / "preview",3,20,preview=True)
    assert preview["saved"]==7 and preview["bytes"]>0
    neighbors(video,root / "neighbors",6,file_digest(video))
    assert (root / "neighbors/images/train/f0000000006.jpg").is_file()
    for kind in ("local","pulse","pan"):
        clip_path = root / (kind+".avi")
        writer = cv2.VideoWriter(str(clip_path),cv2.VideoWriter_fourcc(*"MJPG"),25,(640,360))
        assert writer.isOpened()
        for index in range(60):
            image = np.full((360,640,3),40,np.uint8)
            if kind=="pan":
                image[:] = np.roll(((np.arange(640)//32%2)*255).astype(np.uint8),index*10)[None,:,None]
            elif index==12 and kind=="local":
                image[130:230,270:370] = 255
            elif index==12:
                image[:] = 78
            writer.write(image)
        writer.release()
        result = extract(clip_path,root/kind,30,20)
        if kind=="pan":
            assert result["saved"]<10, result
        else:
            assert list((root/kind).rglob("*f0000000012.jpg")), result
    with patch("video_frames.cv2.VideoCapture") as capture:
        clip = capture.return_value
        clip.get.return_value = 5
        clip.read.side_effect = [(True, np.zeros((64, 96, 3), np.uint8)), (False, None)]
        assert extract(video, root / "short", 30, 20) == {
            "decoded": 1, "saved": 1, "scenes": 1, "reported": 5
        }
        clip.release.assert_called_once()
    (root / "ultralytics.py").write_text(MODEL)
    model = root / "local.pt"
    model.write_bytes(b"fixture")
    environment = dict(os.environ, PYTHONPATH=directory, QT_FORCE_STDERR_LOGGING="1")
    subprocess.run([sys.argv[1], sys.executable, model, video, root / "project with spaces", second],
                   env=environment, check=True, timeout=60)
    if len(sys.argv)>2:
        environment["QT_QPA_PLATFORM"]="offscreen"
        subprocess.run([sys.argv[2], sys.executable, model, video, second],env=environment,check=True,timeout=45)
    assert not list(root.glob(".video-import-*"))
