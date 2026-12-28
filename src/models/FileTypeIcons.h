#pragma once

#include <QIcon>
#include <QString>

namespace FileTypeIcons {

// The icon of the current theme for a file of this name, from its extension
// only: the file does not have to exist, and nothing is read.
QIcon forName(const QString &fileName);

} // namespace FileTypeIcons
