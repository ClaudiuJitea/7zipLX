#include "CommandLine.h"

#include "DesktopServices.h"
#include "OperationRunner.h"
#include "backend/ArchiveTypes.h"
#include "backend/ChecksumFile.h"
#include "backend/CompressOperation.h"
#include "backend/ExtractArchive.h"
#include "backend/HashOperation.h"
#include "backend/MessageDialog.h"
#include "backend/ProgressState.h"
#include "backend/PromptDispatcher.h"
#include "ui/dialogs/CompressDialog.h"
#include "ui/dialogs/ExtractDialog.h"
#include "ui/dialogs/HashResultDialog.h"

#include <QCoreApplication>
#include <QDialog>
#include <QDir>
#include <QElapsedTimer>
#include <QFileInfo>
#include <QSettings>

namespace {

// Longer jobs announce that they are done; the user has usually switched to
// something else by then.
constexpr qint64 kNotifyAfterMs = 4000;

QString tr(const char *text, int n = -1)
{
  return QCoreApplication::translate("CommandLine", text, nullptr, n);
}

int exitCode(const OperationResult &result)
{
  if (result.ok)
    return result.errors == 0 ? 0 : 1;
  return result.canceled ? 130 : 1;
}

void showFailure(const QString &title, const OperationResult &result)
{
  if (!result.ok && !result.canceled && !result.error.isEmpty())
    MessageDialog::show(nullptr, title, title, result.error, MessageDialog::Kind::Error);
}

void showWarnings(const QString &title, const OperationResult &result)
{
  if (result.ok && !result.messages.isEmpty())
    MessageDialog::show(nullptr, title, title, summarizeMessages(result.messages),
                        MessageDialog::Kind::Warning);
}

// Runs a job and announces a long one that succeeded.  done is only called
// for the notification text.
OperationResult runJob(PromptDispatcher *prompts, const QString &title,
                       const OperationRunner::OperationFn &fn,
                       const std::function<QString(const OperationResult &)> &done = {})
{
  QElapsedTimer timer;
  timer.start();
  OperationRunner runner(nullptr, prompts);
  const OperationResult result = runner.run(title, fn);
  if (done && result.ok && result.messages.isEmpty() && timer.elapsed() >= kNotifyAfterMs &&
      QSettings().value(QStringLiteral("integration/notifications"), true).toBool())
    DesktopServices::notify(title, done(result));
  return result;
}

// Returns the absolute paths, or an empty list after reporting what is missing.
QStringList existingInputs(const QStringList &paths, const QString &what)
{
  QStringList out;
  QStringList missing;
  for (const QString &path : paths)
  {
    const QFileInfo info(path);
    if (info.exists() || info.isSymLink())
      out << info.absoluteFilePath();
    else
      missing << path;
  }
  if (paths.isEmpty())
  {
    MessageDialog::show(nullptr, QStringLiteral("7zipLX"), tr("Nothing selected"),
                        what, MessageDialog::Kind::Error);
    return {};
  }
  if (!missing.isEmpty())
  {
    MessageDialog::show(nullptr, QStringLiteral("7zipLX"), tr("Missing input"),
                        tr("These items do not exist:") + QStringLiteral("\n") +
                            missing.join(QLatin1Char('\n')),
                        MessageDialog::Kind::Error);
    return {};
  }
  return out;
}

int runCompress(const QStringList &inputs, const CreateArchiveOptions &options, PromptDispatcher *prompts)
{
  const QString name = QFileInfo(options.archivePath).fileName();
  const OperationResult result = runJob(
      prompts, tr("Compressing to %1").arg(name),
      [inputs, options](ProgressState *state, PromptDispatcher *p) {
        return createArchive(inputs, options, state, p);
      },
      [name](const OperationResult &) { return tr("%1 is ready.").arg(name); });
  showFailure(tr("Compression failed"), result);
  showWarnings(tr("Some items were not added"), result);
  return exitCode(result);
}

int runCompressByName(const QStringList &inputs, const QString &archive, bool overwrite,
                      PromptDispatcher *prompts)
{
  const ArchiveKind kind = archiveKindForFileName(archive);
  if (!kind.isValid())
  {
    MessageDialog::show(nullptr, QStringLiteral("7zipLX"), tr("Unknown archive format"),
                        tr("7zipLX cannot create \"%1\". Use a name ending in .7z, .zip, .tar.gz, .tar.xz, "
                           ".tar.bz2, .tar or .wim.").arg(QFileInfo(archive).fileName()),
                        MessageDialog::Kind::Error);
    return 2;
  }
  if (QFileInfo::exists(archive) && !overwrite &&
      !prompts->confirm(tr("Update archive"),
                        tr("%1 already exists.\nAdd the selected item(s) to it?")
                            .arg(QFileInfo(archive).fileName())))
    return 130;
  CreateArchiveOptions options;
  options.archivePath = archive;
  options.replaceExisting = overwrite;
  options.storeSymlinks = shouldStoreSymlinks(inputs);
  applyArchiveKind(options, kind);
  return runCompress(inputs, options, prompts);
}

} // namespace

