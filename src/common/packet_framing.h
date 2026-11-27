#pragma once

#include <cstdlib>
#include <cstring>
#include <string>

#define RC_MAGIC    0x12345678
#define RC_MAX_BODY (16 * 1024 * 1024)

/* TCP 线格式为小端序的 12 字节包头，随后是 body_len 字节的负载。 */
#pragma pack(push, 1)
struct PacketHeader
{
	int magic;
	int cmd;
	int body_len;
};
#pragma pack(pop)

struct Packet
{
	PacketHeader header;
	char body[];
};

static_assert(sizeof(PacketHeader) == 12, "Packet header wire layout changed");
static_assert(sizeof(Packet) == sizeof(PacketHeader), "Packet payload must follow its header");

inline int GetPacketLen(Packet* packet)
{
	return packet ? packet->header.body_len + static_cast<int>(sizeof(PacketHeader)) : 0;
}

/* 包由调用方 free。参数无效或分配失败时返回 nullptr。 */
inline Packet* PackPacket(int cmd, const char* buffer, int buffer_len)
{
	if (buffer_len < 0 || buffer_len > RC_MAX_BODY || (buffer_len > 0 && !buffer))
		return nullptr;

	auto* packet = static_cast<Packet*>(std::malloc(sizeof(PacketHeader) + buffer_len));
	if (!packet)
		return nullptr;

	packet->header = { RC_MAGIC, cmd, buffer_len };
	if (buffer_len > 0)
		std::memcpy(packet->body, buffer, buffer_len);
	return packet;
}

/* 流式拆包器处理 TCP 分段与粘包。Next 返回的包由调用方 free。 */
class PacketStream
{
public:
	void Append(const char* data, int len)
	{
		if (!data || len <= 0)
			return;

		// 一次压缩已消费的前缀，避免每取一个包就移动后续数据。
		if (m_begin > 0 && m_begin >= Buffered())
		{
			m_buf.erase(0, m_begin);
			m_begin = 0;
		}
		m_buf.append(data, len);
	}

	Packet* Next()
	{
		for (;;)
		{
			const size_t pos = m_buf.find("\x78\x56\x34\x12", m_begin, 4);
			if (pos == std::string::npos)
			{
				// 保留最多 3 字节，供下次拼接跨 recv 边界的魔数。
				if (Buffered() > 3)
					m_begin = m_buf.size() - 3;
				return nullptr;
			}

			m_begin = pos;
			if (Buffered() < sizeof(PacketHeader))
				return nullptr;

			PacketHeader header;
			std::memcpy(&header, m_buf.data() + m_begin, sizeof(header));
			if (header.body_len < 0 || header.body_len > RC_MAX_BODY)
			{
				++m_begin;
				continue;
			}

			const size_t total = sizeof(PacketHeader) + header.body_len;
			if (Buffered() < total)
				return nullptr;

			auto* packet = static_cast<Packet*>(std::malloc(total));
			if (!packet)
				return nullptr;

			std::memcpy(packet, m_buf.data() + m_begin, total);
			m_begin += total;
			if (m_begin == m_buf.size())
				Reset();
			return packet;
		}
	}

	size_t Buffered() const { return m_buf.size() - m_begin; }

	void Reset()
	{
		m_buf.clear();
		m_begin = 0;
	}

private:
	std::string m_buf;
	size_t m_begin = 0;
};
