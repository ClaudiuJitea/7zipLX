#pragma once

#include <QLineEdit>

// Turns what a user types into an absolute path: "~/x", "x" relative to
// baseDir, "file:///x" and surrounding quotes are understood.  Returns an
// empty string for empty input.
QString resolveUserPath(const QString &text, const QString &baseDir);

// Line edit for a file or folder path, with completion while typing.
class PathLineEdit : public QLineEdit
{
  Q_OBJECT
public:
  explicit PathLineEdit(QWidget *parent = nullptr, bool foldersOnly = true);

  // Relative input is resolved against this folder (default: home).
  void setBaseDir(const QString &dir) { m_baseDir = dir; }
  QString path() const { return resolveUserPath(text(), m_baseDir); }

protected:
  void focusInEvent(QFocusEvent *event) override;

private:
  void setUpCompleter();

  QString m_baseDir;
  bool m_foldersOnly = true;
};
