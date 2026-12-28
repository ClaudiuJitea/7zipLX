#include "CompressDialog.h"
#include "DialogLayout.h"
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
#include <QLineEdit>
#include <QPushButton>
#include <QRegularExpression>
#include <QSettings>
#include <QSpinBox>
#include <QStyle>
#include <QThread>
#include <QToolButton>
#include <QVBoxLayout>

quint64 parseByteSize(const QString &text, bool *ok)
{
  static const QRegularExpression pattern(QStringLiteral("^\\s*(\\d+(?:[.,]\\d+)?)\\s*([bkmgt]?)(?:i?b)?\\b.*$"),
                                          QRegularExpression::CaseInsensitiveOption);
  const auto match = pattern.match(text);
  if (ok)
    *ok = match.hasMatch();
  if (!match.hasMatch())
    return 0;
  const double number = match.captured(1).replace(QLatin1Char(','), QLatin1Char('.')).toDouble();
  const QString unit = match.captured(2).toLower();
  const int shift = unit == QLatin1String("k") ? 10 : unit == QLatin1String("m") ? 20
                  : unit == QLatin1String("g") ? 30 : unit == QLatin1String("t") ? 40 : 0;
  return quint64(number * double(quint64(1) << shift));
}

namespace {

QString formatLabel(const ArchiveKind &kind)
{
  const QString &ext = kind.extension;
  if (ext == QLatin1String("7z"))
    return CompressDialog::tr("7z – smallest files");
  if (ext == QLatin1String("zip"))
    return CompressDialog::tr("zip – opens everywhere");
  if (ext == QLatin1String("tar.gz"))
    return CompressDialog::tr("tar.gz – Linux standard, fast");
  if (ext == QLatin1String("tar.xz"))
    return CompressDialog::tr("tar.xz – Linux standard, small");
  if (ext == QLatin1String("tar"))
    return CompressDialog::tr("tar – no compression");
  if (kind.singleFile)
    return CompressDialog::tr("%1 – this one file").arg(ext);
  return ext;
}

} // namespace

