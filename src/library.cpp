#include "library.h"

#include "archive.h"
#include "parts.h"

#include <QCryptographicHash>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QLibrary>
#include <QProcess>
#include <QRegularExpression>
#include <QSaveFile>
#include <QSet>
#include <QSettings>
#include <QStandardPaths>
#include <QStorageInfo>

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
    int groups = 0;
    for (const QString &line : lines) {
        // What follows the first group are extra actions, with names of their own.
        if (line.startsWith('[') && ++groups > 1)
            break;
        const qsizetype at = line.indexOf('=');
        if (at > 0)
            values.insert(line.left(at), line.mid(at + 1).replace("\\\\", "\\"));
    }
    return values;
}

const QString folderKey = "X-Dropwell-Folder";
const QString sizeKey = "X-Dropwell-Size";
const QString noIcon = "application-x-executable";
const QString sourceKey = "X-Dropwell-Source";
const QString sumKey = "X-Dropwell-Sum";
const QString stampKey = "X-Dropwell-Stamp";

QString stampOf(const QString &file) {
    const QFileInfo info(file);
    return QString::number(info.size()) + '-' + QString::number(info.lastModified().toMSecsSinceEpoch());
}

} // namespace

Library::Library(const QString &applications, const QString &data, const QString &settings)
    : m_applications(applications.isEmpty() ? QDir::homePath() + "/Applications" : applications)
    , m_data(data.isEmpty() ? QStandardPaths::writableLocation(QStandardPaths::GenericDataLocation) : data)
    , m_settings(!settings.isEmpty() ? settings
                 : (data.isEmpty() ? QStandardPaths::writableLocation(QStandardPaths::GenericConfigLocation) : data) + "/dropwell/dropwell.conf") {}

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

// No id has a dot in it, so this can't be the entry of another app.
QString Library::linksPath(const QString &id) const {
    return m_data + "/applications/" + prefix + id + ".links.desktop";
}

namespace {

// Each name in front of these belongs to somebody else.
bool givesOutNames(const QString &site) {
    static const QSet<QString> sites{"amazonaws.com", "azurewebsites.net", "blogspot.com", "cloudfront.net", "codeberg.page",
                                     "firebaseapp.com", "fly.dev", "github.io", "gitlab.io", "herokuapp.com", "neocities.org",
                                     "netlify.app", "onrender.com", "pages.dev", "r2.dev", "surge.sh", "vercel.app", "web.app",
                                     "windows.net", "wordpress.com", "workers.dev"};
    return sites.contains(site);
}

QString siteOf(const QString &host) {
    const QStringList parts = host.toLower().split('.', Qt::SkipEmptyParts);
    // example.co.uk has a part more than example.com.
    const int count = parts.size() > 2 && parts.last().size() == 2 && parts.at(parts.size() - 2).size() <= 3 ? 3 : 2;
    const QString name = parts.mid(qMax<qsizetype>(0, parts.size() - count)).join('.');
    if (givesOutNames(name))
        return parts.join('.');
    return name == "githubusercontent.com" ? QString("github.com") : name;
}

// Places where anyone can put files, at the same address.
bool isShared(const QString &host) {
    static const QSet<QString> sites{"archive.org", "backblazeb2.com", "bitbucket.org", "codeberg.org", "digitaloceanspaces.com",
                                     "discord.com", "discordapp.com", "discordapp.net", "dropbox.com", "dropboxusercontent.com",
                                     "gitee.com", "github.com", "gitlab.com", "googleapis.com", "googleusercontent.com",
                                     "mediafire.com", "mega.nz", "pling.com", "sharepoint.com", "sourceforge.net"};
    static const QRegularExpression others("^((drive|docs)\\.google\\.com|onedrive\\.live\\.com|s3([.-].*)?\\.amazonaws\\.com)$");
    return sites.contains(siteOf(host)) || others.match(host.toLower()).hasMatch();
}

QString hostOf(const QString &origin) {
    return origin.section('/', 0, 0).section(',', 0, 0);
}

// An older Dropwell wrote down only the site, but also the project.
QString withMaker(const QString &origin, const QString &source) {
    if (origin != hostOf(origin) || siteOf(origin) != "github.com")
        return origin;
    const QString project = source.section('|', 0, 0);
    if (project.startsWith("repos/"))
        return "github.com/" + project.section('/', 1, 1);
    return project.startsWith("repositories/") ? "github.com, project " + project.section('/', 1, 1) : origin;
}

} // namespace

