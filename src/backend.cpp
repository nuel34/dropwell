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
    if (isBusy())
        return;
    readFile(file.isLocalFile() ? file.toLocalFile() : file.toString());
}

void Backend::choose(int choice) {
    if (m_state == "choosing" && choice >= 0 && choice < m_choices.size())
        readFile(QString(m_other), QString(m_choices.at(choice)));
}

QString Backend::textOf(AppImage::Problem problem) {
    switch (problem) {
    case AppImage::NotFound:
        return tr("The file could not be opened.");
    case AppImage::NotAnApp:
        return tr("This is neither an AppImage nor an archive with an app in it.");
    case AppImage::SourceCode:
        return tr("This holds the source code of a program, not one that is ready to use.");
    case AppImage::SystemPackage:
        return tr("This is a package for a system's own package manager. Install it with that.");
    case AppImage::NoProgram:
        return tr("There is no app in this archive.");
    case AppImage::NoUnzip:
        return tr("Install \"unzip\" with your package manager to open .zip files.");
    case AppImage::Unreadable:
        return tr("This archive can't be read. It may not have been downloaded completely.");
    case AppImage::OtherProcessor:
        return tr("This app was made for another kind of processor.");
    case AppImage::Unclear:
        return tr("It holds several programs. Open it on its own to choose the right one.");
    case AppImage::None:
        break;
    }
    return {};
}

QString Backend::iconOf(const AppImage &app, const QString &name) const {
    QFile out(m_folder.filePath(name + '.' + app.iconSuffix));
    return !app.icon.isEmpty() && out.open(QIODevice::WriteOnly) && out.write(app.icon) == app.icon.size()
        ? QUrl::fromLocalFile(out.fileName()).toString() : QString();
}

bool Backend::isLeftover(const AppImage &app) const {
    const QFileInfo download(app.path);
    return download.exists() && download.canonicalPath() != QFileInfo(m_library.folder()).canonicalFilePath();
}

void Backend::readAll(const QList<QUrl> &files) {
    if (isBusy())
        return;
    QStringList paths;
    for (const QUrl &file : files)
        if (file.isLocalFile() && !paths.contains(file.toLocalFile()))
            paths << file.toLocalFile();
    if (paths.size() < 2) {
        if (!files.isEmpty())
            read(paths.isEmpty() ? files.first() : QUrl::fromLocalFile(paths.first()));
        return;
    }
    const int turn = ++m_turn;
    m_shown.clear();
    m_other.clear();
    m_choices.clear();
    m_files.clear();
    m_several.clear();
    m_downloads.clear();
    set("looking");
    // One after the other, since each can take a lot of memory.
    QThreadPool::globalInstance()->start([self = QPointer(this), paths, turn, tool = m_unsquashfs] {
        for (qsizetype i = 0; i < paths.size(); ++i) {
            const AppImage app = AppImage::read(paths.at(i), tool);
            QMetaObject::invokeMethod(qApp, [self, app, turn, path = paths.at(i), last = i == paths.size() - 1] {
                if (!self || self->m_turn != turn)
                    return;
                AppImage one = app;
                one.path = path;
                self->addToSeveral(one);
                self->set(last ? "several" : "looking");
            });
        }
    });
}

void Backend::addToSeveral(const AppImage &app) {
    const bool fine = app.problem == AppImage::None;
    bool twice = false;
    for (qsizetype i = 0; fine && i < m_files.size(); ++i)
        twice = twice || (m_several.at(i).toMap().value("ok").toBool() && Library::idFor(m_files.at(i).name) == Library::idFor(app.name));
    const QString other = fine ? m_library.otherOrigin(app) : QString();
    QString note;
    if (!fine)
        note = textOf(app.problem);
    else if (twice)
        note = tr("This app is in the list already.");
    else if (!other.isEmpty())
        note = app.origin.isEmpty() ? tr("Careful: it is not known where this is from. The one you have came from %1.").arg(other)
            : app.origin == other   ? tr("Careful: anyone can put files on %1, and this may be from another maker than the one you have. Replace it only if you know why.").arg(other)
                                    : tr("Careful: this is from %1, but the one you have came from %2. Replace it only if you know why.").arg(app.origin, other);
    else if (m_library.has(app))
        note = app.origin.isEmpty() ? tr("Replaces the one you have. It is not known where this came from.")
                                    : tr("Replaces the one you have. Downloaded from %1.").arg(app.origin);
    else
        note = app.origin.isEmpty() ? tr("It is not known where this came from.") : tr("Downloaded from %1.").arg(app.origin);
    const bool ok = fine && !twice;
    m_several << QVariantMap{{"name", fine ? app.name : QFileInfo(app.path).fileName()}, {"note", note}, {"ok", ok},
                             // From somewhere else, it takes a yes of its own.
                             {"chosen", ok && other.isEmpty()}, {"careful", !other.isEmpty() && ok}, {"done", false},
                             {"size", fine ? QLocale().formattedDataSize(app.size, 0, QLocale::DataSizeSIFormat) : QString()},
                             {"icon", fine ? iconOf(app, QString("%1-%2").arg(m_turn).arg(m_files.size())) : QString()}};
    m_files << app;
}

