#include "PinRepo.h"

#include <QDateTime>
#include <QDebug>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QSqlDatabase>
#include <QSqlError>
#include <QSqlQuery>
#include <QUuid>
#include <QVariant>

#include "contracts/Types.h"

namespace {

const QString kHistoryOrder = QStringLiteral("closed_at DESC, closed_seq DESC, seq DESC");

bool isSafeFileName(const QString &name)
{
    if (name.isEmpty() || name == QLatin1String(".") || name == QLatin1String(".."))
        return false;
    if (name.contains(QLatin1Char('/')) || name.contains(QLatin1Char('\\')) || name.contains(QLatin1Char(':')))
        return false;
    if (name.contains(QLatin1String("..")))
        return false;
    return true;
}

int normalizeRotation(int rotation)
{
    int r = rotation % 360;
    if (r < 0)
        r += 360;
    // Only right angles are meaningful; snap anything else to the nearest 90.
    if (r % 90 != 0)
        r = ((r + 45) / 90) * 90;
    r %= 360;
    return r;
}

PinRecord normalized(PinRecord r)
{
    r.zoom = qBound(0.1, r.zoom, 4.0);
    r.opacity = qBound(0.1, r.opacity, 1.0);
    r.rotation = normalizeRotation(r.rotation);
    if (!r.createdAt.isValid())
        r.createdAt = QDateTime::currentDateTimeUtc();
    return r;
}

PinRecord recordFromQuery(const QSqlQuery &q)
{
    PinRecord r;
    r.seq = q.value(QStringLiteral("seq")).toLongLong();
    r.id = q.value(QStringLiteral("id")).toString();
    r.fileName = q.value(QStringLiteral("file_name")).toString();
    r.state = q.value(QStringLiteral("state")).toString();
    r.source = q.value(QStringLiteral("source")).toInt() == int(qtshot::PinSource::Clipboard)
                   ? qtshot::PinSource::Clipboard
                   : qtshot::PinSource::Screenshot;
    r.position = QPointF(q.value(QStringLiteral("pos_x")).toDouble(), q.value(QStringLiteral("pos_y")).toDouble());
    r.logicalSize = QSizeF(q.value(QStringLiteral("logical_w")).toDouble(),
                           q.value(QStringLiteral("logical_h")).toDouble());
    r.zoom = q.value(QStringLiteral("zoom")).toDouble();
    r.rotation = q.value(QStringLiteral("rotation")).toInt();
    r.flipH = q.value(QStringLiteral("flip_h")).toInt() != 0;
    r.flipV = q.value(QStringLiteral("flip_v")).toInt() != 0;
    r.opacity = q.value(QStringLiteral("opacity")).toDouble();
    r.topmost = q.value(QStringLiteral("topmost")).toInt() != 0;
    r.locked = q.value(QStringLiteral("locked")).toInt() != 0;
    r.createdAt = QDateTime::fromMSecsSinceEpoch(q.value(QStringLiteral("created_at")).toLongLong(), Qt::UTC);
    const QVariant closed = q.value(QStringLiteral("closed_at"));
    if (!closed.isNull())
        r.closedAt = QDateTime::fromMSecsSinceEpoch(closed.toLongLong(), Qt::UTC);
    return r;
}

const QString kSelectColumns = QStringLiteral(
    "seq, id, file_name, state, source, pos_x, pos_y, logical_w, logical_h, zoom, rotation, "
    "flip_h, flip_v, opacity, topmost, locked, created_at, closed_at");

void setError(QString *error, const QString &message)
{
    if (error)
        *error = message;
}

QString queryError(const QSqlQuery &q)
{
    return q.lastError().text().trimmed();
}

} // namespace

struct PinRepo::Private {
    QString dbPath;
    QString imagesDir;
    QString connectionName;
    QSqlDatabase db;
    bool opened = false;
    int historyLimit = 100;

    QSqlDatabase database() const { return db; }
};

PinRepo::PinRepo(const QString &dbFilePath, const QString &imagesDir, const QString &connectionName)
    : d(new Private)
{
    d->dbPath = dbFilePath;
    d->imagesDir = QDir::cleanPath(imagesDir);
    d->connectionName = connectionName.isEmpty()
                            ? QStringLiteral("qtshot_pin_repo_%1").arg(reinterpret_cast<quintptr>(this), 0, 16)
                            : connectionName;
}

PinRepo::~PinRepo()
{
    close();
    delete d;
    d = nullptr;
}

