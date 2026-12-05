#pragma once

#include <QJsonObject>
#include <vector>

namespace barista::windows
{
class AppHookClients
{
public:
    void remember(quint32 pipeClientPid);
    void identify(quint16 mediaPort, QJsonObject& status) const;
private:
    struct Client
    {
        quint32 pid;
        QString name;
        quint64 generation;
    };
    std::vector<Client> m_clients;
};
}
