// SPDX-FileCopyrightText: 2026 Litsx2 Contributors
// SPDX-License-Identifier: GPL-3.0+

#include "IopILink.h"

#include "Config.h"
#include "IopBios.h"
#include "IopMem.h"
#include "R3000A.h"

#include "common/Console.h"
#include "common/Pcsx2Types.h"

#include <algorithm>
#include <array>
#include <chrono>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <deque>
#include <map>
#include <mutex>
#include <vector>

#ifdef _WIN32
#include <winsock2.h>
#include <windows.h>
#include <ws2tcpip.h>
#else
#include <arpa/inet.h>
#include <fcntl.h>
#include <sys/socket.h>
#include <unistd.h>
#endif

#define v0 (psxRegs.GPR.n.v0)
#define v1 (psxRegs.GPR.n.v1)
#define a0 (psxRegs.GPR.n.a0)
#define a1 (psxRegs.GPR.n.a1)
#define a2 (psxRegs.GPR.n.a2)
#define a3 (psxRegs.GPR.n.a3)
#define sp (psxRegs.GPR.n.sp)
#define ra (psxRegs.GPR.n.ra)
#define pc (psxRegs.pc)

namespace R3000A
{
	namespace ilink
	{
		namespace
		{
			constexpr u32 WIRE_MAGIC = 0x4B4C494C; // "LILK"
			constexpr u8 WIRE_VERSION = 1;
			constexpr u16 MAX_PAYLOAD = 2048;
			constexpr u32 READ_TIMEOUT_MS = 200;
			constexpr u32 MAX_READ_RESPONSES = 16;
			constexpr size_t MAX_RX_QUEUE = 64;

			// Automatic role selection (see BroadcastProbe / HandleProbe).
			constexpr const char* PROBE_TAG = "LITSX2ILINK 1";
			constexpr u32 PROBE_WINDOW_MS = 800;
			constexpr u32 PROBE_INTERVAL_MS = 100;

			enum : u8
			{
				MSG_HELLO = 1,
				MSG_HELLO_ACK = 2,
				MSG_BUS_RESET = 3,
				MSG_WRITE = 4,
				MSG_READ_REQ = 5,
				MSG_READ_RESP = 6,
			};

#pragma pack(push, 1)
			struct WireHeader
			{
				u32 magic;
				u8 version;
				u8 type;
				u16 src_node;
				u32 generation;
				u32 request_id;
				u32 offset_high;
				u32 offset_low;
				u16 payload_size;
				u64 src_eui;
			};
#pragma pack(pop)
			static_assert(sizeof(WireHeader) == 34);

			u16 HostToNet16(u16 v) { return htons(v); }
			u16 NetToHost16(u16 v) { return ntohs(v); }
			u32 HostToNet32(u32 v) { return htonl(v); }
			u32 NetToHost32(u32 v) { return ntohl(v); }

			u64 HostToNet64(u64 v)
			{
#if defined(__BYTE_ORDER__) && __BYTE_ORDER__ == __ORDER_BIG_ENDIAN__
				return v;
#else
				return (static_cast<u64>(htonl(static_cast<u32>(v))) << 32) |
					   htonl(static_cast<u32>(v >> 32));
#endif
			}
			u64 NetToHost64(u64 v) { return HostToNet64(v); }

			u64 MakeAddress(u32 offset_high, u32 offset_low)
			{
				return (static_cast<u64>(offset_high) << 32) | offset_low;
			}

			struct Transaction
			{
				bool used = false;
				u16 node_id = 0;
				u8 speed = 0;
				u32 generation = 0;
			};

			struct PacketBuffer
			{
				bool used = false;
				u32 size = MAX_PAYLOAD;
				std::vector<u8> data;
			};

			struct State
			{
				bool initialized = false;
				bool started = false;
				bool socket_open = false;
				bool is_host = true;
				u16 local_node = 0;
				u16 remote_node = 1;
				u16 port = 19073;
				u32 peer_id = 2;
				u64 local_eui = 0;
				u64 remote_eui = 0;
				u32 generation = 1;
				bool peer_seen = false;
				bool auto_mode = true;
				bool decided = false; // the role is settled (manual mode: always true)
				bool probing = false; // still looking for another device
				u32 auto_token = 0;
				std::chrono::steady_clock::time_point last_hello;
				std::chrono::steady_clock::time_point last_peer_seen;

				u32 next_request = 1;

				u32 next_transaction = 0;
				std::array<Transaction, 16> transactions{};
				std::array<bool, 8> events{};
				std::array<PacketBuffer, 8> buffers{};
				std::deque<std::vector<u8>> rx_queue;
				std::map<u32, std::vector<u8>> read_responses;
				std::map<u64, u8> memory_map;

				u32 capabilities = 0;
				std::vector<u32> config_rom;
				std::vector<u32> unit_dir;
				u32 rom_eui_q0 = 3;
				u32 rom_eui_q1 = 4;
				u32 rom_uid_q0 = 0;
				u32 rom_uid_q1 = 0;
				u32 unit_dir_quad = 0;
				u32 tr_data_ind_id = 0;
				u32 tr_data_ind_callback = 0;
				u32 next_ind_id = 1;
				bool in_callback = false;
				std::array<u32, 32> cb_saved_gpr{};
				s32 cb_saved_v0 = 0;
				u32 cb_stub = 0;
				bool cb_stub_searched = false;
				std::deque<std::vector<u8>> cb_pending;

				sockaddr_in host_endpoint{};

#ifdef _WIN32
				SOCKET sock = INVALID_SOCKET;
				bool wsa_started = false;
#else
				int sock = -1;
#endif
			};

			State s;
			std::mutex s_mutex;

			void SleepMs(int ms)
			{
#ifdef _WIN32
				Sleep(static_cast<DWORD>(ms));
#else
				usleep(static_cast<useconds_t>(ms * 1000));
#endif
			}

			u32 Crc16(const u8* data, u32 bytes);

			u32 RomCrc16(const std::vector<u32>& words, size_t begin, size_t count)
			{
				std::vector<u8> bytes(count * 4);
				for (size_t i = 0; i < count; ++i)
				{
					const u32 w = words[begin + i];
					bytes[i * 4 + 0] = static_cast<u8>(w >> 24);
					bytes[i * 4 + 1] = static_cast<u8>(w >> 16);
					bytes[i * 4 + 2] = static_cast<u8>(w >> 8);
					bytes[i * 4 + 3] = static_cast<u8>(w);
				}
				return Crc16(bytes.data(), static_cast<u32>(bytes.size()));
			}