bool PinRepo::open(QString *error)
{
    if (error)
        error->clear();
    if (d->opened)
        return true;

    if (!QSqlDatabase::isDriverAvailable(QStringLiteral("QSQLITE"))) {
        setError(error, QStringLiteral("缺少 SQLite 驱动（QSQLITE），无法使用贴图历史。"));
        return false;
    }

    const QFileInfo dbInfo(d->dbPath);
    if (!dbInfo.absolutePath().isEmpty() && !QDir().mkpath(dbInfo.absolutePath())) {
        setError(error, QStringLiteral("无法创建贴图数据目录：%1").arg(QDir::toNativeSeparators(dbInfo.absolutePath())));
        return false;
    }
    if (!d->imagesDir.isEmpty() && !QDir().mkpath(d->imagesDir)) {
        setError(error, QStringLiteral("无法创建贴图图片目录：%1").arg(QDir::toNativeSeparators(d->imagesDir)));
        return false;
    }

    if (QSqlDatabase::contains(d->connectionName)) {
        // A stale connection with our generated name should not happen, but a
        // caller-supplied name might still exist. Refuse rather than hijack it.
        QSqlDatabase existing = QSqlDatabase::database(d->connectionName, false);
        if (existing.isOpen()) {
            setError(error, QStringLiteral("贴图数据库连接名已被占用：%1").arg(d->connectionName));
            return false;
        }
        QSqlDatabase::removeDatabase(d->connectionName);
    }

    d->db = QSqlDatabase::addDatabase(QStringLiteral("QSQLITE"), d->connectionName);
    d->db.setDatabaseName(d->dbPath);
    if (!d->db.open()) {
        const QString reason = d->db.lastError().text().trimmed();
        d->db = QSqlDatabase();
        QSqlDatabase::removeDatabase(d->connectionName);
        setError(error, QStringLiteral("无法打开贴图数据库：%1").arg(reason));
        return false;
    }

    {
        QSqlQuery pragma(d->db);
        pragma.exec(QStringLiteral("PRAGMA busy_timeout = 5000"));
        pragma.exec(QStringLiteral("PRAGMA journal_mode = WAL"));
        pragma.exec(QStringLiteral("PRAGMA synchronous = FULL"));
    }

    // ---- schema version / simple migration ----
    int userVersion = 0;
    {
        QSqlQuery q(d->db);
        if (!q.exec(QStringLiteral("PRAGMA user_version")) || !q.next()) {
            const QString reason = queryError(q);
            close();
            setError(error, QStringLiteral("无法读取贴图数据库版本：%1").arg(reason));
            return false;
        }
        userVersion = q.value(0).toInt();
    }
    if (userVersion > kSchemaVersion) {
        close();
        setError(error, QStringLiteral("贴图数据库版本较新（%1），当前程序仅支持到版本 %2，未做任何修改。")
                            .arg(userVersion)
                            .arg(kSchemaVersion));
        return false;
    }

    {
        QSqlQuery q(d->db);
        const bool ok = q.exec(QStringLiteral(
            "CREATE TABLE IF NOT EXISTS pins ("
            " seq INTEGER PRIMARY KEY AUTOINCREMENT,"
            " id TEXT NOT NULL UNIQUE,"
            " file_name TEXT NOT NULL,"
            " state TEXT NOT NULL CHECK(state IN ('active','history')),"
            " source INTEGER NOT NULL,"
            " pos_x REAL NOT NULL,"
            " pos_y REAL NOT NULL,"
            " logical_w REAL NOT NULL,"
            " logical_h REAL NOT NULL,"
            " zoom REAL NOT NULL,"
            " rotation INTEGER NOT NULL,"
            " flip_h INTEGER NOT NULL,"
            " flip_v INTEGER NOT NULL,"
            " opacity REAL NOT NULL,"
            " topmost INTEGER NOT NULL,"
            " locked INTEGER NOT NULL,"
            " created_at INTEGER NOT NULL,"
            " closed_at INTEGER,"
            " closed_seq INTEGER NOT NULL DEFAULT 0"
            ")"));
        if (!ok) {
            const QString reason = queryError(q);
            close();
            setError(error, QStringLiteral("无法创建贴图数据表：%1").arg(reason));
            return false;
        }
    }

    if (userVersion < kSchemaVersion) {
        // v0 (pre-versioned) tables may lack columns added later. Add whichever
        // are missing with safe defaults, then bump user_version inside a
        // transaction. Unknown legacy columns are left alone.
        struct Col { const char *name; const char *ddl; };
        static const Col required[] = {
            {"id", "ALTER TABLE pins ADD COLUMN id TEXT NOT NULL DEFAULT ''"},
            {"file_name", "ALTER TABLE pins ADD COLUMN file_name TEXT NOT NULL DEFAULT ''"},
            {"state", "ALTER TABLE pins ADD COLUMN state TEXT NOT NULL DEFAULT 'active'"},
            {"source", "ALTER TABLE pins ADD COLUMN source INTEGER NOT NULL DEFAULT 0"},
            {"pos_x", "ALTER TABLE pins ADD COLUMN pos_x REAL NOT NULL DEFAULT 0"},
            {"pos_y", "ALTER TABLE pins ADD COLUMN pos_y REAL NOT NULL DEFAULT 0"},
            {"logical_w", "ALTER TABLE pins ADD COLUMN logical_w REAL NOT NULL DEFAULT 0"},
            {"logical_h", "ALTER TABLE pins ADD COLUMN logical_h REAL NOT NULL DEFAULT 0"},
            {"zoom", "ALTER TABLE pins ADD COLUMN zoom REAL NOT NULL DEFAULT 1"},
            {"rotation", "ALTER TABLE pins ADD COLUMN rotation INTEGER NOT NULL DEFAULT 0"},
            {"flip_h", "ALTER TABLE pins ADD COLUMN flip_h INTEGER NOT NULL DEFAULT 0"},
            {"flip_v", "ALTER TABLE pins ADD COLUMN flip_v INTEGER NOT NULL DEFAULT 0"},
            {"opacity", "ALTER TABLE pins ADD COLUMN opacity REAL NOT NULL DEFAULT 1"},
            {"topmost", "ALTER TABLE pins ADD COLUMN topmost INTEGER NOT NULL DEFAULT 1"},
            {"locked", "ALTER TABLE pins ADD COLUMN locked INTEGER NOT NULL DEFAULT 0"},
            {"created_at", "ALTER TABLE pins ADD COLUMN created_at INTEGER NOT NULL DEFAULT 0"},
            {"closed_at", "ALTER TABLE pins ADD COLUMN closed_at INTEGER"},
            {"closed_seq", "ALTER TABLE pins ADD COLUMN closed_seq INTEGER NOT NULL DEFAULT 0"},
        };
        QStringList existing;
        {
            QSqlQuery info(d->db);
            if (!info.exec(QStringLiteral("PRAGMA table_info(pins)"))) {
                const QString reason = queryError(info);
                close();
                setError(error, QStringLiteral("无法检查贴图数据表结构：%1").arg(reason));
                return false;
            }
            while (info.next())
                existing << info.value(1).toString();
        }
        if (!d->db.transaction()) {
            const QString reason = d->db.lastError().text();
            close();
            setError(error, QStringLiteral("无法开始数据库迁移：%1").arg(reason));
            return false;
        }
        for (const Col &col : required) {
            if (existing.contains(QString::fromLatin1(col.name)))
                continue;
            QSqlQuery alter(d->db);
            if (!alter.exec(QString::fromLatin1(col.ddl))) {
                const QString reason = queryError(alter);
                d->db.rollback();
                close();
                setError(error, QStringLiteral("贴图数据库迁移失败：%1").arg(reason));
                return false;
            }
        }
        {
            QSqlQuery version(d->db);
            if (!version.exec(QStringLiteral("PRAGMA user_version = %1").arg(kSchemaVersion))) {
                const QString reason = queryError(version);
                d->db.rollback();
                close();
                setError(error, QStringLiteral("无法写入贴图数据库版本：%1").arg(reason));
                return false;
            }
        }
        if (!d->db.commit()) {
            const QString reason = d->db.lastError().text();
            d->db.rollback();
            close();
            setError(error, QStringLiteral("贴图数据库迁移提交失败：%1").arg(reason));
            return false;
        }
    }

    {
        QSqlQuery index(d->db);
        index.exec(QStringLiteral("CREATE INDEX IF NOT EXISTS idx_pins_state ON pins(state, closed_at, closed_seq)"));
    }

    d->opened = true;
    return true;
}

