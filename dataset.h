#pragma once

#include <QHash>
#include <QImage>
#include <QMap>
#include <QRectF>
#include <QSet>
#include <QSize>
#include <QSqlDatabase>
#include <QStringList>
#include <QVector>
#include <functional>

class QTemporaryDir;

bool overlapsAtLeast(const QRectF &first, const QRectF &second, double minimumIoU);

struct Box {
    int category;
    QRectF rect;
    QString origin;
    QString suggestionKey = { };
    double confidence = -1;
    bool suggestionOnly() const { return origin == "pending" || origin == "rejected"; }
};

struct Image {
    int id;
    QString source;
    QString relative;
    QString split;
    QSize size;
    QString labelState;
    QStringList issues;
    bool empty;
    QVector<Box> boxes;
    bool removed = false;
    int revision = 0;
    QByteArray digest;
    bool upright = false;
    bool reviewed = false;
    QString inference;
    QString inferenceError;
    QString runKey;
    int scene = 0;
    int frame = -1;
};

struct ExportOptions {
    bool reviewedOnly = false;
    bool requireValidation = false;
    bool skipConflicts = false;
    bool remapIds = false;
    int validation = 0;
    int test = 0;
    QString verifyPython;
};

struct ExportPlan {
    QMap<int, QString> splits;
    QMap<int, int> categories;
    QMap<QString, int> counts;
    QStringList warnings;
    QStringList errors;
    QString summary() const;
};

QImage checkedImage(const Image &image);

class Dataset {
public:
    explicit Dataset(const QString &database);
    ~Dataset();
    Dataset(const Dataset &) = delete;
    Dataset &operator=(const Dataset &) = delete;
    using Progress = std::function<bool(int, const QString &)>;
    using ReviewBatch = QMap<int, QHash<QString, Box>>;
    static bool create(const QString &database, const QString &filename, const Progress &progress = { },
                       bool uprightLabels = false);
    static QString publishVideo(QTemporaryDir &stage, const QString &directory, int frameCount,
                                const Progress &progress = { });
    QVector<Image> images(bool includeSuggestions = true, bool includeRemoved = false) const;
    QMap<int, QString> classes() const;
    QVector<int> ensureClasses(const QStringList &names);
    void save(Image &image);
    void setImageRemoved(int id, bool removed, int revision = -1);
    bool setSuggestionsRejected(const ReviewBatch &batch, bool rejected, const Progress &progress = { });
    QVector<Box> addSuggestions(int image, const QSize &size, const QVector<Box> &boxes, const QString &runKey = { },
                                const QString &error = { }, int revision = -1);
    ExportPlan plan(const ExportOptions &options = { }) const;
    QString exportTo(const QString &destination, const Progress &progress = { }, const ExportOptions &options = { });
    bool relocate(const QString &root, const Progress &progress = { }, bool trustLegacyFiles = false);
    QString root() const;
    QString videoSource() const;
    QString videoHash() const;
    int addFrame(const QString &file, int scene, int frame);
    QStringList notices() const;

private:
    Dataset(const QString &database, bool initialize);
    bool importYaml(const QString &filename, const Progress &progress, bool uprightLabels);
    QSqlDatabase db;
};
