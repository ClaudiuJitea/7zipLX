#include "OptionsDialog.h"
#include "DialogLayout.h"
#include "app/FileManagerMenus.h"
#include "backend/ArchiveTypes.h"

#include <QApplication>
#include <QCoreApplication>
#include "backend/SevenZipEngine.h"
#include <QCheckBox>
#include <QIcon>
#include <QComboBox>
#include <QDialogButtonBox>
#include <QDir>
#include <QFileInfo>
#include <QFormLayout>
#include <QGroupBox>
#include <QHBoxLayout>
#include <QLabel>
#include <QLineEdit>
#include <QProcess>
#include <QScrollArea>
#include <QSettings>
#include <QPushButton>
#include <QStandardPaths>
#include <QTabWidget>
#include <QVBoxLayout>

OptionsDialog::OptionsDialog(bool showHidden, bool showDots, bool showGrid, bool flatView,
                             const QString &viewer, const QString &editor, const QString &diff,
                             const QString &language, const QString &theme, QWidget *parent)
    : QDialog(parent)
{
  setWindowTitle(OptionsDialog::tr("Options"));
  setWindowIcon(QIcon());
  setMinimumSize(620, 520);
  resize(660, 680);
  auto *layout = new QVBoxLayout(this);
  layout->setContentsMargins(24, 22, 24, 18);
  layout->setSpacing(12);
  auto *heading = new QLabel(OptionsDialog::tr("Options"), this);
  heading->setObjectName(QStringLiteral("dialogHeading"));
  layout->addWidget(heading);
  auto *sub = new QLabel(OptionsDialog::tr("Configure the file list, external tools, desktop integration and language."), this);
  sub->setObjectName(QStringLiteral("dialogSubheading"));
  sub->setWordWrap(true);
  layout->addWidget(sub);

  auto *tabs = new QTabWidget(this);
  layout->addWidget(tabs, 1);

  auto *general = new QWidget(tabs);
  auto *generalLayout = new QVBoxLayout(general);
  generalLayout->setContentsMargins(14, 14, 14, 14);
  auto *listGroup = new QGroupBox(OptionsDialog::tr("File list"), general);
  auto *listForm = new QVBoxLayout(listGroup);
  listForm->setContentsMargins(14, 18, 14, 14);
  listForm->setSpacing(8);
  m_hidden = new QCheckBox(OptionsDialog::tr("Show hidden files"), listGroup);
  m_hidden->setChecked(showHidden);
  listForm->addWidget(m_hidden);
  m_dots = new QCheckBox(OptionsDialog::tr("Show parent entry (..)"), listGroup);
  m_dots->setChecked(showDots);
  listForm->addWidget(m_dots);
  m_grid = new QCheckBox(OptionsDialog::tr("Show grid lines"), listGroup);
  m_grid->setChecked(showGrid);
  listForm->addWidget(m_grid);
  m_flat = new QCheckBox(OptionsDialog::tr("Flat view (show nested items)"), listGroup);
  m_flat->setChecked(flatView);
  listForm->addWidget(m_flat);
  generalLayout->addWidget(listGroup);

  auto *appearanceGroup = new QGroupBox(OptionsDialog::tr("Appearance"), general);
  auto *appearanceForm = new QFormLayout(appearanceGroup);
  appearanceForm->setContentsMargins(14, 18, 14, 14);
  m_theme = new QComboBox(appearanceGroup);
  m_theme->addItem(OptionsDialog::tr("Follow system"), QStringLiteral("system"));
  m_theme->addItem(OptionsDialog::tr("Light"), QStringLiteral("light"));
  m_theme->addItem(OptionsDialog::tr("Dark"), QStringLiteral("dark"));
  const int themeIndex = m_theme->findData(theme.isEmpty() ? QStringLiteral("system") : theme);
  if (themeIndex >= 0)
    m_theme->setCurrentIndex(themeIndex);
  appearanceForm->addRow(OptionsDialog::tr("Theme:"), m_theme);
  generalLayout->addWidget(appearanceGroup);
  generalLayout->addStretch();
  tabs->addTab(general, OptionsDialog::tr("General"));

  auto *tools = new QWidget(tabs);
  auto *toolsForm = new QFormLayout(tools);
  configureDialogForm(toolsForm);
  toolsForm->setContentsMargins(14, 14, 14, 14);
  m_viewer = new QLineEdit(viewer, tools);
  m_viewer->setPlaceholderText(QStringLiteral("xdg-open"));
  toolsForm->addRow(OptionsDialog::tr("Viewer command:"), m_viewer);
  m_editor = new QLineEdit(editor, tools);
  m_editor->setPlaceholderText(QStringLiteral("xdg-open"));
  toolsForm->addRow(OptionsDialog::tr("Editor command:"), m_editor);
  m_diff = new QLineEdit(diff, tools);
  m_diff->setPlaceholderText(QStringLiteral("diff -u"));
  toolsForm->addRow(OptionsDialog::tr("Diff command:"), m_diff);
  auto *toolsNote = new QLabel(OptionsDialog::tr("Commands are split into arguments and receive the selected file path(s). Use an absolute path or a command on PATH."), tools);
  toolsNote->setWordWrap(true);
  toolsNote->setObjectName(QStringLiteral("dialogSubheading"));
  toolsForm->addRow(toolsNote);
  tabs->addTab(tools, OptionsDialog::tr("Tools"));

  auto *plugins = new QWidget(tabs);
  auto *pluginLayout = new QVBoxLayout(plugins);
  pluginLayout->setContentsMargins(14, 14, 14, 14);
  auto *pluginInfo = new QLabel(plugins);
  pluginInfo->setWordWrap(true);
  pluginInfo->setTextFormat(Qt::RichText);
  int moduleCount = 0;
#ifdef Z7_EXTERNAL_CODECS
  moduleCount = SevenZipEngine::instance().externalCodecModuleCount();
#endif
  const QString modulePath = QCoreApplication::applicationDirPath() + QStringLiteral("/7z.so");
  pluginInfo->setText(OptionsDialog::tr(
      "<b>External 7z.so codec/format module</b><br><br>"
      "Path: <code>%1</code><br>"
      "Status: %2<br>"
      "Loaded modules: %3<br>"
      "Archive formats: %4")
      .arg(modulePath.toHtmlEscaped(),
           moduleCount > 0 ? OptionsDialog::tr("loaded") : OptionsDialog::tr("not loaded (built-in formats remain available)"),
           QString::number(moduleCount),
           QString::number(SevenZipEngine::instance().archiveFormats().size())));
  pluginLayout->addWidget(pluginInfo);
  auto *pluginNote = new QLabel(OptionsDialog::tr("The module is optional. Third-party modules must use the 7-Zip 26.06 ABI and export GetModuleProp."), plugins);
  pluginNote->setWordWrap(true);
  pluginNote->setObjectName(QStringLiteral("dialogSubheading"));
  pluginLayout->addWidget(pluginNote);
  pluginLayout->addStretch();
  tabs->addTab(plugins, OptionsDialog::tr("Plugins"));

  // The longest page: it scrolls when the screen is too small for it.
  auto *assocScroll = new QScrollArea(tabs);
  assocScroll->setObjectName(QStringLiteral("plainContainer"));
  assocScroll->setFrameShape(QFrame::NoFrame);
  assocScroll->setWidgetResizable(true);
  assocScroll->setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
  auto *assoc = new QWidget(assocScroll);
  auto *assocLayout = new QVBoxLayout(assoc);
  assocLayout->setContentsMargins(14, 14, 14, 14);
  auto *menusGroup = new QGroupBox(OptionsDialog::tr("Right-click menus"), assoc);
  auto *menusLayout = new QVBoxLayout(menusGroup);
  menusLayout->setContentsMargins(14, 18, 14, 14);
  menusLayout->setSpacing(8);
  const QSettings settings;
  m_fileManagerMenus = new QCheckBox(OptionsDialog::tr("Show 7zipLX actions when right-clicking files"), menusGroup);
  m_fileManagerMenus->setObjectName(QStringLiteral("fileManagerMenus"));
  m_fileManagerMenus->setChecked(settings.value(QStringLiteral("integration/fileManagerMenus"), true).toBool());
  menusLayout->addWidget(m_fileManagerMenus);
  auto *managerList = new QWidget(menusGroup);
  managerList->setObjectName(QStringLiteral("plainContainer"));
  auto *managerLayout = new QVBoxLayout(managerList);
  managerLayout->setContentsMargins(26, 0, 0, 0);
  managerLayout->setSpacing(4);
  using namespace FileManagerMenus;
  QStringList absent;
  for (Manager manager : managers())
  {
    if (!isPresent(manager))
    {
      absent << managerName(manager);
      m_managers.append(nullptr);
      m_managersBefore.append(false);
      continue;
    }
    const bool system = installedSystemWide(manager);
    QString text = managerName(manager);
    if (system)
      text += OptionsDialog::tr(" – provided by the package");
    auto *box = new QCheckBox(text, managerList);
    box->setObjectName(QStringLiteral("menus-") + managerId(manager));
    if (manager == Manager::Thunar)
      box->setToolTip(OptionsDialog::tr("Adds entries to Thunar's custom actions. Your own actions are kept."));
    else if (manager == Manager::Nemo)
      box->setToolTip(OptionsDialog::tr("Groups the actions in a 7-Zip submenu. Your own menu layout is kept."));
    const bool on = choice(manager) != Choice::Off && (system || installedForUser(manager));
    box->setChecked(on);
    // The package's menus belong to every user; only Nemo's grouping is ours.
    box->setEnabled(!system || manager == Manager::Nemo);
    m_managers.append(box);
    m_managersBefore.append(box->isChecked());
    managerLayout->addWidget(box);
  }
  menusLayout->addWidget(managerList);
  managerList->setEnabled(m_fileManagerMenus->isChecked());
  connect(m_fileManagerMenus, &QCheckBox::toggled, managerList, &QWidget::setEnabled);
  auto *menusNote = new QLabel(OptionsDialog::tr(
      "Archives get extract and test actions; other files can be compressed, hashed or listed "
      "in a checksum file. Restart the file manager after a change.") +
      (absent.isEmpty() ? QString()
                        : QStringLiteral("\n\n") + OptionsDialog::tr("Also supported, but not installed here: %1.")
                                                       .arg(absent.join(QStringLiteral(", ")))), menusGroup);
  menusNote->setWordWrap(true);
  menusNote->setObjectName(QStringLiteral("dialogSubheading"));
  menusLayout->addWidget(menusNote);
  m_notifications = new QCheckBox(OptionsDialog::tr("Notify me when a long operation finishes in the background"), menusGroup);
  m_notifications->setChecked(settings.value(QStringLiteral("integration/notifications"), true).toBool());
  menusLayout->addWidget(m_notifications);
  assocLayout->addWidget(menusGroup);

  auto *defaultGroup = new QGroupBox(OptionsDialog::tr("Default application"), assoc);
  auto *defaultLayout = new QVBoxLayout(defaultGroup);
  defaultLayout->setContentsMargins(14, 18, 14, 14);
  defaultLayout->setSpacing(8);
  auto *assocNote = new QLabel(OptionsDialog::tr("Open archives with 7zipLX when they are double-clicked in the file manager."), defaultGroup);
  assocNote->setWordWrap(true);
  defaultLayout->addWidget(assocNote);
  auto *assocButton = new QPushButton(OptionsDialog::tr("Open All Archive Types with 7zipLX"), defaultGroup);
  defaultLayout->addWidget(assocButton, 0, Qt::AlignLeft);
  m_associationNote = new QLabel(defaultGroup);
  m_associationNote->setWordWrap(true);
  m_associationNote->setObjectName(QStringLiteral("dialogSubheading"));
  m_associationNote->hide();
  defaultLayout->addWidget(m_associationNote);
  assocLayout->addWidget(defaultGroup);
  assocLayout->addStretch();
  connect(assocButton, &QPushButton::clicked, this, &OptionsDialog::setDefaultAssociation);
  assocScroll->setWidget(assoc);
  tabs->addTab(assocScroll, OptionsDialog::tr("Integration"));

  auto *languagePage = new QWidget(tabs);
  auto *languageForm = new QFormLayout(languagePage);
  configureDialogForm(languageForm);
  languageForm->setContentsMargins(14, 14, 14, 14);
  m_language = new QComboBox(languagePage);
  m_language->addItem(OptionsDialog::tr("System default"), QStringLiteral("system"));
  m_language->addItem(OptionsDialog::tr("English"), QStringLiteral("en"));
  const QStringList translationDirs = {
      QApplication::applicationDirPath() + QStringLiteral("/translations"),
      QApplication::applicationDirPath() + QStringLiteral("/../share/7ziplx/translations"),
      QStringLiteral("/usr/share/7ziplx/translations")};
  for (const QString &dirPath : translationDirs)
  {
    const QDir dir(dirPath);
    for (const QString &file : dir.entryList({QStringLiteral("7ziplx_*.qm")}, QDir::Files))
    {
      const QString code = QFileInfo(file).completeBaseName().section(QLatin1Char('_'), 1);
      if (m_language->findData(code) < 0)
        m_language->addItem(code, code);
    }
  }
  const int langIndex = m_language->findData(language.isEmpty() ? QStringLiteral("system") : language);
  if (langIndex >= 0) m_language->setCurrentIndex(langIndex);
  languageForm->addRow(OptionsDialog::tr("Language:"), m_language);
  auto *langNote = new QLabel(OptionsDialog::tr("Language changes take effect after restarting 7zipLX. Translation files use the name 7ziplx_<code>.qm."), languagePage);
  langNote->setWordWrap(true);
  langNote->setObjectName(QStringLiteral("dialogSubheading"));
  languageForm->addRow(langNote);
  tabs->addTab(languagePage, OptionsDialog::tr("Language"));

  auto *buttons = new QDialogButtonBox(QDialogButtonBox::Ok | QDialogButtonBox::Cancel, this);
  layout->addWidget(buttons);
  connect(buttons, &QDialogButtonBox::accepted, this, &QDialog::accept);
  connect(buttons, &QDialogButtonBox::rejected, this, &QDialog::reject);
}

