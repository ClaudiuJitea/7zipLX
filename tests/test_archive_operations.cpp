#include <QtTest/QtTest>

#include <QDir>
#include <QDirIterator>
#include <QFile>
#include <QFileInfo>
#include <QQueue>
#include <QTemporaryDir>

#include <functional>

#include "backend/ArchiveSession.h"
#include "backend/ArchiveTypes.h"
#include "backend/ArchiveWriteBack.h"
#include "backend/ChecksumFile.h"
#include "backend/CompressOperation.h"
#include "backend/ExtractArchive.h"
#include "backend/HashOperation.h"
#include "backend/LocalFileOperation.h"
#include "backend/ProgressState.h"
#include "backend/PromptDispatcher.h"
#include "backend/SevenZipEngine.h"
#include "backend/ShellCommand.h"

class FakePromptDispatcher final : public PromptDispatcher
{
public:
  QString password;
  QQueue<OverwriteAnswer> overwriteAnswers;
  int passwordCalls = 0;
  int overwriteCalls = 0;
  int errorCalls = 0;
  QStringList errors;

  bool askPassword(QString *passwordOut, bool *ok, const QString &) override
  {
    ++passwordCalls;
    if (password.isEmpty())
    {
      if (ok)
        *ok = false;
      return false;
    }
    if (passwordOut)
      *passwordOut = password;
    if (ok)
      *ok = true;
    return true;
  }

  OverwriteAnswer askOverwrite(const OverwriteInfo &) override
  {
    ++overwriteCalls;
    if (overwriteAnswers.isEmpty())
      return OverwriteAnswer::Cancel;
    return overwriteAnswers.dequeue();
  }

  void showError(const QString &, const QString &text) override
  {
    ++errorCalls;
    errors << text;
  }
};

static bool writeFile(const QString &path, const QByteArray &contents)
{
  QDir().mkpath(QFileInfo(path).absolutePath());
  QFile file(path);
  if (!file.open(QIODevice::WriteOnly | QIODevice::Truncate))
    return false;
  return file.write(contents) == contents.size();
}

static QByteArray readFile(const QString &path)
{
  QFile file(path);
  if (!file.open(QIODevice::ReadOnly))
    return {};
  return file.readAll();
}

static QString formatNameForExtension(const QString &extension)
{
  if (extension == QLatin1String("gz"))
    return QStringLiteral("gzip");
  return extension;
}

class ArchiveOperationsTest : public QObject
{
  Q_OBJECT

private slots:
  void initTestCase();
  void cleanupTestCase();

  void createAndExtract();
  void passwordHandling();
  void overwriteConflict();
  void cancelOnOverwrite();
  void nestedWriteBack();
  void singleFileCompressorRebuild();
  void pathTraversalIsContained();
  void relativeLinksStayInside();
  void streamedArchiveHash();
  void localCopyAndMove();
  void quickArchiveNaming_data();
  void quickArchiveNaming();
  void quickArchiveNoSelection();
  void quickCompressRoundTrip();
  void quickCompressUpdatesExisting();
  void archiveTypesAndFolderNames_data();
  void archiveTypesAndFolderNames();
  void splitAndCombineStream();
  void shellCommandSplitting();
  void damagedArchiveFailsTest_data();
  void damagedArchiveFailsTest();
  void truncatedArchiveFailsTest();
  void wrongPasswordIsReported();
  void unreadableFileIsSkipped_data();
  void unreadableFileIsSkipped();
  void tarballRoundTrip_data();
  void tarballRoundTrip();
  void tarballUpdateKeepsOldItems();
  void tarballKeepsSymlinks();
  void linkLoopsAreStoredAsLinks();
  void smartExtraction();
  void archiveKinds();
  void archiveVolumeSets();
  void checksumFiles();
  void checksumFileFormats();

private:
  QString makeArchive(const QString &name, const QStringList &sourcePaths,
                      const QString &format, const QString &password = QString(),
                      bool encryptHeaders = false);
  QString extractOne(ArchiveSession &session, int index, QTemporaryDir &dir,
                     const QString &password = QString());
  QString testDir() const;

  QTemporaryDir m_root;
  FakePromptDispatcher m_prompts;
};

QString ArchiveOperationsTest::testDir() const
{
  static int counter = 0;
  const QString dir = m_root.path() + QStringLiteral("/t%1").arg(++counter);
  QDir().mkpath(dir);
  return dir;
}

void ArchiveOperationsTest::initTestCase()
{
  QVERIFY2(m_root.isValid(), "Cannot create the test root");
  QString error;
  QVERIFY2(SevenZipEngine::instance().initialize(&error), qPrintable(error));
}

void ArchiveOperationsTest::cleanupTestCase()
{
  SevenZipEngine::instance().shutdown();
}

QString ArchiveOperationsTest::makeArchive(const QString &name, const QStringList &sourcePaths,
                                           const QString &format, const QString &password,
                                           bool encryptHeaders)
{
  const QString archivePath = m_root.path() + QLatin1Char('/') + name;
  if (QFileInfo::exists(archivePath))
    QFile::remove(archivePath);
  CompressOptions options;
  options.archivePath = archivePath;
  options.formatIndex = SevenZipEngine::instance().formatIndex(formatNameForExtension(format));
  options.password = password;
  options.encryptHeaders = encryptHeaders;
  options.level = 1;
  const OperationResult result = compressFiles(sourcePaths, options, nullptr, &m_prompts);
  if (!result.ok)
    qWarning("Cannot create %s: %s", qPrintable(archivePath), qPrintable(result.error));
  return result.ok ? archivePath : QString();
}

QString ArchiveOperationsTest::extractOne(ArchiveSession &session, int index, QTemporaryDir &dir,
                                          const QString &password)
{
  ExtractOptions options;
  options.outputDir = dir.path();
  options.pathMode = 2;
  options.overwriteMode = 1;
  options.password = password.isEmpty() ? session.password() : password;
  const OperationResult result = session.extract({index}, options, nullptr, &m_prompts);
  if (!result.ok)
    return {};
  QDirIterator it(dir.path(), QDir::Files, QDirIterator::Subdirectories);
  return it.hasNext() ? it.next() : QString();
}

void ArchiveOperationsTest::createAndExtract()
{
  for (const QString &format : {QStringLiteral("7z"), QStringLiteral("zip")})
  {
    const QString source = testDir();
    QVERIFY(writeFile(source + QStringLiteral("/alpha.txt"), "alpha"));
    QVERIFY(writeFile(source + QStringLiteral("/nested/beta.txt"), "beta"));

    const QString archive = makeArchive(QStringLiteral("roundtrip.") + format, {source}, format);
    QVERIFY2(!archive.isEmpty(), qPrintable(format));

    ArchiveSession session;
    QString error;
    QVERIFY2(session.open(archive, QString(), nullptr, &m_prompts, &error), qPrintable(error));
    QVERIFY(session.itemCount() >= 1);

    const QString output = testDir();
    ExtractOptions options;
    options.outputDir = output;
    options.pathMode = 0;
    options.overwriteMode = 1;
    options.password = session.password();
    const OperationResult result = session.extract({}, options, nullptr, &m_prompts);
    QVERIFY2(result.ok, qPrintable(result.error));
    QDirIterator extracted(output, QDir::Files, QDirIterator::Subdirectories);
    QString alphaPath;
    QString betaPath;
    while (extracted.hasNext())
    {
      const QString path = extracted.next();
      if (path.endsWith(QStringLiteral("/alpha.txt")))
        alphaPath = path;
      else if (path.endsWith(QStringLiteral("/nested/beta.txt")))
        betaPath = path;
    }
    QVERIFY(!alphaPath.isEmpty());
    QVERIFY(!betaPath.isEmpty());
    QCOMPARE(readFile(alphaPath), QByteArray("alpha"));
    QCOMPARE(readFile(betaPath), QByteArray("beta"));
    session.close();
  }
}

