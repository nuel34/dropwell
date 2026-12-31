#pragma once

#include <QString>

// Dropwell opens all archives, but most hold no app. Those go on to the
// program that would have opened them without it.
namespace handover {

struct Program {
    QString name;
    QString entry; // its .desktop file
};

// Empty when there is none.
Program programFor(const QString &path);
bool openWith(const Program &program, const QString &path);
// Unpacks into a new folder beside the archive, and returns where that is.
QString unpackBeside(const QString &path, const QString &tar = "tar");

} // namespace handover
