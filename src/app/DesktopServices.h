#pragma once

#include <QString>
#include <QStringList>

// Small services of the running desktop, over D-Bus.  Everything here is best
// effort: without a session bus (or in a build without Qt D-Bus) the calls
// return false and do nothing.
namespace DesktopServices {

// Opens the file manager with the items selected.  Falls back to opening the
// folder that contains them.
bool showInFileManager(const QStringList &paths);

// Opens a folder in the file manager.
bool openFolder(const QString &path);

// Desktop notification, for jobs that run without a window of their own.
bool notify(const QString &title, const QString &text, bool error = false);

// Progress bar on the dock or taskbar icon (Ubuntu Dock, Dash to Dock, KDE).
// A negative value removes it.
void setLauncherProgress(double value);

} // namespace DesktopServices