void ArchiveOperationsTest::passwordHandling()
{
  const QString source = testDir();
  QVERIFY(writeFile(source + QStringLiteral("/secret.txt"), "classified"));
  const QString archive = makeArchive(QStringLiteral("secret.7z"), {source},
                                      QStringLiteral("7z"), QStringLiteral("s3cret"), true);
  QVERIFY(!archive.isEmpty());

  ArchiveSession wrong;
  QString error;
  QVERIFY(!wrong.open(archive, QString(), nullptr, &m_prompts, &error, QStringLiteral("wrong")));

  ArchiveSession prompted;
  m_prompts.password = QStringLiteral("s3cret");
  const int before = m_prompts.passwordCalls;
  QVERIFY2(prompted.open(archive, QString(), nullptr, &m_prompts, &error), qPrintable(error));
  QVERIFY(m_prompts.passwordCalls > before);

  QTemporaryDir out;
  const QString file = extractOne(prompted, 0, out);
  QVERIFY(!file.isEmpty());
  QCOMPARE(readFile(file), QByteArray("classified"));

  QStringList lines;
  const OperationResult hashed = prompted.hashItems({}, {QStringLiteral("SHA256")}, &lines,
                                                    nullptr, &m_prompts);
  QVERIFY2(hashed.ok, qPrintable(hashed.error));
  QVERIFY(!lines.isEmpty());
}

void ArchiveOperationsTest::overwriteConflict()
{
  const QString source = testDir();
  QVERIFY(writeFile(source + QStringLiteral("/file.txt"), "archive"));
  const QString archive = makeArchive(QStringLiteral("overwrite.zip"), {source + QStringLiteral("/file.txt")},
                                      QStringLiteral("zip"));
  QVERIFY(!archive.isEmpty());

  ArchiveSession session;
  QString error;
  QVERIFY2(session.open(archive, QString(), nullptr, &m_prompts, &error), qPrintable(error));

  const QString output = testDir();
  QVERIFY(writeFile(output + QStringLiteral("/file.txt"), "local"));

  ExtractOptions options;
  options.outputDir = output;
  options.pathMode = 2;
  options.overwriteMode = 0;

  m_prompts.overwriteAnswers.enqueue(OverwriteAnswer::No);
  OperationResult result = session.extract({0}, options, nullptr, &m_prompts);
  QVERIFY2(result.ok, qPrintable(result.error));
  QCOMPARE(m_prompts.overwriteCalls, 1);
  QCOMPARE(readFile(output + QStringLiteral("/file.txt")), QByteArray("local"));

  m_prompts.overwriteAnswers.enqueue(OverwriteAnswer::Yes);
  result = session.extract({0}, options, nullptr, &m_prompts);
  QVERIFY2(result.ok, qPrintable(result.error));
  QCOMPARE(m_prompts.overwriteCalls, 2);
  QCOMPARE(readFile(output + QStringLiteral("/file.txt")), QByteArray("archive"));
}

void ArchiveOperationsTest::cancelOnOverwrite()
{
  const QString source = testDir();
  QVERIFY(writeFile(source + QStringLiteral("/cancel.txt"), "archive"));
  const QString archive = makeArchive(QStringLiteral("cancel.zip"),
                                      {source + QStringLiteral("/cancel.txt")}, QStringLiteral("zip"));
  QVERIFY(!archive.isEmpty());

  ArchiveSession session;
  QString error;
  QVERIFY2(session.open(archive, QString(), nullptr, &m_prompts, &error), qPrintable(error));

  const QString output = testDir();
  QVERIFY(writeFile(output + QStringLiteral("/cancel.txt"), "keep me"));

  ExtractOptions options;
  options.outputDir = output;
  options.pathMode = 2;
  options.overwriteMode = 0;
  m_prompts.overwriteAnswers.enqueue(OverwriteAnswer::Cancel);
  const OperationResult result = session.extract({0}, options, nullptr, &m_prompts);
  QVERIFY(result.canceled || !result.ok);
  QCOMPARE(readFile(output + QStringLiteral("/cancel.txt")), QByteArray("keep me"));
}

void ArchiveOperationsTest::nestedWriteBack()
{
  // inner.zip contains old.txt = "old"; outer.7z contains inner.zip.
  const QString innerSource = testDir();
  QVERIFY(writeFile(innerSource + QStringLiteral("/old.txt"), "old"));
  const QString innerArchive = makeArchive(QStringLiteral("inner.zip"),
                                           {innerSource + QStringLiteral("/old.txt")},
                                           QStringLiteral("zip"));
  QVERIFY(!innerArchive.isEmpty());

  const QString outerArchive = makeArchive(QStringLiteral("outer.7z"), {innerArchive},
                                           QStringLiteral("7z"));
  QVERIFY(!outerArchive.isEmpty());

  // Pull the nested archive out, replace its payload, then put it back.
  ArchiveSession outer;
  QString error;
  QVERIFY2(outer.open(outerArchive, QString(), nullptr, &m_prompts, &error), qPrintable(error));
  QVERIFY(outer.itemCount() >= 1);
  QTemporaryDir outerOut;
  const QString nestedFile = extractOne(outer, 0, outerOut);
  QVERIFY(!nestedFile.isEmpty());
  outer.close();

  const QString replacementDir = testDir();
  QVERIFY(writeFile(replacementDir + QStringLiteral("/old.txt"), "new"));
  OperationResult replaced = replaceArchiveEntry(nestedFile, QString(), 
                                                 replacementDir + QStringLiteral("/old.txt"),
                                                 QStringLiteral("zip"), QString(), nullptr, &m_prompts);
  QVERIFY2(replaced.ok, qPrintable(replaced.error));

  replaced = replaceArchiveEntry(outerArchive, QString(), nestedFile, QStringLiteral("7z"),
                                 QString(), nullptr, &m_prompts);
  QVERIFY2(replaced.ok, qPrintable(replaced.error));

  // Verify the write-back through the public archive API.
  ArchiveSession checkOuter;
  QVERIFY2(checkOuter.open(outerArchive, QString(), nullptr, &m_prompts, &error), qPrintable(error));
  QTemporaryDir checkOut;
  const QString checkNested = extractOne(checkOuter, 0, checkOut);
  QVERIFY(!checkNested.isEmpty());
  checkOuter.close();

  ArchiveSession checkInner;
  QVERIFY2(checkInner.open(checkNested, QString(), nullptr, &m_prompts, &error), qPrintable(error));
  QTemporaryDir checkInnerOut;
  const QString payload = extractOne(checkInner, 0, checkInnerOut);
  QVERIFY(!payload.isEmpty());
  QCOMPARE(readFile(payload), QByteArray("new"));
}

