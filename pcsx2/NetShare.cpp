// SPDX-FileCopyrightText: 2026 Litsx2 Contributors
// SPDX-License-Identifier: GPL-3.0+

#include "NetShare.h"

#include "Host.h"

#include "common/Console.h"
#include "common/StringUtil.h"

#include <algorithm>
#include <atomic>
#include <cctype>
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <ctime>
#include <filesystem>
#include <mutex>
#include <string>
#include <string_view>
#include <system_error>
#include <thread>
#include <vector>

#ifdef _WIN32
#include <winsock2.h>
#include <windows.h>
#include <ws2tcpip.h>
#else
#include <arpa/inet.h>
#include <netinet/in.h>
#include <sys/socket.h>
#include <sys/time.h>
#include <unistd.h>
#endif

namespace NetShare
{
	namespace
	{
		namespace fs = std::filesystem;

		constexpr const char* SETTINGS_SECTION = "EmuCore/NetShare";
		constexpr int DEFAULT_HTTP_PORT = 8090;
		/// Where the "I have games to offer" broadcast goes. The Android build listens for it.
		constexpr u16 BEACON_PORT = 19076;
		constexpr const char* BEACON_TAG = "LITSX2SHARE 1";
		constexpr int BEACON_INTERVAL_SECONDS = 2;

		struct SharedRoot
		{
			std::string name;
			fs::path path;
		};

		struct State
		{
			std::atomic<bool> running{false};
			bool wsa_started = false;
			int listen_sock = -1;
			u16 port = 0;
			std::thread accept_thread;
			std::thread beacon_thread;
		};

		State s;
		std::mutex s_lifecycle_mutex;

		/// A path in UTF-8, for URL segments and log lines, on every platform.
		std::string ToUTF8(const fs::path& path)
		{
#ifdef _WIN32
			return StringUtil::WideStringToUTF8String(path.wstring());
#else
			return path.string();
#endif
		}

		/// True when [child] is [root] or sits below it: the check that keeps a request in its folder.
		bool IsUnder(const fs::path& child, const fs::path& root)
		{
			auto c = child.begin();
			for (auto r = root.begin(); r != root.end(); ++r, ++c)
			{
				if (c == child.end() || *c != *r)
					return false;
			}
			return true;
		}

		// --- small helpers -------------------------------------------------------------------

		std::string HexByte(u8 value)
		{
			static constexpr char digits[] = "0123456789ABCDEF";
			return std::string{digits[value >> 4], digits[value & 15]};
		}

