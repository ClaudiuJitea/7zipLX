#include "ExtractDialog.h"
#include "DialogLayout.h"
#include "backend/ArchiveTypes.h"
#include "ui/widgets/PathLineEdit.h"

#include <QCheckBox>
#include <QComboBox>
#include <QDialogButtonBox>
#include <QDir>
#include <QFileDialog>
#include <QFileInfo>
#include <QFormLayout>
#include <QHBoxLayout>
#include <QIcon>
#include <QLabel>
#include <QPushButton>
#include <QSettings>
#include <QVBoxLayout>

ExtractDialog::ExtractDialog(QWidget *parent) : QDialog(parent)
{
  setWindowTitle(ExtractDialog::tr("Extract"));
  setWindowIcon(QIcon());
  setMinimumWidth(600);

  auto *layout = new QVBoxLayout(this);
  layout->setContentsMargins(24, 22, 24, 18);
  layout->setSpacing(12);
  auto *heading = new QLabel(ExtractDialog::tr("Extract Archive"), this);
  heading->setObjectName(QStringLiteral("dialogHeading"));
  layout->addWidget(heading);
  m_info = new QLabel(this);
  m_info->setObjectName(QStringLiteral("dialogInfo"));
  m_info->setWordWrap(true);
  m_info->hide();
  layout->addWidget(m_info);

  auto *form = new QFormLayout();
  configureDialogForm(form);
  auto *dirRow = new QHBoxLayout();
  dirRow->setContentsMargins(0, 0, 0, 0);
  dirRow->setSpacing(8);
  m_dir = new PathLineEdit(this);
  m_dir->setText(QDir::homePath());
  auto *browseButton = new QPushButton(ExtractDialog::tr("Browse..."), this);
  browseButton->setAutoDefault(false);
  dirRow->addWidget(m_dir, 1);
  dirRow->addWidget(browseButton);
  form->addRow(ExtractDialog::tr("Extract to:"), dirRow);
  m_ownFolders = new QCheckBox(ExtractDialog::tr("Extract each archive into its own folder"), this);
  m_ownFolders->hide();
  form->addRow(QString(), m_ownFolders);

  m_overwrite = new QComboBox(this);
  m_overwrite->addItem(ExtractDialog::tr("Ask before overwriting"), 0);
  m_overwrite->addItem(ExtractDialog::tr("Overwrite without asking"), 1);
  m_overwrite->addItem(ExtractDialog::tr("Skip files that exist"), 2);
  m_overwrite->addItem(ExtractDialog::tr("Rename the extracted file"), 3);
  m_overwrite->addItem(ExtractDialog::tr("Rename the existing file"), 4);
  form->addRow(ExtractDialog::tr("Existing files:"), m_overwrite);

  m_pathMode = new QComboBox(this);
  m_pathMode->addItem(ExtractDialog::tr("Keep all folders"), 0);
  m_pathMode->addItem(ExtractDialog::tr("Keep folders below the current one"), 1);
  m_pathMode->addItem(ExtractDialog::tr("No folders, all files together"), 2);
  m_pathMode->addItem(ExtractDialog::tr("Absolute paths from the archive"), 3);
  form->addRow(ExtractDialog::tr("Folders:"), m_pathMode);

  m_password = new QLineEdit(this);
  m_password->setEchoMode(QLineEdit::Password);
  m_password->setPlaceholderText(ExtractDialog::tr("Only for encrypted archives; asked when needed"));
  form->addRow(ExtractDialog::tr("Password:"), m_password);
  m_showPassword = new QCheckBox(ExtractDialog::tr("Show password"), this);
  form->addRow(QString(), m_showPassword);

  m_openFolder = new QCheckBox(ExtractDialog::tr("Open the folder in the file manager"), this);
  form->addRow(ExtractDialog::tr("When finished:"), m_openFolder);
  m_trash = new QCheckBox(ExtractDialog::tr("Move the archive to the trash if there were no errors"), this);
  m_trash->hide();
  form->addRow(QString(), m_trash);
  layout->addLayout(form);
  alignDialogFormLabels(form);

  m_problem = new QLabel(this);
  m_problem->setObjectName(QStringLiteral("dialogProblem"));
  m_problem->setWordWrap(true);
  m_problem->hide();
  layout->addWidget(m_problem);
  layout->addStretch();

  auto *buttons = new QDialogButtonBox(QDialogButtonBox::Ok | QDialogButtonBox::Cancel, this);
  buttons->button(QDialogButtonBox::Ok)->setText(ExtractDialog::tr("Extract"));
  layout->addWidget(buttons);
  connect(buttons, &QDialogButtonBox::accepted, this, &ExtractDialog::accept);
  connect(buttons, &QDialogButtonBox::rejected, this, &QDialog::reject);
  connect(browseButton, &QPushButton::clicked, this, &ExtractDialog::browse);
  connect(m_showPassword, &QCheckBox::toggled, this, &ExtractDialog::updatePasswordState);

  const QSettings settings;
  m_overwrite->setCurrentIndex(qMax(0, m_overwrite->findData(settings.value(QStringLiteral("extract/overwrite"), 0).toInt())));
  m_openFolder->setChecked(settings.value(QStringLiteral("extract/openFolder"), false).toBool());
  m_ownFolders->setChecked(settings.value(QStringLiteral("extract/ownFolders"), true).toBool());
}

