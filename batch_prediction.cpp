#include "batch_prediction.h"
#include "i18n.h"

#include <QDir>
#include <QCryptographicHash>
#include <QFile>
#include <QFileInfo>
#include <QJsonDocument>
#include <QJsonObject>
#include <QProcess>
#include <QTemporaryDir>
#include <algorithm>
#include <memory>
#include <stdexcept>

QVector<Box> predictionBoxes(const QJsonArray &detections, const QMap<int, int> &mapping)
{
    struct Candidate {
        Box box;
        double confidence;
    };
    QVector<Candidate> candidates;
    for (const auto &value : detections) {
        const auto detection = value.toObject();
        const auto key = detection.value("key").toString();
        const auto id = mapping.value(detection.value("id").toInt(-1), -1);
        const auto xyxy = detection.value("xyxy").toArray();
        if (id < 0 || key.isEmpty() || xyxy.size() != 4)
            continue;
        const QRectF rect(QPointF(xyxy[0].toDouble(), xyxy[1].toDouble()),
                          QPointF(xyxy[2].toDouble(), xyxy[3].toDouble()));
        if (!rect.isValid())
            continue;
        const auto confidence = detection.value("confidence").toDouble(-1);
        candidates.append({ { id, rect, "pending", key, confidence }, confidence });
    }
    std::stable_sort(candidates.begin(), candidates.end(),
                     [](const Candidate &a, const Candidate &b) { return a.confidence > b.confidence; });
    QVector<Box> additions;
    for (const auto &candidate : candidates) {
        const auto &box = candidate.box;
        const bool overlaps = std::any_of(additions.cbegin(), additions.cend(), [&](const Box &other) {
            return box.category == other.category && overlapsAtLeast(box.rect, other.rect, 0.90);
        });
        if (overlaps)
            continue;
        additions.append(box);
    }
    return additions;
}

namespace {
void writeManifest(const QString &path, const QVector<Image> &images)
{
    QFile manifest(path);
    if (!manifest.open(QIODevice::WriteOnly))
        throw std::runtime_error(manifest.errorString().toStdString());
    for (const auto &image : images) {
        const auto line = QJsonDocument(QJsonArray { image.source, QString::fromLatin1(image.digest), image.upright })
                              .toJson(QJsonDocument::Compact)
            + '\n';
        if (manifest.write(line) != line.size())
            throw std::runtime_error(manifest.errorString().toStdString());
    }
    if (!manifest.flush())
        throw std::runtime_error(manifest.errorString().toStdString());
}
}

