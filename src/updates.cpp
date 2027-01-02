#include "updates.h"

#include "parts.h"

#include <QCoreApplication>
#include <QCryptographicHash>
#include <QDateTime>
#include <QDir>
#include <QEventLoopLocker>
#include <QFile>
#include <QFileInfo>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QLibrary>
#include <QLocale>
#include <QNetworkAccessManager>
#include <QNetworkReply>
#include <QRegularExpression>
#include <QStandardPaths>
#include <QSysInfo>
#include <QThreadPool>
#include <QVersionNumber>

#include <memory>
#include <utility>

namespace {

constexpr qint64 largestAnswer = 8 * 1024 * 1024;
constexpr qint64 largestHeader = 16 * 1024;
constexpr qint64 largestControl = 64 * 1024 * 1024;
constexpr qint64 largestCompared = 512 * 1024 * 1024;
constexpr int atOnce = 6;
constexpr qint64 largestApp = 8LL * 1024 * 1024 * 1024;

QByteArray sha1Of(const QString &path) {
    QFile file(path);
    QCryptographicHash hash(QCryptographicHash::Sha1);
    return file.open(QIODevice::ReadOnly) && hash.addData(&file) ? hash.result().toHex() : QByteArray();
}

QVersionNumber numberOf(const QString &version) {
    static const QRegularExpression number("^v?(\\d+(\\.\\d+)+)");
    return QVersionNumber::fromString(number.match(version).captured(1));
}

// "0.2.0" for "v0.2.0", and nothing for what isn't a plain release.
QString releaseOf(const QString &tag) {
    static const QRegularExpression release(QRegularExpression::anchoredPattern("v(\\d{1,6}(\\.\\d{1,6}){1,3})"));
    return release.match(tag).captured(1);
}

// Within the last day. A time still to come is from a clock that was wrong.
bool isRecent(const QDateTime &last) {
    const QDateTime time = QDateTime::currentDateTimeUtc();
    return last.isValid() && last <= time && last.secsTo(time) < 24 * 60 * 60;
}

QByteArray readAll(const QString &path) {
    QFile file(path);
    return file.open(QIODevice::ReadOnly) ? file.readAll() : QByteArray();
}

QString sizeText(qint64 size) {
    return QLocale().formattedDataSize(size, size < 10'000'000 ? 1 : 0, QLocale::DataSizeSIFormat);
}

} // namespace

// An update of which only the missing pieces are fetched.
struct Updates::Pieces {
    QString id;
    Offer offer;
    std::shared_ptr<Job> job;
    QFile file;
    QUrl url; // where the first request ended up
    qsizetype next = 0;
    int running = 0;
    qint64 received = 0;
};

void Updates::Job::stop() {
    stopped = true;
    const auto all = replies;
    for (const auto &reply : all)
        if (reply)
            reply->abort();
}

Updates::Updates(const Library &library, const QString &settings, const QString &unsquashfs, const QString &github,
                 bool plainAllowed, QObject *parent)
    : QObject(parent), m_library(library), m_unsquashfs(unsquashfs), m_github(github), m_plainAllowed(plainAllowed)
    , m_settings(settings.isEmpty()
                     ? QStandardPaths::writableLocation(QStandardPaths::GenericConfigLocation) + "/dropwell/dropwell.conf"
                     : settings, QSettings::IniFormat)
    , m_network(new QNetworkAccessManager(this)) {}

Updates::~Updates() {
    const QStringList ids = m_jobs.keys();
    for (const QString &id : ids)
        cancel(id);
}

bool Updates::isOlderOrSame(const QString &offered, const QString &installed) {
    const QVersionNumber a = numberOf(offered), b = numberOf(installed);
    return !a.isNull() && !b.isNull() && a.normalized() <= b.normalized();
}

bool Updates::enabled() const {
    return m_settings.value("lookForUpdates", true).toBool();
}