namespace CommandLine {

int extract(const QStringList &archivePaths, ExtractMode mode, const QString &directory,
            PromptDispatcher *prompts)
{
  const QStringList archives = existingInputs(archivePaths, tr("Select one or more archives to extract."));
  if (archives.isEmpty())
    return 2;

  ArchiveExtractOptions options;
  bool openFolder = false;
  switch (mode)
  {
    case ExtractMode::Directory:
      options.outputDir = QFileInfo(directory).absoluteFilePath();
      break;
    case ExtractMode::Here:
      options.besideArchive = true;
      break;
    case ExtractMode::Smart:
      options.besideArchive = true;
      options.smartFolder = true;
      break;
    case ExtractMode::ToFolder:
      options.besideArchive = true;
      options.namedFolder = true;
      break;
    case ExtractMode::Ask:
    {
      ExtractDialog dialog;
      dialog.setArchives(archives);
      if (dialog.exec() != QDialog::Accepted)
        return 130;
      options = dialog.options();
      openFolder = dialog.openFolderWhenDone();
      break;
    }
  }

  QStringList destinations;
  const QString title = archives.size() == 1
      ? tr("Extracting %1").arg(QFileInfo(archives.first()).fileName())
      : tr("Extracting %n archive(s)", int(archives.size()));
  const OperationResult result = runJob(
      prompts, title,
      [archives, options, &destinations](ProgressState *state, PromptDispatcher *p) {
        return extractArchiveFiles(archives, options, state, p, &destinations);
      },
      [&destinations](const OperationResult &done) {
        return tr("%1 file(s) extracted to %2").arg(done.files).arg(destinations.value(0));
      });
  showFailure(tr("Extraction failed"), result);
  showWarnings(tr("Extracted with warnings"), result);
  if (openFolder && result.ok && !destinations.isEmpty())
    DesktopServices::openFolder(destinations.first());
  return exitCode(result);
}

int test(const QStringList &archivePaths, PromptDispatcher *prompts)
{
  const QStringList archives = existingInputs(archivePaths, tr("Select one or more archives to test."));
  if (archives.isEmpty())
    return 2;
  const OperationResult result = runJob(
      prompts, tr("Testing"), [archives](ProgressState *state, PromptDispatcher *p) {
        return testArchiveFiles(archives, state, p);
      });
  if (result.ok)
  {
    QStringList names;
    for (const QString &archive : archives)
      names << QFileInfo(archive).fileName();
    MessageDialog::show(nullptr, tr("Test completed"), tr("No errors found"),
                        tr("%1\n\n%2 file(s) tested.").arg(names.join(QLatin1Char('\n'))).arg(result.files),
                        MessageDialog::Kind::Information);
  }
  showFailure(tr("Test failed"), result);
  return exitCode(result);
}

int compressQuick(const QStringList &paths, const QString &format, bool overwrite,
                  PromptDispatcher *prompts)
{
  const QStringList inputs = existingInputs(paths, tr("Select the files or folders to compress."));
  if (inputs.isEmpty())
    return 2;
  const ArchiveKind kind = archiveKindForExtension(format);
  // Inputs from a file manager share one folder; name the archive like the
  // in-app action would for that folder.
  const QString folder = QFileInfo(inputs.first()).absolutePath();
  const QuickArchiveTarget target =
      quickArchiveTarget(inputs, folder, kind.isValid() ? kind.extension : format.toLower());
  return runCompressByName(target.inputs, target.archivePath, overwrite, prompts);
}

int compressTo(const QStringList &paths, const QString &archive, bool overwrite,
               PromptDispatcher *prompts)
{
  const QStringList inputs = existingInputs(paths, tr("Select the files or folders to compress."));
  if (inputs.isEmpty())
    return 2;
  return runCompressByName(inputs, QFileInfo(archive).absoluteFilePath(), overwrite, prompts);
}

int compressAsk(const QStringList &paths, PromptDispatcher *prompts)
{
  const QStringList inputs = existingInputs(paths, tr("Select the files or folders to compress."));
  if (inputs.isEmpty())
    return 2;
  CompressDialog dialog(inputs, QFileInfo(inputs.first()).absolutePath());
  if (dialog.exec() != QDialog::Accepted)
    return 130;
  return runCompress(inputs, dialog.options(), prompts);
}

int hash(const QStringList &paths, PromptDispatcher *prompts)
{
  const QStringList inputs = existingInputs(paths, tr("Select the files or folders to hash."));
  if (inputs.isEmpty())
    return 2;
  HashOptions options;
  options.methods = HashResultDialog::commonMethods();
  const OperationResult result = runJob(
      prompts, tr("Hashing"), [inputs, options](ProgressState *state, PromptDispatcher *p) {
        return hashFiles(inputs, options, state, p).operation;
      });
  showFailure(tr("Hashing failed"), result);
  if (result.ok)
  {
    const QString what = inputs.size() == 1 ? QFileInfo(inputs.first()).fileName()
                                            : tr("%n item(s)", int(inputs.size()));
    HashResultDialog dialog(tr("Hashes of %1").arg(what), result.details + result.messages);
    dialog.exec();
  }
  return exitCode(result);
}

int createChecksums(const QStringList &paths, const QString &method, PromptDispatcher *prompts)
{
  const QStringList inputs = existingInputs(paths, tr("Select the files or folders to list."));
  if (inputs.isEmpty())
    return 2;
  const QString name = method.toUpper().remove(QLatin1Char('-'));
  if (!checksumMethods().contains(name))
  {
    MessageDialog::show(nullptr, QStringLiteral("7zipLX"), tr("Unknown checksum method"),
                        tr("Use one of: %1").arg(checksumMethods().join(QStringLiteral(", "))),
                        MessageDialog::Kind::Error);
    return 2;
  }
  const QString output = checksumFilePath(inputs, name);
  if (QFileInfo::exists(output) &&
      !prompts->confirm(tr("Replace checksum file"),
                        tr("%1 already exists.\nReplace it?").arg(QFileInfo(output).fileName())))
    return 130;
  const OperationResult result = runJob(
      prompts, tr("Creating checksums"),
      [inputs, name, output](ProgressState *state, PromptDispatcher *) {
        return createChecksumFile(inputs, name, output, state);
      },
      [output](const OperationResult &) { return tr("%1 is ready.").arg(QFileInfo(output).fileName()); });
  showFailure(tr("Checksum file not created"), result);
  showWarnings(tr("Some items were not listed"), result);
  return exitCode(result);
}

int verifyChecksums(const QStringList &paths, PromptDispatcher *prompts)
{
  const QStringList lists = existingInputs(paths, tr("Select one or more checksum files."));
  if (lists.isEmpty())
    return 2;
  int code = 0;
  for (const QString &list : lists)
  {
    QVector<ChecksumEntry> entries;
    const OperationResult result = runJob(
        prompts, tr("Verifying %1").arg(QFileInfo(list).fileName()),
        [list, &entries](ProgressState *state, PromptDispatcher *) {
          return verifyChecksumFile(list, &entries, state);
        });
    if (result.canceled)
      return 130;
    if (!result.ok)
      code = 1;
    HashResultDialog::showVerification(nullptr, list, entries, result);
  }
  return code;
}

} // namespace CommandLine
