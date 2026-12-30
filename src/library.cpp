#include "library.h"

#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QLibrary>
#include <QProcess>
#include <QSaveFile>
#include <QStandardPaths>

#include <algorithm>
#include <cstdio>

namespace {

const QString prefix = "dropwell-";
const QString marker = "X-Dropwell-File";

// Quotes a path for Exec, where these four and the percent sign are special.
QString quoted(QString path) {
    for (const char c : {'\\', '"', '`', '$'})
        path.replace(QChar(c), QString("\\") + c);
    path.replace('%', "%%");
    // The value as a whole has its backslashes doubled once more.
    path.replace('\\', "\\\\");
    return '"' + path + '"';
}

QString escaped(QString value) {
    return value.replace('\\', "\\\\");
}

QHash<QString, QString> readEntry(const QString &path) {
    QHash<QString, QString> values;
    QFile file(path);
    if (!file.open(QIODevice::ReadOnly))
        return values;
    const QStringList lines = QString::fromUtf8(file.readAll()).split('\n');
    for (const QString &line : lines) {
        const qsizetype at = line.indexOf('=');
        if (at > 0)
            values.insert(line.left(at), line.mid(at + 1).replace("\\\\", "\\"));
    }
    return values;
}

const QString stampKey = "X-Dropwell-Stamp";

QString stampOf(const QString &file) {
    const QFileInfo info(file);
    return QString::number(info.size()) + '-' + QString::number(info.lastModified().toMSecsSinceEpoch());
}

} // namespace

Library::Library(const QString &applications, const QString &data)
    : m_applications(applications.isEmpty() ? QDir::homePath() + "/Applications" : applications)
    , m_data(data.isEmpty() ? QStandardPaths::writableLocation(QStandardPaths::GenericDataLocation) : data) {}

QString Library::idFor(const QString &name) {
    QString id;
    for (const QChar c : name.toLower()) {
        if (c.isLetterOrNumber())
            id += c;
        else if (!id.isEmpty() && !id.endsWith('-'))
            id += '-';
    }
    while (id.endsWith('-'))
        id.chop(1);
    return id.isEmpty() ? QString("app") : id;
}

QString Library::entryPath(const QString &id) const {
    return m_data + "/applications/" + prefix + id + ".desktop";
}

QList<Library::Entry> Library::entries() const {
    QList<Entry> found;
    const QDir folder(m_data + "/applications");
    for (const QFileInfo &info : folder.entryInfoList({prefix + "*.desktop"}, QDir::Files)) {
        const auto values = readEntry(info.filePath());
        const QString file = values.value(marker);
        // Someone may have deleted the app in a file manager.
        if (file.isEmpty() || !QFileInfo::exists(file))
            continue;
        const QString stamp = stampOf(file);
        found << Entry{info.completeBaseName().mid(prefix.size()), values.value("Name"),
                       values.value("X-AppImage-Version"), values.value("Icon"), file, values.value("Comment"),
                       values.value("X-Dropwell-Origin"),
                       QDateTime::fromString(values.value("X-Dropwell-Installed"), Qt::ISODate),
                       QDateTime::fromString(values.value("X-Dropwell-Updated"), Qt::ISODate),
                       stamp == values.value(stampKey) ? QString() : stamp};
    }
    std::sort(found.begin(), found.end(), [](const Entry &a, const Entry &b) {
        return a.name.localeAwareCompare(b.name) < 0;
    });
    return found;
}

bool Library::has(const AppImage &app) const {
    return QFileInfo::exists(readEntry(entryPath(idFor(app.name))).value(marker));
}