void ArchiveOperationsTest::singleFileCompressorRebuild()
{
  const QString source = testDir();
  QVERIFY(writeFile(source + QStringLiteral("/payload.txt"), "old payload"));
  const QString archive = makeArchive(QStringLiteral("payload.txt.gz"),
                                      {source + QStringLiteral("/payload.txt")},
                                      QStringLiteral("gz"));
  QVERIFY(!archive.isEmpty());

  const QString replacementDir = testDir();
  QVERIFY(writeFile(replacementDir + QStringLiteral("/payload.txt"), "new payload"));
  const OperationResult result = replaceArchiveEntry(
      archive, QString(), replacementDir + QStringLiteral("/payload.txt"), QStringLiteral("gzip"),
      QString(), nullptr, &m_prompts);
  QVERIFY2(result.ok, qPrintable(result.error));
  QVERIFY(QFileInfo(archive).size() > 0);

  ArchiveSession session;
  QString error;
  QVERIFY2(session.open(archive, QString(), nullptr, &m_prompts, &error), qPrintable(error));
  QTemporaryDir out;
  const QString payload = extractOne(session, 0, out);
  QVERIFY(!payload.isEmpty());
  QCOMPARE(readFile(payload), QByteArray("new payload"));
}

namespace {

void tarWriteOctal(char *field, size_t size, quint64 value)
{
  const QByteArray digits = QByteArray::number(value, 8).rightJustified(int(size - 1), '0');
  memcpy(field, digits.constData(), size - 1);
  field[size - 1] = '\0';
}

void tarWriteEntry(QByteArray *out, const QByteArray &name, const QByteArray &linkName,
                   char type, const QByteArray &contents)
{
  QByteArray header(512, '\0');
  memcpy(header.data(), name.constData(), qMin<qsizetype>(name.size(), 100));
  tarWriteOctal(header.data() + 100, 8, 0644);
  tarWriteOctal(header.data() + 108, 8, 0);
  tarWriteOctal(header.data() + 116, 8, 0);
  tarWriteOctal(header.data() + 124, 12, quint64(contents.size()));
  tarWriteOctal(header.data() + 136, 12, 0);
  header[156] = type;
  memcpy(header.data() + 157, linkName.constData(), qMin<qsizetype>(linkName.size(), 100));
  memcpy(header.data() + 257, "ustar", 5);
  memcpy(header.data() + 263, "00", 2);
  memset(header.data() + 148, ' ', 8);
  unsigned sum = 0;
  for (char c : header)
    sum += static_cast<unsigned char>(c);
  const QByteArray checksum = QByteArray::number(sum, 8).rightJustified(6, '0') + '\0';
  memcpy(header.data() + 148, checksum.constData(), 7);
  out->append(header);
  out->append(contents);
  const int pad = (512 - (contents.size() % 512)) % 512;
  out->append(QByteArray(pad, '\0'));
}

} // namespace

void ArchiveOperationsTest::pathTraversalIsContained()
{
  const QString base = testDir();
  const QString tarPath = base + QStringLiteral("/traversal.tar");
  const QString absoluteTarget =
      QDir::tempPath() + QStringLiteral("/7ziplx-path-traversal-%1").arg(QCoreApplication::applicationPid());
  QFile::remove(absoluteTarget);

  QByteArray tar;
  tarWriteEntry(&tar, "../../escape.txt", {}, '0', "escaped");
  tarWriteEntry(&tar, QFile::encodeName(absoluteTarget), {}, '0', "absolute");
  tarWriteEntry(&tar, "link-to-passwd", "/etc/passwd", '2', {});
  tar.append(QByteArray(1024, '\0'));
  QVERIFY(writeFile(tarPath, tar));

  const QString output = base + QStringLiteral("/out");
  QDir().mkpath(output);
  ArchiveSession session;
  QString error;
  QVERIFY2(session.open(tarPath, QStringLiteral("tar"), nullptr, &m_prompts, &error), qPrintable(error));
  ExtractOptions options;
  options.outputDir = output;
  options.pathMode = 0;
  options.overwriteMode = 1;
  const OperationResult result = session.extract({}, options, nullptr, &m_prompts);
  QVERIFY2(result.ok, qPrintable(result.error));

  // Nothing may be written outside the output directory.
  QVERIFY(!QFileInfo::exists(base + QStringLiteral("/escape.txt")));
  QVERIFY(!QFileInfo::exists(absoluteTarget));
  const QString canonicalOut = QFileInfo(output).canonicalFilePath();
  QDirIterator it(output, QDir::AllEntries | QDir::NoDotAndDotDot | QDir::System | QDir::Hidden,
                  QDirIterator::Subdirectories);
  while (it.hasNext())
  {
    const QString path = it.next();
    const QFileInfo info(path);
    if (info.isSymLink())
    {
      const QString target = info.symLinkTarget();
      const QString resolved = QFileInfo(target).isAbsolute()
          ? target
          : info.absolutePath() + QLatin1Char('/') + target;
      const QString lexical = QDir::cleanPath(QFileInfo(resolved).absoluteFilePath());
      QVERIFY2(lexical.startsWith(canonicalOut + QLatin1Char('/')),
               qPrintable(QStringLiteral("symlink escapes output: %1 -> %2").arg(path, target)));
      const QString canonical = QFileInfo(resolved).canonicalFilePath();
      QVERIFY2(canonical.isEmpty() || canonical.startsWith(canonicalOut + QLatin1Char('/')),
               qPrintable(QStringLiteral("symlink target escapes output: %1 -> %2").arg(path, target)));
    }
    const QString canonical = info.canonicalFilePath();
    if (!canonical.isEmpty())
      QVERIFY2(canonical.startsWith(canonicalOut + QLatin1Char('/')),
               qPrintable(QStringLiteral("entry escapes output: %1").arg(path)));
  }
  QFile::remove(absoluteTarget);
}