void Updates::setEnabled(bool enabled) {
    if (enabled == this->enabled())
        return;
    m_settings.setValue("lookForUpdates", enabled);
    emit enabledChanged();
    if (enabled) {
        check(true);
    } else {
        m_offers.clear();
        m_newDropwell.clear();
        // Forgotten first, since its end is told at once.
        if (const auto reply = std::exchange(m_askingDropwell, nullptr))
            reply->abort();
        emit changed();
    }
}

QVariantMap Updates::found() const {
    QVariantMap found;
    for (auto it = m_offers.begin(); it != m_offers.end(); ++it) {
        QVariantMap offer{{"version", it->version}, {"size", sizeText(it->length)}, {"prepared", it->prepared}};
        if (it->plan)
            offer.insert("part", sizeText(it->plan->toFetch));
        found.insert(it.key(), offer);
    }
    return found;
}

bool Updates::allowed(const QUrl &url) const {
    return url.isValid() && !url.host().isEmpty() && (url.scheme() == "https" || (m_plainAllowed && url.scheme() == "http"));
}

QNetworkReply *Updates::get(const QUrl &url, const QByteArray &range) {
    QNetworkRequest request(url);
    request.setHeader(QNetworkRequest::UserAgentHeader, "dropwell");
    request.setAttribute(QNetworkRequest::RedirectPolicyAttribute, QNetworkRequest::NoLessSafeRedirectPolicy);
    request.setTransferTimeout(30000);
    if (!range.isEmpty()) {
        request.setRawHeader("Range", range);
        // Positions count in the file itself, so it must come as it is.
        request.setRawHeader("Accept-Encoding", "identity");
    }
    auto *reply = m_network->get(request);
    connect(reply, &QNetworkReply::finished, reply, &QObject::deleteLater);
    return reply;
}

void Updates::check(bool now) {
    if (!enabled())
        return;
    checkDropwell(now);
    for (const Library::Entry &entry : m_library.entries()) {
        if (m_jobs.contains(entry.id) || m_progress.contains(entry.id))
            continue;
        const QString group = "checked/" + entry.id + '/';
        if (!now && isRecent(m_settings.value(group + "time").toDateTime())) {
            // What was found then is still good to show.
            const Offer offer{m_settings.value(group + "url").toUrl(), m_settings.value(group + "length").toLongLong(),
                              m_settings.value(group + "sha1").toByteArray(),
                              m_settings.value(group + "sha256").toByteArray(), m_settings.value(group + "version").toString(),
                              m_settings.value(group + "control").toUrl(), false, {}};
            if (allowed(offer.url))
                compare(entry, offer);
            continue;
        }
        if (const QString address = entry.folder.isEmpty() ? AppImage::updateAddress(entry.file) : QString(); !address.isEmpty())
            ask(entry, address);
        else if (!entry.source.isEmpty())
            askProject(entry);
        else if (!entry.folder.isEmpty())
            askMaker(entry);
    }
}

// Dropwell only tells about its own new version: a package belongs to the
// system, so putting it in place takes the password it never asks for.
void Updates::checkDropwell(bool now) {
    if (m_ownVersion.isEmpty() || m_askingDropwell)
        return;
    if (!now && isRecent(m_settings.value("dropwell/time").toDateTime()))
        return compareDropwell(m_settings.value("dropwell/version").toString());
    const QUrl url(m_github + "/repos/nuel34/dropwell/releases/latest");
    if (!allowed(url))
        return;
    auto *reply = get(url);
    m_askingDropwell = reply;
    connect(reply, &QNetworkReply::readyRead, reply, [reply] {
        if (reply->bytesAvailable() > largestAnswer)
            reply->abort();
    });
    connect(reply, &QNetworkReply::finished, this, [this, reply] {
        if (m_askingDropwell == reply)
            m_askingDropwell = nullptr;
        if (reply->error() != QNetworkReply::NoError)
            return;
        const QString tag = QJsonDocument::fromJson(reply->readAll()).object()["tag_name"].toString();
        if (releaseOf(tag).isEmpty())
            return; // no real answer, so the next look asks again
        m_settings.setValue("dropwell/time", QDateTime::currentDateTimeUtc());
        m_settings.setValue("dropwell/version", tag);
        compareDropwell(tag);
    });
}

