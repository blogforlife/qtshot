#pragma once

#include "Types.h"

namespace qtshot {

// Owned by D. Overlay uses only createPin(); AppController uses the lifecycle methods.
class IPinService {
public:
    virtual ~IPinService() = default;
    virtual bool createPin(const PinCreateRequest &request, QString *error = nullptr) = 0;
    virtual bool createPinFromClipboard(const QPointF &globalCursorLogical,
                                        QString *error = nullptr) = 0;
    virtual bool restoreLastClosed(QString *error = nullptr) = 0;
    virtual bool canRestore() const = 0;
    virtual int activeCount() const = 0;
    virtual int historyCount() const = 0;
    virtual void clearHistory() = 0;
    virtual void prepareForShutdown() = 0;
    virtual void restoreAtStartup() = 0;
};

} // namespace qtshot
