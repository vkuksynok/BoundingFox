"""Exercise the CLI entry points with a temporary dataset."""
import os
from contextlib import closing
from pathlib import Path
import sqlite3
import subprocess
import sys
import tempfile

app = Path(sys.argv[1]).resolve()
environment = dict(os.environ, QT_QPA_PLATFORM="offscreen", QT_FORCE_STDERR_LOGGING="1")


def run(*args, success=True):
    result = subprocess.run([app, *args], env=environment, capture_output=True, text=True)
    assert (result.returncode == 0) == success, result.stderr
    return result.stderr


with tempfile.TemporaryDirectory() as directory:
    root = Path(directory)
    dataset = root / "source"
    for name in ("a/frame", "b/frame", "missing", "invalid"):
        image = dataset / "images/train" / (name + ".ppm")
        image.parent.mkdir(parents=True, exist_ok=True)
        image.write_bytes(b"P6\n12 8\n255\n" + bytes(12 * 8 * 3))
    for name, contents in (("a/frame", "0 0.5 0.5 1 1\n0 0.25 0.5 0.500001 0.5\n0 0.75 0.25 0.25 0.25\n"),
                           ("b/frame", ""), ("invalid", "bad row\n")):
        label = dataset / "labels/train" / (name + ".txt")
        label.parent.mkdir(parents=True, exist_ok=True)
        label.write_text(contents)
    (dataset / "data.yaml").write_text("names: [person]\ntrain: images/train\n")
    training = root / "training.yaml"
    training.write_text("dataset:\n  source_yaml: source/data.yaml\nclasses: [other]\n")
    project = root / "project.db"
    broken = root / "broken.yaml"
    broken.write_text("train: images/train\n")
    run("--import", broken, project, success=False)
    assert not project.exists()
    assert not list(root.glob("*.import-*"))

    foreign = root / "foreign.db"
    with closing(sqlite3.connect(foreign)) as database, database:
        database.execute("CREATE TABLE unrelated(id INTEGER)")
    before = foreign.read_bytes()
    assert "Invalid or incomplete annotation project" in run("--export", foreign, root / "unused", success=False)
    assert foreign.read_bytes() == before

    run("--import", training, project)
    legacy = root / "legacy.sqlite"
    with closing(sqlite3.connect(project)) as current, closing(sqlite3.connect(legacy)) as db, db:
        current.backup(db)
        db.execute("DROP TABLE rejected_suggestions")
        db.execute("PRAGMA user_version = 2")
        image_id = db.execute("SELECT MIN(id) FROM images").fetchone()[0]
        for state in ("rejected", "pending"):
            db.execute("INSERT INTO suggestions(image, key, category, x, y, w, h, state) "
                       "VALUES (?, ?, 0, 1, 1, 2, 2, ?)", (image_id, state, state))
    for iteration in range(2):
        run("--export", legacy, root / f"legacy-export-{iteration}")
        with closing(sqlite3.connect(legacy)) as db:
            assert db.execute("SELECT key, state FROM suggestions").fetchall() == [("pending", "pending")]
            assert db.execute("SELECT * FROM rejected_suggestions").fetchall() == [(image_id, "rejected")]
    backups = list(root.glob("legacy.sqlite.pre-BoundingFox-*.sqlite"))
    assert len(backups) == 1
    with closing(sqlite3.connect(backups[0])) as db:
        assert db.execute("PRAGMA user_version").fetchone()[0] == 2

    # A video project created before multi-video support stores a single path/hash.
    old_video = root / "single-video.sqlite"
    with closing(sqlite3.connect(project)) as current, closing(sqlite3.connect(old_video)) as db, db:
        current.backup(db)
        db.execute("DROP INDEX video_frame")
        db.execute("ALTER TABLE images DROP COLUMN video_id")
        db.execute("DROP TABLE videos")
        db.execute("UPDATE images SET scene=1,frame=id-1,reviewed=1")
        db.execute("INSERT INTO metadata VALUES ('video','old.mp4'),('videoHash','abc')")
        db.execute("PRAGMA user_version = 4")
        before_images = db.execute("SELECT id,source,relative,revision,reviewed,frame FROM images ORDER BY id").fetchall()
        before_boxes = db.execute("SELECT * FROM boxes ORDER BY id").fetchall()
    run("--export", old_video, root / "upgraded-export")
    with closing(sqlite3.connect(old_video)) as db:
        assert db.execute("PRAGMA user_version").fetchone()[0] == 5
        assert db.execute("SELECT * FROM videos").fetchall() == [(1, 'old.mp4', 'abc', 'images/train')]
        assert db.execute("SELECT DISTINCT video_id FROM images").fetchall() == [(1,)]
        assert db.execute("SELECT id,source,relative,revision,reviewed,frame FROM images ORDER BY id").fetchall() == before_images
        assert db.execute("SELECT * FROM boxes ORDER BY id").fetchall() == before_boxes
    with closing(sqlite3.connect(next(root.glob("single-video.sqlite.pre-BoundingFox-*.sqlite")))) as db:
        assert db.execute("PRAGMA user_version").fetchone()[0] == 4
        assert db.execute("SELECT * FROM boxes ORDER BY id").fetchall() == before_boxes

    output = root / "export"
    summary = run("--export", project, str(output) + "/")
    assert "train included = 2" in summary
    assert "train held back (label errors) = 1" in summary
    assert "train held back (no annotations or empty confirmation) = 1" in summary
    boxes = [list(map(float, row.split())) for row in (output / "labels/train/a/frame.txt").read_text().splitlines()]
    assert len(boxes) == 3
    assert boxes[0] == [0, 0.5, 0.5, 1, 1]
    assert abs(boxes[1][1] - boxes[1][3] / 2) < 1e-12
    assert boxes[1][2] == 0.5 and boxes[1][4] == 0.5
    assert boxes[2] == [0, 0.75, 0.25, 0.25, 0.25]
    assert (output / "labels/train/b/frame.txt").stat().st_size == 0
    assert not list(root.glob(".yolo-export-*"))

    preserved = root / "existing"
    preserved.mkdir()
    run("--export", project, preserved, success=False)
    assert list(preserved.iterdir()) == []

    concurrent = root / "concurrent"
    command = [app, "--export", project, concurrent]
    exports = [subprocess.Popen(command, env=environment, stdout=subprocess.PIPE, stderr=subprocess.PIPE)
               for _ in range(2)]
    for process in exports:
        process.communicate(timeout=15)
    assert sorted(process.returncode for process in exports) == [0, 1]
    assert (concurrent / "labels/train/a/frame.txt").read_bytes() == (output / "labels/train/a/frame.txt").read_bytes()
    assert (concurrent / "images/train/a/frame.png").read_bytes() == (output / "images/train/a/frame.png").read_bytes()

    (dataset / "images/train/a/frame.ppm").write_bytes(b"corrupt")
    run("--export", project, root / "corrupt-output", success=False)
    assert not (root / "corrupt-output").exists()
    assert not list(root.glob(".yolo-export-*"))
