#include "SettingsStore.h"

#include <QColor>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QJsonDocument>
#include <QJsonObject>
#include <QJsonParseError>
#include <QJsonValue>
#include <QSaveFile>

#include "contracts/AppPaths.h"

namespace {

constexpr int kLineWidths[] = {2, 4, 6};
constexpr int kFontSizes[] = {16, 22, 28};
constexpr int kNumberDiameters[] = {24, 28, 32};
constexpr int kMosaicBlock = 16;
constexpr int kBlurRadius = 16;

template <typename T, size_t N>
bool oneOf(const T &value, const T (&values)[N])
{
    for (const T &v : values) {
        if (v == value)
            return true;
    }
    return false;
}

QString defaultSettingsPath()
{
    return qtshot::AppPaths::configDir() + QStringLiteral("/settings.json");
}

QString resolveQuickSaveDir(const QString &value)
{
    const QString trimmed = value.trimmed();
    const QString preferred = qtshot::AppPaths::defaultQuickSaveDir();
    if (trimmed.isEmpty())
        return preferred;
    // Older runs persisted the literal Desktop/QtShot default. On a machine
    // where that folder is not writable, migrate that default (but not a
    // deliberately chosen custom folder) to the writable fallback.
    const QString legacy = qtshot::AppPaths::legacyDefaultQuickSaveDir();
    if (QDir::cleanPath(trimmed).compare(QDir::cleanPath(legacy), Qt::CaseInsensitive) == 0
        && QDir::cleanPath(preferred).compare(QDir::cleanPath(legacy), Qt::CaseInsensitive) != 0) {
        return preferred;
    }
    return trimmed;
}

QJsonObject styleToJson(const qtshot::StyleDefaults &style)
{
    QJsonObject o;
    o.insert(QStringLiteral("color"), style.color.name(QColor::HexRgb));
    o.insert(QStringLiteral("solidColor"), style.solidColor.name(QColor::HexRgb));
    o.insert(QStringLiteral("lineWidth"), style.lineWidth);
    o.insert(QStringLiteral("fontSize"), style.fontSize);
    o.insert(QStringLiteral("numberDiameter"), style.numberDiameter);
    o.insert(QStringLiteral("mosaicBlock"), style.mosaicBlock);
    o.insert(QStringLiteral("blurRadius"), style.blurRadius);
    return o;
}

bool styleIsValid(const qtshot::StyleDefaults &style)
{
    return style.color.isValid() && style.solidColor.isValid()
           && oneOf(style.lineWidth, kLineWidths)
           && oneOf(style.fontSize, kFontSizes)
           && oneOf(style.numberDiameter, kNumberDiameters)
           && style.mosaicBlock == kMosaicBlock
           && style.blurRadius == kBlurRadius;
}

QJsonObject settingsToJson(const qtshot::AppSettings &s)
{
    QJsonObject o;
    o.insert(QStringLiteral("schemaVersion"), SettingsStore::kSchemaVersion);
    o.insert(QStringLiteral("hotkeyScreenshot"), s.hotkeyScreenshot.toString(QKeySequence::PortableText));
    o.insert(QStringLiteral("hotkeyPinClipboard"), s.hotkeyPinClipboard.toString(QKeySequence::PortableText));
    o.insert(QStringLiteral("hotkeyRestorePin"), s.hotkeyRestorePin.toString(QKeySequence::PortableText));
    o.insert(QStringLiteral("autoStart"), s.autoStart);
    o.insert(QStringLiteral("onboarded"), s.onboarded);
    o.insert(QStringLiteral("magnifier"), s.magnifier);
    o.insert(QStringLiteral("restoreOnStartup"), s.restoreOnStartup);
    o.insert(QStringLiteral("rememberSaveDir"), s.rememberSaveDir);
    o.insert(QStringLiteral("historyLimit"), s.historyLimit);
    o.insert(QStringLiteral("quickSaveDir"), s.quickSaveDir);
    o.insert(QStringLiteral("lastSaveDir"), s.lastSaveDir);
    o.insert(QStringLiteral("quickSaveFormat"),
             s.quickSaveFormat == qtshot::ImageFormat::Jpeg ? QStringLiteral("jpeg") : QStringLiteral("png"));
    o.insert(QStringLiteral("style"), styleToJson(s.style));
    return o;
}

bool readBool(const QJsonObject &o, const QString &key, bool fallback, bool *ok, bool *present = nullptr)
{
    const QJsonValue v = o.value(key);
    if (v.isUndefined()) {
        if (present)
            *present = false;
        return fallback;
    }
    if (present)
        *present = true;
    if (!v.isBool()) {
        *ok = false;
        return fallback;
    }
    return v.toBool();
}

QKeySequence readHotkey(const QJsonObject &o, const QString &key, const QKeySequence &fallback, bool *ok)
{
    const QJsonValue v = o.value(key);
    if (v.isUndefined())
        return fallback;
    if (!v.isString()) {
        *ok = false;
        return fallback;
    }
    const QKeySequence seq = QKeySequence::fromString(v.toString(), QKeySequence::PortableText);
    if (seq.isEmpty()) {
        *ok = false;
        return fallback;
    }
    return seq;
}

// Reads one field; on a type mismatch the fallback (default) is used and *ok is
// cleared so the caller can note the record was not clean. Unknown keys are ignored.
qtshot::AppSettings settingsFromJson(const QJsonObject &o)
{
    qtshot::AppSettings s; // defaults
    bool ok = true;

    s.hotkeyScreenshot = readHotkey(o, QStringLiteral("hotkeyScreenshot"), s.hotkeyScreenshot, &ok);
    s.hotkeyPinClipboard = readHotkey(o, QStringLiteral("hotkeyPinClipboard"), s.hotkeyPinClipboard, &ok);
    s.hotkeyRestorePin = readHotkey(o, QStringLiteral("hotkeyRestorePin"), s.hotkeyRestorePin, &ok);
    s.autoStart = readBool(o, QStringLiteral("autoStart"), s.autoStart, &ok);
    s.onboarded = readBool(o, QStringLiteral("onboarded"), s.onboarded, &ok);
    s.magnifier = readBool(o, QStringLiteral("magnifier"), s.magnifier, &ok);
    s.restoreOnStartup = readBool(o, QStringLiteral("restoreOnStartup"), s.restoreOnStartup, &ok);
    s.rememberSaveDir = readBool(o, QStringLiteral("rememberSaveDir"), s.rememberSaveDir, &ok);

    const QJsonValue limit = o.value(QStringLiteral("historyLimit"));
    if (!limit.isUndefined()) {
        if (limit.isDouble()) {
            const double d = limit.toDouble();
            s.historyLimit = qBound(qtshot::kMinHistoryLimit, int(d), qtshot::kMaxHistoryLimit);
        } else {
            ok = false;
        }
    }

    const QJsonValue quickDir = o.value(QStringLiteral("quickSaveDir"));
    if (!quickDir.isUndefined()) {
        if (quickDir.isString())
            s.quickSaveDir = quickDir.toString().trimmed();
        else
            ok = false;
    }
    const QJsonValue lastDir = o.value(QStringLiteral("lastSaveDir"));
    if (!lastDir.isUndefined()) {
        if (lastDir.isString())
            s.lastSaveDir = lastDir.toString().trimmed();
        else
            ok = false;
    }

    const QJsonValue format = o.value(QStringLiteral("quickSaveFormat"));
    if (!format.isUndefined()) {
        if (format.isString()) {
            const QString f = format.toString().trimmed().toLower();
            if (f == QLatin1String("png"))
                s.quickSaveFormat = qtshot::ImageFormat::Png;
            else if (f == QLatin1String("jpeg") || f == QLatin1String("jpg"))
                s.quickSaveFormat = qtshot::ImageFormat::Jpeg;
            else
                ok = false;
        } else {
            ok = false;
        }
    }

    const QJsonValue styleVal = o.value(QStringLiteral("style"));
    if (!styleVal.isUndefined()) {
        if (styleVal.isObject()) {
            const QJsonObject so = styleVal.toObject();
            qtshot::StyleDefaults st = s.style;
            const QJsonValue color = so.value(QStringLiteral("color"));
            if (color.isString()) {
                const QColor c(color.toString());
                if (c.isValid())
                    st.color = c;
                else
                    ok = false;
            } else if (!color.isUndefined()) {
                ok = false;
            }
            const QJsonValue solid = so.value(QStringLiteral("solidColor"));
            if (solid.isString()) {
                const QColor c(solid.toString());
                if (c.isValid())
                    st.solidColor = c;
                else
                    ok = false;
            } else if (!solid.isUndefined()) {
                ok = false;
            }
            const auto readInt = [&](const QString &key, int fallback, int *out, bool (*accept)(int)) {
                const QJsonValue v = so.value(key);
                if (v.isUndefined()) {
                    *out = fallback;
                    return;
                }
                if (!v.isDouble()) {
                    ok = false;
                    *out = fallback;
                    return;
                }
                const int i = int(v.toDouble());
                if (accept(i))
                    *out = i;
                else {
                    ok = false;
                    *out = fallback;
                }
            };
            readInt(QStringLiteral("lineWidth"), st.lineWidth, &st.lineWidth,
                    [](int v) { return oneOf(v, kLineWidths); });
            readInt(QStringLiteral("fontSize"), st.fontSize, &st.fontSize,
                    [](int v) { return oneOf(v, kFontSizes); });
            readInt(QStringLiteral("numberDiameter"), st.numberDiameter, &st.numberDiameter,
                    [](int v) { return oneOf(v, kNumberDiameters); });
            readInt(QStringLiteral("mosaicBlock"), st.mosaicBlock, &st.mosaicBlock,
                    [](int v) { return v == kMosaicBlock; });
            readInt(QStringLiteral("blurRadius"), st.blurRadius, &st.blurRadius,
                    [](int v) { return v == kBlurRadius; });
            s.style = st;
        } else {
            ok = false;
        }
    }

    s.quickSaveDir = resolveQuickSaveDir(s.quickSaveDir);
    s.historyLimit = qBound(qtshot::kMinHistoryLimit, s.historyLimit, qtshot::kMaxHistoryLimit);
    if (!ok) {
        // Type-mismatched fields fell back to defaults above; the result is still
        // a fully valid settings object and is never written back implicitly.
    }
    return s;
}

void backupCorruptFile(const QString &path)
{
    const QString backupPath = path + QStringLiteral(".bak");
    QFile::remove(backupPath);
    if (QFile::copy(path, backupPath)) {
        // Keep the original bytes as the backup copy. The original is replaced on
        // the next successful save, so a failed backup never loses data.
        return;
    }
    // If copy is impossible (e.g. permission), try rename; leave original intact
    // if both fail.
    QFile::rename(path, backupPath);
}

} // namespace