void Backend::toggle(int index) {
    if (m_state != "several" || index < 0 || index >= m_several.size())
        return;
    QVariantMap app = m_several.at(index).toMap();
    if (!app.value("ok").toBool())
        return;
    app["chosen"] = !app.value("chosen").toBool();
    m_several[index] = app;
    emit changed();
}

void Backend::installSeveral() {
    if (m_state != "several")
        return;
    QList<int> chosen;
    for (int i = 0; i < m_several.size(); ++i)
        if (m_several.at(i).toMap().value("chosen").toBool())
            chosen << i;
    if (chosen.isEmpty())
        return;
    set("putting");
    auto locker = std::make_shared<QEventLoopLocker>();
    QThreadPool::globalInstance()->start([self = QPointer(this), files = m_files, chosen, library = m_library, locker] {
        QLibrary fuse("fuse", 2);
        const bool hasFuse = fuse.load();
        for (const int index : chosen) {
            const AppImage &app = files.at(index);
            const QString error = library.install(app, hasFuse);
            QStringList missing;
            if (error.isEmpty() && app.folder)
                for (const Library::Entry &entry : library.entries())
                    if (entry.id == Library::idFor(app.name))
                        missing = needs::missing(entry.file, entry.folder);
            QMetaObject::invokeMethod(qApp, [self, index, error, missing, locker] {
                if (!self)
                    return;
                QVariantMap app = self->m_several.at(index).toMap();
                app["done"] = error.isEmpty();
                app["careful"] = !error.isEmpty() || !missing.isEmpty();
                app["note"] = !error.isEmpty() ? error : missing.isEmpty() ? QString()
                    : tr("It may not start, because this system doesn't have %1.").arg(missing.mid(0, 3).join(", "));
                self->m_several[index] = app;
                emit self->changed();
            });
        }
        QMetaObject::invokeMethod(qApp, [self, locker] {
            if (!self)
                return;
            qint64 size = 0;
            for (qsizetype i = 0; i < self->m_files.size(); ++i)
                if (self->m_several.at(i).toMap().value("done").toBool() && self->isLeftover(self->m_files.at(i)))
                    size += QFileInfo(self->m_files.at(i).path).size();
            self->m_downloads = size > 0 ? QLocale().formattedDataSize(size, 0, QLocale::DataSizeSIFormat) : QString();
            self->refresh();
            self->set("finished");
        });
    });
}

void Backend::answerDownloads(bool trash) {
    if (m_state != "finished" || m_downloads.isEmpty())
        return;
    m_downloads.clear();
    bool moved = true;
    for (qsizetype i = 0; trash && i < m_files.size(); ++i)
        if (m_several.at(i).toMap().value("done").toBool() && isLeftover(m_files.at(i)))
            moved = QFile::moveToTrash(m_files.at(i).path) && moved;
    set("finished", moved ? QString() : tr("The download could not be moved to the trash."));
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
            if (app.problem == AppImage::Unclear) {
                self->m_choices = app.choices;
                return self->set("choosing");
            }
            if (app.problem != AppImage::None)
                return self->set("failed", textOf(app.problem));
            self->m_app = app;
            // A new name each time, or the picture of the last app stays.
            const QString icon = self->iconOf(app, QString::number(turn));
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
            self->m_shown["missing"] = missing.mid(0, 3).join(", ");
            self->m_shown["leftover"] = error.isEmpty() && self->isLeftover(self->m_app);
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
    if (isBusy())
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
