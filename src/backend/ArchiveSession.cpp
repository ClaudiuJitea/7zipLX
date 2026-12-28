#include "ArchiveSession.h"
#include <QSet>
#include "ProgressState.h"
#include "PromptDispatcher.h"
#include "Unicode.h"
#include "PropVariantQt.h"
#include "SevenZipEngine.h"
#include "SystemError.h"

#include <QDir>
#include <QFileInfo>

#include "Common/MyCom.h"
#include "Common/ComTry.h"
#include "Windows/ErrorMsg.h"
#include "Windows/FileDir.h"
#include "Windows/FileFind.h"
#include "Windows/PropVariant.h"
#include "Windows/PropVariantConv.h"

#include "7zip/PropID.h"
#include "7zip/Common/FileStreams.h"
#include "7zip/UI/Common/ArchiveOpenCallback.h"
#include "7zip/UI/Common/HashCalc.h"
#include "7zip/UI/Common/IFileExtractCallback.h"
#include "7zip/UI/Agent/Agent.h"
#include "7zip/UI/Agent/IFolderArchive.h"
#include "7zip/UI/FileManager/IFolder.h"

#include <cwchar>

using namespace NWindows;

namespace {

QString hrText(HRESULT hr)
{
  return QStringLiteral("0x%1").arg(quint32(hr), 8, 16, QLatin1Char('0'));
}

QString extractErrorText(Int32 opRes, bool encrypted)
{
  using namespace NArchive::NExtract::NOperationResult;
  switch (opRes)
  {
    case kUnsupportedMethod: return QObject::tr("unsupported compression method");
    case kDataError: return encrypted ? QObject::tr("data error, the password may be wrong") : QObject::tr("data error");
    case kCRCError: return encrypted ? QObject::tr("checksum error, the password may be wrong") : QObject::tr("checksum error");
    case kUnavailable: return QObject::tr("the data is not available (missing volume?)");
    case kUnexpectedEnd: return QObject::tr("unexpected end of data");
    case kDataAfterEnd: return QObject::tr("there is extra data after the end of the item");
    case kIsNotArc: return QObject::tr("this is not an archive");
    case kHeadersError: return QObject::tr("damaged headers");
    case kWrongPassword: return QObject::tr("wrong password");
    default: return QObject::tr("error %1").arg(opRes);
  }
}

QDateTime ftToQ(const FILETIME *ft)
{
  return ft ? fileTimeToDateTime(*ft) : QDateTime();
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

  HRESULT Open_CheckBreak() override
  {
    return m_progress && m_progress->isCanceled() ? E_ABORT : S_OK;
  }

  HRESULT Open_SetTotal(const UInt64 *files, const UInt64 *bytes) override
  {
    if (m_progress)
    {
      m_progress->setTotals(bytes ? *bytes : 0, files ? *files : 0);
      m_progress->setStatus(QStringLiteral("Opening archive..."));
    }
    return Open_CheckBreak();
  }

  HRESULT Open_SetCompleted(const UInt64 *files, const UInt64 *bytes) override
  {
    if (m_progress)
      m_progress->setCompleted(bytes ? *bytes : 0, files ? *files : 0);
    return Open_CheckBreak();
  }

  HRESULT Open_Finished() override
  {
    if (m_progress)
      m_progress->setStatus(QStringLiteral("Archive opened"));
    return S_OK;
  }

  HRESULT Open_CryptoGetTextPassword(BSTR *password) override
  {
    if (!m_passwordDefined)
    {
      if (!m_prompts)
        return E_ABORT;
      QString pw;
      bool ok = false;
      m_prompts->askPassword(&pw, &ok, QStringLiteral("Password required"));
      if (!ok)
        return E_ABORT;
      m_password = q2u(pw);
      m_passwordDefined = true;
    }
    return StringToBstr(m_password, password);
  }

  bool passwordDefined() const { return m_passwordDefined; }
  const UString &password() const { return m_password; }

private:
  ProgressState *m_progress = nullptr;
  PromptDispatcher *m_prompts = nullptr;
  UString m_password;
  bool m_passwordDefined = false;
};

class ExtractBridge final
    : public IFolderArchiveExtractCallback,
      public IFolderArchiveExtractCallback2,
      public ICryptoGetTextPassword,
      public CMyUnknownImp
{
public:
  Z7_COM_QI_BEGIN2(IFolderArchiveExtractCallback)
    Z7_COM_QI_ENTRY(IFolderArchiveExtractCallback2)
    Z7_COM_QI_ENTRY(ICryptoGetTextPassword)
  Z7_COM_QI_END
  Z7_COM_ADDREF_RELEASE

  Z7_IFACE_COM7_IMP(IProgress)
  Z7_IFACE_COM7_IMP(IFolderArchiveExtractCallback)
  Z7_IFACE_COM7_IMP(IFolderArchiveExtractCallback2)
  Z7_IFACE_COM7_IMP(ICryptoGetTextPassword)

public:
  ExtractBridge(ProgressState *progress, PromptDispatcher *prompts, const QString &password)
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
  quint64 folders() const { return m_folders; }
  quint64 errors() const { return m_errors; }
  bool wrongPassword() const { return m_wrongPassword; }

private:
  ProgressState *m_progress = nullptr;
  PromptDispatcher *m_prompts = nullptr;
  UString m_password;
  bool m_passwordDefined = false;
  OverwriteAnswer m_overwriteAll = OverwriteAnswer::Cancel;
  QStringList m_messages;
  QString m_currentName;
  bool m_currentIsFolder = false;
  quint64 m_files = 0;
  quint64 m_folders = 0;
  quint64 m_errors = 0;
  bool m_wrongPassword = false;

  void addError(const QString &message)
  {
    ++m_errors;
    m_messages.append(message);
    if (m_progress)
      m_progress->addMessage(message);
  }

  void addItemError(const QString &name, Int32 opRes, bool encrypted)
  {
    using namespace NArchive::NExtract::NOperationResult;
    if (opRes == kWrongPassword || (encrypted && (opRes == kDataError || opRes == kCRCError)))
      m_wrongPassword = true;
    const QString reason = extractErrorText(opRes, encrypted);
    addError(name.isEmpty() ? reason : QStringLiteral("%1: %2").arg(name, reason));
  }

  HRESULT checkBreak() const
  {
    return (m_progress && m_progress->isCanceled()) ? E_ABORT : S_OK;
  }
};

Z7_COM7F_IMF(ExtractBridge::SetTotal(UInt64 size))
{
  if (m_progress)
    m_progress->setTotals(size);
  return checkBreak();
}

Z7_COM7F_IMF(ExtractBridge::SetCompleted(const UInt64 *completeValue))
{
  if (m_progress && completeValue)
    m_progress->setCompleted(*completeValue);
  return checkBreak();
}

Z7_COM7F_IMF(ExtractBridge::AskOverwrite(
    const wchar_t *existName, const FILETIME *existTime, const UInt64 *existSize,
    const wchar_t *newName, const FILETIME *newTime, const UInt64 *newSize,
    Int32 *answer))
{
  if (!answer)
    return E_INVALIDARG;

  if (m_overwriteAll == OverwriteAnswer::YesToAll)
  {
    *answer = NOverwriteAnswer::kYes;
    return S_OK;
  }
  if (m_overwriteAll == OverwriteAnswer::NoToAll)
  {
    *answer = NOverwriteAnswer::kNo;
    return S_OK;
  }

  OverwriteInfo info;
  info.existingName = u2q(existName);
  info.newName = u2q(newName);
  info.existingTime = ftToQ(existTime);
  info.newTime = ftToQ(newTime);
  info.existingSize = existSize ? quint64(*existSize) : 0;
  info.newSize = newSize ? quint64(*newSize) : 0;
  info.existingSizeKnown = existSize != nullptr;
  info.newSizeKnown = newSize != nullptr;

  if (!m_prompts)
  {
    *answer = NOverwriteAnswer::kCancel;
    return E_ABORT;
  }

  const OverwriteAnswer a = m_prompts->askOverwrite(info);
  if (a == OverwriteAnswer::YesToAll)
    m_overwriteAll = a;
  else if (a == OverwriteAnswer::NoToAll)
    m_overwriteAll = a;

  switch (a)
  {
    case OverwriteAnswer::Yes: *answer = NOverwriteAnswer::kYes; break;
    case OverwriteAnswer::YesToAll: *answer = NOverwriteAnswer::kYesToAll; break;
    case OverwriteAnswer::No: *answer = NOverwriteAnswer::kNo; break;
    case OverwriteAnswer::NoToAll: *answer = NOverwriteAnswer::kNoToAll; break;
    case OverwriteAnswer::AutoRename: *answer = NOverwriteAnswer::kAutoRename; break;
    case OverwriteAnswer::Cancel:
    default:
      *answer = NOverwriteAnswer::kCancel;
      return E_ABORT;
  }
  return S_OK;
}

Z7_COM7F_IMF(ExtractBridge::PrepareOperation(
    const wchar_t *name, Int32 isFolder, Int32 /*askExtractMode*/, const UInt64 *position))
{
  m_currentName = u2q(name);
  m_currentIsFolder = isFolder != 0;
  if (m_progress)
  {
    m_progress->setCurrentFile(u2q(name));
    if (position)
      m_progress->setCompleted(*position);
  }
  return checkBreak();
}

Z7_COM7F_IMF(ExtractBridge::MessageError(const wchar_t *message))
{
  addError(u2q(message));
  return S_OK;
}

Z7_COM7F_IMF(ExtractBridge::SetOperationResult(Int32 opRes, Int32 encrypted))
{
  if (opRes != NArchive::NExtract::NOperationResult::kOK)
    addItemError(m_currentName, opRes, encrypted != 0);
  else if (m_currentIsFolder)
    ++m_folders;
  else
    ++m_files;
  if (m_progress)
    m_progress->setCompleted(0, m_files);
  return checkBreak();
}

Z7_COM7F_IMF(ExtractBridge::ReportExtractResult(
    Int32 opRes, Int32 encrypted, const wchar_t *name))
{
  if (opRes != NArchive::NExtract::NOperationResult::kOK)
    addItemError(u2q(name), opRes, encrypted != 0);
  return S_OK;
}

Z7_COM7F_IMF(ExtractBridge::CryptoGetTextPassword(BSTR *password))
{
  if (!m_passwordDefined)
  {
    if (!m_prompts)
      return E_ABORT;
    QString pw;
    bool ok = false;
    m_prompts->askPassword(&pw, &ok, QStringLiteral("Password required"));
    if (!ok)
      return E_ABORT;
    m_password = q2u(pw);
    m_passwordDefined = true;
  }
  return StringToBstr(m_password, password);
}

// Streams archive item data straight into the CHashBundle.  This avoids the
// extract-to-disk-then-read-back cycle used by the old archive hash path.
class HashOutStream final : public ISequentialOutStream, public CMyUnknownImp
{
public:
  Z7_COM_UNKNOWN_IMP_0
  Z7_IFACE_COM7_IMP(ISequentialOutStream)

public:
  explicit HashOutStream(CHashBundle *bundle) : m_bundle(bundle) {}

private:
  CHashBundle *m_bundle = nullptr;
};

Z7_COM7F_IMF(HashOutStream::Write(const void *data, UInt32 size, UInt32 *processedSize))
{
  if (m_bundle)
    m_bundle->Update(data, size);
  if (processedSize)
    *processedSize = size;
  return S_OK;
}

class HashExtractBridge final
    : public IArchiveExtractCallback,
      public ICryptoGetTextPassword,
      public CMyUnknownImp
{
public:
  Z7_COM_QI_BEGIN2(IArchiveExtractCallback)
    Z7_COM_QI_ENTRY(ICryptoGetTextPassword)
  Z7_COM_QI_END
  Z7_COM_ADDREF_RELEASE

  Z7_IFACE_COM7_IMP(IProgress)
  Z7_IFACE_COM7_IMP(IArchiveExtractCallback)
  Z7_IFACE_COM7_IMP(ICryptoGetTextPassword)

public:
  HashExtractBridge(ProgressState *progress, PromptDispatcher *prompts, const QString &password)
      : m_progress(progress), m_prompts(prompts)
  {
    if (!password.isEmpty())
    {
      m_password = q2u(password);
      m_passwordDefined = true;
    }
  }

  void setItems(const QHash<UInt32, UString> &paths, const QHash<UInt32, bool> &dirs)
  {
    m_paths = paths;
    m_dirs = dirs;
  }

  CHashBundle bundle;
  const CHashBundle &hashBundle() const { return bundle; }
  quint64 filesDone() const { return m_filesDone; }
  QStringList messages() const { return m_messages; }

private:
  ProgressState *m_progress = nullptr;
  PromptDispatcher *m_prompts = nullptr;
  UString m_password;
  bool m_passwordDefined = false;
  QHash<UInt32, UString> m_paths;
  QHash<UInt32, bool> m_dirs;
  UString m_currentPath;
  bool m_currentIsDir = false;
  bool m_currentValid = false;
  quint64 m_filesDone = 0;
  QStringList m_messages;

  HRESULT checkBreak() const
  {
    return (m_progress && m_progress->isCanceled()) ? E_ABORT : S_OK;
  }
};

Z7_COM7F_IMF(HashExtractBridge::SetTotal(UInt64 size))
{
  if (m_progress)
    m_progress->setTotals(size);
  return checkBreak();
}

Z7_COM7F_IMF(HashExtractBridge::SetCompleted(const UInt64 *completeValue))
{
  if (m_progress && completeValue)
    m_progress->setCompleted(*completeValue);
  return checkBreak();
}

Z7_COM7F_IMF(HashExtractBridge::GetStream(UInt32 index, ISequentialOutStream **outStream,
                                          Int32 askExtractMode))
{
  if (!outStream)
    return E_INVALIDARG;
  *outStream = nullptr;
  if (checkBreak() != S_OK)
    return E_ABORT;
  if (askExtractMode != NArchive::NExtract::NAskMode::kExtract)
    return S_OK;

  m_currentPath.Empty();
  const auto pathIt = m_paths.constFind(index);
  if (pathIt != m_paths.constEnd())
    m_currentPath = pathIt.value();
  m_currentIsDir = m_dirs.value(index, false);
  m_currentValid = true;

  if (m_progress)
    m_progress->setCurrentFile(u2q(m_currentPath));
  if (m_currentIsDir)
    return checkBreak();

  bundle.InitForNewFile();
  CMyComPtr<ISequentialOutStream> stream = new HashOutStream(&bundle);
  *outStream = stream.Detach();
  return S_OK;
}

Z7_COM7F_IMF(HashExtractBridge::PrepareOperation(Int32 /*askExtractMode*/))
{
  return checkBreak();
}

Z7_COM7F_IMF(HashExtractBridge::SetOperationResult(Int32 opRes))
{
  if (!m_currentValid)
    return checkBreak();
  if (opRes == NArchive::NExtract::NOperationResult::kOK)
  {
    bundle.Final(m_currentIsDir, false, m_currentPath);
    ++m_filesDone;
  }
  else
  {
    bundle.NumErrors++;
    const QString s = QStringLiteral("Error reading: %1").arg(u2q(m_currentPath));
    m_messages.append(s);
    if (m_progress)
      m_progress->addMessage(s);
  }
  m_currentValid = false;
  if (m_progress)
    m_progress->setCompleted(0, m_filesDone);
  return checkBreak();
}

Z7_COM7F_IMF(HashExtractBridge::CryptoGetTextPassword(BSTR *password))
{
  if (!m_passwordDefined)
  {
    if (!m_prompts)
      return E_ABORT;
    QString pw;
    bool ok = false;
    m_prompts->askPassword(&pw, &ok, QStringLiteral("Password required"));
    if (!ok)
      return E_ABORT;
    m_password = q2u(pw);
    m_passwordDefined = true;
  }
  return StringToBstr(m_password, password);
}

class SimpleProgress final
    : public IFolderArchiveUpdateCallback,
      public IFolderArchiveUpdateCallback2,
      public IArchiveOpenCallback,
      public ICryptoGetTextPassword,
      public CMyUnknownImp
{
public:
  Z7_COM_QI_BEGIN2(IFolderArchiveUpdateCallback)
    Z7_COM_QI_ENTRY(IFolderArchiveUpdateCallback2)
    Z7_COM_QI_ENTRY(IArchiveOpenCallback)
    Z7_COM_QI_ENTRY(ICryptoGetTextPassword)
    Z7_COM_QI_ENTRY(IProgress)
  Z7_COM_QI_END
  Z7_COM_ADDREF_RELEASE
  Z7_IFACE_COM7_IMP(IFolderArchiveUpdateCallback)
  Z7_IFACE_COM7_IMP(IFolderArchiveUpdateCallback2)
  Z7_IFACE_COM7_IMP(IArchiveOpenCallback)
  Z7_IFACE_COM7_IMP(ICryptoGetTextPassword)
  Z7_IFACE_COM7_IMP(IProgress)

public:
  SimpleProgress(ProgressState *progress, PromptDispatcher *prompts,
                 const UString &password, bool passwordDefined)
      : m_progress(progress), m_prompts(prompts), m_password(password),
        m_passwordDefined(passwordDefined) {}

private:
  HRESULT check() const { return (m_progress && m_progress->isCanceled()) ? E_ABORT : S_OK; }
  ProgressState *m_progress = nullptr;
  PromptDispatcher *m_prompts = nullptr;
  UString m_password;
  bool m_passwordDefined = false;
};

Z7_COM7F_IMF(SimpleProgress::SetTotal(UInt64 total))
{
  if (m_progress) m_progress->setTotals(total);
  return check();
}

Z7_COM7F_IMF(SimpleProgress::SetCompleted(const UInt64 *completed))
{
  if (m_progress && completed) m_progress->setCompleted(*completed);
  return check();
}

Z7_COM7F_IMF(SimpleProgress::SetTotal(const UInt64 *files, const UInt64 *bytes))
{
  if (m_progress) m_progress->setTotals(bytes ? *bytes : 0, files ? *files : 0);
  return check();
}

Z7_COM7F_IMF(SimpleProgress::SetCompleted(const UInt64 *files, const UInt64 *bytes))
{
  if (m_progress) m_progress->setCompleted(bytes ? *bytes : 0, files ? *files : 0);
  return check();
}

Z7_COM7F_IMF(SimpleProgress::CompressOperation(const wchar_t *name))
{
  if (m_progress) m_progress->setCurrentFile(u2q(name));
  return check();
}

Z7_COM7F_IMF(SimpleProgress::DeleteOperation(const wchar_t *name))
{
  if (m_progress) m_progress->setCurrentFile(QStringLiteral("Deleting %1").arg(u2q(name)));
  return check();
}

Z7_COM7F_IMF(SimpleProgress::OperationResult(Int32))
{
  if (m_progress) m_progress->setCompleted(0);
  return check();
}

Z7_COM7F_IMF(SimpleProgress::UpdateErrorMessage(const wchar_t *message))
{
  if (m_progress) m_progress->addMessage(u2q(message));
  return S_OK;
}

Z7_COM7F_IMF(SimpleProgress::SetNumFiles(UInt64 numFiles))
{
  if (m_progress) m_progress->setTotals(0, numFiles);
  return check();
}

Z7_COM7F_IMF(SimpleProgress::OpenFileError(const wchar_t *path, HRESULT errorCode))
{
  if (m_progress) m_progress->addMessage(QStringLiteral("Cannot open %1 (%2)").arg(u2q(path), hrText(errorCode)));
  return S_OK;
}

Z7_COM7F_IMF(SimpleProgress::ReadingFileError(const wchar_t *path, HRESULT errorCode))
{
  if (m_progress) m_progress->addMessage(QStringLiteral("Cannot read %1 (%2)").arg(u2q(path), hrText(errorCode)));
  return S_OK;
}

Z7_COM7F_IMF(SimpleProgress::ReportExtractResult(Int32, Int32, const wchar_t *))
{
  return S_OK;
}

Z7_COM7F_IMF(SimpleProgress::ReportUpdateOperation(UInt32, const wchar_t *name, Int32))
{
  if (m_progress) m_progress->setCurrentFile(u2q(name));
  return check();
}

Z7_COM7F_IMF(SimpleProgress::CryptoGetTextPassword(BSTR *password))
{
  if (!m_passwordDefined)
  {
    if (!m_prompts)
      return E_ABORT;
    QString pw;
    bool ok = false;
    m_prompts->askPassword(&pw, &ok, QStringLiteral("Archive password"));
    if (!ok)
      return E_ABORT;
    m_password = q2u(pw);
    m_passwordDefined = true;
  }
  return StringToBstr(m_password, password);
}

} // namespace