void PinRepo::close()
{
    if (d->db.isValid()) {
        const QString name = d->connectionName;
        if (d->db.isOpen())
            d->db.close();
        d->db = QSqlDatabase();
        QSqlDatabase::removeDatabase(name);
    }
    d->opened = false;
}

bool PinRepo::isOpen() const
{
    return d->opened && d->db.isOpen();
}

QString PinRepo::dbFilePath() const
{
    return d->dbPath;
}

QString PinRepo::imagesDir() const
{
    return d->imagesDir;
}

QString PinRepo::imagePath(const PinRecord &record) const
{
    return imagePathForFileName(record.fileName);
}

QString PinRepo::imagePathForFileName(const QString &fileName) const
{
    if (!isSafeFileName(fileName) || d->imagesDir.isEmpty())
        return QString();
    return d->imagesDir + QLatin1Char('/') + fileName;
}

void PinRepo::setHistoryLimit(int limit)
{
    d->historyLimit = qBound(qtshot::kMinHistoryLimit, limit, qtshot::kMaxHistoryLimit);
}

int PinRepo::historyLimit() const
{
    return d->historyLimit;
}

QString PinRepo::limitReachedMessage()
{
    return QStringLiteral("活动贴图已达上限 50，请关闭或销毁部分贴图");
}

bool PinRepo::isValidStateName(const QString &state)
{
    return state == QLatin1String("active") || state == QLatin1String("history");
}