void Updates::compareDropwell(const QString &tag) {
    const QString version = releaseOf(tag);
    const QString newer = enabled() && !version.isEmpty() && !isOlderOrSame(version, m_ownVersion) ? version : QString();
    if (newer == m_newDropwell)
        return;
    m_newDropwell = newer;
    emit changed();
}

// The address is one of the forms the AppImage specification lists.
void Updates::ask(const Library::Entry &entry, const QString &address) {
    const QStringList parts = address.split('|');
    if (parts.size() == 2 && parts[0] == "zsync")
        readControlFile(entry, QUrl(parts[1]), {});
    else if (parts.size() == 5 && parts[0] == "gh-releases-zsync")
        askGitHub(entry, parts);
}

void Updates::askGitHub(const Library::Entry &entry, const QStringList &parts) {
    static const QRegularExpression simple("^[A-Za-z0-9_-][A-Za-z0-9._-]*$");
    for (int i = 1; i < 4; ++i)
        if (!simple.match(parts[i]).hasMatch())
            return;
    const QString tag = parts[3];
    const bool list = tag == "latest-pre" || tag == "latest-all";
    const QUrl url(m_github + "/repos/" + parts[1] + '/' + parts[2] + "/releases"
                   + (list ? "?per_page=10" : tag == "latest" ? "/latest" : "/tags/" + tag));
    auto *reply = get(url);
    connect(reply, &QNetworkReply::readyRead, reply, [reply] {
        if (reply->bytesAvailable() > largestAnswer)
            reply->abort();
    });
    connect(reply, &QNetworkReply::finished, this, [this, reply, entry, parts, tag] {
        if (reply->error() != QNetworkReply::NoError)
            return;
        const QJsonDocument answer = QJsonDocument::fromJson(reply->readAll());
        QJsonObject release = answer.object();
        for (const QJsonValue &one : answer.array()) {
            if (one["draft"].toBool() || (tag == "latest-pre" && !one["prerelease"].toBool()))
                continue;
            release = one.toObject();
            break;
        }
        const QRegularExpression wanted(QRegularExpression::wildcardToRegularExpression(parts[4]));
        for (const QJsonValue &asset : release["assets"].toArray())
            if (wanted.match(asset["name"].toString()).hasMatch())
                return readControlFile(entry, QUrl(asset["browser_download_url"].toString()), release["tag_name"].toString());
    });
}

void Updates::remember(const QString &id, const Offer &offer) {
    const QString group = "checked/" + id + '/';
    m_settings.setValue(group + "time", QDateTime::currentDateTimeUtc());
    m_settings.setValue(group + "url", offer.url);
    m_settings.setValue(group + "length", offer.length);
    m_settings.setValue(group + "sha1", offer.sha1);
    m_settings.setValue(group + "sha256", offer.sha256);
    m_settings.setValue(group + "version", offer.version);
    m_settings.setValue(group + "control", offer.control);
}

