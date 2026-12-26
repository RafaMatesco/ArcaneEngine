#pragma once

#include <cstddef>
#include <cstdint>
#include <memory>
#include <string>
#include <vector>

namespace engine {

// Transporte UDP não-bloqueante genérico (100% agnóstico a gameplay).
// Suporta modo Host (servidor autoritativo) e Client sobre IPv4 (Winsock2/POSIX).
class UdpTransport {
public:
  static constexpr size_t kMaxPacketBytes = 1200;

  UdpTransport();
  ~UdpTransport();

  UdpTransport(const UdpTransport &) = delete;
  UdpTransport &operator=(const UdpTransport &) = delete;

  bool StartHost(uint16_t port);
  bool ConnectClient(const std::string &hostIp, uint16_t port);
  void Stop();

  bool IsRunning() const;
  bool IsHost() const;
  uint16_t LocalPort() const;
  size_t PeerCount() const;

  // Envia pacote para um peer específico (Host) ou para o servidor (Client).
  bool SendToPeer(uint32_t peerId, const void *data, size_t size);
  // Envia para todos os peers conectados (Host) ou para o servidor (Client).
  void Broadcast(const void *data, size_t size, uint32_t excludePeerId = 0);

  // Lê o próximo pacote disponível na fila do socket (não-bloqueante).
  // Retorna número de bytes lidos (0 se não houver pacote pendente).
  size_t PollPacket(uint32_t &outPeerId, void *outBuffer, size_t maxBytes);

private:
  struct Impl;
  std::unique_ptr<Impl> impl_;
};

} // namespace engine