		bool IsUnreserved(u8 c)
		{
			return (c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z') || (c >= '0' && c <= '9') ||
				   c == '-' || c == '_' || c == '.' || c == '~';
		}

		std::string PercentEncode(const std::string& text)
		{
			std::string out;
			out.reserve(text.size() * 2);
			for (const unsigned char c : text)
			{
				if (IsUnreserved(c))
					out.push_back(static_cast<char>(c));
				else
					out += '%' + HexByte(c);
			}
			return out;
		}

		int HexValue(char c)
		{
			if (c >= '0' && c <= '9')
				return c - '0';
			if (c >= 'a' && c <= 'f')
				return c - 'a' + 10;
			if (c >= 'A' && c <= 'F')
				return c - 'A' + 10;
			return -1;
		}

		std::string PercentDecode(const std::string& text)
		{
			std::string out;
			out.reserve(text.size());
			for (size_t i = 0; i < text.size(); ++i)
			{
				if (text[i] == '%' && i + 2 < text.size())
				{
					const int hi = HexValue(text[i + 1]);
					const int lo = HexValue(text[i + 2]);
					if (hi >= 0 && lo >= 0)
					{
						out.push_back(static_cast<char>((hi << 4) | lo));
						i += 2;
						continue;
					}
				}
				out.push_back(text[i]);
			}
			return out;
		}

		std::string XmlEscape(const std::string& text)
		{
			std::string out;
			out.reserve(text.size());
			for (const char c : text)
			{
				switch (c)
				{
					case '&':
						out += "&amp;";
						break;
					case '<':
						out += "&lt;";
						break;
					case '>':
						out += "&gt;";
						break;
					case '"':
						out += "&quot;";
						break;
					default:
						out.push_back(c);
						break;
				}
			}
			return out;
		}

		/// The folders the game list scans: the same list the "Game List" settings page edits.
		std::vector<SharedRoot> GetRoots()
		{
			std::vector<fs::path> paths;
			for (const char* key : {"Paths", "RecursivePaths"})
			{
				for (const std::string& raw : Host::GetBaseStringListSetting("GameList", key))
				{
					if (raw.empty())
						continue;
					std::error_code ec;
					fs::path path = fs::u8path(raw);
					if (!fs::is_directory(path, ec))
						continue;
					if (std::find(paths.begin(), paths.end(), path) == paths.end())
						paths.push_back(std::move(path));
				}
			}

			// One URL segment per folder. Two folders with the same last name get a number, so a
			// path never means two different things.
			std::vector<SharedRoot> roots;
			for (const fs::path& path : paths)
			{
				std::string base = ToUTF8(path.filename());
				if (base.empty())
					base = ToUTF8(path);
				if (base.empty())
					base = "games";
				std::string name = base;
				for (int n = 2;; ++n)
				{
					const bool taken = std::any_of(roots.begin(), roots.end(),
						[&name](const SharedRoot& r) { return r.name == name; });
					if (!taken)
						break;
					name = base + " (" + std::to_string(n) + ")";
				}
				roots.push_back({std::move(name), path});
			}
			return roots;
		}

		/// Maps a decoded URL path to a file on disk. False when it leaves the shared folders.
		bool Resolve(const std::string& url_path, fs::path& out, bool& is_dir, std::vector<SharedRoot>& roots,
			std::string& error)
		{
			roots = GetRoots();
			std::string clean = url_path;
			while (!clean.empty() && clean.front() == '/')
				clean.erase(clean.begin());
			while (!clean.empty() && clean.back() == '/')
				clean.pop_back();
			if (clean.empty())
			{
				is_dir = true;
				out.clear();
				return true;
			}

			std::vector<std::string> parts;
			size_t start = 0;
			while (start <= clean.size())
			{
				const size_t slash = clean.find('/', start);
				const std::string part = clean.substr(start, slash == std::string::npos ? std::string::npos : slash - start);
				if (part == ".." || part == ".")
				{
					error = "path leaves the shared folder";
					return false;
				}
				if (!part.empty())
					parts.push_back(part);
				if (slash == std::string::npos)
					break;
				start = slash + 1;
			}
			if (parts.empty())
			{
				is_dir = true;
				out.clear();
				return true;
			}

			const auto root = std::find_if(roots.begin(), roots.end(),
				[&parts](const SharedRoot& r) { return r.name == parts[0]; });
			if (root == roots.end())
			{
				error = "no such folder";
				return false;
			}

			// Build the path from the real root, checking every segment, then confirm the result is
			// still under that root after the OS resolves links.
			fs::path full = root->path;
			for (size_t i = 1; i < parts.size(); ++i)
				full /= fs::u8path(parts[i]);

			std::error_code ec;
			if (!fs::exists(full, ec))
			{
				error = "no such file";
				return false;
			}
			const fs::path canonical_root = fs::weakly_canonical(root->path, ec);
			const fs::path canonical_full = fs::weakly_canonical(full, ec);
			if (ec || canonical_root.empty() || canonical_full.empty() || !IsUnder(canonical_full, canonical_root))
			{
				error = "path leaves the shared folder";
				return false;
			}

			out = canonical_full;
			is_dir = fs::is_directory(out, ec);
			return true;
		}

		std::string HttpDate(std::time_t when)
		{
			// Spelled out rather than left to strftime: the process locale is the player's language, and
			// an HTTP date is always English.
			static constexpr const char* days[] = {"Sun", "Mon", "Tue", "Wed", "Thu", "Fri", "Sat"};
			static constexpr const char* months[] = {"Jan", "Feb", "Mar", "Apr", "May", "Jun",
				"Jul", "Aug", "Sep", "Oct", "Nov", "Dec"};
			std::tm tm{};
#ifdef _WIN32
			gmtime_s(&tm, &when);
#else
			gmtime_r(&when, &tm);
#endif
			const int wday = (tm.tm_wday >= 0 && tm.tm_wday < 7) ? tm.tm_wday : 0;
			const int month = (tm.tm_mon >= 0 && tm.tm_mon < 12) ? tm.tm_mon : 0;
			char buffer[64];
			std::snprintf(buffer, sizeof(buffer), "%s, %02d %s %04d %02d:%02d:%02d GMT", days[wday], tm.tm_mday,
				months[month], tm.tm_year + 1900, tm.tm_hour, tm.tm_min, tm.tm_sec);
			return buffer;
		}

		bool SendAll(int sock, const char* data, size_t size)
		{
			size_t sent = 0;
			while (sent < size)
			{
				const int n = static_cast<int>(send(sock, data + sent, static_cast<int>(size - sent), 0));
				if (n <= 0)
					return false;
				sent += static_cast<size_t>(n);
			}
			return true;
		}

		bool SendText(int sock, const std::string& text)
		{
			return SendAll(sock, text.data(), text.size());
		}

		/// A file timestamp as the HTTP header's time. MSVC has no file_clock::to_sys, so the shift
		/// between the two clocks is taken from "now", which is all the header needs.
		std::time_t ToTimeT(fs::file_time_type when)
		{
			const auto system = std::chrono::time_point_cast<std::chrono::system_clock::duration>(
				when - fs::file_time_type::clock::now() + std::chrono::system_clock::now());
			return std::chrono::system_clock::to_time_t(system);
		}

		void SendStatus(int sock, int code, const char* reason, const std::string& body = std::string())
		{
			std::string head = "HTTP/1.1 " + std::to_string(code) + " " + reason +
							   "\r\nContent-Type: text/plain; charset=utf-8\r\nContent-Length: " +
							   std::to_string(body.size()) + "\r\nConnection: close\r\n\r\n";
			SendText(sock, head);
			if (!body.empty())
				SendText(sock, body);
		}

		std::string PropEntry(const std::string& href, bool is_dir, long long size, std::time_t modified)
		{
			std::string out = "<d:response><d:href>" + XmlEscape(href) + "</d:href><d:propstat><d:prop>";
			out += "<d:displayname>" + XmlEscape(href) + "</d:displayname>";
			if (is_dir)
				out += "<d:resourcetype><d:collection/></d:resourcetype>";
			else
				out += "<d:resourcetype/><d:getcontentlength>" + std::to_string(size) + "</d:getcontentlength>";
			out += "<d:getlastmodified>" + HttpDate(modified) + "</d:getlastmodified>";
			out += "</d:prop><d:status>HTTP/1.1 200 OK</d:status></d:propstat></d:response>";
			return out;
		}

		void HandlePropfind(int sock, const std::string& decoded_path, bool depth_one)
		{
			fs::path target;
			bool is_dir = false;
			std::vector<SharedRoot> roots;
			std::string error;
			if (!Resolve(decoded_path, target, is_dir, roots, error))
			{
				SendStatus(sock, 404, "Not Found", error);
				return;
			}

			std::string base = "/";
			{
				std::string clean = decoded_path;
				while (!clean.empty() && clean.front() == '/')
					clean.erase(clean.begin());
				while (!clean.empty() && clean.back() == '/')
					clean.pop_back();
				if (!clean.empty())
				{
					std::string encoded;
					size_t start = 0;
					while (start <= clean.size())
					{
						const size_t slash = clean.find('/', start);
						const std::string part =
							clean.substr(start, slash == std::string::npos ? std::string::npos : slash - start);
						if (!part.empty())
							encoded += "/" + PercentEncode(part);
						if (slash == std::string::npos)
							break;
						start = slash + 1;
					}
					base = encoded;
				}
			}
			const std::string self_href = base == "/" ? "/" : base + "/";

			std::string body = "<?xml version=\"1.0\" encoding=\"utf-8\"?><d:multistatus xmlns:d=\"DAV:\">";

			if (target.empty())
			{
				// Virtual root: one collection per shared folder.
				body += PropEntry(self_href, true, 0, std::time(nullptr));
				if (depth_one)
				{
					for (const SharedRoot& root : roots)
						body += PropEntry("/" + PercentEncode(root.name) + "/", true, 0, std::time(nullptr));
				}
			}
			else
			{
				std::error_code ec;
				const auto size = is_dir ? 0 : static_cast<long long>(fs::file_size(target, ec));
				const auto write_time = fs::last_write_time(target, ec);
				const std::time_t modified = ec ? std::time(nullptr) : ToTimeT(write_time);
				body += PropEntry(self_href, is_dir, size, modified);
				if (is_dir && depth_one)
				{
					std::error_code list_ec;
					std::vector<fs::directory_entry> entries;
					for (const auto& entry : fs::directory_iterator(target, list_ec))
						entries.push_back(entry);
					std::sort(entries.begin(), entries.end(), [](const auto& a, const auto& b) {
						return ToUTF8(a.path().filename()) < ToUTF8(b.path().filename());
					});
					for (const auto& entry : entries)
					{
						std::error_code item_ec;
						const bool child_dir = entry.is_directory(item_ec);
						const std::string name = ToUTF8(entry.path().filename());
						const auto child_size =
							child_dir ? 0 : static_cast<long long>(fs::file_size(entry.path(), item_ec));
						const auto child_time = fs::last_write_time(entry.path(), item_ec);
						const std::time_t child_modified = item_ec ? modified : ToTimeT(child_time);
						body += PropEntry(self_href + PercentEncode(name) + (child_dir ? "/" : ""), child_dir,
							child_size, child_modified);
					}
				}
			}
			body += "</d:multistatus>";

			std::string head = "HTTP/1.1 207 Multi-Status\r\nContent-Type: application/xml; charset=utf-8\r\n"
							   "Content-Length: " +
							   std::to_string(body.size()) + "\r\nConnection: close\r\n\r\n";
			SendText(sock, head + body);
		}

		void HandleGet(int sock, const std::string& decoded_path, bool head_only, const std::string& range)
		{
			fs::path target;
			bool is_dir = false;
			std::vector<SharedRoot> roots;
			std::string error;
			if (!Resolve(decoded_path, target, is_dir, roots, error))
			{
				SendStatus(sock, 404, "Not Found", error);
				return;
			}
			if (target.empty() || is_dir)
			{
				SendStatus(sock, 405, "Method Not Allowed", "this is a folder");
				return;
			}

			std::FILE* file = nullptr;
#ifdef _WIN32
			file = _wfopen(target.c_str(), L"rb");
#else
			file = std::fopen(target.c_str(), "rb");
#endif
			if (!file)
			{
				SendStatus(sock, 404, "Not Found", "cannot open the file");
				return;
			}

			std::error_code ec;
			const auto total = static_cast<long long>(fs::file_size(target, ec));
			long long first = 0;
			long long last = (ec || total <= 0) ? 0 : total - 1;
			bool partial = false;

			if (!range.empty() && range.rfind("bytes=", 0) == 0 && !ec && total > 0)
			{
				const std::string spec = range.substr(6);
				const size_t dash = spec.find('-');
				if (dash == std::string::npos)
				{
					std::fclose(file);
					SendStatus(sock, 416, "Range Not Satisfiable");
					return;
				}
				const std::string first_text = spec.substr(0, dash);
				const std::string last_text = spec.substr(dash + 1);
				long long a = -1, b = -1;
				if (!first_text.empty())
					a = std::strtoll(first_text.c_str(), nullptr, 10);
				if (!last_text.empty())
					b = std::strtoll(last_text.c_str(), nullptr, 10);
				if (first_text.empty())
				{
					// bytes=-N : the last N bytes.
					if (b < 0)
					{
						std::fclose(file);
						SendStatus(sock, 416, "Range Not Satisfiable");
						return;
					}
					first = (std::max)(0LL, total - b);
					last = total - 1;
				}
				else
				{
					first = a;
					last = b < 0 ? total - 1 : (std::min)(b, total - 1);
				}
				if (first < 0 || first >= total || last < first)
				{
					std::fclose(file);
					std::string head = "HTTP/1.1 416 Range Not Satisfiable\r\nContent-Range: bytes */" +
									   std::to_string(total) + "\r\nContent-Length: 0\r\nConnection: close\r\n\r\n";
					SendText(sock, head);
					return;
				}
				partial = true;
			}

			const long long length = last - first + 1;
			std::string head = partial ? "HTTP/1.1 206 Partial Content\r\n" : "HTTP/1.1 200 OK\r\n";
			head += "Content-Type: application/octet-stream\r\nAccept-Ranges: bytes\r\n";
			if (partial)
				head += "Content-Range: bytes " + std::to_string(first) + "-" + std::to_string(last) + "/" +
						std::to_string(total) + "\r\n";
			head += "Content-Length: " + std::to_string(length) + "\r\nConnection: close\r\n\r\n";
			if (!SendText(sock, head))
			{
				std::fclose(file);
				return;
			}
			if (head_only)
			{
				std::fclose(file);
				return;
			}

#ifdef _WIN32
			_fseeki64(file, first, SEEK_SET);
#else
			fseeko(file, static_cast<off_t>(first), SEEK_SET);
#endif
			std::vector<char> buffer(1 << 16);
			long long left = length;
			while (left > 0)
			{
				const size_t want =
					static_cast<size_t>((std::min)(left, static_cast<long long>(buffer.size())));
				const size_t got = std::fread(buffer.data(), 1, want, file);
				if (got == 0)
					break;
				if (!SendAll(sock, buffer.data(), got))
					break;
				left -= static_cast<long long>(got);
			}
			std::fclose(file);
		}

		void ServeConnection(int sock)
		{
			// Timeouts so a peer that connects and stalls cannot hold a thread forever.
#ifdef _WIN32
			const DWORD timeout_ms = 15000;
			setsockopt(sock, SOL_SOCKET, SO_RCVTIMEO, reinterpret_cast<const char*>(&timeout_ms), sizeof(timeout_ms));
			setsockopt(sock, SOL_SOCKET, SO_SNDTIMEO, reinterpret_cast<const char*>(&timeout_ms), sizeof(timeout_ms));
#else
			const timeval timeout{15, 0};
			setsockopt(sock, SOL_SOCKET, SO_RCVTIMEO, &timeout, sizeof(timeout));
			setsockopt(sock, SOL_SOCKET, SO_SNDTIMEO, &timeout, sizeof(timeout));
#endif
			std::string request;
			char buffer[4096];
			while (request.find("\r\n\r\n") == std::string::npos && request.size() < 16384)
			{
				const int n = static_cast<int>(recv(sock, buffer, sizeof(buffer), 0));
				if (n <= 0)
					return;
				request.append(buffer, static_cast<size_t>(n));
			}
			const size_t line_end = request.find("\r\n");
			if (line_end == std::string::npos)
				return;
			const std::string line = request.substr(0, line_end);
			const size_t sp1 = line.find(' ');
			const size_t sp2 = line.rfind(' ');
			if (sp1 == std::string::npos || sp2 == std::string::npos || sp2 <= sp1)
			{
				SendStatus(sock, 400, "Bad Request");
				return;
			}
			const std::string method = line.substr(0, sp1);
			std::string raw_path = line.substr(sp1 + 1, sp2 - sp1 - 1);
			const size_t query = raw_path.find('?');
			if (query != std::string::npos)
				raw_path.erase(query);
			const std::string decoded = PercentDecode(raw_path);

			std::string range;
			std::string depth;
			size_t pos = line_end + 2;
			while (pos < request.size())
			{
				const size_t end = request.find("\r\n", pos);
				if (end == std::string::npos || end == pos)
					break;
				const std::string header = request.substr(pos, end - pos);
				const size_t colon = header.find(':');
				if (colon != std::string::npos)
				{
					std::string key = header.substr(0, colon);
					std::transform(key.begin(), key.end(), key.begin(),
						[](unsigned char c) { return static_cast<char>(std::tolower(c)); });
					std::string value = header.substr(colon + 1);
					value.erase(0, value.find_first_not_of(" \t"));
					value.erase(value.find_last_not_of(" \t") + 1);
					if (key == "range")
						range = value;
					else if (key == "depth")
						depth = value;
				}
				pos = end + 2;
			}

			if (method == "OPTIONS")
			{
				SendText(sock, "HTTP/1.1 200 OK\r\nDAV: 1\r\nAllow: OPTIONS, GET, HEAD, PROPFIND\r\n"
							   "MS-Author-Via: DAV\r\nContent-Length: 0\r\nConnection: close\r\n\r\n");
			}
			else if (method == "PROPFIND")
			{
				HandlePropfind(sock, decoded, depth != "0");
			}
			else if (method == "GET")
			{
				HandleGet(sock, decoded, false, range);
			}
			else if (method == "HEAD")
			{
				HandleGet(sock, decoded, true, range);
			}
			else
			{
				SendStatus(sock, 405, "Method Not Allowed");
			}
		}

		void CloseSocket(int sock)
		{
#ifdef _WIN32
			closesocket(sock);
#else
			::close(sock);
#endif
		}

		std::string LocalHostName()
		{
			char name[128] = {};
			if (gethostname(name, sizeof(name) - 1) != 0)
				return "Litsx2";
			std::string out;
			for (const char c : std::string_view(name))
			{
				if (c == '\0')
					break;
				const unsigned char u = static_cast<unsigned char>(c);
				out.push_back((std::isalnum(u) || c == '-' || c == '.') ? c : '_');
			}
			return out.empty() ? "Litsx2" : out;
		}

		void AcceptLoop()
		{
			while (s.running.load())
			{
				sockaddr_in from{};
#ifdef _WIN32
				int from_size = sizeof(from);
#else
				socklen_t from_size = sizeof(from);
#endif
				const int client = accept(s.listen_sock, reinterpret_cast<sockaddr*>(&from), &from_size);
				if (client < 0)
					continue;
				std::thread([client]() {
					ServeConnection(client);
					CloseSocket(client);
				}).detach();
			}
		}

		void BeaconLoop()
		{
			int sock = socket(AF_INET, SOCK_DGRAM, IPPROTO_UDP);
			if (sock < 0)
				return;
			int broadcast = 1;
			setsockopt(sock, SOL_SOCKET, SO_BROADCAST, reinterpret_cast<const char*>(&broadcast), sizeof(broadcast));
			sockaddr_in target{};
			target.sin_family = AF_INET;
			target.sin_port = htons(BEACON_PORT);
			target.sin_addr.s_addr = htonl(INADDR_BROADCAST);
			const std::string message = std::string(BEACON_TAG) + " " + std::to_string(s.port) + " " + LocalHostName() + "\n";
			while (s.running.load())
			{
				sendto(sock, message.data(), static_cast<int>(message.size()), 0,
					reinterpret_cast<const sockaddr*>(&target), sizeof(target));
				for (int i = 0; i < BEACON_INTERVAL_SECONDS * 10 && s.running.load(); ++i)
					std::this_thread::sleep_for(std::chrono::milliseconds(100));
			}
			CloseSocket(sock);
		}

		void StopLocked()
		{
			if (!s.running.exchange(false))
				return;
			if (s.accept_thread.joinable())
				s.accept_thread.join();
			if (s.listen_sock >= 0)
			{
				CloseSocket(s.listen_sock);
				s.listen_sock = -1;
			}
			if (s.beacon_thread.joinable())
				s.beacon_thread.join();
#ifdef _WIN32
			if (s.wsa_started)
			{
				WSACleanup();
				s.wsa_started = false;
			}
#endif
			s.port = 0;
		}

		bool StartLocked(int port)
		{
#ifdef _WIN32
			WSADATA data{};
			if (WSAStartup(MAKEWORD(2, 2), &data) != 0)
				return false;
			s.wsa_started = true;
#endif
			const int listen_sock = socket(AF_INET, SOCK_STREAM, IPPROTO_TCP);
			if (listen_sock < 0)
			{
				StopLocked();
				return false;
			}
			const int reuse = 1;
			setsockopt(listen_sock, SOL_SOCKET, SO_REUSEADDR, reinterpret_cast<const char*>(&reuse), sizeof(reuse));
			// The accept loop stops when the setting is turned off, so accept() must not block forever.
#ifdef _WIN32
			const DWORD accept_timeout = 300;
			setsockopt(listen_sock, SOL_SOCKET, SO_RCVTIMEO, reinterpret_cast<const char*>(&accept_timeout),
				sizeof(accept_timeout));
#else
			const timeval accept_timeout{0, 300000};
			setsockopt(listen_sock, SOL_SOCKET, SO_RCVTIMEO, &accept_timeout, sizeof(accept_timeout));
#endif

			sockaddr_in local{};
			local.sin_family = AF_INET;
			local.sin_addr.s_addr = htonl(INADDR_ANY);
			local.sin_port = htons(static_cast<u16>(port));
			if (bind(listen_sock, reinterpret_cast<const sockaddr*>(&local), sizeof(local)) != 0)
			{
				CloseSocket(listen_sock);
				StopLocked();
				return false;
			}
			if (listen(listen_sock, 8) != 0)
			{
				CloseSocket(listen_sock);
				StopLocked();
				return false;
			}

			s.listen_sock = listen_sock;
			s.port = static_cast<u16>(port);
			s.running.store(true);
			s.accept_thread = std::thread(AcceptLoop);
			s.beacon_thread = std::thread(BeaconLoop);
			return true;
		}
	} // namespace

	void ApplySettings()
	{
		std::lock_guard lock(s_lifecycle_mutex);
		const bool wanted = Host::GetBaseBoolSettingValue(SETTINGS_SECTION, "Enabled", false);
		const int port = std::clamp(Host::GetBaseIntSettingValue(SETTINGS_SECTION, "Port", DEFAULT_HTTP_PORT), 1024, 65535);

		if (!wanted)
		{
			if (s.running.load())
			{
				StopLocked();
				Console.WriteLn("NetShare: stopped");
			}
			return;
		}
		if (s.running.load() && s.port == static_cast<u16>(port))
			return;

		if (s.running.load())
			StopLocked();

		if (!StartLocked(port))
		{
			Console.Error("NetShare: failed to listen on TCP port %d", port);
			return;
		}
		Console.WriteLn("NetShare: sharing %zu game folder(s) on HTTP port %d", GetRoots().size(), port);
	}

	bool IsRunning()
	{
		return s.running.load();
	}

	u16 GetPort()
	{
		return s.running.load() ? s.port : 0;
	}
} // namespace NetShare
