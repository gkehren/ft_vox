#include "Server.hpp"
#include "../Engine/Logger.hpp"
#include <iostream>
#include <stdexcept>

Server::Server(unsigned short port, uint32_t worldSeed)
	: running(false),
	  socket(ioContext),
	  tickTimer(ioContext),
	  worldSeed(worldSeed),
	  nextPlayerId(1)
{
	// Bind in the constructor body (review §4.11): a failure surfaces as a
	// clean exception instead of escaping an initializer list, and the
	// bound port is cached so port() never touches a closed socket.
	boost::system::error_code ec;
	socket.open(boost::asio::ip::udp::v4(), ec);
	if (!ec)
		socket.bind(boost::asio::ip::udp::endpoint(boost::asio::ip::udp::v4(), port), ec);
	if (ec)
		throw std::runtime_error("Server bind failed: " + ec.message());
	boundPort = socket.local_endpoint().port();
}

Server::~Server()
{
	stop();
}

void Server::start()
{
	if (running)
		return;
	if (serverThread.joinable())
		serverThread.join();
	ioContext.restart();
	{
		std::lock_guard<std::mutex> lock(playerMutex);
		playerEndpoints.clear();
		endpointPlayers.clear();
		lastActivity.clear();
	}
	if (!socket.is_open())
	{
		boost::system::error_code ec;
		socket.open(boost::asio::ip::udp::v4(), ec);
		if (!ec)
			socket.bind(boost::asio::ip::udp::endpoint(boost::asio::ip::udp::v4(), boundPort), ec);
		if (ec)
			throw std::runtime_error("Server restart bind failed: " + ec.message());
		boundPort = socket.local_endpoint().port();
	}
	running = true;
	serverThread = std::thread(&Server::run, this);
}

void Server::stop()
{
	if (!running.exchange(false))
		return;
	// Socket/timer lifetime belongs to the io thread (review M18): asio
	// objects are not thread-safe, so the teardown is posted instead of
	// closing the socket under in-flight async operations.
	boost::asio::post(ioContext, [this]
					  {
		boost::system::error_code ec;
		socket.close(ec);
		tickTimer.cancel();
		ioContext.stop(); });
	if (serverThread.joinable())
		serverThread.join();
}

bool Server::isRunning() const
{
	return running;
}

unsigned short Server::port() const
{
	return boundPort;
}

size_t Server::getClientCount() const
{
	std::lock_guard<std::mutex> lock(playerMutex);
	return playerEndpoints.size();
}

void Server::run()
{
	receive();
	tickTimer.expires_after(std::chrono::milliseconds(50));
	tick();
	ioContext.run();
}

void Server::receive()
{
	socket.async_receive_from(
		boost::asio::buffer(recvBuffer), senderEndpoint,
		[this](const boost::system::error_code &error, std::size_t bytesTransferred)
		{
			boost::asio::ip::udp::endpoint senderCopy = senderEndpoint;
			handleReceive(senderCopy, error, bytesTransferred);
			if (running)
				receive();
		});
}

void Server::handleReceive(const boost::asio::ip::udp::endpoint &sender, const boost::system::error_code &error, std::size_t bytesTransferred)
{
	if (!error && bytesTransferred > 0)
	{
		// thread_local: the buffer keeps its capacity across packets instead
		// of allocating once per receive.
		thread_local std::vector<uint8_t> data;
		data.assign(recvBuffer.begin(), recvBuffer.begin() + bytesTransferred);
		handleMessage(sender, data);
	}
}

