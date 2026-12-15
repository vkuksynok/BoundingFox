#include "dataset.h"

#include <QCoreApplication>
#include <QDir>
#include <QFile>
#include <QTemporaryDir>
#include <stdexcept>

namespace {
void check(bool condition, const char *message)
{
    if (!condition)
        throw std::runtime_error(message);
}

void write(const QString &path, const QByteArray &contents)
{
    QFile file(path);
    check(file.open(QIODevice::WriteOnly) && file.write(contents) == contents.size(), "fixture write failed");
}

int exportedBoxes(const QString &directory)
{
    QFile file(directory + "/labels/train/frame.txt");
    check(file.open(QIODevice::ReadOnly), "export label missing");
    return file.readAll().count('\n');
}
}

int main(int argc, char **argv)
{
    QCoreApplication app(argc, argv);
    try {
        QTemporaryDir fixture;
        check(fixture.isValid(), "cannot create fixture");
        const auto source = fixture.filePath("source");
        check(QDir().mkpath(source + "/images/train"), "fixture image directory");
        check(QDir().mkpath(source + "/labels/train"), "fixture label directory");
        write(source + "/images/train/frame.ppm", "P6\n12 8\n255\n" + QByteArray(12 * 8 * 3, '\0'));
        write(source + "/labels/train/frame.txt", "0 0.5 0.5 0.5 0.5\n");
        write(source + "/data.yaml", "names: [person]\ntrain: images/train\n");
        const auto path = fixture.filePath("review.sqlite");
        check(Dataset::create(path, source + "/data.yaml"), "import failed");

        Image beforeApproval;
        {
            Dataset project(path);
            const auto classIds = project.ensureClasses({"person", "Truck", " car ", "truck"});
            check(classIds == QVector<int>({0, 1, 2, 1}), "new class IDs or duplicate name handling");
            auto image = project.images().first();
            image.boxes.append({0, QRectF(1, 1, 2, 2), "manual"});
            project.save(image);
            const QVector<Box> predictions{
                {0, QRectF(4, 2, 3, 2), "pending", "one"},
                {2, QRectF(6, 2, 3, 2), "pending", "two"}};
            check(project.addSuggestions(image.id, image.size, predictions).size() == 2, "batch suggestions not saved");
            image = project.images().first();
            image.boxes[2].rect.moveLeft(3);
            project.save(image);
            auto target = fixture.filePath("pending");
            check(project.exportTo(target).contains("Pending suggestions omitted = 2"), "pending count");
            check(exportedBoxes(target) == 2, "pending box leaked into export");
            beforeApproval = image;
            image.boxes[3].origin = "approved";
            project.save(image);
        }
        {
            Dataset project(path);
            auto image = project.images().first();
            check(project.classes().value(1) == "Truck" && project.classes().value(2) == "car",
                  "new classes did not persist");
            const auto target = fixture.filePath("approved");
            check(image.boxes[2].origin == "approved" && image.boxes[2].suggestionKey == "two", "approval not persisted");
            check(image.boxes[3].origin == "pending" && image.boxes[3].rect.left() == 3, "pending edit not persisted");
            project.exportTo(target);
            check(exportedBoxes(target) == 3, "approved box should be exported exactly once");
            const auto exportProject = fixture.filePath("exported.sqlite");
            check(Dataset::create(exportProject, target + "/data.yaml"), "export with new classes did not re-import");
            auto reimported = Dataset(exportProject).images().first();
            check(reimported.boxes.last().category == 2, "approved box lost the newly created class");
            image.boxes[3].origin = "rejected";
            project.save(image);
            auto reopened = Dataset(path).images().first();
            check(reopened.boxes.size() == 3, "rejected box survived reopening");
            project.save(reopened);
            check(project.addSuggestions(image.id, image.size, {
                {0, QRectF(4, 2, 3, 2), "pending", "one"},
                {2, QRectF(6, 2, 3, 2), "pending", "two"}}).isEmpty(),
                "repeated inference duplicated reviewed boxes");
            const auto afterRejection = fixture.filePath("rejected");
            project.exportTo(afterRejection);
            check(exportedBoxes(afterRejection) == 3, "rejected suggestion altered export");
            project.save(beforeApproval);
            const auto afterUndo = fixture.filePath("undone");
            project.exportTo(afterUndo);
            check(exportedBoxes(afterUndo) == 2, "undone approval leaked into export");
            project.setImageRemoved(image.id, true);
            check(Dataset(path).images().isEmpty(), "removed image returned after reopening");
            check(project.addSuggestions(image.id, image.size, {{0, QRectF(1, 1, 2, 2), "pending", "late"}}).isEmpty(),
                  "late batch result added to a removed image");
            const auto removedExport = fixture.filePath("removed");
            check(project.exportTo(removedExport).contains("Pending suggestions omitted = 0"), "removed pending count");
            check(!QFile::exists(removedExport + "/images/train/frame.ppm") &&
                  !QFile::exists(removedExport + "/labels/train/frame.txt"), "removed image or labels exported");
            check(QFile::exists(image.source) && QFile::exists(source + "/labels/train/frame.txt"), "source files lost");
            project.setImageRemoved(image.id, false);
            auto restored = Dataset(path).images().first();
            check(restored.id == image.id && restored.boxes.size() == beforeApproval.boxes.size(),
                  "restoring lost the image or its boxes");
            const auto restoredExport = fixture.filePath("restored");
            check(project.exportTo(restoredExport).contains("Pending suggestions omitted = 2"), "restored pending count");
            check(exportedBoxes(restoredExport) == 2, "restored labels differ");
            for (auto &box : restored.boxes)
                if (box.suggestionKey == "two")
                    box.origin = "approved";
            project.save(restored);
            const auto fresh = project.addSuggestions(image.id, image.size, {
                {0, QRectF(3.1, 2, 6, 4), "pending", "near-imported"},
                {0, QRectF(1, 1, 1.9, 2), "pending", "near-manual"},
                {0, QRectF(3.05, 2, 3, 2), "pending", "near-pending"},
                {2, QRectF(6.05, 2, 3, 2), "pending", "near-approved"},
                {1, QRectF(3.1, 2, 6, 4), "pending", "different-class"},
                {0, QRectF(3, 2, 6, 2), "pending", "different-shape"},
                {0, QRectF(4, 2, 6, 4), "pending", "shifted"}});
            check(fresh.size() == 3 && fresh[0].suggestionKey == "different-class" &&
                  fresh[1].suggestionKey == "different-shape" && fresh[2].suggestionKey == "shifted",
                  "same-class near-duplicate filtering");

            Dataset::ReviewBatch group;
            const auto beforeBulk = project.images().first();
            for (const auto &box : beforeBulk.boxes) {
                if (box.suggestionKey == "one" || box.suggestionKey == "different-class")
                    group[image.id].insert(box.suggestionKey, box);
            }
            const auto pendingCount = [&] {
                int count = 0;
                const auto boxes = Dataset(path).images().first().boxes;
                for (const auto &box : boxes)
                    count += box.origin == "pending";
                return count;
            };
            check(!project.setSuggestionsRejected(group, true, [](int processed, const QString &) {
                return processed == 0;
            }) && pendingCount() == 4, "cancelled bulk review partially committed");
            check(project.setSuggestionsRejected(group, true) && pendingCount() == 2, "bulk rejection");
            check(Dataset(path).images().first().boxes.size() == 5, "bulk rejection kept box records");
            check(project.addSuggestions(image.id, image.size, group[image.id].values().toVector()).isEmpty(),
                  "batch rejection was forgotten on repeated inference");
            auto stale = group;
            stale[image.id].insert("missing", {0, QRectF(1, 1, 2, 2), "pending", "missing"});
            bool failed = false;
            try {
                project.setSuggestionsRejected(stale, false);
            } catch (const std::exception &) {
                failed = true;
            }
            check(failed && pendingCount() == 2, "stale bulk undo partially committed");
            check(project.setSuggestionsRejected(group, false) && pendingCount() == 4, "bulk undo");
            const auto undone = project.images().first();
            for (const auto &box : undone.boxes) {
                if (group[image.id].contains(box.suggestionKey)) {
                    const auto prior = group[image.id].value(box.suggestionKey);
                    check(box.origin == "pending" && box.rect == prior.rect && box.category == prior.category,
                          "bulk undo lost edited geometry or class");
                }
            }
        }
    } catch (const std::exception &error) {
        qCritical("%s", error.what());
        return 1;
    }
}
