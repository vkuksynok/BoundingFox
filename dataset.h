#pragma once

#include <QColor>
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
    // Editing aids for the current session. They are not stored in the project.
    bool hidden = false;
    bool locked = false;
    bool isLocked() const { return locked && !suggestionOnly(); }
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
    int videoId = 0; // Zero denotes an image imported without a source recording.
    QPair<int, int> sceneKey() const { return {videoId, scene}; }
};

struct VideoSource {
    QString path;
    QString digest;
    QString folder;
};

struct ExportOptions {
    bool reviewedOnly = false;
    bool requireValidation = false;
    bool skipConflicts = false;
    bool remapIds = false;
    int validation = 0;
    int test = 0;
    QString verifyPython;
    bool splitByVideo = false;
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
    QVector<Image> images(bool includeSuggestions = true, bool includeRemoved = false, int videoId = -1) const;
    QMap<int, QString> classes() const;
    // Display color of every class. Classes without a stored color get a default.
    QMap<int, QColor> classColors() const;
    void setClassColors(const QMap<int, QColor> &colors);
    qint64 nextClassId() const;
    void updateClasses(const QMap<int, QString> &original, const QMap<int, QString> &names,
                       const QMap<int, int> &merges = {});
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
    QMap<int, VideoSource> videos() const;
    QString videoSource(int videoId = 1) const;
    QString videoHash(int videoId = 1) const;
    QString videoStagingFolder() const;
    int appendVideo(QTemporaryDir &stage, int frameCount, const Progress &progress = {});
    int addFrame(const QString &file, int scene, int frame, int videoId = 1);
    QStringList notices() const;

private:
    Dataset(const QString &database, bool initialize);
    bool importYaml(const QString &filename, const Progress &progress, bool uprightLabels);
    QString videoRoot() const;
    QSqlDatabase db;
};