bool PinRepo::insertNew(const PinRecord &input, QString *error)
{
    if (error)
        error->clear();
    if (!isOpen()) {
        setError(error, QStringLiteral("贴图数据库不可用。"));
        return false;
    }

    PinRecord record = normalized(input);
    if (record.id.trimmed().isEmpty())
        record.id = QUuid::createUuid().toString(QUuid::WithoutBraces);
    if (!isSafeFileName(record.fileName)) {
        setError(error, QStringLiteral("贴图文件名无效：%1").arg(record.fileName));
        return false;
    }
    if (!(record.logicalSize.width() > 0.0) || !(record.logicalSize.height() > 0.0)) {
        setError(error, QStringLiteral("贴图逻辑尺寸无效。"));
        return false;
    }

    if (!d->db.transaction()) {
        setError(error, QStringLiteral("无法开始数据库事务：%1").arg(d->db.lastError().text()));
        return false;
    }

    int active = 0;
    {
        QSqlQuery count(d->db);
        count.prepare(QStringLiteral("SELECT COUNT(*) FROM pins WHERE state = 'active'"));
        if (!count.exec() || !count.next()) {
            const QString reason = queryError(count);
            d->db.rollback();
            setError(error, QStringLiteral("无法读取贴图数量：%1").arg(reason));
            return false;
        }
        active = count.value(0).toInt();
    }
    if (active >= qtshot::kMaxActivePins) {
        d->db.rollback();
        setError(error, limitReachedMessage());
        return false;
    }

    {
        QSqlQuery q(d->db);
        q.prepare(QStringLiteral(
            "INSERT INTO pins (id, file_name, state, source, pos_x, pos_y, logical_w, logical_h, zoom,"
            " rotation, flip_h, flip_v, opacity, topmost, locked, created_at, closed_at, closed_seq)"
            " VALUES (:id, :file_name, 'active', :source, :pos_x, :pos_y, :logical_w, :logical_h, :zoom,"
            " :rotation, :flip_h, :flip_v, :opacity, :topmost, :locked, :created_at, NULL, 0)"));
        q.bindValue(QStringLiteral(":id"), record.id);
        q.bindValue(QStringLiteral(":file_name"), record.fileName);
        q.bindValue(QStringLiteral(":source"), int(record.source));
        q.bindValue(QStringLiteral(":pos_x"), record.position.x());
        q.bindValue(QStringLiteral(":pos_y"), record.position.y());
        q.bindValue(QStringLiteral(":logical_w"), record.logicalSize.width());
        q.bindValue(QStringLiteral(":logical_h"), record.logicalSize.height());
        q.bindValue(QStringLiteral(":zoom"), record.zoom);
        q.bindValue(QStringLiteral(":rotation"), record.rotation);
        q.bindValue(QStringLiteral(":flip_h"), record.flipH ? 1 : 0);
        q.bindValue(QStringLiteral(":flip_v"), record.flipV ? 1 : 0);
        q.bindValue(QStringLiteral(":opacity"), record.opacity);
        q.bindValue(QStringLiteral(":topmost"), record.topmost ? 1 : 0);
        q.bindValue(QStringLiteral(":locked"), record.locked ? 1 : 0);
        q.bindValue(QStringLiteral(":created_at"), record.createdAt.toMSecsSinceEpoch());
        if (!q.exec()) {
            const QString reason = queryError(q);
            d->db.rollback();
            setError(error, QStringLiteral("无法写入贴图记录：%1").arg(reason));
            return false;
        }
    }

    if (!d->db.commit()) {
        const QString reason = d->db.lastError().text();
        d->db.rollback();
        setError(error, QStringLiteral("无法提交贴图记录：%1").arg(reason));
        return false;
    }
    return true;
}

std::optional<PinRecord> PinRepo::recordById(const QString &id, QString *error) const
{
    if (error)
        error->clear();
    if (!isOpen()) {
        setError(error, QStringLiteral("贴图数据库不可用。"));
        return std::nullopt;
    }
    QSqlQuery q(d->db);
    q.prepare(QStringLiteral("SELECT %1 FROM pins WHERE id = :id").arg(kSelectColumns));
    q.bindValue(QStringLiteral(":id"), id);
    if (!q.exec()) {
        setError(error, QStringLiteral("无法读取贴图记录：%1").arg(queryError(q)));
        return std::nullopt;
    }
    if (!q.next())
        return std::nullopt;
    PinRecord r = recordFromQuery(q);
    if (!isValidStateName(r.state) || r.id.isEmpty())
        return std::nullopt;
    return r;
}

QVector<PinRecord> PinRepo::activeRecords(QString *error) const
{
    if (error)
        error->clear();
    QVector<PinRecord> out;
    if (!isOpen()) {
        setError(error, QStringLiteral("贴图数据库不可用。"));
        return out;
    }
    QSqlQuery q(d->db);
    if (!q.exec(QStringLiteral("SELECT %1 FROM pins WHERE state = 'active' ORDER BY seq ASC").arg(kSelectColumns))) {
        setError(error, QStringLiteral("无法读取活动贴图：%1").arg(queryError(q)));
        return out;
    }
    while (q.next()) {
        const PinRecord r = recordFromQuery(q);
        if (isValidStateName(r.state) && !r.id.isEmpty())
            out.push_back(r);
    }
    return out;
}

QVector<PinRecord> PinRepo::historyRecords(QString *error) const
{
    if (error)
        error->clear();
    QVector<PinRecord> out;
    if (!isOpen()) {
        setError(error, QStringLiteral("贴图数据库不可用。"));
        return out;
    }
    QSqlQuery q(d->db);
    if (!q.exec(QStringLiteral("SELECT %1 FROM pins WHERE state = 'history' ORDER BY %2")
                    .arg(kSelectColumns, kHistoryOrder))) {
        setError(error, QStringLiteral("无法读取贴图历史：%1").arg(queryError(q)));
        return out;
    }
    while (q.next()) {
        const PinRecord r = recordFromQuery(q);
        if (isValidStateName(r.state) && !r.id.isEmpty())
            out.push_back(r);
    }
    return out;
}

std::optional<PinRecord> PinRepo::latestHistory(QString *error) const
{
    if (error)
        error->clear();
    if (!isOpen()) {
        setError(error, QStringLiteral("贴图数据库不可用。"));
        return std::nullopt;
    }
    QSqlQuery q(d->db);
    if (!q.exec(QStringLiteral("SELECT %1 FROM pins WHERE state = 'history' ORDER BY %2 LIMIT 1")
                    .arg(kSelectColumns, kHistoryOrder))) {
        setError(error, QStringLiteral("无法读取贴图历史：%1").arg(queryError(q)));
        return std::nullopt;
    }
    if (!q.next())
        return std::nullopt;
    PinRecord r = recordFromQuery(q);
    if (!isValidStateName(r.state) || r.id.isEmpty())
        return std::nullopt;
    return r;
}