QString summarizeMessages(const QStringList &messages, int limit)
{
  QStringList lines = messages.mid(0, limit);
  if (messages.size() > limit)
    lines << QObject::tr("… and %1 more").arg(messages.size() - limit);
  return lines.join(QLatin1Char('\n'));
}

struct ArchiveSession::Impl
{
  CMyComPtr<IInFolderArchive> agent;
  CAgent *agentSpec = nullptr;
  CMyComPtr<IArchiveOpenCallback> openCallback;
  CMyComPtr<IInStream> stream;
  CMyComPtr<IFolderFolder> current;
  std::unique_ptr<OpenBridge> openBridge;
  QVector<CMyComPtr<IFolderFolder>> stack;
  QStringList stackNames;
  QString path;
  QString format;
  UString password;
  bool passwordDefined = false;
  bool open = false;

  CMyComPtr<IFolderFolder> rootFolder;
};

ArchiveSession::ArchiveSession() : d(std::make_unique<Impl>()) {}
ArchiveSession::~ArchiveSession() { close(); }

bool ArchiveSession::isOpen() const { return d->open; }
QString ArchiveSession::archivePath() const { return d->path; }
QString ArchiveSession::formatName() const { return d->format; }
QString ArchiveSession::password() const { return u2q(d->password); }

