#pragma once

#include <Network/WireProtocol.hpp>

#include <atomic>
#include <string_view>

namespace net::udp
{

struct Address
{
	uint32_t ipv4{};
	uint16_t port{};
	bool operator==(const Address &) const = default;
};

Address parseAddress(std::string_view ipv4, uint16_t port);
uint64_t randomId();
wire::PlayerKey randomPlayerKey();

struct Received
{
	Address from;
	std::array<uint8_t, wire::kDatagramBytes + 1> bytes;
	// Oversize (including OS truncation) is represented by bytes.size().
	size_t size{};
};

// Single IO owner. Socket calls never block or retain application buffers.
class Socket
{
public:
	explicit Socket(Address bindAddress);
	~Socket();
	Socket(const Socket &) = delete;
	Socket &operator=(const Socket &) = delete;
	void swap(Socket &other) noexcept;

	Address address() const { return m_address; }
	bool receive(Received &out);
	bool send(Address to, std::span<const uint8_t> bytes);

private:
	friend class Waker;
	uintptr_t m_handle{};
	Address m_address;
};

// Blocks one IO thread until its socket is readable, another thread calls
// notify(), or the timeout elapses. Built on a loopback datagram socket
// connected to itself, which every platform can poll together with a socket.
//
// Callers of notify() must publish their work first, and the IO thread must
// look for work after every wait(). Notifications coalesce: one that arrives
// while wait() is draining sends no datagram and relies on the pump that
// follows. Work published after its notify() can miss that pump, and then sits
// until the next wakeup or the timeout.
class Waker
{
public:
	Waker();
	void notify() noexcept;
	// Null ignores the socket and waits for notify() or the timeout only.
	void wait(const Socket *socket, std::chrono::milliseconds timeout);

private:
	Socket m_socket;
	std::atomic<bool> m_signaled{};
};

} // namespace net::udp