			void BuildConfigRom()
			{
				// Same layout as the PS2 driver (ps2sdk iLink_crom.c): bus info block,
				// root directory (5 entries + the units added with UnitAdd, which
				// ILSOCK fills with its own unit directory including key 0x95), then
				// the leaf directories. Words are big-endian values, as CrRead returns
				// them.
				const u32 extra = static_cast<u32>(s.unit_dir.size());
				const u32 root_len = 5 + extra;
				const u32 eui_hi = static_cast<u32>(s.local_eui >> 32);
				const u32 eui_lo = static_cast<u32>(s.local_eui);
				const u32 first_leaf = 6 + root_len; // module vendor id dir header
				// leaves: [mvid hdr,leaf] [text hdr,3] [uid hdr,2] [model hdr,4]
				const u32 text_hdr = first_leaf + 2;
				const u32 uid_hdr = text_hdr + 4;
				const u32 model_hdr = uid_hdr + 3;
				const u32 total = model_hdr + 6;

				std::vector<u32> rom(total, 0);
				rom[0] = 0x00000404;
				rom[1] = 0x31333934; // "1394"
				rom[2] = (4u << 24) | (10u << 16) | (0xFFu << 8) | ((s.capabilities << 3) & 0xFF);
				rom[3] = eui_hi;
				rom[4] = eui_lo;
				rom[0] = (RomCrc16(rom, 1, 4) << 16) | 0x0404;

				// Root directory entries.
				rom[6] = 0x0380046;                               // vendor id
				rom[7] = 0x81000000u | (root_len + 1);            // vendor name textual descriptor
				rom[8] = 0x0C0C0083C0u;                           // node capabilities
				rom[9] = 0x8D000000u | (root_len + 3);            // node unique id
				rom[10] = 0xC3000000u | (extra + 1);              // module vendor id
				// Units added with UnitAdd go right after the root entries.
				for (u32 i = 0; i < extra; ++i)
					rom[11 + i] = s.unit_dir[i];
				rom[5] = (root_len << 16) | RomCrc16(rom, 6, root_len);

				// Module vendor id leaf (points to the model name textual descriptor).
				rom[first_leaf] = (1u << 16) | RomCrc16(rom, first_leaf + 1, 1);
				rom[first_leaf + 1] = 0x81000000u | 7u;
				// Vendor name textual descriptor: "Sony".
				rom[text_hdr + 1] = 0;
				rom[text_hdr + 2] = 0;
				rom[text_hdr + 3] = 0x536F6E79u;
				rom[text_hdr] = (3u << 16) | RomCrc16(rom, text_hdr + 1, 3);
				// Node unique id.
				rom[uid_hdr + 1] = eui_hi;
				rom[uid_hdr + 2] = eui_lo;
				rom[uid_hdr] = (2u << 16) | RomCrc16(rom, uid_hdr + 1, 2);
				// Model name textual descriptor: "SCPH-39001".
				rom[model_hdr + 1] = 0;
				rom[model_hdr + 2] = 0;
				static const char model[12] = {'S','C','P','H','-','3','9','0','0','1',0,0};
				for (u32 i = 0; i < 3; ++i)
				{
					rom[model_hdr + 3 + i] = (static_cast<u32>(static_cast<u8>(model[i * 4])) << 24) |
						(static_cast<u32>(static_cast<u8>(model[i * 4 + 1])) << 16) |
						(static_cast<u32>(static_cast<u8>(model[i * 4 + 2])) << 8) |
						static_cast<u32>(static_cast<u8>(model[i * 4 + 3]));
				}
				rom[model_hdr] = (5u << 16) | RomCrc16(rom, model_hdr + 1, 5);

				s.rom_eui_q0 = 3;
				s.rom_eui_q1 = 4;
				s.rom_uid_q0 = uid_hdr + 1;
				s.rom_uid_q1 = uid_hdr + 2;
				s.unit_dir_quad = 11;
				s.config_rom = std::move(rom);
			}

			// The iLink driver returns EUI-64 as two byte-swapped 32-bit words (the
			// 1394 bus order); ILSOCK byte-swaps them again before using them.
			u64 EuiWire(u64 v)
			{
				auto swap32 = [](u32 x) {
					return (x >> 24) | ((x >> 8) & 0xff00u) | ((x << 8) & 0xff0000u) | (x << 24);
				};
				return (static_cast<u64>(swap32(static_cast<u32>(v))) << 32) | swap32(static_cast<u32>(v >> 32));
			}

			void ServeCrom(u32 offset, u8* out, u32 bytes, u64 eui)
			{
				// CrRead returns the big-endian words as native values, like the PS2
				// driver does after byte-swapping the transfer.
				const u32 words = static_cast<u32>(s.config_rom.size());
				for (u32 i = 0; i < bytes; i += 4)
				{
					const u32 index = offset + (i / 4);
					u32 w = (index < words) ? s.config_rom[index] : 0;
					if (eui != s.local_eui)
					{
						if (index == s.rom_eui_q0 || index == s.rom_uid_q0)
							w = static_cast<u32>(eui >> 32);
						else if (index == s.rom_eui_q1 || index == s.rom_uid_q1)
							w = static_cast<u32>(eui);
					}
					const u32 n = std::min<u32>(4, bytes - i);
					std::memcpy(out + i, &w, n);
				}
			}

			// Sets which side of the link this instance is, with the identity that goes with it.
			void ApplyRole(bool host)
			{
				s.is_host = host;
				s.local_node = host ? 0 : 1;
				s.remote_node = host ? 1 : 0;
				// The TC3 link identity is the 8 bytes 08:00:46:"2TC3":role (the
				// game checks its partner against this), stored as the EUI-64 value
				// whose little-endian byte image is those bytes.
				// ILSOCK byte-swaps each 32-bit word of the EUI64, so pick the value
				// whose on-wire identity comes out as 08:00:46:"2TC3":role.
				const u64 role = host ? 1 : 2;
				s.local_eui = 0x3246000800000000ULL | (role << 24) | 0x00334354ULL;
				BuildConfigRom();
			}

			void LoadSettings()
			{
				const auto& cfg = EmuConfig.ILink;
				s.port = static_cast<u16>(std::clamp<u32>(cfg.Port, 1024, 65535));
				s.auto_mode = cfg.Auto;
				s.peer_id = (cfg.PeerId != 0) ? cfg.PeerId : 2u;
				s.host_endpoint = sockaddr_in{};
				s.capabilities = 0;
				// Fallback unit directory: the iLink socket unit that ILSOCK looks for.
				s.unit_dir = {0x12080046u, 0x131A0000u};
				// Automatic mode always starts as a host candidate; the role may change once the
				// other device answers.
				ApplyRole(cfg.Auto ? true : cfg.Host);
			}

			void CloseSocket()
			{
#ifdef _WIN32
				if (s.sock != INVALID_SOCKET)
				{
					closesocket(s.sock);
					s.sock = INVALID_SOCKET;
				}
				if (s.wsa_started)
				{
					WSACleanup();
					s.wsa_started = false;
				}
#else
				if (s.sock >= 0)
				{
					::close(s.sock);
					s.sock = -1;
				}
#endif
				s.socket_open = false;
			}

