#pragma once

#include <QStringList>

// What a program needs from the system to start.
namespace needs {

// The libraries a program asks for by name. Only reads the file.
QStringList of(const QString &program);
// Those that are neither in the app's folder nor on this system. Empty as well
// when the system doesn't say what it has.
QStringList missing(const QString &program, const QString &folder, const QString &ldconfig = {});

} // namespace needs