bool OptionsDialog::showHidden() const { return m_hidden->isChecked(); }
bool OptionsDialog::showDots() const { return m_dots->isChecked(); }
bool OptionsDialog::showGrid() const { return m_grid->isChecked(); }
bool OptionsDialog::flatView() const { return m_flat->isChecked(); }
QString OptionsDialog::viewerCommand() const { return m_viewer->text().trimmed(); }
QString OptionsDialog::editorCommand() const { return m_editor->text().trimmed(); }
QString OptionsDialog::diffCommand() const { return m_diff->text().trimmed(); }
QString OptionsDialog::language() const { return m_language->currentData().toString(); }
QString OptionsDialog::theme() const { return m_theme->currentData().toString(); }

bool OptionsDialog::applyIntegration()
{
  using namespace FileManagerMenus;
  QSettings settings;
  settings.setValue(QStringLiteral("integration/notifications"), m_notifications->isChecked());
  const bool before = settings.value(QStringLiteral("integration/fileManagerMenus"), true).toBool();
  bool changed = m_fileManagerMenus->isChecked() != before;
  settings.setValue(QStringLiteral("integration/fileManagerMenus"), m_fileManagerMenus->isChecked());
  const QVector<Manager> all = managers();
  for (int i = 0; i < m_managers.size(); ++i)
  {
    if (!m_managers.at(i) || m_managers.at(i)->isChecked() == m_managersBefore.at(i))
      continue;
    setChoice(all.at(i), m_managers.at(i)->isChecked() ? Choice::On : Choice::Off);
    changed = true;
  }
  return changed;
}

void OptionsDialog::setDefaultAssociation()
{
  // xdg-mime takes every type in one call.
  QProcess process;
  process.start(QStringLiteral("xdg-mime"),
                QStringList{QStringLiteral("default"), QStringLiteral("7ziplx.desktop")} + archiveMimeTypes());
  const bool ok = process.waitForFinished(10000) && process.exitStatus() == QProcess::NormalExit &&
                  process.exitCode() == 0;
  const bool installed = !QStandardPaths::locate(QStandardPaths::ApplicationsLocation,
                                                 QStringLiteral("7ziplx.desktop")).isEmpty();
  QString text;
  if (!ok)
    text = OptionsDialog::tr("The default application could not be changed: xdg-mime is missing or failed.");
  else if (!installed)
    text = OptionsDialog::tr("Done, but 7ziplx.desktop is not installed, so it has no effect until the package is.");
  else
    text = OptionsDialog::tr("Done. Archives now open with 7zipLX.");
  m_associationNote->setText(text);
  m_associationNote->show();
}
