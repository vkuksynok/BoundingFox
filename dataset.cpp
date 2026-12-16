#include "dataset.h"

#include <QDir>
#include <QDirIterator>
#include <QCryptographicHash>
#include <QBuffer>
#include <QProcess>
#include <QJsonDocument>
#include <QJsonObject>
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
#ifdef Q_OS_LINUX
#include <cerrno>
#include <cstring>
#include <fcntl.h>
#include <linux/fs.h>
#include <sys/syscall.h>
#include <unistd.h>
#endif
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

QStringList inputs(const QString &root, const YAML::Node &split, QStringList &skipped)
{
    QStringList entries;
    if (split.IsSequence()) {
        for (const auto &entry : split)
            entries.append(inputs(root, entry, skipped));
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
            else if (iterator.fileInfo().suffix().toLower() != "txt")
                skipped.append(iterator.filePath());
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
#ifdef Q_OS_LINUX
    const auto oldPath = QFile::encodeName(source);
    const auto newPath = QFile::encodeName(target);
    if (::syscall(SYS_renameat2, AT_FDCWD, oldPath.constData(),
                  AT_FDCWD, newPath.constData(), RENAME_NOREPLACE) != 0) {
        const int error = errno;
        fail(target + ": " + QString::fromLocal8Bit(std::strerror(error)));
    }
#else
    if (!QDir().rename(source, target))
        fail("Cannot publish to a new path: " + target);
#endif
}

bool validBox(const QRectF &rect, const QSize &size)
{
    return std::isfinite(rect.left()) && std::isfinite(rect.top()) && std::isfinite(rect.right())
        && std::isfinite(rect.bottom()) && rect.width() > 0 && rect.height() > 0 && rect.left() >= 0 && rect.top() >= 0
        && rect.right() <= size.width() && rect.bottom() <= size.height();
}

void insertBox(const QSqlDatabase &db, int imageId, const Box &box)
{
    query(db, "INSERT INTO boxes(image, category, x, y, w, h, origin, suggestion_key) VALUES (?, ?, ?, ?, ?, ?, ?, ?)",
          { imageId, box.category, box.rect.x(), box.rect.y(), box.rect.width(), box.rect.height(), box.origin,
            box.suggestionKey.isEmpty() ? QVariant() : QVariant(box.suggestionKey) });
}

QByteArray fingerprint(const QString &path)
{
    QFile file(path);
    QCryptographicHash hash(QCryptographicHash::Sha256);
    if (!file.open(QIODevice::ReadOnly) || !hash.addData(&file))
        fail("Cannot read " + path);
    return hash.result().toHex();
}

QImage decode(const Image &image, QByteArray &bytes, bool *oriented = nullptr)
{
    QFile file(image.source);
    if (!file.open(QIODevice::ReadOnly))
        fail("Cannot read " + image.source);
    bytes = file.readAll();
    if (image.digest.isEmpty() || QCryptographicHash::hash(bytes, QCryptographicHash::Sha256).toHex() != image.digest)
        fail("Source image has changed. Restore the original file before continuing.\n" + image.source);
    QBuffer buffer(&bytes);
    buffer.open(QIODevice::ReadOnly);
    QImageReader reader(&buffer);
    reader.setAutoTransform(image.upright);
    if (oriented)
        *oriented = reader.transformation() != QImageIOHandler::TransformationNone;
    const auto pixels = reader.read();
    if (pixels.isNull() || pixels.size() != image.size)
        fail("Unreadable image or unexpected dimensions: " + image.source);
    return pixels;
}

void touch(const QSqlDatabase &db, int id, int revision)
{
    const auto result = query(db, "UPDATE images SET revision=revision+1 WHERE id=? AND (revision=? OR ?=-1)",
                              { id, revision, revision });
    if (result.numRowsAffected() != 1)
        fail("Another session changed this image. Your edit was not saved. Reopen the project to see the latest "
             "version.");
}
}

QImage checkedImage(const Image &image)
{
    QByteArray bytes;
    return decode(image, bytes);
}