void ExtractDialog::setArchives(const QStringList &archives)
{
  if (archives.isEmpty())
    return;
  const QFileInfo first(archives.first());
  const bool several = archives.size() > 1;
  setSelection(several ? ExtractDialog::tr("%n archive(s)", nullptr, int(archives.size()))
                       : first.absoluteFilePath());
  setDefaultOutputDir(several ? first.absolutePath()
                              : first.absolutePath() + QLatin1Char('/') + archiveFolderName(archives.first()));
  m_ownFolders->setVisible(several);
  if (several)
    m_trash->setText(ExtractDialog::tr("Move each archive to the trash if it had no errors"));
  m_trash->show();
}

void ExtractDialog::setSelection(const QString &text)
{
  setWindowTitle(text.isEmpty() ? ExtractDialog::tr("Extract")
                                : ExtractDialog::tr("Extract - %1").arg(QFileInfo(text).fileName()));
  m_info->setText(text);
  m_info->setVisible(!text.isEmpty());
}

void ExtractDialog::setDefaultOutputDir(const QString &dir)
{
  if (dir.isEmpty())
    return;
  m_dir->setText(dir);
  m_dir->setBaseDir(QFileInfo(dir).absolutePath());
}

void ExtractDialog::browse()
{
  // The suggested folder usually does not exist yet; start at its parent.
  QString start = m_dir->path();
  while (!start.isEmpty() && !QFileInfo(start).isDir() && start != QDir::rootPath())
    start = QFileInfo(start).absolutePath();
  const QString dir = QFileDialog::getExistingDirectory(this, ExtractDialog::tr("Select output folder"), start);
  if (!dir.isEmpty())
    m_dir->setText(dir);
}

void ExtractDialog::accept()
{
  const QFileInfo target(m_dir->path());
  if (m_dir->path().isEmpty() || (target.exists() && !target.isDir()))
  {
    m_problem->setText(m_dir->path().isEmpty()
                           ? ExtractDialog::tr("Enter the folder to extract to.")
                           : ExtractDialog::tr("%1 is a file, not a folder.").arg(target.absoluteFilePath()));
    m_problem->show();
    m_dir->setFocus();
    return;
  }
  QSettings settings;
  settings.setValue(QStringLiteral("extract/overwrite"), m_overwrite->currentData().toInt());
  settings.setValue(QStringLiteral("extract/openFolder"), m_openFolder->isChecked());
  if (!m_ownFolders->isHidden())
    settings.setValue(QStringLiteral("extract/ownFolders"), m_ownFolders->isChecked());
  QDialog::accept();
}

void ExtractDialog::updatePasswordState()
{
  m_password->setEchoMode(m_showPassword->isChecked() ? QLineEdit::Normal : QLineEdit::Password);
}

bool ExtractDialog::openFolderWhenDone() const { return m_openFolder->isChecked(); }

ArchiveExtractOptions ExtractDialog::options() const
{
  ArchiveExtractOptions o;
  o.outputDir = m_dir->path();
  o.pathMode = m_pathMode->currentData().toInt();
  o.overwriteMode = m_overwrite->currentData().toInt();
  o.password = m_password->text();
  o.namedFolder = !m_ownFolders->isHidden() && m_ownFolders->isChecked();
  o.trashArchive = !m_trash->isHidden() && m_trash->isChecked();
  return o;
}
