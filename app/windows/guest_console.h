#pragma once
#include <QString>
#include <atomic>
#include <memory>
#include <thread>

namespace barista::windows
{
class GuestConsole final
{
public:
    ~GuestConsole();
    // Returns "null" unless capture is enabled and its private sink is ready.
    QString start(const QString& profile);
    void stop();
    static constexpr qint64 FileLimit = 64 * 1024;

private:
    std::shared_ptr<std::atomic_bool> m_stop;
    std::thread m_reader;
};
}
