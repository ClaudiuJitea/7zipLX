#include "CompressOperation.h"
#include "ArchiveTypes.h"
#include "ProgressState.h"
#include "PromptDispatcher.h"
#include "Unicode.h"
#include "SevenZipEngine.h"
#include "SystemError.h"

#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QHash>
#include <QMutex>
#include <QTemporaryDir>

#include <algorithm>

#include "Common/MyCom.h"
#include "Common/MyException.h"
#include "Windows/ErrorMsg.h"
#include "Windows/PropVariant.h"
#include "7zip/UI/Common/ArchiveOpenCallback.h"
#include "7zip/UI/Common/Update.h"
#include "7zip/UI/Common/UpdateCallback.h"
#include "7zip/UI/Common/DirItem.h"
#include "7zip/UI/Common/Property.h"
#include "7zip/UI/Agent/Agent.h"
#include "7zip/Common/FileStreams.h"

#include <atomic>
#include <cstdio>

namespace {

QString hrText(HRESULT hr)
{
  return QStringLiteral("0x%1").arg(quint32(hr), 8, 16, QLatin1Char('0'));
}

class OpenBridge final : public IOpenCallbackUI
{
public:
  OpenBridge(ProgressState *progress, PromptDispatcher *prompts, const QString &password)
      : m_progress(progress), m_prompts(prompts)
  {
    if (!password.isEmpty())
    {
      m_password = q2u(password);
      m_passwordDefined = true;
    }
  }
  HRESULT Open_CheckBreak() override { return (m_progress && m_progress->isCanceled()) ? E_ABORT : S_OK; }
  HRESULT Open_SetTotal(const UInt64 *, const UInt64 *bytes) override
  {
    if (m_progress) m_progress->setTotals(bytes ? *bytes : 0);
    return Open_CheckBreak();
  }
  HRESULT Open_SetCompleted(const UInt64 *, const UInt64 *bytes) override
  {
    if (m_progress && bytes) m_progress->setCompleted(*bytes);
    return Open_CheckBreak();
  }
  HRESULT Open_Finished() override { return S_OK; }
  HRESULT Open_CryptoGetTextPassword(BSTR *password) override
  {
    if (!m_passwordDefined)
    {
      QString pw;
      bool ok = false;
      if (!m_prompts || !m_prompts->askPassword(&pw, &ok, QStringLiteral("Password required")))
        return E_ABORT;
      m_password = q2u(pw);
      m_passwordDefined = true;
    }
    return StringToBstr(m_password, password);
  }
private:
  ProgressState *m_progress = nullptr;
  PromptDispatcher *m_prompts = nullptr;
  UString m_password;
  bool m_passwordDefined = false;
};

class UpdateBridge final : public IUpdateCallbackUI2
{
public:
  UpdateBridge(ProgressState *progress, PromptDispatcher *prompts, const QString &password)
      : m_progress(progress), m_prompts(prompts)
  {
    if (!password.isEmpty())
    {
      m_password = q2u(password);
      m_passwordDefined = true;
    }
  }

  QStringList messages() const { return m_messages; }
  quint64 files() const { return m_files; }
  quint64 errors() const { return m_errors; }