Dataset::Dataset(const QString &database)
    : Dataset(database, false)
{
}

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
        QString backup;
        if (!initialize && schemaVersion >= 0 && schemaVersion < 4) {
            backup = QFileInfo(database).absoluteFilePath() + ".pre-BoundingFox-" +
                     QUuid::createUuid().toString(QUuid::Id128).left(12) + ".sqlite";
            query(db, "VACUUM INTO ?", {backup});
        }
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
        } else if (schemaVersion != 3 && schemaVersion != 4) {
            fail("Unsupported project database version.");
        }
        if (schemaVersion < 4) {
            Transaction migration(db);
            auto fields = query(db, "PRAGMA table_info(images)");
            QSet<QString> columns;
            while (fields.next())
                columns.insert(fields.value(1).toString());
            fields.finish();
            for (const auto &field : QStringList {
                     "revision INTEGER NOT NULL DEFAULT 0", "digest BLOB", "upright INTEGER NOT NULL DEFAULT 0",
                     "reviewed INTEGER NOT NULL DEFAULT 0", "run_key TEXT", "inference TEXT", "inference_error TEXT",
                     "scene INTEGER DEFAULT 0", "frame INTEGER DEFAULT -1" }) {
                if (!columns.contains(field.section(' ', 0, 0)))
                    query(db, "ALTER TABLE images ADD COLUMN " + field);
            }
            query(
                db,
                "CREATE TABLE IF NOT EXISTS scores(image INTEGER, key TEXT, confidence REAL, PRIMARY KEY(image,key))");
            query(db, "CREATE TABLE IF NOT EXISTS metadata(name TEXT PRIMARY KEY, value TEXT)");
            query(db, "CREATE TABLE IF NOT EXISTS notices(message TEXT)");
            if (!backup.isEmpty())
                query(db, "INSERT INTO notices VALUES (?)", { "Backup before upgrade · " + backup });
            auto old = query(db, "SELECT id,source FROM images WHERE digest IS NULL");
            int baselines = 0, missing = 0;
            while (old.next()) {
                const auto path = old.value(1).toString();
                if (QFileInfo(path).isReadable()) {
                    query(db, "UPDATE images SET digest=? WHERE id=?", { fingerprint(path), old.value(0) });
                    ++baselines;
                } else
                    ++missing;
            }
            old.finish();
            if (missing)
                query(db, "INSERT INTO notices VALUES (?)",
                      { QString("Missing at upgrade · %1 files. Relink the original folder.").arg(missing) });
            if (baselines)
                query(
                    db, "INSERT INTO notices VALUES (?)",
                    { QString(
                          "Legacy project. %1 files were fingerprinted at upgrade. Earlier changes cannot be detected.")
                          .arg(baselines) });
            query(db, "PRAGMA user_version=4");
            migration.commit();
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

bool Dataset::create(const QString &database, const QString &filename, const Progress &progress, bool uprightLabels)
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
        if (!project.importYaml(filename, progress, uprightLabels))
            return false;
    }
    if (progress && !progress(-1, "Publishing project"))
        return false;
#ifdef Q_OS_WIN
    // QTemporaryFile keeps its native handle open even after close() on Windows.
    if (!staging.rename(database))
        fail(staging.errorString());
    staging.setAutoRemove(false);
#else
    publish(temporaryPath, database);
#endif
    return true;
}

QString Dataset::publishVideo(QTemporaryDir &stage, const QString &directory,
                              int frameCount, const Progress &progress)
{
    const QFileInfo target(directory);
    const auto parent = target.dir().canonicalPath();
    if (parent.isEmpty() || target.exists() || target.isSymLink())
        fail("Choose a new video project directory: " + directory);
    const auto root = absolute(parent, target.fileName());
    const auto database = stage.filePath("project.sqlite");
    if (!create(database, stage.filePath("data.yaml"), progress))
        return {};
    {
        // The database and its images move together. Store only their final paths.
        Dataset project(database);
        Transaction transaction(project.db);
        query(project.db, "UPDATE project SET root = ?", {root});
        const auto updated = query(project.db, "UPDATE images SET source = ? || relative", {root + "/"});
        if (updated.numRowsAffected() != frameCount)
            fail("Some extracted frames could not be imported. Check JPEG support.");
        const auto info = QJsonDocument::fromJson(read(stage.filePath("video.json")).toUtf8()).object();
        for (const auto &key : QStringList{"video", "videoHash"})
            query(project.db, "INSERT INTO metadata VALUES (?,?)", {key, info.value(key).toString()});
        query(project.db, "UPDATE images SET scene=CAST(substr(relative,15,8) AS INTEGER), "
                          "frame=CAST(substr(relative,25,10) AS INTEGER)");
        transaction.commit();
    }
    if (progress && !progress(frameCount, "Publishing video project"))
        return {};
    publish(stage.path(), root);
    stage.setAutoRemove(false);
    return absolute(root, "project.sqlite");
}

