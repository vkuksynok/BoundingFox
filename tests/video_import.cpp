#include "batch_prediction.h"
#include "workbench_queue.h"

#include <QCoreApplication>
#include <QDir>
#include <QFileInfo>
#include <stdexcept>

namespace {
void check(bool condition, const char *message)
{
    if (!condition)
        throw std::runtime_error(message);
}
}

int main(int argc, char **argv)
{
    QCoreApplication app(argc, argv);
    try {
        const auto args = app.arguments();
        const auto python = args.at(1);
        const auto model = args.at(2);
        const VideoImport video { args.at(3), args.at(4), 3, 20 };
        const auto proceed = [](int, const QString &) { return true; };
        BatchPrediction batch;
        batch.run(python, model, 0.4, proceed, { }, &video);
        check(batch.scenes == 4 && batch.decoded == 10 && batch.processed == 7 && !batch.skipped,
              "Video counts differ from the fixture");
        Dataset project(batch.projectPath);
        auto images = project.images();
        check(images.size() == 7, "Frame lost during import");
        check(images.first().scene == 1 && images.at(3).scene == 2 && images.at(3).frame == 6,
              "Video source indices or scene IDs lost");
        check(!project.videoHash().isEmpty() && images.at(3).inference == "none" && images[0].inference == "done",
              "Missing video or inference metadata");
        const int expected[] = { 0, 3, 5, 6, 7, 8, 9 };
        for (int i = 0; i < images.size(); ++i) {
            const auto &image = images.at(i);
            check(QFileInfo(image.source).isFile()
                      && image.source.endsWith(QString("_f%1.jpg").arg(expected[i], 10, 10, QChar('0'))),
                  "Incorrect frame or stale path");
            check(!image.empty && image.labelState == "missing" && image.size == QSize(96, 64),
                  "Missing detections are not confirmed empty labels");
        }
        check(project.classes().value(0) == "target" && batch.added == 3, "Missing model classes or boxes");
        check(images.first().boxes.first().origin == "pending", "Suggestion was auto-approved");
        ImageQueueModel queue(images);
        queue.rebuild(ImageQueueModel::Pending);
        check(queue.rowCount() == 3, "Wrong pending count");
        queue.rebuild(ImageQueueModel::Unlabeled);
        check(queue.rowCount() == 4 && queue.index(0).data(Qt::UserRole).toInt() == 3,
              "One-frame scene missing from manual review");
        images[3].boxes.append({ 0, QRectF(2, 2, 10, 10), "manual" });
        project.save(images[3]);
        queue.updateImage(3, true);
        check(queue.rowCount() == 4, "First manual box interrupted editing");
        queue.updateImage(3);
        check(queue.rowCount() == 3, "Manual annotation still queued");
        const auto summary = project.exportTo(video.directory + "-export");
        check(summary.contains("train included = 1") && summary.contains("Pending suggestions omitted = 3"),
              "Unreviewed frames leaked into training");

        BatchPrediction retry;
        retry.projectPath = batch.projectPath;
        retry.snapshot = project.images();
        retry.run(python, model, 0.4, proceed, [](const QJsonArray &) { return QMap<int, int> { { 0, 0 } }; });
        check(retry.processed == 7 && retry.added == 0, "Batch retry duplicated suggestions");
        BatchPrediction completed;
        completed.resume = true;
        completed.projectPath = batch.projectPath;
        completed.snapshot = project.images();
        completed.run(python, model, 0.4, proceed, [](const QJsonArray &) { return QMap<int, int> { { 0, 0 } }; });
        check(completed.processed == 0 && completed.reused == 7, "Resume repeated completed predictions");
        auto annotated = project.images();
        for (auto &item : annotated) {
            for (auto &box : item.boxes)
                if (box.origin == "pending")
                    box.origin = "approved";
            item.empty = item.boxes.isEmpty();
            item.reviewed = true;
            project.save(item);
        }
        ExportOptions options;
        options.reviewedOnly = true;
        options.validation = 25;
        options.test = 25;
        options.requireValidation = true;
        const auto plan = project.plan(options);
        check(plan.errors.isEmpty() && plan.counts.value("train included") == 4
                  && plan.counts.value("val included") == 2 && plan.counts.value("test included") == 1,
              "Scene assignment was not preserved");
        const auto dest = video.directory + "-split";
        project.exportTo(dest, proceed, options);
        check(QFileInfo::exists(dest + "/images/val/s00000003_f0000000007.jpg"), "Validation image missing");
        const auto id = project.addFrame(images.first().source, 1, 1);
        check(project.addFrame(images.first().source, 1, 1) == id && project.images().size() == 8,
              "Adding an adjacent frame twice duplicated it");

        bool refusedOverwrite = false;
        try {
            BatchPrediction duplicate;
            duplicate.run(python, model, 0.4, proceed, { }, &video);
        } catch (const std::runtime_error &) {
            refusedOverwrite = true;
        }
        check(refusedOverwrite && Dataset(batch.projectPath).images().at(3).boxes.size() == 1,
              "Video import overwrote a reviewed project");

        auto cancelled = video;
        cancelled.directory += "-cancelled";
        BatchPrediction before;
        before.run(
            python, model, 0.4, [](int, const QString &stage) { return stage != "Publishing video project"; }, { },
            &cancelled);
        check(before.projectPath.isEmpty() && !QFileInfo::exists(cancelled.directory),
              "Cancelled extraction published an incomplete project");
        BatchPrediction after;
        after.run(
            python, model, 0.4,
            [](int count, const QString &stage) { return !stage.startsWith("Autolabeling") || count < 1; }, { },
            &cancelled);
        check(after.processed == 1 && Dataset(after.projectPath).images().size() == 7 && after.added == 1,
              "Cancellation during inference lost the review project");
        BatchPrediction resume;
        resume.projectPath = after.projectPath;
        resume.resume = true;
        resume.snapshot = Dataset(after.projectPath).images();
        resume.run(python, model, 0.4, proceed, [](const QJsonArray &) { return QMap<int, int> { { 0, 0 } }; });
        check(resume.reused == 1 && resume.processed == 6 && resume.added == 2, "Interrupted run didn't resume");

        const auto firstVideo = project.images();
        const VideoImport another { args.at(5), { }, 3, 20, batch.projectPath };
        const auto map = [](const QJsonArray &) { return QMap<int, int> { { 0, 0 } }; };
        BatchPrediction rolledBack;
        rolledBack.run(
            python, model, 0.4, [](int, const QString &stage) { return stage != "Adding video to project"; }, map,
            &another);
        check(rolledBack.projectPath.isEmpty() && project.videos().size() == 1
                  && project.images().size() == firstVideo.size(),
              "Cancelled append changed the original project");
        BatchPrediction appended;
        appended.run(python, model, 0.4, proceed, map, &another);
        check(appended.videoId == 2 && appended.processed == 4 && appended.added == 3 && appended.snapshot.size() == 4,
              "Batch must process only the appended recording");
        Dataset reopened(batch.projectPath);
        const auto sources = reopened.videos();
        check(sources.size() == 2 && sources[1].digest != sources[2].digest
                  && QFileInfo(sources[1].path).fileName() == QFileInfo(sources[2].path).fileName(),
              "Video source identity lost after reopening");
        const auto combined = reopened.images();
        check(combined.size() == 12, "Unexpected combined project size");
        for (int i = 0; i < firstVideo.size(); ++i) {
            check(firstVideo[i].id == combined[i].id && firstVideo[i].source == combined[i].source
                      && firstVideo[i].revision == combined[i].revision
                      && firstVideo[i].reviewed == combined[i].reviewed
                      && firstVideo[i].boxes.size() == combined[i].boxes.size()
                      && firstVideo[i].digest == combined[i].digest,
                  "Previously reviewed images changed");
        }
        auto newImages = reopened.images(true, false, 2);
        check(newImages.first().frame == 0 && newImages.first().scene == 1
                  && newImages.first().source != firstVideo.first().source
                  && newImages.first().boxes.first().origin == "pending",
              "Cross-video frame collision");
        ImageQueueModel grouped(combined);
        grouped.groupNames = { { 1, "A" }, { 2, "B" } };
        grouped.rebuild(ImageQueueModel::Scenes);
        check(grouped.rowCount() == 8 && grouped.visibleImages() == 6, "Scene numbers collided across videos");
        grouped.collapsed.insert(1);
        grouped.rebuild(ImageQueueModel::All);
        check(grouped.visibleImages() == 4 && grouped.nearest(0).data(Qt::UserRole).toInt() == 8,
              "Collapsed group still visible");
        grouped.selectedVideo = 1;
        grouped.rebuild(ImageQueueModel::All);
        check(grouped.rowCount() == 8 && grouped.index(1).data(Qt::UserRole).toInt() == 7,
              "Single-video filter or chronological order failed");
        grouped.selectedVideo = 2;
        grouped.rebuild(ImageQueueModel::Unlabeled);
        check(grouped.rowCount() == 1, "Video and annotation filters do not compose");
        for (auto &item : newImages) {
            for (auto &box : item.boxes)
                box.origin = "approved";
            item.empty = item.boxes.isEmpty();
            item.reviewed = true;
            reopened.save(item);
        }
        const auto multi = video.directory + "-multi";
        reopened.exportTo(multi, proceed, options);
        check(QFileInfo::exists(multi + "/images/train/s00000001_f0000000000.jpg")
                  && QFileInfo::exists(multi + "/images/test/video-0002/s00000001_f0000000000.jpg"),
              "Combined export lost a recording or mixed scene IDs");
        options.splitByVideo = true;
        options.validation = 50;
        options.test = 0;
        const auto whole = reopened.plan(options);
        check(whole.errors.isEmpty() && whole.counts.value("train included") == 7
                  && whole.counts.value("val included") == 4 && whole.splits.value(newImages.first().id) == "val",
              "Video-based splitting mixed the recordings");
        const int secondId = reopened.addFrame(newImages.first().source, 1, 1, 2);
        check(secondId != id && reopened.images(true, false, 2).last().frame == 1,
              "Nearby frame was attached to the wrong recording");
        bool duplicateBlocked = false;
        try {
            BatchPrediction repeated;
            repeated.run(python, model, 0.4, proceed, map, &another);
        } catch (const std::runtime_error &error) {
            duplicateBlocked = QString::fromUtf8(error.what()).contains("already in the project");
        }
        check(duplicateBlocked && reopened.videos().size() == 2, "Duplicate video was not detected");
        auto manualVideo = another;
        manualVideo.appendTo = after.projectPath;
        manualVideo.autolabel = false;
        BatchPrediction manual;
        manual.run(python, { }, 0.4, proceed, { }, &manualVideo);
        check(manual.processed == 0 && manual.snapshot.size() == 4
                  && Dataset(after.projectPath).images(true, false, 2).first().inference.isEmpty(),
              "Manual-only import required a model or recorded predictions");
        const auto mixedPath = video.directory + "-mixed.sqlite";
        check(Dataset::create(mixedPath, video.directory + "/data.yaml"), "Failed to import a still dataset");
        auto mixedVideo = another;
        mixedVideo.appendTo = mixedPath;
        Dataset mixed(mixedPath);
        const auto otherClass = mixed.ensureClasses({ "other" }).first();
        BatchPrediction mapped;
        mapped.run(
            python, model, 0.4, proceed, [&](const QJsonArray &) { return QMap<int, int> { { 0, otherClass } }; },
            &mixedVideo);
        const auto appendedStill = mixed.images(true, false, 1);
        check(appendedStill.size() == 4 && !appendedStill[0].boxes.isEmpty()
                  && appendedStill[0].boxes.first().category == otherClass,
              "Video append ignored project mapping");
        check(appendedStill[0].source.startsWith(QFileInfo(mixedPath).absoluteFilePath() + ".media/"),
              "Video append wrote into the imported source tree");
        check(mixed.images().first().videoId == 0, "Original images assigned to the new recording");
    } catch (const std::exception &error) {
        qCritical("%s", error.what());
        return 1;
    }
}