int PinRepo::activeCount(QString *error) const
{
    if (error)
        error->clear();
    if (!isOpen()) {
        setError(error, QStringLiteral("贴图数据库不可用。"));
        return 0;
    }
    QSqlQuery q(d->db);
    if (!q.exec(QStringLiteral("SELECT COUNT(*) FROM pins WHERE state = 'active'")) || !q.next()) {
        setError(error, QStringLiteral("无法读取贴图数量：%1").arg(queryError(q)));
        return 0;
    }
    return q.value(0).toInt();
}

int PinRepo::historyCount(QString *error) const
{
    if (error)
        error->clear();
    if (!isOpen()) {
        setError(error, QStringLiteral("贴图数据库不可用。"));
        return 0;
    }
    QSqlQuery q(d->db);
    if (!q.exec(QStringLiteral("SELECT COUNT(*) FROM pins WHERE state = 'history'")) || !q.next()) {
        setError(error, QStringLiteral("无法读取贴图历史数量：%1").arg(queryError(q)));
        return 0;
    }
    return q.value(0).toInt();
}

bool PinRepo::saveRecord(const PinRecord &input, QString *error)
{
    if (error)
        error->clear();
    if (!isOpen()) {
        setError(error, QStringLiteral("贴图数据库不可用。"));
        return false;
    }
    PinRecord r = normalized(input);
    if (r.id.isEmpty()) {
        setError(error, QStringLiteral("贴图记录不存在。"));
        return false;
    }
    QSqlQuery q(d->db);
    q.prepare(QStringLiteral(
        "UPDATE pins SET pos_x = :pos_x, pos_y = :pos_y, logical_w = :logical_w, logical_h = :logical_h,"
        " zoom = :zoom, rotation = :rotation, flip_h = :flip_h, flip_v = :flip_v, opacity = :opacity,"
        " topmost = :topmost, locked = :locked WHERE id = :id AND state = 'active'"));
    q.bindValue(QStringLiteral(":pos_x"), r.position.x());
    q.bindValue(QStringLiteral(":pos_y"), r.position.y());
    q.bindValue(QStringLiteral(":logical_w"), r.logicalSize.width());
    q.bindValue(QStringLiteral(":logical_h"), r.logicalSize.height());
    q.bindValue(QStringLiteral(":zoom"), r.zoom);
    q.bindValue(QStringLiteral(":rotation"), r.rotation);
    q.bindValue(QStringLiteral(":flip_h"), r.flipH ? 1 : 0);
    q.bindValue(QStringLiteral(":flip_v"), r.flipV ? 1 : 0);
    q.bindValue(QStringLiteral(":opacity"), r.opacity);
    q.bindValue(QStringLiteral(":topmost"), r.topmost ? 1 : 0);
    q.bindValue(QStringLiteral(":locked"), r.locked ? 1 : 0);
    q.bindValue(QStringLiteral(":id"), r.id);
    if (!q.exec()) {
        setError(error, QStringLiteral("无法保存贴图状态：%1").arg(queryError(q)));
        return false;
    }
    if (q.numRowsAffected() <= 0) {
        setError(error, QStringLiteral("贴图记录不存在或已关闭，状态未保存。"));
        return false;
    }
    return true;
}

