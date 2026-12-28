#include "ArchiveTypes.h"

#include <QDir>
#include <QFileInfo>
#include <QMimeDatabase>
#include <QRegularExpression>

const QStringList &archiveExtensions()
{
  static const QStringList exts = {
#define ARCHIVE_EXTENSION(name) QStringLiteral(name),
#include "ArchiveExtensions.inc"
#undef ARCHIVE_EXTENSION
  };
  return exts;
}

bool isArchiveFileName(const QString &fileName)
{
  const QString suffix = QFileInfo(fileName).suffix().toLower();
  return !suffix.isEmpty() && archiveExtensions().contains(suffix);
}

const QStringList &archiveMimeTypes()
{
  static const QStringList types = {
      QStringLiteral("application/x-7z-compressed"),
      QStringLiteral("application/zip"),
      QStringLiteral("application/x-zip-compressed"),
      QStringLiteral("application/vnd.rar"),
      QStringLiteral("application/x-rar"),
      QStringLiteral("application/x-rar-compressed"),
      QStringLiteral("application/x-tar"),
      QStringLiteral("application/x-compressed-tar"),
      QStringLiteral("application/x-bzip-compressed-tar"),
      QStringLiteral("application/x-bzip2-compressed-tar"),
      QStringLiteral("application/x-xz-compressed-tar"),
      QStringLiteral("application/x-zstd-compressed-tar"),
      QStringLiteral("application/x-lzma-compressed-tar"),
      QStringLiteral("application/x-tarz"),
      QStringLiteral("application/gzip"),
      QStringLiteral("application/x-gzip"),
      QStringLiteral("application/x-bzip"),
      QStringLiteral("application/x-bzip2"),
      QStringLiteral("application/bzip2"),
      QStringLiteral("application/x-xz"),
      QStringLiteral("application/zstd"),
      QStringLiteral("application/x-lzma"),
      QStringLiteral("application/x-compress"),
      QStringLiteral("application/vnd.ms-cab-compressed"),
      QStringLiteral("application/x-cab"),
      QStringLiteral("application/x-cd-image"),
      QStringLiteral("application/x-iso9660-image"),
      QStringLiteral("application/vnd.efi.iso"),
      QStringLiteral("application/x-arj"),
      QStringLiteral("application/x-lha"),
      QStringLiteral("application/x-lzh-compressed"),
      QStringLiteral("application/x-cpio"),
      QStringLiteral("application/x-cpio-compressed"),
      QStringLiteral("application/x-rpm"),
      QStringLiteral("application/vnd.debian.binary-package"),
      QStringLiteral("application/x-deb"),
      QStringLiteral("application/x-archive"),
      QStringLiteral("application/x-java-archive"),
      QStringLiteral("application/java-archive"),
      QStringLiteral("application/vnd.android.package-archive"),
      QStringLiteral("application/x-xpinstall"),
      QStringLiteral("application/x-ms-wim"),
      QStringLiteral("application/x-wim"),
      QStringLiteral("application/x-xar"),
      QStringLiteral("application/x-apple-diskimage"),
      QStringLiteral("application/vnd.squashfs"),
  };
  return types;
}

bool isArchiveFile(const QString &path)
{
  const QFileInfo info(path);
  if (!info.isFile())
    return false;
  if (isArchiveFileName(info.fileName()))
    return true;
  // No telling extension: look at the contents.
  static const QMimeDatabase mimes;
  return archiveMimeTypes().contains(mimes.mimeTypeForFile(info).name());
}

QString archiveFolderName(const QString &archivePath)
{
  QString name = QFileInfo(archivePath).fileName();
  // Split volumes first: "x.7z.001", "x.zip.001", "x.part1.rar".
  static const QRegularExpression volume(QStringLiteral("(\\.part\\d+)?\\.(\\d{3}|r\\d\\d|z\\d\\d)$"),
                                         QRegularExpression::CaseInsensitiveOption);
  static const QRegularExpression partRar(QStringLiteral("\\.part\\d+(?=\\.rar$)"),
                                          QRegularExpression::CaseInsensitiveOption);
  name.remove(partRar);
  name.remove(volume);
  // Then every trailing archive extension: "x.tar.gz" -> "x".
  for (int pass = 0; pass < 4; ++pass)
  {
    const int dot = name.lastIndexOf(QLatin1Char('.'));
    if (dot <= 0)
      break;
    const QString ext = name.mid(dot + 1).toLower();
    if (!archiveExtensions().contains(ext))
      break;
    name.truncate(dot);
  }
  if (name.isEmpty() || name == QLatin1String("."))
    name = QStringLiteral("extracted");
  return name;
}

QStringList archiveVolumes(const QString &archivePath)
{
  const QFileInfo info(archivePath);
  const QString name = info.fileName();
  static const auto options = QRegularExpression::CaseInsensitiveOption;
  static const QRegularExpression numbered(QStringLiteral("^(.+)\\.\\d{3}$"), options);
  static const QRegularExpression partRar(QStringLiteral("^(.+)\\.part\\d+\\.rar$"), options);
  static const QRegularExpression oldStyle(QStringLiteral("^(.+)\\.(rar|zip)$"), options);

  QString pattern;
  QRegularExpressionMatch match = numbered.match(name);
  if (match.hasMatch())
    pattern = QRegularExpression::escape(match.captured(1)) + QStringLiteral("\\.\\d{3}");
  else if ((match = partRar.match(name)).hasMatch())
    pattern = QRegularExpression::escape(match.captured(1)) + QStringLiteral("\\.part\\d+\\.rar");
  else if ((match = oldStyle.match(name)).hasMatch())
    pattern = QRegularExpression::escape(match.captured(1)) + QStringLiteral("\\.(%1|%2\\d\\d)")
                  .arg(match.captured(2), match.captured(2).left(1));
  QStringList out;
  if (!pattern.isEmpty())
  {
    const QRegularExpression sibling(QStringLiteral("^(?:") + pattern + QStringLiteral(")$"), options);
    const QDir dir(info.absolutePath());
    for (const QString &candidate : dir.entryList(QDir::Files | QDir::Hidden))
      if (sibling.match(candidate).hasMatch())
        out << dir.absoluteFilePath(candidate);
  }
  if (!out.contains(info.absoluteFilePath()))
    out.prepend(info.absoluteFilePath());
  return out;
}
