#pragma once

#include <QDialog>
#include <QStringList>
#include <QVector>

#include "backend/ChecksumFile.h"

class QLabel;
class QLineEdit;
class QPlainTextEdit;

class HashResultDialog : public QDialog
{
  Q_OBJECT
public:
  explicit HashResultDialog(const QString &title, const QStringList &lines, QWidget *parent = nullptr);

  // The hashes people are usually given: CRC32, MD5, SHA1, SHA256, SHA512.
  static QStringList commonMethods();

  // Result of checking a checksum list.
  static void showVerification(QWidget *parent, const QString &listPath,
                               const QVector<ChecksumEntry> &entries, const OperationResult &result);

private slots:
  void compare();

private:
  QPlainTextEdit *m_text = nullptr;
  QLineEdit *m_expected = nullptr;
  QLabel *m_verdict = nullptr;
};
