#pragma once
#include <QJsonObject>
#include <QProcess>
#include <atomic>

namespace barista::windows
{
enum class GuestReply { Ok, Rejected, Timeout, Disconnected, Invalid, Cancelled };

// A blank expected ID is the guest startup hello. Later replies must match
// the request, even when an earlier request timed out on the same channel.
GuestReply ReceiveGuestReply(QProcess& process, const QString& expectedId, int timeoutMs,
                             const std::atomic_bool& stopping, QJsonObject& reply, QString& error);
}
