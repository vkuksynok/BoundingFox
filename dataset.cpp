#include "dataset.h"

#include <QDir>
#include <QDirIterator>
#include <QFile>
#include <QFileInfo>
#include <QImageReader>
#include <QRegularExpression>
#include <QSaveFile>
#include <QSet>
#include <QSqlError>
#include <QSqlQuery>
#include <QTemporaryDir>
#include <QTemporaryFile>
#include <QTextStream>
#include <QUuid>
#include <QVariant>
#include <algorithm>
#include <cmath>
#include <limits>
#include <cerrno>
#include <cstring>
#include <fcntl.h>
#include <linux/fs.h>
#include <sys/syscall.h>
#include <unistd.h>
#include <stdexcept>
#include <yaml-cpp/yaml.h>

namespace {
[[noreturn]] void fail(const QString &message)
{
    throw std::runtime_error(message.toUtf8().constData());
}

QSqlQuery query(const QSqlDatabase &db, const QString &sql,
                const QVariantList &arguments = {})
{
    QSqlQuery result(db);
    if (!result.prepare(sql))
        fail(result.lastError().text());
    for (const auto &argument : arguments)
        result.addBindValue(argument);
    if (!result.exec())
        fail(result.lastError().text());
    return result;
}

class Transaction {
public:
    explicit Transaction(QSqlDatabase &database) : db(database)
    {
        if (!db.transaction())
            fail(db.lastError().text());
    }
    ~Transaction() { if (!committed) db.rollback(); }
    void commit()
    {
        if (!db.commit())
            fail(db.lastError().text());
        committed = true;
    }
private:
    QSqlDatabase &db;
    bool committed = false;
};

QString read(const QString &path)
{
    QFile file(path);
    if (!file.open(QIODevice::ReadOnly))
        fail(path + ": " + file.errorString());
    return QString::fromUtf8(file.readAll());
}

void write(const QString &path, const QByteArray &data)
{
    if (!QDir().mkpath(QFileInfo(path).absolutePath()))
        fail("Cannot create parent directory for " + path);
    QSaveFile file(path);
    if (!file.open(QIODevice::WriteOnly) || file.write(data) != data.size() || !file.commit())
        fail(path + ": " + file.errorString());
}

QString absolute(const QString &base, const QString &path)
{
    return QDir::cleanPath(QDir(base).absoluteFilePath(path));
}

QString stem(QString path)
{
    const int extension = path.lastIndexOf('.');
    if (extension > path.lastIndexOf('/'))
        path.truncate(extension);
    return path;
}

bool within(const QString &root, const QString &path)
{
    const auto relative = QDir(root).relativeFilePath(path);
    return QDir::isRelativePath(relative) && relative != ".." && !relative.startsWith("../");
}

QStringList inputs(const QString &root, const YAML::Node &split)
{
    QStringList entries;
    if (split.IsSequence()) {
        for (const auto &entry : split)
            entries.append(inputs(root, entry));
        return entries;
    }
    const QString path = absolute(root, QString::fromStdString(split.as<std::string>()));
    const QFileInfo info(path);
    if (info.isDir()) {
        const auto formats = QImageReader::supportedImageFormats();
        QDirIterator iterator(path, QDir::Files, QDirIterator::Subdirectories);
        while (iterator.hasNext()) {
            iterator.next();
            if (formats.contains(iterator.fileInfo().suffix().toLower().toLatin1()))
                entries.append(iterator.filePath());
        }
    } else if (info.suffix().compare("txt", Qt::CaseInsensitive) == 0) {
        for (const auto &line : read(path).split('\n')) {
            if (!line.trimmed().isEmpty())
                entries.append(absolute(info.absolutePath(), line.trimmed()));
        }
    } else {
        fail("Expected an image directory or list: " + path);
    }
    entries.sort();
    return entries;
}

void publish(const QString &source, const QString &target)
{
    const auto oldPath = QFile::encodeName(source);
    const auto newPath = QFile::encodeName(target);
    if (::syscall(SYS_renameat2, AT_FDCWD, oldPath.constData(),
                  AT_FDCWD, newPath.constData(), RENAME_NOREPLACE) != 0) {
        const int error = errno;
        fail(target + ": " + QString::fromLocal8Bit(std::strerror(error)));
    }
}

bool validBox(const QRectF &rect, const QSize &size)
{
    return std::isfinite(rect.left()) && std::isfinite(rect.top()) &&
           std::isfinite(rect.right()) && std::isfinite(rect.bottom()) &&
           rect.width() > 0 && rect.height() > 0 && rect.left() >= 0 && rect.top() >= 0 &&
           rect.right() <= size.width() && rect.bottom() <= size.height();
}

void insertBox(const QSqlDatabase &db, int imageId, const Box &box)
{
    query(db, "INSERT INTO boxes(image, category, x, y, w, h, origin, suggestion_key) VALUES (?, ?, ?, ?, ?, ?, ?, ?)",
          {imageId, box.category, box.rect.x(), box.rect.y(), box.rect.width(), box.rect.height(), box.origin, box.suggestionKey.isEmpty() ? QVariant() : QVariant(box.suggestionKey)});
}
}

