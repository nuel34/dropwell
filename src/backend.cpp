#include "backend.h"

#include <QCoreApplication>
#include <QEventLoopLocker>
#include <QFile>
#include <QLibrary>
#include <QLocale>
#include <QPointer>
#include <QThreadPool>

#include <memory>

Backend::Backend(const Library &library, const QString &unsquashfs, QObject *parent)
    : QObject(parent), m_library(library), m_unsquashfs(unsquashfs) {
    refresh();
}

void Backend::set(const QString &state, const QString &error) {
    m_state = state;
    m_error = error;
    emit changed();
}

void Backend::read(const QUrl &file) {
    if (m_state == "installing")
        return;
    const QString path = file.isLocalFile() ? file.toLocalFile() : file.toString();
    const int turn = ++m_turn;
    m_shown.clear();
    set("reading");
    QThreadPool::globalInstance()->start([self = QPointer(this), path, turn, tool = m_unsquashfs] {
        const AppImage app = AppImage::read(path, tool);
        QMetaObject::invokeMethod(qApp, [self, app, turn] {
            if (!self || self->m_turn != turn)
                return;
            switch (app.problem) {
            case AppImage::NotFound:
                return self->set("failed", tr("The file could not be opened."));
            case AppImage::NotAnAppImage:
                return self->set("failed", tr("This is not an AppImage, the kind of file that holds a whole app."));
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
                             {"installed", self->m_library.has(app)}};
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
        QMetaObject::invokeMethod(qApp, [self, error, locker] {
            if (!self)
                return;
            self->refresh();
            self->set(error.isEmpty() ? "done" : "failed", error);
        });
    });
}

void Backend::openInstalled() {
    open(Library::idFor(m_app.name));
}

void Backend::showApplications() {
    if (m_state == "installing")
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

void Backend::remove(const QString &id) {
    const QString error = m_library.remove(id);
    refresh();
    set(m_state, error);
}

void Backend::refresh() {
    m_apps.clear();
    for (const Library::Entry &entry : m_library.entries())
        m_apps << QVariantMap{{"id", entry.id}, {"name", entry.name}, {"version", entry.version},
                              {"icon", entry.icon.startsWith('/') ? QUrl::fromLocalFile(entry.icon).toString() : QString()}};
    emit appsChanged();
}