struct SettingsStore::Private {
    qtshot::AppSettings settings;
    QString lastLoadIssue;

    void load(SettingsStore *q)
    {
        settings = qtshot::AppSettings{};
        settings.quickSaveDir = resolveQuickSaveDir(settings.quickSaveDir);
        lastLoadIssue.clear();

        const QString path = defaultSettingsPath();
        QString dirPath = qtshot::AppPaths::configDir();
        if (!dirPath.isEmpty())
            QDir().mkpath(dirPath);

        QFile file(path);
        if (!file.exists()) {
            if (QFileInfo::exists(path)) {
                // Exists but unreadable? Treat like missing only when not a file.
            }
            return;
        }
        if (!file.open(QIODevice::ReadOnly)) {
            lastLoadIssue = QStringLiteral("无法读取设置文件（%1），本次使用默认设置；原文件未被修改。")
                                .arg(file.errorString());
            qWarning("SettingsStore: cannot open %s: %s", qUtf8Printable(path), qUtf8Printable(file.errorString()));
            return;
        }
        const QByteArray bytes = file.readAll();
        file.close();

        QJsonParseError parseError{};
        const QJsonDocument doc = QJsonDocument::fromJson(bytes, &parseError);
        if (parseError.error != QJsonParseError::NoError || !doc.isObject()) {
            backupCorruptFile(path);
            lastLoadIssue = QStringLiteral("设置文件损坏，已备份为 settings.json.bak 并恢复默认设置。");
            qWarning("SettingsStore: corrupt settings.json (%s); backed up and using defaults",
                     qUtf8Printable(parseError.errorString()));
            return;
        }

        const QJsonObject root = doc.object();
        const QJsonValue schema = root.value(QStringLiteral("schemaVersion"));
        if (!schema.isDouble() || int(schema.toDouble()) != kSchemaVersion) {
            backupCorruptFile(path);
            lastLoadIssue = QStringLiteral("设置文件版本不受支持，已备份为 settings.json.bak 并恢复默认设置。");
            qWarning("SettingsStore: unsupported settings schemaVersion; backed up and using defaults");
            return;
        }

        settings = settingsFromJson(root);
        Q_UNUSED(q);
    }
};