Dataset::Dataset(const QString &database) : Dataset(database, false) {}

bool overlapsAtLeast(const QRectF &first, const QRectF &second, double minimumIoU)
{
    const auto intersection = first.intersected(second);
    const double overlap = intersection.width() * intersection.height();
    const double combined = first.width() * first.height() + second.width() * second.height() - overlap;
    return overlap > 0 && overlap >= minimumIoU * combined;
}

Dataset::Dataset(const QString &database, bool initialize)
{
    if (!QFileInfo(database).isFile())
        fail("Project database does not exist: " + database);
    db = QSqlDatabase::addDatabase("QSQLITE", QUuid::createUuid().toString());
    db.setDatabaseName(database);
    try {
        if (!db.open())
            fail(db.lastError().text());
        query(db, "PRAGMA foreign_keys = ON");
        if (!initialize) {
            auto schema = query(db, "SELECT name FROM sqlite_master WHERE type = 'table' "
                                          "AND name IN ('project', 'images', 'boxes', 'classes')");
            int tables = 0;
            while (schema.next())
                ++tables;
            if (tables != 4 || !query(db, "SELECT root FROM project").next())
                fail("Invalid or incomplete annotation project: " + database);
        } else {
            query(db, "CREATE TABLE project(root TEXT NOT NULL)");
            query(db, "CREATE TABLE classes(id INTEGER PRIMARY KEY, name TEXT NOT NULL)");
            query(db, "CREATE TABLE images(id INTEGER PRIMARY KEY, source TEXT UNIQUE NOT NULL, "
                      "relative TEXT NOT NULL, split TEXT NOT NULL, width INTEGER NOT NULL, height INTEGER NOT NULL, "
                      "label_state TEXT NOT NULL, issues TEXT NOT NULL, empty INTEGER NOT NULL)");
            query(db, "CREATE TABLE boxes(id INTEGER PRIMARY KEY, image INTEGER REFERENCES images(id), "
                      "category INTEGER REFERENCES classes(id), x REAL, y REAL, w REAL, h REAL, origin TEXT NOT NULL)");
            query(db, "CREATE INDEX boxes_image ON boxes(image)");
        }
        auto version = query(db, "PRAGMA user_version");
        version.next();
        const int schemaVersion = version.value(0).toInt();
        version.finish();
        if (schemaVersion == 0) {
            Transaction migration(db);
            auto columns = query(db, "PRAGMA table_info(boxes)");
            bool hasKey = false;
            while (columns.next())
                hasKey = hasKey || columns.value(1).toString() == "suggestion_key";
            columns.finish();
            if (!hasKey)
                query(db, "ALTER TABLE boxes ADD COLUMN suggestion_key TEXT");
            query(db, "CREATE UNIQUE INDEX IF NOT EXISTS boxes_suggestion ON boxes(image, suggestion_key)");
            query(db, "CREATE TABLE IF NOT EXISTS suggestions(image INTEGER NOT NULL REFERENCES images(id), "
                      "key TEXT NOT NULL, category INTEGER NOT NULL REFERENCES classes(id), "
                      "x REAL NOT NULL, y REAL NOT NULL, w REAL NOT NULL, h REAL NOT NULL, "
                      "state TEXT NOT NULL CHECK (state IN ('pending', 'rejected')), PRIMARY KEY(image, key))");
            query(db, "PRAGMA user_version = 1");
            migration.commit();
        }
        if (schemaVersion == 0 || schemaVersion == 1) {
            Transaction migration(db);
            query(db, "ALTER TABLE images ADD COLUMN removed INTEGER NOT NULL DEFAULT 0");
            query(db, "PRAGMA user_version = 2");
            migration.commit();
        }
        if (schemaVersion >= 0 && schemaVersion <= 2) {
            Transaction migration(db);
            query(db, "CREATE TABLE IF NOT EXISTS rejected_suggestions(image INTEGER NOT NULL REFERENCES images(id), "
                      "key TEXT NOT NULL, PRIMARY KEY(image, key)) WITHOUT ROWID");
            query(db, "INSERT INTO rejected_suggestions(image, key) SELECT image, key FROM suggestions "
                      "WHERE state = 'rejected' ON CONFLICT(image, key) DO NOTHING");
            query(db, "DELETE FROM suggestions WHERE state = 'rejected'");
            query(db, "PRAGMA user_version = 3");
            migration.commit();
        } else if (schemaVersion != 3) {
            fail("Unsupported project database version.");
        }
    } catch (...) {
        const auto name = db.connectionName();
        db = QSqlDatabase();
        QSqlDatabase::removeDatabase(name);
        throw;
    }
}

