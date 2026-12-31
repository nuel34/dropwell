#pragma once

#include <QString>
#include <QStringList>

// The folders where an app keeps settings and data of its own, which stay when
// it is removed.
namespace leftovers {

struct App {
    QString name;
    QString program; // the file that starts it
    QString folder;  // for apps that are more than one file
    QString windowClass;
};
struct Places {
    QString home;
    QStringList folders;  // where programs keep such folders
    QStringList programs; // where the system's own programs are
    QStringList entries;  // and their places in the launcher
    static Places ofThisUser();
};

// Only folders that carry the app's name. None when the system has the same
// app from elsewhere, as both may use them.
QStringList of(const App &app, const Places &places = Places::ofThisUser());
qint64 sizeOf(const QStringList &folders);

} // namespace leftovers
