#pragma once

#include <QByteArray>
#include <QString>
#include <QStringList>

// What an AppImage says about itself. It is read out of the file, and the
// file is never run for it: nobody has agreed to that yet.
struct AppImage {
    enum Problem { None, NotFound, NotAnAppImage, OtherProcessor };

    Problem problem = None;
    QString path;
    qint64 size = 0;
    QString name;
    QString comment;
    QString version;
    QString categories;
    QString mimeTypes;
    QString windowClass;
    QStringList arguments; // what the app wants on its command line
    QByteArray icon;
    QString iconName;   // what the app calls its picture
    QString iconSuffix; // "png" or "svg"
    QString origin;     // the site it was downloaded from, if the browser wrote it down
    bool described = false; // false when only the file's name could be used
    bool needsOldFuse = false;
    bool toolMissing = false; // unsquashfs, which reads what is inside

    // Where its maker says newer versions are, or nothing.
    static QString updateAddress(const QString &path);
    static AppImage read(const QString &path, const QString &unsquashfs = "unsquashfs");
};