Dataset::~Dataset()
{
    const auto name = db.connectionName();
    db = QSqlDatabase();
    QSqlDatabase::removeDatabase(name);
}

bool Dataset::create(const QString &database, const QString &filename, const Progress &progress)
{
    const QFileInfo destination(database);
    if (destination.exists() || destination.isSymLink())
        fail("Choose a new project database filename: " + database);
    QTemporaryFile staging(database + ".import-XXXXXX");
    if (!staging.open())
        fail(staging.errorString());
    const auto temporaryPath = staging.fileName();
    staging.close();
    {
        Dataset project(temporaryPath, true);
        if (!project.importYaml(filename, progress))
            return false;
    }
    if (progress && !progress(-1, "Publishing project"))
        return false;
    publish(temporaryPath, database);
    return true;
}

bool Dataset::importYaml(const QString &filename, const Progress &progress)
{
    QString datasetFile = filename;
    auto yaml = YAML::Load(read(datasetFile).toStdString());
    if (!yaml.IsMap())
        fail("Expected a YOLO dataset YAML file: " + datasetFile);

    const YAML::Node original = yaml;
    const auto trainer = original["dataset"];
    if (!original["names"] && trainer && trainer.IsMap()) {
        const auto source = trainer["source_yaml"];
        if (source && source.IsScalar()) {
            datasetFile = absolute(QFileInfo(filename).absolutePath(),
                                   QString::fromStdString(source.as<std::string>()));
            yaml.reset(YAML::Load(read(datasetFile).toStdString()));
            if (!yaml.IsMap())
                fail("Expected a YOLO dataset YAML at dataset.source_yaml: " + datasetFile);
        }
    }
    const YAML::Node dataset = yaml;
    const auto names = dataset["names"];
    if (!names || (!names.IsMap() && !names.IsSequence()) || names.size() == 0) {
        QString message = datasetFile + ": this file has no valid YOLO class list ('names').";
        const auto sources = dataset["sources"];
        if (sources && sources.IsSequence())
            message += "\nSelect one dataset YAML referenced by sources[].source_yaml.";
        else
            message += "\nSelect the dataset's data.yaml, which defines its image splits and class names.";
        fail(message);
    }
    const auto root = QFileInfo(absolute(QFileInfo(datasetFile).absolutePath(),
                 QString::fromStdString(dataset["path"].as<std::string>(".")))).canonicalFilePath();
    if (root.isEmpty() || !QFileInfo(root).isDir())
        fail("Dataset root does not exist.");
    const QStringList splits{"train", "val", "test"};
    Transaction transaction(db);
    if (query(db, "SELECT root FROM project").next())
        fail("This project already contains an imported dataset.");
    query(db, "INSERT INTO project VALUES (?)", {root});
    for (std::size_t index = 0; names.IsSequence() && index < names.size(); ++index)
        query(db, "INSERT INTO classes VALUES (?, ?)",
              {static_cast<int>(index), QString::fromStdString(names[index].as<std::string>())});
    if (names.IsMap()) {
        for (const auto &name : names) {
            const auto id = name.first.as<int>();
            if (id < 0)
                fail("Class IDs must be nonnegative.");
            query(db, "INSERT INTO classes VALUES (?, ?)", {id, QString::fromStdString(name.second.as<std::string>())});
        }
    }
    const auto categories = classes();
    QSet<QString> seen;
    QMap<QString, QString> targetSplits;
    for (const auto &split : splits) {
        const auto config = dataset[split.toStdString()];
        if (!config || config.IsNull())
            continue;
        if (progress && !progress(seen.size(), "Scanning " + split + " split"))
            return false;
        for (const auto &entry : inputs(root, config)) {
            if (progress && !progress(seen.size(), "Reading " + split + " metadata"))
                return false;
            const auto source = QDir::cleanPath(QFileInfo(entry).absoluteFilePath());
            const auto target = QFileInfo(source).canonicalFilePath();
            if (target.isEmpty() || !within(root, source))
                fail("Missing image or image path outside dataset root: " + entry);
            // Resolve labels using the dataset entry. A prepared dataset may
            // symlink images to a source tree while keeping its own labels.
            if (targetSplits.contains(target) && targetSplits.value(target) != split)
                fail("Conflicting split membership: " + source);
            if (seen.contains(source))
                continue;
            seen.insert(source);
            targetSplits.insert(target, split);
            QString relative = QDir(root).relativeFilePath(source);
            auto components = relative.split('/');
            const int imageFolder = components.lastIndexOf("images");
            if (imageFolder >= 0)
                components[imageFolder] = "labels";
            const auto label = absolute(root, stem(components.join('/')) + ".txt");
            QImageReader reader(source);
            reader.setAutoTransform(false);
            auto size = reader.size();
            if (size.isEmpty())
                size = reader.read().size();
            if (size.isEmpty())
                fail("Unreadable image: " + source + ": " + reader.errorString());
            QString state = "missing";
            QStringList issues;
            QVector<Box> boxes;
            if (QFileInfo::exists(label)) {
                const auto lines = read(label).split('\n');
                state = "empty";
                for (int index = 0; index < lines.size(); ++index) {
                    const auto line = lines[index].trimmed();
                    if (line.isEmpty())
                        continue;
                    const auto fields = line.split(QRegularExpression("\\s+"));
                    bool valid = fields.size() == 5;
                    QString reason = "expected five fields";
                    int category = -1;
                    QRectF rect;
                    if (valid) {
                        category = fields[0].toInt(&valid);
                        valid = valid && categories.contains(category);
                        reason = "unknown class ID";
                    }
                    if (valid) {
                        double values[4];
                        for (int coordinate = 0; coordinate < 4; ++coordinate) {
                            bool parsed;
                            values[coordinate] = fields[coordinate + 1].toDouble(&parsed);
                            valid = valid && parsed && std::isfinite(values[coordinate]);
                        }
                        const double left = values[0] - values[2] / 2;
                        const double top = values[1] - values[3] / 2;
                        const double right = values[0] + values[2] / 2;
                        const double bottom = values[1] + values[3] / 2;
                        // The center and size may each be rounded to six decimal places.
                        constexpr double tolerance = 0.75e-6 + 1e-12;
                        valid = valid && values[2] > 0 && values[3] > 0 && left >= -tolerance &&
                                top >= -tolerance && right <= 1 + tolerance && bottom <= 1 + tolerance;
                        reason = "non-finite coordinates or box outside image bounds";
                        if (valid) {
                            rect = QRectF(QPointF(qMax(0.0, left) * size.width(), qMax(0.0, top) * size.height()),
                                          QPointF(qMin(1.0, right) * size.width(), qMin(1.0, bottom) * size.height()));
                            valid = validBox(rect, size);
                        }
                    }
                    if (valid) {
                        if (state == "empty")
                            state = "populated";
                        boxes.append({category, rect, "imported"});
                    } else {
                        state = "invalid";
                        issues.append(QString("%1:%2: %3").arg(label).arg(index + 1).arg(reason));
                    }
                }
            }
            const auto insert = query(db, "INSERT INTO images(source, relative, split, width, height, label_state, issues, empty) "
                                      "VALUES (?, ?, ?, ?, ?, ?, ?, ?)",
                                      {source, relative, split, size.width(), size.height(), state,
                                       issues.isEmpty() ? QString("") : issues.join('\n'), state == "empty"});
            const int imageId = insert.lastInsertId().toInt();
            for (const auto &box : boxes)
                insertBox(db, imageId, box);
        }
    }
    if (seen.isEmpty())
        fail("Dataset does not contain any images.");
    if (progress && !progress(seen.size(), "Saving project"))
        return false;
    transaction.commit();
    return true;
}

