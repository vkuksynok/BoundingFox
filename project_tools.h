#pragma once

#include "dataset.h"
#include <QJsonObject>
#include <optional>

class QWidget;

struct ExportRequest {
    QString destination;
    ExportOptions options;
};

std::optional<ExportRequest> chooseExport(QWidget *owner, const Dataset &project, const QString &python);
void showStatistics(QWidget *owner, const Dataset &project, const QVector<Image> &images);

struct DuplicateReport {
    QSet<int> ids;
    QStringList examples;
    int exact = 0;
    int similar = 0;
};
DuplicateReport findDuplicates(const QVector<Image> &images, const Dataset::Progress &progress);

QJsonObject runFrameTool(const QString &python, const QString &directory, const QString &video,
                         const QStringList &arguments, const Dataset::Progress &progress);
int showFrameGrid(QWidget *owner, const QString &directory, const QJsonObject &info, const QSet<int> &existing = { });