void ArchiveOperationsTest::relativeLinksStayInside()
{
  const QString base = testDir();
  const QString output = base + QStringLiteral("/out");
  QVERIFY(QDir().mkpath(output));
  QVERIFY(writeFile(base + QStringLiteral("/secret/key.txt"), "secret"));
  const auto extract = [&](const QString &name, const std::function<void(QByteArray *)> &fill) {
    QByteArray tar;
    fill(&tar);
    tar.append(QByteArray(1024, '\0'));
    writeFile(base + QLatin1Char('/') + name, tar);
    ArchiveExtractOptions options;
    options.outputDir = output;
    options.overwriteMode = 1;
    return extractArchiveFile(base + QLatin1Char('/') + name, options, nullptr, &m_prompts);
  };
  const auto linked = [&](const char *path) {
    return QFileInfo(output + QLatin1Char('/') + QLatin1String(path)).isSymLink();
  };

  // What ordinary Linux archives contain.
  const OperationResult good = extract(QStringLiteral("good.tar"), [](QByteArray *tar) {
    tarWriteEntry(tar, "app/lib/tool.sh", {}, '0', "tool");
    tarWriteEntry(tar, "app/bin/tool", "../lib/tool.sh", '2', {});
    tarWriteEntry(tar, "app/a/b/c/lib", "../../../lib", '2', {});
  });
  QVERIFY2(good.ok, qPrintable(good.error));
  QCOMPARE(readFile(output + QStringLiteral("/app/bin/tool")), QByteArray("tool"));
  QCOMPARE(readFile(output + QStringLiteral("/app/a/b/c/lib/tool.sh")), QByteArray("tool"));

  // Targets outside the output folder, directly or by way of a link that an
  // earlier archive left behind.
  const OperationResult bad = extract(QStringLiteral("bad.tar"), [](QByteArray *tar) {
    tarWriteEntry(tar, "up", "../secret", '2', {});
    tarWriteEntry(tar, "app/up2", "../../secret", '2', {});
    tarWriteEntry(tar, "app/dots", "lib/../../../secret", '2', {});
    tarWriteEntry(tar, "app/absolute", "/etc", '2', {});
    tarWriteEntry(tar, "app/a/b/c/lib/hop", "../../../../secret", '2', {});
    tarWriteEntry(tar, "app/a/b/hop2", "c/lib/tool.sh", '2', {});
  });
  QVERIFY(!bad.ok); // and says so
  for (const char *path : {"up", "app/up2", "app/dots", "app/lib/hop", "app/a/b/hop2"})
    QVERIFY2(!linked(path), path);
  const QString canonicalOut = QFileInfo(output).canonicalFilePath() + QLatin1Char('/');
  QDirIterator it(output, QDir::AllEntries | QDir::NoDotAndDotDot | QDir::System | QDir::Hidden,
                  QDirIterator::Subdirectories);
  while (it.hasNext())
  {
    const QFileInfo info(it.next());
    if (info.isSymLink() && info.exists())
      QVERIFY2((info.canonicalFilePath() + QLatin1Char('/')).startsWith(canonicalOut), qPrintable(info.filePath()));
  }
  QCOMPARE(readFile(base + QStringLiteral("/secret/key.txt")), QByteArray("secret"));
}

void ArchiveOperationsTest::streamedArchiveHash()
{
  const QString source = testDir();
  QVERIFY(writeFile(source + QStringLiteral("/one.txt"), "hello"));
  QVERIFY(writeFile(source + QStringLiteral("/two.txt"), "world"));
  const QString archive = makeArchive(QStringLiteral("hash.7z"),
                                      {source + QStringLiteral("/one.txt"),
                                       source + QStringLiteral("/two.txt")},
                                      QStringLiteral("7z"));
  QVERIFY(!archive.isEmpty());

  ArchiveSession session;
  QString error;
  QVERIFY2(session.open(archive, QString(), nullptr, &m_prompts, &error), qPrintable(error));
  QStringList streamedLines;
  const OperationResult streamed = session.hashItems({}, {QStringLiteral("SHA256")},
                                                     &streamedLines, nullptr, &m_prompts);
  QVERIFY2(streamed.ok, qPrintable(streamed.error));
  QVERIFY(!streamedLines.isEmpty());

  QTemporaryDir out;
  ExtractOptions options;
  options.outputDir = out.path();
  options.pathMode = 0;
  options.overwriteMode = 1;
  QVERIFY2(session.extract({}, options, nullptr, &m_prompts).ok, "extract for reference hash");
  session.close();

  QStringList files;
  QDirIterator it(out.path(), QDir::Files, QDirIterator::Subdirectories);
  while (it.hasNext())
    files << it.next();
  HashOptions hashOptions;
  hashOptions.methods << QStringLiteral("SHA256");
  const HashResult reference = hashFiles(files, hashOptions, nullptr, &m_prompts);
  QVERIFY2(reference.operation.ok, qPrintable(reference.operation.error));

  auto digestLine = [](const QStringList &lines) {
    for (const QString &line : lines)
      if (line.startsWith(QStringLiteral("SHA256: ")))
        return line;
    return QString();
  };
  QCOMPARE(digestLine(streamedLines), digestLine(reference.lines));
}

void ArchiveOperationsTest::localCopyAndMove()
{
  const QString source = testDir();
  QVERIFY(writeFile(source + QStringLiteral("/one.txt"), "one"));
  QVERIFY(writeFile(source + QStringLiteral("/nested/two.txt"), "two"));

  const QString copied = testDir();
  const OperationResult copy = copyLocalItems({source}, copied, false, nullptr, &m_prompts);
  QVERIFY2(copy.ok, qPrintable(copy.error));
  QVERIFY(QFileInfo::exists(copied + QStringLiteral("/") + QFileInfo(source).fileName() +
                            QStringLiteral("/one.txt")));
  QVERIFY(QFileInfo::exists(copied + QStringLiteral("/") + QFileInfo(source).fileName() +
                            QStringLiteral("/nested/two.txt")));

  const QString moved = testDir();
  const OperationResult move = copyLocalItems({source}, moved, true, nullptr, &m_prompts);
  QVERIFY2(move.ok, qPrintable(move.error));
  QVERIFY(!QFileInfo::exists(source));
  QVERIFY(QFileInfo::exists(moved + QStringLiteral("/") + QFileInfo(source).fileName() +
                            QStringLiteral("/one.txt")));
}

static QStringList archiveItemNames(const QString &archive, PromptDispatcher *prompts)
{
  ArchiveSession session;
  QString error;
  if (!session.open(archive, QString(), nullptr, prompts, &error))
    return {QStringLiteral("<open failed: %1>").arg(error)};
  QStringList names;
  for (int i = 0; i < session.itemCount(); ++i)
    names << session.item(i).name;
  names.sort();
  return names;
}

void ArchiveOperationsTest::quickArchiveNaming_data()
{
  QTest::addColumn<QStringList>("relativeInputs");
  QTest::addColumn<QString>("extension");
  QTest::addColumn<QString>("expectedName");

  QTest::newRow("file") << QStringList{QStringLiteral("report.txt")} << QStringLiteral("7z")
                        << QStringLiteral("report.7z");
  QTest::newRow("last extension only")
      << QStringList{QStringLiteral("7ziplx_0.5.0-1_amd64.deb")} << QStringLiteral("zip")
      << QStringLiteral("7ziplx_0.5.0-1_amd64.zip");
  QTest::newRow("double extension") << QStringList{QStringLiteral("data.tar.gz")}
                                    << QStringLiteral("7z") << QStringLiteral("data.tar.7z");
  QTest::newRow("dot file") << QStringList{QStringLiteral(".profile")} << QStringLiteral("7z")
                            << QStringLiteral(".profile.7z");
  QTest::newRow("folder keeps dots") << QStringList{QStringLiteral("lib.d")}
                                     << QStringLiteral("7z") << QStringLiteral("lib.d.7z");
  QTest::newRow("several items use the folder name")
      << QStringList{QStringLiteral("report.txt"), QStringLiteral("lib.d")}
      << QStringLiteral("zip") << QStringLiteral("work.zip");
}