QMap<int, QString> Dataset::classes() const
{
    QMap<int, QString> result;
    auto rows = query(db, "SELECT id, name FROM classes ORDER BY id");
    while (rows.next())
        result.insert(rows.value(0).toInt(), rows.value(1).toString());
    return result;
}

QVector<int> Dataset::ensureClasses(const QStringList &names)
{
    QVector<int> ids;
    if (names.isEmpty())
        return ids;
    Transaction transaction(db);
    const auto existing = classes();
    QMap<QString, int> byName;
    for (auto entry = existing.cbegin(); entry != existing.cend(); ++entry) {
        const auto key = entry.value().trimmed().toCaseFolded();
        if (!byName.contains(key))
            byName.insert(key, entry.key());
    }
    qint64 next = existing.isEmpty() ? 0 : qint64(existing.lastKey()) + 1;
    for (const auto &requested : names) {
        const auto name = requested.trimmed();
        if (name.isEmpty())
            fail("Enter a name for each new class.");
        const auto key = name.toCaseFolded();
        if (!byName.contains(key)) {
            if (next > std::numeric_limits<int>::max())
                fail("No additional class IDs are available.");
            const auto id = static_cast<int>(next++);
            query(db, "INSERT INTO classes(id, name) VALUES (?, ?)", {id, name});
            byName.insert(key, id);
        }
        ids.append(byName.value(key));
    }
    transaction.commit();
    return ids;
}