CompressDialog::CompressDialog(const QStringList &files, const QString &defaultDir, QWidget *parent)
    : QDialog(parent), m_files(files)
{
  setWindowTitle(CompressDialog::tr("Add to Archive"));
  setWindowIcon(QIcon());
  setMinimumWidth(620);

  auto *layout = new QVBoxLayout(this);
  layout->setContentsMargins(24, 22, 24, 18);
  layout->setSpacing(12);
  auto *heading = new QLabel(CompressDialog::tr("Add to Archive"), this);
  heading->setObjectName(QStringLiteral("dialogHeading"));
  layout->addWidget(heading);
  auto *info = new QLabel(files.size() == 1
                              ? QFileInfo(files.first()).fileName()
                              : CompressDialog::tr("%n item(s) selected", nullptr, int(files.size())), this);
  info->setObjectName(QStringLiteral("dialogInfo"));
  info->setWordWrap(true);
  layout->addWidget(info);

  const QString dir = defaultDir.isEmpty() ? QDir::currentPath() : defaultDir;
  m_form = new QFormLayout();
  configureDialogForm(m_form);
  auto *pathRow = new QHBoxLayout();
  pathRow->setContentsMargins(0, 0, 0, 0);
  pathRow->setSpacing(8);
  m_archivePath = new PathLineEdit(this, false);
  m_archivePath->setBaseDir(dir);
  auto *browseButton = new QPushButton(CompressDialog::tr("Browse..."), this);
  browseButton->setAutoDefault(false);
  pathRow->addWidget(m_archivePath, 1);
  pathRow->addWidget(browseButton);
  m_form->addRow(CompressDialog::tr("Archive:"), pathRow);

  const bool singleFile = files.size() == 1 && QFileInfo(files.first()).isFile();
  m_format = new QComboBox(this);
  for (const ArchiveKind &kind : writableArchiveKinds())
    if (!kind.singleFile || singleFile)
      m_format->addItem(formatLabel(kind), kind.extension);
  m_form->addRow(CompressDialog::tr("Format:"), m_format);

  m_level = new QComboBox(this);
  m_level->addItem(CompressDialog::tr("Store (no compression)"), 0);
  m_level->addItem(CompressDialog::tr("Fastest"), 1);
  m_level->addItem(CompressDialog::tr("Fast"), 3);
  m_level->addItem(CompressDialog::tr("Normal"), 5);
  m_level->addItem(CompressDialog::tr("Maximum"), 7);
  m_level->addItem(CompressDialog::tr("Ultra (slow, needs more memory)"), 9);
  m_form->addRow(CompressDialog::tr("Compression:"), m_level);

  m_existing = new QComboBox(this);
  m_existing->addItem(CompressDialog::tr("Add to it, replacing items with the same name"), false);
  m_existing->addItem(CompressDialog::tr("Replace it with a new archive"), true);
  m_form->addRow(CompressDialog::tr("Archive exists:"), m_existing);
  m_existingLabel = qobject_cast<QLabel *>(m_form->labelForField(m_existing));

  m_password = new QLineEdit(this);
  m_password->setEchoMode(QLineEdit::Password);
  m_password->setPlaceholderText(CompressDialog::tr("Optional"));
  m_form->addRow(CompressDialog::tr("Password:"), m_password);
  m_repeat = new QLineEdit(this);
  m_repeat->setEchoMode(QLineEdit::Password);
  m_form->addRow(CompressDialog::tr("Repeat password:"), m_repeat);
  m_passwordNote = new QLabel(CompressDialog::tr("This format cannot be encrypted. Use 7z or zip for a password."), this);
  m_passwordNote->setObjectName(QStringLiteral("dialogSubheading"));
  m_passwordNote->setWordWrap(true);
  m_form->addRow(QString(), m_passwordNote);
  m_showPassword = new QCheckBox(CompressDialog::tr("Show password"), this);
  m_form->addRow(QString(), m_showPassword);
  m_encryptHeaders = new QCheckBox(CompressDialog::tr("Encrypt file names too"), this);
  m_form->addRow(QString(), m_encryptHeaders);
  m_zipEncryption = new QComboBox(this);
  m_zipEncryption->addItem(CompressDialog::tr("AES-256 (strong)"), QStringLiteral("AES256"));
  m_zipEncryption->addItem(CompressDialog::tr("ZipCrypto (weak, for old programs)"), QStringLiteral("ZipCrypto"));
  m_form->addRow(CompressDialog::tr("Encryption:"), m_zipEncryption);
  layout->addLayout(m_form);

  m_more = new QToolButton(this);
  m_more->setObjectName(QStringLiteral("dialogDisclosure"));
  m_more->setCheckable(true);
  m_more->setToolButtonStyle(Qt::ToolButtonTextBesideIcon);
  m_more->setArrowType(Qt::RightArrow);
  m_more->setText(CompressDialog::tr("More options"));
  layout->addWidget(m_more, 0, Qt::AlignLeft);

  m_advanced = new QWidget(this);
  m_advanced->setObjectName(QStringLiteral("plainContainer"));
  auto *advanced = new QFormLayout(m_advanced);
  configureDialogForm(advanced);
  m_method = new QComboBox(m_advanced);
  advanced->addRow(CompressDialog::tr("Method:"), m_method);
  m_dictionary = new QComboBox(m_advanced);
  m_dictionary->setEditable(true);
  m_dictionary->setInsertPolicy(QComboBox::NoInsert);
  m_dictionary->addItem(CompressDialog::tr("Automatic"));
  m_dictionary->addItems({QStringLiteral("1 MB"), QStringLiteral("4 MB"), QStringLiteral("16 MB"),
                          QStringLiteral("32 MB"), QStringLiteral("64 MB"), QStringLiteral("128 MB"),
                          QStringLiteral("256 MB"), QStringLiteral("512 MB"), QStringLiteral("1 GB")});
  m_dictionary->setToolTip(CompressDialog::tr("Larger dictionaries compress better and need more memory, "
                                              "also when extracting."));
  advanced->addRow(CompressDialog::tr("Dictionary size:"), m_dictionary);
  m_solid = new QComboBox(m_advanced);
  m_solid->addItem(CompressDialog::tr("Automatic"), QString());
  m_solid->addItem(CompressDialog::tr("Off – each file on its own"), QStringLiteral("off"));
  m_solid->addItem(CompressDialog::tr("16 MB blocks"), QStringLiteral("16m"));
  m_solid->addItem(CompressDialog::tr("256 MB blocks"), QStringLiteral("256m"));
  m_solid->addItem(CompressDialog::tr("4 GB blocks"), QStringLiteral("4g"));
  m_solid->addItem(CompressDialog::tr("One block – smallest archive"), QStringLiteral("on"));
  m_solid->setToolTip(CompressDialog::tr("Files in one block compress better together, but reading one of "
                                         "them means unpacking the block up to it."));
  advanced->addRow(CompressDialog::tr("Solid block:"), m_solid);
  m_threads = new QSpinBox(m_advanced);
  m_threads->setRange(0, 256);
  m_threads->setSpecialValueText(CompressDialog::tr("Automatic (%1)").arg(QThread::idealThreadCount()));
  advanced->addRow(CompressDialog::tr("CPU threads:"), m_threads);
  m_volume = new QComboBox(m_advanced);
  m_volume->setEditable(true);
  m_volume->setInsertPolicy(QComboBox::NoInsert);
  m_volume->addItem(CompressDialog::tr("Single file"));
  m_volume->addItems({QStringLiteral("10 MB"), QStringLiteral("25 MB"), QStringLiteral("100 MB"),
                      QStringLiteral("700 MB"), QStringLiteral("1 GB"), QStringLiteral("4000 MB")});
  m_volume->setToolTip(CompressDialog::tr("Choose or type the size of each part, for example 250 MB."));
  advanced->addRow(CompressDialog::tr("Split into parts:"), m_volume);
  m_symlinks = new QCheckBox(CompressDialog::tr("Store symbolic links as links"), m_advanced);
  m_symlinks->setToolTip(CompressDialog::tr("Otherwise copies of the files they point to are stored, wherever those are."));
  advanced->addRow(QString(), m_symlinks);
  alignDialogFormLabels(advanced);
  layout->addWidget(m_advanced);
  m_advanced->hide();

  m_trash = new QCheckBox(CompressDialog::tr("Move the files to the trash after they were added"), this);
  layout->addWidget(m_trash);

  m_problem = new QLabel(this);
  m_problem->setObjectName(QStringLiteral("dialogProblem"));
  m_problem->setWordWrap(true);
  m_problem->hide();
  layout->addWidget(m_problem);
  layout->addStretch();

  auto *buttons = new QDialogButtonBox(QDialogButtonBox::Ok | QDialogButtonBox::Cancel, this);
  buttons->button(QDialogButtonBox::Ok)->setText(CompressDialog::tr("Create"));
  layout->addWidget(buttons);
  connect(buttons, &QDialogButtonBox::accepted, this, &CompressDialog::accept);
  connect(buttons, &QDialogButtonBox::rejected, this, &QDialog::reject);
  connect(browseButton, &QPushButton::clicked, this, &CompressDialog::browse);
  connect(m_archivePath, &QLineEdit::textChanged, this, &CompressDialog::updateTarget);
  connect(m_password, &QLineEdit::textChanged, this, &CompressDialog::updateTarget);
  connect(m_showPassword, &QCheckBox::toggled, this, [this](bool show) {
    m_password->setEchoMode(show ? QLineEdit::Normal : QLineEdit::Password);
    updateTarget();
  });
  connect(m_more, &QToolButton::toggled, this, [this](bool open) {
    m_more->setArrowType(open ? Qt::DownArrow : Qt::RightArrow);
    m_advanced->setVisible(open);
    adjustSize();
  });

  // Same default name as the quick "Add to <name>.7z" action.
  m_archivePath->setText(quickArchiveTarget(files, dir, QStringLiteral("7z")).archivePath);
  m_lastExtension = QStringLiteral("7z");

  const QSettings settings;
  const int format = m_format->findData(settings.value(QStringLiteral("compress/format"), QStringLiteral("7z")).toString());
  m_format->setCurrentIndex(qMax(0, format));
  m_level->setCurrentIndex(qMax(0, m_level->findData(settings.value(QStringLiteral("compress/level"), 5).toInt())));
  m_symlinks->setChecked(settings.value(QStringLiteral("compress/storeSymlinks"), true).toBool() &&
                         shouldStoreSymlinks(files));
  connect(m_format, QOverload<int>::of(&QComboBox::currentIndexChanged), this, &CompressDialog::formatChanged);
  formatChanged();
  alignDialogFormLabels(m_form);
}

