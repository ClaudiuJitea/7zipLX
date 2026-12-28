#pragma once

#include <QString>
#include <QStringList>

// File types the UI treats as archives: double-click opens them in 7zipLX and
// the extract/test actions apply.  7-Zip can open more (executables, office
// documents, disk images), but those are reachable through "Open Inside".
bool isArchiveFileName(const QString &fileName);

// Every extension in the list above, lower case, without the dot.
const QStringList &archiveExtensions();

// MIME types of the same files, for desktop files and file manager menus.
const QStringList &archiveMimeTypes();

// True for an existing file that is an archive by its name or, when the name
// says nothing, by its contents.
bool isArchiveFile(const QString &path);

// Folder name used by "Extract to <name>/": the archive name without its
// archive extensions ("photos.tar.gz" -> "photos", "disk.7z.001" -> "disk").
QString archiveFolderName(const QString &archivePath);

// Every existing file that belongs to a split or multi-part archive
// ("a.7z.001", "a.7z.002", ...), or just the archive itself.
QStringList archiveVolumes(const QString &archivePath);
