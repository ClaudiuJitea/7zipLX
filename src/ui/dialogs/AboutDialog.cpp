#include "AboutDialog.h"

#include <QApplication>
#include <QDialogButtonBox>
#include <QIcon>
#include <QLabel>
#include <QVBoxLayout>

AboutDialog::AboutDialog(QWidget *parent) : QDialog(parent)
{
  setWindowTitle(AboutDialog::tr("About 7zipLX"));
  setWindowIcon(QIcon());
  setMinimumWidth(520);
  auto *layout = new QVBoxLayout(this);
  layout->setContentsMargins(26, 22, 26, 20);
  layout->setSpacing(12);

  auto *title = new QLabel(QStringLiteral("7zipLX"), this);
  title->setObjectName(QStringLiteral("dialogHeading"));
  layout->addWidget(title);

  auto *sub = new QLabel(AboutDialog::tr("A native Linux GUI for the 7-Zip archive engine."), this);
  sub->setWordWrap(true);
  layout->addWidget(sub);

  auto *version = new QLabel(AboutDialog::tr("Version %1 · Qt %2 · 7-Zip 26.06").arg(QStringLiteral(SEVENZIPLX_VERSION), QString::fromLatin1(qVersion())), this);
  version->setObjectName(QStringLiteral("dialogSubheading"));
  layout->addWidget(version);

  auto *body = new QLabel(this);
  body->setTextFormat(Qt::RichText);
  body->setWordWrap(true);
  body->setOpenExternalLinks(true);
  body->setText(AboutDialog::tr(
      "<p>Create, open, extract, test and edit archives with the 7-Zip engine, "
      "from its own window or from the right-click menu of your file manager.</p>"
      "<p><a href='https://github.com/ClaudiuJitea/7zipLX'>Project page and source code</a> · "
      "<a href='https://github.com/ClaudiuJitea/7zipLX/issues'>Report a problem</a> · "
      "<a href='https://www.7-zip.org'>7-Zip</a></p>"
      "<p>7-Zip Copyright (C) 1999–2026 Igor Pavlov. 7-Zip is licensed under the "
      "GNU LGPL. RAR code has additional restrictions.</p>"));
  layout->addWidget(body);

  auto *buttons = new QDialogButtonBox(QDialogButtonBox::Close, this);
  layout->addWidget(buttons);
  connect(buttons, &QDialogButtonBox::rejected, this, &QDialog::reject);
}
