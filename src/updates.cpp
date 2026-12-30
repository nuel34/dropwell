#include "updates.h"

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
#include <QThreadPool>
#include <QVersionNumber>

#include <memory>

namespace {

constexpr qint64 largestAnswer = 8 * 1024 * 1024;
constexpr qint64 largestHeader = 16 * 1024;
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

} // namespace

Updates::Updates(const Library &library, const QString &settings, const QString &unsquashfs, const QString &github,
                 bool plainAllowed, QObject *parent)
    : QObject(parent), m_library(library), m_unsquashfs(unsquashfs), m_github(github), m_plainAllowed(plainAllowed)
    , m_settings(settings.isEmpty()
                     ? QStandardPaths::writableLocation(QStandardPaths::GenericConfigLocation) + "/dropwell/dropwell.conf"
                     : settings, QSettings::IniFormat)
    , m_network(new QNetworkAccessManager(this)) {}

Updates::~Updates() {
    const QStringList ids = m_downloads.keys();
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
        emit changed();
    }
}

QVariantMap Updates::found() const {
    QVariantMap found;
    for (auto it = m_offers.begin(); it != m_offers.end(); ++it)
        found.insert(it.key(), QVariantMap{{"version", it->version},
                                           {"size", QLocale().formattedDataSize(it->length, 0, QLocale::DataSizeSIFormat)}});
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
    const QDateTime time = QDateTime::currentDateTimeUtc();
    for (const Library::Entry &entry : m_library.entries()) {
        if (m_downloads.contains(entry.id) || m_progress.contains(entry.id))
            continue;
        const QString group = "checked/" + entry.id + '/';
        const QDateTime last = m_settings.value(group + "time").toDateTime();
        if (!now && last.isValid() && last <= time && last.secsTo(time) < 24 * 60 * 60) {
            // What was found then is still good to show.
            const Offer offer{m_settings.value(group + "url").toUrl(), m_settings.value(group + "length").toLongLong(),
                              m_settings.value(group + "sha1").toByteArray(), m_settings.value(group + "version").toString()};
            if (allowed(offer.url))
                compare(entry, offer);
            continue;
        }
        if (const QString address = AppImage::updateAddress(entry.file); !address.isEmpty())
            ask(entry, address);
    }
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
        QHash<QByteArray, QByteArray> fields;
        for (const QByteArray &line : text->left(end).split('\n'))
            if (const qsizetype at = line.indexOf(':'); at > 0)
                fields.insert(line.left(at).toLower(), line.mid(at + 1).trimmed());
        const Offer offer{url.resolved(QUrl(QString::fromUtf8(fields.value("url")))), fields.value("length").toLongLong(),
                          fields.value("sha-1").toLower(), version.left(40)};
        static const QRegularExpression hash("^[0-9a-f]{40}$");
        if (fields.contains("zsync") && fields.contains("url") && allowed(offer.url) && offer.length > 0
            && offer.length < largestApp && hash.match(QString::fromLatin1(offer.sha1)).hasMatch()) {
            const QString group = "checked/" + entry.id + '/';
            m_settings.setValue(group + "time", QDateTime::currentDateTimeUtc());
            m_settings.setValue(group + "url", offer.url);
            m_settings.setValue(group + "length", offer.length);
            m_settings.setValue(group + "sha1", offer.sha1);
            m_settings.setValue(group + "version", offer.version);
            compare(entry, offer);
        }
        reply->abort();
    };
    connect(reply, &QNetworkReply::readyRead, this, read);
    connect(reply, &QNetworkReply::finished, this, read);
}

// It is an update when it is another file than the one that is here, unless
// the versions say that it is an older one.
void Updates::compare(const Library::Entry &entry, const Offer &offer) {
    if (isOlderOrSame(offer.version, entry.version))
        return;
    QThreadPool::globalInstance()->start([self = QPointer(this), entry, offer] {
        const QByteArray here = sha1Of(entry.file);
        QMetaObject::invokeMethod(qApp, [self, entry, offer, here] {
            if (!self || here.isEmpty() || !self->enabled() || self->m_progress.contains(entry.id))
                return;
            if (here == offer.sha1)
                self->m_offers.remove(entry.id);
            else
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

void Updates::update(const QString &id) {
    if (!m_offers.contains(id) || m_progress.contains(id))
        return;
    const Offer offer = m_offers.value(id);
    m_problems.remove(id);
    m_progress.insert(id, 0.0);
    emit changed();

    auto file = std::make_shared<QFile>(partOf(id));
    if (!file->open(QIODevice::WriteOnly | QIODevice::Truncate))
        return fail(id, tr("The Applications folder can't be written to."));
    auto hash = std::make_shared<QCryptographicHash>(QCryptographicHash::Sha1);
    auto *reply = get(offer.url);
    m_downloads.insert(id, reply);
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
    connect(reply, &QNetworkReply::finished, this, [this, reply, file, hash, id, offer, take] {
        if (m_downloads.value(id) != reply)
            return; // canceled
        if (reply->error() == QNetworkReply::NoError)
            take();
        m_downloads.remove(id);
        const bool written = file->flush();
        const bool whole = written && reply->error() == QNetworkReply::NoError && file->pos() == offer.length;
        file->close();
        if (!whole || hash->result().toHex() != offer.sha1) {
            file->remove();
            return fail(id, whole ? tr("The download was damaged, so the app was left as it was.")
                                  : tr("The download did not finish, so the app was left as it was."));
        }
        put(id, file->fileName(), offer);
    });
}

void Updates::put(const QString &id, const QString &file, const Offer &offer) {
    QString name;
    for (const Library::Entry &entry : m_library.entries())
        if (entry.id == id)
            name = entry.name;
    if (name.isEmpty()) {
        QFile::remove(file);
        return fail(id, tr("This app is no longer there."));
    }
    auto locker = std::make_shared<QEventLoopLocker>();
    QThreadPool::globalInstance()->start([self = QPointer(this), library = m_library, tool = m_unsquashfs, id, file, name,
                                          offer, locker] {
        AppImage app = AppImage::read(file, tool);
        QString problem;
        if (app.problem != AppImage::None) {
            problem = tr("The download is no app for this computer, so the app was left as it was.");
        } else {
            // It takes the old one's place whatever it calls itself now.
            app.name = name;
            app.origin = offer.url.host();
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
    const QPointer<QNetworkReply> reply = m_downloads.take(id);
    if (!reply)
        return; // not started, or already being put in place
    reply->abort();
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
