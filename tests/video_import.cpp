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
    } catch (const std::exception &error) {
        qCritical("%s", error.what());
        return 1;
    }
}