void ArchiveOperationsTest::quickArchiveNaming()
{
  QFETCH(QStringList, relativeInputs);
  QFETCH(QString, extension);
  QFETCH(QString, expectedName);

  const QString work = testDir() + QStringLiteral("/work");
  QVERIFY(writeFile(work + QStringLiteral("/report.txt"), "r"));
  QVERIFY(writeFile(work + QStringLiteral("/7ziplx_0.5.0-1_amd64.deb"), "d"));
  QVERIFY(writeFile(work + QStringLiteral("/data.tar.gz"), "g"));
  QVERIFY(writeFile(work + QStringLiteral("/.profile"), "p"));
  QVERIFY(writeFile(work + QStringLiteral("/lib.d/inner.txt"), "i"));

  QStringList inputs;
  for (const QString &name : relativeInputs)
    inputs << work + QLatin1Char('/') + name;
  const QuickArchiveTarget target = quickArchiveTarget(inputs, work, extension);
  QCOMPARE(target.archivePath, work + QLatin1Char('/') + expectedName);
  QCOMPARE(target.inputs, inputs);
}

void ArchiveOperationsTest::quickArchiveNoSelection()
{
  const QString parent = testDir();
  const QString work = parent + QStringLiteral("/project");
  QVERIFY(writeFile(work + QStringLiteral("/a.txt"), "a"));
  const QuickArchiveTarget target = quickArchiveTarget({}, work, QStringLiteral("7z"));
  QCOMPARE(target.inputs, QStringList{work});
  QCOMPARE(target.archivePath, parent + QStringLiteral("/project.7z"));
  QCOMPARE(target.baseName, QStringLiteral("project"));
}

void ArchiveOperationsTest::quickCompressRoundTrip()
{
  for (const QString &format : {QStringLiteral("7z"), QStringLiteral("zip")})
  {
    const QString work = testDir() + QStringLiteral("/batch");
    QVERIFY(writeFile(work + QStringLiteral("/one.txt"), "one"));
    QVERIFY(writeFile(work + QStringLiteral("/two.bin"), QByteArray(4096, 'x')));
    QVERIFY(writeFile(work + QStringLiteral("/folder/three.txt"), "three"));

    // A single selected file becomes <name>.<ext> holding just that file.
    const QuickArchiveTarget single =
        quickArchiveTarget({work + QStringLiteral("/one.txt")}, work, format);
    CompressOptions options;
    options.archivePath = single.archivePath;
    options.formatIndex = SevenZipEngine::instance().formatIndex(format);
    OperationResult result = compressFiles(single.inputs, options, nullptr, &m_prompts);
    QVERIFY2(result.ok, qPrintable(result.error));
    QCOMPARE(QFileInfo(single.archivePath).fileName(), QStringLiteral("one.") + format);
    QCOMPARE(archiveItemNames(single.archivePath, &m_prompts), QStringList{QStringLiteral("one.txt")});

    // Several selected items all go into <folder>.<ext>.
    const QuickArchiveTarget several = quickArchiveTarget(
        {work + QStringLiteral("/one.txt"), work + QStringLiteral("/two.bin"),
         work + QStringLiteral("/folder")},
        work, format);
    options.archivePath = several.archivePath;
    result = compressFiles(several.inputs, options, nullptr, &m_prompts);
    QVERIFY2(result.ok, qPrintable(result.error));
    QCOMPARE(QFileInfo(several.archivePath).fileName(), QStringLiteral("batch.") + format);
    const QStringList expected = {QStringLiteral("folder"), QStringLiteral("one.txt"),
                                  QStringLiteral("two.bin")};
    QCOMPARE(archiveItemNames(several.archivePath, &m_prompts), expected);
  }
}

void ArchiveOperationsTest::quickCompressUpdatesExisting()
{
  // The quick action's prompt says it adds to an existing archive; make sure
  // that is what the engine does (old items kept, new ones added).
  const QString work = testDir();
  QVERIFY(writeFile(work + QStringLiteral("/old.txt"), "old"));
  QVERIFY(writeFile(work + QStringLiteral("/new.txt"), "new"));
  CompressOptions options;
  options.archivePath = work + QStringLiteral("/bundle.7z");
  options.formatIndex = SevenZipEngine::instance().formatIndex(QStringLiteral("7z"));
  OperationResult result =
      compressFiles({work + QStringLiteral("/old.txt")}, options, nullptr, &m_prompts);
  QVERIFY2(result.ok, qPrintable(result.error));
  result = compressFiles({work + QStringLiteral("/new.txt")}, options, nullptr, &m_prompts);
  QVERIFY2(result.ok, qPrintable(result.error));
  const QStringList expected = {QStringLiteral("new.txt"), QStringLiteral("old.txt")};
  QCOMPARE(archiveItemNames(options.archivePath, &m_prompts), expected);
}

void ArchiveOperationsTest::archiveTypesAndFolderNames_data()
{
  QTest::addColumn<QString>("name");
  QTest::addColumn<bool>("archive");
  QTest::addColumn<QString>("folder");
  QTest::newRow("7z") << "photos.7z" << true << "photos";
  QTest::newRow("tar.gz") << "backup.tar.gz" << true << "backup";
  QTest::newRow("tgz upper") << "BACKUP.TGZ" << true << "BACKUP";
  QTest::newRow("deb") << "7ziplx_0.5.0-1_amd64.deb" << true << "7ziplx_0.5.0-1_amd64";
  QTest::newRow("rpm") << "tool-1.2.x86_64.rpm" << true << "tool-1.2.x86_64";
  QTest::newRow("jar") << "app.jar" << true << "app";
  QTest::newRow("split 7z") << "disk.7z.001" << true << "disk";
  QTest::newRow("rar parts") << "movie.part1.rar" << true << "movie";
  QTest::newRow("dots kept") << "report.v2.zip" << true << "report.v2";
  QTest::newRow("tar.zst") << "src.tar.zst" << true << "src";
  QTest::newRow("text") << "notes.txt" << false << "notes.txt";
  QTest::newRow("exe") << "setup.exe" << false << "setup.exe";
  QTest::newRow("docx") << "letter.docx" << false << "letter.docx";
  QTest::newRow("no ext") << "README" << false << "README";
}

void ArchiveOperationsTest::archiveTypesAndFolderNames()
{
  QFETCH(QString, name);
  QFETCH(bool, archive);
  QFETCH(QString, folder);
  QCOMPARE(isArchiveFileName(name), archive);
  if (archive)
    QCOMPARE(archiveFolderName(QStringLiteral("/data/") + name), folder);
}