ArchiveKind CompressDialog::kind() const
{
  return archiveKindForExtension(m_format->currentData().toString());
}

void CompressDialog::browse()
{
  const QString path = QFileDialog::getSaveFileName(this, CompressDialog::tr("Save archive"), m_archivePath->path(),
                                                    QString(), nullptr, QFileDialog::DontConfirmOverwrite);
  if (path.isEmpty())
    return;
  // A name that says which format is meant selects it.
  const ArchiveKind named = archiveKindForFileName(path);
  const int index = named.isValid() ? m_format->findData(named.extension) : -1;
  if (index >= 0)
  {
    m_lastExtension = named.extension;
    m_archivePath->setText(path);
    m_format->setCurrentIndex(index);
    updateTarget();
    return;
  }
  m_lastExtension.clear();
  m_archivePath->setText(path);
  formatChanged();
}

void CompressDialog::fillMethods()
{
  const QString format = kind().format;
  m_method->clear();
  m_method->addItem(CompressDialog::tr("Automatic"), QString());
  QStringList methods;
  if (format == QLatin1String("7z"))
    methods = {QStringLiteral("LZMA2"), QStringLiteral("LZMA"), QStringLiteral("PPMd"),
               QStringLiteral("BZip2"), QStringLiteral("Deflate")};
  else if (format == QLatin1String("zip"))
    methods = {QStringLiteral("Deflate"), QStringLiteral("Deflate64"), QStringLiteral("BZip2"),
               QStringLiteral("LZMA"), QStringLiteral("PPMd")};
  for (const QString &method : std::as_const(methods))
    m_method->addItem(method, method);
  m_method->setEnabled(!methods.isEmpty());
}