bool Dataset::importYaml(const QString &filename, const Progress &progress, bool uprightLabels)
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
        QStringList skipped;
        const auto files = inputs(root, config, skipped);
        for (const auto &path : skipped)
            query(db, "INSERT INTO notices VALUES (?)", {"Unsupported file skipped · " + path});
        for (const auto &entry : files) {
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
            reader.setAutoTransform(uprightLabels);
            auto size = reader.size();
            const auto orientation = reader.transformation();
            if (size.isEmpty() || (uprightLabels && orientation != QImageIOHandler::TransformationNone))
                size = reader.read().size();
            if (orientation != QImageIOHandler::TransformationNone)
                query(db, "INSERT INTO notices VALUES (?)",
                      {relative + (uprightLabels ? " · EXIF orientation applied" : " · using stored pixel coordinates")});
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
            const auto insert = query(db, "INSERT INTO images(source, relative, split, width, height, label_state, issues, empty,digest,upright) "
                                      "VALUES (?, ?, ?, ?, ?, ?, ?, ?,?,?)",
                                      {source, relative, split, size.width(), size.height(), state,
                                       issues.isEmpty() ? QString("") : issues.join('\n'), state == "empty",
                                       fingerprint(source), uprightLabels});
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
            query(db, "INSERT INTO classes(id, name) VALUES (?, ?)", { id, name });
            byName.insert(key, id);
        }
        ids.append(byName.value(key));
    }
    transaction.commit();
    return ids;
}

QVector<Image> Dataset::images(bool includeSuggestions, bool includeRemoved) const
{
    QVector<Image> result;
    auto rows = query(db,
                      "SELECT id, source, relative, split, width, height, label_state, issues, empty,removed,"
                      "revision,digest,upright,reviewed,inference,inference_error,run_key,scene,frame "
                      "FROM images WHERE removed = 0 OR ? ORDER BY id",
                      { includeRemoved });
    while (rows.next()) {
        const auto issues = rows.value(7).toString();
        result.append({ rows.value(0).toInt(),
                        rows.value(1).toString(),
                        rows.value(2).toString(),
                        rows.value(3).toString(),
                        QSize(rows.value(4).toInt(), rows.value(5).toInt()),
                        rows.value(6).toString(),
                        issues.isEmpty() ? QStringList { } : issues.split('\n'),
                        rows.value(8).toBool(),
                        { },
                        rows.value(9).toBool(),
                        rows.value(10).toInt(),
                        rows.value(11).toByteArray(),
                        rows.value(12).toBool(),
                        rows.value(13).toBool(),
                        rows.value(14).toString(),
                        rows.value(15).toString(),
                        rows.value(16).toString(),
                        rows.value(17).toInt(),
                        rows.value(18).toInt() });
    }
    const auto append = [&](const QString &sql) {
        auto boxes = query(db, sql);
        int index = 0;
        while (boxes.next()) {
            while (index < result.size() && result[index].id < boxes.value(0).toInt())
                ++index;
            if (index < result.size() && result[index].id == boxes.value(0).toInt())
                result[index].boxes.append({ boxes.value(1).toInt(),
                                             QRectF(boxes.value(2).toDouble(), boxes.value(3).toDouble(),
                                                    boxes.value(4).toDouble(), boxes.value(5).toDouble()),
                                             boxes.value(6).toString(), boxes.value(7).toString(),
                                             boxes.value(8).isNull() ? -1 : boxes.value(8).toDouble() });
        }
    };
    append("SELECT image, category, x, y, w, h, origin, suggestion_key, "
           "(SELECT confidence FROM scores WHERE image=boxes.image AND key=boxes.suggestion_key) FROM boxes ORDER BY image, id");
    if (includeSuggestions)
        append("SELECT image, category, x, y, w, h, state, key, "
               "(SELECT confidence FROM scores WHERE image=suggestions.image AND key=suggestions.key) "
               "FROM suggestions ORDER BY image, rowid");
    return result;
}

