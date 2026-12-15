#include "session_interface.h"

#include <fcntl.h>
#include <linux/nl80211.h>
#include <netlink/genl/genl.h>
#include <cerrno>
#include <cstdlib>
#include <cstring>
#include <stdexcept>

namespace {

constexpr uint64_t BaseDevice = 0x10000000aULL;
constexpr uint64_t SessionDevice = 0x10000000bULL;
bool created = false, wrongPhy = false, loseAck = false, ack = false;
int deletes = 0, deleteResult = 0, ownerFd = -1;
uint32_t sequence = 0;

void Check(bool condition, const char* message)
{
    if (!condition)
        throw std::runtime_error(message);
}

// Supply kernel-shaped replies to libnl's real sequence and message parser.
int Receive(nl_sock*, sockaddr_nl* source, unsigned char** out, ucred**)
{
    *source = {};
    auto* message = nlmsg_alloc();
    if (ack) {
        auto* header = nlmsg_put(message, 0, sequence, NLMSG_ERROR, sizeof(nlmsgerr), 0);
        std::memset(nlmsg_data(header), 0, sizeof(nlmsgerr));
    } else {
        genlmsg_put(message, 0, sequence, 42, 0, 0, NL80211_CMD_NEW_INTERFACE, 0);
        nla_put_u32(message, NL80211_ATTR_IFINDEX, created ? 15 : 13);
        nla_put_string(message, NL80211_ATTR_IFNAME, created ? "aptest" : "wlan0");
        nla_put_u32(message, NL80211_ATTR_WIPHY, created && wrongPhy ? 2 : 1);
        nla_put_u64(message, NL80211_ATTR_WDEV, created ? SessionDevice : BaseDevice);
    }
    const auto size = nlmsg_hdr(message)->nlmsg_len;
    *out = static_cast<unsigned char*>(std::malloc(size));
    std::memcpy(*out, nlmsg_hdr(message), size);
    nlmsg_free(message);
    return size;
}

void CheckClosed()
{
    Check(fcntl(ownerFd, F_GETFD) == -1 && errno == EBADF, "socket owner leaked");
    created = false;
}

}

// The linker redirects all interface lookups and netlink requests in this executable.
extern "C" int __wrap_genl_ctrl_resolve(nl_sock*, const char* family)
{
    Check(!std::strcmp(family, "nl80211"), "unexpected family");
    return 42;
}
extern "C" unsigned __wrap_if_nametoindex(const char* name)
{
    if (!std::strcmp(name, "wlan0")) return 13;
    if (!std::strcmp(name, "occupied")) return 14;
    return created && !std::strcmp(name, "aptest") ? 15 : 0;
}
extern "C" int __wrap_nl_send_auto(nl_sock* socket, nl_msg* message)
{
    nl_complete_msg(socket, message);
    auto* header = nlmsg_hdr(message);
    sequence = header->nlmsg_seq;
    Check(header->nlmsg_type == 42 && (header->nlmsg_flags & NLM_F_ACK), "missing ack request");
    nlattr* attrs[NL80211_ATTR_MAX + 1]{};
    Check(genlmsg_parse(header, 0, attrs, NL80211_ATTR_MAX, nullptr) == 0, "invalid request");
    if (genlmsg_hdr(header)->cmd == NL80211_CMD_GET_INTERFACE) {
        Check(nla_get_u32(attrs[NL80211_ATTR_IFINDEX]) == 13, "wrong base");
    } else {
        Check(genlmsg_hdr(header)->cmd == NL80211_CMD_NEW_INTERFACE, "unexpected command");
        Check(!nla_strcmp(attrs[NL80211_ATTR_IFNAME], "aptest"), "wrong name");
        Check(nla_get_u64(attrs[NL80211_ATTR_WDEV]) == BaseDevice, "wrong radio");
        Check(nla_get_u32(attrs[NL80211_ATTR_IFTYPE]) == NL80211_IFTYPE_AP, "wrong type");
        Check(attrs[NL80211_ATTR_SOCKET_OWNER], "missing socket ownership");
        ownerFd = nl_socket_get_fd(socket);
        Check(fcntl(ownerFd, F_GETFD) & FD_CLOEXEC, "inheritable owner");
        created = true;
    }
    return 1;
}
extern "C" int __real_nl_recvmsgs(nl_sock*, nl_cb*);
extern "C" int __wrap_nl_recvmsgs(nl_sock* socket, nl_cb* callbacks)
{
    ack = false;
    nl_cb_overwrite_recv(callbacks, Receive);
    return __real_nl_recvmsgs(socket, callbacks);
}
extern "C" int __wrap_nl_wait_for_ack(nl_sock* socket)
{
    if (created && loseAck) return -NLE_AGAIN;
    auto* callbacks = nl_cb_alloc(NL_CB_DEFAULT);
    nl_cb_overwrite_recv(callbacks, Receive);
    ack = true;
    const int result = __real_nl_recvmsgs(socket, callbacks);
    nl_cb_put(callbacks);
    return result;
}
extern "C" int __wrap_nl_send_sync(nl_sock*, nl_msg* message)
{
    auto* header = nlmsg_hdr(message);
    Check(genlmsg_hdr(header)->cmd == NL80211_CMD_DEL_INTERFACE, "unexpected delete");
    nlattr* attrs[NL80211_ATTR_MAX + 1]{};
    Check(genlmsg_parse(header, 0, attrs, NL80211_ATTR_MAX, nullptr) == 0, "invalid delete");
    Check(!attrs[NL80211_ATTR_IFNAME] && !attrs[NL80211_ATTR_IFINDEX], "unsafe delete selector");
    Check(nla_get_u64(attrs[NL80211_ATTR_WDEV]) == SessionDevice, "wrong delete target");
    nlmsg_free(message);
    created = false;
    ++deletes;
    return deleteResult;
}

int main()
{
    {
        barista::SessionInterface session;
        Check(session.Remove(), "empty cleanup");
        Check(!session.Create("../x", "aptest") && !session.Create("wlan0", "bad%d"), "invalid name");
        Check(!session.Create("wlan0", "occupied") && !session.Create("wlan0", "wlan0"), "name conflict");
        Check(session.Create("wlan0", "aptest"), "create");
        Check(!session.Create("wlan0", "aptest"), "double create");
        Check(session.Remove() && session.Remove() && deletes == 1, "idempotent cleanup");
        CheckClosed();

        wrongPhy = true;
        Check(!session.Create("wlan0", "aptest"), "wrong PHY accepted");
        CheckClosed();
        wrongPhy = false;
        loseAck = true;
        Check(!session.Create("wlan0", "aptest"), "lost ack accepted");
        CheckClosed();
        loseAck = false;

        deleteResult = -NLE_NODEV;
        Check(session.Create("wlan0", "aptest") && session.Remove(), "interface already gone");
        deleteResult = -NLE_PERM;
        Check(session.Create("wlan0", "aptest") && !session.Remove(), "delete error ignored");
        CheckClosed();
        deleteResult = 0;
        Check(session.Create("wlan0", "aptest"), "reuse after cleanup");
    }
    Check(deletes == 4, "destructor cleanup");
    CheckClosed();
}
