#include "backend.h"

#include "leftovers.h"
#include "needs.h"

#include <QCoreApplication>
#include <QEventLoopLocker>
#include <QFile>
#include <QFileInfo>
#include <QLibrary>
#include <QLocale>
#include <QPointer>
#include <QProcess>
#include <QThreadPool>

#include <memory>

Backend::Backend(const Library &library, const QString &unsquashfs, QObject *parent)
    : QObject(parent), m_library(library), m_unsquashfs(unsquashfs) {
    m_settled.setSingleShot(true);
    m_settled.setInterval(500);
    connect(&m_watcher, &QFileSystemWatcher::directoryChanged, &m_settled, qOverload<>(&QTimer::start));
    connect(&m_settled, &QTimer::timeout, this, &Backend::refresh);
    refresh();
}

void Backend::set(const QString &state, const QString &error) {
    m_state = state;
    m_error = error;
    emit changed();
}

void Backend::read(const QUrl &file) {
    if (m_state == "installing" || m_state == "unpacking")
        return;
    readFile(file.isLocalFile() ? file.toLocalFile() : file.toString());
}

void Backend::choose(int choice) {
    if (m_state == "choosing" && choice >= 0 && choice < m_choices.size())
        readFile(QString(m_other), QString(m_choices.at(choice)));
}

void Backend::readFile(const QString &path, const QString &program) {
    m_other.clear();
    m_choices.clear();
    const int turn = ++m_turn;
    m_shown.clear();
    set("reading");
    QThreadPool::globalInstance()->start([self = QPointer(this), path, program, turn, tool = m_unsquashfs] {
        const AppImage app = AppImage::read(path, tool, program);
        QMetaObject::invokeMethod(qApp, [self, app, turn] {
            if (!self || self->m_turn != turn)
                return;
            if (app.problem != AppImage::None && app.folder) {
                self->m_other = app.path;
                self->m_program = handover::programFor(app.path);
            }
            switch (app.problem) {
            case AppImage::NotFound:
                return self->set("failed", tr("The file could not be opened."));
            case AppImage::NotAnApp:
                return self->set("failed", tr("This is neither an AppImage nor an archive with an app in it."));
            case AppImage::SourceCode:
                return self->set("failed", tr("This holds the source code of a program, not one that is ready to use."));
            case AppImage::SystemPackage:
                return self->set("failed", tr("This is a package for a system's own package manager. Install it with that."));
            case AppImage::NoProgram:
                return self->set("failed", tr("There is no app in this archive."));
            case AppImage::Unclear:
                self->m_choices = app.choices;
                return self->set("choosing");
            case AppImage::NoUnzip:
                return self->set("failed", tr("Install \"unzip\" with your package manager to open .zip files."));
            case AppImage::Unreadable:
                return self->set("failed", tr("This archive can't be read. It may not have been downloaded completely."));
            case AppImage::OtherProcessor:
                return self->set("failed", tr("This app was made for another kind of processor."));
            case AppImage::None:
                break;
            }
            self->m_app = app;
            QString icon;
            if (!app.icon.isEmpty()) {
                // A new name each time, or the picture of the last app stays.
                QFile out(self->m_folder.filePath(QString::number(turn) + '.' + app.iconSuffix));
                if (out.open(QIODevice::WriteOnly) && out.write(app.icon) == app.icon.size())
                    icon = QUrl::fromLocalFile(out.fileName()).toString();
            }
            self->m_shown = {{"name", app.name}, {"comment", app.comment}, {"version", app.version},
                             {"icon", icon}, {"origin", app.origin}, {"toolMissing", app.toolMissing},
                             {"size", QLocale().formattedDataSize(app.size, 0, QLocale::DataSizeSIFormat)},
                             {"otherOrigin", self->m_library.otherOrigin(app)}, {"installed", self->m_library.has(app)}};
            self->set("ready");
        });
    });
}

void Backend::install() {
    if (m_state != "ready" && !(m_state == "failed" && !m_shown.isEmpty()))
        return;
    set("installing");
    // The copy is finished even when the window is closed meanwhile.
    auto locker = std::make_shared<QEventLoopLocker>();
    QThreadPool::globalInstance()->start([self = QPointer(this), app = m_app, library = m_library, locker] {
        QLibrary fuse("fuse", 2);
        const QString error = library.install(app, fuse.load());
        QStringList missing;
        if (error.isEmpty() && app.folder)
            for (const Library::Entry &entry : library.entries())
                if (entry.id == Library::idFor(app.name))
                    missing = needs::missing(entry.file, entry.folder);
        QMetaObject::invokeMethod(qApp, [self, error, missing, locker] {
            if (!self)
                return;
            self->refresh();
            const QFileInfo download(self->m_app.path);
            const QFileInfo folder(self->m_library.folder());
            self->m_shown["missing"] = missing.mid(0, 3).join(", ");
            self->m_shown["leftover"] = error.isEmpty() && download.exists()
                && download.canonicalPath() != folder.canonicalFilePath();
            self->set(error.isEmpty() ? "done" : "failed", error);
        });
    });
}

