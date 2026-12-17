#pragma once

#include "dataset.h"
#include <QCache>
#include <QAbstractListModel>
#include <QListView>
#include <QSet>
#include <QStyledItemDelegate>
#include <QThreadPool>

class ImageQueueModel final : public QAbstractListModel {
public:
    enum Role { HeaderVideo = Qt::UserRole + 1, GroupExpanded, GroupCount };
    enum Filter {
        All,
        Pending,
        Unlabeled,
        LowConfidence,
        Unreviewed,
        EmptyConflict,
        Issues,
        NotRun,
        Failed,
        NoDetections,
        Scenes,
        Duplicates
    };
    static bool isUnlabeled(const Image &image);
    explicit ImageQueueModel(const QVector<Image> &images)
        : images(images)
    {
    }
    int rowCount(const QModelIndex &parent = { }) const override;
    QVariant data(const QModelIndex &index, int role) const override;
    Qt::ItemFlags flags(const QModelIndex &index) const override;
    void rebuild(Filter filter);
    void updateImage(int imageRow, bool keepEditing = false);
    QModelIndex nearest(int imageRow) const;
    int totalImages() const { return total; }
    int visibleImages() const { return int(visible.size()) - headerCount; }
    int selectedVideo = -1;
    QSet<int> collapsed;
    QMap<int, QString> groupNames;
    double confidenceLimit = 0.5;
    QSet<int> duplicateIds;
    const QSet<int> &pendingImageRows() const { return pendingRows; }

private:
    const QVector<Image> &images;
    // Nonnegative entries are image rows. A header for recording N is encoded as -1-N.
    QVector<int> visible;
    QMap<int, int> groupCounts;
    QMap<int, int> groupTotals;
    int headerCount = 0;
    bool grouped() const { return selectedVideo < 0 && groupNames.size() > 1; }
    QSet<int> pendingRows;
    QSet<int> representatives;
    Filter filter = All;
    bool matches(int imageRow) const;
    bool precedes(int left, int right) const;
    int total = 0;
};

// Decode only visible thumbnails. The project can contain tens of thousands of images.
class QueueDelegate final : public QStyledItemDelegate {
public:
    QueueDelegate(QListView &view, const QVector<Image> &images);
    ~QueueDelegate() override;
    void paint(QPainter *painter, const QStyleOptionViewItem &option, const QModelIndex &index) const override;
    QSize sizeHint(const QStyleOptionViewItem &, const QModelIndex &) const override;

private:
    void requestThumbnail(const QString &path, const QString &key, bool upright) const;
    QListView &view;
    const QVector<Image> &images;
    mutable QCache<QString, QPixmap> thumbnails { 128 };
    mutable QSet<QString> loading;
    mutable QThreadPool workers;
};