void CompressDialog::formatChanged()
{
  const ArchiveKind chosen = kind();
  QString path = m_archivePath->text();
  const auto endsWith = [&path](const QString &ext) {
    return path.endsWith(QLatin1Char('.') + ext, Qt::CaseInsensitive);
  };
  if (!path.isEmpty() && archiveKindForFileName(path).extension != chosen.extension)
  {
    if (!m_lastExtension.isEmpty() && endsWith(m_lastExtension))
      path.chop(m_lastExtension.size() + 1);
    path += QLatin1Char('.') + chosen.extension;
    m_lastExtension = chosen.extension;
    m_archivePath->setText(path);
  }
  else
  {
    m_lastExtension = chosen.extension;
  }

  const bool sevenZip = chosen.format == QLatin1String("7z");
  const bool zip = chosen.format == QLatin1String("zip");
  const bool plainTar = chosen.format == QLatin1String("tar") && !chosen.isTarball();
  fillMethods();
  m_level->setEnabled(!plainTar && chosen.format != QLatin1String("wim"));
  m_dictionary->setEnabled(sevenZip || zip || chosen.format == QLatin1String("xz") ||
                           chosen.compressor == QLatin1String("xz"));
  m_solid->setEnabled(sevenZip);
  m_volume->setEnabled(!chosen.isTarball());
  m_symlinks->setEnabled(!chosen.singleFile);
  updateTarget();
}

void CompressDialog::updateTarget()
{
  const ArchiveKind chosen = kind();
  const bool sevenZip = chosen.format == QLatin1String("7z");
  const bool zip = chosen.format == QLatin1String("zip");
  const bool canEncrypt = sevenZip || zip;
  const bool hasPassword = canEncrypt && !m_password->text().isEmpty();

  const auto showRow = [this](QWidget *field, bool show) {
    field->setVisible(show);
    if (QWidget *label = m_form->labelForField(field))
      label->setVisible(show);
  };
  const QString path = m_archivePath->path();
  showRow(m_existing, QFileInfo::exists(path) || QFileInfo::exists(path + QStringLiteral(".001")));
  showRow(m_password, canEncrypt);
  showRow(m_repeat, hasPassword && !m_showPassword->isChecked());
  showRow(m_passwordNote, !canEncrypt);
  showRow(m_showPassword, hasPassword);
  showRow(m_encryptHeaders, hasPassword && sevenZip);
  showRow(m_zipEncryption, hasPassword && zip);
  m_problem->hide();
}

