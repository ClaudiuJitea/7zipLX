#include "FileTypeIcons.h"

#include <QFileIconProvider>
#include <QFileInfo>
#include <QHash>
#include <QMimeDatabase>

QIcon FileTypeIcons::forName(const QString &fileName)
{
  static QHash<QString, QIcon> cache;
  static QString cachedTheme;
  if (cachedTheme != QIcon::themeName())
  {
    cache.clear();
    cachedTheme = QIcon::themeName();
  }
  const QString name = QFileInfo(fileName).fileName();
  const QString suffix = QFileInfo(name).suffix().toLower();
  // Names without an extension can have a type of their own: Makefile, README.
  const QString key = suffix.isEmpty() ? name : QLatin1Char('.') + suffix;
  if (const auto it = cache.constFind(key); it != cache.constEnd())
    return it.value();
  if (cache.size() > 2000)
    cache.clear();

  static const QMimeDatabase mimes;
  static const QFileIconProvider provider;
  const QMimeType mime = mimes.mimeTypeForFile(name, QMimeDatabase::MatchExtension);
  QIcon icon = QIcon::fromTheme(mime.iconName());
  if (icon.isNull())
    icon = QIcon::fromTheme(mime.genericIconName());
  if (icon.isNull())
    icon = QIcon::fromTheme(QStringLiteral("text-x-generic"), provider.icon(QFileIconProvider::File));
  cache.insert(key, icon);
  return icon;
}