			bool OpenSocket()
			{
#ifdef _WIN32
				WSADATA data{};
				if (WSAStartup(MAKEWORD(2, 2), &data) != 0)
					return false;
				s.wsa_started = true;
				s.sock = socket(AF_INET, SOCK_DGRAM, IPPROTO_UDP);
				if (s.sock == INVALID_SOCKET)
				{
					CloseSocket();
					return false;
				}
				u_long non_blocking = 1;
				ioctlsocket(s.sock, FIONBIO, &non_blocking);
#else
				s.sock = socket(AF_INET, SOCK_DGRAM, 0);
				if (s.sock < 0)
					return false;
				const int flags = fcntl(s.sock, F_GETFL, 0);
				if (flags >= 0)
					fcntl(s.sock, F_SETFL, flags | O_NONBLOCK);
#endif
				const int reuse = 1;
				setsockopt(s.sock, SOL_SOCKET, SO_REUSEADDR,
					reinterpret_cast<const char*>(&reuse), sizeof(reuse));
				const int broadcast = 1;
				setsockopt(s.sock, SOL_SOCKET, SO_BROADCAST,
					reinterpret_cast<const char*>(&broadcast), sizeof(broadcast));

				sockaddr_in local{};
				local.sin_family = AF_INET;
				local.sin_addr.s_addr = htonl(INADDR_ANY);
				local.sin_port = htons(s.is_host ? s.port : 0);
				if (bind(s.sock, reinterpret_cast<const sockaddr*>(&local), sizeof(local)) != 0)
				{
					Console.Error("iLink: failed to bind UDP port %u", s.is_host ? s.port : 0);
					CloseSocket();
					return false;
				}

				// A guest that already knows its host (it found it) keeps that address; otherwise it
				// takes the one in the settings.
				if (!s.is_host && s.host_endpoint.sin_addr.s_addr == 0)
				{
					s.host_endpoint = sockaddr_in{};
					s.host_endpoint.sin_family = AF_INET;
					s.host_endpoint.sin_port = htons(s.port);
					const char* addr = EmuConfig.ILink.Address.empty() ? "127.0.0.1" : EmuConfig.ILink.Address.c_str();
					if (inet_pton(AF_INET, addr, &s.host_endpoint.sin_addr) != 1)
					{
						Console.Error("iLink: invalid host address '%s', using 127.0.0.1", addr);
						s.host_endpoint.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
					}
				}
				s.socket_open = true;
				return true;
			}

			bool SendDatagramTo(const sockaddr_in& target, u8 type, u32 request_id,
				u32 offset_high, u32 offset_low, const void* payload, u16 payload_size)
			{
				if (!s.socket_open)
					return false;
				const u16 size = std::min<u16>(payload_size, MAX_PAYLOAD);
				std::vector<u8> datagram(sizeof(WireHeader) + size);
				WireHeader h{};
				h.magic = HostToNet32(WIRE_MAGIC);
				h.version = WIRE_VERSION;
				h.type = type;
				h.src_node = HostToNet16(s.local_node);
				h.generation = HostToNet32(s.generation);
				h.request_id = HostToNet32(request_id);
				h.offset_high = HostToNet32(offset_high);
				h.offset_low = HostToNet32(offset_low);
				h.payload_size = HostToNet16(size);
				h.src_eui = HostToNet64(s.local_eui);
				std::memcpy(datagram.data(), &h, sizeof(h));
				if (size && payload)
					std::memcpy(datagram.data() + sizeof(h), payload, size);
				const int sent = sendto(s.sock, reinterpret_cast<const char*>(datagram.data()),
					static_cast<int>(datagram.size()), 0,
					reinterpret_cast<const sockaddr*>(&target), sizeof(target));
				return sent == static_cast<int>(datagram.size());
			}

			// Sends to the peer. The host learns the peer address from incoming
			// datagrams; the guest always sends to the configured host address.
			bool SendToPeer(u8 type, u32 request_id, u32 offset_high, u32 offset_low,
				const void* payload = nullptr, u16 payload_size = 0)
			{
				if (s.is_host && !s.peer_seen)
					return false;
				return SendDatagramTo(s.host_endpoint, type, request_id,
					offset_high, offset_low, payload, payload_size);
			}

			void SendHello(bool force = false)
			{
				if (!s.socket_open)
					return;
				const auto now = std::chrono::steady_clock::now();
				if (!force && now - s.last_hello < std::chrono::milliseconds(250))
					return;
				s.last_hello = now;
				SendToPeer(MSG_HELLO, 0, 0, 0);
			}

			// --- automatic role selection -------------------------------------------------------
			// Both sides start as host candidates and shout "who is there?" (W) on the i.Link port
			// itself. A candidate answers "here" with its state (P: still probing, H: already
			// host). A candidate that hears an already decided host, or a bigger random token, becomes
			// the guest and sends to that host's address. A decided host keeps answering, so a
			// device that starts later joins it. The port carries both the iLink frames ("LILK"
			// magic) and these text probes; the prefix tells them apart.

			void SendProbeTo(const sockaddr_in& target, char state)
			{
				if (!s.socket_open)
					return;
				char text[64];
				const int len = std::snprintf(text, sizeof(text), "%s %u %c\n", PROBE_TAG, s.auto_token, state);
				if (len <= 0)
					return;
				sendto(s.sock, text, len, 0, reinterpret_cast<const sockaddr*>(&target), sizeof(target));
			}

			void BroadcastProbe(char state)
			{
				sockaddr_in target{};
				target.sin_family = AF_INET;
				target.sin_port = htons(s.port);
				target.sin_addr.s_addr = htonl(INADDR_BROADCAST);
				SendProbeTo(target, state);
			}

			bool IsProbeMessage(const u8* data, int size)
			{
				const size_t tag_len = std::strlen(PROBE_TAG);
				return size >= static_cast<int>(tag_len) && std::memcmp(data, PROBE_TAG, tag_len) == 0;
			}

			void BecomeGuest(const sockaddr_in& host)
			{
				if (s.decided)
					return;
				s.decided = true;
				s.probing = false;
				CloseSocket();
				ApplyRole(false);
				s.host_endpoint = host;
				s.host_endpoint.sin_family = AF_INET;
				if (!OpenSocket())
				{
					Console.Error("iLink HLE: could not switch to guest.");
					return;
				}
				char text[32];
				inet_ntop(AF_INET, &host.sin_addr, text, sizeof(text));
				Console.WriteLn("iLink HLE: auto -> guest node 1, host %s:%u", text,
					static_cast<u32>(ntohs(host.sin_port)));
				SendHello(true);
			}

			void HandleProbe(const u8* data, int size, const sockaddr_in& from)
			{
				if (!s.auto_mode || size <= 0 || size >= 64)
					return;
				char text[64];
				std::memcpy(text, data, static_cast<size_t>(size));
				text[size] = 0;
				unsigned token = 0;
				char state = 0;
				if (std::sscanf(text, "%*s %*u %u %c", &token, &state) != 2)
					return;
				if (token == s.auto_token)
					return; // our own broadcast, looped back
				if (state == 'W')
				{
					// Someone is looking for a link. Only a host (decided or still probing) answers.
					if (s.is_host)
						SendProbeTo(from, s.decided ? 'H' : 'P');
					return;
				}
				if (s.decided)
					return;
				// "Here": a decided host always wins; between two probing candidates the bigger token
				// hosts and the other yields.
				if (state == 'H' || token > s.auto_token)
					BecomeGuest(from);
			}

			bool ReadIopBytes(u32 address, void* out, u32 size)
			{
				return iopMemSafeReadBytes(address, out, size);
			}

