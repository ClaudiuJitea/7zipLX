#include "PathLineEdit.h"

#include <QCompleter>
#include <QDir>
#include <QFileInfo>
#include <QFileSystemModel>
#include <QUrl>

QString resolveUserPath(const QString &text, const QString &baseDir)
{
  QString path = text.trimmed();
  if (path.size() >= 2 && (path.startsWith(QLatin1Char('"')) || path.startsWith(QLatin1Char('\''))) &&
      path.endsWith(path.at(0)))
    path = path.mid(1, path.size() - 2);
  if (path.isEmpty())
    return QString();
  if (path.startsWith(QLatin1String("file://")))
    path = QUrl(path).toLocalFile();
  if (path == QLatin1String("~"))
    path = QDir::homePath();
  else if (path.startsWith(QLatin1String("~/")))
    path = QDir::homePath() + path.mid(1);
  if (QDir::isRelativePath(path))
    path = QDir(baseDir.isEmpty() ? QDir::homePath() : baseDir).absoluteFilePath(path);
  return QDir::cleanPath(path);
}

PathLineEdit::PathLineEdit(QWidget *parent, bool foldersOnly)
    : QLineEdit(parent), m_foldersOnly(foldersOnly)
{
}

void PathLineEdit::focusInEvent(QFocusEvent *event)
{
  // The model reads folders in the background; only pay for it when used.
  if (!completer())
    setUpCompleter();
  QLineEdit::focusInEvent(event);
}

void PathLineEdit::setUpCompleter()
{
  auto *completer = new QCompleter(this);
  auto *model = new QFileSystemModel(completer);
  model->setOption(QFileSystemModel::DontWatchForChanges);
  model->setFilter(QDir::AllDirs | QDir::NoDotAndDotDot | (m_foldersOnly ? QDir::Filters() : QDir::Files));
  model->setRootPath(QString());
  completer->setModel(model);
  completer->setCompletionMode(QCompleter::PopupCompletion);
  completer->setMaxVisibleItems(10);
  setCompleter(completer);
}
