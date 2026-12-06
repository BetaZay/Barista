#pragma once

#include <QCache>
#include <QImage>
#include <QObject>
#include <QPointer>
#include <QString>
#include <functional>

class QNetworkAccessManager;
class QNetworkReply;
class QUrl;

class AmiiboCatalog : public QObject
{
    Q_OBJECT
public:
    explicit AmiiboCatalog(QObject* parent = nullptr);
    AmiiboCatalog(QNetworkAccessManager& network, QObject* parent = nullptr);
    ~AmiiboCatalog() override;

    void Lookup(const QString& modelId);

signals:
    void NameReady(const QString& modelId, const QString& name);
    void ImageReady(const QString& modelId, const QImage& image);
    void LookupFailed(const QString& modelId);

private:
    struct Entry
    {
        QString name;
        QImage image;
    };

    void Get(const QUrl& url, qint64 byteLimit, std::function<void(const QByteArray&)> finished);
    void CancelRequest();

    QNetworkAccessManager& m_network;
    QPointer<QNetworkReply> m_reply;
    QString m_modelId;
    QCache<QString, Entry> m_cache{24};
};
