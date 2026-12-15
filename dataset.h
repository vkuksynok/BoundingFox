#pragma once

#include <QHash>
#include <QMap>
#include <QRectF>
#include <QSet>
#include <QSize>
#include <QSqlDatabase>
#include <QStringList>
#include <QVector>
#include <functional>

bool overlapsAtLeast(const QRectF &first, const QRectF &second, double minimumIoU);

struct Box {
    int category;
    QRectF rect;
    QString origin;
    QString suggestionKey = {};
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
};

class Dataset {
public:
    explicit Dataset(const QString &database);
    ~Dataset();
    Dataset(const Dataset &) = delete;
    Dataset &operator=(const Dataset &) = delete;
    using Progress = std::function<bool(int, const QString &)>;
    using ReviewBatch = QMap<int, QHash<QString, Box>>;
    static bool create(const QString &database, const QString &filename, const Progress &progress = {});
    QVector<Image> images(bool includeSuggestions = true) const;
    QMap<int, QString> classes() const;
    QVector<int> ensureClasses(const QStringList &names);
    void save(const Image &image);
    void setImageRemoved(int id, bool removed);
    bool setSuggestionsRejected(const ReviewBatch &batch, bool rejected, const Progress &progress = {});
    QVector<Box> addSuggestions(int image, const QSize &size, const QVector<Box> &boxes);
    QString exportTo(const QString &destination, const Progress &progress = {});

private:
    Dataset(const QString &database, bool initialize);
    bool importYaml(const QString &filename, const Progress &progress);
    QSqlDatabase db;
};
