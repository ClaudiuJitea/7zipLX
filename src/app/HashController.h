#pragma once

#include <QObject>
#include <QString>
#include <QStringList>

class FilePanel;
class OperationRunner;
class PromptDispatcher;
class QWidget;

// Hash actions for local files and archive items.  Archive items are hashed by
// streaming the decoded data through the 7-Zip hashers; no temporary files are
// written.
class HashController : public QObject
{
  Q_OBJECT
public:
  HashController(QWidget *parent, OperationRunner *runner, PromptDispatcher *prompts);

  void promptAndHash(FilePanel *panel);
  // method: a hash name, or empty for all common ones at once.
  void hashSelection(FilePanel *panel, const QString &method);

  // Checksum lists that sha256sum and friends understand.  Return the path of
  // the list that was written, or an empty string.
  QString createChecksumFile(FilePanel *panel);
  void verifyChecksumFile(const QString &path);

private:
  void showResult(const QString &title, const QStringList &lines);

  QWidget *m_parent = nullptr;
  OperationRunner *m_runner = nullptr;
  PromptDispatcher *m_prompts = nullptr;
};