bool PinRepo::closeToHistory(const QString &id, QString *error, QString *warning)
{
    if (error)
        error->clear();
    if (warning)
        warning->clear();
    if (!isOpen()) {
        setError(error, QStringLiteral("贴图数据库不可用。"));
        return false;
    }

    QVector<QPair<QString, QString>> evicted; // id, file_name
    if (!d->db.transaction()) {
        setError(error, QStringLiteral("无法开始数据库事务：%1").arg(d->db.lastError().text()));
        return false;
    }

    PinRecord record;
    bool found = false;
    {
        QSqlQuery q(d->db);
        q.prepare(QStringLiteral("SELECT %1 FROM pins WHERE id = :id").arg(kSelectColumns));
        q.bindValue(QStringLiteral(":id"), id);
        if (!q.exec()) {
            const QString reason = queryError(q);
            d->db.rollback();
            setError(error, QStringLiteral("无法读取贴图记录：%1").arg(reason));
            return false;
        }
        if (q.next()) {
            record = recordFromQuery(q);
            found = true;
        }
    }
    if (!found) {
        d->db.rollback();
        setError(error, QStringLiteral("贴图记录不存在，无法关闭。"));
        return false;
    }
    if (record.state != QLatin1String("active")) {
        d->db.rollback();
        setError(error, QStringLiteral("贴图已经关闭。"));
        return false;
    }
    if (record.locked) {
        d->db.rollback();
        setError(error, QStringLiteral("贴图已锁定，无法关闭。"));
        return false;
    }

    qint64 nextSeq = 0;
    {
        QSqlQuery q(d->db);
        if (!q.exec(QStringLiteral("SELECT COALESCE(MAX(closed_seq), 0) + 1 FROM pins")) || !q.next()) {
            const QString reason = queryError(q);
            d->db.rollback();
            setError(error, QStringLiteral("无法计算关闭顺序：%1").arg(reason));
            return false;
        }
        nextSeq = q.value(0).toLongLong();
    }
    const qint64 now = QDateTime::currentDateTimeUtc().toMSecsSinceEpoch();
    {
        QSqlQuery q(d->db);
        q.prepare(QStringLiteral(
            "UPDATE pins SET state = 'history', closed_at = :closed_at, closed_seq = :closed_seq"
            " WHERE id = :id AND state = 'active'"));
        q.bindValue(QStringLiteral(":closed_at"), now);
        q.bindValue(QStringLiteral(":closed_seq"), nextSeq);
        q.bindValue(QStringLiteral(":id"), id);
        if (!q.exec() || q.numRowsAffected() != 1) {
            const QString reason = queryError(q);
            d->db.rollback();
            setError(error, QStringLiteral("无法把贴图转入历史：%1").arg(reason.isEmpty() ? QStringLiteral("记录已变化") : reason));
            return false;
        }
    }

    // Enforce the history limit in the same transaction, then delete PNGs only
    // after the commit succeeded.
    QString evictError;
    {
        QSqlQuery q(d->db);
        q.prepare(QStringLiteral("SELECT id, file_name FROM pins WHERE state = 'history' ORDER BY %1 LIMIT -1 OFFSET :limit")
                      .arg(kHistoryOrder));
        q.bindValue(QStringLiteral(":limit"), d->historyLimit);
        if (!q.exec()) {
            const QString reason = queryError(q);
            d->db.rollback();
            setError(error, QStringLiteral("无法检查历史上限：%1").arg(reason));
            return false;
        }
        while (q.next())
            evicted.push_back({q.value(0).toString(), q.value(1).toString()});
    }
    for (const auto &row : std::as_const(evicted)) {
        QSqlQuery del(d->db);
        del.prepare(QStringLiteral("DELETE FROM pins WHERE state = 'history' AND id = :id"));
        del.bindValue(QStringLiteral(":id"), row.first);
        if (!del.exec()) {
            const QString reason = queryError(del);
            d->db.rollback();
            setError(error, QStringLiteral("无法淘汰最旧的历史贴图：%1").arg(reason));
            return false;
        }
    }

    if (!d->db.commit()) {
        const QString reason = d->db.lastError().text();
        d->db.rollback();
        setError(error, QStringLiteral("无法提交贴图关闭状态：%1").arg(reason));
        return false;
    }

    QStringList failed;
    for (const auto &row : std::as_const(evicted)) {
        const QString &file = row.second;
        const QString path = imagePathForFileName(file);
        if (!path.isEmpty() && QFileInfo::exists(path) && !QFile::remove(path))
            failed << file;
    }
    if (!failed.isEmpty() && warning)
        *warning = QStringLiteral("历史贴图已超出上限，但有 %1 个旧图片文件未能删除。").arg(failed.size());
    return true;
}

bool PinRepo::closeAllActiveToHistory(QString *error, QString *warning)
{
    if (error)
        error->clear();
    if (warning)
        warning->clear();
    if (!isOpen()) {
        setError(error, QStringLiteral("贴图数据库不可用。"));
        return false;
    }

    if (!d->db.transaction()) {
        setError(error, QStringLiteral("无法开始数据库事务：%1").arg(d->db.lastError().text()));
        return false;
    }

    QVector<QPair<QString, QString>> active; // id, file_name
    {
        QSqlQuery q(d->db);
        if (!q.exec(QStringLiteral("SELECT id, file_name FROM pins WHERE state = 'active' ORDER BY seq ASC"))) {
            const QString reason = queryError(q);
            d->db.rollback();
            setError(error, QStringLiteral("无法读取活动贴图：%1").arg(reason));
            return false;
        }
        while (q.next())
            active.push_back({q.value(0).toString(), q.value(1).toString()});
    }

    qint64 nextSeq = 0;
    {
        QSqlQuery q(d->db);
        if (!q.exec(QStringLiteral("SELECT COALESCE(MAX(closed_seq), 0) + 1 FROM pins")) || !q.next()) {
            const QString reason = queryError(q);
            d->db.rollback();
            setError(error, QStringLiteral("无法计算关闭顺序：%1").arg(reason));
            return false;
        }
        nextSeq = q.value(0).toLongLong();
    }
    const qint64 now = QDateTime::currentDateTimeUtc().toMSecsSinceEpoch();
    for (const auto &row : std::as_const(active)) {
        QSqlQuery q(d->db);
        q.prepare(QStringLiteral(
            "UPDATE pins SET state = 'history', closed_at = :closed_at, closed_seq = :closed_seq"
            " WHERE id = :id AND state = 'active'"));
        q.bindValue(QStringLiteral(":closed_at"), now);
        q.bindValue(QStringLiteral(":closed_seq"), nextSeq++);
        q.bindValue(QStringLiteral(":id"), row.first);
        if (!q.exec() || q.numRowsAffected() != 1) {
            const QString reason = queryError(q);
            d->db.rollback();
            setError(error, QStringLiteral("无法把贴图转入历史：%1").arg(reason));
            return false;
        }
    }

    QVector<QPair<QString, QString>> evicted; // id, file_name
    {
        QSqlQuery q(d->db);
        q.prepare(QStringLiteral("SELECT id, file_name FROM pins WHERE state = 'history' ORDER BY %1 LIMIT -1 OFFSET :limit")
                      .arg(kHistoryOrder));
        q.bindValue(QStringLiteral(":limit"), d->historyLimit);
        if (!q.exec()) {
            const QString reason = queryError(q);
            d->db.rollback();
            setError(error, QStringLiteral("无法检查历史上限：%1").arg(reason));
            return false;
        }
        while (q.next())
            evicted.push_back({q.value(0).toString(), q.value(1).toString()});
    }
    for (const auto &row : std::as_const(evicted)) {
        QSqlQuery del(d->db);
        del.prepare(QStringLiteral("DELETE FROM pins WHERE state = 'history' AND id = :id"));
        del.bindValue(QStringLiteral(":id"), row.first);
        if (!del.exec()) {
            const QString reason = queryError(del);
            d->db.rollback();
            setError(error, QStringLiteral("无法淘汰最旧的历史贴图：%1").arg(reason));
            return false;
        }
    }

    if (!d->db.commit()) {
        const QString reason = d->db.lastError().text();
        d->db.rollback();
        setError(error, QStringLiteral("无法提交贴图关闭状态：%1").arg(reason));
        return false;
    }

    QStringList failed;
    for (const auto &row : std::as_const(evicted)) {
        const QString &file = row.second;
        const QString path = imagePathForFileName(file);
        if (!path.isEmpty() && QFileInfo::exists(path) && !QFile::remove(path))
            failed << file;
    }
    if (!failed.isEmpty() && warning)
        *warning = QStringLiteral("历史贴图已超出上限，但有 %1 个旧图片文件未能删除。").arg(failed.size());
    return true;
}