  HRESULT OpenResult(const CCodecs *, const CArchiveLink &, const wchar_t *name, HRESULT result) override
  {
    if (result != S_OK && result != S_FALSE)
      add(QStringLiteral("Archive: %1 (%2)").arg(u2q(name), hrText(result)));
    return S_OK;
  }
  HRESULT StartScanning() override { if (m_progress) m_progress->setStatus(QStringLiteral("Scanning...")); return check(); }
  HRESULT FinishScanning(const CDirItemsStat &st) override
  {
    if (m_progress) m_progress->setTotals(st.GetTotalBytes(), st.NumFiles + st.NumAltStreams);
    return check();
  }
  HRESULT StartOpenArchive(const wchar_t *name) override
  {
    if (m_progress) m_progress->setStatus(QStringLiteral("Opening %1").arg(u2q(name)));
    return check();
  }
  HRESULT StartArchive(const wchar_t *name, bool /*updating*/) override
  {
    if (m_progress)
    {
      m_progress->setTitle(QStringLiteral("Compressing"));
      m_progress->setStatus(QStringLiteral("Creating %1").arg(u2q(name)));
    }
    return check();
  }
  HRESULT FinishArchive(const CFinishArchiveStat &) override
  {
    if (m_progress) m_progress->setStatus(QStringLiteral("Archive finished"));
    return S_OK;
  }
  HRESULT DeletingAfterArchiving(const FString &path, bool /*isDir*/) override
  {
    if (m_progress) m_progress->setCurrentFile(QStringLiteral("Deleting %1").arg(fs2q(path)));
    return check();
  }
  HRESULT FinishDeletingAfterArchiving() override { return S_OK; }
  HRESULT MoveArc_Start(const wchar_t *src, const wchar_t *, UInt64, Int32) override
  {
    if (m_progress) m_progress->setCurrentFile(QStringLiteral("Moving %1").arg(u2q(src)));
    return check();
  }
  HRESULT MoveArc_Progress(UInt64 total, UInt64 current) override
  {
    if (m_progress) m_progress->setCompleted(current, 0);
    return total ? check() : S_OK;
  }
  HRESULT MoveArc_Finish() override { return S_OK; }

  HRESULT WriteSfx(const wchar_t *, UInt64) override { return S_OK; }
  HRESULT SetTotal(UInt64 size) override { if (m_progress) m_progress->setTotals(size); return check(); }
  HRESULT SetCompleted(const UInt64 *completeValue) override
  {
    if (m_progress && completeValue) m_progress->setCompleted(*completeValue);
    return check();
  }
  HRESULT SetRatioInfo(const UInt64 *inSize, const UInt64 *outSize) override
  {
    if (m_progress) m_progress->setRatio(inSize ? *inSize : 0, outSize ? *outSize : 0);
    return check();
  }
  HRESULT CheckBreak() override { return check(); }
  HRESULT SetNumItems(const CArcToDoStat &stat) override
  {
    if (m_progress) m_progress->setTotals(0, stat.Get_NumDataItems_Total());
    return check();
  }
  HRESULT GetStream(const wchar_t *name, bool /*isDir*/, bool /*isAnti*/, UInt32 /*mode*/) override
  {
    if (m_progress) m_progress->setCurrentFile(u2q(name));
    return check();
  }
  HRESULT OpenFileError(const FString &path, DWORD systemError) override
  {
    // S_FALSE leaves the file out of the archive.  S_OK would store it as an
    // empty file (7z, tar) or abort the whole archive (zip).
    addError(QObject::tr("Cannot open %1: %2").arg(fs2q(path), systemErrorText(HRESULT_FROM_WIN32(systemError))));
    return S_FALSE;
  }
  HRESULT ReadingFileError(const FString &path, DWORD systemError) override
  {
    const HRESULT hr = HRESULT_FROM_WIN32(systemError);
    addError(QObject::tr("Cannot read %1: %2").arg(fs2q(path), systemErrorText(hr)));
    return FAILED(hr) ? hr : E_FAIL;
  }
  HRESULT SetOperationResult(Int32 /*opRes*/) override
  {
    ++m_files;
    if (m_progress) m_progress->setCompleted(0, m_files);
    return check();
  }
  HRESULT ReportExtractResult(Int32 opRes, Int32, const wchar_t *name) override
  {
    if (opRes != NArchive::NExtract::NOperationResult::kOK)
      addError(QObject::tr("Error in %1").arg(u2q(name)));
    return S_OK;
  }
  HRESULT ReportUpdateOperation(UInt32 /*op*/, const wchar_t *name, bool /*isDir*/) override
  {
    if (m_progress) m_progress->setCurrentFile(u2q(name));
    return check();
  }
  HRESULT CryptoGetTextPassword2(Int32 *passwordIsDefined, BSTR *password) override
  {
    *password = nullptr;
    if (passwordIsDefined)
      *passwordIsDefined = m_passwordDefined ? 1 : 0;
    if (!m_passwordDefined)
      return S_OK;
    return StringToBstr(m_password, password);
  }
  HRESULT CryptoGetTextPassword(BSTR *password) override
  {
    if (!m_passwordDefined)
    {
      QString pw;
      bool ok = false;
      if (!m_prompts || !m_prompts->askPassword(&pw, &ok, QStringLiteral("Password required")))
        return E_ABORT;
      m_password = q2u(pw);
      m_passwordDefined = true;
    }
    return StringToBstr(m_password, password);
  }
  HRESULT ShowDeleteFile(const wchar_t *, bool) override { return S_OK; }