void Dataset::setImageRemoved(int id, bool removed, int revision)
{
    Transaction transaction(db);
    touch(db, id, revision);
    const auto result = query(db, "UPDATE images SET removed = ? WHERE id = ? AND removed = ?",
                              {removed, id, !removed});
    if (result.numRowsAffected() != 1)
        fail("Image membership has changed. Reopen the project.");
    transaction.commit();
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
        touch(db, image.key(), -1);
        ++processed;
    }
    if (progress && !progress(processed, stage))
        return false;
    transaction.commit();
    return true;
}

void Dataset::save(Image &image)
{
    Transaction transaction(db);
    touch(db, image.id, image.revision);
    auto row = query(db, "SELECT width, height FROM images WHERE id = ? AND removed = 0", { image.id });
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
    query(db, "UPDATE images SET empty = ?, issues = ?, reviewed=? WHERE id = ?",
          { image.empty && !hasAnnotation, image.issues.isEmpty() ? QString("") : image.issues.join('\n'),
            image.reviewed, image.id });
    // Keep unchanged rows intact. Geometry and class edits normally touch just one row.
    QHash<QString, Box> pending;
    auto pendingRows = query(db, "SELECT key,category,x,y,w,h FROM suggestions WHERE image=?", { image.id });
    while (pendingRows.next())
        pending.insert(pendingRows.value(0).toString(),
                       { pendingRows.value(1).toInt(),
                         QRectF(pendingRows.value(2).toDouble(), pendingRows.value(3).toDouble(),
                                pendingRows.value(4).toDouble(), pendingRows.value(5).toDouble()),
                         "pending" });
    pendingRows.finish();
    QSet<QString> rejected;
    auto decisions = query(db, "SELECT key FROM rejected_suggestions WHERE image=?", { image.id });
    while (decisions.next())
        rejected.insert(decisions.value(0).toString());
    decisions.finish();

    QVector<const Box *> annotations;
    for (const auto &box : image.boxes) {
        const auto &key = box.suggestionKey;
        if (box.origin == "rejected") {
            if (!rejected.contains(key))
                query(db, "INSERT INTO rejected_suggestions VALUES (?,?)", { image.id, key });
            continue;
        }
        // Undo only reopens decisions explicitly represented in the snapshot.
        if (!key.isEmpty() && rejected.contains(key))
            query(db, "DELETE FROM rejected_suggestions WHERE image=? AND key=?", { image.id, key });
        if (box.origin != "pending") {
            annotations.append(&box);
            continue;
        }
        if (pending.contains(key)) {
            const auto prior = pending.take(key);
            if (prior.category == box.category && prior.rect == box.rect)
                continue;
        }
        query(db,
              "INSERT INTO suggestions(image,key,category,x,y,w,h,state) VALUES (?,?,?,?,?,?,?,'pending') "
              "ON CONFLICT(image,key) DO UPDATE SET category=excluded.category,x=excluded.x,y=excluded.y,"
              "w=excluded.w,h=excluded.h",
              { image.id, key, box.category, box.rect.x(), box.rect.y(), box.rect.width(), box.rect.height() });
    }
    for (auto it = pending.cbegin(); it != pending.cend(); ++it)
        query(db, "DELETE FROM suggestions WHERE image=? AND key=?", { image.id, it.key() });

    auto stored = query(db, "SELECT id,category,x,y,w,h,origin,suggestion_key FROM boxes WHERE image=? ORDER BY id",
                        { image.id });
    int index = 0;
    int rebuildFrom = -1;
    while (stored.next()) {
        const auto id = stored.value(0).toInt();
        // Rebuild only the tail when inserting/removing a linked approval. This also
        // avoids transient collisions on the unique suggestion key during Undo.
        if (index >= annotations.size() || annotations.at(index)->suggestionKey != stored.value(7).toString()) {
            rebuildFrom = id;
            break;
        }
        const auto &box = *annotations.at(index++);
        const QRectF rect(stored.value(2).toDouble(), stored.value(3).toDouble(), stored.value(4).toDouble(),
                          stored.value(5).toDouble());
        if (stored.value(1).toInt() != box.category || rect != box.rect || stored.value(6).toString() != box.origin)
            query(db, "UPDATE boxes SET category=?,x=?,y=?,w=?,h=?,origin=? WHERE id=?",
                  { box.category, box.rect.x(), box.rect.y(), box.rect.width(), box.rect.height(), box.origin, id });
    }
    stored.finish();
    if (rebuildFrom >= 0)
        query(db, "DELETE FROM boxes WHERE image=? AND id>=?", { image.id, rebuildFrom });
    while (index < annotations.size())
        insertBox(db, image.id, *annotations.at(index++));
    transaction.commit();
    ++image.revision;
}

