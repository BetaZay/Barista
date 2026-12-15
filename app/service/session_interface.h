#pragma once

#include <QString>
#include <cstdint>

struct nl_sock;

namespace barista {

// Owns only the extra wireless interface created for this session.
class SessionInterface final {
public:
    SessionInterface() = default;
    ~SessionInterface();
    SessionInterface(const SessionInterface&) = delete;
    SessionInterface& operator=(const SessionInterface&) = delete;

    bool Create(const QString& base, const QString& name);
    bool Remove();

private:
    nl_sock* m_socket = nullptr;
    int m_family = 0;
    uint64_t m_wdev = 0;
};

}