// The newest release of the project on GitHub that the app was downloaded from.
void Updates::askProject(const Library::Entry &entry) {
    static const QRegularExpression project("^(repos/[A-Za-z0-9_-][A-Za-z0-9._-]*/[A-Za-z0-9_-][A-Za-z0-9._-]*|repositories/[0-9]+)$");
    const QString place = entry.source.section('|', 0, 0), name = entry.source.section('|', 1);
    if (!project.match(place).hasMatch() || name.isEmpty())
        return;
    auto *reply = get(QUrl(m_github + '/' + place + "/releases/latest"));
    connect(reply, &QNetworkReply::readyRead, reply, [reply] {
        if (reply->bytesAvailable() > largestAnswer)
            reply->abort();
    });
    connect(reply, &QNetworkReply::finished, this, [this, reply, entry, name] {
        if (reply->error() != QNetworkReply::NoError)
            return;
        const QJsonObject release = QJsonDocument::fromJson(reply->readAll()).object();
        // The same file, with another version in its name.
        static const QRegularExpression version("\\d+(\\.\\d+)+");
        QString pattern;
        qsizetype from = 0;
        for (auto it = version.globalMatch(name); it.hasNext();) {
            const auto match = it.next();
            pattern += QRegularExpression::escape(name.mid(from, match.capturedStart() - from)) + "\\d+(\\.\\d+)*";
            from = match.capturedEnd();
        }
        const QRegularExpression wanted('^' + pattern + QRegularExpression::escape(name.mid(from)) + '$');
        QList<QJsonObject> fitting;
        for (const QJsonValue &asset : release["assets"].toArray())
            if (wanted.match(asset["name"].toString()).hasMatch())
                fitting << asset.toObject();
        Offer offer;
        if (fitting.size() == 1) {
            const QString digest = fitting.first()["digest"].toString();
            offer.url = QUrl(fitting.first()["browser_download_url"].toString());
            offer.length = fitting.first()["size"].toInteger();
            offer.version = release["tag_name"].toString().left(40);
            offer.sha256 = digest.startsWith("sha256:") ? digest.mid(7).toLatin1().toLower() : QByteArray();
        }
        static const QRegularExpression hash("^[0-9a-f]{64}$");
        if (!allowed(offer.url) || offer.length <= 0 || offer.length >= largestApp
            || !hash.match(QString::fromLatin1(offer.sha256)).hasMatch())
            offer = {}; // nothing to be sure about, until tomorrow
        remember(entry.id, offer);
        compare(entry, offer);
    });
}

// VS Code and its relatives say in one of their files whom to ask.
void Updates::askMaker(const Library::Entry &entry) {
    const QJsonObject product = QJsonDocument::fromJson(
        parts::contents(entry.folder, entry.folder + "/resources/app/product.json", 4 * 1024 * 1024)).object();
    static const QRegularExpression simple("^[A-Za-z0-9-]{1,64}$");
    const QString quality = product["quality"].toString(), commit = product["commit"].toString();
    const QUrl maker(product["updateUrl"].toString());
    if (!allowed(maker) || !simple.match(quality).hasMatch() || !simple.match(commit).hasMatch())
        return;
    const QString kind = QSysInfo::currentCpuArchitecture() == "arm64" ? "linux-arm64" : "linux-x64";
    auto *reply = get(QUrl(maker.toString(QUrl::StripTrailingSlash) + "/api/update/" + kind + '/' + quality + '/' + commit));
    connect(reply, &QNetworkReply::readyRead, reply, [reply] {
        if (reply->bytesAvailable() > largestAnswer)
            reply->abort();
    });
    connect(reply, &QNetworkReply::finished, this, [this, reply, entry] {
        if (reply->error() != QNetworkReply::NoError)
            return;
        // An empty answer means that there is nothing newer.
        const QJsonObject answer = QJsonDocument::fromJson(reply->readAll()).object();
        Offer offer;
        offer.url = QUrl(answer["url"].toString());
        offer.version = answer["productVersion"].toString(answer["name"].toString()).left(40);
        offer.sha256 = answer["sha256hash"].toString().toLatin1().toLower();
        static const QRegularExpression hash("^[0-9a-f]{64}$");
        if (!allowed(offer.url) || !offer.url.path().endsWith(".tar.gz") || !hash.match(QString::fromLatin1(offer.sha256)).hasMatch()) {
            remember(entry.id, {});
            return compare(entry, {});
        }
        measure(entry, offer);
    });
}