  HRESULT ScanError(const FString &path, DWORD systemError) override
  {
    addError(QObject::tr("Cannot read %1: %2").arg(fs2q(path), systemErrorText(HRESULT_FROM_WIN32(systemError))));
    return S_OK;
  }
  HRESULT ScanProgress(const CDirItemsStat &st, const FString &path, bool /*isDir*/) override
  {
    if (m_progress)
    {
      m_progress->setTotals(st.GetTotalBytes(), st.NumFiles + st.NumAltStreams);
      m_progress->setCurrentFile(fs2q(path));
    }
    return check();
  }

private:
  HRESULT check() const { return (m_progress && m_progress->isCanceled()) ? E_ABORT : S_OK; }
  void add(const QString &s)
  {
    // The engine may open files on its own worker threads.
    const QMutexLocker lock(&m_messageMutex);
    m_messages.append(s);
    if (m_progress) m_progress->addMessage(s);
  }
  void addError(const QString &s)
  {
    m_errors.fetch_add(1, std::memory_order_relaxed);
    add(s);
  }

  ProgressState *m_progress = nullptr;
  PromptDispatcher *m_prompts = nullptr;
  UString m_password;
  bool m_passwordDefined = false;
  QStringList m_messages;
  quint64 m_files = 0;
  QMutex m_messageMutex;
  std::atomic<quint64> m_errors{0};
};

void addProperty(CObjectVector<CProperty> &props, const char *name, const UString &value)
{
  CProperty p;
  p.Name = name;
  p.Value = value;
  props.Add(p);
}

void addUIntProperty(CObjectVector<CProperty> &props, const char *name, UInt32 value)
{
  UString s;
  s.Add_UInt32(value);
  addProperty(props, name, s);
}

void addSizeProperty(CObjectVector<CProperty> &props, const char *name, UInt64 value)
{
  UString s;
  s.Add_UInt64(value);
  s.Add_Char('b');
  addProperty(props, name, s);
}

OperationResult compressTarball(const QStringList &files, const CompressOptions &options,
                                ProgressState *progress, PromptDispatcher *prompts);

} // namespace

const QVector<ArchiveKind> &writableArchiveKinds()
{
  static const QVector<ArchiveKind> kinds = {
      {QStringLiteral("7z"), QStringLiteral("7z"), QString(), false},
      {QStringLiteral("zip"), QStringLiteral("zip"), QString(), false},
      {QStringLiteral("tar.gz"), QStringLiteral("tar"), QStringLiteral("gzip"), false},
      {QStringLiteral("tar.xz"), QStringLiteral("tar"), QStringLiteral("xz"), false},
      {QStringLiteral("tar.bz2"), QStringLiteral("tar"), QStringLiteral("bzip2"), false},
      {QStringLiteral("tar"), QStringLiteral("tar"), QString(), false},
      {QStringLiteral("wim"), QStringLiteral("wim"), QString(), false},
      {QStringLiteral("gz"), QStringLiteral("gzip"), QString(), true},
      {QStringLiteral("xz"), QStringLiteral("xz"), QString(), true},
      {QStringLiteral("bz2"), QStringLiteral("bzip2"), QString(), true},
  };
  return kinds;
}

