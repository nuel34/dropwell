#pragma once

#include <QByteArray>
#include <QFile>
#include <QHash>
#include <QList>

#include <optional>

// Makes a new version of a file out of the old one and a few downloaded
// pieces. A .zsync file has a short and a long checksum for each block of the
// new version, and blocks the old one has too, at any place, needn't be fetched.
namespace delta {

struct Control {
    QHash<QByteArray, QByteArray> fields; // by name, in lower case
    qint64 length = 0;
    int blockSize = 0;
    int inRow = 1;     // how many blocks have to match before one counts
    int shortSize = 0; // bytes kept of each checksum
    int longSize = 0;
    QByteArray sums;

    qint64 blocks() const { return (length + blockSize - 1) / blockSize; }
    // Only the lines at its start, or all of it.
    static std::optional<QHash<QByteArray, QByteArray>> readFields(const QByteArray &text);
    static std::optional<Control> read(const QByteArray &text);
};

struct Range {
    qint64 start = 0;
    qint64 end = 0; // the first byte after it
};

struct Plan {
    int blockSize = 0;
    qint64 length = 0;
    QList<qint64> from; // where in the old file each block is, or -1
    QList<Range> missing;
    qint64 toFetch = 0;
};

Plan compare(const Control &control, const QByteArray &old);
// Writes the blocks that are here already.
bool copyKnown(const Plan &plan, const QByteArray &old, QFile &file);

} // namespace delta