QStringList ArchiveSession::openWarnings() const
{
  QStringList out;
  if (!d->open || !d->agentSpec)
    return out;
  const CArchiveLink &link = d->agentSpec->_archiveLink;
  for (unsigned i = 0; i < link.Arcs.Size(); ++i)
  {
    const CArcErrorInfo &info = link.Arcs[i].ErrorInfo;
    const UInt32 flags = info.GetErrorFlags();
    if (flags & kpv_ErrorFlags_UnexpectedEnd)
      out << QObject::tr("The archive is truncated (unexpected end of file)");
    if (flags & (kpv_ErrorFlags_HeadersError | kpv_ErrorFlags_UnconfirmedStart))
      out << QObject::tr("The archive headers are damaged");
    if (flags & (kpv_ErrorFlags_DataError | kpv_ErrorFlags_CrcError))
      out << QObject::tr("The archive contains damaged data");
    if (!info.ErrorMessage.IsEmpty())
      out << u2q(info.ErrorMessage);
  }
  return out;
}

ArchiveSummary ArchiveSession::summary() const
{
  ArchiveSummary out;
  IInArchive *archive = d->open && d->agentSpec ? d->agentSpec->GetArchive() : nullptr;
  if (!archive)
    return out;
  const CArchiveLink &link = d->agentSpec->_archiveLink;
  out.volumes = 1 + int(link.VolumePaths.Size());
  out.archiveSize = quint64(QFileInfo(d->path).size()) + link.VolumesSize;

  const auto archiveProperty = [archive](PROPID id) {
    NCOM::CPropVariant prop;
    archive->GetArchiveProperty(id, &prop);
    return prop.vt == VT_EMPTY ? QString() : propToString(prop);
  };
  {
    NCOM::CPropVariant prop;
    if (archive->GetArchiveProperty(kpidSolid, &prop) == S_OK)
      out.solid = prop.vt == VT_BOOL && prop.boolVal != VARIANT_FALSE;
  }
  out.comment = archiveProperty(kpidComment);

  QSet<QString> methods;
  UInt32 count = 0;
  archive->GetNumberOfItems(&count);
  for (UInt32 i = 0; i < count; ++i)
  {
    NCOM::CPropVariant prop;
    if (archive->GetProperty(i, kpidIsDir, &prop) == S_OK && prop.vt == VT_BOOL && prop.boolVal != VARIANT_FALSE)
    {
      ++out.folders;
      continue;
    }
    ++out.files;
    prop.Clear();
    if (archive->GetProperty(i, kpidSize, &prop) == S_OK)
      out.unpackedSize += propToUInt64(prop);
    prop.Clear();
    if (archive->GetProperty(i, kpidEncrypted, &prop) == S_OK && prop.vt == VT_BOOL && prop.boolVal != VARIANT_FALSE)
      ++out.encryptedFiles;
    prop.Clear();
    if (methods.size() < 6 && archive->GetProperty(i, kpidMethod, &prop) == S_OK && prop.vt == VT_BSTR)
      methods.insert(u2q(prop.bstrVal));
    prop.Clear();
    if (archive->GetProperty(i, kpidMTime, &prop) == S_OK && prop.vt == VT_FILETIME)
    {
      const QDateTime time = fileTimeToDateTime(prop.filetime);
      if (time.isValid() && (!out.newest.isValid() || time > out.newest))
        out.newest = time;
    }
  }
  methods.remove(QString());
  out.methods = methods.values();
  out.methods.sort();
  return out;
}