// Parameter named 'sender' — the class member senderEndpoint is the async
// receive scratch; shadowing it here invited reading the wrong endpoint
// (review M21 C4458).
void Server::handleMessage(const boost::asio::ip::udp::endpoint &sender, const std::vector<uint8_t> &data)
{
	Message message;
	if (!parseMessage(data, message))
		return; // truncated or foreign protocol version

	if (message.type == MessageType::REQUEST_SEED)
	{
		uint32_t playerId = 0;
		{
			std::lock_guard<std::mutex> lock(playerMutex);
			// Endpoint dedup + cap (review M19): a re-handshake reuses the
			// endpoint's id (no ghost player broadcast forever), and forged
			// endpoints cannot grow the table past kMaxPlayers. Enforce the cap
			// BEFORE sending SEND_SEED so refused clients never cancel timeout.
			const auto known = endpointPlayers.find(sender);
			if (known != endpointPlayers.end())
			{
				playerId = known->second;
			}
			else if (playerEndpoints.size() < kMaxPlayers)
			{
				playerId = nextPlayerId++;
				playerEndpoints[playerId] = sender;
				endpointPlayers[sender] = playerId;
			}
			else
			{
				Logger::getInstance().logServer("REQUEST_SEED refused: player cap reached", true);
				return;
			}
			lastActivity[playerId] = std::chrono::steady_clock::now();
		}

		// Send the world seed to the admitted client
		ByteBuffer seedBuf;
		seedBuf.reserve(sizeof(uint32_t));
		seedBuf.writeUInt32(worldSeed);

		Message seedMessage;
		seedMessage.type = MessageType::SEND_SEED;
		seedMessage.sequenceNumber = message.sequenceNumber;
		seedMessage.payload = std::move(seedBuf.getBytes());

		sendMessage(sender, seedMessage);

		ByteBuffer authBuf;
		authBuf.reserve(sizeof(uint32_t));
		authBuf.writeUInt32(playerId);

		Message authMessage;
		authMessage.type = MessageType::AUTHENTICATION;
		authMessage.sequenceNumber = message.sequenceNumber;
		authMessage.payload = std::move(authBuf.getBytes());

		sendMessage(sender, authMessage);
	}
	else if (message.type == MessageType::PLAYER_POSITION)
	{
		ByteBuffer buf(message.payload);
		if (!buf.hasMore(sizeof(uint32_t) + 3 * sizeof(float)))
			return;

		PlayerPosition position;
		position.playerId = buf.readUInt32();
		position.x = buf.readFloat();
		position.y = buf.readFloat();
		position.z = buf.readFloat();

		{
			std::lock_guard<std::mutex> lock(playerMutex);
			auto it = playerEndpoints.find(position.playerId);
			if (it == playerEndpoints.end() || it->second != sender)
			{
				std::cerr << "Suspicious/unauthorized PLAYER_POSITION packet from " << sender 
						  << " claiming to be player " << position.playerId << "\n";
				return;
			}
			playerPositions[position.playerId] = position;
			lastActivity[position.playerId] = std::chrono::steady_clock::now();
		}
	}
	else if (message.type == MessageType::ACK)
	{
		ByteBuffer buf(message.payload);
		if (!buf.hasMore(sizeof(uint32_t)))
			return;

		uint32_t playerId = buf.readUInt32();

		{
			std::lock_guard<std::mutex> lock(playerMutex);
			auto it = playerEndpoints.find(playerId);
			if (it == playerEndpoints.end() || it->second != sender)
			{
				Logger::getInstance().logServer("Suspicious/unauthorized ACK packet claiming to be player " + std::to_string(playerId), true);
				return;
			}
			lastActivity[playerId] = std::chrono::steady_clock::now();
		}

		Logger::getInstance().logServer("Player " + std::to_string(playerId) + " authenticated successfully.");
	}
	else if (message.type == MessageType::DISCONNECT)
	{
		ByteBuffer buf(message.payload);
		if (!buf.hasMore(sizeof(uint32_t)))
			return;

		uint32_t playerId = buf.readUInt32();

		{
			std::lock_guard<std::mutex> lock(playerMutex);
			auto it = playerEndpoints.find(playerId);
			if (it == playerEndpoints.end() || it->second != sender)
			{
				Logger::getInstance().logServer("Suspicious/unauthorized DISCONNECT packet claiming to be player " + std::to_string(playerId), true);
				return;
			}
			
			Logger::getInstance().logServer("Player " + std::to_string(playerId) + " disconnected.");
			playerEndpoints.erase(playerId);
			playerPositions.erase(playerId);
			playerSequenceNumbers.erase(playerId);
			lastActivity.erase(playerId);
			for (auto ep = endpointPlayers.begin(); ep != endpointPlayers.end(); ++ep)
			{
				if (ep->second == playerId)
				{
					endpointPlayers.erase(ep);
					break;
				}
			}
		}
	}
	else if (message.type == MessageType::VOXEL_EDIT)
	{
		ByteBuffer buf(message.payload);
		if (!buf.hasMore(sizeof(uint32_t) * 4 + sizeof(uint8_t)))
			return;

		uint32_t playerId = buf.readUInt32();
		
		{
			std::lock_guard<std::mutex> lock(playerMutex);
			auto it = playerEndpoints.find(playerId);
			if (it == playerEndpoints.end() || it->second != sender)
			{
				Logger::getInstance().logServer("Suspicious/unauthorized VOXEL_EDIT packet claiming to be player " + std::to_string(playerId), true);
				return;
			}
			lastActivity[playerId] = std::chrono::steady_clock::now();
		}

		Message broadcastMsg;
		broadcastMsg.type = MessageType::VOXEL_EDIT;
		broadcastMsg.payload = message.payload; // Contains playerId, x, y, z, type

		std::lock_guard<std::mutex> lock(playerMutex);
		for (const auto &[id, endpoint] : playerEndpoints)
		{
			if (id != playerId)
			{
				broadcastMsg.sequenceNumber = playerSequenceNumbers[id]++;
				sendMessage(endpoint, broadcastMsg);
			}
		}
	}
}

