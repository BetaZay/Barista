#include "amiibo_catalog.h"

#include <QBuffer>
#include <QCoreApplication>
#include <QImage>
#include <QJsonDocument>
#include <QJsonObject>
#include <QNetworkAccessManager>
#include <QNetworkReply>
#include <QPointer>
#include <QUrlQuery>
#include <iostream>
#include <stdexcept>

namespace {
void Check(bool condition, const char* message)
{
    if (!condition) throw std::runtime_error(message);
}

class Reply : public QNetworkReply
{
public:
    Reply(const QNetworkRequest& request, QObject* parent) : QNetworkReply(parent)
    {
        setRequest(request);
        setUrl(request.url());
        open(QIODevice::ReadOnly);
    }

    void Complete(const QByteArray& data, const QByteArray& mime)
    {
        if (isFinished()) return;
        m_body.setData(data);
        m_body.open(QIODevice::ReadOnly);
        setHeader(QNetworkRequest::ContentTypeHeader, mime);
        setHeader(QNetworkRequest::ContentLengthHeader, data.size());
        setAttribute(QNetworkRequest::HttpStatusCodeAttribute, 200);
        setFinished(true);
        emit readyRead();
        emit finished();
    }

    void abort() override
    {
        if (isFinished()) return;
        setError(OperationCanceledError, "Cancelled");
        setFinished(true);
        emit finished();
    }

    qint64 bytesAvailable() const override { return m_body.bytesAvailable() + QNetworkReply::bytesAvailable(); }

protected:
    qint64 readData(char* data, qint64 size) override { return m_body.read(data, size); }

private:
    QBuffer m_body;
};

class Network : public QNetworkAccessManager
{
public:
    QList<QPointer<Reply>> requests;

protected:
    QNetworkReply* createRequest(Operation operation, const QNetworkRequest& request, QIODevice* body) override
    {
        Check(operation == GetOperation && !body, "Catalog expects read-only GET requests");
        auto* reply = new Reply(request, this);
        requests.append(reply);
        return reply;
    }
};
}

int main(int argc, char** argv)
{
    QCoreApplication app(argc, argv);
    try {
        const QString bowser = "0005000003730102";
        const QUrl artwork("https://raw.githubusercontent.com/8bitDream/AmiiboAPI/master/images/icon_00050000-03730102.png");
        const QJsonObject entry{{"head", bowser.left(8)}, {"tail", bowser.mid(8)}, {"name", "Bowser - Wedding"},
                                {"image", artwork.toString()}};
        const auto json = QJsonDocument(QJsonObject{{"amiibo", entry}}).toJson();
        Network network;
        AmiiboCatalog catalog(network);
        QStringList names, images, failures;
        QObject::connect(&catalog, &AmiiboCatalog::NameReady, [&](const QString& id, const QString& name) {
            names << id + " " + name;
        });
        QObject::connect(&catalog, &AmiiboCatalog::ImageReady, [&](const QString& id, const QImage& image) {
            Check(!image.isNull(), "Expected decoded figure artwork");
            images << id;
        });
        QObject::connect(&catalog, &AmiiboCatalog::LookupFailed, [&](const QString& id) { failures << id; });

        catalog.Lookup(bowser);
        catalog.Lookup(bowser);
        Check(network.requests.size() == 1, "Status polling must share the pending model lookup");
        const QUrl url = network.requests.first()->url();
        Check(url.scheme() == "https" && url.host() == "amiiboapi.org" &&
              QUrlQuery(url).queryItems() == QList<QPair<QString, QString>>{{"id", bowser}},
              "Lookup should send only the public model ID");
        network.requests.first()->Complete(json, "application/json");
        Check(names == QStringList{bowser + " Bowser (Wedding Outfit)"}, "Live API shape resolves Wedding Bowser");
        Check(network.requests.size() == 2 && network.requests.last()->url() == artwork, "Fetch the matched artwork");
        QByteArray png;
        QBuffer buffer(&png);
        buffer.open(QIODevice::WriteOnly);
        QImage sample(8, 8, QImage::Format_RGB32);
        sample.fill(Qt::blue);
        Check(sample.save(&buffer, "PNG"), "Encode image fixture");
        network.requests.last()->Complete(png, "image/png");
        Check(images == QStringList{bowser}, "The artwork belongs to the requested model");
        catalog.Lookup(bowser);
        Check(network.requests.size() == 2, "Repeated status must not download the same artwork again");

        const QString other = "0000000000000002";
        const QString next = "0100000000040002";
        catalog.Lookup(other);
        auto pending = network.requests.last();
        catalog.Lookup(next);
        const auto current = network.requests.last();
        if (pending) pending->Complete(json, "application/json");
        Check(names.size() == 1 && failures.isEmpty(), "A replaced lookup cannot update or fail the current scan");
        current->Complete(json, "application/json");
        Check(failures == QStringList{next} && names.size() == 1 && network.requests.size() == 4,
              "An unrelated API result must leave this scan unidentified");
        catalog.Lookup(bowser);
        Check(network.requests.size() == 4 && names.size() == 2 && images.size() == 2,
              "Scanning the figure again restores its cached name and image");
        catalog.Lookup(other);
        auto otherEntry = entry;
        otherEntry["head"] = other.left(8);
        otherEntry["tail"] = other.mid(8);
        otherEntry["name"] = "Mario";
        network.requests.last()->Complete(QJsonDocument(QJsonObject{{"amiibo", otherEntry}}).toJson(), "application/json");
        network.requests.last()->Complete("invalid image data", "image/png");
        Check(names.last() == other + " Mario" && images.size() == 2 && failures.size() == 1,
              "An image decode failure keeps the identified name");
    } catch (const std::exception& error) {
        std::cerr << error.what() << '\n';
        return 1;
    }
}
