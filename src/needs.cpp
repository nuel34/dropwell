#include "needs.h"

#include <QDirIterator>
#include <QFile>
#include <QFileInfo>
#include <QHash>
#include <QProcess>
#include <QRegularExpression>
#include <QSet>
#include <QStandardPaths>
#include <QtEndian>

namespace needs {

namespace {

constexpr qint64 largestTable = 16 * 1024 * 1024;
constexpr int mostPrograms = 500;

QByteArray partOf(QFile &file, quint64 at, quint64 length) {
    if (length > quint64(largestTable) || at > quint64(file.size()) || !file.seek(qint64(at)))
        return {};
    return file.read(qint64(length));
}

quint64 number(const QByteArray &data, qsizetype at) {
    quint64 value = 0;
    for (qsizetype i = 7; i >= 0 && at + 8 <= data.size(); --i)
        value = value << 8 | quint8(data.at(at + i));
    return value;
}

} // namespace

QStringList of(const QString &program) {
    QFile file(program);
    if (!file.open(QIODevice::ReadOnly))
        return {};
    const QByteArray head = file.read(64);
    // 64 bits, lowest byte first, which is all that Dropwell runs on.
    if (head.size() < 64 || !head.startsWith("\x7f" "ELF\x02\x01"))
        return {};
    const int count = qFromLittleEndian<quint16>(head.constData() + 56);
    const int size = qFromLittleEndian<quint16>(head.constData() + 54);
    if (size < 56)
        return {};
    const QByteArray table = partOf(file, number(head, 32), quint64(count) * size);
    struct Segment { quint64 offset, address, length; };
    QList<Segment> loaded;
    QByteArray dynamic;
    for (qsizetype at = 0; at + 56 <= table.size(); at += size) {
        const quint32 kind = qFromLittleEndian<quint32>(table.constData() + at);
        if (kind == 1)
            loaded << Segment{number(table, at + 8), number(table, at + 16), number(table, at + 32)};
        else if (kind == 2)
            dynamic = partOf(file, number(table, at + 8), number(table, at + 32));
    }
    QList<quint64> names;
    quint64 texts = 0, length = 0;
    for (qsizetype at = 0; at + 16 <= dynamic.size(); at += 16) {
        const quint64 tag = number(dynamic, at), value = number(dynamic, at + 8);
        if (tag == 0)
            break;
        if (tag == 1)
            names << value;
        else if (tag == 5)
            texts = value;
        else if (tag == 10)
            length = value;
    }
    for (const Segment &segment : std::as_const(loaded)) {
        if (texts < segment.address || texts - segment.address >= segment.length)
            continue;
        const QByteArray text = partOf(file, segment.offset + (texts - segment.address), length);
        QStringList found;
        for (const quint64 name : std::as_const(names))
            if (name < quint64(text.size()))
                found << QString::fromUtf8(text.constData() + name, qstrnlen(text.constData() + name, uint(text.size() - name)));
        return found;
    }
    return {};
}

QStringList missing(const QString &program, const QString &folder, const QString &ldconfig) {
    const QStringList places{"/usr/sbin", "/sbin", "/usr/bin"};
    const QString tool = ldconfig.isEmpty() ? QStandardPaths::findExecutable("ldconfig", places) : ldconfig;
    if (tool.isEmpty())
        return {};
    QProcess process;
    process.start(tool, {"-p"});
    if (!process.waitForFinished(5000) || process.exitCode() != 0)
        return {};
    QSet<QString> here;
    static const QRegularExpression line("^\\s+(\\S+) \\(([^)]*)\\) => ");
    const QStringList lines = QString::fromUtf8(process.readAllStandardOutput()).split('\n');
    for (const QString &text : lines) {
        const auto match = line.match(text);
#if defined(__x86_64__)
        // It lists those for 32 bits as well.
        if (!match.captured(2).contains("x86-64"))
            continue;
#endif
        if (match.hasMatch())
            here << match.captured(1);
    }
    // A system that keeps its libraries in another way.
    if (!here.contains("libc.so.6"))
        return {};
    QHash<QString, QString> own;
    QDirIterator it(folder, {"*.so", "*.so.*"}, QDir::Files | QDir::Hidden, QDirIterator::Subdirectories);
    while (it.hasNext()) {
        const QFileInfo info = it.nextFileInfo();
        own.insert(info.fileName(), info.filePath());
    }

    // What its own libraries need counts too.
    QStringList programs{program}, lacking;
    QSet<QString> seen;
    for (int i = 0; i < programs.size() && i < mostPrograms; ++i) {
        const QStringList wanted = of(programs.at(i));
        for (const QString &path : wanted) {
            const QString name = path.section('/', -1);
            if (name.isEmpty() || seen.contains(name))
                continue;
            seen << name;
            if (own.contains(name))
                programs << own.value(name);
            else if (!here.contains(name) && !(path.startsWith('/') && QFileInfo::exists(path)))
                lacking << name;
        }
    }
    return lacking;
}

} // namespace needs
