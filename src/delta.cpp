#include "delta.h"

#include <QCryptographicHash>


namespace delta {

namespace {

// A request costs about as much as this many bytes, so smaller gaps between
// two pieces are fetched along.
constexpr qint64 smallestGap = 8 * 1024;
constexpr int mostRanges = 200;

// The checksum of a block that can be moved along by one byte at a time.
struct Rolling {
    quint16 a = 0, b = 0;

    void start(const uchar *data, int size) {
        a = b = 0;
        for (int i = 0; i < size; ++i) {
            a += data[i];
            b += quint16(size - i) * data[i];
        }
    }
    void move(uchar out, uchar in, int size) {
        a += in - out;
        b += a - quint16(size) * out;
    }
    quint32 value(quint32 mask) const { return (quint32(a) << 16 | b) & mask; }
};

} // namespace

std::optional<QHash<QByteArray, QByteArray>> Control::readFields(const QByteArray &text) {
    const qsizetype end = text.indexOf("\n\n");
    if (end < 0 || !text.startsWith("zsync:"))
        return {};
    QHash<QByteArray, QByteArray> fields;
    for (const QByteArray &line : text.left(end).split('\n'))
        if (const qsizetype at = line.indexOf(':'); at > 0)
            fields.insert(line.left(at).toLower(), line.mid(at + 1).trimmed());
    return fields;
}

std::optional<Control> Control::read(const QByteArray &text) {
    const auto fields = readFields(text);
    if (!fields)
        return {};
    Control control;
    control.fields = *fields;
    control.length = fields->value("length").toLongLong();
    control.blockSize = fields->value("blocksize").toInt();
    const QList<QByteArray> sizes = fields->value("hash-lengths").split(',');
    if (sizes.size() != 3)
        return {};
    control.inRow = sizes[0].toInt();
    control.shortSize = sizes[1].toInt();
    control.longSize = sizes[2].toInt();
    if (control.length <= 0 || control.blockSize < 256 || control.blockSize > 1024 * 1024 || control.inRow < 1
        || control.inRow > 2 || control.shortSize < 1 || control.shortSize > 4 || control.longSize < 3
        || control.longSize > 16)
        return {};
    control.sums = text.mid(text.indexOf("\n\n") + 2);
    if (control.sums.size() / (control.shortSize + control.longSize) != control.blocks()
        || control.sums.size() % (control.shortSize + control.longSize) != 0)
        return {};
    return control;
}

Plan compare(const Control &control, const QByteArray &old) {
    const int size = control.blockSize;
    const int entry = control.shortSize + control.longSize;
    const qsizetype blocks = control.blocks();
    const quint32 mask = control.shortSize == 4 ? 0xffffffffu : (1u << (8 * control.shortSize)) - 1;
    Plan plan;
    plan.blockSize = size;
    plan.length = control.length;
    plan.from.fill(-1, blocks);

    const auto shortOf = [&](qsizetype block) {
        quint32 value = 0;
        for (int i = 0; i < control.shortSize; ++i)
            value = value << 8 | uchar(control.sums[block * entry + i]);
        return value;
    };
    const auto longOf = [&](qsizetype block) {
        return QByteArrayView(control.sums).sliced(block * entry + control.shortSize, control.longSize);
    };

    // Blocks that are alike, and followed by one that is alike, are looked for
    // once: a file full of zeros would take forever otherwise.
    QHash<QByteArray, qsizetype> firstLike;
    QList<qsizetype> likeBlock(blocks);
    QHash<quint32, QList<qsizetype>> byShort;
    QByteArray maybe(1 << 16, 0); // quickly rules out most places
    const auto slot = [](quint32 value) { return (value ^ value >> 16) & 0xffff; };
    for (qsizetype i = 0; i < blocks; ++i) {
        const QByteArray key = control.sums.mid(i * entry, entry)
            + (control.inRow > 1 && i + 1 < blocks ? control.sums.mid((i + 1) * entry, control.shortSize) : QByteArray());
        const auto known = firstLike.constFind(key);
        likeBlock[i] = known == firstLike.constEnd() ? i : *known;
        if (likeBlock[i] != i)
            continue;
        firstLike.insert(key, i);
        const quint32 value = shortOf(i);
        byShort[value] << i;
        maybe[slot(value)] = 1;
    }

    // The last block counts as filled up with zeros, in both files.
    const QByteArray data = old + QByteArray(2 * size, 0);
    const auto *at = reinterpret_cast<const uchar *>(data.constData());
    const auto sumAt = [&](qsizetype place) {
        return QCryptographicHash::hash(QByteArrayView(data).sliced(place, size), QCryptographicHash::Md4)
            .first(control.longSize);
    };
    Rolling here, next;
    here.start(at, size);
    next.start(at + size, size);
    qsizetype expected = -1; // the block after one that was just found
    for (qsizetype place = 0; place < old.size();) {
        const quint32 value = here.value(mask);
        qsizetype match = -1;
        QByteArray sum;
        if (expected >= 0 && expected < blocks && shortOf(expected) == value) {
            sum = sumAt(place);
            if (longOf(expected) == sum)
                match = expected;
        }
        if (match < 0 && maybe[slot(value)]) {
            const auto found = byShort.constFind(value);
            if (found != byShort.constEnd()) {
                for (const qsizetype block : *found) {
                    if (control.inRow > 1 && block + 1 < blocks && shortOf(block + 1) != next.value(mask))
                        continue;
                    if (sum.isEmpty())
                        sum = sumAt(place);
                    if (longOf(block) == sum) {
                        match = block;
                        break;
                    }
                }
            }
        }
        if (match >= 0) {
            plan.from[match] = place;
            if (plan.from[likeBlock[match]] < 0)
                plan.from[likeBlock[match]] = place;
            expected = match + 1;
            place += size;
            if (place < old.size()) {
                here = next;
                next.start(at + place + size, size);
            }
        } else {
            expected = -1;
            here.move(at[place], at[place + size], size);
            if (place + 2 * size < data.size())
                next.move(at[place + size], at[place + 2 * size], size);
            ++place;
        }
    }

    for (qsizetype i = 0; i < blocks; ++i) {
        if (plan.from[i] < 0)
            plan.from[i] = plan.from[likeBlock[i]];
        if (plan.from[i] >= 0)
            continue;
        const qint64 start = qint64(i) * size, end = qMin(start + size, plan.length);
        if (!plan.missing.isEmpty() && plan.missing.last().end == start)
            plan.missing.last().end = end;
        else
            plan.missing << Range{start, end};
    }
    for (qint64 gap = smallestGap;; gap *= 2) {
        QList<Range> joined;
        for (const Range &range : std::as_const(plan.missing)) {
            if (!joined.isEmpty() && range.start - joined.last().end <= gap)
                joined.last().end = range.end;
            else
                joined << range;
        }
        plan.missing = joined;
        if (joined.size() <= mostRanges)
            break;
    }
    for (const Range &range : std::as_const(plan.missing))
        plan.toFetch += range.end - range.start;
    return plan;
}

bool copyKnown(const Plan &plan, const QByteArray &old, QFile &file) {
    if (!file.resize(plan.length))
        return false;
    for (qsizetype i = 0; i < plan.from.size(); ++i) {
        const qint64 from = plan.from[i];
        if (from < 0)
            continue;
        const qint64 start = qint64(i) * plan.blockSize;
        const qint64 size = qMin<qint64>(plan.blockSize, plan.length - start);
        // What lies behind the old file's end counts as zeros.
        QByteArray block = old.mid(from, size);
        block.append(size - block.size(), 0);
        if (!file.seek(start) || file.write(block) != size)
            return false;
    }
    return file.flush();
}

} // namespace delta