QVector<Box> Dataset::addSuggestions(int image, const QSize &size, const QVector<Box> &boxes, const QString &runKey,
                                     const QString &error, int revision)
{
    QVector<Box> added;
    if (boxes.isEmpty() && runKey.isEmpty())
        return added;
    Transaction transaction(db);
    QMap<int, QVector<QRectF>> existingByClass;
    auto existing = query(db,
                          "SELECT category, x, y, w, h FROM boxes WHERE image = ? "
                          "UNION ALL SELECT category, x, y, w, h FROM suggestions "
                          "WHERE image = ? AND state = 'pending'",
                          { image, image });
    while (existing.next()) {
        existingByClass[existing.value(0).toInt()].append(
            QRectF(existing.value(1).toDouble(), existing.value(2).toDouble(), existing.value(3).toDouble(),
                   existing.value(4).toDouble()));
    }
    existing.finish();
    for (const auto &box : boxes) {
        if (box.origin != "pending" || box.suggestionKey.isEmpty() || !validBox(box.rect, size))
            fail("Invalid model suggestion.");
        auto &rectangles = existingByClass[box.category];
        if (std::any_of(rectangles.cbegin(), rectangles.cend(),
                        [&](const QRectF &existingRect) { return overlapsAtLeast(box.rect, existingRect, 0.90); }))
            continue;
        const auto result
            = query(db,
                    "INSERT INTO suggestions(image, key, category, x, y, w, h, state) "
                    "SELECT ?, ?, ?, ?, ?, ?, ?, 'pending' "
                    "FROM images WHERE id = ? AND removed = 0 "
                    "AND NOT EXISTS (SELECT 1 FROM boxes WHERE image = ? AND suggestion_key = ?) "
                    "AND NOT EXISTS (SELECT 1 FROM rejected_suggestions WHERE image = images.id AND key = ?) "
                    "ON CONFLICT(image, key) DO NOTHING",
                    { image, box.suggestionKey, box.category, box.rect.x(), box.rect.y(), box.rect.width(),
                      box.rect.height(), image, image, box.suggestionKey, box.suggestionKey });
        if (result.numRowsAffected() == 1) {
            if (box.confidence >= 0)
                query(db, "INSERT OR REPLACE INTO scores VALUES (?,?,?)", { image, box.suggestionKey, box.confidence });
            added.append(box);
            rectangles.append(box.rect);
        }
    }
    if (!added.isEmpty() || !runKey.isEmpty()) {
        touch(db, image, revision);
        if (!added.isEmpty())
            query(db, "UPDATE images SET reviewed=0 WHERE id=?", { image });
        if (!runKey.isEmpty()) {
            const auto state = !error.isEmpty() ? "error" : boxes.isEmpty() ? "none" : "done";
            query(db, "UPDATE images SET run_key=?,inference=?,inference_error=? WHERE id=?",
                  { runKey, QString(state), error, image });
        }
    }
    transaction.commit();
    return added;
}

QString Dataset::root() const
{
    auto row = query(db, "SELECT root FROM project");
    if (!row.next())
        fail("Import a dataset first.");
    return row.value(0).toString();
}

QString Dataset::videoSource() const
{
    auto row = query(db, "SELECT value FROM metadata WHERE name='video'");
    return row.next() ? row.value(0).toString() : QString();
}

QString Dataset::videoHash() const
{
    auto row = query(db, "SELECT value FROM metadata WHERE name='videoHash'");
    return row.next() ? row.value(0).toString() : QString();
}

QStringList Dataset::notices() const
{
    QStringList result;
    auto rows = query(db, "SELECT message FROM notices");
    while (rows.next())
        result.append(rows.value(0).toString());
    return result;
}