QString ArchiveSession::relativePath() const
{
  return d->stackNames.join(QLatin1Char('/'));
}

QString ArchiveSession::currentPath() const
{
  QString s = d->path;
  for (const QString &n : d->stackNames)
    s += QLatin1Char('/') + n;
  return s;
}

QStringList ArchiveSession::breadcrumbs() const
{
  QStringList out;
  out << d->path;
  for (const QString &n : d->stackNames)
    out << n;
  return out;
}

void ArchiveSession::close()
{
  d->current.Release();
  d->rootFolder.Release();
  d->stack.clear();
  d->stackNames.clear();
  d->openCallback.Release();
  d->agent.Release();
  d->agentSpec = nullptr;
  d->stream.Release();
  d->openBridge.reset();
  d->path.clear();
  d->format.clear();
  d->password.Empty();
  d->passwordDefined = false;
  d->open = false;
}

bool ArchiveSession::open(const QString &path, const QString &formatHint,
                          ProgressState *progress, PromptDispatcher *prompts,
                          QString *error, const QString &password)
{
  close();
  if (error)
    error->clear();

  if (!SevenZipEngine::instance().initialize(error))
    return false;

  const QFileInfo fi(path);
  if (!fi.exists() || !fi.isFile())
  {
    if (error)
      *error = QStringLiteral("File does not exist: %1").arg(path);
    return false;
  }

  d->path = fi.absoluteFilePath();
  d->password = q2u(password);
  d->passwordDefined = !password.isEmpty();
  d->openBridge = std::make_unique<OpenBridge>(progress, prompts, password);

  CInFileStream *streamSpec = new CInFileStream;
  CMyComPtr<IInStream> stream = streamSpec;
  if (!streamSpec->Open(q2fs(d->path)))
  {
    if (error)
      *error = QStringLiteral("Cannot open file: %1").arg(d->path);
    return false;
  }
  d->stream = stream;

  COpenCallbackImp *cbSpec = new COpenCallbackImp;
  CMyComPtr<IArchiveOpenCallback> cb = cbSpec;
  cbSpec->Callback = d->openBridge.get();
  const FString folder = q2fs(fi.absolutePath() + QLatin1Char('/'));
  const HRESULT initRes = cbSpec->Init2(folder, q2fs(fi.fileName()));
  if (initRes != S_OK)
  {
    if (error)
      *error = QStringLiteral("Cannot initialize open callback (%1)").arg(hrText(initRes));
    return false;
  }
  d->openCallback = cb;

  CAgent *agentSpec = new CAgent;
  CMyComPtr<IInFolderArchive> agent = agentSpec;
  const UString pathU = q2u(d->path);
  const UString hintU = q2u(formatHint);
  BSTR typeBstr = nullptr;
  HRESULT res = agent->Open(stream, pathU, hintU.IsEmpty() ? L"" : hintU.Ptr(), &typeBstr, cb);
  if (typeBstr)
  {
    d->format = u2q(typeBstr, SysStringLen(typeBstr));
    SysFreeString(typeBstr);
  }

  if (res != S_OK && res != S_FALSE)
  {
    QString msg;
    const UString agentMsg = agentSpec->GetErrorMessage();
    if (!agentMsg.IsEmpty())
      msg = u2q(agentMsg);
    if (error)
      *error = msg.isEmpty()
          ? QStringLiteral("Cannot open archive (%1)").arg(hrText(res))
          : msg;
    return false;
  }

  CMyComPtr<IFolderFolder> root;
  const HRESULT bindRes = agent->BindToRootFolder(&root);
  if (bindRes != S_OK || !root)
  {
    if (error)
      *error = QStringLiteral("Cannot read archive folder (%1)").arg(hrText(bindRes));
    return false;
  }

  if (!agentSpec->_proxy && !agentSpec->_proxy2)
  {
    if (error)
      *error = QStringLiteral("The archive could not be read (wrong password or unsupported archive)");
    return false;
  }

  d->agent = agent;
  d->agentSpec = agentSpec;
  d->rootFolder = root;
  d->current = root;
  d->open = true;
  if (d->openBridge && d->openBridge->passwordDefined())
  {
    d->password = d->openBridge->password();
    d->passwordDefined = true;
  }
  if (progress)
  {
    progress->setTitle(QStringLiteral("7zipLX"));
    progress->setStatus(QStringLiteral("Archive opened"));
  }
  return true;
}