ArchiveKind archiveKindForExtension(const QString &extension)
{
  QString ext = extension.toLower();
  while (ext.startsWith(QLatin1Char('.')))
    ext.remove(0, 1);
  static const QHash<QString, QString> aliases = {
      {QStringLiteral("tgz"), QStringLiteral("tar.gz")}, {QStringLiteral("taz"), QStringLiteral("tar.gz")},
      {QStringLiteral("tpz"), QStringLiteral("tar.gz")}, {QStringLiteral("txz"), QStringLiteral("tar.xz")},
      {QStringLiteral("tbz2"), QStringLiteral("tar.bz2")}, {QStringLiteral("tbz"), QStringLiteral("tar.bz2")},
      {QStringLiteral("gzip"), QStringLiteral("gz")}, {QStringLiteral("bzip2"), QStringLiteral("bz2")},
      {QStringLiteral("zipx"), QStringLiteral("zip")}, {QStringLiteral("jar"), QStringLiteral("zip")},
      {QStringLiteral("xpi"), QStringLiteral("zip")}, {QStringLiteral("apk"), QStringLiteral("zip")},
      {QStringLiteral("epub"), QStringLiteral("zip")}, {QStringLiteral("cbz"), QStringLiteral("zip")},
      {QStringLiteral("cb7"), QStringLiteral("7z")}, {QStringLiteral("swm"), QStringLiteral("wim")},
      {QStringLiteral("esd"), QStringLiteral("wim")}, {QStringLiteral("ova"), QStringLiteral("tar")},
  };
  ext = aliases.value(ext, ext);
  for (const ArchiveKind &kind : writableArchiveKinds())
    if (kind.extension == ext)
      return kind;
  return {};
}

ArchiveKind archiveKindForFileName(const QString &fileName)
{
  const QString name = QFileInfo(fileName).fileName();
  const int last = int(name.lastIndexOf(QLatin1Char('.')));
  if (last < 0)
    return {};
  const int previous = last > 0 ? int(name.lastIndexOf(QLatin1Char('.'), last - 1)) : -1;
  if (previous >= 0)
  {
    const ArchiveKind compound = archiveKindForExtension(name.mid(previous + 1));
    if (compound.isTarball())
      return compound;
  }
  return archiveKindForExtension(name.mid(last + 1));
}

bool shouldStoreSymlinks(const QStringList &files)
{
  return std::none_of(files.begin(), files.end(),
                      [](const QString &file) { return QFileInfo(file).isSymLink(); });
}

void applyArchiveKind(CompressOptions &options, const ArchiveKind &kind)
{
  options.formatIndex = SevenZipEngine::instance().formatIndex(kind.format);
  options.tarCompressor = kind.compressor;
}

