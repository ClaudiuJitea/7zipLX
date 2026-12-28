#pragma once

#include <QDialog>
#include <QStringList>

#include "backend/CompressOperation.h"

class PathLineEdit;
class QCheckBox;
class QComboBox;
class QFormLayout;
class QLabel;
class QLineEdit;
class QSpinBox;
class QToolButton;
class QWidget;

class CompressDialog : public QDialog
{
  Q_OBJECT
public:
  explicit CompressDialog(const QStringList &files, const QString &defaultDir = QString(), QWidget *parent = nullptr);
  CreateArchiveOptions options() const;

public slots:
  void accept() override;

private slots:
  void browse();
  void formatChanged();
  void updateTarget();

private:
  ArchiveKind kind() const;
  // Why the dialog cannot be accepted, or an empty string.
  QString problem(QWidget **culprit) const;
  void fillMethods();

  QStringList m_files;
  PathLineEdit *m_archivePath = nullptr;
  QComboBox *m_format = nullptr;
  QComboBox *m_level = nullptr;
  QLabel *m_existingLabel = nullptr;
  QComboBox *m_existing = nullptr;
  QLineEdit *m_password = nullptr;
  QLineEdit *m_repeat = nullptr;
  QCheckBox *m_showPassword = nullptr;
  QCheckBox *m_encryptHeaders = nullptr;
  QComboBox *m_zipEncryption = nullptr;
  QLabel *m_passwordNote = nullptr;
  QToolButton *m_more = nullptr;
  QWidget *m_advanced = nullptr;
  QFormLayout *m_form = nullptr;
  QComboBox *m_method = nullptr;
  QComboBox *m_dictionary = nullptr;
  QComboBox *m_solid = nullptr;
  QSpinBox *m_threads = nullptr;
  QComboBox *m_volume = nullptr;
  QCheckBox *m_symlinks = nullptr;
  QCheckBox *m_trash = nullptr;
  QLabel *m_problem = nullptr;
  QString m_lastExtension;
};

// "64m", "1.5 GB", "700 MiB", "1000000" -> bytes (k/m/g are binary, as in
// 7-Zip); 0 with ok = false when the text is not a size.
quint64 parseByteSize(const QString &text, bool *ok);
