#pragma once

#include <QString>
#include <QStringList>
#include <QVector>

#include "ArchiveSession.h"

// Checksum lists in the format of sha256sum and friends, so files written
// here verify with coreutils and the other way round.

struct ChecksumEntry
{
  enum class State { Ok, Mismatch, Missing, Unreadable };
  QString name; // as written in the list
  State state = State::Ok;
};

// Method names: "SHA256", "SHA512", "SHA1", "MD5".
QStringList checksumMethods();

// True for SHA256SUMS, photos.sha256, disc.md5 and similar names.
bool isChecksumFileName(const QString &fileName);

// "photos.zip" -> "photos.zip.sha256"; several inputs -> "SHA256SUMS".
QString checksumFilePath(const QStringList &inputs, const QString &method);

// Hashes the inputs (folders recursively) and writes the list.  Names are
// stored relative to the folder of outputPath.
OperationResult createChecksumFile(const QStringList &inputs, const QString &method,
                                   const QString &outputPath, ProgressState *progress);

// Checks every file named in the list.  ok is true only when all match.
OperationResult verifyChecksumFile(const QString &path, QVector<ChecksumEntry> *entries,
                                   ProgressState *progress);