OperationResult compressFiles(const QStringList &files,
                              const CompressOptions &options,
                              ProgressState *progress,
                              PromptDispatcher *prompts)
{
  if (!options.tarCompressor.isEmpty() && !files.isEmpty())
    return compressTarball(files, options, progress, prompts);

  OperationResult result;
  if (files.isEmpty())
  {
    result.error = QStringLiteral("No files selected");
    return result;
  }
  QString engineError;
  if (!SevenZipEngine::instance().initialize(&engineError))
  {
    result.error = engineError;
    return result;
  }
  if (!g_CodecsObj)
  {
    result.error = QStringLiteral("7-Zip codecs are not initialized");
    return result;
  }

  const QFileInfo archiveInfo(options.archivePath);
  if (archiveInfo.absolutePath().isEmpty())
  {
    result.error = QStringLiteral("Invalid archive path");
    return result;
  }
  QDir().mkpath(archiveInfo.absolutePath());

  NWildcard::CCensor censor;
  for (const QString &path : files)
  {
    const QString abs = QFileInfo(path).absoluteFilePath();
    censor.AddPreItem_NoWildcard(q2u(abs));
  }

  CUpdateOptions updateOptions;
  updateOptions.SetActionCommand_Add();
  updateOptions.PathMode = NWildcard::k_RelatPath;
  updateOptions.MethodMode.Type_Defined = false;
  {
    QString prefix = options.archiveSubdir;
    prefix.replace(QLatin1Char('\\'), QLatin1Char('/'));
    while (prefix.startsWith(QLatin1Char('/')))
      prefix.remove(0, 1);
    while (prefix.endsWith(QLatin1Char('/')))
      prefix.chop(1);
    if (!prefix.isEmpty())
      updateOptions.AddPathPrefix = q2u(prefix + QLatin1Char('/'));
  }
  if (options.formatIndex >= 0)
  {
    COpenType type;
    type.FormatIndex = options.formatIndex;
    updateOptions.MethodMode.Type = type;
    updateOptions.MethodMode.Type_Defined = true;
  }

  if (options.storeSymlinks)
  {
    updateOptions.SymLinks.Def = true;
    updateOptions.SymLinks.Val = true;
  }

  auto &props = updateOptions.MethodMode.Properties;
  const SevenZipEngine &engine = SevenZipEngine::instance();
  const bool is7z = options.formatIndex == engine.formatIndex(QStringLiteral("7z"));
  const bool isTar = options.formatIndex == engine.formatIndex(QStringLiteral("tar"));
  if (!isTar) // tar does not compress and rejects compression properties
    addUIntProperty(props, "x", UInt32(qBound(0, options.level, 9)));
  if (!options.method.isEmpty() && !isTar)
    addProperty(props, is7z ? "0" : "m", q2u(options.method));
  if (options.dictionary != 0 && !isTar)
    addSizeProperty(props, is7z ? "0d" : "d", options.dictionary);
  if (options.solid)
    addProperty(props, "s", UString("on"));
  else if (is7z && !options.solidBlock.isEmpty())
    addProperty(props, "s", q2u(options.solidBlock));
  if (!options.zipEncryption.isEmpty() && !options.password.isEmpty() &&
      options.formatIndex == engine.formatIndex(QStringLiteral("zip")))
    addProperty(props, "em", q2u(options.zipEncryption));
  if (options.numThreads > 0 && !isTar)
    addUIntProperty(props, "mt", UInt32(options.numThreads));
  if (options.encryptHeaders)
    addProperty(props, "he", UString("on"));
  if (options.volumeSize != 0)
    updateOptions.VolumesSizes.Add(options.volumeSize);

  CObjectVector<COpenType> types;
  if (options.formatIndex >= 0)
  {
    COpenType type;
    type.FormatIndex = options.formatIndex;
    types.Add(type);
  }

  if (progress)
  {
    progress->setTitle(QStringLiteral("Compressing"));
    progress->setStatus(QStringLiteral("Preparing..."));
  }

  OpenBridge openBridge(progress, prompts, options.password);
  UpdateBridge updateBridge(progress, prompts, options.password);
  CUpdateErrorInfo errorInfo;
  HRESULT res = E_FAIL;
  try
  {
    res = UpdateArchive(g_CodecsObj, types, q2u(archiveInfo.absoluteFilePath()), censor,
                        updateOptions, errorInfo, &openBridge, &updateBridge, true);
  }
  catch (const CSystemException &e)
  {
    res = e.ErrorCode;
  }
  catch (const UString &s)
  {
    result.error = u2q(s);
  }
  catch (const std::exception &e)
  {
    result.error = QString::fromUtf8(e.what());
  }
  catch (...)
  {
    result.error = QStringLiteral("Unknown error while compressing");
  }

  result.messages = updateBridge.messages();
  result.files = updateBridge.files();
  result.errors = updateBridge.errors();
  if (res == E_ABORT)
  {
    result.canceled = true;
    result.error = QStringLiteral("Operation canceled");
  }
  else if (res != S_OK)
  {
    if (result.error.isEmpty())
    {
      if (!errorInfo.Message.IsEmpty())
        result.error = QString::fromUtf8(errorInfo.Message.Ptr());
      else
        result.error = QObject::tr("Compression failed: %1").arg(systemErrorText(res));
    }
    if (!result.messages.isEmpty())
      result.error += QStringLiteral("\n\n") + summarizeMessages(result.messages);
  }
  else
  {
    result.ok = true;
  }

  if (progress)
  {
    progress->setStatus(result.ok ? QStringLiteral("Finished")
                                  : (result.canceled ? QStringLiteral("Canceled") : QStringLiteral("Failed")));
  }
  return result;
}