			bool WriteIopBytes(u32 address, const void* in, u32 size)
			{
				return iopMemSafeWriteBytes(address, in, size);
			}

			void WriteZeros(u32 address, u32 size)
			{
				if (!size)
					return;
				std::vector<u8> zeros(size, 0);
				WriteIopBytes(address, zeros.data(), size);
			}

			void HandleReadRequest(const WireHeader& h, const sockaddr_in& from)
			{
				const u32 req_size = std::min<u32>(NetToHost16(h.payload_size), MAX_PAYLOAD);
				const u64 address = MakeAddress(NetToHost32(h.offset_high), NetToHost32(h.offset_low));
				const u32 high = static_cast<u32>(address >> 32);
				const u32 low = static_cast<u32>(address);
				const u32 crom_base = 0x400;
				const u32 crom_bytes = static_cast<u32>(s.config_rom.size()) * 4;
				const bool is_crom = (high == 0xFFFFF000u || high == 0xFFFFC000u || high == 0) &&
									 (low >= crom_base && low < crom_base + crom_bytes);

				std::vector<u8> response(req_size, 0);
				if (is_crom)
				{
					ServeCrom((low - crom_base) / 4, response.data(), req_size, s.local_eui);
				}
				else
				{
					for (u32 i = 0; i < req_size; ++i)
					{
						const auto it = s.memory_map.find(address + i);
						if (it != s.memory_map.end())
							response[i] = it->second;
					}
				}
				// Replies go directly to the sender of the request.
				SendDatagramTo(from, MSG_READ_RESP, NetToHost32(h.request_id), 0, 0,
					response.data(), static_cast<u16>(response.size()));
			}

			void ProcessDatagram(const u8* data, int size, const sockaddr_in& from)
			{
				if (size < static_cast<int>(sizeof(WireHeader)))
					return;
				WireHeader h{};
				std::memcpy(&h, data, sizeof(h));
				if (NetToHost32(h.magic) != WIRE_MAGIC || h.version != WIRE_VERSION)
					return;
				const u16 payload_size = NetToHost16(h.payload_size);
				if (payload_size > MAX_PAYLOAD || size != static_cast<int>(sizeof(WireHeader) + payload_size))
					return;
				const u16 src_node = NetToHost16(h.src_node);
				if (src_node == s.local_node)
					return;

				const u8* payload = data + sizeof(WireHeader);
				const u32 generation = NetToHost32(h.generation);
				const u64 src_eui = NetToHost64(h.src_eui);

				if (h.type >= MSG_HELLO && h.type <= MSG_READ_RESP)
				{
					if (!s.peer_seen)
					{
						// A real frame arrived while looking for a device: this side is the host.
						s.probing = false;
						s.decided = true;
						// A new node on the bus causes a 1394 bus reset; ILSOCK waits
						// for the generation number to change before it links up.
						if (++s.generation == 0)
							s.generation = 1;
						Console.WriteLn("iLink HLE: peer node %u found, bus reset -> generation %u",
							src_node, s.generation);
					}
					s.peer_seen = true;
					s.last_peer_seen = std::chrono::steady_clock::now();
					s.remote_node = src_node;
					if (src_eui)
						s.remote_eui = src_eui;
					if (s.is_host)
						s.host_endpoint = from;
				}
				if (generation > s.generation)
					s.generation = generation;

				switch (h.type)
				{
					case MSG_HELLO:
						if (s.is_host)
							SendHello(true);
						else
							SendToPeer(MSG_HELLO_ACK, 0, 0, 0);
						break;
					case MSG_HELLO_ACK:
					case MSG_BUS_RESET:
						break;
					case MSG_WRITE:
					{
						const u64 address = MakeAddress(NetToHost32(h.offset_high), NetToHost32(h.offset_low));
						for (u16 i = 0; i < payload_size; ++i)
							s.memory_map[address + i] = payload[i];
						s.rx_queue.emplace_back(payload, payload + payload_size);
						if (s.rx_queue.size() > MAX_RX_QUEUE)
							s.rx_queue.pop_front();
						s.cb_pending.emplace_back(payload, payload + payload_size);
						if (s.cb_pending.size() > MAX_RX_QUEUE)
							s.cb_pending.pop_front();
						break;
					}
					case MSG_READ_REQ:
						HandleReadRequest(h, from);
						break;
					case MSG_READ_RESP:
					{
						const u32 request_id = NetToHost32(h.request_id);
						if (s.read_responses.size() >= MAX_READ_RESPONSES)
							s.read_responses.erase(s.read_responses.begin());
						s.read_responses[request_id].assign(payload, payload + payload_size);
						break;
					}
					default:
						break;
				}
			}

			void Pump()
			{
				if (!s.socket_open)
					return;
				std::array<u8, sizeof(WireHeader) + MAX_PAYLOAD> buffer{};
				for (int i = 0; i < 32; ++i)
				{
					sockaddr_in from{};
#ifdef _WIN32
					int from_size = sizeof(from);
#else
					socklen_t from_size = sizeof(from);
#endif
					const int n = recvfrom(s.sock, reinterpret_cast<char*>(buffer.data()),
						static_cast<int>(buffer.size()), 0,
						reinterpret_cast<sockaddr*>(&from), &from_size);
					if (n < 0)
						break;
					if (IsProbeMessage(buffer.data(), n))
					{
						HandleProbe(buffer.data(), n, from);
						continue;
					}
					ProcessDatagram(buffer.data(), n, from);
				}
				if (s.peer_seen &&
					std::chrono::steady_clock::now() - s.last_peer_seen > std::chrono::seconds(5))
				{
					Console.WriteLn("iLink HLE: peer node %u lost", s.remote_node);
					s.peer_seen = false;
				}
				if (s.started)
					SendHello(false);
			}

			void EnsureStarted()
			{
				if (s.started)
					return;
				s.started = true;
				LoadSettings();
				if (!EmuConfig.ILink.Enabled)
				{
					Console.WriteLn("iLink HLE: disabled in [EmuCore/iLink]; exposing a one-node bus.");
					return;
				}
				if (!s.auto_mode)
				{
					s.decided = true;
					if (!OpenSocket())
					{
						Console.Error("iLink HLE: could not open UDP transport.");
						return;
					}
					Console.WriteLn("iLink HLE: %s node %u, UDP port %u (peer node %u)", s.is_host ? "host" : "guest",
						s.local_node, s.port, s.remote_node);
					SendHello(true);
					return;
				}

				// Automatic mode: start as a host candidate and listen for another device for a moment
				// before settling on node 0. An answer usually arrives in a few tens of milliseconds.
				s.auto_token = static_cast<u32>(
					std::chrono::steady_clock::now().time_since_epoch().count()) ^
					static_cast<u32>(reinterpret_cast<std::uintptr_t>(&s));
				if (s.auto_token == 0)
					s.auto_token = 1;
				if (!OpenSocket())
				{
					Console.Error("iLink HLE: could not open UDP transport.");
					return;
				}
				Console.WriteLn("iLink HLE: looking for another device on UDP port %u", s.port);
				s.probing = true;
				const auto deadline = std::chrono::steady_clock::now() + std::chrono::milliseconds(PROBE_WINDOW_MS);
				auto next_probe = std::chrono::steady_clock::now();
				while (s.probing && std::chrono::steady_clock::now() < deadline)
				{
					const auto now = std::chrono::steady_clock::now();
					if (now >= next_probe)
					{
						BroadcastProbe('W');
						next_probe = now + std::chrono::milliseconds(PROBE_INTERVAL_MS);
					}
					Pump();
					SleepMs(5);
				}
				if (!s.decided)
				{
					s.probing = false;
					s.decided = true;
					if (s.socket_open)
						Console.WriteLn("iLink HLE: auto -> host node 0, UDP port %u (waiting for node 1)", s.port);
				}
			}