void ArchiveOperationsTest::splitAndCombineStream()
{
  const QString dir = testDir();
  QByteArray data;
  for (int i = 0; i < 2500000; ++i)
    data.append(char(i * 7));
  const QString source = dir + QStringLiteral("/blob.bin");
  QVERIFY(writeFile(source, data));
  QCOMPARE(splitVolumeCount(data.size(), 1 << 20), 3);
  QCOMPARE(splitVolumeCount(0, 1 << 20), 1);

  OperationResult split = splitFile(source, 1 << 20, nullptr);
  QVERIFY2(split.ok, qPrintable(split.error));
  QCOMPARE(split.files, quint64(3));
  QCOMPARE(QFileInfo(splitVolumeName(source, 1)).size(), qint64(1 << 20));
  QCOMPARE(QFileInfo(splitVolumeName(source, 3)).size(), qint64(2500000 - 2 * (1 << 20)));

  // Existing volumes are never overwritten.
  split = splitFile(source, 1 << 20, nullptr);
  QVERIFY(!split.ok);
  QVERIFY(split.error.contains(QStringLiteral("already exists")));

  const QString joined = dir + QStringLiteral("/joined.bin");
  OperationResult combined = combineFiles(splitVolumeName(source, 1), joined, nullptr);
  QVERIFY2(combined.ok, qPrintable(combined.error));
  QCOMPARE(readFile(joined), data);

  // The output cannot replace an existing file or one of the volumes.
  combined = combineFiles(splitVolumeName(source, 1), joined, nullptr);
  QVERIFY(!combined.ok);
  combined = combineFiles(splitVolumeName(source, 1), splitVolumeName(source, 2), nullptr);
  QVERIFY(!combined.ok);
  QCOMPARE(QFileInfo(splitVolumeName(source, 2)).size(), qint64(1 << 20));

  // Canceling removes the partial output.
  ProgressState canceled;
  canceled.cancel();
  const QString partial = dir + QStringLiteral("/partial.bin");
  combined = combineFiles(splitVolumeName(source, 1), partial, &canceled);
  QVERIFY(!combined.ok);
  QVERIFY(combined.canceled);
  QVERIFY(!QFileInfo::exists(partial));
}

void ArchiveOperationsTest::shellCommandSplitting()
{
  QCOMPARE(splitShellCommand(QStringLiteral("xdg-open")), QStringList{QStringLiteral("xdg-open")});
  QCOMPARE(splitShellCommand(QStringLiteral("  code   --wait ")),
           (QStringList{QStringLiteral("code"), QStringLiteral("--wait")}));
  QCOMPARE(splitShellCommand(QStringLiteral("sh -c 'cat \"$0\" > /tmp/x'")),
           (QStringList{QStringLiteral("sh"), QStringLiteral("-c"), QStringLiteral("cat \"$0\" > /tmp/x")}));
  QCOMPARE(splitShellCommand(QStringLiteral("\"/opt/My Editor/bin/edit\" -n")),
           (QStringList{QStringLiteral("/opt/My Editor/bin/edit"), QStringLiteral("-n")}));
  QCOMPARE(splitShellCommand(QStringLiteral("a\\ b \"q\\\"x\" ''")),
           (QStringList{QStringLiteral("a b"), QStringLiteral("q\"x"), QString()}));
  bool ok = true;
  QVERIFY(splitShellCommand(QStringLiteral("broken 'quote"), &ok).isEmpty());
  QVERIFY(!ok);
}


static void corrupt(const QString &path, qint64 offset)
{
  QFile file(path);
  QVERIFY(file.open(QIODevice::ReadWrite));
  QVERIFY(file.seek(offset));
  QCOMPARE(file.write(QByteArray(8, '\xff')), 8);
}

static QByteArray noisyData()
{
  QByteArray data;
  quint32 x = 12345;
  for (int i = 0; i < 100000; ++i)
  {
    x = x * 1103515245u + 12345u;
    data += char(x >> 16);
  }
  return data;
}

void ArchiveOperationsTest::damagedArchiveFailsTest_data()
{
  QTest::addColumn<QString>("format");
  for (const char *format : {"7z", "zip", "gz", "xz"})
    QTest::newRow(format) << QString::fromLatin1(format);
}

void ArchiveOperationsTest::damagedArchiveFailsTest()
{
  QFETCH(QString, format);
  const QString dir = testDir();
  QVERIFY(writeFile(dir + QStringLiteral("/data.bin"), noisyData()));
  const QString archive = makeArchive(QStringLiteral("damaged.") + format, {dir + QStringLiteral("/data.bin")}, format);
  QVERIFY(!archive.isEmpty());
  QVERIFY(testArchiveFile(archive, nullptr, &m_prompts).ok);
  corrupt(archive, 50000);

  const OperationResult tested = testArchiveFile(archive, nullptr, &m_prompts);
  QVERIFY2(!tested.ok, "a damaged archive must not pass the test");
  QVERIFY(tested.errors > 0);
  QVERIFY2(tested.error.contains(QStringLiteral("data.bin")) || !tested.messages.isEmpty(), qPrintable(tested.error));

  ArchiveExtractOptions options;
  options.outputDir = testDir();
  const OperationResult extracted = extractArchiveFile(archive, options, nullptr, &m_prompts);
  QVERIFY(!extracted.ok);
}

void ArchiveOperationsTest::truncatedArchiveFailsTest()
{
  const QString dir = testDir();
  QVERIFY(writeFile(dir + QStringLiteral("/data.bin"), noisyData()));
  const QString archive = makeArchive(QStringLiteral("truncated.tar"), {dir + QStringLiteral("/data.bin")}, QStringLiteral("tar"));
  QVERIFY(!archive.isEmpty());
  QVERIFY(QFile::resize(archive, 60000));
  const OperationResult tested = testArchiveFile(archive, nullptr, &m_prompts);
  QVERIFY(!tested.ok);
}

void ArchiveOperationsTest::wrongPasswordIsReported()
{
  const QString dir = testDir();
  QVERIFY(writeFile(dir + QStringLiteral("/secret.txt"), "top secret contents"));
  for (const QString &format : {QStringLiteral("7z"), QStringLiteral("zip")})
  {
    const QString archive = makeArchive(QStringLiteral("locked.") + format, {dir + QStringLiteral("/secret.txt")},
                                        format, QStringLiteral("right"));
    QVERIFY(!archive.isEmpty());
    ArchiveExtractOptions options;
    options.outputDir = testDir();
    options.password = QStringLiteral("wrong");
    const OperationResult result = extractArchiveFile(archive, options, nullptr, &m_prompts);
    QVERIFY2(!result.ok, qPrintable(format));
    QVERIFY2(result.wrongPassword, qPrintable(result.error));
    options.password = QStringLiteral("right");
    options.overwriteMode = 1;
    QVERIFY(extractArchiveFile(archive, options, nullptr, &m_prompts).ok);
    QCOMPARE(readFile(options.outputDir + QStringLiteral("/secret.txt")), QByteArray("top secret contents"));
  }
}

void ArchiveOperationsTest::unreadableFileIsSkipped_data()
{
  QTest::addColumn<QString>("extension");
  for (const char *extension : {"7z", "zip", "tar", "tar.gz"})
    QTest::newRow(extension) << QString::fromLatin1(extension);
}

