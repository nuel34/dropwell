#pragma once

#include "appimage.h"

#include <QDeadlineTimer>

class QProcess;

// What reading an AppImage and reading an archive have in common.
namespace parts {

constexpr qint64 largestText = 64 * 1024;
constexpr qint64 largestIcon = 4 * 1024 * 1024;

QString plain(const QString &text, int longest = 200);
// "krita-5.2-x86_64" holds more than the name.
QString cleanName(QString name);
void describe(AppImage &app, const QString &entry);
QString kindOf(const QByteArray &icon);
int widthOf(const QByteArray &icon);
bool runsHere(quint16 machine);
// Reads a plain file, but nothing that leads out of the folder.
QByteArray contents(const QString &folder, const QString &path, qint64 limit);

// For what is unpacked only to look at it. A small download can hold files that
// would fill the disk, or the memory where /tmp is kept there.
constexpr qint64 largestPart = 2 * largestIcon;
constexpr qint64 mostParts = 128 * 1024 * 1024;
constexpr int mostPartFiles = 20'000;
void limitFiles(QProcess *process);
bool holdTooMuch(const QString &folder);
// Ends the process once the folder holds too much. What is there by then still
// says something about the app.
void waitFor(QProcess *process, const QString &folder, const QDeadlineTimer &deadline);

} // namespace parts
