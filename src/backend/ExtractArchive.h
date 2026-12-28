#pragma once

#include <QString>

#include "ArchiveSession.h"

struct ArchiveExtractOptions : ExtractOptions
{
  // outputDir is where the archive's folder goes.  A new "<archive name>"
  // folder is created only when the archive has several top-level items, so
  // the result is always exactly one new file or folder.
  bool smartFolder = false;
  // Put the items in "<outputDir>/<archive name>/".
  bool namedFolder = false;
  // Use the folder that contains the archive instead of outputDir.
  bool besideArchive = false;
  // Extract the contents of photos.tar.gz instead of photos.tar.
  bool unpackTar = true;
  // Move the archive (every volume of it) to the trash once everything in it
  // was extracted without a single error.
  bool trashArchive = false;
};

// "<parent>/<name>", or "<parent>/<name> (2)" and so on when it exists.
QString uniqueFolderPath(const QString &parent, const QString &name);

// Extracts or tests several archives and sums up the results.  A failure in
// one archive does not stop the others.  destinations receives the folders
// that were written to, without duplicates.
OperationResult extractArchiveFiles(const QStringList &archives,
                                    const ArchiveExtractOptions &options,
                                    ProgressState *progress, PromptDispatcher *prompts,
                                    QStringList *destinations = nullptr);
OperationResult testArchiveFiles(const QStringList &archives, ProgressState *progress,
                                 PromptDispatcher *prompts);

// Opens, extracts and closes one archive file.  extractedTo receives the
// folder the items were written to.
OperationResult extractArchiveFile(const QString &archivePath,
                                   const ArchiveExtractOptions &options,
                                   ProgressState *progress,
                                   PromptDispatcher *prompts,
                                   QString *extractedTo = nullptr);

// Extracts the tar inside a compressed tarball that is already open.
OperationResult extractCompressedTar(ArchiveSession &session,
                                     const ArchiveExtractOptions &options,
                                     ProgressState *progress,
                                     PromptDispatcher *prompts,
                                     QString *extractedTo = nullptr);

OperationResult testArchiveFile(const QString &archivePath, ProgressState *progress,
                                PromptDispatcher *prompts);