QVector<Image> Dataset::images(bool includeSuggestions) const
{
    QVector<Image> result;
    auto rows = query(db, "SELECT id, source, relative, split, width, height, label_state, issues, empty "
                          "FROM images WHERE removed = 0 ORDER BY id");
    while (rows.next()) {
        const auto issues = rows.value(7).toString();
        result.append({rows.value(0).toInt(), rows.value(1).toString(), rows.value(2).toString(),
                       rows.value(3).toString(), QSize(rows.value(4).toInt(), rows.value(5).toInt()),
                       rows.value(6).toString(), issues.isEmpty() ? QStringList{} : issues.split('\n'),
                       rows.value(8).toBool(), {}});
    }
    const auto append = [&](const QString &sql) {
        auto boxes = query(db, sql);
        int index = 0;
        while (boxes.next()) {
            while (index < result.size() && result[index].id < boxes.value(0).toInt())
                ++index;
            if (index < result.size() && result[index].id == boxes.value(0).toInt())
                result[index].boxes.append({boxes.value(1).toInt(),
                    QRectF(boxes.value(2).toDouble(), boxes.value(3).toDouble(),
                           boxes.value(4).toDouble(), boxes.value(5).toDouble()),
                    boxes.value(6).toString(), boxes.value(7).toString()});
        }
    };
    append("SELECT image, category, x, y, w, h, origin, suggestion_key FROM boxes ORDER BY image, id");
    if (includeSuggestions)
        append("SELECT image, category, x, y, w, h, state, key FROM suggestions ORDER BY image, rowid");
    return result;
}

