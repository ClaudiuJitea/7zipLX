#include "app/MainWindow.h"
#include "backend/MessageDialog.h"
#include "backend/PromptDispatcher.h"
#include "backend/SevenZipEngine.h"
#include "ui/Theme.h"
#include "app/CommandLine.h"
#include "app/FileManagerMenus.h"

#include <QApplication>
#include <QGuiApplication>
#include <QCommandLineParser>
#include <QSettings>
#include <QLibraryInfo>
#include <QTranslator>
#include <QDir>
#include <QFileInfo>
#include <QIcon>
#include <QProcess>
#include <cstdio>

namespace {

int changeMenus(bool install)
{
  using namespace FileManagerMenus;
  QSettings().setValue(QStringLiteral("integration/fileManagerMenus"), install);
  QStringList changed;
  for (Manager manager : managers())
  {
    if (install ? isPresent(manager) : installedForUser(manager))
      changed << managerName(manager);
    // Asking for the menus also covers the ones that edit a shared file.
    // GNOME Files needs nothing more when it has the extension.
    const bool complete = manager == Manager::Nautilus && filesExtensionInstalled();
    setChoice(manager, install && isPresent(manager) && !complete ? Choice::On : Choice::Automatic);
  }
  QStringList errors;
  const bool ok = sync(&errors);
  for (const QString &error : std::as_const(errors))
    fprintf(stderr, "%s\n", qPrintable(error));
  if (!ok)
    return 1;
  for (const QString &name : std::as_const(changed))
    printf("%s %s\n", install ? "Installed:" : "Removed:", qPrintable(name));
  if (changed.isEmpty())
    printf("%s\n", install ? "No supported file manager was found." : "Nothing to remove.");
  else
    printf("Restart the file manager to see the change (for GNOME Files: nautilus -q).\n");
  return 0;
}

} // namespace