			u32 Arg(int index)
			{
				switch (index)
				{
					case 0: return a0;
					case 1: return a1;
					case 2: return a2;
					case 3: return a3;
					default: return iopMemRead32(sp + 16 + 4 * static_cast<u32>(index - 4));
				}
			}

			void SetV0(s32 value)
			{
				v0 = static_cast<u32>(value);
			}

			// A real driver calls the TrDataInd callback from interrupt context when a
			// write arrives. There is no such context in the HLE, so the callback is
			// tail-entered when an HLE call is about to return, and its return lands on
			// an existing 'ilink' import stub whose HLE prologue restores the state.
			u32 FindIlIlinkStub()
			{
				for (u32 a = 0x10000; a + 8 < 0x200000; a += 4)
				{
					if ((iopMemRead32(a) >> 26) != 0x02) // j
						continue;
					const u32 w1 = iopMemRead32(a + 4);
					if ((w1 >> 16) != 0x2400)
						continue;
					const u32 table = irxImportTableAddr(a + 4);
					if (!table || iopMemRead32(table) != 0x41e00000)
						continue;
					if (iopMemRead32(table + 12) != 0x6e696c69) // "ilin"
						continue;
					if ((iopMemRead32(table + 16) & 0xffff) != 0x006b) // "k"
						continue;
					return a;
				}
				return 0;
			}

			int CallbackReturn()
			{
				for (u32 i = 0; i < 32; ++i)
					psxRegs.GPR.r[i] = s.cb_saved_gpr[i];
				SetV0(s.cb_saved_v0);
				s.in_callback = false;
				pc = psxRegs.GPR.r[31];
				return 1;
			}

			int Ret(s32 value)
			{
				if (!s.in_callback && !s.cb_pending.empty() && s.tr_data_ind_callback)
				{
					if (!s.cb_stub_searched)
					{
						s.cb_stub_searched = true;
						s.cb_stub = FindIlIlinkStub();
					}
					if (s.cb_stub)
					{
						for (u32 i = 0; i < 32; ++i)
							s.cb_saved_gpr[i] = psxRegs.GPR.r[i];
						s.cb_saved_v0 = value;
						const std::vector<u8>& packet = s.cb_pending.front();
						const u32 buf = (sp - 0x200) & ~0xFu;
						const u32 new_sp = (sp - 0x220) & ~0xFu;
						if (packet.size() <= 0x200)
							WriteIopBytes(buf, packet.data(), static_cast<u32>(packet.size()));
						psxRegs.GPR.r[4] = 0;
						psxRegs.GPR.r[5] = static_cast<u32>(packet.size());
						psxRegs.GPR.r[6] = buf;
						psxRegs.GPR.r[7] = 0;
						psxRegs.GPR.r[29] = new_sp;
						psxRegs.GPR.r[31] = s.cb_stub;
						s.in_callback = true;
						s.cb_pending.pop_front();
						pc = s.tr_data_ind_callback;
						return 1;
					}
				}
				SetV0(value);
				pc = ra;
				return 1;
			}

			// Every HLE call pumps the UDP socket so peer traffic is processed
			// without a host thread.
			#define ILINK_HLE_PROLOGUE() \
				do { \
					if (s.in_callback) \
						return CallbackReturn(); \
					EnsureStarted(); \
					Pump(); \
				} while (0)

			bool PerformRead(u32 offset_high, u32 offset_low, u32 buffer, u32 nbytes)
			{
				if (nbytes > MAX_PAYLOAD)
					return false;
				if (nbytes && !s.socket_open)
				{
					WriteZeros(buffer, nbytes);
					return true;
				}
				// The peer's configuration ROM has the same layout as ours. Serve those
				// reads locally instead of waiting for a network reply, which otherwise
				// stalls the game during link setup.
				if (offset_high == 0xFFFFF000u)
				{
					std::vector<u8> out(nbytes, 0);
					const u64 eui = (s.remote_eui != 0) ? s.remote_eui : s.local_eui;
					ServeCrom(offset_low / 4, out.data(), nbytes, eui);
					WriteIopBytes(buffer, out.data(), nbytes);
					return true;
				}
				const u32 request_id = s.next_request++;
				if (!SendToPeer(MSG_READ_REQ, request_id, offset_high, offset_low, nullptr,
						static_cast<u16>(nbytes)))
				{
					WriteZeros(buffer, nbytes);
					return true;
				}
				const auto deadline = std::chrono::steady_clock::now() +
									  std::chrono::milliseconds(READ_TIMEOUT_MS);
				while (true)
				{
					Pump();
					const auto it = s.read_responses.find(request_id);
					if (it != s.read_responses.end())
					{
						const u32 copy = std::min<u32>(nbytes, static_cast<u32>(it->second.size()));
						if (copy)
							WriteIopBytes(buffer, it->second.data(), copy);
						if (copy < nbytes)
							WriteZeros(buffer + copy, nbytes - copy);
						s.read_responses.erase(it);
						return true;
					}
					if (std::chrono::steady_clock::now() >= deadline)
						break;
					SleepMs(1);
				}
				// Drop the response if it arrives later.
				if (s.read_responses.size() >= MAX_READ_RESPONSES)
					s.read_responses.erase(s.read_responses.begin());
				Console.WriteLn("iLink HLE: TrRead timed out (%08x+%08x, %u bytes)", offset_high, offset_low, nbytes);
				return false;
			}

			u32 Crc16(const u8* data, u32 bytes)
			{
				// CRC-16/CCITT (poly 0x1021, init 0) used by 1394 headers.
				u32 crc = 0;
				for (u32 i = 0; i < bytes; ++i)
				{
					crc ^= static_cast<u32>(data[i]) << 8;
					for (int b = 0; b < 8; ++b)
						crc = (crc & 0x8000) ? ((crc << 1) ^ 0x1021) : (crc << 1);
					crc &= 0xffff;
				}
				return crc;
			}

			u32 Crc32(const u8* data, u32 bytes)
			{
				u32 crc = 0xffffffffu;
				for (u32 i = 0; i < bytes; ++i)
				{
					crc ^= data[i];
					for (int b = 0; b < 8; ++b)
						crc = (crc >> 1) ^ (0xedb88320u & (0u - (crc & 1u)));
				}
				return ~crc;
			}
		} // namespace