bool ArchiveSession::isCompressedTar() const
{
  static const QStringList compressors = {
      QStringLiteral("gzip"), QStringLiteral("bzip2"), QStringLiteral("xz"),
      QStringLiteral("zstd"), QStringLiteral("lzma"), QStringLiteral("lzma86"), QStringLiteral("Z")};
  if (!d->open || !d->stack.isEmpty() || !compressors.contains(d->format, Qt::CaseInsensitive) || itemCount() != 1)
    return false;
  if (item(0).name.endsWith(QLatin1String(".tar"), Qt::CaseInsensitive))
    return true;
  static const QStringList suffixes = {
      QStringLiteral(".tgz"), QStringLiteral(".tpz"), QStringLiteral(".taz"), QStringLiteral(".tbz"),
      QStringLiteral(".tbz2"), QStringLiteral(".txz"), QStringLiteral(".tzst"), QStringLiteral(".tlz")};
  for (const QString &suffix : suffixes)
    if (d->path.endsWith(suffix, Qt::CaseInsensitive))
      return true;
  return d->path.contains(QLatin1String(".tar."), Qt::CaseInsensitive);
}

int ArchiveSession::itemCount() const
{
  if (!d->open || !d->current || !d->agentSpec || (!d->agentSpec->_proxy && !d->agentSpec->_proxy2))
    return 0;
  UInt32 n = 0;
  if (d->current->GetNumberOfItems(&n) != S_OK)
    return 0;
  return int(n);
}

ArchiveEntryInfo ArchiveSession::item(int index) const
{
  ArchiveEntryInfo out;
  if (!d->open || !d->current || index < 0 || !d->agentSpec || (!d->agentSpec->_proxy && !d->agentSpec->_proxy2))
    return out;

  NCOM::CPropVariant prop;
  auto get = [&](PROPID id) -> PROPVARIANT * {
    prop.Clear();
    if (d->current->GetProperty(UInt32(index), id, &prop) == S_OK)
      return &prop;
    return nullptr;
  };

  if (PROPVARIANT *p = get(kpidName))
    out.name = propToString(*p);
  if (PROPVARIANT *p = get(kpidPath))
    out.path = propToString(*p);
  if (out.name.isEmpty())
    out.name = out.path;
  if (PROPVARIANT *p = get(kpidIsDir))
    out.isDir = propToBool(*p);
  if (PROPVARIANT *p = get(kpidSize))
    out.size = propToUInt64(*p);
  if (PROPVARIANT *p = get(kpidPackSize))
    out.packedSize = propToUInt64(*p);
  if (PROPVARIANT *p = get(kpidMTime); p && p->vt == VT_FILETIME)
    out.modified = fileTimeToDateTime(p->filetime);
  if (PROPVARIANT *p = get(kpidCTime); p && p->vt == VT_FILETIME)
    out.created = fileTimeToDateTime(p->filetime);
  if (PROPVARIANT *p = get(kpidATime); p && p->vt == VT_FILETIME)
    out.accessed = fileTimeToDateTime(p->filetime);
  if (PROPVARIANT *p = get(kpidAttrib))
    out.attrib = UInt32(propToUInt64(*p));
  if (PROPVARIANT *p = get(kpidCRC); p && (p->vt == VT_UI4 || p->vt == VT_UI8))
  {
    out.crc = UInt32(propToUInt64(*p));
    out.hasCrc = true;
  }
  if (PROPVARIANT *p = get(kpidEncrypted))
    out.isEncrypted = propToBool(*p);
  if (PROPVARIANT *p = get(kpidMethod))
    out.method = propToString(*p);
  if (PROPVARIANT *p = get(kpidType))
    out.type = propToString(*p);
  if (PROPVARIANT *p = get(kpidComment))
    out.comment = propToString(*p);
  if (PROPVARIANT *p = get(kpidIsAltStream))
    out.isAltStream = propToBool(*p);

  if (out.name.endsWith(QLatin1Char('/')))
    out.isDir = true;
  return out;
}

bool ArchiveSession::enter(int index)
{
  if (!d->open || !d->current || index < 0 || !d->agentSpec)
    return false;
  CMyComPtr<IFolderFolder> next;
  if (d->current->BindToFolder(UInt32(index), &next) != S_OK || !next)
    return false;
  ArchiveEntryInfo info = item(index);
  d->stack.append(d->current);
  d->stackNames.append(info.name);
  d->current = next;
  return true;
}