void ArchiveOperationsTest::unreadableFileIsSkipped()
{
  QFETCH(QString, extension);
  const QString dir = testDir();
  const QString good = dir + QStringLiteral("/good.txt");
  const QString locked = dir + QStringLiteral("/locked.txt");
  QVERIFY(writeFile(good, "good"));
  QVERIFY(writeFile(locked, "locked"));
  QVERIFY(QFile::setPermissions(locked, QFileDevice::Permissions()));
  if (QFile probe(locked); probe.open(QIODevice::ReadOnly))
    QSKIP("running with permission to read everything");

  CompressOptions options;
  options.archivePath = testDir() + QStringLiteral("/partial.") + extension;
  applyArchiveKind(options, archiveKindForExtension(extension));
  const OperationResult result = compressFiles({good, locked}, options, nullptr, &m_prompts);
  QVERIFY2(result.ok, qPrintable(result.error));
  QCOMPARE(result.errors, quint64(1));
  QVERIFY(summarizeMessages(result.messages).contains(QStringLiteral("locked.txt")));

  ArchiveExtractOptions extract;
  extract.outputDir = testDir();
  QVERIFY(extractArchiveFile(options.archivePath, extract, nullptr, &m_prompts).ok);
  QCOMPARE(QDir(extract.outputDir).entryList(QDir::Files), QStringList{QStringLiteral("good.txt")});
}

void ArchiveOperationsTest::tarballRoundTrip_data()
{
  QTest::addColumn<QString>("fileName");
  for (const char *name : {"photos.tar.gz", "photos.tgz", "photos.tar.bz2", "photos.tar.xz", "photos.txz"})
    QTest::newRow(name) << QString::fromLatin1(name);
}

void ArchiveOperationsTest::tarballRoundTrip()
{
  QFETCH(QString, fileName);
  const QString dir = testDir() + QStringLiteral("/photos");
  QVERIFY(writeFile(dir + QStringLiteral("/a.txt"), "alpha"));
  QVERIFY(writeFile(dir + QStringLiteral("/sub/b.txt"), "beta"));
  const QString outDir = testDir();
  CompressOptions options;
  options.archivePath = outDir + QLatin1Char('/') + fileName;
  applyArchiveKind(options, archiveKindForFileName(fileName));
  QVERIFY(!options.tarCompressor.isEmpty());
  const OperationResult packed = compressFiles({dir}, options, nullptr, &m_prompts);
  QVERIFY2(packed.ok, qPrintable(packed.error));
  // No temporary files are left next to the archive.
  QCOMPARE(QDir(outDir).entryList(QDir::AllEntries | QDir::Hidden | QDir::NoDotAndDotDot), QStringList{fileName});

  ArchiveExtractOptions extract;
  extract.outputDir = testDir();
  const OperationResult unpacked = extractArchiveFile(options.archivePath, extract, nullptr, &m_prompts);
  QVERIFY2(unpacked.ok, qPrintable(unpacked.error));
  QCOMPARE(readFile(extract.outputDir + QStringLiteral("/photos/a.txt")), QByteArray("alpha"));
  QCOMPARE(readFile(extract.outputDir + QStringLiteral("/photos/sub/b.txt")), QByteArray("beta"));
  QCOMPARE(QDir(extract.outputDir).entryList(QDir::AllEntries | QDir::Hidden | QDir::NoDotAndDotDot),
           QStringList{QStringLiteral("photos")});
}

void ArchiveOperationsTest::tarballUpdateKeepsOldItems()
{
  const QString dir = testDir();
  QVERIFY(writeFile(dir + QStringLiteral("/one.txt"), "one"));
  QVERIFY(writeFile(dir + QStringLiteral("/two.txt"), "two"));
  CompressOptions options;
  options.archivePath = testDir() + QStringLiteral("/set.tar.gz");
  applyArchiveKind(options, archiveKindForExtension(QStringLiteral("tar.gz")));
  QVERIFY(compressFiles({dir + QStringLiteral("/one.txt")}, options, nullptr, &m_prompts).ok);
  const OperationResult second = compressFiles({dir + QStringLiteral("/two.txt")}, options, nullptr, &m_prompts);
  QVERIFY2(second.ok, qPrintable(second.error));
  ArchiveExtractOptions extract;
  extract.outputDir = testDir();
  QVERIFY(extractArchiveFile(options.archivePath, extract, nullptr, &m_prompts).ok);
  QCOMPARE(QDir(extract.outputDir).entryList(QDir::Files),
           (QStringList{QStringLiteral("one.txt"), QStringLiteral("two.txt")}));
}

void ArchiveOperationsTest::tarballKeepsSymlinks()
{
  const QString dir = testDir() + QStringLiteral("/tree");
  QVERIFY(writeFile(dir + QStringLiteral("/real.txt"), "real"));
  QVERIFY(QFile::link(QStringLiteral("real.txt"), dir + QStringLiteral("/link.txt")));
  CompressOptions options;
  options.archivePath = testDir() + QStringLiteral("/tree.tar.gz");
  applyArchiveKind(options, archiveKindForExtension(QStringLiteral("tar.gz")));
  options.storeSymlinks = true;
  QVERIFY(compressFiles({dir}, options, nullptr, &m_prompts).ok);
  ArchiveExtractOptions extract;
  extract.outputDir = testDir();
  const OperationResult result = extractArchiveFile(options.archivePath, extract, nullptr, &m_prompts);
  QVERIFY2(result.ok, qPrintable(result.error));
  const QFileInfo link(extract.outputDir + QStringLiteral("/tree/link.txt"));
  QVERIFY(link.isSymLink());
  QCOMPARE(readFile(link.absoluteFilePath()), QByteArray("real"));
}

void ArchiveOperationsTest::linkLoopsAreStoredAsLinks()
{
  const QString base = testDir();
  const QString dir = base + QStringLiteral("/tree");
  QVERIFY(writeFile(dir + QStringLiteral("/a/file.txt"), "content"));
  QVERIFY(QFile::link(QStringLiteral(".."), dir + QStringLiteral("/a/up")));
  QVERIFY(QFile::link(dir, base + QStringLiteral("/shortcut")));
  QVERIFY(shouldStoreSymlinks({dir}));
  QVERIFY(!shouldStoreSymlinks({base + QStringLiteral("/shortcut")}));
  for (const QString &extension : {QStringLiteral("7z"), QStringLiteral("zip"), QStringLiteral("tar"),
                                   QStringLiteral("tar.gz"), QStringLiteral("wim")})
  {
    CreateArchiveOptions options;
    options.archivePath = base + QStringLiteral("/loop.") + extension;
    options.storeSymlinks = shouldStoreSymlinks({dir});
    applyArchiveKind(options, archiveKindForExtension(extension));
    const OperationResult created = createArchive({dir}, options, nullptr, &m_prompts);
    QVERIFY2(created.ok, qPrintable(extension + created.error));
    ArchiveExtractOptions extract;
    extract.outputDir = base + QStringLiteral("/out-") + extension;
    const OperationResult result = extractArchiveFile(options.archivePath, extract, nullptr, &m_prompts);
    QVERIFY2(result.ok, qPrintable(extension + result.error));
    QCOMPARE(readFile(extract.outputDir + QStringLiteral("/tree/a/file.txt")), QByteArray("content"));
    QVERIFY2(QFileInfo(extract.outputDir + QStringLiteral("/tree/a/up")).isSymLink(), qPrintable(extension));
  }
}

