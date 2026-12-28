#include "RootModel.h"

#include <QDir>
#include <QFileInfo>
#include <QLocale>
#include <QStandardPaths>

// Leaves out what the system mounts for itself: snaps, RAM disks, /boot.
static bool isUserVolume(const QStorageInfo &volume)
{
  const QString path = volume.rootPath();
  if (path == QLatin1String("/") || path.startsWith(QLatin1String("/media/")) ||
      path.startsWith(QLatin1String("/run/media/")) || path.startsWith(QLatin1String("/mnt")))
    return true;
  static const QStringList types = {QStringLiteral("squashfs"), QStringLiteral("tmpfs"), QStringLiteral("devtmpfs"),
                                    QStringLiteral("ramfs"), QStringLiteral("overlay"), QStringLiteral("efivarfs"),
                                    QStringLiteral("autofs"), QStringLiteral("fuse.portal"),
                                    QStringLiteral("fuse.gvfsd-fuse")};
  if (types.contains(QString::fromLatin1(volume.fileSystemType())))
    return false;
  for (const char *prefix : {"/snap", "/var/snap", "/run", "/boot", "/sys", "/proc", "/dev", "/var/lib"})
    if (path == QLatin1String(prefix) || path.startsWith(QLatin1String(prefix) + QLatin1Char('/')))
      return false;
  return true;
}

RootModel::RootModel(QObject *parent) : QAbstractTableModel(parent) { refresh(); }

void RootModel::refresh()
{
  beginResetModel();
  m_items.clear();
  // The folders archives usually come from and go to.
  const struct
  {
    QStandardPaths::StandardLocation location;
    const char *icon;
  } places[] = {{QStandardPaths::HomeLocation, "user-home"},
                {QStandardPaths::DesktopLocation, "user-desktop"},
                {QStandardPaths::DownloadLocation, "folder-download"},
                {QStandardPaths::DocumentsLocation, "folder-documents"},
                {QStandardPaths::PicturesLocation, "folder-pictures"},
                {QStandardPaths::MusicLocation, "folder-music"},
                {QStandardPaths::MoviesLocation, "folder-videos"}};
  QStringList seen;
  for (const auto &place : places)
  {
    Item it;
    it.path = QStandardPaths::writableLocation(place.location);
    // A missing user folder points at the home folder.
    if (it.path.isEmpty() || seen.contains(it.path) || !QFileInfo(it.path).isDir())
      continue;
    seen << it.path;
    it.name = place.location == QStandardPaths::HomeLocation ? RootModel::tr("Home")
                                                             : QFileInfo(it.path).fileName();
    it.fs = RootModel::tr("Folder");
    it.icon = QLatin1String(place.icon);
    m_items.append(it);
  }

  const auto volumes = QStorageInfo::mountedVolumes();
  for (const QStorageInfo &v : volumes)
  {
    if (!v.isValid() || !v.isReady() || !isUserVolume(v))
      continue;
    Item it;
    it.path = v.rootPath();
    it.name = v.displayName();
    if (it.name.isEmpty() || it.name == it.path) // a volume without a label
      it.name = v.isRoot() ? RootModel::tr("File System") : QFileInfo(it.path).fileName();
    it.fs = QString::fromUtf8(v.fileSystemType());
    it.total = quint64(v.bytesTotal());
    it.free = quint64(v.bytesAvailable());
    it.icon = v.isReadOnly() ? QStringLiteral("media-optical") : QStringLiteral("drive-harddisk");
    m_items.append(it);
  }
  endResetModel();
}

QString RootModel::pathForRow(int row) const
{
  if (row < 0 || row >= m_items.size()) return QString();
  return m_items.at(row).path;
}

int RootModel::rowCount(const QModelIndex &parent) const { return parent.isValid() ? 0 : m_items.size(); }
int RootModel::columnCount(const QModelIndex &parent) const { return parent.isValid() ? 0 : ColumnCount; }

QVariant RootModel::data(const QModelIndex &index, int role) const
{
  if (!index.isValid() || index.row() < 0 || index.row() >= m_items.size())
    return QVariant();
  const Item &it = m_items.at(index.row());
  if (role == Qt::DisplayRole)
  {
    switch (index.column())
    {
      case ColumnName: return it.name;
      case ColumnMount: return it.path;
      case ColumnFs: return it.fs;
      case ColumnTotal: return it.total ? QLocale().formattedDataSize(qint64(it.total), 1, QLocale::DataSizeTraditionalFormat) : QString();
      case ColumnFree: return it.free ? QLocale().formattedDataSize(qint64(it.free), 1, QLocale::DataSizeTraditionalFormat) : QString();
    }
  }
  else if (role == Qt::DecorationRole && index.column() == ColumnName)
  {
    return QIcon::fromTheme(it.icon, QIcon::fromTheme(QStringLiteral("folder")));
  }
  else if (role == Qt::UserRole)
  {
    return it.path;
  }
  else if (role == Qt::TextAlignmentRole && (index.column() == ColumnTotal || index.column() == ColumnFree))
  {
    return int(Qt::AlignRight | Qt::AlignVCenter);
  }
  return QVariant();
}

QVariant RootModel::headerData(int section, Qt::Orientation orientation, int role) const
{
  if (orientation != Qt::Horizontal) return QVariant();
  if (role == Qt::TextAlignmentRole && (section == ColumnTotal || section == ColumnFree))
    return int(Qt::AlignRight | Qt::AlignVCenter);
  if (role != Qt::DisplayRole) return QVariant();
  switch (section)
  {
    case ColumnName: return RootModel::tr("Name");
    case ColumnMount: return RootModel::tr("Mount point");
    case ColumnFs: return RootModel::tr("Filesystem");
    case ColumnTotal: return RootModel::tr("Total");
    case ColumnFree: return RootModel::tr("Free");
    default: return QVariant();
  }
}
