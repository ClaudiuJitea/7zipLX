#include "ChecksumFile.h"

#include "ProgressState.h"

#include <QCryptographicHash>
#include <QDir>
#include <QDirIterator>
#include <QFile>
#include <QFileInfo>
#include <QObject>
#include <QRegularExpression>
#include <QSaveFile>
#include <QSet>

namespace {

bool algorithmForName(const QString &method, QCryptographicHash::Algorithm *algorithm)
{
  const QString name = method.toUpper().remove(QLatin1Char('-'));
  if (name == QLatin1String("SHA256")) *algorithm = QCryptographicHash::Sha256;
  else if (name == QLatin1String("SHA512")) *algorithm = QCryptographicHash::Sha512;
  else if (name == QLatin1String("SHA384")) *algorithm = QCryptographicHash::Sha384;
  else if (name == QLatin1String("SHA224")) *algorithm = QCryptographicHash::Sha224;
  else if (name == QLatin1String("SHA1")) *algorithm = QCryptographicHash::Sha1;
  else if (name == QLatin1String("MD5")) *algorithm = QCryptographicHash::Md5;
  else return false;
  return true;
}

bool algorithmForDigest(const QString &hex, QCryptographicHash::Algorithm *algorithm)
{
  switch (hex.size())
  {
    case 32: *algorithm = QCryptographicHash::Md5; return true;
    case 40: *algorithm = QCryptographicHash::Sha1; return true;
    case 56: *algorithm = QCryptographicHash::Sha224; return true;
    case 64: *algorithm = QCryptographicHash::Sha256; return true;
    case 96: *algorithm = QCryptographicHash::Sha384; return true;
    case 128: *algorithm = QCryptographicHash::Sha512; return true;
    default: return false;
  }
}

// Empty when the file cannot be read or the job was canceled.
QString hashFile(const QString &path, QCryptographicHash::Algorithm algorithm,
                 ProgressState *progress, quint64 *done)
{
  QFile file(path);
  if (!file.open(QIODevice::ReadOnly))
    return {};
  QCryptographicHash hash(algorithm);
  QByteArray buffer(1 << 20, Qt::Uninitialized);
  for (;;)
  {
    if (progress && progress->isCanceled())
      return {};
    const qint64 n = file.read(buffer.data(), buffer.size());
    if (n < 0)
      return {};
    if (n == 0)
      break;
    hash.addData(QByteArray::fromRawData(buffer.constData(), int(n)));
    *done += quint64(n);
    if (progress)
      progress->setCompleted(*done);
  }
  return QString::fromLatin1(hash.result().toHex());
}

// coreutils escapes backslashes and newlines and marks the line with "\".
QString escapeName(QString name, bool *escaped)
{
  *escaped = name.contains(QLatin1Char('\\')) || name.contains(QLatin1Char('\n'));
  if (*escaped)
  {
    name.replace(QLatin1Char('\\'), QLatin1String("\\\\"));
    name.replace(QLatin1Char('\n'), QLatin1String("\\n"));
  }
  return name;
}

QString unescapeName(const QString &name)
{
  QString out;
  for (int i = 0; i < name.size(); ++i)
  {
    if (name.at(i) == QLatin1Char('\\') && i + 1 < name.size())
    {
      ++i;
      out += name.at(i) == QLatin1Char('n') ? QLatin1Char('\n') : name.at(i);
    }
    else
    {
      out += name.at(i);
    }
  }
  return out;
}

struct ParsedLine
{
  QString digest;
  QString name;
  QCryptographicHash::Algorithm algorithm = QCryptographicHash::Sha256;
};

QVector<ParsedLine> parseList(const QString &text)
{
  static const QRegularExpression gnu(QStringLiteral("^(\\\\?)([0-9a-fA-F]{32,128}) [ *](.+)$"));
  static const QRegularExpression bsd(QStringLiteral("^([A-Za-z0-9-]+) \\((.+)\\) = ([0-9a-fA-F]{32,128})$"));
  QVector<ParsedLine> out;
  const QStringList lines = text.split(QLatin1Char('\n'), Qt::SkipEmptyParts);
  for (QString line : lines)
  {
    if (line.endsWith(QLatin1Char('\r')))
      line.chop(1);
    ParsedLine parsed;
    QRegularExpressionMatch match = gnu.match(line);
    if (match.hasMatch())
    {
      parsed.digest = match.captured(2).toLower();
      parsed.name = match.captured(1).isEmpty() ? match.captured(3) : unescapeName(match.captured(3));
      if (algorithmForDigest(parsed.digest, &parsed.algorithm))
        out << parsed;
      continue;
    }
    match = bsd.match(line);
    if (match.hasMatch() && algorithmForName(match.captured(1), &parsed.algorithm))
    {
      parsed.name = match.captured(2);
      parsed.digest = match.captured(3).toLower();
      out << parsed;
    }
  }
  return out;
}

OperationResult canceledResult()
{
  OperationResult result;
  result.canceled = true;
  result.error = QObject::tr("Operation canceled");
  return result;
}

} // namespace

QStringList checksumMethods()
{
  return {QStringLiteral("SHA256"), QStringLiteral("SHA512"), QStringLiteral("SHA1"), QStringLiteral("MD5")};
}

bool isChecksumFileName(const QString &fileName)
{
  const QString name = QFileInfo(fileName).fileName();
  static const QRegularExpression pattern(
      QStringLiteral("(\\.(sha256|sha512|sha384|sha224|sha1|md5)(sum|sums)?|^(sha256|sha512|sha384|sha224|sha1|md5)sums?(\\.txt)?)$"),
      QRegularExpression::CaseInsensitiveOption);
  return pattern.match(name).hasMatch();
}

