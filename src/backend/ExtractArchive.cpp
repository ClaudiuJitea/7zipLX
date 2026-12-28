#include "ExtractArchive.h"

#include "ArchiveTypes.h"
#include "ProgressState.h"
#include "PromptDispatcher.h"

#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QObject>
#include <QTemporaryDir>
#include <functional>

QString uniqueFolderPath(const QString &parent, const QString &name)
{
  const QString base = QDir(parent).filePath(name);
  QString candidate = base;
  for (int i = 2; QFileInfo::exists(candidate) || QFileInfo(candidate).isSymLink(); ++i)
    candidate = QStringLiteral("%1 (%2)").arg(base).arg(i);
  return candidate;
}

namespace {

OperationResult extractOpenArchive(ArchiveSession &session, const QString &archivePath,
                                   const ArchiveExtractOptions &options, ProgressState *progress,
                                   PromptDispatcher *prompts, QString *extractedTo)
{
  ExtractOptions actual = options;
  if (options.smartFolder && session.itemCount() != 1)
    actual.outputDir = uniqueFolderPath(options.outputDir, archiveFolderName(archivePath));
  if (actual.password.isEmpty())
    actual.password = session.password();
  if (extractedTo)
    *extractedTo = actual.outputDir;
  return session.extract({}, actual, progress, prompts);
}

} // namespace

OperationResult extractCompressedTar(ArchiveSession &session, const ArchiveExtractOptions &options,
                                     ProgressState *progress, PromptDispatcher *prompts,
                                     QString *extractedTo)
{
  OperationResult result;
  if (!QDir().mkpath(options.outputDir))
  {
    result.error = QObject::tr("Cannot create the folder %1").arg(options.outputDir);
    return result;
  }
  // Unpack next to the destination: /tmp is often a small RAM disk.
  QTemporaryDir work(QDir(options.outputDir).filePath(QStringLiteral(".7zlx-XXXXXX")));
  if (!work.isValid())
  {
    result.error = QObject::tr("Cannot write to %1: %2").arg(options.outputDir, work.errorString());
    return result;
  }
  ExtractOptions outer;
  outer.outputDir = work.path();
  outer.pathMode = 2;
  outer.overwriteMode = 1;
  outer.password = options.password.isEmpty() ? session.password() : options.password;
  result = session.extract({}, outer, progress, prompts);
  if (!result.ok)
    return result;
  const QFileInfoList inner = QDir(work.path()).entryInfoList(QDir::Files | QDir::Hidden);
  if (inner.size() != 1)
  {
    result.ok = false;
    result.error = QObject::tr("The archive does not contain a tar file.");
    return result;
  }

  ArchiveSession tar;
  QString error;
  if (!tar.open(inner.first().absoluteFilePath(), QString(), progress, prompts, &error))
  {
    result.ok = false;
    result.error = error;
    return result;
  }
  return extractOpenArchive(tar, session.archivePath(), options, progress, prompts, extractedTo);
}

OperationResult extractArchiveFile(const QString &archivePath, const ArchiveExtractOptions &requested,
                                   ProgressState *progress, PromptDispatcher *prompts,
                                   QString *extractedTo)
{
  ArchiveExtractOptions options = requested;
  if (options.besideArchive)
    options.outputDir = QFileInfo(archivePath).absolutePath();
  if (options.namedFolder)
    options.outputDir = QDir(options.outputDir).filePath(archiveFolderName(archivePath));
  ArchiveSession session;
  QString error;
  if (!session.open(archivePath, QString(), progress, prompts, &error, options.password))
  {
    OperationResult result;
    result.canceled = progress && progress->isCanceled();
    result.error = error;
    return result;
  }
  if (options.unpackTar && session.isCompressedTar())
    return extractCompressedTar(session, options, progress, prompts, extractedTo);
  return extractOpenArchive(session, archivePath, options, progress, prompts, extractedTo);
}

OperationResult testArchiveFile(const QString &archivePath, ProgressState *progress,
                                PromptDispatcher *prompts)
{
  ArchiveSession session;
  QString error;
  if (!session.open(archivePath, QString(), progress, prompts, &error))
  {
    OperationResult result;
    result.canceled = progress && progress->isCanceled();
    result.error = error;
    return result;
  }
  ExtractOptions options;
  options.testMode = true;
  options.password = session.password();
  return session.extract({}, options, progress, prompts);
}

namespace {

OperationResult forEachArchive(const QStringList &archives, ProgressState *progress,
                               const std::function<OperationResult(const QString &)> &job)
{
  OperationResult total;
  total.ok = true;
  QStringList errors;
  for (const QString &archive : archives)
  {
    if (progress && progress->isCanceled())
    {
      total.canceled = true;
      break;
    }
    if (progress && archives.size() > 1)
      progress->setStatus(QFileInfo(archive).fileName());
    const OperationResult one = job(archive);
    total.files += one.files;
    total.folders += one.folders;
    total.unpackedSize += one.unpackedSize;
    total.packedSize += one.packedSize;
    total.errors += one.errors;
    total.messages += one.messages;
    total.wrongPassword = total.wrongPassword || one.wrongPassword;
    if (one.canceled)
    {
      total.canceled = true;
      break;
    }
    if (!one.ok)
    {
      total.ok = false;
      errors << QFileInfo(archive).fileName() + QStringLiteral(": ") + one.error;
    }
  }
  if (total.canceled)
    total.ok = false;
  total.error = errors.join(QStringLiteral("\n\n"));
  return total;
}

} // namespace

OperationResult extractArchiveFiles(const QStringList &archives,
                                    const ArchiveExtractOptions &options, ProgressState *progress,
                                    PromptDispatcher *prompts, QStringList *destinations)
{
  return forEachArchive(archives, progress, [&](const QString &archive) {
    QString where;
    OperationResult result = extractArchiveFile(archive, options, progress, prompts, &where);
    if (destinations && !where.isEmpty() && !destinations->contains(where))
      destinations->append(where);
    if (options.trashArchive && result.ok && result.errors == 0)
    {
      for (const QString &volume : archiveVolumes(archive))
        if (!QFile::moveToTrash(volume))
          result.messages << QObject::tr("Could not move %1 to the trash").arg(QFileInfo(volume).fileName());
    }
    return result;
  });
}

OperationResult testArchiveFiles(const QStringList &archives, ProgressState *progress,
                                 PromptDispatcher *prompts)
{
  return forEachArchive(archives, progress, [&](const QString &archive) {
    return testArchiveFile(archive, progress, prompts);
  });
}