		void Reset()
		{
			std::lock_guard lock(s_mutex);
			CloseSocket();
			s = State{};
		}

		void Shutdown()
		{
			std::lock_guard lock(s_mutex);
			CloseSocket();
			s.initialized = false;
			s.started = false;
		}

		int sce1394SetupModule_HLE()
		{
			ILINK_HLE_PROLOGUE();
			return Ret(0);
		}

		int sce1394ReleaseModule_HLE()
		{
			ILINK_HLE_PROLOGUE();
			return Ret(0);
		}

		int sce1394Initialize_HLE()
		{
			ILINK_HLE_PROLOGUE();
			s.initialized = true;
			return Ret(0);
		}

		int sce1394Destroy_HLE()
		{
			ILINK_HLE_PROLOGUE();
			s.initialized = false;
			return Ret(0);
		}

		int sce1394Debug_HLE()
		{
			ILINK_HLE_PROLOGUE();
			return Ret(0);
		}

		int sce1394ConfGet_HLE()
		{
			ILINK_HLE_PROLOGUE();
			return Ret(0);
		}

		int sce1394ConfSet_HLE()
		{
			ILINK_HLE_PROLOGUE();
			return Ret(0);
		}

		int sce1394ChangeThreadPriority_HLE()
		{
			ILINK_HLE_PROLOGUE();
			return Ret(0);
		}

		int sce1394UnitAdd_HLE()
		{
			ILINK_HLE_PROLOGUE();
			// Add a unit directory to the configuration ROM. The caller passes a
			// count and an IOP buffer holding the directory entries, in IOP byte
			// order; the ROM needs them big-endian. ILSOCK later reads the peer's
			// ROM and expects to find unit spec 0x00080046 / software 0x001a0000.
			u32 quads = 0;
			u32 ptr = 0;
			if (Arg(0) < 0x100 && Arg(1) >= 0x10000)
			{
				quads = Arg(0);
				ptr = Arg(1);
			}
			else if (Arg(1) < 0x100 && Arg(0) >= 0x10000)
			{
				quads = Arg(1);
				ptr = Arg(0);
			}

			quads = std::min<u32>(quads, 24);
			std::vector<u32> dir;
			if (quads)
			{
				dir.resize(quads, 0);
				ReadIopBytes(ptr, dir.data(), quads * 4);
			}

			if (dir.empty())
				dir = {0x12080046u, 0x131A0000u};

			s.unit_dir = std::move(dir);
			BuildConfigRom();

			// ILSOCK treats a zero unit id as an error; report 1 for the first unit,
			// like the real driver's 1-based handle.
			return Ret(1);
		}

		int sce1394UnitDelete_HLE()
		{
			ILINK_HLE_PROLOGUE();
			const u32 unit_id = Arg(0);
			if (unit_id)
			{
				s.unit_dir.clear();
				BuildConfigRom();
			}
			return Ret(0);
		}

		int sce1394GenerateCrc32_HLE()
		{
			ILINK_HLE_PROLOGUE();
			const u32 ptr = Arg(0);
			const u32 bytes = Arg(1);
			std::vector<u8> data(bytes);
			ReadIopBytes(ptr, data.data(), bytes);
			return Ret(static_cast<s32>(Crc32(data.data(), bytes)));
		}

		int sce1394GenerateCrc16_HLE()
		{
			ILINK_HLE_PROLOGUE();
			const u32 ptr = Arg(0);
			const u32 quads = Arg(1);
			std::vector<u8> data(quads * 4);
			ReadIopBytes(ptr, data.data(), quads * 4);
			return Ret(static_cast<s32>(Crc16(data.data(), quads * 4)));
		}

		int sce1394ValidateCrc16_HLE()
		{
			ILINK_HLE_PROLOGUE();
			const u32 ptr = Arg(0);
			const u32 quads = Arg(1);
			if (quads == 0)
				return Ret(0);
			std::vector<u8> data(quads * 4);
			ReadIopBytes(ptr, data.data(), quads * 4);
			const u32 expected = Crc16(data.data(), quads * 4 - 2);
			const u32 actual = static_cast<u32>(data[quads * 4 - 2]) << 8 | data[quads * 4 - 1];
			return Ret(expected == actual ? 1 : 0);
		}

		int sce1394SbControl_HLE()
		{
			ILINK_HLE_PROLOGUE();
			s.capabilities = Arg(0);
			BuildConfigRom();
			return Ret(static_cast<s32>(s.capabilities));
		}

		int sce1394SbEnable_HLE()
		{
			ILINK_HLE_PROLOGUE();
			SendHello(true);
			return Ret(0);
		}

		int sce1394SbDisable_HLE()
		{
			ILINK_HLE_PROLOGUE();
			return Ret(0);
		}

		int sce1394SbReset_HLE()
		{
			ILINK_HLE_PROLOGUE();
			++s.generation;
			if (s.generation == 0)
				s.generation = 1;
			SendToPeer(MSG_BUS_RESET, 0, 0, 0);
			SendHello(true);
			return Ret(0);
		}

		int sce1394SbEui64_HLE()
		{
			// int sce1394SbEui64(u64* eui): writes the EUI-64 and returns 0.
			// ilsocket treats a nonzero return as a fatal init error.
			ILINK_HLE_PROLOGUE();
			const u32 ptr = Arg(0);
			if (!ptr)
				return Ret(-1);
			const u64 eui = EuiWire(s.local_eui);
			WriteIopBytes(ptr, &eui, sizeof(eui));
			return Ret(0);
		}

		int sce1394SbNodeId_HLE()
		{
			ILINK_HLE_PROLOGUE();
			const u32 node_id = 0xffc0u | (s.is_host ? 1u : 2u);
			return Ret(static_cast<s32>(node_id));
		}

		int sce1394SbNodeCount_HLE()
		{
			ILINK_HLE_PROLOGUE();
			const s32 count = s.peer_seen ? 2 : 1;
			return Ret(count);
		}

		int sce1394SbSelfId_HLE()
		{
			ILINK_HLE_PROLOGUE();
			const u32 ptr = Arg(0);
			if (ptr)
			{
				// SELF-ID packet: signature 10b, node id, gap count, S100, power class.
				const u32 self_id = 0x80000000u | (static_cast<u32>(s.local_node & 0x3f) << 24) |
									(0x3fu << 16) | (1u << 8);
				iopMemWrite32(ptr, self_id);
				iopMemWrite32(ptr + 4, self_id ^ 0x55555555u);
			}
			return Ret(0);
		}

		int sce1394SbGenNumber_HLE()
		{
			ILINK_HLE_PROLOGUE();
			return Ret(static_cast<s32>(s.generation));
		}

		int sce1394SbPhyPacket_HLE()
		{
			ILINK_HLE_PROLOGUE();
			return Ret(0);
		}

		int sce1394SbCycleTime_HLE()
		{
			ILINK_HLE_PROLOGUE();
			const auto now = std::chrono::steady_clock::now().time_since_epoch();
			const u64 us = static_cast<u64>(std::chrono::duration_cast<std::chrono::microseconds>(now).count());
			// 24.576 MHz cycle counter wrapping every 128 s; low 32 bits are enough here.
			const u32 cycle = static_cast<u32>((us * 24576ULL / 1000ULL) & 0xffffffffu);
			return Ret(static_cast<s32>(cycle));
		}