QString CompressDialog::problem(QWidget **culprit) const
{
  const QString path = m_archivePath->path();
  const QFileInfo target(path);
  *culprit = m_archivePath;
  if (path.isEmpty())
    return CompressDialog::tr("Enter a name for the archive.");
  if (target.isDir())
    return CompressDialog::tr("%1 is a folder. Enter a file name.").arg(path);
  if (!QFileInfo(target.absolutePath()).isDir())
    return CompressDialog::tr("The folder %1 does not exist.").arg(target.absolutePath());
  for (const QString &file : m_files)
    if (QFileInfo(file).absoluteFilePath() == target.absoluteFilePath())
      return CompressDialog::tr("The archive cannot replace one of the files being added.");
  if (!m_password->isHidden() && !m_repeat->isHidden() && m_password->text() != m_repeat->text())
  {
    *culprit = m_repeat;
    return CompressDialog::tr("The two passwords are not the same.");
  }
  bool ok = true;
  if (m_dictionary->isEnabled() && m_dictionary->currentText() != m_dictionary->itemText(0))
  {
    const quint64 size = parseByteSize(m_dictionary->currentText(), &ok);
    if (!ok || size < 1024)
    {
      *culprit = m_dictionary;
      return CompressDialog::tr("\"%1\" is not a dictionary size. Try 64 MB.").arg(m_dictionary->currentText());
    }
  }
  if (m_volume->isEnabled() && m_volume->currentText() != m_volume->itemText(0))
  {
    const quint64 size = parseByteSize(m_volume->currentText(), &ok);
    if (!ok || size < 64 * 1024)
    {
      *culprit = m_volume;
      return CompressDialog::tr("\"%1\" is not a usable part size. Try 100 MB; the minimum is 64 KB.")
          .arg(m_volume->currentText());
    }
  }
  return QString();
}

void CompressDialog::accept()
{
  QWidget *culprit = nullptr;
  const QString why = problem(&culprit);
  if (!why.isEmpty())
  {
    if (m_advanced->isAncestorOf(culprit))
      m_more->setChecked(true);
    m_problem->setText(why);
    m_problem->show();
    culprit->setFocus();
    return;
  }
  QSettings settings;
  settings.setValue(QStringLiteral("compress/format"), m_format->currentData());
  settings.setValue(QStringLiteral("compress/level"), m_level->currentData());
  if (shouldStoreSymlinks(m_files)) // otherwise it was not the user's usual choice
    settings.setValue(QStringLiteral("compress/storeSymlinks"), m_symlinks->isChecked());
  QDialog::accept();
}

CreateArchiveOptions CompressDialog::options() const
{
  CreateArchiveOptions o;
  const ArchiveKind chosen = kind();
  o.archivePath = m_archivePath->path();
  applyArchiveKind(o, chosen);
  o.level = m_level->currentData().toInt();
  if (m_method->isEnabled())
    o.method = m_method->currentData().toString();
  bool ok = false;
  if (m_dictionary->isEnabled())
  {
    const quint64 size = parseByteSize(m_dictionary->currentText(), &ok);
    if (ok)
      o.dictionary = size;
  }
  if (m_solid->isEnabled())
    o.solidBlock = m_solid->currentData().toString();
  o.numThreads = m_threads->value() == 0 ? -1 : m_threads->value();
  if (m_volume->isEnabled())
  {
    const quint64 size = parseByteSize(m_volume->currentText(), &ok);
    if (ok)
      o.volumeSize = size;
  }
  if (!m_password->isHidden())
  {
    o.password = m_password->text();
    o.encryptHeaders = !m_encryptHeaders->isHidden() && m_encryptHeaders->isChecked();
    if (!m_zipEncryption->isHidden())
      o.zipEncryption = m_zipEncryption->currentData().toString();
  }
  o.storeSymlinks = m_symlinks->isEnabled() && m_symlinks->isChecked();
  o.replaceExisting = !m_existing->isHidden() && m_existing->currentData().toBool();
  o.trashSources = m_trash->isChecked();
  return o;
}
