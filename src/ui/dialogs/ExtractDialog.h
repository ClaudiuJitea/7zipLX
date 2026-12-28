#pragma once

#include <QDialog>
#include <QStringList>

#include "backend/ExtractArchive.h"

class PathLineEdit;
class QComboBox;
class QCheckBox;
class QLabel;
class QLineEdit;

class ExtractDialog : public QDialog
{
  Q_OBJECT
public:
  explicit ExtractDialog(QWidget *parent = nullptr);

  // Archive files on disk: one goes into a folder named after it, several can
  // each get their own folder.
  void setArchives(const QStringList &archives);
  // Items of the archive that is open; text describes them.
  void setSelection(const QString &text);
  void setDefaultOutputDir(const QString &dir);

  ArchiveExtractOptions options() const;
  bool openFolderWhenDone() const;

public slots:
  void accept() override;

private slots:
  void browse();
  void updatePasswordState();

private:
  QLabel *m_info = nullptr;
  QLabel *m_problem = nullptr;
  PathLineEdit *m_dir = nullptr;
  QCheckBox *m_ownFolders = nullptr;
  QComboBox *m_pathMode = nullptr;
  QComboBox *m_overwrite = nullptr;
  QLineEdit *m_password = nullptr;
  QCheckBox *m_showPassword = nullptr;
  QCheckBox *m_openFolder = nullptr;
  QCheckBox *m_trash = nullptr;
};