bool Dataset::relocate(const QString &directory, const Progress &progress, bool trustLegacyFiles)
{
    const auto target = QFileInfo(directory).canonicalFilePath();
    if (target.isEmpty() || !QFileInfo(target).isDir())
        fail("Select the folder containing the source images.");
    Transaction transaction(db);
    const auto snapshot = images(false, true);
    int processed = 0;
    for (auto image : snapshot) {
        if (progress && !progress(processed++, "Verifying files"))
            return false;
        image.source = absolute(target, image.relative);
        if (!within(target, image.source))
            fail("Invalid path: " + image.relative);
        if (image.digest.isEmpty()) {
            if (!trustLegacyFiles)
                fail("No saved fingerprint for " + image.relative);
            image.digest = fingerprint(image.source);
        }
        checkedImage(image);
        query(db, "UPDATE images SET source=?, digest=?, revision=revision+1 WHERE id=?",
              { image.source, image.digest, image.id });
    }
    query(db, "UPDATE project SET root=?", { target });
    transaction.commit();
    return true;
}

int Dataset::addFrame(const QString &file, int scene, int frame)
{
    if (videoSource().isEmpty() || scene <= 0 || frame < 0)
        fail("Invalid video frame.");
    Transaction transaction(db);
    auto existing = query(db, "SELECT id,removed FROM images WHERE frame=?", { frame });
    if (existing.next()) {
        if (existing.value(1).toBool())
            fail("The frame is excluded. Restore it from Removed images.");
        return existing.value(0).toInt();
    }
    const auto relative
        = QString("images/train/s%1_f%2.jpg").arg(scene, 8, 10, QChar('0')).arg(frame, 10, 10, QChar('0'));
    const auto dest = absolute(root(), relative);
    const auto size = QImageReader(file).read().size();
    if (size.isEmpty() || !QFile::copy(file, dest))
        fail("Cannot add frame: " + dest);
    try {
        const auto row = query(
            db,
            "INSERT INTO images(source,relative,split,width,height,label_state,issues,empty,digest,scene,frame) "
            "VALUES (?,?,'train',?,?,'missing','',0,?,?,?)",
            { dest, relative, size.width(), size.height(), fingerprint(dest), scene, frame });
        const int id = row.lastInsertId().toInt();
        transaction.commit();
        return id;
    } catch (...) {
        QFile::remove(dest);
        throw;
    }
}

QString ExportPlan::summary() const
{
    QStringList lines;
    for (const auto &error : errors)
        lines.append("Cannot export · " + error);
    lines += warnings;
    for (auto it = counts.cbegin(); it != counts.cend(); ++it)
        lines.append(it.key() + " = " + QString::number(it.value()));
    return lines.join('\n');
}

