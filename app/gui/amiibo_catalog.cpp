#include "amiibo_catalog.h"

#include <QBuffer>
#include <QImageReader>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QNetworkAccessManager>
#include <QNetworkReply>
#include <QRegularExpression>
#include <QTimer>
#include <QUrlQuery>
#include <utility>

namespace {
constexpr qint64 MetadataLimit = 64 * 1024;
constexpr qint64 ImageLimit = 4 * 1024 * 1024;

QJsonObject FindModel(const QByteArray& data, const QString& modelId)
{
    const auto payload = QJsonDocument::fromJson(data).object().value("amiibo");
    const auto records = payload.isObject() ? QJsonArray{payload} : payload.toArray();
    for (const auto& item : records)
    {
        const auto record = item.toObject();
        if (record.value("head").toString().compare(modelId.left(8), Qt::CaseInsensitive) == 0 &&
            record.value("tail").toString().compare(modelId.mid(8), Qt::CaseInsensitive) == 0)
            return record;
    }
    return {};
}

QString DisplayName(QString name)
{
    // The catalog abbreviates Nintendo's Wedding Outfit edition to "Wedding".
    const QString suffix = " - Wedding";
    if (name.endsWith(suffix))
        name = name.chopped(suffix.size()) + " (Wedding Outfit)";
    return name;
}

QImage ReadArtwork(const QByteArray& data)
{
    QBuffer buffer;
    buffer.setData(data);
    buffer.open(QIODevice::ReadOnly);
    QImageReader reader(&buffer, "png");
    const auto size = reader.size();
    if (size.isEmpty() || size.width() > 4096 || size.height() > 4096)
        return {};
    if (size.width() > 320 || size.height() > 320)
        reader.setScaledSize(size.scaled(320, 320, Qt::KeepAspectRatio));
    return reader.read();
}
}

AmiiboCatalog::AmiiboCatalog(QObject* parent)
    : QObject(parent), m_network(*new QNetworkAccessManager(this))
{
}

AmiiboCatalog::AmiiboCatalog(QNetworkAccessManager& network, QObject* parent)
    : QObject(parent), m_network(network)
{
}

AmiiboCatalog::~AmiiboCatalog()
{
    CancelRequest();
}

void AmiiboCatalog::CancelRequest()
{
    if (m_reply)
    {
        auto previous = m_reply;
        m_reply.clear();
        previous->abort();
    }
}

void AmiiboCatalog::Get(const QUrl& url, qint64 byteLimit, std::function<void(const QByteArray&)> finished)
{
    QNetworkRequest request(url);
    request.setAttribute(QNetworkRequest::RedirectPolicyAttribute, QNetworkRequest::ManualRedirectPolicy);
    auto* reply = m_network.get(request);
    m_reply = reply;
    reply->setReadBufferSize(byteLimit + 1);
    connect(reply, &QIODevice::readyRead, reply, [reply, byteLimit] {
        if (reply->bytesAvailable() > byteLimit)
            reply->abort();
    });
    QTimer::singleShot(12000, reply, [reply] {
        if (reply->isRunning())
            reply->abort();
    });
    connect(reply, &QNetworkReply::finished, reply, &QObject::deleteLater);
    connect(reply, &QNetworkReply::finished, this, [this, reply, byteLimit, finished = std::move(finished)] {
        if (reply != m_reply)
            return;
        m_reply.clear();
        const bool ok = reply->error() == QNetworkReply::NoError &&
                        reply->attribute(QNetworkRequest::HttpStatusCodeAttribute).toInt() == 200 &&
                        reply->bytesAvailable() <= byteLimit;
        finished(ok ? reply->readAll() : QByteArray{});
    });
}

void AmiiboCatalog::Lookup(const QString& modelId)
{
    const auto id = modelId.toLower();
    if (m_modelId == id)
        return;
    m_modelId = id;
    CancelRequest();
    if (id.isEmpty())
        return;

    static const QRegularExpression validId("\\A[0-9a-f]{16}\\z");
    if (!validId.match(id).hasMatch())
    {
        emit LookupFailed(id);
        return;
    }
    if (const auto* cached = m_cache.object(id))
    {
        const Entry entry = *cached;
        emit NameReady(id, entry.name);
        if (m_modelId == id)
            emit ImageReady(id, entry.image);
        return;
    }

    QUrl url("https://amiiboapi.org/api/amiibo/");
    QUrlQuery query;
    query.addQueryItem("id", id);
    url.setQuery(query);
    Get(url, MetadataLimit, [this, id](const QByteArray& data) {
        const auto model = FindModel(data, id);
        const auto name = DisplayName(model.value("name").toString().trimmed());
        if (name.isEmpty())
        {
            emit LookupFailed(id);
            return;
        }
        emit NameReady(id, name);
        const QUrl imageUrl(model.value("image").toString());
        if (m_modelId != id || imageUrl.scheme() != "https" || imageUrl.host() != "raw.githubusercontent.com" ||
            !imageUrl.userInfo().isEmpty() || imageUrl.port(443) != 443)
            return;

        Get(imageUrl, ImageLimit, [this, id, name](const QByteArray& bytes) {
            const auto image = ReadArtwork(bytes);
            if (!image.isNull())
            {
                m_cache.insert(id, new Entry{name, image});
                emit ImageReady(id, image);
            }
        });
    });
}