void Dataset::setImageRemoved(int id, bool removed)
{
    const auto result = query(db, "UPDATE images SET removed = ? WHERE id = ? AND removed = ?",
                              {removed, id, !removed});
    if (result.numRowsAffected() != 1)
        fail("Image membership has changed. Reopen the project.");
}

bool Dataset::setSuggestionsRejected(const ReviewBatch &batch, bool rejected, const Progress &progress)
{
    Transaction transaction(db);
    QSqlQuery remove(db), insert(db);
    auto removeSql = rejected ? QString("DELETE FROM suggestions WHERE state = 'pending' "
                                         "AND category = :category AND x = :x AND y = :y AND w = :w AND h = :h AND ")
                              : QString("DELETE FROM rejected_suggestions WHERE ");
    removeSql += "image = :image AND key = :key AND EXISTS (SELECT 1 FROM images WHERE id = :image AND removed = 0)";
    if (!remove.prepare(removeSql))
        fail(remove.lastError().text());
    if (!insert.prepare(rejected ? "INSERT INTO rejected_suggestions(image, key) VALUES (:image, :key)"
                                 : "INSERT INTO suggestions(image, key, category, x, y, w, h, state) "
                                   "VALUES (:image, :key, :category, :x, :y, :w, :h, 'pending')"))
        fail(insert.lastError().text());
    int processed = 0;
    const QString stage = rejected ? "Rejecting pending labels" : "Restoring pending labels";
    for (auto image = batch.cbegin(); image != batch.cend(); ++image) {
        if (progress && !progress(processed, stage))
            return false;
        remove.bindValue(":image", image.key());
        insert.bindValue(":image", image.key());
        for (auto item = image.value().cbegin(); item != image.value().cend(); ++item) {
            remove.bindValue(":key", item.key());
            insert.bindValue(":key", item.key());
            const auto &box = item.value();
            auto &geometry = rejected ? remove : insert;
            geometry.bindValue(":category", box.category);
            geometry.bindValue(":x", box.rect.x());
            geometry.bindValue(":y", box.rect.y());
            geometry.bindValue(":w", box.rect.width());
            geometry.bindValue(":h", box.rect.height());
            if (!remove.exec())
                fail(remove.lastError().text());
            if (remove.numRowsAffected() != 1)
                fail("A suggestion changed in another session. Reopen the project and try again.");
            if (!insert.exec())
                fail(insert.lastError().text());
        }
        ++processed;
    }
    if (progress && !progress(processed, stage))
        return false;
    transaction.commit();
    return true;
}

void Dataset::save(const Image &image)
{
    Transaction transaction(db);
    auto row = query(db, "SELECT width, height FROM images WHERE id = ? AND removed = 0", {image.id});
    if (!row.next())
        fail("Image does not belong to this project.");
    const QSize size(row.value(0).toInt(), row.value(1).toInt());
    row.finish();
    bool hasAnnotation = false;
    QSet<QString> keys;
    for (const auto &box : image.boxes) {
        if (!validBox(box.rect, size))
            fail("Annotation has invalid image coordinates.");
        if (!box.suggestionKey.isEmpty()) {
            if (keys.contains(box.suggestionKey))
                fail("Suggestion is already recorded for this image.");
            keys.insert(box.suggestionKey);
        } else if (box.suggestionOnly() || box.origin == "approved") {
            fail("Model suggestion is missing its identifier.");
        }
        hasAnnotation = hasAnnotation || !box.suggestionOnly();
    }
    query(db, "UPDATE images SET empty = ?, issues = ? WHERE id = ?",
          {image.empty && !hasAnnotation, image.issues.isEmpty() ? QString("") : image.issues.join('\n'), image.id});
    query(db, "DELETE FROM boxes WHERE image = ?", {image.id});
    query(db, "DELETE FROM suggestions WHERE image = ?", {image.id});
    for (const auto &box : image.boxes) {
        if (box.origin == "rejected") {
            query(db, "INSERT INTO rejected_suggestions(image, key) VALUES (?, ?) ON CONFLICT(image, key) DO NOTHING",
                  {image.id, box.suggestionKey});
            continue;
        }
        // Undo can explicitly restore a rejected prediction. Keep decisions for keys absent from this image snapshot.
        if (!box.suggestionKey.isEmpty())
            query(db, "DELETE FROM rejected_suggestions WHERE image = ? AND key = ?", {image.id, box.suggestionKey});
        if (box.origin == "pending") {
            query(db, "INSERT INTO suggestions(image, key, category, x, y, w, h, state) VALUES (?, ?, ?, ?, ?, ?, ?, ?)",
                  {image.id, box.suggestionKey, box.category, box.rect.x(), box.rect.y(),
                   box.rect.width(), box.rect.height(), box.origin});
        } else {
            insertBox(db, image.id, box);
        }
    }
    transaction.commit();
}