void BatchPrediction::run(const QString &python, const QString &checkpoint, double confidence,
                          const Dataset::Progress &progress, const ClassMapper &mapClasses, const VideoImport *video)
{
    QTemporaryDir job;
    const auto script = job.filePath("predict.py");
    if (!job.isValid() || !QFile::copy(":/predict.py", script))
        throw std::runtime_error("Cannot prepare local inference.");
    const auto manifest = job.filePath("images.jsonl");
    QFile results(job.filePath("results.jsonl"));
    if (!results.open(QIODevice::ReadWrite))
        throw std::runtime_error(results.errorString().toStdString());
    QStringList args { "-B", script, "--batch", "--conf", QString::number(confidence, 'f', 2) };
    const bool append = video && !video->appendTo.isEmpty();
    const bool manual = video && !video->autolabel;
    if (manual && !append)
        throw std::runtime_error("Select an existing project for manual import.");
    std::unique_ptr<QTemporaryDir> stage;
    if (video) {
        const QFileInfo target(video->directory);
        if (!append && (target.exists() || target.isSymLink() || !target.dir().exists()))
            throw std::runtime_error("Choose a new project directory inside an existing folder.");
        QDir parent = target.dir();
        if (append) {
            Dataset existing(video->appendTo);
            parent = QDir(existing.videoStagingFolder());
            QFile known(job.filePath("videos.txt"));
            if (!known.open(QIODevice::WriteOnly))
                throw std::runtime_error(known.errorString().toStdString());
            for (const auto &source : existing.videos()) {
                const auto line = source.digest.toLatin1() + '\n';
                if (known.write(line) != line.size())
                    throw std::runtime_error(known.errorString().toStdString());
            }
            args << "--exclude-videos" << known.fileName();
            if (manual)
                args << "--frames-only";
        }
        stage = std::make_unique<QTemporaryDir>(parent.absoluteFilePath(".video-import-XXXXXX"));
        if (!stage->isValid() || !QFile::copy(":/video_frames.py", job.filePath("video_frames.py")))
            throw std::runtime_error("Cannot prepare video import. Check folder permissions.");
        args << "--video" << video->source << "--frames" << stage->path() << "--step" << QString::number(video->step)
             << "--threshold" << QString::number(video->threshold);
    }
    args << (manual ? QString("-") : checkpoint) << manifest << results.fileName();
    QProcess process;
    const auto log = job.filePath("python.log");
    process.setProcessChannelMode(QProcess::MergedChannels);
    process.setStandardOutputFile(log);
    process.start(python, args);
    if (!process.waitForStarted())
        throw std::runtime_error(process.errorString().toStdString());

    std::unique_ptr<Dataset> project;
    QMap<int, int> mapping;
    QString status = video ? TX_NOOP("Checking video") : TX_NOOP("Loading model");
    auto count = [&] { return project ? processed : decoded; };
    const auto consume = [&](const QJsonObject &record) {
        if (!project) {
            if (append && record.value("duplicate").toBool())
                throw std::runtime_error("This video is already in the project.");
            if (video && record.contains("extracting")) {
                const auto counts = record.value("extracting").toObject();
                decoded = counts.value("decoded").toInt();
                status = tx("Scanning video · %1 scenes · %2 frames saved")
                             .arg(counts.value("scenes").toInt())
                             .arg(counts.value("saved").toInt());
                return true;
            }
            const auto classes = record.value("classes").toArray();
            modelDigest = record.value("digest").toString();
            if (!manual && (classes.isEmpty() || modelDigest.isEmpty()))
                throw std::runtime_error("Model did not provide a class list.");
            if (video) {
                const auto counts = record.value("video").toObject();
                decoded = counts.value("decoded").toInt();
                reported = counts.value("reported").toInt();
                scenes = counts.value("scenes").toInt();
                const int frames = counts.value("saved").toInt();
                if (frames <= 0 || frames > decoded || scenes <= 0 || scenes > frames)
                    throw std::runtime_error("Invalid video extraction result.");
                if (append) {
                    if (!manual) {
                        if (!mapClasses)
                            throw std::runtime_error("Select a model class mapping for the open project.");
                        mapping = mapClasses(classes);
                        if (mapping.isEmpty())
                            return false;
                        if (std::none_of(mapping.cbegin(), mapping.cend(), [](int id) { return id >= 0; }))
                            throw std::runtime_error("All model classes are skipped. Edit the class mapping or add the "
                                                     "video without autolabeling.");
                    }
                    project = std::make_unique<Dataset>(video->appendTo);
                    videoId = project->appendVideo(*stage, frames, progress);
                    if (!videoId)
                        return false;
                    projectPath = video->appendTo;
                } else {
                    projectPath = Dataset::publishVideo(*stage, video->directory, frames, progress);
                    if (projectPath.isEmpty())
                        return false;
                    project = std::make_unique<Dataset>(projectPath);
                    videoId = 1;
                    for (const auto &value : classes) {
                        const int id = value.toObject().value("id").toInt();
                        mapping.insert(id, id);
                    }
                }
                snapshot = project->images(false, false, videoId);
                if (manual)
                    return true;
            } else {
                mapping = mapClasses(classes);
                if (std::none_of(mapping.cbegin(), mapping.cend(), [](int id) { return id >= 0; }))
                    return false;
                project = std::make_unique<Dataset>(projectPath);
            }
            QByteArray mappingData;
            for (auto it = mapping.cbegin(); it != mapping.cend(); ++it)
                mappingData += QByteArray::number(it.key()) + "=" + QByteArray::number(it.value()) + "/";
            runKey = modelDigest + "/" + QString::number(confidence, 'f', 2) + "/"
                + QString::fromLatin1(QCryptographicHash::hash(mappingData, QCryptographicHash::Sha256).toHex());
            if (resume) {
                const int total = snapshot.size();
                snapshot.erase(std::remove_if(snapshot.begin(), snapshot.end(),
                                              [&](const Image &image) {
                                                  return image.runKey == runKey
                                                      && (image.inference == "done" || image.inference == "none");
                                              }),
                               snapshot.end());
                reused = total - snapshot.size();
            }
            status = tx("Autolabeling %1 images").arg(snapshot.size());
            writeManifest(manifest, snapshot);
            if (process.write("start\n") < 0)
                throw std::runtime_error("Cannot start batch inference.");
            process.closeWriteChannel();
            return true;
        }

        const int index = record.value("index").toInt(-1);
        if (index != processed || index >= snapshot.size())
            throw std::runtime_error("Unexpected image index in model output.");
        const auto &image = snapshot[index];
        const auto dimensions = record.value("size").toArray();
        if (record.contains("error") || dimensions.size() != 2 || dimensions[0].toInt() != image.size.height()
            || dimensions[1].toInt() != image.size.width()) {
            const auto reason = record.value("error").toString("Image dimensions changed");
            project->addSuggestions(image.id, image.size, { }, runKey, reason, image.revision);
            errors.insert(image.id, reason);
            completed.insert(image.id);
            ++skipped;
            ++processed;
            return true;
        }
        const auto detections = record.value("boxes");
        if (!detections.isArray())
            throw std::runtime_error("Invalid batch model result.");
        const auto candidates = predictionBoxes(detections.toArray(), mapping);
        auto additions = project->addSuggestions(image.id, image.size, candidates, runKey, { }, image.revision);
        if (candidates.isEmpty())
            noDetections.insert(image.id);
        completed.insert(image.id);
        ++processed;
        added += additions.size();
        if (!video && !additions.isEmpty())
            saved.insert(image.id, std::move(additions));
        return true;
    };
    const auto stop = [&] {
        if (process.state() != QProcess::NotRunning) {
            process.kill();
            process.waitForFinished();
        }
    };
    try {
        QByteArray buffer;
        while (true) {
            if (!progress(count(), status)) {
                stop();
                return;
            }
            buffer.append(results.readAll());
            int start = 0;
            while (true) {
                const int end = buffer.indexOf('\n', start);
                if (end < 0)
                    break;
                if (!progress(count(), status)
                    || !consume(QJsonDocument::fromJson(buffer.mid(start, end - start)).object())) {
                    stop();
                    return;
                }
                start = end + 1;
            }
            buffer.remove(0, start);
            if (process.state() == QProcess::NotRunning && results.atEnd())
                break;
            process.waitForFinished(150);
        }
        if (process.exitStatus() != QProcess::NormalExit || process.exitCode() != 0) {
            QFile details(log);
            if (details.open(QIODevice::ReadOnly))
                details.seek(qMax<qint64>(0, details.size() - 2500));
            throw std::runtime_error(
                ("Model or video processing failed.\n" + QString::fromUtf8(details.readAll())).toStdString());
        }
        if (!project || (!manual && processed != snapshot.size()))
            throw std::runtime_error("Model stopped before returning all image results.");
    } catch (...) {
        stop();
        throw;
    }
}