bool PinRepo::restoreFromHistory(const QString &id, QString *error)
{
    if (error)
        error->clear();
    if (!isOpen()) {
        setError(error, QStringLiteral("贴图数据库不可用。"));
        return false;
    }

    if (!d->db.transaction()) {
        setError(error, QStringLiteral("无法开始数据库事务：%1").arg(d->db.lastError().text()));
        return false;
    }

    QString state;
    bool found = false;
    {
        QSqlQuery q(d->db);
        q.prepare(QStringLiteral("SELECT state FROM pins WHERE id = :id"));
        q.bindValue(QStringLiteral(":id"), id);
        if (!q.exec()) {
            const QString reason = queryError(q);
            d->db.rollback();
            setError(error, QStringLiteral("无法读取贴图记录：%1").arg(reason));
            return false;
        }
        if (q.next()) {
            state = q.value(0).toString();
            found = true;
        }
    }
    if (!found) {
        d->db.rollback();
        setError(error, QStringLiteral("没有可恢复的已关闭贴图。"));
        return false;
    }
    if (state != QLatin1String("history")) {
        d->db.rollback();
        setError(error, QStringLiteral("该贴图不是已关闭的历史贴图。"));
        return false;
    }

    int active = 0;
    {
        QSqlQuery q(d->db);
        if (!q.exec(QStringLiteral("SELECT COUNT(*) FROM pins WHERE state = 'active'")) || !q.next()) {
            const QString reason = queryError(q);
            d->db.rollback();
            setError(error, QStringLiteral("无法读取贴图数量：%1").arg(reason));
            return false;
        }
        active = q.value(0).toInt();
    }
    if (active >= qtshot::kMaxActivePins) {
        d->db.rollback();
        setError(error, limitReachedMessage());
        return false;
    }

    {
        QSqlQuery q(d->db);
        q.prepare(QStringLiteral(
            "UPDATE pins SET state = 'active', closed_at = NULL, closed_seq = 0"
            " WHERE id = :id AND state = 'history'"));
        q.bindValue(QStringLiteral(":id"), id);
        if (!q.exec() || q.numRowsAffected() != 1) {
            const QString reason = queryError(q);
            d->db.rollback();
            setError(error, QStringLiteral("无法恢复历史贴图：%1").arg(reason.isEmpty() ? QStringLiteral("记录已变化") : reason));
            return false;
        }
    }

    if (!d->db.commit()) {
        const QString reason = d->db.lastError().text();
        d->db.rollback();
        setError(error, QStringLiteral("无法提交贴图恢复：%1").arg(reason));
        return false;
    }
    return true;
}

bool PinRepo::destroy(const QString &id, QString *error, QString *warning)
{
    if (error)
        error->clear();
    if (warning)
        warning->clear();
    if (!isOpen()) {
        setError(error, QStringLiteral("贴图数据库不可用。"));
        return false;
    }

    if (!d->db.transaction()) {
        setError(error, QStringLiteral("无法开始数据库事务：%1").arg(d->db.lastError().text()));
        return false;
    }
    QString fileName;
    bool found = false;
    {
        QSqlQuery q(d->db);
        q.prepare(QStringLiteral("SELECT file_name FROM pins WHERE id = :id"));
        q.bindValue(QStringLiteral(":id"), id);
        if (!q.exec()) {
            const QString reason = queryError(q);
            d->db.rollback();
            setError(error, QStringLiteral("无法读取贴图记录：%1").arg(reason));
            return false;
        }
        if (q.next()) {
            fileName = q.value(0).toString();
            found = true;
        }
    }
    if (!found) {
        d->db.rollback();
        setError(error, QStringLiteral("贴图记录不存在，无法销毁。"));
        return false;
    }
    {
        QSqlQuery q(d->db);
        q.prepare(QStringLiteral("DELETE FROM pins WHERE id = :id"));
        q.bindValue(QStringLiteral(":id"), id);
        if (!q.exec() || q.numRowsAffected() != 1) {
            const QString reason = queryError(q);
            d->db.rollback();
            setError(error, QStringLiteral("无法删除贴图记录：%1").arg(reason));
            return false;
        }
    }
    if (!d->db.commit()) {
        const QString reason = d->db.lastError().text();
        d->db.rollback();
        setError(error, QStringLiteral("无法提交贴图销毁：%1").arg(reason));
        return false;
    }

    const QString path = imagePathForFileName(fileName);
    if (!path.isEmpty() && QFileInfo::exists(path) && !QFile::remove(path)) {
        if (warning)
            *warning = QStringLiteral("贴图记录已删除，但图片文件未能删除：%1").arg(QDir::toNativeSeparators(path));
    }
    return true;
}