void Server::sendMessage(const boost::asio::ip::udp::endpoint &endpoint, const Message &message)
{
	auto data = std::make_shared<std::vector<uint8_t>>(serializeMessage(message));
	socket.async_send_to(boost::asio::buffer(*data), endpoint,
						 [data](const boost::system::error_code &error, std::size_t /*bytesTransferred*/)
						 {
							 if (error)
								 std::cerr << "Failed to send message: " << error.message() << "\n";
						 });
}

void Server::tick()
{
	if (!running)
		return;

	purgeInactivePlayers();
	broadcastWorldState();

	tickTimer.expires_after(std::chrono::milliseconds(50));
	tickTimer.async_wait([this](const boost::system::error_code &error)
						 {
							 if (!error)
								 tick();
						 });
}

void Server::purgeInactivePlayers()
{
	// Inactivity purge (review M19): a client that vanished without a
	// DISCONNECT (crash, NAT drop) stops being broadcast after the timeout.
	const auto now = std::chrono::steady_clock::now();
	std::lock_guard<std::mutex> lock(playerMutex);
	for (auto it = lastActivity.begin(); it != lastActivity.end(); )
	{
		if (now - it->second > kInactivityTimeout)
		{
			const uint32_t id = it->first;
			Logger::getInstance().logServer("Player " + std::to_string(id) + " timed out (inactive).");
			playerEndpoints.erase(id);
			playerPositions.erase(id);
			playerSequenceNumbers.erase(id);
			for (auto ep = endpointPlayers.begin(); ep != endpointPlayers.end(); ++ep)
			{
				if (ep->second == id)
				{
					endpointPlayers.erase(ep);
					break;
				}
			}
			it = lastActivity.erase(it);
		}
		else
		{
			++it;
		}
	}
}

void Server::broadcastWorldState()
{
	std::lock_guard<std::mutex> lock(playerMutex);

	if (playerPositions.empty())
		return;

	ByteBuffer buf;
	buf.reserve(sizeof(uint32_t) + playerPositions.size() * (sizeof(uint32_t) + 3 * sizeof(float)));
	// Write the number of players in this snapshot
	buf.writeUInt32(static_cast<uint32_t>(playerPositions.size()));

	for (const auto &[playerId, position] : playerPositions)
	{
		buf.writeUInt32(position.playerId);
		buf.writeFloat(position.x);
		buf.writeFloat(position.y);
		buf.writeFloat(position.z);
	}

	Message message;
	message.type = MessageType::WORLD_STATE;
	message.payload = std::move(buf.getBytes());

	for (const auto &[id, endpoint] : playerEndpoints)
	{
		message.sequenceNumber = playerSequenceNumbers[id]++;
		sendMessage(endpoint, message);
	}
}
