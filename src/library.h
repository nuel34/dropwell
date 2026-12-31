#pragma once

#include <QCoreApplication>
#include <QDateTime>
#include <QList>
#include <QString>

#include "appimage.h"

// The apps in the Applications folder, and their places in the launcher.
class Library {
    Q_DECLARE_TR_FUNCTIONS(Library)

public:
    struct Entry {
        QString id;
        QString name;
        QString version;
        QString icon; // a file, or empty
        QString file;   // the program
        QString folder; // where it lives, for apps that are more than one file
        qint64 size = 0;
        QString windowClass;
        QString comment;
        QString origin;
        QDateTime installed;
        QDateTime updated;
        // Set when the file is another one than Dropwell put there, as after
        // an app has updated itself. Tells one such file from the next.
        QString changed;
    };

    // Tests pass folders of their own.
    explicit Library(const QString &applications = {}, const QString &data = {});

    QString entriesFolder() const { return m_data + "/applications"; }
    QString folder() const { return m_applications; }
    QList<Entry> entries() const;
    bool has(const AppImage &app) const;
    // The site that the app already here came from, when this one is from elsewhere.
    QString otherOrigin(const AppImage &app) const;
    static bool sameSite(const QString &one, const QString &other);
    // These return what went wrong, or an empty text.
    QString install(const AppImage &app, bool oldFuseHere) const;
    // Reads an app again that has changed. False when that isn't possible (yet).
    bool readAgain(const QString &id, const QString &unsquashfs) const;
    // Some apps put themselves in the launcher when they first start. Hides
    // Dropwell's entry for those, so that they aren't there twice.
    void hideTwins() const;
    QString remove(const QString &id) const;
    bool open(const QString &id) const;

    static QString idFor(const QString &name);

private:
    QString installFolder(const AppImage &app, const QString &id, const QString &before, QString *program) const;
    bool isOurFolder(const QString &folder) const;
    // The entry an app has made for itself, if any.
    QString twinOf(const QString &name, const QString &file) const;
    // What the launcher starts: the program, or a script that does.
    QString starterFor(const QString &id, const QString &file) const;
    QString starterPath(const QString &id) const { return m_data + "/dropwell/bin/" + id; }
    QString linksPath(const QString &id) const;
    QString entryPath(const QString &id) const;
    void refresh() const;

    QString m_applications;
    QString m_data;
};