void ArchiveOperationsTest::smartExtraction()
{
  const QString dir = testDir();
  QVERIFY(writeFile(dir + QStringLiteral("/one.txt"), "one"));
  QVERIFY(writeFile(dir + QStringLiteral("/two.txt"), "two"));
  QVERIFY(writeFile(dir + QStringLiteral("/folder/three.txt"), "three"));
  const QString many = makeArchive(QStringLiteral("many.zip"),
                                   {dir + QStringLiteral("/one.txt"), dir + QStringLiteral("/two.txt")}, QStringLiteral("zip"));
  const QString single = makeArchive(QStringLiteral("single.zip"), {dir + QStringLiteral("/folder")}, QStringLiteral("zip"));
  ArchiveExtractOptions options;
  options.outputDir = testDir();
  options.smartFolder = true;
  QString where;
  QVERIFY(extractArchiveFile(single, options, nullptr, &m_prompts, &where).ok);
  QCOMPARE(where, options.outputDir);
  QVERIFY(QFileInfo::exists(options.outputDir + QStringLiteral("/folder/three.txt")));
  QVERIFY(extractArchiveFile(many, options, nullptr, &m_prompts, &where).ok);
  QCOMPARE(where, options.outputDir + QStringLiteral("/many"));
  QVERIFY(QFileInfo::exists(where + QStringLiteral("/two.txt")));
  // A second run never mixes with the first one.
  QVERIFY(extractArchiveFile(many, options, nullptr, &m_prompts, &where).ok);
  QCOMPARE(where, options.outputDir + QStringLiteral("/many (2)"));
}

void ArchiveOperationsTest::archiveKinds()
{
  QCOMPARE(archiveKindForFileName(QStringLiteral("/x/backup.tar.gz")).extension, QStringLiteral("tar.gz"));
  QCOMPARE(archiveKindForFileName(QStringLiteral("/x/backup.v2.tgz")).extension, QStringLiteral("tar.gz"));
  QCOMPARE(archiveKindForFileName(QStringLiteral("notes.gz")).extension, QStringLiteral("gz"));
  QVERIFY(archiveKindForFileName(QStringLiteral("notes.gz")).singleFile);
  QCOMPARE(archiveKindForFileName(QStringLiteral("a.b.ZIP")).format, QStringLiteral("zip"));
  QVERIFY(!archiveKindForFileName(QStringLiteral("disk.zst")).isValid());
  QVERIFY(!archiveKindForFileName(QStringLiteral("README")).isValid());
  const QStringList writable = SevenZipEngine::instance().updateFormats();
  for (const ArchiveKind &kind : writableArchiveKinds())
  {
    QVERIFY2(writable.contains(kind.format, Qt::CaseInsensitive), qPrintable(kind.format));
    QVERIFY(kind.compressor.isEmpty() || writable.contains(kind.compressor, Qt::CaseInsensitive));
  }
}

void ArchiveOperationsTest::archiveVolumeSets()
{
  const QString dir = testDir();
  for (const char *name : {"a.7z.001", "a.7z.002", "a.7z.txt", "b.part1.rar", "b.part2.rar", "b2.part1.rar",
                           "c.rar", "c.r00", "c.r01", "d.zip", "d.z01", "e.zip"})
    QVERIFY(writeFile(dir + QLatin1Char('/') + QString::fromLatin1(name), "x"));
  const auto names = [&](const char *name) {
    QStringList out;
    for (const QString &path : archiveVolumes(dir + QLatin1Char('/') + QString::fromLatin1(name)))
      out << QFileInfo(path).fileName();
    out.sort();
    return out.join(QLatin1Char(' '));
  };
  QCOMPARE(names("a.7z.001"), QStringLiteral("a.7z.001 a.7z.002"));
  QCOMPARE(names("b.part1.rar"), QStringLiteral("b.part1.rar b.part2.rar"));
  QCOMPARE(names("c.rar"), QStringLiteral("c.r00 c.r01 c.rar"));
  QCOMPARE(names("d.zip"), QStringLiteral("d.z01 d.zip"));
  QCOMPARE(names("e.zip"), QStringLiteral("e.zip"));
}

void ArchiveOperationsTest::checksumFiles()
{
  const QString dir = testDir();
  QVERIFY(writeFile(dir + QStringLiteral("/a.txt"), "alpha"));
  QVERIFY(writeFile(dir + QStringLiteral("/sub/new line \n and \\.txt"), "odd name"));
  const QStringList inputs = {dir + QStringLiteral("/a.txt"), dir + QStringLiteral("/sub")};
  const QString list = checksumFilePath(inputs, QStringLiteral("SHA256"));
  QCOMPARE(list, dir + QStringLiteral("/SHA256SUMS"));
  const OperationResult created = createChecksumFile(inputs, QStringLiteral("SHA256"), list, nullptr);
  QVERIFY2(created.ok, qPrintable(created.error));
  QCOMPARE(created.files, quint64(2));
  QVERIFY(readFile(list).contains(
      "8ed3f6ad685b959ead7022518e1af76cd816f8e8ec7ccdda1ed4018e8f2223f8  a.txt\n"));

  QVector<ChecksumEntry> entries;
  QVERIFY(verifyChecksumFile(list, &entries, nullptr).ok);
  QCOMPARE(entries.size(), 2);

  QVERIFY(writeFile(dir + QStringLiteral("/a.txt"), "changed"));
  entries.clear();
  const OperationResult failed = verifyChecksumFile(list, &entries, nullptr);
  QVERIFY(!failed.ok);
  QCOMPARE(failed.errors, quint64(1));
  QVERIFY(QFile::remove(dir + QStringLiteral("/a.txt")));
  entries.clear();
  QVERIFY(!verifyChecksumFile(list, &entries, nullptr).ok);
  QVERIFY(std::any_of(entries.cbegin(), entries.cend(), [](const ChecksumEntry &entry) {
    return entry.state == ChecksumEntry::State::Missing;
  }));
}

void ArchiveOperationsTest::checksumFileFormats()
{
  const QString dir = testDir();
  QVERIFY(writeFile(dir + QStringLiteral("/a.txt"), "alpha"));
  QVERIFY(writeFile(dir + QStringLiteral("/bsd.sha256"),
                    "SHA256 (a.txt) = 8ed3f6ad685b959ead7022518e1af76cd816f8e8ec7ccdda1ed4018e8f2223f8\r\n"));
  QVERIFY(verifyChecksumFile(dir + QStringLiteral("/bsd.sha256"), nullptr, nullptr).ok);
  QVERIFY(writeFile(dir + QStringLiteral("/binary.md5"), "2c1743a391305fbf367df8e4f069f9f9 *a.txt\n"));
  QVERIFY(verifyChecksumFile(dir + QStringLiteral("/binary.md5"), nullptr, nullptr).ok);
  QVERIFY(writeFile(dir + QStringLiteral("/empty.md5"), "not a checksum list\n"));
  QVERIFY(!verifyChecksumFile(dir + QStringLiteral("/empty.md5"), nullptr, nullptr).ok);
  for (const char *name : {"SHA256SUMS", "sha256sums.txt", "photos.zip.sha256", "x.MD5", "x.sha1sum"})
    QVERIFY2(isChecksumFileName(QString::fromLatin1(name)), name);
  for (const char *name : {"md5.txt", "x.shaggy", "photos.zip"})
    QVERIFY2(!isChecksumFileName(QString::fromLatin1(name)), name);
}

QTEST_MAIN(ArchiveOperationsTest)
#include "test_archive_operations.moc"