bool PinRepo::clearHistory(QStringList *removedIds, QString *error, QString *warning)
{
    if (removedIds)
        removedIds->clear();
    if (error)
        error->clear();
    if (warning)
        warning->clear();
    if (!isOpen()) {
        setError(error, QStringLiteral("贴图数据库不可用。"));
        return false;
    }

    if (!d->db.transaction()) {
        setError(error, QStringLiteral("无法开始数据库事务：%1").arg(d->db.lastError().text()));
        return false;
    }
    QStringList files;
    {
        QSqlQuery q(d->db);
        if (!q.exec(QStringLiteral("SELECT id, file_name FROM pins WHERE state = 'history'"))) {
            const QString reason = queryError(q);
            d->db.rollback();
            setError(error, QStringLiteral("无法读取贴图历史：%1").arg(reason));
            return false;
        }
        while (q.next()) {
            if (removedIds)
                removedIds->push_back(q.value(0).toString());
            files << q.value(1).toString();
        }
    }
    {
        QSqlQuery q(d->db);
        if (!q.exec(QStringLiteral("DELETE FROM pins WHERE state = 'history'"))) {
            const QString reason = queryError(q);
            d->db.rollback();
            setError(error, QStringLiteral("无法清空贴图历史：%1").arg(reason));
            return false;
        }
    }
    if (!d->db.commit()) {
        const QString reason = d->db.lastError().text();
        d->db.rollback();
        setError(error, QStringLiteral("无法提交清空历史：%1").arg(reason));
        return false;
    }

    int failed = 0;
    for (const QString &file : std::as_const(files)) {
        const QString path = imagePathForFileName(file);
        if (!path.isEmpty() && QFileInfo::exists(path) && !QFile::remove(path))
            ++failed;
    }
    if (failed > 0 && warning)
        *warning = QStringLiteral("历史记录已清空，但有 %1 个图片文件未能删除。").arg(failed);
    return true;
}

bool PinRepo::enforceHistoryLimit(QStringList *removedIds, QString *error, QString *warning)
{
    if (removedIds)
        removedIds->clear();
    if (error)
        error->clear();
    if (warning)
        warning->clear();
    if (!isOpen()) {
        setError(error, QStringLiteral("贴图数据库不可用。"));
        return false;
    }

    if (!d->db.transaction()) {
        setError(error, QStringLiteral("无法开始数据库事务：%1").arg(d->db.lastError().text()));
        return false;
    }
    QStringList files;
    QStringList ids;
    {
        QSqlQuery q(d->db);
        q.prepare(QStringLiteral("SELECT id, file_name FROM pins WHERE state = 'history' ORDER BY %1 LIMIT -1 OFFSET :limit")
                      .arg(kHistoryOrder));
        q.bindValue(QStringLiteral(":limit"), d->historyLimit);
        if (!q.exec()) {
            const QString reason = queryError(q);
            d->db.rollback();
            setError(error, QStringLiteral("无法读取贴图历史：%1").arg(reason));
            return false;
        }
        while (q.next()) {
            ids << q.value(0).toString();
            files << q.value(1).toString();
        }
    }
    {
        for (const QString &id : std::as_const(ids)) {
            QSqlQuery q(d->db);
            q.prepare(QStringLiteral("DELETE FROM pins WHERE id = :id AND state = 'history'"));
            q.bindValue(QStringLiteral(":id"), id);
            if (!q.exec()) {
                const QString reason = queryError(q);
                d->db.rollback();
                setError(error, QStringLiteral("无法淘汰最旧的历史贴图：%1").arg(reason));
                return false;
            }
        }
    }
    if (!d->db.commit()) {
        const QString reason = d->db.lastError().text();
        d->db.rollback();
        setError(error, QStringLiteral("无法提交历史淘汰：%1").arg(reason));
        return false;
    }
    if (removedIds)
        *removedIds = ids;

    int failed = 0;
    for (const QString &file : std::as_const(files)) {
        const QString path = imagePathForFileName(file);
        if (!path.isEmpty() && QFileInfo::exists(path) && !QFile::remove(path))
            ++failed;
    }
    if (failed > 0 && warning)
        *warning = QStringLiteral("已淘汰 %1 条旧历史，但有 %2 个图片文件未能删除。").arg(files.size()).arg(failed);
    return true;
}
