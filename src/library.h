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
        QString file;
        QString comment;
        QString origin;
        QDateTime installed;
        QDateTime updated;
    };

    // Tests pass folders of their own.
    explicit Library(const QString &applications = {}, const QString &data = {});

    QString folder() const { return m_applications; }
    QList<Entry> entries() const;
    bool has(const AppImage &app) const;
    // These return what went wrong, or an empty text.
    QString install(const AppImage &app, bool oldFuseHere) const;
    QString remove(const QString &id) const;
    bool open(const QString &id) const;

    static QString idFor(const QString &name);

private:
    QString entryPath(const QString &id) const;
    void refresh() const;

    QString m_applications;
    QString m_data;
};