// Asks for the first byte only, to hear how many there are.
void Updates::measure(const Library::Entry &entry, const Offer &offer) {
    auto *reply = get(offer.url, "bytes=0-0");
    connect(reply, &QNetworkReply::metaDataChanged, this, [this, reply, entry, offer] {
        const QByteArray range = reply->rawHeader("Content-Range");
        Offer measured = offer;
        measured.length = range.mid(range.lastIndexOf('/') + 1).toLongLong();
        if (reply->attribute(QNetworkRequest::HttpStatusCodeAttribute).toInt() == 206 && measured.length > 0 && measured.length < largestApp) {
            remember(entry.id, measured);
            compare(entry, measured);
        }
        if (reply->attribute(QNetworkRequest::HttpStatusCodeAttribute).toInt() == 200)
            reply->abort(); // it would send all of it
    });
}

// A .zsync file starts with a few lines about the newest version. The rest,
// which can be large, is left where it is.
void Updates::readControlFile(const Library::Entry &entry, const QUrl &url, const QString &version) {
    if (!allowed(url))
        return;
    auto *reply = get(url, "bytes=0-4095");
    auto text = std::make_shared<QByteArray>();
    const auto read = [this, reply, text, entry, url, version] {
        if (text->contains("\n\n") || reply->error() != QNetworkReply::NoError)
            return;
        *text += reply->read(largestHeader);
        const qsizetype end = text->indexOf("\n\n");
        if (end < 0) {
            if (text->size() >= largestHeader)
                reply->abort();
            return;
        }
        const auto fields = delta::Control::readFields(*text);
        Offer offer;
        offer.version = version.left(40);
        offer.control = url;
        if (fields && readOffer(*fields, offer) && allowed(offer.url)) {
            remember(entry.id, offer);
            compare(entry, offer);
        }
        reply->abort();
    };
    connect(reply, &QNetworkReply::readyRead, this, read);
    connect(reply, &QNetworkReply::finished, this, read);
}

bool Updates::readOffer(const QHash<QByteArray, QByteArray> &fields, Offer &offer) {
    static const QRegularExpression hash("^[0-9a-f]{40}$");
    offer.url = offer.control.resolved(QUrl(QString::fromUtf8(fields.value("url"))));
    offer.length = fields.value("length").toLongLong();
    offer.sha1 = fields.value("sha-1").toLower();
    return fields.contains("url") && offer.length > 0 && offer.length < largestApp
        && hash.match(QString::fromLatin1(offer.sha1)).hasMatch();
}

// It is an update when it is another file than the one that is here, unless
// the versions say that it is an older one.
void Updates::compare(const Library::Entry &entry, const Offer &offer) {
    if (isOlderOrSame(offer.version, entry.version))
        return;
    if (offer.sha1.isEmpty()) {
        // Without the old download, only the versions can tell.
        const bool newer = !offer.sha256.isEmpty() && offer.sha256 != entry.sum
            && (!entry.sum.isEmpty() || (!numberOf(offer.version).isNull() && !numberOf(entry.version).isNull()));
        if (m_progress.contains(entry.id) || m_jobs.contains(entry.id) || !enabled())
            return;
        m_offers.remove(entry.id);
        if (newer) {
            m_offers.insert(entry.id, offer);
            m_offers[entry.id].prepared = true; // there is no list of pieces
        }
        emit changed();
        return;
    }
    QThreadPool::globalInstance()->start([self = QPointer(this), entry, offer] {
        const QByteArray here = sha1Of(entry.file);
        QMetaObject::invokeMethod(qApp, [self, entry, offer, here] {
            if (!self || here.isEmpty() || !self->enabled() || self->m_progress.contains(entry.id))
                return;
            if (here == offer.sha1)
                self->m_offers.remove(entry.id);
            else if (self->m_offers.value(entry.id).sha1 != offer.sha1)
                self->m_offers.insert(entry.id, offer);
            emit self->changed();
        });
    });
}

QString Updates::partOf(const QString &id) const {
    return m_library.folder() + "/." + id + ".download";
}

