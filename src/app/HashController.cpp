#include "HashController.h"

#include "OperationRunner.h"
#include "backend/ChecksumFile.h"
#include "backend/HashOperation.h"
#include "backend/InputDialog.h"
#include "backend/PromptDispatcher.h"
#include "backend/ProgressState.h"
#include "models/ArchiveFolderModel.h"
#include "models/LocalFsModel.h"
#include "ui/dialogs/HashResultDialog.h"
#include "ui/widgets/FilePanel.h"

#include <QFileInfo>

HashController::HashController(QWidget *parent, OperationRunner *runner, PromptDispatcher *prompts)
    : QObject(parent), m_parent(parent), m_runner(runner), m_prompts(prompts)
{
}

void HashController::promptAndHash(FilePanel *panel)
{
  if (!panel)
    return;
  const QString common = HashController::tr("All common hashes");
  const QStringList methods = {
      common, QStringLiteral("CRC32"), QStringLiteral("SHA1"), QStringLiteral("SHA256"),
      QStringLiteral("SHA512"), QStringLiteral("MD5"), QStringLiteral("SHA3-256"),
      QStringLiteral("BLAKE2sp"), QStringLiteral("XXH64"), QStringLiteral("CRC64")};
  QString method;
  if (!InputDialog::getItem(m_parent, HashController::tr("Hash"), HashController::tr("Hash"), HashController::tr("Hash method:"), methods, 0,
                            &method) ||
      method.isEmpty())
    return;
  hashSelection(panel, method == common ? QString() : method);
}

void HashController::hashSelection(FilePanel *panel, const QString &method)
{
  if (!panel)
    return;

  HashOptions options;
  options.methods = method.isEmpty() ? HashResultDialog::commonMethods() : QStringList{method};
  const auto titleFor = [&method](const QString &name, int count) {
    const QString what = count == 1 ? name : HashController::tr("%n item(s)", nullptr, count);
    return method.isEmpty() ? HashController::tr("Hashes of %1").arg(what)
                            : HashController::tr("%1 hash of %2").arg(method, what);
  };

  if (!panel->isArchive())
  {
    QStringList files = panel->selectedLocalPaths();
    if (files.isEmpty())
    {
      const int row = panel->currentRow();
      if (row >= 0 && panel->localModel())
        files << panel->localModel()->filePath(row);
      else
        files << panel->localPath();
    }
    const OperationResult hashed = m_runner->run(
        HashController::tr("Hashing"), [files, options](ProgressState *state, PromptDispatcher *prompts) {
          const HashResult one = hashFiles(files, options, state, prompts);
          OperationResult result = one.operation;
          result.details = one.lines + result.messages;
          return result;
        });
    if (!hashed.ok)
    {
      if (!hashed.canceled && !hashed.error.isEmpty())
        m_prompts->showError(HashController::tr("Hashing failed"), hashed.error);
      return;
    }
    showResult(titleFor(QFileInfo(files.first()).fileName(), int(files.size())), hashed.details);
    return;
  }

  ArchiveSession *session =
      panel->archiveModel() ? panel->archiveModel()->session() : nullptr;
  if (!session)
    return;
  QVector<int> rows = panel->selectedArchiveRows();
  if (rows.isEmpty())
  {
    const int row = panel->currentArchiveItem();
    if (row >= 0)
      rows << row;
  }

  QStringList lines;
  const OperationResult result = m_runner->run(
      HashController::tr("Hashing archive items"),
      [session, rows, options, &lines](ProgressState *state, PromptDispatcher *prompts) {
        return session->hashItems(rows, options.methods, &lines, state, prompts);
      });
  if (!result.ok)
  {
    if (!result.canceled && !result.error.isEmpty())
      m_prompts->showError(HashController::tr("Hashing failed"), result.error);
    return;
  }
  const QString first = rows.isEmpty() ? QString() : panel->archiveModel()->entry(rows.first()).name;
  showResult(titleFor(first, int(rows.size())), lines.isEmpty() ? result.details : lines);
}

QString HashController::createChecksumFile(FilePanel *panel)
{
  if (!panel || panel->isArchive())
    return {};
  const QStringList inputs = panel->selectedLocalPaths();
  if (inputs.isEmpty())
  {
    m_prompts->showInfo(HashController::tr("Create Checksum File"),
                        HashController::tr("Select the files or folders to list."));
    return {};
  }
  QString method;
  if (!InputDialog::getItem(m_parent, HashController::tr("Create Checksum File"),
                            HashController::tr("Create Checksum File"), HashController::tr("Method:"),
                            checksumMethods(), 0, &method))
    return {};
  const QString output = checksumFilePath(inputs, method);
  if (QFileInfo::exists(output) &&
      !m_prompts->confirm(HashController::tr("Replace checksum file"),
                          HashController::tr("%1 already exists.\nReplace it?").arg(QFileInfo(output).fileName())))
    return {};
  const OperationResult result = m_runner->run(
      HashController::tr("Creating checksums"), [=](ProgressState *state, PromptDispatcher *) {
        return ::createChecksumFile(inputs, method, output, state);
      });
  if (!result.ok)
  {
    if (!result.canceled)
      m_prompts->showError(HashController::tr("Checksum file not created"), result.error);
    return {};
  }
  return output;
}

void HashController::verifyChecksumFile(const QString &path)
{
  QVector<ChecksumEntry> entries;
  const OperationResult result = m_runner->run(
      HashController::tr("Verifying %1").arg(QFileInfo(path).fileName()),
      [path, &entries](ProgressState *state, PromptDispatcher *) {
        return ::verifyChecksumFile(path, &entries, state);
      });
  HashResultDialog::showVerification(m_parent, path, entries, result);
}

void HashController::showResult(const QString &title, const QStringList &lines)
{
  HashResultDialog dialog(title,
                          lines.isEmpty() ? QStringList{HashController::tr("Hashing completed.")} : lines,
                          m_parent);
  dialog.exec();
}
