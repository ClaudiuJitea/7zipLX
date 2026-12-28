#pragma once

#include <QString>
#include <QStringList>

#include "ArchiveSession.h"

class ProgressState;
class PromptDispatcher;

struct CompressOptions
{
  QString archivePath;
  QString archiveSubdir;         // folder inside the archive for new items
  int formatIndex = -1;          // -1: infer from archive extension
  int level = 5;
  int numThreads = -1;           // -1: automatic
  QString method;                // empty: format default
  quint64 dictionary = 0;        // 0: format default
  bool solid = false;            // force solid mode on
  QString solidBlock;            // 7z solid setting ("off", "on", "64m"); empty: default
  quint64 volumeSize = 0;        // 0: single volume
  QString password;
  bool encryptHeaders = false;
  QString zipEncryption;         // "AES256" or "ZipCrypto"; empty: engine default
  bool storeSymlinks = false;    // keep symbolic links as links instead of following them
  // Set to "gzip", "bzip2" or "xz" to wrap a tar archive in that compressor.
  // formatIndex is ignored then; level, method and dictionary apply to it.
  QString tarCompressor;
};

OperationResult compressFiles(const QStringList &files,
                              const CompressOptions &options,
                              ProgressState *progress,
                              PromptDispatcher *prompts);

// What the user-facing "create archive" commands run: checks that the format
// can hold the inputs, optionally replaces an existing archive (the old one
// stays until the new one is complete) and optionally trashes the sources
// (only when every one of them was stored).
struct CreateArchiveOptions : CompressOptions
{
  bool replaceExisting = false;
  bool trashSources = false;
};

OperationResult createArchive(const QStringList &files, const CreateArchiveOptions &options,
                              ProgressState *progress, PromptDispatcher *prompts);

// An archive type the user can create: the file extension without the dot
// ("7z", "tar.gz") and the engine formats behind it.
struct ArchiveKind
{
  QString extension;     // "tar.xz"
  QString format;        // engine format, "tar" for compressed tarballs
  QString compressor;    // "xz" for tar.xz, empty otherwise
  bool singleFile = false; // gz/bz2/xz: holds exactly one file, no folders

  bool isValid() const { return !format.isEmpty(); }
  bool isTarball() const { return !compressor.isEmpty(); }
};

// Everything the engine can create, most useful first.
const QVector<ArchiveKind> &writableArchiveKinds();

// Kind for an extension ("tgz", ".tar.gz") or a file name ("photos.tar.gz").
ArchiveKind archiveKindForExtension(const QString &extension);
ArchiveKind archiveKindForFileName(const QString &fileName);

// What storeSymlinks should be for these inputs: links inside the selected
// folders stay links, because following them stores files twice, reaches
// outside the selection and never ends in a loop.  An input that is itself a
// link was picked for what it points to, so links are followed then.
bool shouldStoreSymlinks(const QStringList &files);

// Fills formatIndex and tarCompressor.
void applyArchiveKind(CompressOptions &options, const ArchiveKind &kind);

// Atomically moves source over target (both on the same filesystem).
bool replaceFile(const QString &source, const QString &target);

// Target of the quick "Add to <name>.7z" / "Add to <name>.zip" actions,
// following 7-Zip's naming: one item gives its own name (a file without its
// last extension, a folder as is); several items or no selection give the
// name of the folder that contains them.  With no selection, the current
// folder itself is compressed next to it.
struct QuickArchiveTarget
{
  QStringList inputs;
  QString archivePath;
  QString baseName;
};

QuickArchiveTarget quickArchiveTarget(const QStringList &selected, const QString &currentDir,
                                      const QString &extension);