void Updates::fail(const QString &id, const QString &problem) {
    m_progress.remove(id);
    m_problems.insert(id, problem);
    emit changed();
}

QString Updates::fileOf(const QString &id) const {
    for (const Library::Entry &entry : m_library.entries())
        if (entry.id == id)
            return entry.file;
    return {};
}

void Updates::prepare(const QString &id) {
    if (!m_offers.contains(id) || m_offers.value(id).prepared || m_jobs.contains(id))
        return;
    const auto job = std::make_shared<Job>();
    m_jobs.insert(id, job);
    const Offer offer = m_offers.value(id);
    const auto finish = [this, id, job](const Offer &offer) {
        if (job->stopped)
            return;
        m_jobs.remove(id);
        if (!m_offers.contains(id) && !m_progress.contains(id))
            return; // switched off meanwhile
        m_offers.insert(id, offer);
        m_offers[id].prepared = true;
        if (m_progress.contains(id))
            offer.plan ? fetchPieces(id) : fetchAll(id);
        emit changed();
    };
    if (!allowed(offer.control))
        return finish(offer);
    auto *reply = get(offer.control);
    job->replies << reply;
    connect(reply, &QNetworkReply::readyRead, reply, [reply] {
        if (reply->bytesAvailable() > largestControl)
            reply->abort();
    });
    connect(reply, &QNetworkReply::finished, this, [this, reply, job, id, offer, finish] {
        if (job->stopped)
            return;
        if (reply->error() != QNetworkReply::NoError)
            return finish(offer);
        QThreadPool::globalInstance()->start([self = QPointer(this), text = reply->readAll(), file = fileOf(id), offer, finish] {
            Offer ready = offer;
            const auto control = delta::Control::read(text);
            // There may be a still newer one since the last look.
            if (const auto fields = delta::Control::readFields(text); fields && !readOffer(*fields, ready))
                ready = offer;
            if (control && ready.sha1 == control->fields.value("sha-1").toLower()
                && QFileInfo(file).size() <= largestCompared
                && QCryptographicHash::supportsAlgorithm(QCryptographicHash::Md4)) {
                const delta::Plan plan = delta::compare(*control, readAll(file));
                // For a few percent the many requests aren't worth it.
                if (plan.toFetch < plan.length / 10 * 9)
                    ready.plan = std::make_shared<const delta::Plan>(plan);
            }
            QMetaObject::invokeMethod(qApp, [self, offer, ready, finish] {
                if (self)
                    finish(self->allowed(ready.url) ? ready : offer);
            });
        });
    });
}

void Updates::update(const QString &id) {
    if (!m_offers.contains(id) || m_progress.contains(id))
        return;
    m_problems.remove(id);
    m_progress.insert(id, 0.0);
    emit changed();
    if (!m_offers.value(id).prepared)
        prepare(id); // and then on from there, also when it was under way
    else if (m_offers.value(id).plan)
        fetchPieces(id);
    else
        fetchAll(id);
}

void Updates::fetchPieces(const QString &id) {
    const auto pieces = std::make_shared<Pieces>();
    pieces->id = id;
    pieces->offer = m_offers.value(id);
    pieces->url = pieces->offer.url;
    pieces->job = std::make_shared<Job>();
    pieces->file.setFileName(partOf(id));
    m_jobs.insert(id, pieces->job);
    if (!pieces->file.open(QIODevice::ReadWrite | QIODevice::Truncate)) {
        m_jobs.remove(id);
        return fail(id, tr("The Applications folder can't be written to."));
    }
    QThreadPool::globalInstance()->start([self = QPointer(this), pieces, old = fileOf(id)] {
        const bool copied = delta::copyKnown(*pieces->offer.plan, readAll(old), pieces->file);
        QMetaObject::invokeMethod(qApp, [self, pieces, copied] {
            if (!self || pieces->job->stopped)
                pieces->file.remove();
            else if (!copied)
                self->piecesFailed(pieces, false);
            else
                self->fetchNext(pieces);
        });
    });
}

