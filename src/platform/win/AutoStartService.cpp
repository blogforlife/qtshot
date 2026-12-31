#include "platform/win/AutoStartService.h"

#include <QCoreApplication>
#include <QString>

#include <algorithm>
#include <string>
#include <utility>

#include <windows.h>

namespace qtshot {
namespace {

void setError(QString *error, const QString &message)
{
    if (error)
        *error = message;
}

QString systemMessage(LSTATUS status)
{
    wchar_t *buffer = nullptr;
    const DWORD length = ::FormatMessageW(
        FORMAT_MESSAGE_ALLOCATE_BUFFER | FORMAT_MESSAGE_FROM_SYSTEM | FORMAT_MESSAGE_IGNORE_INSERTS,
        nullptr, static_cast<DWORD>(status), 0, reinterpret_cast<LPWSTR>(&buffer), 0, nullptr);
    QString text;
    if (length > 0 && buffer)
        text = QString::fromWCharArray(buffer, static_cast<int>(length)).simplified();
    if (buffer)
        ::LocalFree(buffer);
    return text;
}

QString withSystemText(const QString &prefix, LSTATUS status)
{
    const QString system = systemMessage(status);
    if (!system.isEmpty())
        return QStringLiteral("%1（Win32 错误 %2：%3）").arg(prefix).arg(static_cast<qlonglong>(status)).arg(system);
    return QStringLiteral("%1（Win32 错误 %2）").arg(prefix).arg(static_cast<qlonglong>(status));
}

LPCWSTR widePtr(const QString &text)
{
    return reinterpret_cast<LPCWSTR>(text.utf16());
}

} // namespace

AutoStartService::AutoStartService()
    : AutoStartService(runKeyPath(), runValueName(), QString())
{
}

AutoStartService::AutoStartService(QString registrySubKey, QString valueName,
                                   QString executablePath)
    : m_subKey(registrySubKey.isEmpty() ? runKeyPath() : std::move(registrySubKey)),
      m_valueName(valueName.isEmpty() ? runValueName() : std::move(valueName)),
      m_executablePath(std::move(executablePath))
{
}

AutoStartService::~AutoStartService() = default;

QString AutoStartService::runKeyPath()
{
    return QStringLiteral("Software\\Microsoft\\Windows\\CurrentVersion\\Run");
}

QString AutoStartService::runValueName()
{
    return QStringLiteral("QtShot");
}

QString AutoStartService::commandForExecutable(const QString &executablePath)
{
    if (executablePath.isEmpty() || executablePath.contains(QLatin1Char('"')))
        return QString();
    return QLatin1Char('"') + executablePath + QLatin1Char('"');
}

bool AutoStartService::commandMatchesExecutable(const QString &command,
                                                const QString &executablePath)
{
    const QString expected = commandForExecutable(executablePath);
    if (expected.isEmpty() || command.isEmpty())
        return false;
    // Surrounding quotes must match exactly; the path inside is compared
    // case-insensitively (Windows file system semantics).
    return command.compare(expected, Qt::CaseInsensitive) == 0;
}

QString AutoStartService::resolvedExecutablePath() const
{
    if (!m_executablePath.isEmpty())
        return m_executablePath;
    if (!QCoreApplication::instance())
        return QString();
    return QCoreApplication::applicationFilePath();
}

bool AutoStartService::readValue(bool *exists, QString *value, QString *error) const
{
    if (exists)
        *exists = false;
    if (value)
        value->clear();
    if (!QCoreApplication::instance()) {
        setError(error, QStringLiteral("无法读取开机自启动设置：应用程序尚未初始化。"));
        return false;
    }
    if (m_subKey.isEmpty() || m_valueName.isEmpty()) {
        setError(error, QStringLiteral("无法读取开机自启动设置：注册表项或值名称为空。"));
        return false;
    }

    HKEY key = nullptr;
    const LSTATUS openStatus = ::RegOpenKeyExW(HKEY_CURRENT_USER, widePtr(m_subKey), 0,
                                               KEY_QUERY_VALUE, &key);
    if (openStatus == ERROR_FILE_NOT_FOUND)
        return true; // key (and therefore value) does not exist
    if (openStatus != ERROR_SUCCESS) {
        setError(error, withSystemText(QStringLiteral("无法读取开机自启动设置：打开注册表项失败"),
                                       openStatus));
        return false;
    }

    DWORD type = 0;
    DWORD size = 0;
    LSTATUS status = ::RegQueryValueExW(key, widePtr(m_valueName), nullptr, &type, nullptr, &size);
    if (status == ERROR_FILE_NOT_FOUND) {
        ::RegCloseKey(key);
        return true;
    }
    if (status != ERROR_SUCCESS) {
        ::RegCloseKey(key);
        setError(error, withSystemText(QStringLiteral("无法读取开机自启动设置：查询注册表值失败"),
                                       status));
        return false;
    }
    if (type != REG_SZ && type != REG_EXPAND_SZ) {
        ::RegCloseKey(key);
        setError(error, QStringLiteral("无法读取开机自启动设置：注册表值类型异常（不是字符串）。"));
        return false;
    }
    if (size > (1u << 20)) {
        ::RegCloseKey(key);
        setError(error, QStringLiteral("无法读取开机自启动设置：注册表值过大，可能已损坏。"));
        return false;
    }

    std::wstring buffer(size / sizeof(wchar_t) + 1, L'\0');
    DWORD readSize = size;
    status = ::RegQueryValueExW(key, widePtr(m_valueName), nullptr, &type,
                                reinterpret_cast<BYTE *>(buffer.data()), &readSize);
    ::RegCloseKey(key);
    if (status != ERROR_SUCCESS) {
        setError(error, withSystemText(QStringLiteral("无法读取开机自启动设置：读取注册表值失败"),
                                       status));
        return false;
    }
    if (type != REG_SZ && type != REG_EXPAND_SZ) {
        setError(error, QStringLiteral("无法读取开机自启动设置：注册表值类型异常（不是字符串）。"));
        return false;
    }

    const size_t chars = std::min<size_t>(readSize, size) / sizeof(wchar_t);
    QString text = QString::fromWCharArray(buffer.data(), static_cast<int>(chars));
    // REG_SZ is NUL-terminated; ignore anything after the first terminator.
    const qsizetype nul = text.indexOf(QChar(QChar::Null));
    if (nul >= 0)
        text.truncate(nul);

    if (exists)
        *exists = true;
    if (value)
        *value = text;
    return true;
}

bool AutoStartService::writeValue(const QString &command, QString *error) const
{
    if (!QCoreApplication::instance()) {
        setError(error, QStringLiteral("无法设置开机自启动：应用程序尚未初始化。"));
        return false;
    }
    if (m_subKey.isEmpty() || m_valueName.isEmpty()) {
        setError(error, QStringLiteral("无法设置开机自启动：注册表项或值名称为空。"));
        return false;
    }
    HKEY key = nullptr;
    const LSTATUS createStatus = ::RegCreateKeyExW(
        HKEY_CURRENT_USER, widePtr(m_subKey), 0, nullptr, 0, KEY_SET_VALUE | KEY_QUERY_VALUE,
        nullptr, &key, nullptr);
    if (createStatus != ERROR_SUCCESS) {
        setError(error, withSystemText(QStringLiteral("无法设置开机自启动：打开或创建注册表项失败"),
                                       createStatus));
        return false;
    }
    // REG_SZ including the terminating NUL.
    const QByteArray data(reinterpret_cast<const char *>(command.utf16()),
                          static_cast<int>((command.size() + 1) * qsizetype(sizeof(char16_t))));
    const LSTATUS setStatus = ::RegSetValueExW(
        key, widePtr(m_valueName), 0, REG_SZ, reinterpret_cast<const BYTE *>(data.constData()),
        static_cast<DWORD>(data.size()));
    ::RegCloseKey(key);
    if (setStatus != ERROR_SUCCESS) {
        setError(error, withSystemText(QStringLiteral("无法设置开机自启动：写入注册表失败"),
                                       setStatus));
        return false;
    }
    return true;
}

bool AutoStartService::deleteValue(QString *error) const
{
    if (!QCoreApplication::instance()) {
        setError(error, QStringLiteral("无法取消开机自启动：应用程序尚未初始化。"));
        return false;
    }
    if (m_subKey.isEmpty() || m_valueName.isEmpty()) {
        setError(error, QStringLiteral("无法取消开机自启动：注册表项或值名称为空。"));
        return false;
    }
    HKEY key = nullptr;
    const LSTATUS openStatus = ::RegOpenKeyExW(HKEY_CURRENT_USER, widePtr(m_subKey), 0,
                                               KEY_SET_VALUE, &key);
    if (openStatus == ERROR_FILE_NOT_FOUND)
        return true;
    if (openStatus != ERROR_SUCCESS) {
        setError(error, withSystemText(QStringLiteral("无法取消开机自启动：打开注册表项失败"),
                                       openStatus));
        return false;
    }
    const LSTATUS deleteStatus = ::RegDeleteValueW(key, widePtr(m_valueName));
    ::RegCloseKey(key);
    if (deleteStatus == ERROR_FILE_NOT_FOUND)
        return true;
    if (deleteStatus != ERROR_SUCCESS) {
        setError(error, withSystemText(QStringLiteral("无法取消开机自启动：删除注册表值失败"),
                                       deleteStatus));
        return false;
    }
    return true;
}

bool AutoStartService::setEnabled(bool enabled, QString *error)
{
    QString localError;
    QString *err = error ? error : &localError;
    err->clear();

    if (!QCoreApplication::instance()) {
        *err = enabled ? QStringLiteral("无法设置开机自启动：应用程序尚未初始化。")
                       : QStringLiteral("无法取消开机自启动：应用程序尚未初始化。");
        return false;
    }

    if (!enabled) {
        if (!deleteValue(err))
            return false;
        err->clear();
        return true;
    }

    const QString executablePath = resolvedExecutablePath();
    if (executablePath.isEmpty()) {
        *err = QStringLiteral("无法设置开机自启动：无法确定当前程序路径。");
        return false;
    }
    const QString command = commandForExecutable(executablePath);
    if (command.isEmpty()) {
        *err = QStringLiteral("无法设置开机自启动：程序路径无效（包含非法引号）。");
        return false;
    }
    if (!writeValue(command, err))
        return false;

    // Verify by reading back. Any mismatch/failure removes what we just wrote.
    bool exists = false;
    QString stored;
    QString readError;
    if (!readValue(&exists, &stored, &readError)) {
        QString ignored;
        deleteValue(&ignored);
        *err = QStringLiteral("设置开机自启动后校验失败：%1").arg(readError);
        return false;
    }
    if (!exists || stored != command) {
        QString ignored;
        deleteValue(&ignored);
        *err = QStringLiteral("设置开机自启动后校验失败：写入的注册表值与预期不一致，已撤销本次设置。");
        return false;
    }
    err->clear();
    return true;
}

bool AutoStartService::isEnabled(QString *error) const
{
    QString localError;
    QString *err = error ? error : &localError;
    err->clear();

    if (!QCoreApplication::instance()) {
        *err = QStringLiteral("无法读取开机自启动设置：应用程序尚未初始化。");
        return false;
    }
    bool exists = false;
    QString stored;
    QString readError;
    if (!readValue(&exists, &stored, &readError)) {
        *err = readError;
        return false;
    }
    if (!exists) {
        err->clear();
        return false;
    }
    const QString executablePath = resolvedExecutablePath();
    if (executablePath.isEmpty()) {
        *err = QStringLiteral("无法读取开机自启动设置：无法确定当前程序路径。");
        return false;
    }
    // A stale entry for a moved executable is simply "not enabled for this exe".
    err->clear();
    return commandMatchesExecutable(stored, executablePath);
}

} // namespace qtshot