bool Library::sameSite(const QString &one, const QString &other) {
    return siteOf(one) == siteOf(other);
}

bool Library::sameMaker(const QString &one, const QString &other) {
    const QString host = hostOf(one), otherHost = hostOf(other);
    if (isShared(host) || isShared(otherHost))
        return one != host && one.compare(other, Qt::CaseInsensitive) == 0;
    return sameSite(host, otherHost);
}

QString Library::otherOrigin(const AppImage &app) const {
    const auto old = readEntry(entryPath(idFor(app.name)));
    const QString source = old.value(sourceKey), origin = withMaker(old.value("X-Dropwell-Origin"), source);
    if (origin.isEmpty() || !QFileInfo::exists(old.value(marker)))
        return {};
    const QString project = app.source.section('|', 0, 0);
    if (!project.isEmpty() && project.compare(source.section('|', 0, 0), Qt::CaseInsensitive) == 0)
        return {};
    return !app.origin.isEmpty() && sameMaker(origin, withMaker(app.origin, app.source)) ? QString() : origin;
}

// xdg-open and xdg-mime can't read a path in quotes, so links and files would
// not open with an app that needs them.
QString Library::starterFor(const QString &id, const QString &file) const {
    static const QRegularExpression simple("^[A-Za-z0-9/._+-]+$");
    const QString path = starterPath(id);
    if (simple.match(file).hasMatch() || !simple.match(path).hasMatch()) {
        QFile::remove(path);
        return simple.match(file).hasMatch() ? file : quoted(file);
    }
    QSaveFile out(path);
    const QString script = "#!/bin/sh\n# Made by Dropwell.\nexec '" + QString(file).replace("'", "'\\''") + "' \"$@\"\n";
    if (!QDir().mkpath(QFileInfo(path).path()) || !out.open(QIODevice::WriteOnly) || out.write(script.toUtf8()) < 0
        || !out.setPermissions(QFile::ReadOwner | QFile::WriteOwner | QFile::ExeOwner) || !out.commit())
        return quoted(file);
    return path;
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
                       values.value("X-AppImage-Version"), values.value("Icon"), file, values.value(folderKey),
                       values.contains(sizeKey) ? values.value(sizeKey).toLongLong() : QFileInfo(file).size(),
                       values.value("StartupWMClass"), values.value("Comment"),
                       values.value("X-Dropwell-Origin"), values.value(sourceKey), values.value(sumKey).toLatin1(),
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

// The entries are plain files that anything can change, and this decides what
// is moved to the trash.
bool Library::isOurFolder(const QString &folder) const {
    const QFileInfo info(folder);
    return info.isDir() && !info.isSymLink() && !info.fileName().startsWith('.')
        && info.canonicalPath() == QFileInfo(m_applications).canonicalFilePath();
}

bool Library::keepsOld() const {
    return QSettings(m_settings, QSettings::IniFormat).value("keepOldVersions", true).toBool();
}

void Library::setKeepsOld(bool keep) const {
    QSettings(m_settings, QSettings::IniFormat).setValue("keepOldVersions", keep);
}

bool Library::setAside(const QString &id, const QString &app, const QString &to) const {
    if (!QDir().mkpath(to))
        return false;
    const auto values = readEntry(entryPath(id));
    QFile::copy(entryPath(id), to + "/entry");
    QFile::copy(linksPath(id), to + "/links");
    if (const QString icon = values.value("Icon"); icon.startsWith(m_data + "/dropwell/icons/"))
        QFile::copy(icon, to + "/icon");
    return QDir().rename(app, to + "/app");
}

void Library::discardPrevious(const QString &id) const {
    const QString old = previousFolder(id);
    const QFileInfo app(old + "/app");
    // Some apps keep documents beside the program, so a folder isn't deleted.
    if (app.isDir() && !app.isSymLink()) {
        // Under a name that can be recognized there.
        const QString name = old + '/' + QFileInfo(readEntry(old + "/entry").value(folderKey)).fileName();
        QFile::moveToTrash(QDir().rename(app.filePath(), name) ? name : app.filePath());
    }
    if (!QFileInfo(old).isSymLink())
        QDir(old).removeRecursively();
    QDir().rmdir(m_applications + "/.previous");
}

bool Library::retire(const QString &id, const QString &app) const {
    discardPrevious(id);
    if (keepsOld())
        return setAside(id, app, previousFolder(id));
    return QFileInfo(app).isDir() ? QFile::moveToTrash(app) : QFile::remove(app);
}

Library::Previous Library::previous(const QString &id) const {
    const QString old = previousFolder(id);
    const auto values = readEntry(old + "/entry");
    const QFileInfo app(old + "/app");
    if (!app.exists() || values.value(marker).isEmpty())
        return {};
    return {true, values.value("X-AppImage-Version"), values.contains(sizeKey) ? values.value(sizeKey).toLongLong() : app.size()};
}

QString Library::goBack(const QString &id) const {
    const QString old = previousFolder(id), aside = old + ".new";
    const auto now = readEntry(entryPath(id)), then = readEntry(old + "/entry");
    const auto placeOf = [](const QHash<QString, QString> &values) {
        return values.value(folderKey).isEmpty() ? values.value(marker) : values.value(folderKey);
    };
    const QString here = placeOf(now), there = placeOf(then);
    const QString root = QFileInfo(m_applications).absoluteFilePath();
    // Both are plain files that anything can change.
    if (!previous(id).there || QFileInfo(there).absolutePath() != root || QFileInfo(there).fileName().startsWith('.')
        || (!now.value(folderKey).isEmpty() && !isOurFolder(here)))
        return tr("The old version is no longer there.");
    if (here != there && QFileInfo::exists(there))
        return tr("Another file with this name is already in Applications.");
    QDir(aside).removeRecursively();
    // An app from outside the Applications folder stays where it is.
    const bool ours = QFileInfo(here).absolutePath() == root;
    if (!ours || !setAside(id, here, aside)) {
        QDir(aside).removeRecursively();
        return tr("The app could not be put into Applications.");
    }
    if (!QDir().rename(old + "/app", there)) {
        QDir().rename(aside + "/app", here);
        QDir(aside).removeRecursively();
        return tr("The app could not be put into Applications.");
    }
    if (const QString icon = then.value("Icon"); icon.startsWith(m_data + "/dropwell/icons/") && QFileInfo::exists(old + "/icon")) {
        QFile::remove(icon);
        QFile::copy(old + "/icon", icon);
    }
    QFile::remove(linksPath(id));
    QFile::copy(old + "/links", linksPath(id));
    QFile entry(old + "/entry");
    QSaveFile out(entryPath(id));
    if (!entry.open(QIODevice::ReadOnly) || !out.open(QIODevice::WriteOnly) || out.write(entry.readAll()) <= 0 || !out.commit())
        return tr("The app is in Applications, but could not be added to the launcher.");
    if (then.value("Exec").contains(starterPath(id)))
        starterFor(id, then.value(marker));
    else
        QFile::remove(starterPath(id));
    QDir(old).removeRecursively();
    QDir().rename(aside, old);
    refresh();
    return {};
}

// The same file, byte for byte.
static bool isSame(const QString &one, const QString &other) {
    QFile first(one), second(other);
    if (!first.open(QIODevice::ReadOnly) || !second.open(QIODevice::ReadOnly) || first.size() != second.size())
        return false;
    while (!first.atEnd()) {
        const QByteArray part = first.read(1 << 20);
        if (part.isEmpty() || part != second.read(1 << 20))
            return false;
    }
    return true;
}

// Unpacks beside its place first, so that an old version stays whole until the
// new one is.
QString Library::installFolder(const AppImage &app, const QString &id, const QString &before, QString *program) const {
    if (QStorageInfo(m_applications).bytesAvailable() < app.size + app.size / 10)
        return tr("There isn't enough space for this app.");
    const QString part = m_applications + "/." + id + ".part";
    QDir(part).removeRecursively();
    const auto fail = [&](const QString &problem) {
        QDir(part).removeRecursively();
        return problem;
    };
    if (!QDir().mkpath(part) || !archive::unpack(app.path, part))
        return fail(tr("The app could not be unpacked."));
    // Most archives hold one folder with everything in it.
    QString inside = part;
    const QFileInfoList tops = QDir(part).entryInfoList(QDir::AllEntries | QDir::Hidden | QDir::System | QDir::NoDotAndDotDot);
    if (tops.size() == 1 && tops.first().isDir() && !tops.first().isSymLink())
        inside = tops.first().filePath();
    const QFileInfo start(inside + '/' + app.program);
    if (!start.canonicalFilePath().startsWith(QFileInfo(inside).canonicalFilePath() + '/'))
        return fail(tr("The app could not be unpacked."));
    if (!archive::isProgram(start.filePath()))
        return fail(tr("This app was made for another kind of processor."));

    QString folder = before;
    if (folder.isEmpty()) {
        QString name = app.name;
        name.replace('/', '-');
        while (name.startsWith('.'))
            name.remove(0, 1);
        folder = QDir(m_applications).absoluteFilePath(name.isEmpty() ? id : name);
        if (QFileInfo::exists(folder))
            return fail(tr("Another file with this name is already in Applications."));
    } else if (const auto old = readEntry(entryPath(id)); !app.version.isEmpty() && old.value("X-AppImage-Version") == app.version
               && old.value(sizeKey).toLongLong() == app.size) {
        // The same version again isn't one to go back to.
        if (!QFile::moveToTrash(folder))
            return fail(tr("The old version could not be moved out of the way."));
    } else if (!retire(id, folder)) {
        return fail(tr("The old version could not be moved out of the way."));
    }
    if (!QDir().rename(inside, folder)) {
        if (!before.isEmpty())
            QDir().rename(previousFolder(id) + "/app", folder);
        return fail(tr("The app could not be put into Applications."));
    }
    QDir(part).removeRecursively();
    *program = folder + '/' + app.program;
    return {};
}

QString Library::install(const AppImage &app, bool oldFuseHere) const {
    const QString id = idFor(app.name);
    const auto old = readEntry(entryPath(id));
    const QString before = old.value(marker);
    const bool replaces = !before.isEmpty() && QFileInfo::exists(before);
    QString file = before;
    const QString oldFolder = isOurFolder(old.value(folderKey)) ? old.value(folderKey) : QString();
    if (file.isEmpty() || !oldFolder.isEmpty() || QFileInfo(file).path() != QFileInfo(m_applications).absoluteFilePath()) {
        QString name = app.name;
        name.replace('/', '-');
        while (name.startsWith('.'))
            name.remove(0, 1);
        file = QDir(m_applications).absoluteFilePath((name.isEmpty() ? id : name) + ".AppImage");
    }
    if (!QDir().mkpath(m_applications) || !QDir().mkpath(m_data + "/applications")
        || !QDir().mkpath(m_data + "/dropwell/icons"))
        return tr("The Applications folder can't be written to.");

    const bool inPlace = app.folder ? !oldFolder.isEmpty() && app.path == oldFolder : QFileInfo(app.path) == QFileInfo(file);
    QString folder;
    if (app.folder) {
        file = oldFolder + '/' + app.program;
        if (!inPlace) {
            const QString problem = installFolder(app, id, oldFolder, &file);
            if (!problem.isEmpty())
                return problem;
        } else if (!QFileInfo(file).isExecutable()) {
            return tr("This app is no longer there.");
        }
        folder = file.chopped(app.program.size() + 1);
    } else if (!inPlace) {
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
        // The same version again isn't one to go back to.
        if (before == file && QFileInfo::exists(file) && !isSame(part, file) && !retire(id, file)) {
            QFile::remove(part);
            return tr("The old version could not be moved out of the way.");
        }
        if (std::rename(QFile::encodeName(part).constData(), QFile::encodeName(file).constData()) != 0) {
            QFile::remove(part);
            if (before == file)
                QDir().rename(previousFolder(id) + "/app", file);
            return tr("The app could not be put into Applications.");
        }
    } else if (!QFileInfo::exists(file)) {
        return tr("This app is no longer there.");
    } else {
        QFile::setPermissions(file, QFile::permissions(file) | QFile::ExeOwner);
    }

    // An app can change from one kind to the other.
    if (replaces && !inPlace) {
        if (!oldFolder.isEmpty() && !app.folder)
            retire(id, oldFolder);
        else if (oldFolder.isEmpty() && app.folder && QFileInfo(before).path() == QFileInfo(m_applications).absoluteFilePath())
            retire(id, before);
    }

    // Tells this version from the next one, when nothing else does.
    QByteArray sum = app.sum;
    if (sum.isEmpty() && !app.source.isEmpty() && !inPlace) {
        QFile download(app.path);
        QCryptographicHash hash(QCryptographicHash::Sha256);
        if (download.open(QIODevice::ReadOnly) && hash.addData(&download))
            sum = hash.result().toHex();
    }

    QString icon = noIcon;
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
    const bool opensThings = !app.mimeTypes.isEmpty() || !app.linkTypes.isEmpty();
    const QString program = opensThings ? starterFor(id, file) : quoted(file);
    if (!opensThings)
        QFile::remove(starterPath(id));
    lines << "Exec=" + (start + program + ' ' + app.arguments.join(' ')).trimmed()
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
    if (!app.source.isEmpty())
        lines << sourceKey + '=' + escaped(app.source);
    if (!sum.isEmpty())
        lines << sumKey + '=' + QString::fromLatin1(sum);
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
    if (app.folder)
        lines << folderKey + '=' + escaped(folder) << sizeKey + '=' + QString::number(app.size);
    lines << stampKey + '=' + stamp;
    lines << marker + '=' + escaped(file);
    QFile::remove(linksPath(id));
    if (!app.linkTypes.isEmpty()) {
        QSaveFile links(linksPath(id));
        const QStringList link{"[Desktop Entry]", "Type=Application", "Name=" + escaped(app.name), "NoDisplay=true",
                               "Exec=" + start + program + ' ' + app.linkArguments, "Icon=" + escaped(icon), "Terminal=false",
                               "MimeType=" + escaped(app.linkTypes)};
        if (links.open(QIODevice::WriteOnly) && links.write(link.join('\n').toUtf8() + '\n') > 0)
            links.commit();
    }
    QSaveFile out(entryPath(id));
    if (!out.open(QIODevice::WriteOnly) || out.write(lines.join('\n').toUtf8() + '\n') < 0 || !out.commit())
        return tr("The app is in Applications, but could not be added to the launcher.");
    refresh();
    return {};
}

bool Library::readAgain(const QString &id, const QString &unsquashfs) const {
    const auto old = readEntry(entryPath(id));
    const QString folder = old.value(folderKey);
    AppImage app = folder.isEmpty() ? AppImage::read(old.value(marker), unsquashfs) : archive::readFolder(folder, old.value(marker).mid(folder.size() + 1));
    // The app may be in the middle of writing it.
    if (app.problem != AppImage::None || !app.described)
        return false;
    app.name = old.value("Name");
    app.origin = old.value("X-Dropwell-Origin");
    app.source = old.value(sourceKey);
    // Without a stamp it is from an older Dropwell, and needn't have changed.
    if (app.version.isEmpty() && !old.contains(stampKey))
        app.version = old.value("X-AppImage-Version");
    QLibrary fuse("fuse", 2);
    return install(app, fuse.load()).isEmpty();
}

QString Library::twinOf(const QString &name, const QString &file) const {
    static const QRegularExpression first("^\\s*(?:\"([^\"]+)\"|(\\S+))");
    const QString program = QFileInfo(file).canonicalFilePath();
    const QFileInfoList all = QDir(entriesFolder()).entryInfoList({"*.desktop"}, QDir::Files | QDir::NoSymLinks);
    for (const QFileInfo &info : all) {
        if (info.fileName().startsWith(prefix) || program.isEmpty())
            continue;
        const auto values = readEntry(info.filePath());
        // One with another name is a shortcut for something else, such as a
        // private window.
        if (values.value("Name").compare(name, Qt::CaseInsensitive) != 0 || values.value("NoDisplay") == "true"
            || values.value("Hidden") == "true")
            continue;
        const auto word = first.match(values.value("Exec"));
        // It may start the app through a script, and name the app as TryExec.
        for (const QString &start : {QString(word.captured(1) + word.captured(2)), values.value("TryExec")})
            if (!start.isEmpty() && QFileInfo(start).canonicalFilePath() == program)
                return info.filePath();
    }
    return {};
}

void Library::hideTwins() const {
    bool changed = false;
    for (const Entry &entry : entries()) {
        const QString twin = twinOf(entry.name, entry.file);
        QFile file(entryPath(entry.id));
        if (!file.open(QIODevice::ReadOnly))
            continue;
        const QStringList before = QString::fromUtf8(file.readAll()).trimmed().split('\n');
        QStringList lines = before;
        lines.removeAll("NoDisplay=true");
        if (!twin.isEmpty())
            lines.insert(1, "NoDisplay=true");
        // The app may have brought a picture that its archive didn't have.
        if (const qsizetype at = lines.indexOf("Icon=" + noIcon); at >= 0 && !twin.isEmpty()) {
            const QString name = readEntry(twin).value("Icon");
            const QString from = name.startsWith('/') ? name : archive::systemIcon({name});
            const QString to = m_data + "/dropwell/icons/" + entry.id + '.' + QFileInfo(from).suffix();
            QFile picture(from);
            if (!from.isEmpty() && picture.size() <= parts::largestIcon && picture.open(QIODevice::ReadOnly)) {
                const QByteArray icon = picture.readAll();
                QSaveFile out(to);
                if (parts::kindOf(icon) == QFileInfo(to).suffix() && QDir().mkpath(QFileInfo(to).path())
                    && out.open(QIODevice::WriteOnly) && out.write(icon) == icon.size() && out.commit())
                    lines[at] = "Icon=" + escaped(to);
            }
        }
        if (lines == before)
            continue;
        QSaveFile out(file.fileName());
        if (out.open(QIODevice::WriteOnly) && out.write(lines.join('\n').toUtf8() + '\n') > 0 && out.commit())
            changed = true;
    }
    if (changed)
        refresh();
}

QString Library::remove(const QString &id) const {
    const auto values = readEntry(entryPath(id));
    const QString file = values.value(marker);
    if (file.isEmpty())
        return tr("This app is no longer there.");
    const QString folder = values.value(folderKey);
    if (!folder.isEmpty() && !isOurFolder(folder))
        return tr("The app could not be moved to the trash.");
    const QString twin = twinOf(values.value("Name"), file);
    if (QFileInfo::exists(file) && !QFile::moveToTrash(folder.isEmpty() ? file : folder))
        return tr("The app could not be moved to the trash.");
    discardPrevious(id);
    QFile::remove(entryPath(id));
    QFile::remove(linksPath(id));
    QFile::remove(starterPath(id));
    // It starts nothing any more.
    if (!twin.isEmpty())
        QFile::moveToTrash(twin);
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
    QString rest = line.mid(line.lastIndexOf('"') + 1);
    for (const QString &program : {file, starterPath(id)})
        if (const qsizetype at = line.indexOf(program + ' '); !line.contains('"') && at >= 0)
            rest = line.mid(at + program.size());
    if (rest == line)
        rest.clear();
    for (const QString &word : rest.split(' ', Qt::SkipEmptyParts))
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
