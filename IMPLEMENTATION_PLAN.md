# BoundingFox

BoundingFox is an offline C++ editor for axis-aligned YOLO object detection boxes. It supports still images and local videos. See [the user guide](README.md) for the current Windows build, project migration and export checks.

Valid imported labels and boxes drawn by hand are annotations immediately. **Every model suggestion requires explicit approval of that individual box before it can enter a training export.** Editing a suggestion, saving the project, and navigating between images leave it pending.

## 1. Import and export YOLO datasets

- Open Ultralytics `data.yaml`, resolve image directories or image lists and their splits, and load class names and matching label files. Preserve class IDs and train, validation, and test assignments.
- Load existing boxes as editable annotations and record their imported origin. Keep the input dataset read-only in the app. Store edits and review state in a local project database.
- Record whether the source label file was missing, empty, populated, or invalid. Treat valid existing rows as annotations on first import. Reopening a project restores edits and suggestion decisions. Flag malformed rows, unknown class IDs, non-finite values, and invalid box bounds with the file, line, and reason. Require the reviewer to correct or explicitly discard them before exporting the affected image.
- Use a stable image ID and retain its source path relative to the dataset root, dimensions, and split. Preserve subdirectories in the export to keep repeated basenames distinct. Report conflicting split membership and block publication while any output paths collide, including label paths for images with different extensions and the same stem. Report unreadable images with their paths.
- Export a separate YOLO dataset with its own `data.yaml`, images, and labels. Stage and validate it before publishing the output directory.

### Create a project from a video

Use **Project → Import Video & Autolabel** and select a local video. Choose a detection checkpoint under **Model → Choose .pt Model** if needed. The selected Python environment needs Ultralytics, PyTorch, OpenCV, NumPy and Pillow. Choose a new project folder.

| Sampling option | Frames saved |
| --- | --- |
| Scene and local changes + regular samples | The endpoints of each detected scene, local changes and a frame every 30 frames by default. The interval restarts at each cut. |
| Scene and local changes only | Both endpoints of each detected scene and samples around local changes. A one-frame scene contributes one image. |
| Every frame | Every decoded frame, including visually similar transitions and brief events within a shot. This takes the most space and inference time. |

Scene detection compares every adjacent pair of downscaled color frames. The detector considers the largest channel change per pixel, averaged globally and in local tiles, and discounts coherent translation. Lower values catch smaller changes and can split camera motion into extra scenes. Similar shots and gradual transitions can be missed. Use **Every frame** if losing a single decoded frame is unacceptable.

The new folder contains `project.sqlite`, `data.yaml` and full-resolution JPEGs under `images/train`. Filenames encode the scene number (starting at 1) and source frame index (starting at 0). All checkpoint classes are available for drawing. If the folder moves, use **Project → Relink image folder**. Reopen `project.sqlite` to resume work. Cancellation before publication discards the staged files. Stopping inference leaves all selected frames and completed suggestions in the project.

Review **Unlabeled** for frames without boxes. Draw one or more boxes with **B**, or press **E** to confirm a genuinely empty frame. Check **Pending only** for proposed boxes and for additional objects the model missed. **Project → Export** writes a separate training dataset after review.

## 2. Build the manual editor

- Use a single window with an image queue, a zoomable and pannable `QGraphicsView` canvas, and a box list.
- Support drawing, moving, resizing, reclassifying, and deleting boxes. Add undo and redo, autosave, and keyboard shortcuts for navigating images and switching classes.
- Define box geometry once in full-resolution image coordinates. Convert YOLO normalized center and size at the file boundary. Apply the same orientation convention to the displayed image, labels, and export. Test a non-square image, a box touching the last row and column, and an EXIF-rotated JPEG. Zooming and panning must leave saved coordinates unchanged.
- Filter the queue by suggestion status and jump to the next pending suggestion. Distinguish pending boxes visually from annotations.
- Verify a manual import and export on a small dataset copy before adding inference. Check coordinates, class IDs, split assignments, and session recovery.

## 3. Add local inference and individual review

- Load local Ultralytics YOLO detection `.pt` checkpoints directly through a Python worker. Select the Python executable from the local training environment. Validate that prediction coordinates use the same pixel orientation and dimensions as the editor. Support the current image and all imported images across splits.
- Map model classes to dataset classes explicitly. Support running on selected images and classes so a person-only pass can supplement existing labels.
- Run inference in a background worker with progress and cancellation. Save suggestions independently from annotations. Flag likely duplicates and preserve prior decisions when repeating the same model and settings.
- Give suggestions pending, approved, and rejected states. Allow changes to coordinates and class while pending. Approval records the current box in a single transaction. Undo restores the pending state and removes the box from subsequent exports. The approval shortcut applies to the selected box only.
- Give each approved annotation a unique link to its source suggestion so a retried approval produces exactly one box. Commit background results one image at a time. After cancellation or restart, retain completed images and retry any interrupted image without duplicating suggestions or reversing review decisions.

## 4. Export annotations

- Export valid imported boxes, hand-drawn boxes, and individually approved suggestions. Manual edits to an annotation take effect immediately. Editing a pending suggestion leaves it pending. The inference worker writes only suggestion records.
- Determine export eligibility per box. An image with exportable annotations can be exported even when it has pending or rejected suggestions. Include its eligible boxes without a whole-image sign-off.
- Preserve an explicitly empty source label file on round trip. When an image has no annotation and its source label was missing, hold it back until the user marks it empty or adds an annotation. Apply the same rule after the last annotation is deleted. A pending or rejected suggestion alone cannot establish that an image is empty.
- Build the export from one consistent project snapshot. Write a zero-byte label file for an included empty image. Show included and held-back image counts by split and reason, plus the number of pending suggestions omitted. Check the training loader's observed counts, including how it handles empty label files, against the export summary.
- Stage beside a fresh destination outside the input dataset. Resolve paths before writing, validate image/label pairs and split paths, then publish by renaming the staged directory. If validation fails, disk space runs out, or the destination already exists, leave the source and any previous export intact.

## 5. Pilot and package

Run a small pilot on samples from both datasets and keep their class maps separate. If a combined dataset is needed later, define a shared class map and remap IDs explicitly during export.

Use a small synthetic fixture with known expected files and rows for automated acceptance checks. Include two same-named images in different folders, one malformed row, a missing label, and a reviewed empty image. Export an imported box immediately, then draw a second box on the same image and export again. Verify both rows appear without an approval action. Add two suggestions, edit one and approve the other. After restart, expect exactly three rows in that image’s label file. Rejecting the pending suggestion should leave those rows unchanged. In a separate run, undo the approval and verify that only the imported and hand-drawn rows remain.

Install the release package on a clean supported Linux system and run the import, edit, restart, inference, and export workflow offline with a local model. Record the tested distribution and architecture, package the required Qt plugins and runtime libraries or declare their package dependencies, and document where the project database is stored.

The first release is ready when an annotator can open a YOLO dataset, run the supplied model on selected images, edit and approve individual suggestions, resume after restarting, and train from the exported dataset. Verify that pending, edited-but-pending, rejected, and approval-undone suggestions stay out of training exports after restart and repeated inference. Validate the supplied model early while the manual editor and dataset round trip proceed independently.

## References

- [Ultralytics object detection dataset format](https://docs.ultralytics.com/datasets/detect)
- [Qt Graphics View documentation](https://doc.qt.io/qt-6/qgraphicsview.html)
- [PyTorch model loading documentation](https://docs.pytorch.org/tutorials/beginner/saving_loading_models.html)