QVector<Box> Dataset::addSuggestions(int image, const QSize &size, const QVector<Box> &boxes)
{
    QVector<Box> added;
    if (boxes.isEmpty())
        return added;
    Transaction transaction(db);
    QMap<int, QVector<QRectF>> existingByClass;
    auto existing = query(db, "SELECT category, x, y, w, h FROM boxes WHERE image = ? "
                              "UNION ALL SELECT category, x, y, w, h FROM suggestions "
                              "WHERE image = ? AND state = 'pending'", {image, image});
    while (existing.next()) {
        existingByClass[existing.value(0).toInt()].append(QRectF(existing.value(1).toDouble(), existing.value(2).toDouble(),
                                                                  existing.value(3).toDouble(), existing.value(4).toDouble()));
    }
    existing.finish();
    for (const auto &box : boxes) {
        if (box.origin != "pending" || box.suggestionKey.isEmpty() || !validBox(box.rect, size))
            fail("Invalid model suggestion.");
        auto &rectangles = existingByClass[box.category];
        if (std::any_of(rectangles.cbegin(), rectangles.cend(), [&](const QRectF &existingRect) {
                return overlapsAtLeast(box.rect, existingRect, 0.90);
            }))
            continue;
        const auto result = query(db,
            "INSERT INTO suggestions(image, key, category, x, y, w, h, state) "
            "SELECT ?, ?, ?, ?, ?, ?, ?, 'pending' "
            "FROM images WHERE id = ? AND removed = 0 "
            "AND NOT EXISTS (SELECT 1 FROM boxes WHERE image = ? AND suggestion_key = ?) "
            "AND NOT EXISTS (SELECT 1 FROM rejected_suggestions WHERE image = images.id AND key = ?) "
            "ON CONFLICT(image, key) DO NOTHING",
            {image, box.suggestionKey, box.category, box.rect.x(), box.rect.y(),
             box.rect.width(), box.rect.height(), image, image, box.suggestionKey, box.suggestionKey});
        if (result.numRowsAffected() == 1) {
            added.append(box);
            rectangles.append(box.rect);
        }
    }
    transaction.commit();
    return added;
}