namespace {
ExportPlan buildPlan(const QVector<Image> &images, const QMap<int, QString> &names, const ExportOptions &options)
{
    ExportPlan plan;
    QSet<QString> labels;
    for (auto it = names.cbegin(); it != names.cend(); ++it) {
        const auto name = it.value().trimmed();
        if (name.isEmpty() || labels.contains(name))
            plan.errors.append(QString("Invalid or duplicate name for class %1").arg(it.key()));
        labels.insert(name);
        const int next = plan.categories.size();
        if (it.key() != next) {
            if (options.remapIds)
                plan.warnings.append(QString("Export class %1 as %2 (%3)").arg(it.key()).arg(next).arg(name));
            else if (!plan.errors.contains("Class IDs must be contiguous. Enable remapping."))
                plan.errors.append("Class IDs must be contiguous. Enable remapping.");
        }
        plan.categories.insert(it.key(), next);
    }

    auto &counts = plan.counts;
    counts["Pending suggestions omitted"] = 0;
    QMap<int, QVector<int>> groups;
    for (const auto &image : images) {
        if (image.removed)
            continue;
        int annotations = 0, pending = 0;
        for (const auto &box : image.boxes) {
            if (!box.suggestionOnly())
                ++annotations;
            if (box.origin == "pending")
                ++pending;
        }
        counts["Pending suggestions omitted"] += pending;
        if (image.empty && pending)
            ++counts["Empty images with suggestions"];
        if (annotations && pending)
            ++counts["Partially reviewed images"];
        QString reason;
        if (!image.issues.isEmpty())
            reason = "label errors";
        else if (!annotations && !image.empty)
            reason = "no annotations or empty confirmation";
        else if (options.reviewedOnly && (!image.reviewed || pending))
            reason = "review required";
        else if (options.skipConflicts && image.empty && pending)
            reason = "empty label conflict";
        if (!reason.isEmpty()) {
            ++counts[image.split + " held back (" + reason + ")"];
            continue;
        }
        plan.splits.insert(image.id, image.split);
        if (image.scene > 0)
            groups[image.scene].append(image.id);
    }

    if (options.validation || options.test) {
        const int n = groups.size();
        if (options.validation < 0 || options.test < 0 || options.validation + options.test >= 100)
            plan.errors.append("Leave at least 1% for training.");
        else if (n < 1 + (options.validation > 0) + (options.test > 0))
            plan.errors.append("Not enough labeled scenes. Choose fewer splits or add more scenes.");
        else {
            // Reserve whole contiguous blocks of scenes. Never split one scene across sets.
            const int val = options.validation
                ? qBound(1, qRound(n * options.validation / 100.), n - 1 - int(options.test > 0))
                : 0;
            const int test = options.test ? qBound(1, qRound(n * options.test / 100.), n - val - 1) : 0;
            int index = 0;
            for (const auto &group : groups) {
                const auto split = index < n - val - test ? "train" : index < n - test ? "val" : "test";
                for (int id : group)
                    plan.splits[id] = split;
                ++index;
            }
        }
    }

    QHash<QByteArray, QString> seen;
    for (const auto &image : images) {
        if (!plan.splits.contains(image.id))
            continue;
        const auto split = plan.splits.value(image.id);
        ++counts[split + " included"];
        if (image.empty)
            ++counts[split + " included empty"];
        if (image.digest.isEmpty())
            plan.errors.append("Missing source fingerprint for " + image.relative);
        else if (seen.contains(image.digest) && seen.value(image.digest) != split)
            ++counts["Duplicate files across splits"];
        else
            seen.insert(image.digest, split);
        if (options.requireValidation && (image.size.width() < 10 || image.size.height() < 10))
            plan.errors.append("Too small for training: " + image.relative);
    }
    if (!counts.value("train included"))
        plan.errors.append("No eligible training images.");
    if (!counts.value("val included")) {
        if (options.requireValidation)
            plan.errors.append("No validation images. Assign labeled scenes to validation.");
        else
            plan.warnings.append("No validation set. Supply one before training.");
    }
    if (counts.value("Duplicate files across splits")) {
        if (options.requireValidation)
            plan.errors.append("Identical files occur in different splits.");
        else
            plan.warnings.append("Check duplicate files across splits before training.");
    }
    return plan;
}
}

ExportPlan Dataset::plan(const ExportOptions &options) const
{
    return buildPlan(images(), classes(), options);
}