void Updates::fetchNext(const std::shared_ptr<Pieces> &pieces) {
    const auto &missing = pieces->offer.plan->missing;
    if (pieces->next == missing.size() && pieces->running == 0)
        return checkPieces(pieces);
    // The first goes alone: it shows where the others can go directly.
    while (pieces->next < missing.size() && pieces->running < (pieces->received > 0 ? atOnce : 1)) {
        const delta::Range range = missing[pieces->next++];
        ++pieces->running;
        auto *reply = get(pieces->url, "bytes=" + QByteArray::number(range.start) + '-' + QByteArray::number(range.end - 1));
        pieces->job->replies << reply;
        const auto place = std::make_shared<qint64>(range.start);
        connect(reply, &QNetworkReply::metaDataChanged, this, [this, reply, pieces, range] {
            // Anything else would be the whole file, or another part of it.
            const int status = reply->attribute(QNetworkRequest::HttpStatusCodeAttribute).toInt();
            const QByteArray wanted = "bytes " + QByteArray::number(range.start) + '-' + QByteArray::number(range.end - 1)
                + '/' + QByteArray::number(pieces->offer.length);
            if (!pieces->job->stopped && status >= 200 && status < 300
                && (status != 206 || reply->rawHeader("Content-Range").trimmed() != wanted))
                piecesFailed(pieces, true);
        });
        const auto take = [this, reply, pieces, range, place] {
            if (pieces->job->stopped)
                return;
            const QByteArray data = reply->readAll();
            if (*place + data.size() > range.end || !pieces->file.seek(*place) || pieces->file.write(data) != data.size())
                return piecesFailed(pieces, false);
            *place += data.size();
            pieces->received += data.size();
            const double part = qRound(100.0 * pieces->received / pieces->offer.plan->toFetch) / 100.0;
            if (part != m_progress.value(pieces->id).toDouble()) {
                m_progress.insert(pieces->id, part);
                emit changed();
            }
        };
        connect(reply, &QNetworkReply::readyRead, this, take);
        connect(reply, &QNetworkReply::finished, this, [this, reply, pieces, range, place, take] {
            if (pieces->job->stopped)
                return;
            if (reply->error() == QNetworkReply::NoError)
                take();
            if (pieces->job->stopped)
                return;
            if (reply->error() != QNetworkReply::NoError || *place != range.end)
                return piecesFailed(pieces, false);
            if (allowed(reply->url()))
                pieces->url = reply->url();
            pieces->job->replies.removeAll(reply);
            --pieces->running;
            fetchNext(pieces);
        });
    }
}

void Updates::checkPieces(const std::shared_ptr<Pieces> &pieces) {
    const bool written = pieces->file.flush();
    pieces->file.close();
    QThreadPool::globalInstance()->start([self = QPointer(this), pieces, written] {
        const bool good = written && sha1Of(pieces->file.fileName()) == pieces->offer.sha1;
        QMetaObject::invokeMethod(qApp, [self, pieces, good] {
            if (!self || pieces->job->stopped) {
                pieces->file.remove();
            } else if (!good) {
                self->piecesFailed(pieces, true);
            } else {
                self->m_jobs.remove(pieces->id);
                self->put(pieces->id, pieces->file.fileName(), pieces->offer);
            }
        });
    });
}

// When pieces are of no use the whole app is still to be had, but that can be
// much more to download than was agreed to, so it takes another click.
void Updates::piecesFailed(const std::shared_ptr<Pieces> &pieces, bool useless) {
    m_jobs.remove(pieces->id);
    pieces->job->stop();
    pieces->file.remove();
    if (useless && m_offers.contains(pieces->id))
        m_offers[pieces->id].plan.reset();
    fail(pieces->id, useless ? tr("The smaller download did not work. Update again to download the whole app.")
                             : tr("The download did not finish, so the app was left as it was."));
}

