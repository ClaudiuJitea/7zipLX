#include "HashResultDialog.h"

#include "backend/MessageDialog.h"

#include <QApplication>
#include <QClipboard>
#include <QDialogButtonBox>
#include <QFileInfo>
#include <QHBoxLayout>
#include <QIcon>
#include <QLabel>
#include <QLineEdit>
#include <QPlainTextEdit>
#include <QPushButton>
#include <QRegularExpression>
#include <QStyle>
#include <QVBoxLayout>

HashResultDialog::HashResultDialog(const QString &title, const QStringList &lines, QWidget *parent)
    : QDialog(parent)
{
  setWindowTitle(title);
  setWindowIcon(QIcon());
  resize(860, 400);
  auto *layout = new QVBoxLayout(this);
  layout->setContentsMargins(24, 22, 24, 18);
  layout->setSpacing(12);

  auto *heading = new QLabel(title, this);
  heading->setObjectName(QStringLiteral("dialogHeading"));
  heading->setWordWrap(true);
  layout->addWidget(heading);

  m_text = new QPlainTextEdit(this);
  m_text->setObjectName(QStringLiteral("hashText"));
  m_text->setReadOnly(true);
  m_text->setLineWrapMode(QPlainTextEdit::WidgetWidth);
  m_text->setWordWrapMode(QTextOption::WrapAnywhere);
  m_text->setPlainText(lines.join(QLatin1Char('\n')));
  layout->addWidget(m_text, 1);

  auto *row = new QHBoxLayout();
  row->setSpacing(10);
  row->addWidget(new QLabel(HashResultDialog::tr("Compare with:"), this));
  m_expected = new QLineEdit(this);
  m_expected->setClearButtonEnabled(true);
  m_expected->setPlaceholderText(HashResultDialog::tr("Paste the hash from the download page"));
  row->addWidget(m_expected, 1);
  layout->addLayout(row);
  m_verdict = new QLabel(this);
  m_verdict->setObjectName(QStringLiteral("hashVerdict"));
  layout->addWidget(m_verdict);

  auto *buttons = new QDialogButtonBox(QDialogButtonBox::Close, this);
  auto *copy = buttons->addButton(HashResultDialog::tr("Copy All"), QDialogButtonBox::ActionRole);
  layout->addWidget(buttons);
  connect(buttons, &QDialogButtonBox::rejected, this, &QDialog::reject);
  connect(copy, &QPushButton::clicked, this, [this] {
    QApplication::clipboard()->setText(m_text->toPlainText());
  });
  connect(m_expected, &QLineEdit::textChanged, this, &HashResultDialog::compare);
  compare();

  // The hash to compare with has usually just been copied.
  static const QRegularExpression hash(QStringLiteral("^[0-9a-fA-F]{8,128}$"));
  const QString clip = QApplication::clipboard()->text().trimmed();
  if (hash.match(clip).hasMatch())
    m_expected->setText(clip);
}

QStringList HashResultDialog::commonMethods()
{
  return {QStringLiteral("CRC32"), QStringLiteral("MD5"), QStringLiteral("SHA1"),
          QStringLiteral("SHA256"), QStringLiteral("SHA512")};
}

void HashResultDialog::compare()
{
  // Accept "sha256:…", "SHA256 (file) = …" and "…  file" as pasted.
  static const QRegularExpression token(QStringLiteral("\\b[0-9a-fA-F]{8,128}\\b"));
  QString wanted;
  for (auto it = token.globalMatch(m_expected->text()); it.hasNext();)
  {
    const QString candidate = it.next().captured(0);
    if (candidate.size() > wanted.size())
      wanted = candidate;
  }
  QString state;
  if (wanted.isEmpty())
  {
    m_verdict->setText(m_expected->text().trimmed().isEmpty() ? QString()
                                                              : HashResultDialog::tr("That is not a hash value."));
  }
  else
  {
    bool match = false;
    for (auto it = token.globalMatch(m_text->toPlainText()); it.hasNext() && !match;)
      match = it.next().captured(0).compare(wanted, Qt::CaseInsensitive) == 0;
    m_verdict->setText(match ? HashResultDialog::tr("✓ The hash matches.")
                             : HashResultDialog::tr("✗ The hash does not match any value above."));
    state = match ? QStringLiteral("good") : QStringLiteral("bad");
  }
  m_verdict->setProperty("state", state);
  m_verdict->style()->unpolish(m_verdict);
  m_verdict->style()->polish(m_verdict);
}

void HashResultDialog::showVerification(QWidget *parent, const QString &listPath,
                                        const QVector<ChecksumEntry> &entries, const OperationResult &result)
{
  const QString title = HashResultDialog::tr("Verify Checksums");
  const QString name = QFileInfo(listPath).fileName();
  if (result.ok)
    MessageDialog::show(parent, title, HashResultDialog::tr("All files match"),
                        HashResultDialog::tr("%n file(s) in %1 were checked.", nullptr, int(entries.size())).arg(name),
                        MessageDialog::Kind::Information);
  else if (!result.canceled)
    MessageDialog::show(parent, title, HashResultDialog::tr("%1 failed the check").arg(name), result.error,
                        MessageDialog::Kind::Error);
}