bool ArchiveSession::enterPath(const QString &relativePath)
{
  if (!d->open || !d->current)
    return false;
  while (!d->stack.isEmpty())
  {
    if (!up())
      return false;
  }
  const QStringList parts = relativePath.split(QLatin1Char('/'), Qt::SkipEmptyParts);
  for (const QString &part : parts)
  {
    int found = -1;
    const int count = itemCount();
    for (int i = 0; i < count; ++i)
    {
      const ArchiveEntryInfo entry = item(i);
      if (entry.isDir && entry.name == part)
      {
        found = i;
        break;
      }
    }
    if (found < 0 || !enter(found))
      return false;
  }
  return true;
}

bool ArchiveSession::up()
{
  if (!d->open || d->stack.isEmpty())
    return false;
  d->current = d->stack.takeLast();
  if (!d->stackNames.isEmpty())
    d->stackNames.removeLast();
  return true;
}

bool ArchiveSession::setFlatMode(bool flat)
{
  if (!d->open || !d->current)
    return false;
  CMyComPtr<IFolderSetFlatMode> flatMode;
  if (d->current->QueryInterface(IID_IFolderSetFlatMode, (void **)&flatMode) != S_OK || !flatMode)
    return false;
  if (flatMode->SetFlatMode(flat ? 1 : 0) != S_OK)
    return false;
  if (d->current->LoadItems() != S_OK)
    return false;
  d->stack.clear();
  d->stackNames.clear();
  d->rootFolder = d->current;
  return true;
}

bool ArchiveSession::root()
{
  if (!d->open || !d->agent)
    return false;
  CMyComPtr<IFolderFolder> root;
  if (d->agent->BindToRootFolder(&root) != S_OK || !root)
    return false;
  d->current = root;
  d->stack.clear();
  d->stackNames.clear();
  return true;
}

OperationResult ArchiveSession::extract(const QVector<int> &selectedIndices,
                                       const QString &outputDir,
                                       bool testMode,
                                       ProgressState *progress,
                                       PromptDispatcher *prompts,
                                       const QString &password)
{
  ExtractOptions options;
  options.outputDir = outputDir;
  options.testMode = testMode;
  options.password = password;
  return extract(selectedIndices, options, progress, prompts);
}

OperationResult ArchiveSession::extract(const QVector<int> &selectedIndices,
                                       const ExtractOptions &options,
                                       ProgressState *progress,
                                       PromptDispatcher *prompts)
{
  const QString &outputDir = options.outputDir;
  const bool testMode = options.testMode;
  const QString &password = options.password;
  OperationResult result;
  if (!d->open || !d->current)
  {
    result.error = QStringLiteral("No archive is open");
    return result;
  }

  if (!testMode)
  {
    QDir dir;
    if (!outputDir.isEmpty() && !dir.mkpath(outputDir))
    {
      result.error = QStringLiteral("Cannot create output directory: %1").arg(outputDir);
      return result;
    }
  }

  CUIntVector indices;
  if (selectedIndices.isEmpty())
  {
    const int n = itemCount();
    indices.Reserve(n);
    for (int i = 0; i < n; ++i)
      indices.Add(UInt32(i));
  }
  else
  {
    indices.Reserve(selectedIndices.size());
    for (int i : selectedIndices)
      if (i >= 0 && i < itemCount())
        indices.Add(UInt32(i));
  }

  if (indices.IsEmpty())
  {
    result.error = QStringLiteral("No items selected");
    return result;
  }

  if (progress)
  {
    progress->setTitle(testMode ? QStringLiteral("Testing archive") : QStringLiteral("Extracting archive"));
    progress->setStatus(testMode ? QStringLiteral("Testing...") : QStringLiteral("Extracting..."));
  }

  ExtractBridge *bridgeSpec = new ExtractBridge(progress, prompts, password);
  CMyComPtr<IFolderArchiveExtractCallback> bridge = bridgeSpec;

  NExtract::NPathMode::EEnum pathMode = NExtract::NPathMode::kFullPaths;
  switch (options.pathMode)
  {
    case 1: pathMode = NExtract::NPathMode::kCurPaths; break;
    case 2: pathMode = NExtract::NPathMode::kNoPaths; break;
    case 3: pathMode = NExtract::NPathMode::kAbsPaths; break;
    default: pathMode = NExtract::NPathMode::kFullPaths; break;
  }
  NExtract::NOverwriteMode::EEnum overwriteMode = NExtract::NOverwriteMode::kAsk;
  switch (options.overwriteMode)
  {
    case 1: overwriteMode = NExtract::NOverwriteMode::kOverwrite; break;
    case 2: overwriteMode = NExtract::NOverwriteMode::kSkip; break;
    case 3: overwriteMode = NExtract::NOverwriteMode::kRename; break;
    case 4: overwriteMode = NExtract::NOverwriteMode::kRenameExisting; break;
    default: overwriteMode = NExtract::NOverwriteMode::kAsk; break;
  }

  CMyComPtr<IArchiveFolder> archiveFolder;
  if (d->current->QueryInterface(IID_IArchiveFolder, (void **)&archiveFolder) != S_OK || !archiveFolder)
  {
    result.error = QStringLiteral("Archive folder does not support extraction");
    return result;
  }

  const UString outDirU = q2u(testMode ? QString() : outputDir);
  const HRESULT res = archiveFolder->Extract(
      indices.ConstData(), indices.Size(),
      options.includeAltStreams ? 1 : 0, 0,
      pathMode,
      overwriteMode,
      outDirU.IsEmpty() ? L"" : outDirU.Ptr(),
      testMode ? 1 : 0,
      bridge);

  result.messages = bridgeSpec->messages();
  result.files = bridgeSpec->files();
  result.folders = bridgeSpec->folders();
  result.errors = bridgeSpec->errors();
  result.wrongPassword = bridgeSpec->wrongPassword();
  if (testMode && res == S_OK)
  {
    // Damage outside the item data (truncated file, bad headers) is only
    // reported while opening; a test has to mention it as well.
    const QStringList warnings = openWarnings();
    result.messages = warnings + result.messages;
    result.errors += quint64(warnings.size());
  }
  if (res == E_ABORT)
  {
    result.canceled = true;
    result.error = QStringLiteral("Operation canceled");
  }
  else if (res != S_OK)
  {
    result.error = QStringLiteral("Extraction failed: %1").arg(systemErrorText(res));
    if (!result.messages.isEmpty())
      result.error += QStringLiteral("\n\n") + summarizeMessages(result.messages);
  }
  else if (result.errors != 0)
  {
    result.error = (testMode ? QObject::tr("%1 problem(s) found in the archive:").arg(result.errors)
                             : QObject::tr("%1 item(s) could not be extracted correctly:").arg(result.errors)) +
                   QStringLiteral("\n\n") + summarizeMessages(result.messages);
  }
  else
  {
    result.ok = true;
  }

  if (progress)
    progress->setStatus(result.canceled ? QStringLiteral("Canceled")
                                        : (result.ok ? QStringLiteral("Finished") : QStringLiteral("Failed")));
  return result;
}