QString Dataset::exportTo(const QString &destination, const Progress &progress)
{
    Transaction transaction(db);
    auto project = query(db, "SELECT root FROM project");
    if (!project.next())
        fail("Import a dataset first.");
    const auto targetInfo = QFileInfo(QDir::cleanPath(QFileInfo(destination).absoluteFilePath()));
    const auto parent = QFileInfo(targetInfo.absolutePath()).canonicalFilePath();
    if (parent.isEmpty())
        fail("Export parent directory does not exist.");
    const auto target = absolute(parent, targetInfo.fileName());
    if (within(project.value(0).toString(), target))
        fail("Export destination must be outside the source dataset.");
    if (QFileInfo::exists(target) || QFileInfo(target).isSymLink())
        fail("Export destination already exists.");
    QTemporaryDir stage(absolute(parent, ".yolo-export-XXXXXX"));
    if (!stage.isValid())
        fail(stage.errorString());
    QSet<QString> outputs;
    QMap<QString, int> counts;
    int processed = 0;
    auto pending = query(db, "SELECT COUNT(*) FROM suggestions JOIN images ON images.id = suggestions.image "
                             "WHERE state = 'pending' AND images.removed = 0");
    pending.next();
    const int pendingCount = pending.value(0).toInt();
    pending.finish();
    const auto snapshot = images(false);
    for (const auto &image : snapshot) {
        if (progress && !progress(processed++, "Checking and staging images"))
            return {};
        if ((image.split != "train" && image.split != "val" && image.split != "test") ||
            !QDir::isRelativePath(image.relative) || image.relative == ".." || image.relative.startsWith("../") ||
            QDir::cleanPath(image.relative) != image.relative)
            fail("Invalid project image path: " + image.relative);
        auto folders = image.relative.split('/');
        // Ultralytics replaces the last /images/ component when locating labels.
        if (folders.size() > 1 && folders.first() == "images")
            folders.removeFirst();
        if (folders.size() > 1 && folders.first() == image.split)
            folders.removeFirst();
        for (int index = 0; index + 1 < folders.size(); ++index) {
            if (folders[index] == "images")
                folders[index] = "%69mages";
        }
        const QString tail = image.split + "/" + folders.join('/');
        const QString imagePath = "images/" + tail;
        const QString labelPath = "labels/" + stem(tail) + ".txt";
        if (outputs.contains(imagePath) || outputs.contains(labelPath))
            fail("Conflicting export output: " + labelPath);
        outputs.insert(imagePath);
        outputs.insert(labelPath);
        if (!image.issues.isEmpty()) {
            ++counts[image.split + " held back (label errors)"];
            continue;
        }
        if (image.boxes.isEmpty() && !image.empty) {
            ++counts[image.split + " held back (no annotations or empty confirmation)"];
            continue;
        }
        QImageReader reader(image.source);
        reader.setAutoTransform(false);
        if (reader.read().size() != image.size)
            fail("Source image is unreadable or its dimensions changed: " + image.source);
        const auto stagedImage = absolute(stage.path(), imagePath);
        if (!QDir().mkpath(QFileInfo(stagedImage).absolutePath()) || !QFile::copy(image.source, stagedImage))
            fail("Cannot copy image: " + image.source);
        QByteArray data;
        for (const auto &box : image.boxes) {
            if (!validBox(box.rect, image.size))
                fail("Invalid annotation coordinates: " + image.relative);
            const auto number = [](double value) { return QByteArray::number(value, 'g', 17); };
            data += QByteArray::number(box.category) + ' ' + number(box.rect.center().x() / image.size.width()) +
                    ' ' + number(box.rect.center().y() / image.size.height()) +
                    ' ' + number(box.rect.width() / image.size.width()) +
                    ' ' + number(box.rect.height() / image.size.height()) + '\n';
        }
        write(absolute(stage.path(), labelPath), data);
        ++counts[image.split + " included"];
        if (image.boxes.isEmpty())
            ++counts[image.split + " included empty"];
    }
    YAML::Emitter yaml;
    yaml << YAML::BeginMap;
    for (const auto &split : QStringList{"train", "val", "test"}) {
        const auto directory = "images/" + split;
        if (counts.value(split + " included") || split != "test") {
            if (!QDir().mkpath(absolute(stage.path(), directory)))
                fail("Cannot create split directory: " + directory);
            yaml << YAML::Key << split.toStdString() << YAML::Value << directory.toStdString();
        }
    }
    yaml << YAML::Key << "names" << YAML::Value << YAML::BeginMap;
    const auto categories = classes();
    for (auto it = categories.begin(); it != categories.end(); ++it)
        yaml << YAML::Key << it.key() << YAML::Value << it.value().toStdString();
    yaml << YAML::EndMap << YAML::EndMap;
    write(absolute(stage.path(), "data.yaml"), QByteArray(yaml.c_str()) + '\n');
    transaction.commit();
    if (progress && !progress(processed, "Publishing export"))
        return {};
    publish(stage.path(), target);
    stage.setAutoRemove(false);
    QStringList summary;
    for (auto it = counts.begin(); it != counts.end(); ++it)
        summary.append(it.key() + " = " + QString::number(it.value()));
    summary.append("Pending suggestions omitted = " + QString::number(pendingCount));
    return summary.join('\n');
}
