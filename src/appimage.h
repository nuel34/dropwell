#pragma once

#include <QByteArray>
#include <QString>
#include <QStringList>

// What an app that isn't installed yet says about itself. It is read out of the file, and the
// file is never run for it: nobody has agreed to that yet.
struct AppImage {
    enum Problem { None, NotFound, NotAnApp, OtherProcessor, SourceCode, SystemPackage, Unclear, NoProgram, Unreadable, NoUnzip };

    Problem problem = None;
    QString path;
    bool folder = false; // an app that comes as a folder in an archive
    QString program;     // what starts it, inside that folder
    QStringList choices; // when it isn't clear which one does
    qint64 size = 0;
    QString name;
    QString comment;
    QString version;
    QString categories;
    QString mimeTypes;
    QString windowClass;
    QString linkTypes;    // links that open the app with other arguments
    QString linkArguments;
    QStringList arguments; // what the app wants on its command line
    QByteArray icon;
    QString iconName;   // what the app calls its picture
    QString iconSuffix; // "png" or "svg"
    QString origin;     // where it was downloaded from, if the browser wrote it down: see originOf
    QString source;     // the project on GitHub it is a file of: "repos/maker/app|file"
    QByteArray sum;     // SHA-256 of the download, where that tells versions apart
    bool described = false; // false when only the file's name could be used
    bool needsOldFuse = false;
    bool toolMissing = false; // unsquashfs, which reads what is inside

    // Where its maker says newer versions are, or nothing.
    static QString updateAddress(const QString &path);
    static QString sourceOf(const QString &url, const QString &fileName);
    // The site, and on one that many makers share also whose page it was:
    // "example.com", "github.com/maker" or "github.com, project 5788".
    static QString originOf(const QString &url);
    // Any kind of file: what it is shows in the problem. `program` is the one
    // that was chosen, for an archive that left it unclear.
    static AppImage read(const QString &path, const QString &unsquashfs = "unsquashfs", const QString &program = {});
};