namespace {

// tar.gz, tar.bz2 and tar.xz are two archives: the tar is built next to the
// target, compressed into a second temporary file and moved into place, so a
// failed or canceled job never leaves a half-written archive.
OperationResult compressTarball(const QStringList &files, const CompressOptions &options,
                                ProgressState *progress, PromptDispatcher *prompts)
{
  OperationResult failed;
  if (!options.password.isEmpty())
  {
    failed.error = QObject::tr("Tar archives cannot be encrypted. Choose 7z or zip to set a password.");
    return failed;
  }
  if (options.volumeSize != 0)
  {
    failed.error = QObject::tr("Compressed tar archives cannot be split into volumes. Choose 7z or zip instead.");
    return failed;
  }
  if (!SevenZipEngine::instance().initialize(&failed.error))
    return failed;

  const QFileInfo target(options.archivePath);
  if (!QDir().mkpath(target.absolutePath()))
  {
    failed.error = QObject::tr("Cannot create the folder %1").arg(target.absolutePath());
    return failed;
  }
  QTemporaryDir work(target.absolutePath() + QStringLiteral("/.7zlx-XXXXXX"));
  if (!work.isValid())
  {
    failed.error = QObject::tr("Cannot write to %1: %2").arg(target.absolutePath(), work.errorString());
    return failed;
  }

  // The inner name is what other tools show and extract.
  QString tarName = target.fileName();
  tarName.truncate(tarName.lastIndexOf(QLatin1Char('.')));
  if (!tarName.endsWith(QLatin1String(".tar"), Qt::CaseInsensitive))
    tarName += QStringLiteral(".tar");
  const QString tarPath = work.filePath(tarName);

  if (target.exists())
  {
    // Adding to an existing tarball: unpack the tar, update it, pack again.
    ArchiveSession existing;
    if (!existing.open(target.absoluteFilePath(), QString(), progress, prompts, &failed.error))
      return failed;
    if (!existing.isCompressedTar())
    {
      failed.error = QObject::tr("%1 exists and is not a compressed tar archive.").arg(target.fileName());
      return failed;
    }
    ExtractOptions unpack;
    unpack.outputDir = work.filePath(QStringLiteral("old"));
    unpack.pathMode = 2;
    unpack.overwriteMode = 1;
    const OperationResult unpacked = existing.extract({}, unpack, progress, prompts);
    if (!unpacked.ok)
      return unpacked;
    const QFileInfoList inner = QDir(unpack.outputDir).entryInfoList(QDir::Files | QDir::Hidden);
    if (inner.size() != 1 || !QFile::rename(inner.first().absoluteFilePath(), tarPath))
    {
      failed.error = QObject::tr("Cannot unpack %1").arg(target.fileName());
      return failed;
    }
  }

  CompressOptions tar;
  tar.archivePath = tarPath;
  tar.archiveSubdir = options.archiveSubdir;
  tar.formatIndex = SevenZipEngine::instance().formatIndex(QStringLiteral("tar"));
  tar.storeSymlinks = options.storeSymlinks;
  OperationResult packed = compressFiles(files, tar, progress, prompts);
  if (!packed.ok)
    return packed;

  CompressOptions outer;
  outer.archivePath = work.filePath(QStringLiteral("packed.") + options.tarCompressor);
  outer.formatIndex = SevenZipEngine::instance().formatIndex(options.tarCompressor);
  outer.level = options.level;
  outer.method = options.method;
  outer.dictionary = options.dictionary;
  outer.numThreads = options.numThreads;
  OperationResult result = compressFiles({tarPath}, outer, progress, prompts);
  if (!result.ok || result.errors != 0)
  {
    result.ok = false;
    return result;
  }

  const QString finalPath = target.absoluteFilePath();
  const QFile::Permissions permissions = target.exists() ? target.permissions() : QFile::Permissions();
  if (!replaceFile(outer.archivePath, finalPath))
  {
    failed.error = QObject::tr("Cannot write %1").arg(finalPath);
    return failed;
  }
  if (permissions)
    QFile::setPermissions(finalPath, permissions);
  result.files = packed.files;
  result.errors = packed.errors;
  result.messages = packed.messages + result.messages;
  return result;
}

} // namespace

bool replaceFile(const QString &source, const QString &target)
{
  // rename(2) replaces the target atomically; QFile::rename refuses to.
  return ::rename(QFile::encodeName(source).constData(), QFile::encodeName(target).constData()) == 0;
}