OperationResult ArchiveSession::hashItems(const QVector<int> &selectedIndices,
                                         const QStringList &methods,
                                         QStringList *lines,
                                         ProgressState *progress,
                                         PromptDispatcher *prompts)
{
  OperationResult result;
  if (lines)
    lines->clear();
  if (!d->open || !d->current || !d->agentSpec)
  {
    result.error = QStringLiteral("No archive is open");
    return result;
  }
  IInArchive *archive = d->agentSpec->GetArchive();
  if (!archive)
  {
    result.error = QStringLiteral("The archive engine is not available");
    return result;
  }

  CUIntVector selected;
  if (selectedIndices.isEmpty())
  {
    const int n = itemCount();
    selected.Reserve(n);
    for (int i = 0; i < n; ++i)
      selected.Add(UInt32(i));
  }
  else
  {
    selected.Reserve(selectedIndices.size());
    for (int i : selectedIndices)
      if (i >= 0 && i < itemCount())
        selected.Add(UInt32(i));
  }
  if (selected.IsEmpty())
  {
    result.error = QStringLiteral("No items selected");
    return result;
  }

  CUIntVector realIndices;
  CAgentFolder *folder = static_cast<CAgentFolder *>(d->current.Interface());
  folder->GetRealIndices(selected.ConstData(), selected.Size(), false, false, realIndices);
  if (realIndices.IsEmpty())
  {
    result.error = QStringLiteral("No items selected");
    return result;
  }

  if (progress)
  {
    progress->setTitle(QStringLiteral("Hashing archive items"));
    progress->setStatus(QStringLiteral("Preparing..."));
  }

  HashExtractBridge *bridgeSpec = new HashExtractBridge(progress, prompts, password());
  CMyComPtr<IArchiveExtractCallback> bridge = bridgeSpec;

  QHash<UInt32, UString> paths;
  QHash<UInt32, bool> dirs;
  UInt64 totalSize = 0;
  for (unsigned i = 0; i < realIndices.Size(); ++i)
  {
    const UInt32 index = realIndices[i];
    UString path;
    NCOM::CPropVariant prop;
    if (archive->GetProperty(index, kpidPath, &prop) == S_OK)
    {
      if (prop.vt == VT_BSTR)
        path = prop.bstrVal;
      else if (prop.vt == VT_EMPTY)
        prop.Clear();
    }
    if (path.IsEmpty())
    {
      NCOM::CPropVariant name;
      if (archive->GetProperty(index, kpidName, &name) == S_OK && name.vt == VT_BSTR)
        path = name.bstrVal;
    }
    paths.insert(index, path);

    NCOM::CPropVariant isDirProp;
    const bool isDir = archive->GetProperty(index, kpidIsDir, &isDirProp) == S_OK &&
                       isDirProp.vt == VT_BOOL && isDirProp.boolVal != VARIANT_FALSE;
    dirs.insert(index, isDir);
    if (!isDir)
    {
      NCOM::CPropVariant sizeProp;
      if (archive->GetProperty(index, kpidSize, &sizeProp) == S_OK && sizeProp.vt == VT_UI8)
        totalSize += sizeProp.uhVal.QuadPart;
    }
  }
  bridgeSpec->setItems(paths, dirs);
  if (progress)
    progress->setTotals(totalSize, realIndices.Size());

  UStringVector methodNames;
  if (methods.isEmpty())
    methodNames.Add(UString("SHA256"));
  else
    for (const QString &method : methods)
      methodNames.Add(q2u(method));

  HRESULT methodResult;
#ifdef Z7_EXTERNAL_CODECS
  methodResult = bridgeSpec->bundle.SetMethods(SevenZipEngine::instance().externalCodecs(), methodNames);
#else
  methodResult = bridgeSpec->bundle.SetMethods(methodNames);
#endif
  if (methodResult != S_OK)
  {
    result.error = QStringLiteral("Unsupported hash method");
    return result;
  }

  HRESULT res = E_FAIL;
  try
  {
    res = archive->Extract(realIndices.ConstData(), realIndices.Size(), 0, bridge);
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
    result.error = QStringLiteral("Unknown error while hashing");
  }

  result.messages = bridgeSpec->messages();
  result.files = bridgeSpec->bundle.NumFiles;
  result.unpackedSize = bridgeSpec->bundle.FilesSize;
  if (lines)
  {
    const CHashBundle &bundle = bridgeSpec->hashBundle();
    for (unsigned i = 0; i < bundle.Hashers.Size(); ++i)
    {
      const CHasherState &h = bundle.Hashers[i];
      char buf[k_HashCalc_DigestSize_Max * 2 + 1];
      h.WriteToString(k_HashCalc_Index_DataSum, buf);
      lines->append(QStringLiteral("%1: %2").arg(QString::fromUtf8(h.Name.Ptr()), QString::fromLatin1(buf)));
      if (bundle.NumFiles + bundle.NumDirs > 1)
      {
        h.WriteToString(k_HashCalc_Index_NamesSum, buf);
        lines->append(QStringLiteral("%1(names): %2").arg(QString::fromUtf8(h.Name.Ptr()), QString::fromLatin1(buf)));
      }
    }
    if (bundle.NumErrors != 0)
      lines->append(QStringLiteral("Errors: %1").arg(bundle.NumErrors));
    for (const QString &message : bridgeSpec->messages())
      lines->append(message);
    result.details = *lines;
  }

  if (res == E_ABORT)
  {
    result.canceled = true;
    result.error = QStringLiteral("Operation canceled");
  }
  else if (res != S_OK)
  {
    if (result.error.isEmpty())
      result.error = QStringLiteral("Hashing failed (%1)").arg(hrText(res));
  }
  else
  {
    result.ok = true;
  }

  if (progress)
  {
    progress->setStatus(result.canceled ? QStringLiteral("Canceled")
                                        : (result.ok ? QStringLiteral("Finished") : QStringLiteral("Failed")));
    for (const QString &m : result.messages)
      progress->addMessage(m);
  }
  return result;
}


bool ArchiveSession::rebindAfterEdit(const QStringList &pathNames)
{
  d->stack.clear();
  d->stackNames.clear();
  d->current.Release();
  d->rootFolder.Release();
  if (!d->agent)
  {
    d->open = false;
    return false;
  }
  CMyComPtr<IFolderFolder> root;
  if (d->agent->BindToRootFolder(&root) != S_OK || !root)
  {
    d->open = false;
    return false;
  }
  d->rootFolder = root;
  d->current = root;
  for (const QString &name : pathNames)
  {
    if (name.isEmpty())
      continue;
    int found = -1;
    const int count = itemCount();
    for (int i = 0; i < count; ++i)
    {
      const ArchiveEntryInfo entry = item(i);
      if (entry.isDir && entry.name == name)
      {
        found = i;
        break;
      }
    }
    if (found < 0)
      break;
    if (!enter(found))
      break;
  }
  return true;
}

