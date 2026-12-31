#pragma once

#include "contracts/Platform.h"

namespace qtshot {

// Auto-start via HKCU\Software\Microsoft\Windows\CurrentVersion\Run.
//
// setEnabled(true) writes  "<current exe path>"  (quoted, no arguments) under
// the value name "QtShot", then reads the registry value back and verifies it
// byte-for-byte. On any failure the error is readable Chinese and a value that
// fails verification is removed again.
// setEnabled(false) deletes the value (missing value/key counts as success).
// isEnabled() returns true only when the value exists and equals the quoted
// path of the current executable (case-insensitive comparison); a stale path
// from a moved installation reports false without an error.
// Without a QCoreApplication instance the methods fail gracefully with a
// Chinese error instead of crashing or touching the registry.
class AutoStartService final : public IAutoStartService {
public:
    AutoStartService();
    // Test seam: use another registry subkey / value name / executable path
    // (e.g. HKCU\Software\QtShot\PlatformTests\Run). An empty executablePath
    // resolves the application path at call time, like the default ctor.
    AutoStartService(QString registrySubKey, QString valueName, QString executablePath);
    ~AutoStartService() override;

    bool setEnabled(bool enabled, QString *error) override;
    bool isEnabled(QString *error = nullptr) const override;

    static QString runKeyPath();
    static QString runValueName();
    // "\"path\"" or an empty string when the path is empty or contains a quote.
    static QString commandForExecutable(const QString &executablePath);
    // True when `command` is the quoted form of `executablePath` (case-insensitive
    // path comparison, exact surrounding quotes).
    static bool commandMatchesExecutable(const QString &command, const QString &executablePath);

private:
    QString resolvedExecutablePath() const;
    bool readValue(bool *exists, QString *value, QString *error) const;
    bool writeValue(const QString &command, QString *error) const;
    bool deleteValue(QString *error) const;

    QString m_subKey;
    QString m_valueName;
    QString m_executablePath;
};

} // namespace qtshot