		int sce1394EvAlloc_HLE()
		{
			ILINK_HLE_PROLOGUE();
			for (u32 i = 0; i < s.events.size(); ++i)
			{
				if (!s.events[i])
				{
					s.events[i] = true;
					return Ret(static_cast<s32>(i));
				}
			}
			return Ret(-1);
		}

		int sce1394EvFree_HLE()
		{
			ILINK_HLE_PROLOGUE();
			const u32 id = Arg(0);
			if (id < s.events.size())
				s.events[id] = false;
			return Ret(0);
		}

		int sce1394EvWait_HLE()
		{
			ILINK_HLE_PROLOGUE();
			const u32 id = Arg(0);
			const u32 timeout_us = std::min<u32>(Arg(1) ? Arg(1) : 100000u, 5000000u);
			const auto deadline = std::chrono::steady_clock::now() + std::chrono::microseconds(timeout_us);
			while (true)
			{
				if (id < s.events.size() && s.events[id] && !s.rx_queue.empty())
					return Ret(0);
				if (std::chrono::steady_clock::now() >= deadline)
					break;
				SleepMs(1);
				Pump();
			}
			return Ret(-1);
		}

		int sce1394EvPoll_HLE()
		{
			ILINK_HLE_PROLOGUE();
			const u32 id = Arg(0);
			const bool ready = id < s.events.size() && s.events[id] && !s.rx_queue.empty();
			return Ret(ready ? 1 : 0);
		}

		int sce1394PbAlloc_HLE()
		{
			ILINK_HLE_PROLOGUE();
			const u32 size = Arg(0);
			for (u32 i = 0; i < s.buffers.size(); ++i)
			{
				if (!s.buffers[i].used)
				{
					s.buffers[i].used = true;
					s.buffers[i].size = std::min<u32>(size ? size : MAX_PAYLOAD, MAX_PAYLOAD);
					s.buffers[i].data.clear();
					return Ret(static_cast<s32>(i));
				}
			}
			return Ret(-1);
		}

		int sce1394PbFree_HLE()
		{
			ILINK_HLE_PROLOGUE();
			const u32 id = Arg(0);
			if (id < s.buffers.size())
				s.buffers[id] = PacketBuffer{};
			return Ret(0);
		}

		int sce1394PbGet_HLE()
		{
			ILINK_HLE_PROLOGUE();
			const u32 id = Arg(0);
			const u32 dst = Arg(1);
			const u32 len = Arg(2);
			if (id >= s.buffers.size() || !s.buffers[id].used)
				return Ret(-1);
			if (s.buffers[id].data.empty() && !s.rx_queue.empty())
			{
				s.buffers[id].data = std::move(s.rx_queue.front());
				s.rx_queue.pop_front();
			}
			const u32 copy = std::min<u32>(len, static_cast<u32>(s.buffers[id].data.size()));
			if (dst && copy)
				WriteIopBytes(dst, s.buffers[id].data.data(), copy);
			return Ret(static_cast<s32>(copy));
		}

		int sce1394PbSet_HLE()
		{
			ILINK_HLE_PROLOGUE();
			const u32 id = Arg(0);
			const u32 src = Arg(1);
			const u32 len = Arg(2);
			if (id >= s.buffers.size() || !s.buffers[id].used)
				return Ret(-1);
			const u32 copy = std::min<u32>(len, s.buffers[id].size);
			s.buffers[id].data.resize(copy);
			if (copy)
				ReadIopBytes(src, s.buffers[id].data.data(), copy);
			return Ret(static_cast<s32>(copy));
		}

		int sce1394TrDataInd_HLE()
		{
			ILINK_HLE_PROLOGUE();
			// int sce1394TrDataInd(u32 handle, u32, u32, u32, void* callback, ...):
			// the callback pointer is the 5th argument. Callers (ilsocket) require
			// a handle > 0 on success.
			s.tr_data_ind_callback = Arg(4);
			if (s.tr_data_ind_id == 0)
			{
				s.tr_data_ind_id = s.next_ind_id++;
				if (s.next_ind_id == 0)
					s.next_ind_id = 1;
			}
			return Ret(static_cast<s32>(s.tr_data_ind_id));
		}

		int sce1394TrDataUnInd_HLE()
		{
			ILINK_HLE_PROLOGUE();
			const u32 handle = Arg(0);
			if (handle == 0 || handle == s.tr_data_ind_id)
			{
				s.tr_data_ind_callback = 0;
				s.tr_data_ind_id = 0;
			}
			return Ret(0);
		}

		int sce1394TrAlloc_HLE()
		{
			ILINK_HLE_PROLOGUE();
			const u16 node = static_cast<u16>(Arg(0));
			const u8 speed = static_cast<u8>(Arg(1));
			if (node == s.local_node)
				return Ret(-1);
			for (u32 i = 0; i < s.transactions.size(); ++i)
			{
				if (!s.transactions[i].used)
				{
					s.transactions[i].used = true;
					s.transactions[i].node_id = node;
					s.transactions[i].speed = speed;
					s.transactions[i].generation = s.generation;
					return Ret(static_cast<s32>(i));
				}
			}
			return Ret(-1002);
		}

		int sce1394TrFree_HLE()
		{
			ILINK_HLE_PROLOGUE();
			const u32 ctx = Arg(0);
			if (ctx < s.transactions.size())
				s.transactions[ctx] = Transaction{};
			return Ret(0);
		}

		int sce1394TrGet_HLE()
		{
			ILINK_HLE_PROLOGUE();
			const u32 ctx = Arg(0);
			if (ctx >= s.transactions.size() || !s.transactions[ctx].used)
				return Ret(-1);
			return Ret(s.transactions[ctx].speed);
		}

		int sce1394TrSet_HLE()
		{
			ILINK_HLE_PROLOGUE();
			const u32 ctx = Arg(0);
			const u8 speed = static_cast<u8>(Arg(1));
			if (ctx >= s.transactions.size() || !s.transactions[ctx].used)
				return Ret(-1);
			const s32 old = s.transactions[ctx].speed;
			s.transactions[ctx].speed = speed;
			return Ret(old);
		}

		int sce1394TrWrite_HLE()
		{
			ILINK_HLE_PROLOGUE();
			const u32 ctx = Arg(0);
			const u32 offset_high = Arg(1);
			const u32 offset_low = Arg(2);
			const u32 buffer = Arg(3);
			const u32 nbytes = Arg(4);
			if (ctx >= s.transactions.size() || !s.transactions[ctx].used)
				return Ret(-1);
			if (nbytes > MAX_PAYLOAD)
				return Ret(-2000);
			std::vector<u8> data(nbytes);
			if (nbytes && !ReadIopBytes(buffer, data.data(), nbytes))
				return Ret(-2000);
			if (!s.socket_open)
				return Ret(0); // no cable: the hardware still accepts the request
			if (!SendToPeer(MSG_WRITE, 0, offset_high, offset_low, data.empty() ? nullptr : data.data(),
					static_cast<u16>(nbytes)) && EmuConfig.ILink.Enabled)
			{
				Console.WriteLn("iLink HLE: TrWrite to node %u failed (no peer)", s.transactions[ctx].node_id);
			}
			return Ret(static_cast<s32>(nbytes));
		}