void Backend::answerDownload(bool trash) {
    if (m_state != "done" || !m_shown.value("leftover").toBool())
        return;
    m_shown["leftover"] = false;
    set("done", trash && !QFile::moveToTrash(m_app.path) ? tr("The download could not be moved to the trash.") : QString());
}

void Backend::passOn() {
    if (!otherArchive())
        return;
    if (!m_program.entry.isEmpty()) {
        if (handover::openWith(m_program, m_other))
            emit passedOn();
        else
            set("failed", tr("The other program did not start."));
        return;
    }
    set("unpacking");
    auto locker = std::make_shared<QEventLoopLocker>();
    QThreadPool::globalInstance()->start([self = QPointer(this), path = m_other, locker] {
        const QString folder = handover::unpackBeside(path);
        QMetaObject::invokeMethod(qApp, [self, folder, locker] {
            if (!self)
                return;
            if (folder.isEmpty())
                return self->set("failed", tr("The archive could not be unpacked."));
            QProcess::startDetached("xdg-open", {folder});
            emit self->passedOn();
        });
    });
}

void Backend::openInstalled() {
    open(Library::idFor(m_app.name));
}

void Backend::showApplications() {
    if (m_state == "installing" || m_state == "unpacking")
        return;
    ++m_turn;
    m_shown.clear();
    refresh();
    set({});
}

void Backend::open(const QString &id) {
    if (!m_library.open(id))
        set(m_state, tr("The app did not start."));
}

void Backend::findLeftovers(const QString &id) {
    m_leftovers.clear();
    emit leftoversChanged();
    for (const Library::Entry &entry : m_library.entries()) {
        if (entry.id != id)
            continue;
        QThreadPool::globalInstance()->start([self = QPointer(this), entry] {
            const QStringList folders = leftovers::of({entry.name, entry.file, entry.folder, entry.windowClass});
            const qint64 size = leftovers::sizeOf(folders);
            if (folders.isEmpty())
                return;
            QMetaObject::invokeMethod(qApp, [self, id = entry.id, folders, size] {
                if (!self)
                    return;
                self->m_leftovers = {{"id", id}, {"folders", folders},
                                     {"size", QLocale().formattedDataSize(size, 0, QLocale::DataSizeSIFormat)}};
                emit self->leftoversChanged();
            });
        });
    }
}

void Backend::remove(const QString &id, bool leftovers) {
    emit removing(id);
    QString error = m_library.remove(id);
    if (error.isEmpty() && leftovers && m_leftovers.value("id") == id) {
        const QStringList folders = m_leftovers.value("folders").toStringList();
        for (const QString &folder : folders)
            if (!QFile::moveToTrash(folder))
                error = tr("Some of the app's settings and data could not be moved to the trash.");
    }
    m_leftovers.clear();
    emit leftoversChanged();
    refresh();
    set(m_state, error);
}

void Backend::setKeepsOld(bool keep) {
    m_library.setKeepsOld(keep);
    emit keepsOldChanged();
}

QString Backend::goBack(const QString &id) {
    const QString error = m_library.goBack(id);
    refresh();
    return error;
}

void Backend::refresh() {
    if (m_watcher.directories().isEmpty() && QFileInfo::exists(m_library.entriesFolder()))
        m_watcher.addPath(m_library.entriesFolder());
    m_library.hideTwins();
    QVariantList apps;
    for (const Library::Entry &entry : m_library.entries()) {
        const Library::Previous old = m_library.previous(entry.id);
        apps << QVariantMap{{"old", old.there}, {"oldVersion", old.version},
                            {"oldSize", QLocale().formattedDataSize(old.size, 0, QLocale::DataSizeSIFormat)}, {"comment", entry.comment}, {"origin", entry.origin}, {"file", entry.folder.isEmpty() ? entry.file : entry.folder},
                            {"size", QLocale().formattedDataSize(entry.size, 0, QLocale::DataSizeSIFormat)},
                            {"installed", entry.installed.toLocalTime()}, {"updated", entry.updated.toLocalTime()}, {"id", entry.id}, {"name", entry.name}, {"version", entry.version},
                              {"icon", entry.icon.startsWith('/') ? QUrl::fromLocalFile(entry.icon).toString() : QString()}};
        if (!entry.changed.isEmpty() && m_readAgain.value(entry.id) != entry.changed) {
            m_readAgain.insert(entry.id, entry.changed);
            QThreadPool::globalInstance()->start([self = QPointer(this), library = m_library, tool = m_unsquashfs, id = entry.id] {
                if (!library.readAgain(id, tool))
                    return;
                QMetaObject::invokeMethod(qApp, [self] {
                    if (self)
                        self->refresh();
                });
            });
        }
    }
    // A new list would lose which app is selected.
    if (apps == m_apps)
        return;
    m_apps = apps;
    emit appsChanged();
}
