#include "DesktopServices.h"

#include <QCoreApplication>
#include <QDesktopServices>
#include <QFileInfo>
#include <QUrl>

#ifdef SEVENZIPLX_HAVE_DBUS
#include <QDBusConnection>
#include <QDBusMessage>
#include <QVariantMap>
#endif

namespace DesktopServices {

namespace {

// Offscreen and minimal platforms are used by tests and screenshots; those
// must not talk to the desktop of whoever runs them.
bool desktopAvailable()
{
  const QString platform = qEnvironmentVariable("QT_QPA_PLATFORM");
  return !platform.startsWith(QLatin1String("offscreen")) && !platform.startsWith(QLatin1String("minimal"));
}

} // namespace

bool showInFileManager(const QStringList &paths)
{
  if (paths.isEmpty() || !desktopAvailable())
    return false;
#ifdef SEVENZIPLX_HAVE_DBUS
  QStringList uris;
  for (const QString &path : paths)
    uris << QString::fromLatin1(QUrl::fromLocalFile(QFileInfo(path).absoluteFilePath()).toEncoded());
  QDBusMessage call = QDBusMessage::createMethodCall(
      QStringLiteral("org.freedesktop.FileManager1"), QStringLiteral("/org/freedesktop/FileManager1"),
      QStringLiteral("org.freedesktop.FileManager1"), QStringLiteral("ShowItems"));
  call << uris << QString();
  const QDBusMessage reply = QDBusConnection::sessionBus().call(call, QDBus::Block, 3000);
  if (reply.type() == QDBusMessage::ReplyMessage)
    return true;
#endif
  return openFolder(QFileInfo(paths.first()).absolutePath());
}

bool openFolder(const QString &path)
{
  return desktopAvailable() && QDesktopServices::openUrl(QUrl::fromLocalFile(path));
}

bool notify(const QString &title, const QString &text, bool error)
{
#ifdef SEVENZIPLX_HAVE_DBUS
  if (!desktopAvailable())
    return false;
  QDBusMessage call = QDBusMessage::createMethodCall(
      QStringLiteral("org.freedesktop.Notifications"), QStringLiteral("/org/freedesktop/Notifications"),
      QStringLiteral("org.freedesktop.Notifications"), QStringLiteral("Notify"));
  QVariantMap hints;
  hints.insert(QStringLiteral("desktop-entry"), QStringLiteral("7ziplx"));
  // The body may be parsed as markup, and file names can contain "<" or "&".
  call << QStringLiteral("7zipLX") << quint32(0)
       << (error ? QStringLiteral("dialog-error") : QStringLiteral("7ziplx"))
       << title << text.toHtmlEscaped() << QStringList() << hints << -1;
  // Block briefly: one-shot jobs exit right after this call.
  return QDBusConnection::sessionBus().call(call, QDBus::Block, 2000).type() == QDBusMessage::ReplyMessage;
#else
  Q_UNUSED(title)
  Q_UNUSED(text)
  Q_UNUSED(error)
  return false;
#endif
}

void setLauncherProgress(double value)
{
#ifdef SEVENZIPLX_HAVE_DBUS
  if (!desktopAvailable())
    return;
  QDBusMessage signal = QDBusMessage::createSignal(
      QStringLiteral("/org/sevenziplx/Launcher"),
      QStringLiteral("com.canonical.Unity.LauncherEntry"), QStringLiteral("Update"));
  QVariantMap properties;
  properties.insert(QStringLiteral("progress"), qBound(0.0, value, 1.0));
  properties.insert(QStringLiteral("progress-visible"), value >= 0.0);
  signal << QStringLiteral("application://7ziplx.desktop") << properties;
  QDBusConnection::sessionBus().send(signal);
#else
  Q_UNUSED(value)
#endif
}

} // namespace DesktopServices
