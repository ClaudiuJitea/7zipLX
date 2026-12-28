#include "FileManagerMenus.h"

#include "backend/ArchiveTypes.h"

#include <QCoreApplication>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QProcess>
#include <QRegularExpression>
#include <QSaveFile>
#include <QSettings>
#include <QStandardPaths>
#include <QXmlStreamReader>

namespace FileManagerMenus {

namespace {

const char kScriptMarker[] = "# 7zipLX-managed-script";
const char kPrefix[] = "7ziplx-";
const char kSubmenu[] = "7-Zip";

QString tr(const char *text)
{
  return QCoreApplication::translate("FileManagerMenus", text);
}

// Globs for checksum lists; see isChecksumFileName().
QStringList checksumSuffixes()
{
  return {QStringLiteral(".sha256"), QStringLiteral(".sha512"), QStringLiteral(".sha1"),
          QStringLiteral(".md5"),    QStringLiteral("sha256sums"), QStringLiteral("sha512sums"),
          QStringLiteral("sha1sums"), QStringLiteral("md5sums")};
}

QStringList suffixes(Scope scope)
{
  if (scope == Scope::ChecksumLists)
    return checksumSuffixes();
  QStringList out;
  if (scope == Scope::Archives)
    for (const QString &extension : archiveExtensions())
      out << QLatin1Char('.') + extension;
  return out;
}

QString joined(const QStringList &items, const QString &prefix = QString())
{
  QString out;
  for (const QString &item : items)
    out += prefix + item + QLatin1Char(';');
  return out;
}

// For a POSIX shell.
QString shellQuoted(const QString &word)
{
  static const QRegularExpression plain(QStringLiteral("^[A-Za-z0-9_@%+=:,./-]+$"));
  if (plain.match(word).hasMatch())
    return word;
  QString out = word;
  return QLatin1Char('\'') + out.replace(QLatin1Char('\''), QLatin1String("'\\''")) + QLatin1Char('\'');
}

// For the Exec key of desktop files.
QString execQuoted(const QString &word)
{
  QString out = word;
  out.replace(QLatin1Char('%'), QLatin1String("%%"));
  static const QRegularExpression reserved(QStringLiteral("[\\s\"'\\\\><~|&;$*?#()`]"));
  if (!out.contains(reserved))
    return out;
  static const QRegularExpression escaped(QStringLiteral("([\"`$\\\\])"));
  out.replace(escaped, QStringLiteral("\\\\1"));
  // The value itself is unescaped once more when the file is read.
  out.replace(QLatin1Char('\\'), QLatin1String("\\\\"));
  return QLatin1Char('"') + out + QLatin1Char('"');
}

QString execLine(const QString &program, const Action &action, const QString &paths = QStringLiteral("%F"))
{
  return (QStringList{execQuoted(program)} + action.arguments + QStringList{paths}).join(QLatin1Char(' '));
}

QString scriptContents(const Action &action, const QString &program)
{
  return QStringLiteral(
             "#!/bin/sh\n"
             "%1 v3\n"
             "# Installed by 7zipLX (Options > Integration). Edits are overwritten.\n"
             "# Files, the GNOME desktop and Caja pass the selection in a variable, one\n"
             "# path per line; other launchers pass arguments.\n"
             "paths=\"${NAUTILUS_SCRIPT_SELECTED_FILE_PATHS:-$CAJA_SCRIPT_SELECTED_FILE_PATHS}\"\n"
             "if [ -n \"$paths\" ]; then\n"
             "  set -f\n"
             "  IFS='\n'\n"
             "  set -- $paths\n"
             "  unset IFS\n"
             "  set +f\n"
             "fi\n"
             "exec %2 \"$@\"\n")
      .arg(QLatin1String(kScriptMarker),
           (QStringList{shellQuoted(program)} + action.arguments).join(QLatin1Char(' ')));
}

QMap<QString, QByteArray> scriptFiles(const QString &program)
{
  QMap<QString, QByteArray> files;
  for (const Action &action : actions())
    files.insert(action.label, scriptContents(action, program).toUtf8());
  return files;
}

QByteArray serviceMenu(Scope scope, const QString &mimeTypes, const QString &program)
{
  QString head = QStringLiteral("[Desktop Entry]\nType=Service\nMimeType=%1\n").arg(mimeTypes);
  QString ids;
  QString body;
  for (const Action &action : actions())
  {
    if (action.scope != scope)
      continue;
    ids += action.id + QLatin1Char(';');
    body += QStringLiteral("\n[Desktop Action %1]\nName=%2\nIcon=%3\nExec=%4\n")
                .arg(action.id, action.label, action.icon, execLine(program, action));
  }
  head += QStringLiteral("Actions=%1\nIcon=7ziplx\nX-KDE-Priority=TopLevel\nX-KDE-Submenu=%2\n")
              .arg(ids, QLatin1String(kSubmenu));
  return (head + body).toUtf8();
}

QMap<QString, QByteArray> dolphinFiles(const QString &program)
{
  // Dolphin selects by MIME type only.  Checksum lists are plain text there,
  // so "Verify" is reached by opening the list with 7zipLX instead.
  return {{QStringLiteral("7ziplx-archive.desktop"),
           serviceMenu(Scope::Archives, joined(archiveMimeTypes()), program)},
          {QStringLiteral("7ziplx-compress.desktop"),
           serviceMenu(Scope::Anything, QStringLiteral("all/all;"), program)}};
}

QMap<QString, QByteArray> nemoFiles(const QString &program)
{
  QMap<QString, QByteArray> files;
  for (const Action &action : actions())
  {
    // Extensions are compared as name endings, so they include the dot.
    const QString extensions = action.scope == Scope::Anything ? QStringLiteral("any;")
                                                               : joined(suffixes(action.scope));
    files.insert(QLatin1String(kPrefix) + action.id + QStringLiteral(".nemo_action"),
                 QStringLiteral("[Nemo Action]\nName=%1: %2\nComment=%3\nExec=%4\nIcon-Name=%5\n"
                                "Selection=notnone\nExtensions=%6\nQuote=double\n")
                     .arg(QLatin1String(kSubmenu), action.label, action.tip,
                          execLine(program, action), action.icon, extensions)
                     .toUtf8());
  }
  return files;
}

QMap<QString, QByteArray> pcmanFiles(const QString &program)
{
  QMap<QString, QByteArray> files;
  QString items;
  Scope previous = Scope::Archives;
  for (const Action &action : actions())
  {
    if (action.scope != previous && action.scope == Scope::Anything)
      items += QStringLiteral("SEPARATOR;");
    previous = action.scope;
    const QString id = QLatin1String(kPrefix) + action.id;
    items += id + QLatin1Char(';');
    QString condition;
    if (action.scope != Scope::Anything)
      condition = QStringLiteral("Basenames=%1\nMatchcase=false\n")
                      .arg(joined(suffixes(action.scope), QStringLiteral("*")));
    files.insert(id + QStringLiteral(".desktop"),
                 QStringLiteral("[Desktop Entry]\nType=Action\nName=%1\nTooltip=%2\nIcon=%3\n"
                                "Profiles=main;\n\n[X-Action-Profile main]\nExec=%4\nSchemes=file;\n%5")
                     .arg(action.label, action.tip, action.icon, execLine(program, action), condition)
                     .toUtf8());
  }
  files.insert(QStringLiteral("7ziplx-menu.desktop"),
               QStringLiteral("[Desktop Entry]\nType=Menu\nName=%1\nIcon=7ziplx\nItemsList=%2\n")
                   .arg(QLatin1String(kSubmenu), items)
                   .toUtf8());
  return files;
}

bool isScripts(Manager manager)
{
  return manager == Manager::Nautilus || manager == Manager::Caja;
}

bool isOurs(Manager manager, const QString &path)
{
  if (!isScripts(manager))
    return QFileInfo(path).fileName().startsWith(QLatin1String(kPrefix));
  QFile file(path);
  return file.open(QIODevice::ReadOnly) && file.read(256).contains(kScriptMarker);
}

QString configFile(const QString &relative)
{
  return QStandardPaths::writableLocation(QStandardPaths::GenericConfigLocation) + QLatin1Char('/') + relative;
}

QString nemoLayoutPath() { return configFile(QStringLiteral("nemo/actions-tree.json")); }
QString thunarPath() { return configFile(QStringLiteral("Thunar/uca.xml")); }

bool readFile(const QString &path, QByteArray *contents)
{
  QFile file(path);
  if (!file.open(QIODevice::ReadOnly))
    return false;
  *contents = file.readAll();
  return true;
}

bool writeFile(const QString &path, const QByteArray &contents, bool executable, QString *error)
{
  QByteArray existing;
  if (!readFile(path, &existing) || existing != contents)
  {
    // Through a symbolic link (dotfile managers), not over it.
    QSaveFile file(QFileInfo(path).isSymLink() ? QFileInfo(path).canonicalFilePath() : path);
    if (!QDir().mkpath(QFileInfo(path).absolutePath()) || !file.open(QIODevice::WriteOnly) ||
        file.write(contents) != contents.size() || !file.commit())
    {
      if (error)
        *error = tr("Cannot write %1: %2").arg(path, file.errorString());
      return false;
    }
  }
  if (executable)
    QFile::setPermissions(path, QFileDevice::ReadOwner | QFileDevice::WriteOwner | QFileDevice::ExeOwner |
                                    QFileDevice::ReadGroup | QFileDevice::ExeGroup |
                                    QFileDevice::ReadOther | QFileDevice::ExeOther);
  return true;
}

// Rewrites a file that other programs own too, keeping the first original.
bool rewriteSharedFile(const QString &path, const QByteArray &contents, QString *error)
{
  QByteArray existing;
  const bool exists = readFile(path, &existing);
  if (exists && existing == contents)
    return true;
  const QString backup = path + QStringLiteral(".7ziplx.bak");
  if (exists && !QFileInfo::exists(backup) && !QFile::copy(path, backup))
  {
    if (error)
      *error = tr("Cannot back up %1").arg(path);
    return false;
  }
  return writeFile(path, contents, false, error);
}

bool thunarHasSubmenus()
{
  const QString program = QStandardPaths::findExecutable(QStringLiteral("thunar"));
  if (program.isEmpty())
    return true;
  QProcess process;
  process.start(program, {QStringLiteral("--version")});
  if (!process.waitForFinished(3000))
  {
    process.kill();
    process.waitForFinished(1000);
    return false;
  }
  static const QRegularExpression version(QStringLiteral("(\\d+)\\.(\\d+)"));
  const auto match = version.match(QString::fromUtf8(process.readAllStandardOutput()));
  const int major = match.captured(1).toInt();
  return major > 4 || (major == 4 && match.captured(2).toInt() >= 18);
}

// The names of the actions that are not ours, or a null list for invalid XML.
bool foreignThunarActions(const QString &xml, QStringList *names, QString *error)
{
  QXmlStreamReader reader(xml);
  QString name, id;
  while (!reader.atEnd())
  {
    reader.readNext();
    if (reader.isStartElement() && reader.name() == QLatin1String("action"))
      name.clear(), id.clear();
    else if (reader.isStartElement() && reader.name() == QLatin1String("name"))
      name = reader.readElementText(QXmlStreamReader::IncludeChildElements);
    else if (reader.isStartElement() && reader.name() == QLatin1String("unique-id"))
      id = reader.readElementText();
    else if (reader.isEndElement() && reader.name() == QLatin1String("action") &&
             !id.trimmed().startsWith(QLatin1String(kPrefix)))
      names->append(name);
  }
  if (reader.hasError() && error)
    *error = reader.errorString();
  return !reader.hasError();
}

bool syncThunar(bool install, const QString &program, QString *error)
{
  const QString path = thunarPath();
  QByteArray existing;
  if (!readFile(path, &existing))
  {
    if (!install)
      return true;
    // A user file replaces the system-wide one, so start from that; without
    // it, "Open Terminal Here" and friends would disappear.
    for (const QString &dir : QStandardPaths::standardLocations(QStandardPaths::GenericConfigLocation))
      if (readFile(dir + QStringLiteral("/Thunar/uca.xml"), &existing))
        break;
  }
  const QString xml = QString::fromUtf8(existing);
  QStringList before, after;
  QString problem;
  if (!xml.trimmed().isEmpty() && !foreignThunarActions(xml, &before, &problem))
  {
    if (error)
      *error = tr("%1 was left alone because it is not valid XML: %2").arg(path, problem);
    return false;
  }
  const QString merged = mergedThunarActions(xml, install, program, install && thunarHasSubmenus());
  // This is the user's own file: never write a version that lost an entry.
  if (!merged.trimmed().isEmpty() && (!foreignThunarActions(merged, &after, &problem) || after != before))
  {
    if (error)
      *error = tr("%1 was left alone because its other actions could not be kept.").arg(path);
    return false;
  }
  return rewriteSharedFile(path, merged.toUtf8(), error);
}

bool syncNemoLayout(bool install, QString *error)
{
  const QString path = nemoLayoutPath();
  QByteArray existing;
  if (!readFile(path, &existing) && !install)
    return true;
  if (!existing.trimmed().isEmpty() && !QJsonDocument::fromJson(existing).isObject())
  {
    if (error)
      *error = tr("%1 was left alone because it is not valid JSON.").arg(path);
    return false;
  }
  return rewriteSharedFile(path, mergedNemoLayout(existing, install), error);
}

QString systemProbe(Manager manager)
{
  switch (manager)
  {
    case Manager::Dolphin: return QStringLiteral("kio/servicemenus/7ziplx-archive.desktop");
    case Manager::Nemo: return QStringLiteral("nemo/actions/7ziplx-extract-here.nemo_action");
    case Manager::PcmanFm: return QStringLiteral("file-manager/actions/7ziplx-menu.desktop");
    default: return QString();
  }
}

} // namespace

QVector<Action> actions()
{
  const QString extract = QStringLiteral("archive-extract");
  const QString insert = QStringLiteral("archive-insert");
  const QString check = QStringLiteral("dialog-ok");
  const auto compress = [](const char *format) {
    return QStringList{QStringLiteral("--compress"), QStringLiteral("--format"), QLatin1String(format)};
  };
  return {
      {QStringLiteral("open"), tr("Open in 7zipLX"), tr("Browse the archive"),
       QStringLiteral("7ziplx"), {}, Scope::Archives},
      {QStringLiteral("extract"), tr("Extract Files…"), tr("Choose where and how to extract"),
       extract, {QStringLiteral("--extract")}, Scope::Archives},
      {QStringLiteral("extract-here"), tr("Extract Here"), tr("Extract into this folder"),
       extract, {QStringLiteral("--extract-here")}, Scope::Archives},
      {QStringLiteral("extract-smart"), tr("Extract Here (Smart Folder)"),
       tr("Creates a folder only when the archive holds more than one item"),
       extract, {QStringLiteral("--extract-smart")}, Scope::Archives},
      {QStringLiteral("extract-to-folder"), tr("Extract to Folder"),
       tr("Extract into a folder named after the archive"),
       extract, {QStringLiteral("--extract-to-folder")}, Scope::Archives},
      {QStringLiteral("test"), tr("Test Archive"), tr("Check the archive for errors"),
       check, {QStringLiteral("--test")}, Scope::Archives},
      {QStringLiteral("verify"), tr("Verify Checksums"), tr("Check the files in the list for changes"),
       check, {QStringLiteral("--verify")}, Scope::ChecksumLists},
      {QStringLiteral("add"), tr("Add to Archive…"), tr("Choose the format and options"),
       insert, {QStringLiteral("--add")}, Scope::Anything},
      {QStringLiteral("compress-7z"), tr("Compress to 7z"), tr("Create a 7z archive"),
       insert, compress("7z"), Scope::Anything},
      {QStringLiteral("compress-zip"), tr("Compress to zip"), tr("Create a zip archive"),
       insert, compress("zip"), Scope::Anything},
      {QStringLiteral("compress-tar-gz"), tr("Compress to tar.gz"),
       tr("Create a compressed tar archive, which keeps Linux permissions"),
       insert, compress("tar.gz"), Scope::Anything},
      {QStringLiteral("hash"), tr("Show Hashes…"), tr("CRC32, MD5, SHA-1, SHA-256 and SHA-512"),
       QStringLiteral("accessories-calculator"), {QStringLiteral("--hash")}, Scope::Anything},
      {QStringLiteral("checksum"), tr("Create SHA-256 Checksum File"),
       tr("Write a checksum list that sha256sum can verify"),
       QStringLiteral("document-new"), {QStringLiteral("--checksum"), QStringLiteral("sha256")}, Scope::Anything},
  };
}

QVector<Manager> managers()
{
  return {Manager::Nautilus, Manager::Dolphin, Manager::Nemo,
          Manager::Caja,     Manager::Thunar,  Manager::PcmanFm};
}

QString managerId(Manager manager)
{
  switch (manager)
  {
    case Manager::Nautilus: return QStringLiteral("nautilus");
    case Manager::Dolphin: return QStringLiteral("dolphin");
    case Manager::Nemo: return QStringLiteral("nemo");
    case Manager::Caja: return QStringLiteral("caja");
    case Manager::Thunar: return QStringLiteral("thunar");
    case Manager::PcmanFm: return QStringLiteral("pcmanfm");
  }
  return QString();
}

QString managerName(Manager manager)
{
  switch (manager)
  {
    case Manager::Nautilus: return filesExtensionInstalled()
                                   ? tr("GNOME desktop icons (also adds a Scripts menu to Files)")
                                   : tr("GNOME Files and desktop (Scripts menu)");
    case Manager::Dolphin: return tr("Dolphin (KDE Plasma)");
    case Manager::Nemo: return tr("Nemo (Cinnamon)");
    case Manager::Caja: return tr("Caja (MATE, Scripts menu)");
    case Manager::Thunar: return tr("Thunar (Xfce)");
    case Manager::PcmanFm: return tr("PCManFM and PCManFM-Qt (LXQt)");
  }
  return QString();
}

bool isPresent(Manager manager)
{
  QStringList programs = {managerId(manager)};
  if (manager == Manager::PcmanFm)
    programs << QStringLiteral("pcmanfm-qt");
  if (manager == Manager::Dolphin)
    programs << QStringLiteral("konqueror") << QStringLiteral("krusader");
  for (const QString &program : std::as_const(programs))
    if (!QStandardPaths::findExecutable(program).isEmpty())
      return true;
  return false;
}

bool installedSystemWide(Manager manager)
{
  const QString probe = systemProbe(manager);
  if (probe.isEmpty())
    return false;
  const QString user = QStandardPaths::writableLocation(QStandardPaths::GenericDataLocation);
  for (const QString &dir : QStandardPaths::standardLocations(QStandardPaths::GenericDataLocation))
    if (dir != user && QFileInfo::exists(dir + QLatin1Char('/') + probe))
      return true;
  return false;
}

static QStringList &libraryRoots()
{
  static QStringList roots = {QStringLiteral("/usr/lib"), QStringLiteral("/usr/lib64"),
                              QStringLiteral("/usr/local/lib")};
  return roots;
}

void setLibraryRootsForTesting(const QStringList &roots) { libraryRoots() = roots; }

bool filesExtensionInstalled()
{
  const QString module = QStringLiteral("/nautilus/extensions-4/lib7ziplx-nautilus.so");
  for (const QString &root : std::as_const(libraryRoots()))
  {
    if (QFileInfo::exists(root + module))
      return true;
    for (const QString &arch : QDir(root).entryList({QStringLiteral("*-linux-*")}, QDir::Dirs))
      if (QFileInfo::exists(root + QLatin1Char('/') + arch + module))
        return true;
  }
  return false;
}

bool installedForUser(Manager manager)
{
  if (manager == Manager::Thunar)
  {
    QByteArray xml;
    return readFile(thunarPath(), &xml) && xml.contains("<unique-id>7ziplx-");
  }
  QByteArray layout;
  if (manager == Manager::Nemo && readFile(nemoLayoutPath(), &layout) && layout.contains("\"7ziplx-"))
    return true;
  const QDir dir(userDirectory(manager));
  for (const QString &name : dir.entryList(QDir::Files | QDir::Hidden))
    if (isOurs(manager, dir.filePath(name)))
      return true;
  return false;
}

QString defaultProgram()
{
  // An AppImage is mounted at a new place every time it runs.
  const QString appImage = qEnvironmentVariable("APPIMAGE");
  if (!appImage.isEmpty() && QFileInfo(appImage).isExecutable())
    return appImage;
  if (!QStandardPaths::findExecutable(QStringLiteral("7ziplx")).isEmpty())
    return QStringLiteral("7ziplx");
  return QCoreApplication::applicationFilePath();
}

QMap<QString, QByteArray> menuFiles(Manager manager, const QString &program)
{
  switch (manager)
  {
    case Manager::Nautilus:
    case Manager::Caja: return scriptFiles(program);
    case Manager::Dolphin: return dolphinFiles(program);
    case Manager::Nemo: return nemoFiles(program);
    case Manager::PcmanFm: return pcmanFiles(program);
    case Manager::Thunar: break;
  }
  return {};
}

QString userDirectory(Manager manager)
{
  const QString data = QStandardPaths::writableLocation(QStandardPaths::GenericDataLocation);
  switch (manager)
  {
    case Manager::Nautilus: return data + QStringLiteral("/nautilus/scripts/7zipLX");
    case Manager::Dolphin: return data + QStringLiteral("/kio/servicemenus");
    case Manager::Nemo: return data + QStringLiteral("/nemo/actions");
    case Manager::PcmanFm: return data + QStringLiteral("/file-manager/actions");
    case Manager::Caja: return configFile(QStringLiteral("caja/scripts/7zipLX"));
    case Manager::Thunar: return configFile(QStringLiteral("Thunar"));
  }
  return QString();
}

static bool writeMenuFiles(Manager manager, const QMap<QString, QByteArray> &files, QString *error)
{
  const QDir dir(userDirectory(manager));
  // Drop our files that are no longer wanted, or renamed in an update.
  for (const QString &name : dir.entryList(QDir::Files | QDir::Hidden))
    if (!files.contains(name) && isOurs(manager, dir.filePath(name)))
      QFile::remove(dir.filePath(name));
  // KDE ignores service menus in the home folder that are not executable.
  const bool executable = isScripts(manager) || manager == Manager::Dolphin;
  for (auto it = files.constBegin(); it != files.constEnd(); ++it)
  {
    const QString path = dir.filePath(it.key());
    // A file of the same name that the user wrote is left alone.
    if (QFileInfo::exists(path) && !isOurs(manager, path))
      continue;
    if (!writeFile(path, it.value(), executable, error))
      return false;
  }
  if (files.isEmpty() && isScripts(manager) && dir.exists() && dir.isEmpty())
    QDir().rmdir(dir.path());
  return true;
}

bool installForUser(Manager manager, QString *error, const QString &program)
{
  const QString command = program.isEmpty() ? defaultProgram() : program;
  if (manager == Manager::Thunar)
    return syncThunar(true, command, error);
  return writeMenuFiles(manager, menuFiles(manager, command), error) &&
         (manager != Manager::Nemo || syncNemoLayout(true, error));
}

bool removeForUser(Manager manager, QString *error)
{
  if (manager == Manager::Thunar)
    return syncThunar(false, QString(), error);
  return writeMenuFiles(manager, {}, error) &&
         (manager != Manager::Nemo || syncNemoLayout(false, error));
}

QString mergedThunarActions(const QString &xml, bool install, const QString &program, bool submenus)
{
  // Cut our own <action> elements out of the text, so that everything else
  // stays exactly as the user or Thunar wrote it.
  QString out = xml;
  QVector<QPair<qint64, qint64>> ranges;
  qint64 insertAt = -1;
  qint64 actionStart = -1;
  bool ours = false;
  const auto tagAt = [&xml](qint64 pos, QLatin1String tag) {
    if (!QStringView(xml).mid(pos).startsWith(tag))
      return false;
    const qint64 end = pos + tag.size();
    return end < xml.size() && (xml.at(end) == QLatin1Char('>') || xml.at(end).isSpace());
  };
  const auto after = [&xml](QLatin1String text, qint64 from) {
    const qint64 found = xml.indexOf(text, from);
    return found < 0 ? xml.size() : found + text.size();
  };
  for (qint64 pos = xml.indexOf(QLatin1Char('<')); pos >= 0; pos = xml.indexOf(QLatin1Char('<'), pos))
  {
    const QStringView rest = QStringView(xml).mid(pos);
    if (rest.startsWith(QLatin1String("<!--")))
    {
      pos = after(QLatin1String("-->"), pos);
      continue;
    }
    if (rest.startsWith(QLatin1String("<![CDATA[")))
    {
      pos = after(QLatin1String("]]>"), pos);
      continue;
    }
    if (tagAt(pos, QLatin1String("<action")))
    {
      actionStart = pos;
      ours = false;
    }
    else if (actionStart >= 0 && tagAt(pos, QLatin1String("<unique-id")))
    {
      const qint64 text = after(QLatin1String(">"), pos);
      ours = QStringView(xml).mid(text).trimmed().startsWith(QLatin1String(kPrefix));
    }
    else if (actionStart >= 0 && tagAt(pos, QLatin1String("</action")))
    {
      if (ours)
        ranges.append({actionStart, after(QLatin1String(">"), pos)});
      actionStart = -1;
    }
    else if (tagAt(pos, QLatin1String("</actions")))
    {
      insertAt = pos;
    }
    ++pos;
  }

  QString block;
  if (install)
  {
    for (const Action &action : actions())
    {
      const QStringList patterns = action.scope == Scope::Anything ? QStringList{QStringLiteral("*")}
                                                                   : suffixes(action.scope);
      QString globs;
      for (const QString &pattern : patterns)
        globs += (globs.isEmpty() ? QString() : QStringLiteral(";")) +
                 (action.scope == Scope::Anything ? QString() : QStringLiteral("*")) + pattern;
      const QString command = (QStringList{shellQuoted(program)} + action.arguments +
                               QStringList{QStringLiteral("%F")}).join(QLatin1Char(' '));
      block += QStringLiteral("<action>\n\t<icon>%1</icon>\n\t<name>%2</name>\n")
                   .arg(action.icon.toHtmlEscaped(),
                        ((submenus ? QString() : QLatin1String(kSubmenu) + QStringLiteral(": ")) + action.label)
                            .toHtmlEscaped());
      if (submenus)
        block += QStringLiteral("\t<submenu>%1</submenu>\n").arg(QLatin1String(kSubmenu));
      block += QStringLiteral("\t<unique-id>%1</unique-id>\n\t<command>%2</command>\n"
                              "\t<description>%3</description>\n\t<range></range>\n\t<patterns>%4</patterns>\n")
                   .arg(QLatin1String(kPrefix) + action.id, command.toHtmlEscaped(),
                        action.tip.toHtmlEscaped(), globs.toHtmlEscaped());
      if (action.scope == Scope::Anything)
        block += QStringLiteral("\t<directories/>\n");
      block += QStringLiteral("\t<audio-files/>\n\t<image-files/>\n\t<other-files/>\n"
                              "\t<text-files/>\n\t<video-files/>\n</action>\n");
    }
  }

  if (insertAt < 0) // no file yet, or one without any actions
    return install ? QStringLiteral("<?xml version=\"1.0\" encoding=\"UTF-8\"?>\n<actions>\n%1</actions>\n").arg(block)
                   : xml;
  out.insert(insertAt, block);
  for (auto it = ranges.crbegin(); it != ranges.crend(); ++it)
  {
    qint64 end = it->second;
    if (end < out.size() && out.at(end) == QLatin1Char('\n'))
      ++end;
    out.remove(it->first, end - it->first);
  }
  return out;
}

QByteArray mergedNemoLayout(const QByteArray &json, bool install)
{
  QJsonObject root = QJsonDocument::fromJson(json).object();
  QJsonArray kept;
  for (const QJsonValue &item : root.value(QStringLiteral("toplevel")).toArray())
    if (item.toObject().value(QStringLiteral("uuid")).toString() != QLatin1String(kSubmenu))
      kept.append(item);
  if (install)
  {
    QJsonArray children;
    Scope previous = Scope::Archives;
    for (const Action &action : actions())
    {
      if (action.scope == Scope::Anything && previous != Scope::Anything)
        children.append(QJsonObject{{QStringLiteral("uuid"), QStringLiteral("separator")},
                                    {QStringLiteral("type"), QStringLiteral("separator")}});
      previous = action.scope;
      children.append(QJsonObject{
          {QStringLiteral("uuid"), QLatin1String(kPrefix) + action.id + QStringLiteral(".nemo_action")},
          {QStringLiteral("type"), QStringLiteral("action")},
          {QStringLiteral("user-label"), action.label}});
    }
    kept.append(QJsonObject{{QStringLiteral("uuid"), QLatin1String(kSubmenu)},
                            {QStringLiteral("type"), QStringLiteral("submenu")},
                            {QStringLiteral("user-label"), QLatin1String(kSubmenu)},
                            {QStringLiteral("user-icon"), QStringLiteral("7ziplx")},
                            {QStringLiteral("children"), children}});
  }
  root.insert(QStringLiteral("toplevel"), kept);
  return QJsonDocument(root).toJson();
}

Choice choice(Manager manager)
{
  const QVariant value =
      QSettings().value(QStringLiteral("integration/menus/") + managerId(manager));
  if (!value.isValid())
    return Choice::Automatic;
  return value.toBool() ? Choice::On : Choice::Off;
}

void setChoice(Manager manager, Choice value)
{
  QSettings settings;
  const QString key = QStringLiteral("integration/menus/") + managerId(manager);
  if (value == Choice::Automatic)
    settings.remove(key);
  else
    settings.setValue(key, value == Choice::On);
}

bool sync(QStringList *errors)
{
  bool ok = true;
  const bool enabled = QSettings().value(QStringLiteral("integration/fileManagerMenus"), true).toBool();
  for (Manager manager : managers())
  {
    const Choice wanted = enabled ? choice(manager) : Choice::Off;
    QString error;
    bool done = true;
    if (wanted == Choice::Off)
    {
      if (installedForUser(manager))
        done = removeForUser(manager, &error);
    }
    else if (installedSystemWide(manager))
    {
      // The package provides the menu; a second copy would show it twice.
      done = writeMenuFiles(manager, {}, &error);
      if (done && manager == Manager::Nemo && wanted == Choice::On)
        done = syncNemoLayout(true, &error);
    }
    else if (wanted == Choice::On)
    {
      done = installForUser(manager, &error);
    }
    else if (manager == Manager::Nautilus && filesExtensionInstalled())
    {
      done = removeForUser(manager, &error);
    }
    else if (manager != Manager::Thunar && isPresent(manager))
    {
      done = writeMenuFiles(manager, menuFiles(manager, defaultProgram()), &error);
    }
    if (!done)
    {
      ok = false;
      if (errors)
        errors->append(error);
    }
  }
  return ok;
}

bool exportPackageFiles(const QString &directory, QString *error)
{
  const QMap<QString, Manager> targets = {{QStringLiteral("servicemenus"), Manager::Dolphin},
                                          {QStringLiteral("nemo-actions"), Manager::Nemo},
                                          {QStringLiteral("file-manager-actions"), Manager::PcmanFm}};
  for (auto it = targets.constBegin(); it != targets.constEnd(); ++it)
  {
    const QDir dir(directory + QLatin1Char('/') + it.key());
    const auto files = menuFiles(it.value(), QStringLiteral("7ziplx"));
    for (const QString &name : dir.entryList({QStringLiteral("7ziplx-*")}, QDir::Files))
      if (!files.contains(name))
        QFile::remove(dir.filePath(name));
    for (auto file = files.constBegin(); file != files.constEnd(); ++file)
      if (!writeFile(dir.filePath(file.key()), file.value(), false, error))
        return false;
  }
  return true;
}

} // namespace FileManagerMenus