OperationResult createArchive(const QStringList &files, const CreateArchiveOptions &options,
                              ProgressState *progress, PromptDispatcher *prompts)
{
  OperationResult result;
  const QFileInfo target(options.archivePath);
  for (const QString &file : files)
  {
    if (QFileInfo(file).absoluteFilePath() == target.absoluteFilePath())
    {
      result.error = QObject::tr("The output archive cannot be one of the input files.");
      return result;
    }
  }
  const SevenZipEngine &engine = SevenZipEngine::instance();
  if (options.tarCompressor.isEmpty())
  {
    for (const ArchiveKind &kind : writableArchiveKinds())
    {
      if (!kind.singleFile || engine.formatIndex(kind.format) != options.formatIndex)
        continue;
      if (files.size() != 1 || QFileInfo(files.first()).isDir())
      {
        result.error = QObject::tr("A .%1 file holds exactly one file. Choose tar.%1, 7z or zip for "
                                   "folders and for several files.").arg(kind.extension);
        return result;
      }
    }
  }

  const QString firstVolume = options.volumeSize ? target.absoluteFilePath() + QStringLiteral(".001")
                                                 : target.absoluteFilePath();
  if (options.replaceExisting && QFileInfo::exists(firstVolume))
  {
    const QDir folder(target.absolutePath());
    QTemporaryDir work(folder.filePath(QStringLiteral(".7zlx-XXXXXX")));
    if (!work.isValid())
    {
      result.error = QObject::tr("Cannot write to %1: %2").arg(folder.path(), work.errorString());
      return result;
    }
    CompressOptions fresh = options;
    fresh.archivePath = work.filePath(target.fileName());
    result = compressFiles(files, fresh, progress, prompts);
    if (!result.ok)
      return result;
    if (result.errors != 0)
    {
      result.ok = false;
      result.error = QObject::tr("The existing archive was kept because some items could not be read:") +
                     QStringLiteral("\n\n") + summarizeMessages(result.messages);
      return result;
    }
    const QStringList created = QDir(work.path()).entryList(QDir::Files | QDir::Hidden);
    for (const QString &name : created)
    {
      if (!replaceFile(work.filePath(name), folder.filePath(name)))
      {
        result.ok = false;
        result.error = QObject::tr("Cannot write %1").arg(folder.filePath(name));
        return result;
      }
    }
    if (options.volumeSize)
      for (const QString &old : archiveVolumes(firstVolume))
        if (!created.contains(QFileInfo(old).fileName()))
          QFile::remove(old); // a volume the old, longer set had
  }
  else
  {
    result = compressFiles(files, options, progress, prompts);
  }

  if (options.trashSources && result.ok && result.errors == 0)
  {
    for (const QString &file : files)
      if (!QFile::moveToTrash(file))
        result.messages << QObject::tr("Could not move %1 to the trash").arg(QFileInfo(file).fileName());
  }
  return result;
}

QuickArchiveTarget quickArchiveTarget(const QStringList &selected, const QString &currentDir,
                                      const QString &extension)
{
  QuickArchiveTarget target;
  const QFileInfo current(currentDir);
  QString targetDir = current.absoluteFilePath();
  if (selected.isEmpty())
  {
    target.inputs << current.absoluteFilePath();
    targetDir = current.absolutePath();
    target.baseName = current.fileName();
  }
  else
  {
    for (const QString &path : selected)
      target.inputs << QFileInfo(path).absoluteFilePath();
    if (target.inputs.size() == 1)
    {
      const QFileInfo item(target.inputs.first());
      target.baseName = item.isDir() ? item.fileName() : item.completeBaseName();
      if (target.baseName.isEmpty())
        target.baseName = item.fileName(); // dot files such as ".config"
    }
    else
    {
      target.baseName = current.fileName();
    }
  }
  if (targetDir.isEmpty())
    targetDir = current.absoluteFilePath();
  if (target.baseName.isEmpty() || target.baseName == QLatin1String("."))
    target.baseName = QStringLiteral("archive");
  QString dir = targetDir;
  if (!dir.endsWith(QLatin1Char('/')))
    dir += QLatin1Char('/');
  target.archivePath = dir + target.baseName + QLatin1Char('.') + extension;
  return target;
}