QString Library::install(const AppImage &app, bool oldFuseHere) const {
    const QString id = idFor(app.name);
    const auto old = readEntry(entryPath(id));
    const QString before = old.value(marker);
    const bool replaces = !before.isEmpty() && QFileInfo::exists(before);
    QString file = before;
    if (file.isEmpty() || QFileInfo(file).path() != QFileInfo(m_applications).absoluteFilePath()) {
        QString name = app.name;
        name.replace('/', '-');
        while (name.startsWith('.'))
            name.remove(0, 1);
        file = QDir(m_applications).absoluteFilePath((name.isEmpty() ? id : name) + ".AppImage");
    }
    if (!QDir().mkpath(m_applications) || !QDir().mkpath(m_data + "/applications")
        || !QDir().mkpath(m_data + "/dropwell/icons"))
        return tr("The Applications folder can't be written to.");

    const bool inPlace = QFileInfo(app.path) == QFileInfo(file);
    if (!inPlace) {
        // Not ours, so not ours to replace.
        if (before != file && QFileInfo::exists(file))
            return tr("Another file with this name is already in Applications.");
        // Copied beside its place first, so that an old version stays whole
        // until the new one is.
        const QString part = m_applications + "/." + id + ".part";
        QFile::remove(part);
        if (!QFile::copy(app.path, part)) {
            QFile::remove(part);
            return tr("The app could not be copied. Is there enough space?");
        }
        QFile::setPermissions(part, QFile::ReadOwner | QFile::WriteOwner | QFile::ExeOwner | QFile::ReadGroup
                                        | QFile::ExeGroup | QFile::ReadOther | QFile::ExeOther);
        if (std::rename(QFile::encodeName(part).constData(), QFile::encodeName(file).constData()) != 0) {
            QFile::remove(part);
            return tr("The app could not be put into Applications.");
        }
    } else if (!QFileInfo::exists(file)) {
        return tr("This app is no longer there.");
    } else {
        QFile::setPermissions(file, QFile::permissions(file) | QFile::ExeOwner);
    }

    QString icon = "application-x-executable";
    if (!app.icon.isEmpty()) {
        const QString path = m_data + "/dropwell/icons/" + id + '.' + app.iconSuffix;
        QSaveFile out(path);
        if (out.open(QIODevice::WriteOnly) && out.write(app.icon) == app.icon.size() && out.commit())
            icon = path;
    }

    QStringList lines{"[Desktop Entry]", "Type=Application", "Name=" + escaped(app.name)};
    if (!app.comment.isEmpty())
        lines << "Comment=" + escaped(app.comment);
    // Older ones need a library that many systems no longer have. They can
    // also unpack themselves, which only takes longer to start.
    const QString start = app.needsOldFuse && !oldFuseHere ? "env APPIMAGE_EXTRACT_AND_RUN=1 " : "";
    lines << "Exec=" + (start + quoted(file) + ' ' + app.arguments.join(' ')).trimmed()
          << "TryExec=" + escaped(file) << "Icon=" + escaped(icon) << "Terminal=false";
    if (!app.categories.isEmpty())
        lines << "Categories=" + escaped(app.categories);
    if (!app.mimeTypes.isEmpty())
        lines << "MimeType=" + escaped(app.mimeTypes);
    if (!app.windowClass.isEmpty())
        lines << "StartupWMClass=" + escaped(app.windowClass);
    if (!app.version.isEmpty())
        lines << "X-AppImage-Version=" + escaped(app.version);
    if (!app.origin.isEmpty())
        lines << "X-Dropwell-Origin=" + escaped(app.origin);
    const QString now = QDateTime::currentDateTimeUtc().toString(Qt::ISODate);
    const QString first = replaces ? old.value("X-Dropwell-Installed") : QString();
    lines << "X-Dropwell-Installed=" + (first.isEmpty() ? now : first);
    const QString stamp = stampOf(file);
    QString updated = first.isEmpty() ? QString() : now;
    if (inPlace) {
        // Then the app itself did it, and the file says when.
        const bool changed = old.contains(stampKey) && old.value(stampKey) != stamp;
        updated = changed ? QFileInfo(file).lastModified().toUTC().toString(Qt::ISODate) : old.value("X-Dropwell-Updated");
    }
    if (!updated.isEmpty())
        lines << "X-Dropwell-Updated=" + updated;
    lines << stampKey + '=' + stamp;
    lines << marker + '=' + escaped(file);
    QSaveFile out(entryPath(id));
    if (!out.open(QIODevice::WriteOnly) || out.write(lines.join('\n').toUtf8() + '\n') < 0 || !out.commit())
        return tr("The app is in Applications, but could not be added to the launcher.");
    refresh();
    return {};
}

bool Library::readAgain(const QString &id, const QString &unsquashfs) const {
    const auto old = readEntry(entryPath(id));
    AppImage app = AppImage::read(old.value(marker), unsquashfs);
    // The app may be in the middle of writing it.
    if (app.problem != AppImage::None || !app.described)
        return false;
    app.name = old.value("Name");
    app.origin = old.value("X-Dropwell-Origin");
    // Without a stamp it is from an older Dropwell, and needn't have changed.
    if (app.version.isEmpty() && !old.contains(stampKey))
        app.version = old.value("X-AppImage-Version");
    QLibrary fuse("fuse", 2);
    return install(app, fuse.load()).isEmpty();
}

QString Library::remove(const QString &id) const {
    const auto values = readEntry(entryPath(id));
    const QString file = values.value(marker);
    if (file.isEmpty())
        return tr("This app is no longer there.");
    if (QFileInfo::exists(file) && !QFile::moveToTrash(file))
        return tr("The app could not be moved to the trash.");
    QFile::remove(entryPath(id));
    if (values.value("Icon").startsWith(m_data + "/dropwell/icons/"))
        QFile::remove(values.value("Icon"));
    refresh();
    return {};
}

bool Library::open(const QString &id) const {
    const auto values = readEntry(entryPath(id));
    const QString file = values.value(marker);
    if (!QFileInfo::exists(file))
        return false;
    QStringList words{file};
    // The launcher fills in files where there is a percent sign; here are none.
    const QString line = values.value("Exec");
    for (const QString &word : line.mid(line.lastIndexOf('"') + 1).split(' ', Qt::SkipEmptyParts))
        if (!word.startsWith('%'))
            words << word;
    QProcess process;
    process.setProgram(words.takeFirst());
    process.setArguments(words);
    process.setWorkingDirectory(QDir::homePath());
    process.setStandardOutputFile(QProcess::nullDevice());
    process.setStandardErrorFile(QProcess::nullDevice());
    if (line.startsWith("env ")) {
        QProcessEnvironment environment = QProcessEnvironment::systemEnvironment();
        environment.insert("APPIMAGE_EXTRACT_AND_RUN", "1");
        process.setProcessEnvironment(environment);
    }
    return process.startDetached();
}

// Tells desktops that keep a list of which app opens what.
void Library::refresh() const {
    const QString tool = QStandardPaths::findExecutable("update-desktop-database");
    if (!tool.isEmpty())
        QProcess::startDetached(tool, {"-q", m_data + "/applications"});
}
