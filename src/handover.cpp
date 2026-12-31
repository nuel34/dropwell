#include "handover.h"

#include "archive.h"

#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QMimeDatabase>
#include <QProcess>
#include <QRegularExpression>
#include <QStandardPaths>

namespace handover {

namespace {

// The values after "type=" in a list of apps by type.
QStringList appsIn(const QString &list, const QString &type) {
    QFile file(list);
    if (!file.open(QIODevice::ReadOnly))
        return {};
    const QStringList lines = QString::fromUtf8(file.readAll()).split('\n');
    for (const QString &line : lines)
        if (line.startsWith(type + '='))
            return line.mid(type.size() + 1).trimmed().split(';', Qt::SkipEmptyParts);
    return {};
}

QString valueIn(const QString &entry, const QString &key) {
    QFile file(entry);
    if (!file.open(QIODevice::ReadOnly))
        return {};
    int groups = 0;
    const QStringList lines = QString::fromUtf8(file.readAll()).split('\n');
    for (const QString &line : lines) {
        if (line.startsWith('[') && ++groups > 1)
            break;
        if (line.startsWith(key + '='))
            return line.mid(key.size() + 1).trimmed();
    }
    return {};
}

} // namespace

Program programFor(const QString &path) {
    const QString type = QMimeDatabase().mimeTypeForFile(path, QMimeDatabase::MatchExtension).name();
    // The installer noted what opened archives before Dropwell did.
    QStringList ids = appsIn(QStandardPaths::writableLocation(QStandardPaths::GenericConfigLocation)
                                 + "/dropwell/previous-apps", type);
    const QStringList lists = QStandardPaths::locateAll(QStandardPaths::GenericDataLocation, "applications/mimeinfo.cache");
    for (const QString &list : lists)
        ids += appsIn(list, type);
    for (const QString &id : std::as_const(ids)) {
        if (id == "dropwell.desktop")
            continue;
        const QString entry = QStandardPaths::locate(QStandardPaths::GenericDataLocation, "applications/" + id);
        if (entry.isEmpty() || valueIn(entry, "Exec").isEmpty() || valueIn(entry, "Terminal") == "true")
            continue;
        return {valueIn(entry, "Name"), entry};
    }
    return {};
}

bool openWith(const Program &program, const QString &path) {
    QStringList words = QProcess::splitCommand(valueIn(program.entry, "Exec").replace("\\\\", "\\"));
    bool placed = false;
    for (QString &word : words) {
        static const QRegularExpression file("^%[fFuU]$");
        if (file.match(word).hasMatch()) {
            word = path;
            placed = true;
        }
    }
    words.removeIf([](const QString &word) { return word.size() == 2 && word.startsWith('%') && word != "%%"; });
    if (words.isEmpty())
        return false;
    if (!placed)
        words << path;
    const QString command = words.takeFirst();
    return QProcess::startDetached(command, words, QFileInfo(path).path());
}

QString unpackBeside(const QString &path, const QString &tar) {
    const QFileInfo info(path);
    static const QRegularExpression ending("\\.(tar\\.\\w+|t[gxb]z|txz|tzst)$");
    const QString name = info.fileName().remove(ending);
    QString folder = info.path() + '/' + name;
    for (int i = 2; QFileInfo::exists(folder); ++i)
        folder = info.path() + '/' + name + ' ' + QString::number(i);
    if (!QDir().mkpath(folder))
        return {};
    if (!archive::unpack(path, folder, tar)) {
        QDir(folder).removeRecursively();
        return {};
    }
    // One folder in a folder of the same name is one too many.
    const QFileInfoList tops = QDir(folder).entryInfoList(QDir::AllEntries | QDir::Hidden | QDir::System | QDir::NoDotAndDotDot);
    if (tops.size() == 1 && tops.first().isDir() && !tops.first().isSymLink() && tops.first().fileName() == name) {
        const QString aside = folder + ".part";
        if (!QFileInfo::exists(aside) && QDir().rename(folder, aside)) {
            QDir().rename(aside + '/' + name, folder);
            QDir().rmdir(aside);
        }
    }
    return folder;
}

} // namespace handover