QString checksumFilePath(const QStringList &inputs, const QString &method)
{
  if (inputs.isEmpty())
    return {};
  const QFileInfo first(inputs.first());
  if (inputs.size() == 1)
    return first.absoluteFilePath() + QLatin1Char('.') + method.toLower();
  return first.absolutePath() + QLatin1Char('/') + method.toUpper() + QStringLiteral("SUMS");
}

OperationResult createChecksumFile(const QStringList &inputs, const QString &method,
                                   const QString &outputPath, ProgressState *progress)
{
  OperationResult result;
  QCryptographicHash::Algorithm algorithm;
  if (!algorithmForName(method, &algorithm))
  {
    result.error = QObject::tr("Unknown checksum method: %1").arg(method);
    return result;
  }
  const QFileInfo output(outputPath);
  const QDir base(output.absolutePath());
  QStringList files;
  quint64 total = 0;
  const auto add = [&](const QFileInfo &info) {
    if (info.absoluteFilePath() == output.absoluteFilePath())
      return;
    files << info.absoluteFilePath();
    total += quint64(info.size());
  };
  for (const QString &input : inputs)
  {
    const QFileInfo info(input);
    if (info.isDir())
    {
      QDirIterator it(info.absoluteFilePath(), QDir::Files | QDir::Hidden, QDirIterator::Subdirectories);
      while (it.hasNext())
      {
        if (progress && progress->isCanceled())
          return canceledResult();
        it.next();
        add(it.fileInfo());
      }
    }
    else
    {
      add(info);
    }
  }
  files.sort();
  files.removeDuplicates();
  if (files.isEmpty())
  {
    result.error = QObject::tr("There are no files to hash.");
    return result;
  }
  if (progress)
  {
    progress->setTitle(QObject::tr("Creating checksum file"));
    progress->setTotals(total, quint64(files.size()));
  }

  QByteArray list;
  quint64 done = 0;
  for (const QString &file : files)
  {
    const QString name = base.relativeFilePath(file);
    if (progress)
      progress->setCurrentFile(name);
    const QString digest = hashFile(file, algorithm, progress, &done);
    if (progress && progress->isCanceled())
      return canceledResult();
    if (digest.isEmpty())
    {
      ++result.errors;
      result.messages << QObject::tr("Cannot read %1").arg(name);
      continue;
    }
    bool escaped = false;
    const QString written = escapeName(name, &escaped);
    list += (escaped ? "\\" : "") + digest.toLatin1() + "  " + written.toUtf8() + '\n';
    ++result.files;
    if (progress)
      progress->setCompleted(done, result.files);
  }
  if (result.errors != 0)
  {
    // An incomplete list would pass verification and hide the problem.
    result.error = QObject::tr("Some files could not be read, so no checksum file was written:") +
                   QStringLiteral("\n\n") + summarizeMessages(result.messages);
    return result;
  }
  QSaveFile out(output.absoluteFilePath());
  if (!out.open(QIODevice::WriteOnly) || out.write(list) != list.size() || !out.commit())
  {
    result.error = QObject::tr("Cannot write %1: %2").arg(output.absoluteFilePath(), out.errorString());
    return result;
  }
  result.ok = true;
  return result;
}

OperationResult verifyChecksumFile(const QString &path, QVector<ChecksumEntry> *entries,
                                   ProgressState *progress)
{
  OperationResult result;
  QFile file(path);
  if (!file.open(QIODevice::ReadOnly))
  {
    result.error = QObject::tr("Cannot open %1: %2").arg(path, file.errorString());
    return result;
  }
  constexpr qint64 kMaxListSize = 64 * 1024 * 1024;
  const QVector<ParsedLine> lines =
      file.size() > kMaxListSize ? QVector<ParsedLine>() : parseList(QString::fromUtf8(file.readAll()));
  if (lines.isEmpty())
  {
    result.error = QObject::tr("%1 does not contain any checksums.").arg(QFileInfo(path).fileName());
    return result;
  }
  const QDir base(QFileInfo(path).absolutePath());
  if (progress)
  {
    quint64 total = 0;
    for (const ParsedLine &line : lines)
      total += quint64(QFileInfo(base.absoluteFilePath(line.name)).size());
    progress->setTitle(QObject::tr("Verifying checksums"));
    progress->setTotals(total, quint64(lines.size()));
  }
  quint64 done = 0;
  quint64 checked = 0;
  for (const ParsedLine &line : lines)
  {
    ChecksumEntry entry;
    entry.name = line.name;
    const QString target = base.absoluteFilePath(line.name);
    if (progress)
      progress->setCurrentFile(line.name);
    if (!QFileInfo(target).isFile())
    {
      entry.state = ChecksumEntry::State::Missing;
      result.messages << QObject::tr("Missing: %1").arg(line.name);
    }
    else
    {
      const QString digest = hashFile(target, line.algorithm, progress, &done);
      if (progress && progress->isCanceled())
        return canceledResult();
      if (digest.isEmpty())
      {
        entry.state = ChecksumEntry::State::Unreadable;
        result.messages << QObject::tr("Cannot read: %1").arg(line.name);
      }
      else if (digest != line.digest)
      {
        entry.state = ChecksumEntry::State::Mismatch;
        result.messages << QObject::tr("Does not match: %1").arg(line.name);
      }
    }
    if (entry.state == ChecksumEntry::State::Ok)
      ++result.files;
    else
      ++result.errors;
    if (entries)
      entries->append(entry);
    if (progress)
      progress->setCompleted(done, ++checked);
  }
  result.ok = result.errors == 0;
  if (!result.ok)
    result.error = QObject::tr("%1 of %2 file(s) failed the check:").arg(result.errors).arg(lines.size()) +
                   QStringLiteral("\n\n") + summarizeMessages(result.messages);
  return result;
}