void Updates::fetchAll(const QString &id) {
    const Offer offer = m_offers.value(id);
    auto file = std::make_shared<QFile>(partOf(id));
    if (!file->open(QIODevice::WriteOnly | QIODevice::Truncate))
        return fail(id, tr("The Applications folder can't be written to."));
    auto hash = std::make_shared<QCryptographicHash>(offer.sha256.isEmpty() ? QCryptographicHash::Sha1 : QCryptographicHash::Sha256);
    const auto job = std::make_shared<Job>();
    m_jobs.insert(id, job);
    auto *reply = get(offer.url);
    job->replies << reply;
    const auto take = [this, reply, file, hash, id, offer] {
        const QByteArray data = reply->readAll();
        if (data.isEmpty())
            return;
        hash->addData(data);
        if (file->write(data) != data.size() || file->pos() > offer.length)
            return reply->abort();
        // Whole percents only, or the window redraws for every packet.
        const double part = qRound(100.0 * file->pos() / offer.length) / 100.0;
        if (part != m_progress.value(id).toDouble()) {
            m_progress.insert(id, part);
            emit changed();
        }
    };
    connect(reply, &QNetworkReply::readyRead, this, take);
    connect(reply, &QNetworkReply::finished, this, [this, reply, file, hash, id, offer, take, job] {
        if (job->stopped)
            return;
        if (reply->error() == QNetworkReply::NoError)
            take();
        m_jobs.remove(id);
        const bool written = file->flush();
        const bool whole = written && reply->error() == QNetworkReply::NoError && file->pos() == offer.length;
        file->close();
        if (!whole || hash->result().toHex() != (offer.sha256.isEmpty() ? offer.sha1 : offer.sha256)) {
            file->remove();
            return fail(id, whole ? tr("The download was damaged, so the app was left as it was.")
                                  : tr("The download did not finish, so the app was left as it was."));
        }
        put(id, file->fileName(), offer);
    });
}

void Updates::put(const QString &id, const QString &file, const Offer &offer) {
    QString name, source, program;
    for (const Library::Entry &entry : m_library.entries())
        if (entry.id == id) {
            name = entry.name;
            source = entry.source;
            program = entry.folder.isEmpty() ? QString() : entry.file.mid(entry.folder.size() + 1);
        }
    if (name.isEmpty()) {
        QFile::remove(file);
        return fail(id, tr("This app is no longer there."));
    }
    auto locker = std::make_shared<QEventLoopLocker>();
    QThreadPool::globalInstance()->start([self = QPointer(this), library = m_library, tool = m_unsquashfs, id, file, name, source, program,
                                          offer, locker] {
        AppImage app = AppImage::read(file, tool, program);
        QString problem;
        if (app.problem != AppImage::None) {
            problem = tr("The download is no app for this computer, so the app was left as it was.");
        } else {
            // It takes the old one's place whatever it calls itself now.
            app.name = name;
            app.origin = AppImage::originOf(offer.url.toString());
            app.source = source;
            app.sum = offer.sha256;
            if (app.version.isEmpty())
                app.version = offer.version;
            QLibrary fuse("fuse", 2);
            problem = library.install(app, fuse.load());
        }
        QFile::remove(file);
        QMetaObject::invokeMethod(qApp, [self, id, problem, locker] {
            if (!self)
                return;
            if (!problem.isEmpty())
                return self->fail(id, problem);
            self->m_offers.remove(id);
            self->m_progress.remove(id);
            emit self->changed();
            emit self->installed();
        });
    });
}

void Updates::cancel(const QString &id) {
    const auto job = m_jobs.take(id);
    if (!job)
        return; // not started, or already being put in place
    job->stop();
    QFile::remove(partOf(id));
    m_progress.remove(id);
    emit changed();
}

void Updates::forget(const QString &id) {
    cancel(id);
    m_offers.remove(id);
    m_problems.remove(id);
    m_settings.remove("checked/" + id);
    emit changed();
}
