#pragma once

#include <QByteArray>
#include <QMap>
#include <QString>
#include <QStringList>
#include <QVector>

// Right-click menus for the desktop's file managers.
//
// Every menu is generated from one table of actions, in the format each file
// manager reads.  A package installs the system-wide files (written by
// exportPackageFiles() into packaging/, see there); this module adds what can
// only live in the user's home folder, and everything else when 7zipLX runs
// without a package, for example as an AppImage.
namespace FileManagerMenus {

enum class Scope
{
  Archives,      // the whole selection is archives
  ChecksumLists, // SHA256SUMS, photos.zip.sha256, ...
  Anything       // any files and folders
};

struct Action
{
  QString id;            // stable, used for file names
  QString label;         // menu text
  QString tip;
  QString icon;          // freedesktop icon name
  QStringList arguments; // passed to 7ziplx before the selected paths
  Scope scope = Scope::Anything;
};

QVector<Action> actions();

enum class Manager
{
  Nautilus, // GNOME Files and the GNOME desktop: Scripts menu
  Dolphin,  // KDE service menus
  Nemo,     // Nemo actions, grouped into a submenu
  Caja,     // MATE scripts
  Thunar,   // custom actions in uca.xml
  PcmanFm   // file-manager-actions, read by PCManFM and PCManFM-Qt
};

QVector<Manager> managers();
QString managerId(Manager manager);   // "dolphin"
QString managerName(Manager manager); // for the user interface

// The file manager exists on this computer.
bool isPresent(Manager manager);
// A package already provides its menu for every user.
bool installedSystemWide(Manager manager);
bool installedForUser(Manager manager);
// GNOME Files loads 7zipLX's own extension, so its Scripts menu would only
// repeat the same actions.
bool filesExtensionInstalled();
void setLibraryRootsForTesting(const QStringList &roots);

// The command that starts this copy of 7zipLX.
QString defaultProgram();

// Menu files by name, exactly as they are written.
QMap<QString, QByteArray> menuFiles(Manager manager, const QString &program);
// Per-user directory for those files (the directory of uca.xml for Thunar).
QString userDirectory(Manager manager);

// Writes or removes the per-user menu.  Files the user created are never
// touched, and shared files (Thunar's uca.xml, Nemo's menu layout) keep all
// their other entries.
bool installForUser(Manager manager, QString *error = nullptr,
                    const QString &program = QString());
bool removeForUser(Manager manager, QString *error = nullptr);

// Thunar's uca.xml with 7zipLX's actions replaced (or only removed).
QString mergedThunarActions(const QString &xml, bool install, const QString &program,
                            bool submenus);
// Nemo's actions-tree.json with the "7-Zip" submenu replaced (or removed).
QByteArray mergedNemoLayout(const QByteArray &json, bool install);

// What the user chose in Options > Integration.  Automatic (the default) adds
// menus that are files of our own; it does not edit a shared file, and leaves
// the Scripts menu alone where GNOME Files has the extension.
enum class Choice { Automatic, On, Off };
Choice choice(Manager manager);
void setChoice(Manager manager, Choice value);

// Applies the choices.  Called when the window opens, so the menus follow
// updates and newly installed file managers.
bool sync(QStringList *errors = nullptr);

// Writes the files that a package installs system-wide.
bool exportPackageFiles(const QString &directory, QString *error = nullptr);

} // namespace FileManagerMenus