QString Dataset::exportTo(const QString &destination, const Progress &progress, const ExportOptions &options)
{
    Transaction transaction(db);
    const auto base = root();
    const auto targetInfo = QFileInfo(QDir::cleanPath(QFileInfo(destination).absoluteFilePath()));
    const auto parent = QFileInfo(targetInfo.absolutePath()).canonicalFilePath();
    if (parent.isEmpty())
        fail("Export parent directory does not exist.");
    const auto target = absolute(parent, targetInfo.fileName());
    if (within(base, target))
        fail("Export destination must be outside the source dataset.");
    if (QFileInfo::exists(target) || QFileInfo(target).isSymLink())
        fail("Export destination already exists.");
    const auto snapshot = images();
    const auto categories = classes();
    auto report = buildPlan(snapshot, categories, options);
    if (!report.errors.isEmpty())
        fail(report.errors.join('\n'));
    QTemporaryDir stage(absolute(parent, ".yolo-export-XXXXXX"));
    if (!stage.isValid())
        fail(stage.errorString());
    QSet<QString> outputs;
    int processed = 0;
    for (const auto &image : snapshot) {
        if (progress && !progress(processed++, "Checking and staging images"))
            return { };
        if (!report.splits.contains(image.id))
            continue;
        if ((image.split != "train" && image.split != "val" && image.split != "test")
            || !QDir::isRelativePath(image.relative) || image.relative == ".." || image.relative.startsWith("../")
            || QDir::cleanPath(image.relative) != image.relative)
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
        QByteArray bytes;
        bool oriented = false;
        const auto pixels = decode(image, bytes, &oriented);
        const auto split = report.splits.value(image.id);
        const auto tail = split + "/" + folders.join('/');
        QString imagePath = "images/" + tail;
        const auto labelPath = "labels/" + stem(tail) + ".txt";
        // Freeze the exact orientation used by the editor. Do not copy EXIF into the PNG.
        const QStringList native { "jpg", "jpeg", "png", "bmp", "webp", "tif", "tiff" };
        if (oriented || !native.contains(QFileInfo(tail).suffix().toLower())) {
            imagePath = stem(imagePath) + ".png";
            QBuffer output(&bytes);
            if (!output.open(QIODevice::WriteOnly | QIODevice::Truncate) || !pixels.save(&output, "PNG"))
                fail("Cannot convert " + image.relative);
            ++report.counts["Images normalized to PNG"];
        }
        if (outputs.contains(imagePath) || outputs.contains(labelPath))
            fail("Conflicting export output: " + labelPath);
        outputs.insert(imagePath);
        outputs.insert(labelPath);
        write(absolute(stage.path(), imagePath), bytes);
        QByteArray data;
        QSet<QByteArray> unique;
        for (const auto &box : image.boxes) {
            if (box.suggestionOnly())
                continue;
            if (!validBox(box.rect, image.size) || !report.categories.contains(box.category))
                fail("Invalid annotation: " + image.relative);
            const auto num = [](double value) { return QByteArray::number(value, 'g', 17); };
            const auto line = QByteArray::number(report.categories.value(box.category)) + ' '
                + num(box.rect.center().x() / image.size.width()) + ' '
                + num(box.rect.center().y() / image.size.height()) + ' ' + num(box.rect.width() / image.size.width())
                + ' ' + num(box.rect.height() / image.size.height()) + '\n';
            if (unique.contains(line)) {
                ++report.counts["Duplicate annotations omitted"];
                continue;
            }
            unique.insert(line);
            data += line;
            ++report.counts[split + " boxes"];
        }
        write(absolute(stage.path(), labelPath), data);
    }
    YAML::Emitter yaml;
    yaml << YAML::BeginMap;
    for (const auto &split : QStringList { "train", "val", "test" }) {
        if (report.counts.value(split + " included"))
            yaml << YAML::Key << split.toStdString() << YAML::Value << ("images/" + split).toStdString();
    }
    yaml << YAML::Key << "names" << YAML::Value << YAML::BeginMap;
    for (auto it = categories.cbegin(); it != categories.cend(); ++it)
        yaml << YAML::Key << report.categories.value(it.key()) << YAML::Value << YAML::DoubleQuoted
             << it.value().toStdString();
    yaml << YAML::EndMap << YAML::EndMap;
    if (!yaml.good())
        fail("Cannot write dataset metadata.");
    write(absolute(stage.path(), "data.yaml"), QByteArray(yaml.c_str()) + '\n');
    transaction.commit();
    if (!options.verifyPython.isEmpty()) {
        QTemporaryDir job;
        if (!job.isValid() || !QFile::copy(":/verify_export.py", job.filePath("verify_export.py")))
            fail("Cannot prepare the training loader check.");
        QJsonObject expected;
        for (auto it = categories.cbegin(); it != categories.cend(); ++it)
            expected.insert(QString::number(report.categories.value(it.key())), it.value());
        write(job.filePath("names.json"), QJsonDocument(expected).toJson());
        QProcess worker;
        worker.setProcessChannelMode(QProcess::MergedChannels);
        worker.setStandardOutputFile(job.filePath("log"));
        auto environment = QProcessEnvironment::systemEnvironment();
        environment.insert("YOLO_OFFLINE", "true");
        environment.insert("PYTHONIOENCODING", "utf-8");
        worker.setProcessEnvironment(environment);
        worker.start(options.verifyPython,
                     { "-B", job.filePath("verify_export.py"), stage.path(), job.filePath("names.json") });
        if (!worker.waitForStarted())
            fail(worker.errorString());
        while (worker.state() != QProcess::NotRunning) {
            if (progress && !progress(processed, "Verifying with Ultralytics")) {
                worker.kill();
                worker.waitForFinished();
                return { };
            }
            worker.waitForFinished(150);
        }
        if (worker.exitStatus() != QProcess::NormalExit || worker.exitCode() != 0)
            fail("Training loader verification failed.\n" + read(job.filePath("log")).right(1800));
        report.warnings.append("Verified with the Ultralytics training loader.");
    }
    if (progress && !progress(processed, "Publishing export"))
        return { };
    publish(stage.path(), target);
    stage.setAutoRemove(false);
    return report.summary();
}
