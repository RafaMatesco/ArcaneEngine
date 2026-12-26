#include "net_transport.h"

#ifdef _WIN32
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <winsock2.h>
#include <ws2tcpip.h>
using SocketHandle = SOCKET;
constexpr SocketHandle kInvalidSocket = INVALID_SOCKET;
#else
#include <arpa/inet.h>
#include <fcntl.h>
#include <netinet/in.h>
#include <sys/socket.h>
#include <unistd.h>
using SocketHandle = int;
constexpr SocketHandle kInvalidSocket = -1;
#endif

#include <cstring>
#include <mutex>
#include <unordered_map>

namespace engine {

namespace {

#ifdef _WIN32
std::mutex g_wsaMutex;
int g_wsaRef = 0;

void AcquireWsa() {
  std::lock_guard<std::mutex> lock(g_wsaMutex);
  if (g_wsaRef == 0) {
    WSADATA wsa{};
    WSAStartup(MAKEWORD(2, 2), &wsa);
  }
  ++g_wsaRef;
}

void ReleaseWsa() {
  std::lock_guard<std::mutex> lock(g_wsaMutex);
  if (--g_wsaRef == 0) {
    WSACleanup();
  }
}
#endif

void CloseSock(SocketHandle s) {
  if (s == kInvalidSocket)
    return;
#ifdef _WIN32
  closesocket(s);
#else
  close(s);
#endif
}

void SetNonBlocking(SocketHandle s) {
#ifdef _WIN32
  u_long mode = 1;
  ioctlsocket(s, FIONBIO, &mode);
#else
  const int flags = fcntl(s, F_GETFL, 0);
  fcntl(s, F_SETFL, flags | O_NONBLOCK);
#endif
}

uint64_t AddrKey(const sockaddr_in &addr) {
  return (static_cast<uint64_t>(addr.sin_addr.s_addr) << 16) |
         static_cast<uint64_t>(addr.sin_port);
}

} // namespace

struct UdpTransport::Impl {
  SocketHandle sock = kInvalidSocket;
  bool running = false;
  bool isHost = false;
  uint16_t localPort = 0;
  sockaddr_in serverAddr{};
  uint32_t nextPeerId = 1;
  std::unordered_map<uint64_t, uint32_t> addrToPeer;
  std::unordered_map<uint32_t, sockaddr_in> peerToAddr;
};

UdpTransport::UdpTransport() : impl_(std::make_unique<Impl>()) {}

UdpTransport::~UdpTransport() { Stop(); }

bool UdpTransport::StartHost(uint16_t port) {
  Stop();
#ifdef _WIN32
  AcquireWsa();
#endif
  SocketHandle s = socket(AF_INET, SOCK_DGRAM, IPPROTO_UDP);
  if (s == kInvalidSocket) {
#ifdef _WIN32
    ReleaseWsa();
#endif
    return false;
  }

  sockaddr_in bindAddr{};
  bindAddr.sin_family = AF_INET;
  bindAddr.sin_addr.s_addr = INADDR_ANY;
  bindAddr.sin_port = htons(port);

  if (bind(s, reinterpret_cast<sockaddr *>(&bindAddr), sizeof(bindAddr)) != 0) {
    CloseSock(s);
#ifdef _WIN32
    ReleaseWsa();
#endif
    return false;
  }

  sockaddr_in actual{};
  socklen_t len = sizeof(actual);
  if (getsockname(s, reinterpret_cast<sockaddr *>(&actual), &len) == 0) {
    impl_->localPort = ntohs(actual.sin_port);
  } else {
    impl_->localPort = port;
  }

  SetNonBlocking(s);
  impl_->sock = s;
  impl_->running = true;
  impl_->isHost = true;
  return true;
}

bool UdpTransport::ConnectClient(const std::string &hostIp, uint16_t port) {
  Stop();
#ifdef _WIN32
  AcquireWsa();
#endif
  SocketHandle s = socket(AF_INET, SOCK_DGRAM, IPPROTO_UDP);
  if (s == kInvalidSocket) {
#ifdef _WIN32
    ReleaseWsa();
#endif
    return false;
  }

  sockaddr_in srv{};
  srv.sin_family = AF_INET;
  srv.sin_port = htons(port);
  if (inet_pton(AF_INET, hostIp.c_str(), &srv.sin_addr) != 1) {
    CloseSock(s);
#ifdef _WIN32
    ReleaseWsa();
#endif
    return false;
  }

  // Bind em porta efêmera local para receber respostas
  sockaddr_in local{};
  local.sin_family = AF_INET;
  local.sin_addr.s_addr = INADDR_ANY;
  local.sin_port = 0;
  bind(s, reinterpret_cast<sockaddr *>(&local), sizeof(local));

  sockaddr_in actual{};
  socklen_t len = sizeof(actual);
  if (getsockname(s, reinterpret_cast<sockaddr *>(&actual), &len) == 0) {
    impl_->localPort = ntohs(actual.sin_port);
  }

  SetNonBlocking(s);
  impl_->sock = s;
  impl_->serverAddr = srv;
  impl_->running = true;
  impl_->isHost = false;
  return true;
}

void UdpTransport::Stop() {
  if (!impl_ || !impl_->running)
    return;
  CloseSock(impl_->sock);
  impl_->sock = kInvalidSocket;
  impl_->running = false;
  impl_->isHost = false;
  impl_->localPort = 0;
  impl_->addrToPeer.clear();
  impl_->peerToAddr.clear();
  impl_->nextPeerId = 1;
#ifdef _WIN32
  ReleaseWsa();
#endif
}

bool UdpTransport::IsRunning() const { return impl_ && impl_->running; }
bool UdpTransport::IsHost() const { return impl_ && impl_->isHost; }
uint16_t UdpTransport::LocalPort() const {
  return impl_ ? impl_->localPort : 0;
}
size_t UdpTransport::PeerCount() const {
  return impl_ ? impl_->peerToAddr.size() : 0;
}

bool UdpTransport::SendToPeer(uint32_t peerId, const void *data, size_t size) {
  if (!impl_ || !impl_->running || !data || size == 0 ||
      size > kMaxPacketBytes) {
    return false;
  }
  const sockaddr_in *dst = nullptr;
  if (!impl_->isHost) {
    dst = &impl_->serverAddr;
  } else {
    auto it = impl_->peerToAddr.find(peerId);
    if (it == impl_->peerToAddr.end())
      return false;
    dst = &it->second;
  }
  const int sent =
      sendto(impl_->sock, static_cast<const char *>(data),
             static_cast<int>(size), 0,
             reinterpret_cast<const sockaddr *>(dst), sizeof(sockaddr_in));
  return sent == static_cast<int>(size);
}

void UdpTransport::Broadcast(const void *data, size_t size,
                             uint32_t excludePeerId) {
  if (!impl_ || !impl_->running || !data || size == 0)
    return;
  if (!impl_->isHost) {
    SendToPeer(0, data, size);
    return;
  }
  for (const auto &[pid, _] : impl_->peerToAddr) {
    if (pid == excludePeerId)
      continue;
    SendToPeer(pid, data, size);
  }
}

size_t UdpTransport::PollPacket(uint32_t &outPeerId, void *outBuffer,
                                size_t maxBytes) {
  if (!impl_ || !impl_->running || !outBuffer || maxBytes == 0)
    return 0;

  sockaddr_in from{};
  socklen_t fromLen = sizeof(from);
  const int recvd = recvfrom(impl_->sock, static_cast<char *>(outBuffer),
                             static_cast<int>(maxBytes), 0,
                             reinterpret_cast<sockaddr *>(&from), &fromLen);
  if (recvd <= 0)
    return 0;

  if (impl_->isHost) {
    const uint64_t k = AddrKey(from);
    auto it = impl_->addrToPeer.find(k);
    if (it == impl_->addrToPeer.end()) {
      const uint32_t pid = impl_->nextPeerId++;
      impl_->addrToPeer[k] = pid;
      impl_->peerToAddr[pid] = from;
      outPeerId = pid;
    } else {
      outPeerId = it->second;
    }
  } else {
    outPeerId = 0;
  }
  return static_cast<size_t>(recvd);
}

} // namespace engine
