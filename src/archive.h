#pragma once

#include "appimage.h"

// Apps that come as a folder in a .tar.xz, .zip or similar. Nothing in there has to
// say what the app is, so it is worked out from how makers usually pack them.
namespace archive {

bool isArchive(const QByteArray &start);
// Reads the archive without unpacking all of it.
AppImage read(const QString &path, const QString &chosen = {}, const QString &tar = "tar", const QString &unzip = "unzip");
// Reads an app that is unpacked already.
AppImage readFolder(const QString &folder, const QString &chosen = {});
// The name of an archive without its ending.
QString nameOf(const QString &path);
// Unpacks into an empty folder. Returns whether that worked.
bool unpack(const QString &path, const QString &folder, const QString &tar = "tar");
// A picture from the icons the system has, or nothing.
QString systemIcon(const QStringList &names);
// Whether this can be started on this computer.
bool isProgram(const QString &path);

} // namespace archive
