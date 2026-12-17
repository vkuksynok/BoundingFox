#pragma once

#include "dataset.h"
#include <QJsonArray>

QVector<Box> predictionBoxes(const QJsonArray &detections, const QMap<int, int> &mapping);

struct VideoImport {
    QString source;
    QString directory;
    int step = 30;
    int threshold = 20;
    QString appendTo;
    bool autolabel = true;
};

struct BatchPrediction {
    using ClassMapper = std::function<QMap<int, int>(const QJsonArray &)>;

    // Existing projects supply a snapshot and class mapper. A video import creates
    // a new project with the checkpoint's class IDs before starting prediction.
    QString projectPath;
    QVector<Image> snapshot;
    QMap<int, QVector<Box>> saved;
    int processed = 0;
    int skipped = 0;
    int added = 0;
    int decoded = 0;
    int reported = 0;
    int scenes = 0;
    int videoId = 0;
    bool resume = false;
    int reused = 0;
    QString modelDigest;
    QString runKey;
    QMap<int, QString> errors;
    QSet<int> completed;
    QSet<int> noDetections;

    void run(const QString &python, const QString &checkpoint, double confidence, const Dataset::Progress &progress,
             const ClassMapper &mapClasses, const VideoImport *video = nullptr);
};
