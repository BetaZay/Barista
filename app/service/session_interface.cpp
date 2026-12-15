#include "session_interface.h"
#include "api/types.h"

#include <fcntl.h>
#include <linux/nl80211.h>
#include <net/if.h>
#include <netlink/genl/ctrl.h>
#include <netlink/genl/genl.h>
#include <sys/socket.h>

#include <memory>
#include <utility>

namespace barista {
namespace {

using Socket = std::unique_ptr<nl_sock, decltype(&nl_socket_free)>;
using Message = std::unique_ptr<nl_msg, decltype(&nlmsg_free)>;

Message Request(int family, nl80211_commands command)
{
    Message message(nlmsg_alloc(), nlmsg_free);
    if (message && !genlmsg_put(message.get(), NL_AUTO_PORT, NL_AUTO_SEQ, family, 0, 0, command, 0))
        message.reset();
    return message;
}

struct Interface {
    const char* name;
    uint32_t index = 0;
    uint32_t phy = 0;
    uint64_t wdev = 0;
};

int ReadInterface(nl_msg* message, void* data)
{
    auto& result = *static_cast<Interface*>(data);
    auto* header = nlmsg_hdr(message);
    nlattr* attrs[NL80211_ATTR_MAX + 1]{};
    if (nlmsg_get_src(message)->nl_pid != 0 ||
        genlmsg_parse(header, 0, attrs, NL80211_ATTR_MAX, nullptr) < 0 ||
        genlmsg_hdr(header)->cmd != NL80211_CMD_NEW_INTERFACE ||
        !attrs[NL80211_ATTR_IFNAME] || nla_strcmp(attrs[NL80211_ATTR_IFNAME], result.name) ||
        !attrs[NL80211_ATTR_IFINDEX] || !attrs[NL80211_ATTR_WIPHY] || !attrs[NL80211_ATTR_WDEV])
        return NL_STOP;

    result.index = nla_get_u32(attrs[NL80211_ATTR_IFINDEX]);
    result.phy = nla_get_u32(attrs[NL80211_ATTR_WIPHY]);
    result.wdev = nla_get_u64(attrs[NL80211_ATTR_WDEV]);
    return NL_STOP;
}

bool SendAndRead(nl_sock* socket, nl_msg* request, Interface& result)
{
    std::unique_ptr<nl_cb, decltype(&nl_cb_put)> callbacks(nl_cb_alloc(NL_CB_DEFAULT), nl_cb_put);
    return callbacks && nl_cb_set(callbacks.get(), NL_CB_VALID, NL_CB_CUSTOM, ReadInterface, &result) == 0 &&
        nl_send_auto(socket, request) >= 0 && nl_recvmsgs(socket, callbacks.get()) == 0 &&
        result.index && result.wdev && nl_wait_for_ack(socket) == 0;
}

}

SessionInterface::~SessionInterface()
{
    Remove();
}

bool SessionInterface::Create(const QString& base, const QString& name)
{
    const auto originalName = base.toStdString();
    const auto sessionName = name.toStdString();
    if (m_socket || base == name || !api::ValidInterfaceName(originalName) ||
        !api::ValidInterfaceName(sessionName) || if_nametoindex(sessionName.c_str()))
        return false;

    const auto baseIndex = if_nametoindex(originalName.c_str());
    Socket socket(nl_socket_alloc(), nl_socket_free);
    if (!baseIndex || !socket || genl_connect(socket.get()) < 0)
        return false;
    const int fd = nl_socket_get_fd(socket.get());
    const timeval timeout{1, 0};
    if (fcntl(fd, F_SETFD, FD_CLOEXEC) < 0 ||
        setsockopt(fd, SOL_SOCKET, SO_RCVTIMEO, &timeout, sizeof(timeout)) < 0 ||
        setsockopt(fd, SOL_SOCKET, SO_SNDTIMEO, &timeout, sizeof(timeout)) < 0)
        return false;

    const int family = genl_ctrl_resolve(socket.get(), "nl80211");
    if (family < 0)
        return false;
    Interface original{originalName.c_str()};
    auto query = Request(family, NL80211_CMD_GET_INTERFACE);
    if (!query || nla_put_u32(query.get(), NL80211_ATTR_IFINDEX, baseIndex) < 0 ||
        !SendAndRead(socket.get(), query.get(), original) || original.index != baseIndex)
        return false;

    // The kernel removes the new interface if the service exits or a reply is lost.
    Interface created{sessionName.c_str()};
    auto create = Request(family, NL80211_CMD_NEW_INTERFACE);
    if (!create || nla_put_u64(create.get(), NL80211_ATTR_WDEV, original.wdev) < 0 ||
        nla_put_string(create.get(), NL80211_ATTR_IFNAME, created.name) < 0 ||
        nla_put_u32(create.get(), NL80211_ATTR_IFTYPE, NL80211_IFTYPE_AP) < 0 ||
        nla_put_flag(create.get(), NL80211_ATTR_SOCKET_OWNER) < 0 ||
        !SendAndRead(socket.get(), create.get(), created) || created.phy != original.phy ||
        created.index == original.index || created.wdev == original.wdev ||
        if_nametoindex(created.name) != created.index || if_nametoindex(original.name) != original.index)
        return false;

    m_socket = socket.release();
    m_family = family;
    m_wdev = created.wdev;
    return true;
}

bool SessionInterface::Remove()
{
    Socket socket(std::exchange(m_socket, nullptr), nl_socket_free);
    if (!socket)
        return true;

    // The wireless device ID identifies this creation on this PHY. A replacement
    // may reuse its name or ifindex, so never include either as a delete selector.
    auto request = Request(m_family, NL80211_CMD_DEL_INTERFACE);
    if (!request || nla_put_u64(request.get(), NL80211_ATTR_WDEV, m_wdev) < 0)
        return false;
    const int result = nl_send_sync(socket.get(), request.release());
    return result == 0 || result == -NLE_NODEV;
}

}