SettingsStore::SettingsStore(QObject *parent)
    : QObject(parent)
    , d(new Private)
{
    d->load(this);
}

SettingsStore::~SettingsStore()
{
    delete d;
    d = nullptr;
}

qtshot::AppSettings SettingsStore::settings() const
{
    qtshot::AppSettings copy = d->settings;
    copy.quickSaveDir = resolveQuickSaveDir(copy.quickSaveDir);
    copy.historyLimit = qBound(qtshot::kMinHistoryLimit, copy.historyLimit, qtshot::kMaxHistoryLimit);
    return copy;
}

bool SettingsStore::updateSettings(const qtshot::AppSettings &next, QString *error)
{
    const auto fail = [error](const QString &message) {
        if (error)
            *error = message;
        return false;
    };
    if (error)
        error->clear();

    // ---- validate / sanitize into a candidate, never touching d->settings ----
    qtshot::AppSettings candidate = next;
    const struct {
        const QKeySequence *seq;
        const char *label;
    } hotkeys[] = {
        {&candidate.hotkeyScreenshot, "截图快捷键"},
        {&candidate.hotkeyPinClipboard, "贴图快捷键"},
        {&candidate.hotkeyRestorePin, "恢复上次贴图快捷键"},
    };
    for (const auto &h : hotkeys) {
        if (h.seq->isEmpty() || h.seq->count() < 1) {
            return fail(QStringLiteral("%1不能为空，请输入有效的按键组合。").arg(QString::fromUtf8(h.label)));
        }
    }

    candidate.historyLimit = qBound(qtshot::kMinHistoryLimit, candidate.historyLimit, qtshot::kMaxHistoryLimit);
    candidate.quickSaveDir = resolveQuickSaveDir(candidate.quickSaveDir);
    candidate.lastSaveDir = candidate.lastSaveDir.trimmed();

    if (candidate.quickSaveFormat != qtshot::ImageFormat::Png
        && candidate.quickSaveFormat != qtshot::ImageFormat::Jpeg) {
        return fail(QStringLiteral("快速保存格式无效，仅支持 PNG 或 JPEG。"));
    }
    if (!styleIsValid(candidate.style)) {
        return fail(QStringLiteral("标注样式默认值无效，设置未保存。"));
    }
    if (!candidate.style.color.isValid() || !candidate.style.solidColor.isValid()) {
        return fail(QStringLiteral("标注颜色无效，设置未保存。"));
    }

    // ---- atomic write first; memory changes only after the file is committed ----
    const QString dirPath = qtshot::AppPaths::configDir();
    if (!QDir().mkpath(dirPath))
        return fail(QStringLiteral("无法创建设置目录：%1").arg(QDir::toNativeSeparators(dirPath)));

    const QString path = defaultSettingsPath();
    QSaveFile file(path);
    if (!file.open(QIODevice::WriteOnly)) {
        return fail(QStringLiteral("无法写入设置文件：%1").arg(file.errorString()));
    }
    const QByteArray payload = QJsonDocument(settingsToJson(candidate)).toJson(QJsonDocument::Indented);
    if (file.write(payload) != payload.size()) {
        file.cancelWriting();
        return fail(QStringLiteral("写入设置文件失败：%1").arg(file.errorString()));
    }
    if (!file.commit()) {
        return fail(QStringLiteral("保存设置文件失败：%1").arg(file.errorString()));
    }

    d->settings = candidate;
    d->settings.quickSaveDir = resolveQuickSaveDir(d->settings.quickSaveDir);
    d->lastLoadIssue.clear();
    emit settingsChanged();
    return true;
}

bool SettingsStore::resetSettings(QString *error)
{
    return updateSettings(qtshot::AppSettings{}, error);
}

bool SettingsStore::save(const qtshot::AppSettings &next, QString *error)
{
    return updateSettings(next, error);
}

void SettingsStore::requestClearHistory()
{
    emit historyClearRequested();
}

QString SettingsStore::settingsFilePath() const
{
    return defaultSettingsPath();
}

QString SettingsStore::lastLoadIssue() const
{
    return d->lastLoadIssue;
}