OperationResult ArchiveSession::deleteItems(const QVector<int> &selectedIndices,
                                           ProgressState *progress,
                                           PromptDispatcher *prompts)
{
  OperationResult result;
  if (!d->open || !d->current)
  {
    result.error = QStringLiteral("No archive is open");
    return result;
  }
  if (selectedIndices.isEmpty())
  {
    result.error = QStringLiteral("No items selected");
    return result;
  }
  CMyComPtr<IFolderOperations> ops;
  if (d->current->QueryInterface(IID_IFolderOperations, (void **)&ops) != S_OK || !ops)
  {
    result.error = QStringLiteral("This archive does not support editing");
    return result;
  }
  CUIntVector indices;
  for (int i : selectedIndices)
    if (i >= 0 && i < itemCount())
      indices.Add(UInt32(i));
  if (indices.IsEmpty())
  {
    result.error = QStringLiteral("No items selected");
    return result;
  }
  const QStringList pathNames = d->stackNames;
  SimpleProgress *progressSpec = new SimpleProgress(progress, prompts, d->password, d->passwordDefined);
  CMyComPtr<IProgress> progressPtr = progressSpec;
  if (progress)
  {
    progress->setTitle(QStringLiteral("Updating archive"));
    progress->setStatus(QStringLiteral("Deleting items..."));
  }
  const HRESULT res = ops->Delete(indices.ConstData(), indices.Size(), progressPtr);
  const bool rebound = rebindAfterEdit(pathNames);
  if (res == E_ABORT)
  {
    result.canceled = true;
    result.error = QStringLiteral("Operation canceled");
  }
  else if (res != S_OK)
  {
    result.error = QStringLiteral("Cannot delete items (%1)").arg(hrText(res));
  }
  else if (!rebound)
  {
    result.error = QStringLiteral("The archive was modified but could not be reopened");
  }
  else
  {
    result.ok = true;
  }
  return result;
}

OperationResult ArchiveSession::setComment(int index, const QString &comment,
                                           ProgressState *progress, PromptDispatcher *prompts)
{
  OperationResult result;
  if (!d->open || !d->current || index < 0)
  {
    result.error = QStringLiteral("Invalid selection");
    return result;
  }
  CMyComPtr<IFolderOperations> ops;
  if (d->current->QueryInterface(IID_IFolderOperations, (void **)&ops) != S_OK || !ops)
  {
    result.error = QStringLiteral("This archive does not support comments");
    return result;
  }
  const QStringList pathNames = d->stackNames;
  SimpleProgress *progressSpec = new SimpleProgress(progress, prompts, d->password, d->passwordDefined);
  CMyComPtr<IProgress> progressPtr = progressSpec;
  if (progress)
  {
    progress->setTitle(QStringLiteral("Updating archive"));
    progress->setStatus(QStringLiteral("Saving comment..."));
  }
  NCOM::CPropVariant prop;
  prop = q2u(comment);
  const HRESULT res = ops->SetProperty(UInt32(index), kpidComment, &prop, progressPtr);
  const bool rebound = rebindAfterEdit(pathNames);
  if (res == E_ABORT)
  {
    result.canceled = true;
    result.error = QStringLiteral("Operation canceled");
  }
  else if (res != S_OK)
  {
    result.error = QStringLiteral("Cannot save comment (%1)").arg(hrText(res));
  }
  else if (!rebound)
  {
    result.error = QStringLiteral("The archive was modified but could not be reopened");
  }
  else
  {
    result.ok = true;
  }
  return result;
}

OperationResult ArchiveSession::renameItem(int index, const QString &newName,
                                           ProgressState *progress,
                                           PromptDispatcher *prompts)
{
  OperationResult result;
  if (!d->open || !d->current || index < 0 || newName.isEmpty())
  {
    result.error = QStringLiteral("Invalid selection");
    return result;
  }
  CMyComPtr<IFolderOperations> ops;
  if (d->current->QueryInterface(IID_IFolderOperations, (void **)&ops) != S_OK || !ops)
  {
    result.error = QStringLiteral("This archive does not support editing");
    return result;
  }
  const QStringList pathNames = d->stackNames;
  SimpleProgress *progressSpec = new SimpleProgress(progress, prompts, d->password, d->passwordDefined);
  CMyComPtr<IProgress> progressPtr = progressSpec;
  if (progress)
  {
    progress->setTitle(QStringLiteral("Updating archive"));
    progress->setStatus(QStringLiteral("Renaming item..."));
  }
  const HRESULT res = ops->Rename(UInt32(index), q2u(newName), progressPtr);
  const bool rebound = rebindAfterEdit(pathNames);
  if (res == E_ABORT)
  {
    result.canceled = true;
    result.error = QStringLiteral("Operation canceled");
  }
  else if (res != S_OK)
  {
    result.error = QStringLiteral("Cannot rename item (%1)").arg(hrText(res));
  }
  else if (!rebound)
  {
    result.error = QStringLiteral("The archive was modified but could not be reopened");
  }
  else
  {
    result.ok = true;
  }
  return result;
}

OperationResult ArchiveSession::createFolder(const QString &name, ProgressState *progress,
                                             PromptDispatcher *prompts)
{
  OperationResult result;
  if (!d->open || !d->current || name.isEmpty())
  {
    result.error = QStringLiteral("Invalid folder name");
    return result;
  }
  CMyComPtr<IFolderOperations> ops;
  if (d->current->QueryInterface(IID_IFolderOperations, (void **)&ops) != S_OK || !ops)
  {
    result.error = QStringLiteral("This archive does not support editing");
    return result;
  }
  const QStringList pathNames = d->stackNames;
  SimpleProgress *progressSpec = new SimpleProgress(progress, prompts, d->password, d->passwordDefined);
  CMyComPtr<IProgress> progressPtr = progressSpec;
  if (progress)
  {
    progress->setTitle(QStringLiteral("Updating archive"));
    progress->setStatus(QStringLiteral("Creating folder..."));
  }
  const HRESULT res = ops->CreateFolder(q2u(name), progressPtr);
  const bool rebound = rebindAfterEdit(pathNames);
  if (res == E_ABORT)
  {
    result.canceled = true;
    result.error = QStringLiteral("Operation canceled");
  }
  else if (res != S_OK)
  {
    result.error = QStringLiteral("Cannot create folder (%1)").arg(hrText(res));
  }
  else if (!rebound)
  {
    result.error = QStringLiteral("The archive was modified but could not be reopened");
  }
  else
  {
    result.ok = true;
  }
  return result;
}