		int sce1394TrWriteV_HLE()
		{
			// int sce1394TrWriteV(int ctx, u16 offset_high, u32 offset_low,
			//                     int nvec, const Vec* vec); Vec = { u32 len; u32 ptr; }
			ILINK_HLE_PROLOGUE();
			const u32 ctx = Arg(0);
			const u32 offset_high = Arg(1);
			const u32 offset_low = Arg(2);
			const u32 nvec = std::min<u32>(Arg(3), 8);
			const u32 vec_ptr = Arg(4);
			if (ctx >= s.transactions.size() || !s.transactions[ctx].used)
				return Ret(-1);
			std::vector<u8> data;
			for (u32 i = 0; i < nvec; ++i)
			{
				const u32 len = iopMemRead32(vec_ptr + i * 8);
				const u32 ptr = iopMemRead32(vec_ptr + i * 8 + 4);
				if (!len || !ptr || data.size() + len > MAX_PAYLOAD)
					continue;
				const u32 at = static_cast<u32>(data.size());
				data.resize(at + len);
				ReadIopBytes(ptr, data.data() + at, len);
			}
			if (!s.socket_open)
				return Ret(0);
			if (!data.empty() &&
				!SendToPeer(MSG_WRITE, 0, offset_high, offset_low, data.data(),
					static_cast<u16>(data.size())) &&
				EmuConfig.ILink.Enabled)
			{
				Console.WriteLn("iLink HLE: TrWriteV to node %u failed (no peer)",
					s.transactions[ctx].node_id);
			}
			// Like the real driver: report the total number of bytes written
			// (vector header + payload). ILSOCK subtracts its 20-byte header and
			// returns that count to the socket caller.
			return Ret(static_cast<s32>(data.size()));
		}

		int sce1394TrRead_HLE()
		{
			ILINK_HLE_PROLOGUE();
			const u32 ctx = Arg(0);
			const u32 offset_high = Arg(1);
			const u32 offset_low = Arg(2);
			const u32 buffer = Arg(3);
			const u32 nbytes = Arg(4);
			if (ctx >= s.transactions.size() || !s.transactions[ctx].used)
				return Ret(-1);
			if (nbytes > MAX_PAYLOAD)
				return Ret(-2000);
			return Ret(PerformRead(offset_high, offset_low, buffer, nbytes) ? static_cast<s32>(nbytes) : -2000);
		}

		int sce1394TrReadV_HLE()
		{
			ILINK_HLE_PROLOGUE();
			return Ret(-2000);
		}

		int sce1394TrLock_HLE()
		{
			ILINK_HLE_PROLOGUE();
			// Lock requests are rare on a two-node socket link; report unsupported.
			return Ret(-2000);
		}

		int sce1394CrEui64_HLE()
		{
			// int sce1394CrEui64(u16 node, u64* eui): writes the EUI-64 and
			// returns 0, like SbEui64.
			ILINK_HLE_PROLOGUE();
			const u16 node = static_cast<u16>(Arg(0));
			const u32 ptr = Arg(1);
			u64 eui = (node == s.local_node) ? s.local_eui : s.remote_eui;
			if (eui == 0 && node != s.local_node)
				eui = s.local_eui;
			if (!ptr)
				return Ret(-1);
			eui = EuiWire(eui);
			WriteIopBytes(ptr, &eui, sizeof(eui));
			return Ret(0);
		}

		int sce1394CrGenNumber_HLE()
		{
			ILINK_HLE_PROLOGUE();
			return Ret(static_cast<s32>(s.generation));
		}

		int sce1394CrMaxRec_HLE()
		{
			ILINK_HLE_PROLOGUE();
			return Ret(0);
		}

		int sce1394CrMaxSpeed_HLE()
		{
			ILINK_HLE_PROLOGUE();
			return Ret(2); // S400
		}

		int sce1394CrRead_HLE()
		{
			ILINK_HLE_PROLOGUE();
			const u16 node = static_cast<u16>(Arg(0));
			const u32 offset = Arg(1);
			const u32 nquads = Arg(2);
			const u32 buffer = Arg(3);
			if (nquads > 0x1000)
				return Ret(-2000);
			const u32 bytes = nquads * 4;
			if (node == s.local_node)
			{
				std::vector<u8> out(bytes, 0);
				ServeCrom(offset, out.data(), bytes, s.local_eui);
				WriteIopBytes(buffer, out.data(), bytes);
				return Ret(0);
			}
			if (!PerformRead(0xFFFFF000u, offset * 4, buffer, bytes))
			{
				WriteZeros(buffer, bytes);
				return Ret(-2000);
			}
			return Ret(0);
		}

		int sce1394CrCapability_HLE()
		{
			ILINK_HLE_PROLOGUE();
			return Ret(static_cast<s32>(s.capabilities));
		}

		int sce1394CrFindNode_HLE()
		{
			ILINK_HLE_PROLOGUE();
			return Ret(s.peer_seen ? static_cast<s32>(s.remote_node) : -1);
		}

		int sce1394CrFindUnit_HLE()
		{
			// int sce1394CrFindUnit(int unit_in_list, u32 spec_id, u32 sw_version, void* info)
			// ILSOCK walks unit_in_list from 0 up to 63 and stops at the first -1.
			// Each index is a node of the bus self-ID list; only 0 and 1 exist.
			ILINK_HLE_PROLOGUE();
			const u32 index = a0;
			const s32 node_count = s.peer_seen ? 2 : 1;
			s32 node = -1;
			if (index < static_cast<u32>(node_count))
			{
				node = s.peer_seen ? static_cast<s32>(index) : static_cast<s32>(s.local_node);
				// Check the unit directory added by ILSOCK: key 0x12 spec, key 0x13 sw.
				bool spec_ok = false, sw_ok = false;
				const u32 base = s.unit_dir_quad;
				if (base && base + 1 < s.config_rom.size())
				{
					const u32 len = s.config_rom[base] >> 16;
					for (u32 i = 1; i <= std::min<u32>(len, 8) && base + i < s.config_rom.size(); ++i)
					{
						const u32 w = s.config_rom[base + i];
						if ((w >> 24) == 0x12 && (w & 0xFFFFFF) == (a1 & 0xFFFFFF))
							spec_ok = true;
						else if ((w >> 24) == 0x13 && (w & 0xFFFFFF) == (a2 & 0xFFFFFF))
							sw_ok = true;
					}
				}
				if (!spec_ok || !sw_ok)
					node = -1;
				else if (a3)
					WriteIopBytes(a3, &s.unit_dir_quad, 4); // CROM quadlet offset of the unit directory
			}
			return Ret(node);
		}

		int sce1394CrInvalidate_HLE()
		{
			ILINK_HLE_PROLOGUE();
			return Ret(0);
		}
	} // namespace ilink
} // namespace R3000A
