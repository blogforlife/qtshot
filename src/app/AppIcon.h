#pragma once

#include <QIcon>

namespace qtshot {

// Self-drawn application/tray icon. Deliberately generated in code so the build never
// depends on assets from another product.
QIcon makeAppIcon();

} // namespace qtshot