int main(int argc, char **argv)
{
  QApplication app(argc, argv);
  QApplication::setApplicationName(QStringLiteral("7zipLX"));
  QApplication::setApplicationDisplayName(QStringLiteral("7zipLX"));
  QApplication::setOrganizationName(QStringLiteral("7zipLX"));
  QApplication::setOrganizationDomain(QStringLiteral("7ziplx.local"));
  QApplication::setApplicationVersion(QStringLiteral(SEVENZIPLX_VERSION));
  QGuiApplication::setDesktopFileName(QStringLiteral("7ziplx"));
  Theme::apply(app, Theme::modeFromString(
      QSettings().value(QStringLiteral("ui/theme"), QStringLiteral("system")).toString()));
  QApplication::setWindowIcon(QIcon::fromTheme(
      QStringLiteral("7ziplx"), QIcon(QStringLiteral(":/icons/7ziplx-256.png"))));

  QString language = QSettings().value(QStringLiteral("ui/language"), QStringLiteral("system")).toString();
  if (language == QLatin1String("system"))
    language = QLocale::system().name().section(QLatin1Char('_'), 0, 0);
  if (!language.isEmpty() && language != QLatin1String("en"))
  {
    auto *translator = new QTranslator(&app);
    const QStringList dirs = {
        QApplication::applicationDirPath() + QStringLiteral("/translations"),
        QApplication::applicationDirPath() + QStringLiteral("/../share/7ziplx/translations"),
        QStringLiteral("/usr/share/7ziplx/translations"),
        QLibraryInfo::path(QLibraryInfo::TranslationsPath)};
    for (const QString &dir : dirs)
    {
      if (translator->load(QStringLiteral("7ziplx_") + language, dir))
      {
        app.installTranslator(translator);
        break;
      }
    }
  }

  QCommandLineParser parser;
  parser.setApplicationDescription(QStringLiteral("Native Linux GUI for 7-Zip"));
  parser.addHelpOption();
  parser.addVersionOption();
  parser.addPositionalArgument(QStringLiteral("path"),
                              QStringLiteral("Archive or folder to open, or the inputs of an action below."),
                              QStringLiteral("[path...]"));
  QCommandLineOption extractHere(QStringLiteral("extract-here"),
                                 QStringLiteral("Extract each archive into the folder that contains it."));
  QCommandLineOption extractSmart(QStringLiteral("extract-smart"),
                                  QStringLiteral("The same, but in a new folder when an archive holds several items."));
  QCommandLineOption extractToFolder(QStringLiteral("extract-to-folder"),
                                     QStringLiteral("Extract each archive into a new folder named after it."));
  QCommandLineOption extractTo(QStringLiteral("extract-to"),
                               QStringLiteral("Extract the archives into <directory>."),
                               QStringLiteral("directory"));
  QCommandLineOption extractAsk(QStringLiteral("extract"),
                                QStringLiteral("Show the Extract dialog for the archives."));
  QCommandLineOption testOption(QStringLiteral("test"), QStringLiteral("Test the archives."));
  QCommandLineOption compress(QStringLiteral("compress"),
                              QStringLiteral("Add all inputs to <name>.7z (see --format) next to them."));
  QCommandLineOption format(QStringLiteral("format"),
                            QStringLiteral("Archive format for --compress: 7z (default), zip, tar.gz, tar.xz, "
                                           "tar.bz2, tar, wim, gz, xz or bz2."),
                            QStringLiteral("format"), QStringLiteral("7z"));
  QCommandLineOption compressTo(QStringLiteral("compress-to"),
                                QStringLiteral("Add all inputs to <archive>; its name decides the format."),
                                QStringLiteral("archive"));
  QCommandLineOption addAsk(QStringLiteral("add"),
                            QStringLiteral("Show the Add to Archive dialog for the inputs."));
  QCommandLineOption overwrite(QStringLiteral("overwrite"),
                               QStringLiteral("Replace an existing archive instead of adding to it."));
  QCommandLineOption hashOption(QStringLiteral("hash"),
                                QStringLiteral("Show the CRC32, MD5, SHA-1, SHA-256 and SHA-512 of the inputs."));
  QCommandLineOption checksum(QStringLiteral("checksum"),
                              QStringLiteral("Write a checksum list for the inputs: sha256, sha512, sha1 or md5."),
                              QStringLiteral("method"));
  QCommandLineOption verify(QStringLiteral("verify"),
                            QStringLiteral("Check the files named in the given checksum lists."));
  QCommandLineOption installMenus(QStringLiteral("install-menus"),
                                  QStringLiteral("Add the 7zipLX actions to the right-click menu of every file "
                                                 "manager on this computer and exit."));
  QCommandLineOption removeMenus(QStringLiteral("remove-menus"),
                                 QStringLiteral("Remove the actions that --install-menus added and exit."));
  QCommandLineOption exportMenus(QStringLiteral("export-menus"),
                                 QStringLiteral("Write the menu files for a package to <directory>."),
                                 QStringLiteral("directory"));
  exportMenus.setFlags(QCommandLineOption::HiddenFromHelp);
  parser.addOptions({extractHere, extractSmart, extractToFolder, extractTo, extractAsk, testOption,
                     compress, format, compressTo, addAsk, overwrite, hashOption, checksum, verify,
                     installMenus, removeMenus, exportMenus});
  parser.process(app);

  if (parser.isSet(exportMenus))
  {
    QString exportError;
    if (FileManagerMenus::exportPackageFiles(parser.value(exportMenus), &exportError))
      return 0;
    fprintf(stderr, "%s\n", qPrintable(exportError));
    return 1;
  }
  if (parser.isSet(installMenus) || parser.isSet(removeMenus))
    return changeMenus(parser.isSet(installMenus));

  QString error;
  if (!SevenZipEngine::instance().initialize(&error))
  {
    MessageDialog::show(nullptr, QStringLiteral("7zipLX"), QStringLiteral("Cannot start 7zipLX"),
                        error, MessageDialog::Kind::Error);
    return 1;
  }

  const QStringList inputs = parser.positionalArguments();
  int job = -1;
  {
    PromptDispatcher prompts;
    if (parser.isSet(extractHere))
      job = CommandLine::extract(inputs, CommandLine::ExtractMode::Here, QString(), &prompts);
    else if (parser.isSet(extractSmart))
      job = CommandLine::extract(inputs, CommandLine::ExtractMode::Smart, QString(), &prompts);
    else if (parser.isSet(extractToFolder))
      job = CommandLine::extract(inputs, CommandLine::ExtractMode::ToFolder, QString(), &prompts);
    else if (parser.isSet(extractTo))
      job = CommandLine::extract(inputs, CommandLine::ExtractMode::Directory, parser.value(extractTo), &prompts);
    else if (parser.isSet(extractAsk))
      job = CommandLine::extract(inputs, CommandLine::ExtractMode::Ask, QString(), &prompts);
    else if (parser.isSet(testOption))
      job = CommandLine::test(inputs, &prompts);
    else if (parser.isSet(compressTo))
      job = CommandLine::compressTo(inputs, parser.value(compressTo), parser.isSet(overwrite), &prompts);
    else if (parser.isSet(compress))
      job = CommandLine::compressQuick(inputs, parser.value(format), parser.isSet(overwrite), &prompts);
    else if (parser.isSet(addAsk))
      job = CommandLine::compressAsk(inputs, &prompts);
    else if (parser.isSet(hashOption))
      job = CommandLine::hash(inputs, &prompts);
    else if (parser.isSet(checksum))
      job = CommandLine::createChecksums(inputs, parser.value(checksum), &prompts);
    else if (parser.isSet(verify))
      job = CommandLine::verifyChecksums(inputs, &prompts);
  }
  if (job >= 0)
  {
    SevenZipEngine::instance().shutdown();
    return job;
  }

  FileManagerMenus::sync();

  int ret = 0;
  {
    MainWindow window;
    // One item opens in the left panel, two fill both panels, and any more get
    // a window of their own.
    window.show();
    if (!inputs.isEmpty())
    {
      window.setTwoPanels(inputs.size() == 2);
      QMetaObject::invokeMethod(&window, [&window, inputs] { window.openPaths(inputs.mid(0, inputs.size() == 2 ? 2 : 1)); },
                                Qt::QueuedConnection);
      if (inputs.size() > 2)
      {
        const QString self = qEnvironmentVariable("APPIMAGE", QApplication::applicationFilePath());
        for (const QString &path : inputs.mid(1, 9)) // ten windows are plenty
          QProcess::startDetached(self, {path});
      }
    }
    ret = app.exec();
  }
  SevenZipEngine::instance().shutdown();
  return ret;
}
