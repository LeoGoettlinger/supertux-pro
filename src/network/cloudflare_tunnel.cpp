//  SuperTux
//  Copyright (C) 2026 SuperTux Development Team
//
//  This program is free software: you can redistribute it and/or modify
//  it under the terms of the GNU General Public License as published by
//  the Free Software Foundation, either version 3 of the License, or
//  (at your option) any later version.
//
//  This program is distributed in the hope that it will be useful,
//  but WITHOUT ANY WARRANTY; without even the implied warranty of
//  MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the
//  GNU General Public License for more details.
//
//  You should have received a copy of the GNU General Public License
//  along with this program.  If not, see <http://www.gnu.org/licenses/>.

#include "network/cloudflare_tunnel.hpp"

#include <algorithm>
#include <array>
#include <cctype>
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <iomanip>
#include <sstream>

#if __has_include(<config.h>)
#  include <config.h>
#endif

#ifdef HAVE_CURL
#  include <curl/curl.h>
#endif

#ifdef _WIN32
#  ifndef WIN32_LEAN_AND_MEAN
#    define WIN32_LEAN_AND_MEAN
#  endif
#  include <winsock2.h>
#  include <ws2tcpip.h>
#  include <windows.h>
#else
#  include <arpa/inet.h>
#  include <errno.h>
#  include <fcntl.h>
#  include <netdb.h>
#  include <netinet/in.h>
#  include <netinet/tcp.h>
#  include <signal.h>
#  include <sys/socket.h>
#  include <sys/stat.h>
#  include <sys/types.h>
#  include <sys/wait.h>
#  include <unistd.h>
#  ifdef __APPLE__
#    include <mach-o/dyld.h>
#  endif
#endif

namespace {

uint64_t now_ms()
{
  using namespace std::chrono;
  return static_cast<uint64_t>(
    duration_cast<milliseconds>(steady_clock::now().time_since_epoch()).count());
}

std::string trim_str(const std::string& s)
{
  size_t b = 0;
  while (b < s.size() && std::isspace(static_cast<unsigned char>(s[b])))
    ++b;
  size_t e = s.size();
  while (e > b && std::isspace(static_cast<unsigned char>(s[e - 1])))
    --e;
  return s.substr(b, e - b);
}

std::string hex_encode(const std::vector<uint8_t>& bytes)
{
  static constexpr char HEX[17] = "0123456789abcdef";
  std::string out;
  out.resize(bytes.size() * 2);
  for (size_t i = 0; i < bytes.size(); ++i)
  {
    out[i * 2] = HEX[(bytes[i] >> 4U) & 0x0FU];
    out[i * 2 + 1] = HEX[bytes[i] & 0x0FU];
  }
  return out;
}

int hex_nibble(char c)
{
  if (c >= '0' && c <= '9') return c - '0';
  if (c >= 'a' && c <= 'f') return 10 + (c - 'a');
  if (c >= 'A' && c <= 'F') return 10 + (c - 'A');
  return -1;
}

std::vector<uint8_t> hex_decode(const std::string& hex)
{
  std::vector<uint8_t> out;
  if ((hex.size() % 2) != 0)
    return out;
  out.reserve(hex.size() / 2);
  for (size_t i = 0; i < hex.size(); i += 2)
  {
    int hi = hex_nibble(hex[i]);
    int lo = hex_nibble(hex[i + 1]);
    if (hi < 0 || lo < 0)
      return {};
    out.push_back(static_cast<uint8_t>((hi << 4) | lo));
  }
  return out;
}

std::string get_current_executable_dir()
{
#ifdef _WIN32
  char buf[MAX_PATH] = {};
  DWORD len = GetModuleFileNameA(nullptr, buf, MAX_PATH);
  if (len > 0 && len < MAX_PATH)
  {
    return std::filesystem::path(buf).parent_path().string();
  }
#elif defined(__APPLE__)
  char buf[2048] = {};
  uint32_t size = sizeof(buf);
  if (_NSGetExecutablePath(buf, &size) == 0)
  {
    std::error_code ec;
    auto p = std::filesystem::weakly_canonical(buf, ec);
    return p.parent_path().string();
  }
#else
  char buf[2048] = {};
  ssize_t len = ::readlink("/proc/self/exe", buf, sizeof(buf) - 1);
  if (len > 0)
  {
    buf[len] = '\0';
    return std::filesystem::path(buf).parent_path().string();
  }
#endif
  return "";
}

#ifdef _WIN32
void ensure_winsock_tcp()
{
  static bool s_inited = false;
  if (!s_inited)
  {
    WSADATA wsa;
    WSAStartup(MAKEWORD(2, 2), &wsa);
    s_inited = true;
  }
}

void close_tcp_socket(uintptr_t s)
{
  if (s != static_cast<uintptr_t>(INVALID_SOCKET))
    ::closesocket(static_cast<SOCKET>(s));
}
#else
constexpr uintptr_t INVALID_TCP_SOCK = ~static_cast<uintptr_t>(0);

void close_tcp_socket(uintptr_t s)
{
  if (s != INVALID_TCP_SOCK)
    ::close(static_cast<int>(s));
}
#endif

#ifdef HAVE_CURL
size_t curl_string_write_cb(void* contents, size_t size, size_t nmemb, void* userp)
{
  size_t total = size * nmemb;
  auto* str = static_cast<std::string*>(userp);
  str->append(static_cast<const char*>(contents), total);
  return total;
}

bool download_file_via_curl(const std::string& url, const std::filesystem::path& dest)
{
  CURL* curl = curl_easy_init();
  if (!curl)
    return false;

  std::string data;
  curl_easy_setopt(curl, CURLOPT_URL, url.c_str());
  curl_easy_setopt(curl, CURLOPT_FOLLOWLOCATION, 1L);
  curl_easy_setopt(curl, CURLOPT_WRITEFUNCTION, &curl_string_write_cb);
  curl_easy_setopt(curl, CURLOPT_WRITEDATA, &data);
  curl_easy_setopt(curl, CURLOPT_USERAGENT, "SuperTux-P2P/1.0");
  curl_easy_setopt(curl, CURLOPT_CONNECTTIMEOUT, 15L);
  curl_easy_setopt(curl, CURLOPT_TIMEOUT, 120L);
  CURLcode res = curl_easy_perform(curl);
  long code = 0;
  curl_easy_getinfo(curl, CURLINFO_RESPONSE_CODE, &code);
  curl_easy_cleanup(curl);

  if (res != CURLE_OK || code != 200 || data.size() < 1024 * 100)
    return false;

  std::error_code ec;
  std::filesystem::create_directories(dest.parent_path(), ec);
  std::ofstream out(dest, std::ios::binary);
  if (!out)
    return false;
  out.write(data.data(), static_cast<std::streamsize>(data.size()));
  out.close();
#ifndef _WIN32
  ::chmod(dest.c_str(), 0755);
#endif
  return true;
}
#endif

bool direct_http_post_socket(const std::string& host, uint16_t port, const std::string& path,
                             const std::string& body, std::string& out_response)
{
#ifdef _WIN32
  ensure_winsock_tcp();
  SOCKET sock = ::socket(AF_INET, SOCK_STREAM, IPPROTO_TCP);
  if (sock == INVALID_SOCKET)
    return false;
  BOOL nodelay = TRUE;
  ::setsockopt(sock, IPPROTO_TCP, TCP_NODELAY, reinterpret_cast<const char*>(&nodelay), sizeof(nodelay));
  DWORD timeout_ms = 4000;
  ::setsockopt(sock, SOL_SOCKET, SO_RCVTIMEO, reinterpret_cast<const char*>(&timeout_ms), sizeof(timeout_ms));
  ::setsockopt(sock, SOL_SOCKET, SO_SNDTIMEO, reinterpret_cast<const char*>(&timeout_ms), sizeof(timeout_ms));
#else
  int sock = ::socket(AF_INET, SOCK_STREAM, 0);
  if (sock < 0)
    return false;
  int nodelay = 1;
  ::setsockopt(sock, IPPROTO_TCP, TCP_NODELAY, &nodelay, sizeof(nodelay));
  timeval tv{};
  tv.tv_sec = 4;
  tv.tv_usec = 0;
  ::setsockopt(sock, SOL_SOCKET, SO_RCVTIMEO, &tv, sizeof(tv));
  ::setsockopt(sock, SOL_SOCKET, SO_SNDTIMEO, &tv, sizeof(tv));
#endif

  sockaddr_in addr{};
  addr.sin_family = AF_INET;
  addr.sin_port = htons(port);
  if (::inet_pton(AF_INET, host.c_str(), &addr.sin_addr) != 1)
  {
    addrinfo hints{};
    hints.ai_family = AF_INET;
    hints.ai_socktype = SOCK_STREAM;
    addrinfo* res = nullptr;
    if (::getaddrinfo(host.c_str(), nullptr, &hints, &res) != 0 || !res)
    {
      close_tcp_socket(static_cast<uintptr_t>(sock));
      return false;
    }
    addr.sin_addr = reinterpret_cast<sockaddr_in*>(res->ai_addr)->sin_addr;
    ::freeaddrinfo(res);
  }

  if (::connect(sock, reinterpret_cast<const sockaddr*>(&addr), sizeof(addr)) != 0)
  {
    close_tcp_socket(static_cast<uintptr_t>(sock));
    return false;
  }

  std::ostringstream req;
  req << "POST " << path << " HTTP/1.1\r\n"
      << "Host: " << host << ":" << port << "\r\n"
      << "Content-Type: text/plain\r\n"
      << "Content-Length: " << body.size() << "\r\n"
      << "Connection: close\r\n\r\n"
      << body;
  std::string req_str = req.str();

  size_t total_sent = 0;
  while (total_sent < req_str.size())
  {
#ifdef _WIN32
    int sent = ::send(sock, req_str.data() + total_sent, static_cast<int>(req_str.size() - total_sent), 0);
#else
    ssize_t sent = ::send(sock, req_str.data() + total_sent, req_str.size() - total_sent, 0);
#endif
    if (sent <= 0)
    {
      close_tcp_socket(static_cast<uintptr_t>(sock));
      return false;
    }
    total_sent += static_cast<size_t>(sent);
  }

  std::string raw;
  std::array<char, 4096> buf{};
  for (;;)
  {
#ifdef _WIN32
    int got = ::recv(sock, buf.data(), static_cast<int>(buf.size()), 0);
#else
    ssize_t got = ::recv(sock, buf.data(), buf.size(), 0);
#endif
    if (got <= 0)
      break;
    raw.append(buf.data(), static_cast<size_t>(got));
  }
  close_tcp_socket(static_cast<uintptr_t>(sock));

  size_t hdr_end = raw.find("\r\n\r\n");
  if (hdr_end == std::string::npos)
    return false;
  if (raw.find("200") == std::string::npos)
    return false;

  out_response = raw.substr(hdr_end + 4);
  return true;
}

} // namespace

// ============================================================================
// CloudflareTunnelHelper
// ============================================================================

std::string
CloudflareTunnelHelper::extract_slug_from_output(const std::string& log_text)
{
  const std::string suffix = ".trycloudflare.com";
  size_t pos = log_text.find(suffix);
  while (pos != std::string::npos)
  {
    size_t start = pos;
    while (start > 0)
    {
      char c = log_text[start - 1];
      if (std::isalnum(static_cast<unsigned char>(c)) || c == '-')
        --start;
      else
        break;
    }
    if (start < pos)
    {
      std::string candidate = log_text.substr(start, pos - start);
      std::string lower = candidate;
      for (char& ch : lower)
        ch = static_cast<char>(std::tolower(static_cast<unsigned char>(ch)));
      // Ignore api.trycloudflare.com or empty strings
      if (lower != "api" && lower.size() >= 3)
        return lower;
    }
    pos = log_text.find(suffix, pos + suffix.size());
  }
  return "";
}

std::string
CloudflareTunnelHelper::normalize_slug(const std::string& user_input)
{
  std::string s = trim_str(user_input);
  if (s.empty())
    return "";

  // Strip scheme if user pasted full URL
  for (const char* prefix : { "https://", "http://" })
  {
    size_t plen = std::strlen(prefix);
    if (s.size() >= plen)
    {
      std::string head = s.substr(0, plen);
      for (char& ch : head)
        ch = static_cast<char>(std::tolower(static_cast<unsigned char>(ch)));
      if (head == prefix)
      {
        s = s.substr(plen);
        break;
      }
    }
  }

  // Strip path/trailing slash
  size_t slash = s.find('/');
  if (slash != std::string::npos)
    s = s.substr(0, slash);

  // If it's a direct localhost / IP:port test address, preserve it
  if (s.find(':') != std::string::npos || s.find("127.0.0.1") == 0 || s.find("localhost") == 0)
    return s;

  // Strip ".trycloudflare.com" if present
  std::string lower = s;
  for (char& ch : lower)
    ch = static_cast<char>(std::tolower(static_cast<unsigned char>(ch)));

  const std::string suffix = ".trycloudflare.com";
  if (lower.size() > suffix.size() &&
      lower.compare(lower.size() - suffix.size(), suffix.size(), suffix) == 0)
  {
    lower = lower.substr(0, lower.size() - suffix.size());
  }

  // Keep only valid hostname slug characters [a-z0-9-]
  std::string clean;
  clean.reserve(lower.size());
  for (char c : lower)
  {
    if ((c >= 'a' && c <= 'z') || (c >= '0' && c <= '9') || c == '-')
      clean.push_back(c);
  }
  return clean;
}

std::string
CloudflareTunnelHelper::build_base_url(const std::string& user_input)
{
  std::string norm = normalize_slug(user_input);
  if (norm.empty())
    return "";

  // Allow direct local HTTP testing (e.g. "127.0.0.1:27888" or "localhost:27888")
  if (norm.find(':') != std::string::npos || norm == "127.0.0.1" || norm == "localhost")
  {
    return "http://" + norm;
  }

  return "https://" + norm + ".trycloudflare.com";
}

std::string
CloudflareTunnelHelper::generate_4digit_pin(uint32_t seed)
{
  uint32_t mixed = (seed * 1664525U + 1013904223U) ^ (seed >> 11U);
  uint32_t num = mixed % 10000U;
  std::ostringstream ss;
  ss << std::setw(4) << std::setfill('0') << num;
  return ss.str();
}

std::string
CloudflareTunnelHelper::find_cloudflared_binary(const std::string& exe_dir_hint,
                                                const std::string& user_dir_hint)
{
#ifdef _WIN32
  const std::string bin_name = "cloudflared.exe";
#else
  const std::string bin_name = "cloudflared";
#endif

  std::vector<std::filesystem::path> candidates;
  std::string exe_dir = exe_dir_hint.empty() ? get_current_executable_dir() : exe_dir_hint;
  if (!exe_dir.empty())
  {
    std::filesystem::path ep(exe_dir);
    candidates.push_back(ep / bin_name);
    candidates.push_back(ep.parent_path() / "bin" / bin_name);
    candidates.push_back(ep.parent_path() / "games" / bin_name);
    candidates.push_back(ep.parent_path() / "MacOS" / bin_name);
    candidates.push_back(ep.parent_path() / "Resources" / "bin" / bin_name);
  }

  if (!user_dir_hint.empty())
  {
    candidates.push_back(std::filesystem::path(user_dir_hint) / "bin" / bin_name);
    candidates.push_back(std::filesystem::path(user_dir_hint) / bin_name);
  }

#ifndef _WIN32
  candidates.push_back("/app/bin/cloudflared");
  candidates.push_back("/app/games/cloudflared");
  candidates.push_back("/usr/games/cloudflared");
  candidates.push_back("/usr/bin/cloudflared");
  candidates.push_back("/usr/local/bin/cloudflared");
  candidates.push_back("/opt/homebrew/bin/cloudflared");
#endif

  std::error_code ec;
  for (const auto& p : candidates)
  {
    if (!p.empty() && std::filesystem::exists(p, ec) && std::filesystem::is_regular_file(p, ec))
    {
      return p.string();
    }
  }

  // Check system PATH
  if (const char* path_env = std::getenv("PATH"))
  {
#ifdef _WIN32
    const char sep = ';';
#else
    const char sep = ':';
#endif
    std::stringstream ss(path_env);
    std::string dir;
    while (std::getline(ss, dir, sep))
    {
      if (dir.empty())
        continue;
      std::filesystem::path p = std::filesystem::path(dir) / bin_name;
      if (std::filesystem::exists(p, ec) && std::filesystem::is_regular_file(p, ec))
        return p.string();
    }
  }

#ifdef HAVE_CURL
  // Automatic self-healing fallback: download official standalone binary into userdir if not bundled
  if (!user_dir_hint.empty())
  {
    std::filesystem::path target = std::filesystem::path(user_dir_hint) / "bin" / bin_name;
#  if defined(_WIN32)
#    if defined(_M_IX86) || defined(__i386__)
    const std::string dl_url = "https://github.com/cloudflare/cloudflared/releases/latest/download/cloudflared-windows-386.exe";
#    else
    const std::string dl_url = "https://github.com/cloudflare/cloudflared/releases/latest/download/cloudflared-windows-amd64.exe";
#    endif
    if (download_file_via_curl(dl_url, target))
      return target.string();
#  elif defined(__linux__)
#    if defined(__aarch64__)
    const std::string dl_url = "https://github.com/cloudflare/cloudflared/releases/latest/download/cloudflared-linux-arm64";
#    elif defined(__i386__)
    const std::string dl_url = "https://github.com/cloudflare/cloudflared/releases/latest/download/cloudflared-linux-386";
#    else
    const std::string dl_url = "https://github.com/cloudflare/cloudflared/releases/latest/download/cloudflared-linux-amd64";
#    endif
    if (download_file_via_curl(dl_url, target))
      return target.string();
#  endif
  }
#endif

  return "";
}

// ============================================================================
// CloudflaredProcess
// ============================================================================

CloudflaredProcess::CloudflaredProcess() :
  m_mutex(),
  m_status(Status::STOPPED),
  m_slug(),
  m_full_url(),
  m_error_message(),
  m_stop_requested(false),
  m_worker(),
#ifdef _WIN32
  m_process_handle(nullptr)
#else
  m_child_pid(-1)
#endif
{
}

CloudflaredProcess::~CloudflaredProcess()
{
  stop();
}

bool
CloudflaredProcess::start(uint16_t local_http_port,
                          const std::string& exe_dir_hint,
                          const std::string& user_dir_hint)
{
  stop();
  {
    std::lock_guard<std::mutex> lock(m_mutex);
    m_status = Status::STARTING;
    m_slug.clear();
    m_full_url.clear();
    m_error_message.clear();
  }
  m_stop_requested.store(false);
  m_worker = std::thread(&CloudflaredProcess::worker_run, this, local_http_port, exe_dir_hint, user_dir_hint);
  return true;
}

void
CloudflaredProcess::stop()
{
  m_stop_requested.store(true);

#ifdef _WIN32
  {
    std::lock_guard<std::mutex> lock(m_mutex);
    if (m_process_handle != nullptr)
    {
      TerminateProcess(static_cast<HANDLE>(m_process_handle), 0);
      CloseHandle(static_cast<HANDLE>(m_process_handle));
      m_process_handle = nullptr;
    }
  }
#else
  {
    std::lock_guard<std::mutex> lock(m_mutex);
    if (m_child_pid > 0)
    {
      ::kill(m_child_pid, SIGTERM);
    }
  }
#endif

  if (m_worker.joinable())
    m_worker.join();

  std::lock_guard<std::mutex> lock(m_mutex);
  m_status = Status::STOPPED;
}

CloudflaredProcess::Status
CloudflaredProcess::get_status() const
{
  std::lock_guard<std::mutex> lock(m_mutex);
  return m_status;
}

std::string
CloudflaredProcess::get_slug() const
{
  std::lock_guard<std::mutex> lock(m_mutex);
  return m_slug;
}

std::string
CloudflaredProcess::get_full_url() const
{
  std::lock_guard<std::mutex> lock(m_mutex);
  return m_full_url;
}

std::string
CloudflaredProcess::get_error_message() const
{
  std::lock_guard<std::mutex> lock(m_mutex);
  return m_error_message;
}

void
CloudflaredProcess::worker_run(uint16_t local_http_port, std::string exe_dir_hint, std::string user_dir_hint)
{
  std::string bin = CloudflareTunnelHelper::find_cloudflared_binary(exe_dir_hint, user_dir_hint);
  if (bin.empty())
  {
    std::lock_guard<std::mutex> lock(m_mutex);
    m_status = Status::FAILED;
    m_error_message = "cloudflared binary not found (bundled in release packages).";
    return;
  }

  std::string target_url = "http://127.0.0.1:" + std::to_string(local_http_port);

#ifdef _WIN32
  SECURITY_ATTRIBUTES sa{};
  sa.nLength = sizeof(sa);
  sa.bInheritHandle = TRUE;
  sa.lpSecurityDescriptor = nullptr;

  HANDLE read_pipe = nullptr;
  HANDLE write_pipe = nullptr;
  if (!CreatePipe(&read_pipe, &write_pipe, &sa, 0))
  {
    std::lock_guard<std::mutex> lock(m_mutex);
    m_status = Status::FAILED;
    m_error_message = "Failed to create output pipe for cloudflared.";
    return;
  }
  SetHandleInformation(read_pipe, HANDLE_FLAG_INHERIT, 0);

  STARTUPINFOA si{};
  si.cb = sizeof(si);
  si.dwFlags = STARTF_USESTDHANDLES | STARTF_USESHOWWINDOW;
  si.wShowWindow = SW_HIDE;
  si.hStdOutput = write_pipe;
  si.hStdError = write_pipe;
  si.hStdInput = GetStdHandle(STD_INPUT_HANDLE);

  PROCESS_INFORMATION pi{};
  std::string cmdline = "\"" + bin + "\" tunnel --no-autoupdate --url " + target_url;
  std::vector<char> mutable_cmd(cmdline.begin(), cmdline.end());
  mutable_cmd.push_back('\0');

  BOOL ok = CreateProcessA(nullptr, mutable_cmd.data(), nullptr, nullptr, TRUE,
                           CREATE_NO_WINDOW, nullptr, nullptr, &si, &pi);
  CloseHandle(write_pipe);

  if (!ok)
  {
    CloseHandle(read_pipe);
    std::lock_guard<std::mutex> lock(m_mutex);
    m_status = Status::FAILED;
    m_error_message = "Failed to launch cloudflared process.";
    return;
  }

  CloseHandle(pi.hThread);
  HANDLE proc_copy = nullptr;
  if (!DuplicateHandle(GetCurrentProcess(), pi.hProcess,
                       GetCurrentProcess(), &proc_copy,
                       0, FALSE, DUPLICATE_SAME_ACCESS))
  {
    proc_copy = nullptr;
  }
  {
    std::lock_guard<std::mutex> lock(m_mutex);
    m_process_handle = pi.hProcess;
  }

  std::string accumulated;
  std::array<char, 512> chunk{};
  while (!m_stop_requested.load())
  {
    DWORD avail = 0;
    if (PeekNamedPipe(read_pipe, nullptr, 0, nullptr, &avail, nullptr) && avail > 0)
    {
      DWORD got = 0;
      if (ReadFile(read_pipe, chunk.data(), static_cast<DWORD>(chunk.size()), &got, nullptr) && got > 0)
      {
        accumulated.append(chunk.data(), got);
        std::string slug = CloudflareTunnelHelper::extract_slug_from_output(accumulated);
        if (!slug.empty())
        {
          std::lock_guard<std::mutex> lock(m_mutex);
          if (m_slug.empty())
          {
            m_slug = slug;
            m_full_url = "https://" + slug + ".trycloudflare.com";
            m_status = Status::READY;
          }
        }
        if (accumulated.size() > 16384)
          accumulated.erase(0, 8192);
      }
    }
    else if (proc_copy != nullptr)
    {
      DWORD wait_res = WaitForSingleObject(proc_copy, 50);
      if (wait_res == WAIT_OBJECT_0)
        break;
    }
    else
    {
      Sleep(50);
    }
  }

  if (proc_copy != nullptr)
    CloseHandle(proc_copy);
  CloseHandle(read_pipe);
  {
    std::lock_guard<std::mutex> lock(m_mutex);
    if (m_process_handle != nullptr)
    {
      TerminateProcess(static_cast<HANDLE>(m_process_handle), 0);
      CloseHandle(static_cast<HANDLE>(m_process_handle));
      m_process_handle = nullptr;
    }
    if (!m_stop_requested.load() && m_status != Status::READY)
    {
      m_status = Status::FAILED;
      m_error_message = "cloudflared exited before assigning a TryCloudflare URL.";
    }
  }
#else
  int pipefd[2] = { -1, -1 };
  if (::pipe(pipefd) != 0)
  {
    std::lock_guard<std::mutex> lock(m_mutex);
    m_status = Status::FAILED;
    m_error_message = "Failed to create pipe for cloudflared.";
    return;
  }

  pid_t pid = ::fork();
  if (pid < 0)
  {
    ::close(pipefd[0]);
    ::close(pipefd[1]);
    std::lock_guard<std::mutex> lock(m_mutex);
    m_status = Status::FAILED;
    m_error_message = "fork() failed for cloudflared.";
    return;
  }

  if (pid == 0)
  {
    ::close(pipefd[0]);
    ::dup2(pipefd[1], STDOUT_FILENO);
    ::dup2(pipefd[1], STDERR_FILENO);
    ::close(pipefd[1]);
    ::execl(bin.c_str(), bin.c_str(), "tunnel", "--no-autoupdate", "--url", target_url.c_str(),
            static_cast<char*>(nullptr));
    std::_Exit(127);
  }

  ::close(pipefd[1]);
  int fl = ::fcntl(pipefd[0], F_GETFL, 0);
  if (fl >= 0)
    ::fcntl(pipefd[0], F_SETFL, fl | O_NONBLOCK);

  {
    std::lock_guard<std::mutex> lock(m_mutex);
    m_child_pid = static_cast<int>(pid);
  }

  std::string accumulated;
  std::array<char, 512> chunk{};
  while (!m_stop_requested.load())
  {
    ssize_t got = ::read(pipefd[0], chunk.data(), chunk.size());
    if (got > 0)
    {
      accumulated.append(chunk.data(), static_cast<size_t>(got));
      std::string slug = CloudflareTunnelHelper::extract_slug_from_output(accumulated);
      if (!slug.empty())
      {
        std::lock_guard<std::mutex> lock(m_mutex);
        if (m_slug.empty())
        {
          m_slug = slug;
          m_full_url = "https://" + slug + ".trycloudflare.com";
          m_status = Status::READY;
        }
      }
      if (accumulated.size() > 16384)
        accumulated.erase(0, 8192);
    }
    else
    {
      int wstatus = 0;
      pid_t w = ::waitpid(pid, &wstatus, WNOHANG);
      if (w == pid)
      {
        std::lock_guard<std::mutex> lock(m_mutex);
        m_child_pid = -1;
        break;
      }
      std::this_thread::sleep_for(std::chrono::milliseconds(40));
    }
  }

  ::close(pipefd[0]);
  int final_pid = -1;
  {
    std::lock_guard<std::mutex> lock(m_mutex);
    final_pid = m_child_pid;
    m_child_pid = -1;
    if (!m_stop_requested.load() && m_status != Status::READY)
    {
      m_status = Status::FAILED;
      m_error_message = "cloudflared exited before producing a TryCloudflare URL.";
    }
  }
  if (final_pid > 0)
  {
    ::kill(final_pid, SIGTERM);
    int wstatus = 0;
    ::waitpid(final_pid, &wstatus, 0);
  }
#endif
}

// ============================================================================
// LocalHttpTunnelServer
// ============================================================================

LocalHttpTunnelServer::LocalHttpTunnelServer() :
  m_running(false),
  m_active_handlers(0),
  m_bound_port(0),
#ifdef _WIN32
  m_listen_sock(static_cast<uintptr_t>(INVALID_SOCKET)),
#else
  m_listen_sock(INVALID_TCP_SOCK),
#endif
  m_accept_thread(),
  m_mutex(),
  m_rng_state(static_cast<uint32_t>(now_ms() ^ 0x9E3779B9ULL)),
  m_latest_snapshot(),
  m_pending_joins(),
  m_sessions()
{
}

LocalHttpTunnelServer::~LocalHttpTunnelServer()
{
  stop();
}

bool
LocalHttpTunnelServer::start(uint16_t port)
{
  stop();

#ifdef _WIN32
  ensure_winsock_tcp();
  SOCKET s = ::socket(AF_INET, SOCK_STREAM, IPPROTO_TCP);
  if (s == INVALID_SOCKET)
    return false;
  BOOL reuse = TRUE;
  ::setsockopt(s, SOL_SOCKET, SO_REUSEADDR, reinterpret_cast<const char*>(&reuse), sizeof(reuse));
#else
  int s = ::socket(AF_INET, SOCK_STREAM, 0);
  if (s < 0)
    return false;
  int reuse = 1;
  ::setsockopt(s, SOL_SOCKET, SO_REUSEADDR, &reuse, sizeof(reuse));
#endif

  sockaddr_in addr{};
  addr.sin_family = AF_INET;
  addr.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
  addr.sin_port = htons(port);

  if (::bind(s, reinterpret_cast<const sockaddr*>(&addr), sizeof(addr)) != 0 ||
      ::listen(s, 16) != 0)
  {
    close_tcp_socket(static_cast<uintptr_t>(s));
    return false;
  }

  sockaddr_in bound{};
#ifdef _WIN32
  int blen = sizeof(bound);
#else
  socklen_t blen = sizeof(bound);
#endif
  if (::getsockname(s, reinterpret_cast<sockaddr*>(&bound), &blen) == 0)
    m_bound_port = ntohs(bound.sin_port);
  else
    m_bound_port = port;

  m_listen_sock = static_cast<uintptr_t>(s);
  m_running.store(true);
  m_accept_thread = std::thread(&LocalHttpTunnelServer::accept_loop, this);
  return true;
}

void
LocalHttpTunnelServer::stop()
{
  m_running.store(false);
#ifdef _WIN32
  if (m_listen_sock != static_cast<uintptr_t>(INVALID_SOCKET))
  {
    close_tcp_socket(m_listen_sock);
    m_listen_sock = static_cast<uintptr_t>(INVALID_SOCKET);
  }
#else
  if (m_listen_sock != INVALID_TCP_SOCK)
  {
    ::shutdown(static_cast<int>(m_listen_sock), SHUT_RDWR);
    close_tcp_socket(m_listen_sock);
    m_listen_sock = INVALID_TCP_SOCK;
  }
#endif

  if (m_accept_thread.joinable())
    m_accept_thread.join();

  // Wait for any in-flight HTTP connection handlers (including keep-alive loops) to finish cleanly
  for (int wait_i = 0; wait_i < 250 && m_active_handlers.load() > 0; ++wait_i)
  {
    std::this_thread::sleep_for(std::chrono::milliseconds(10));
  }

  std::lock_guard<std::mutex> lock(m_mutex);
  m_pending_joins.clear();
  m_sessions.clear();
  m_latest_snapshot.clear();
  m_bound_port = 0;
}

void
LocalHttpTunnelServer::accept_loop()
{
  while (m_running.load())
  {
    sockaddr_in cli{};
#ifdef _WIN32
    int clen = sizeof(cli);
    SOCKET cs = ::accept(static_cast<SOCKET>(m_listen_sock), reinterpret_cast<sockaddr*>(&cli), &clen);
    if (cs == INVALID_SOCKET)
    {
      if (!m_running.load())
        break;
      std::this_thread::sleep_for(std::chrono::milliseconds(5));
      continue;
    }
#else
    socklen_t clen = sizeof(cli);
    int cs = ::accept(static_cast<int>(m_listen_sock), reinterpret_cast<sockaddr*>(&cli), &clen);
    if (cs < 0)
    {
      if (!m_running.load())
        break;
      std::this_thread::sleep_for(std::chrono::milliseconds(5));
      continue;
    }
#endif
    uintptr_t sock_val = static_cast<uintptr_t>(cs);
    if (m_active_handlers.load() < 16)
    {
      m_active_handlers.fetch_add(1);
      std::thread([this, sock_val]() {
        handle_connection(sock_val);
        m_active_handlers.fetch_sub(1);
      }).detach();
    }
    else
    {
      handle_connection(sock_val);
    }
  }
}

void
LocalHttpTunnelServer::handle_connection(uintptr_t client_sock)
{
#ifdef _WIN32
  {
    BOOL nodelay = TRUE;
    ::setsockopt(static_cast<SOCKET>(client_sock), IPPROTO_TCP, TCP_NODELAY,
                 reinterpret_cast<const char*>(&nodelay), sizeof(nodelay));
    DWORD timeout_ms = 2000;
    ::setsockopt(static_cast<SOCKET>(client_sock), SOL_SOCKET, SO_RCVTIMEO,
                 reinterpret_cast<const char*>(&timeout_ms), sizeof(timeout_ms));
    ::setsockopt(static_cast<SOCKET>(client_sock), SOL_SOCKET, SO_SNDTIMEO,
                 reinterpret_cast<const char*>(&timeout_ms), sizeof(timeout_ms));
  }
#else
  {
    int nodelay = 1;
    ::setsockopt(static_cast<int>(client_sock), IPPROTO_TCP, TCP_NODELAY, &nodelay, sizeof(nodelay));
    timeval tv{};
    tv.tv_sec = 2;
    tv.tv_usec = 0;
    ::setsockopt(static_cast<int>(client_sock), SOL_SOCKET, SO_RCVTIMEO, &tv, sizeof(tv));
    ::setsockopt(static_cast<int>(client_sock), SOL_SOCKET, SO_SNDTIMEO, &tv, sizeof(tv));
  }
#endif

  std::string raw;
  raw.reserve(4096);
  std::array<char, 2048> buf{};

  while (m_running.load())
  {
    size_t header_end = raw.find("\r\n\r\n");
    size_t content_len = 0;
    bool client_wants_close = false;

    auto parse_headers = [&](const std::string& hdr_block) {
      std::string lower_hdrs = hdr_block;
      for (char& ch : lower_hdrs)
        ch = static_cast<char>(std::tolower(static_cast<unsigned char>(ch)));
      size_t cl_pos = lower_hdrs.find("content-length:");
      if (cl_pos != std::string::npos)
      {
        size_t val_start = cl_pos + std::strlen("content-length:");
        size_t line_end = lower_hdrs.find("\r\n", val_start);
        std::string num_str = trim_str(lower_hdrs.substr(val_start, line_end - val_start));
        try { content_len = static_cast<size_t>(std::stoul(num_str)); } catch (...) { content_len = 0; }
      }
      if (lower_hdrs.find("connection: close") != std::string::npos)
        client_wants_close = true;
    };

    if (header_end != std::string::npos)
      parse_headers(raw.substr(0, header_end));

    while (m_running.load() && (header_end == std::string::npos || raw.size() < header_end + 4 + content_len))
    {
#ifdef _WIN32
      int got = ::recv(static_cast<SOCKET>(client_sock), buf.data(), static_cast<int>(buf.size()), 0);
#else
      ssize_t got = ::recv(static_cast<int>(client_sock), buf.data(), buf.size(), 0);
#endif
      if (got <= 0)
      {
        close_tcp_socket(client_sock);
        return;
      }
      raw.append(buf.data(), static_cast<size_t>(got));
      if (header_end == std::string::npos)
      {
        header_end = raw.find("\r\n\r\n");
        if (header_end != std::string::npos)
          parse_headers(raw.substr(0, header_end));
      }
      if (raw.size() > 262144) // Guard against oversized malformed payloads
      {
        close_tcp_socket(client_sock);
        return;
      }
    }

    if (!m_running.load() || header_end == std::string::npos)
      break;

    const size_t total_req_bytes = header_end + 4 + content_len;
    size_t first_line_end = raw.find("\r\n");
    std::string req_line = raw.substr(0, first_line_end);
    std::istringstream iss(req_line);
    std::string method, path;
    iss >> method >> path;
    std::string body = raw.substr(header_end + 4, content_len);
    raw.erase(0, total_req_bytes);

    std::string resp_body = handle_http_request(method, path, body);

    std::ostringstream resp;
    resp << "HTTP/1.1 200 OK\r\n"
         << "Content-Type: text/plain; charset=utf-8\r\n"
         << "Cache-Control: no-store\r\n"
         << "Content-Length: " << resp_body.size() << "\r\n"
         << "Connection: " << (client_wants_close ? "close" : "keep-alive") << "\r\n\r\n"
         << resp_body;
    std::string out = resp.str();

    size_t sent_total = 0;
    bool send_failed = false;
    while (sent_total < out.size())
    {
#ifdef _WIN32
      int s = ::send(static_cast<SOCKET>(client_sock), out.data() + sent_total,
                     static_cast<int>(out.size() - sent_total), 0);
#else
      ssize_t s = ::send(static_cast<int>(client_sock), out.data() + sent_total,
                         out.size() - sent_total, 0);
#endif
      if (s <= 0)
      {
        send_failed = true;
        break;
      }
      sent_total += static_cast<size_t>(s);
    }

    if (send_failed || client_wants_close)
      break;
  }

  close_tcp_socket(client_sock);
}

std::string
LocalHttpTunnelServer::handle_http_request(const std::string& /*method*/,
                                           const std::string& path,
                                           const std::string& body)
{
  std::lock_guard<std::mutex> lock(m_mutex);
  const uint64_t tnow = now_ms();

  if (path == "/join")
  {
    std::string nick = trim_str(body);
    if (nick.empty())
      nick = "Player";
    if (nick.size() > 24)
      nick.resize(24);

    // Ensure unique 4-digit PIN among active pending joins
    std::string pin;
    for (int tries = 0; tries < 32; ++tries)
    {
      m_rng_state = m_rng_state * 1664525U + 1013904223U;
      pin = CloudflareTunnelHelper::generate_4digit_pin(m_rng_state);
      bool collision = false;
      for (const auto& kv : m_pending_joins)
      {
        if (!kv.second.approved && kv.second.pin_4digit == pin)
        {
          collision = true;
          break;
        }
      }
      if (!collision)
        break;
    }

    m_rng_state = m_rng_state * 22695477U + 1U;
    std::ostringstream tok_ss;
    tok_ss << std::hex << tnow << "_" << m_rng_state;
    std::string token = tok_ss.str();

    PendingJoin pj;
    pj.token = token;
    pj.nickname = nick;
    pj.pin_4digit = pin;
    pj.created_ms = tnow;
    pj.last_poll_ms = tnow;
    m_pending_joins[token] = pj;

    return "PIN:" + pin + "\nTOKEN:" + token + "\n";
  }

  if (path == "/poll")
  {
    // Body lines:
    // TOKEN:<token>
    // PING:<ms>
    // INPUT:<hex>
    // REL:<hex> (zero or more)
    std::istringstream iss(body);
    std::string line;
    std::string token;
    int reported_ping_ms = -1;
    std::vector<uint8_t> client_input;
    std::vector<std::vector<uint8_t>> client_rels;

    while (std::getline(iss, line))
    {
      line = trim_str(line);
      if (line.rfind("TOKEN:", 0) == 0)
        token = line.substr(6);
      else if (line.rfind("PING:", 0) == 0)
      {
        try { reported_ping_ms = std::stoi(line.substr(5)); } catch (...) {}
      }
      else if (line.rfind("INPUT:", 0) == 0)
        client_input = hex_decode(line.substr(6));
      else if (line.rfind("REL:", 0) == 0)
      {
        auto decoded = hex_decode(line.substr(4));
        if (!decoded.empty())
          client_rels.push_back(std::move(decoded));
      }
    }

    // Check if still pending approval
    auto pit = m_pending_joins.find(token);
    if (pit != m_pending_joins.end())
    {
      pit->second.last_poll_ms = tnow;
      if (pit->second.rejected)
        return "STATUS:KICKED\n";
      if (!pit->second.approved)
        return "STATUS:WAITING\nPIN:" + pit->second.pin_4digit + "\n";
    }

    auto sit = m_sessions.find(token);
    if (sit == m_sessions.end())
    {
      return "STATUS:UNKNOWN\n";
    }

    auto& sess = sit->second;
    if (sess.kicked)
    {
      return "STATUS:KICKED\n";
    }

    sess.last_seen_ms = tnow;
    if (reported_ping_ms >= 0)
      sess.client_ping_ms = reported_ping_ms;
    if (!client_input.empty())
      sess.latest_client_packet = std::move(client_input);
    for (auto& rel : client_rels)
    {
      sess.incoming_reliable_packets.push_back(std::move(rel));
      if (sess.incoming_reliable_packets.size() > 64)
        sess.incoming_reliable_packets.pop_front();
    }

    std::ostringstream out;
    out << "STATUS:APPROVED\n"
        << "PID:" << sess.player_id << "\n";
    if (!m_latest_snapshot.empty())
      out << "SNAP:" << hex_encode(m_latest_snapshot) << "\n";
    while (!sess.outgoing_reliable_packets.empty())
    {
      out << "REL:" << hex_encode(sess.outgoing_reliable_packets.front()) << "\n";
      sess.outgoing_reliable_packets.pop_front();
    }
    return out.str();
  }

  return "SuperTux-P2P-OK\n";
}

void
LocalHttpTunnelServer::set_latest_snapshot(const std::vector<uint8_t>& snapshot)
{
  std::lock_guard<std::mutex> lock(m_mutex);
  m_latest_snapshot = snapshot;
}

void
LocalHttpTunnelServer::queue_reliable_packet(const std::vector<uint8_t>& pkt, int target_player_id)
{
  std::lock_guard<std::mutex> lock(m_mutex);
  for (auto& kv : m_sessions)
  {
    if (!kv.second.kicked && (target_player_id < 0 || kv.second.player_id == target_player_id))
    {
      kv.second.outgoing_reliable_packets.push_back(pkt);
      if (kv.second.outgoing_reliable_packets.size() > 64)
        kv.second.outgoing_reliable_packets.pop_front();
    }
  }
}

int
LocalHttpTunnelServer::approve_by_pin(const std::string& pin_4digit, std::string& out_nickname)
{
  std::string clean_pin = trim_str(pin_4digit);
  std::lock_guard<std::mutex> lock(m_mutex);

  // Find free online player_id in 1..3 (Host is 0 -> max 4 players total!)
  std::array<bool, 4> used = { true, false, false, false };
  for (const auto& kv : m_sessions)
  {
    if (!kv.second.kicked && kv.second.player_id >= 1 && kv.second.player_id <= 3)
      used[static_cast<size_t>(kv.second.player_id)] = true;
  }

  int free_pid = -1;
  for (int pid = 1; pid <= 3; ++pid)
  {
    if (!used[static_cast<size_t>(pid)])
    {
      free_pid = pid;
      break;
    }
  }
  if (free_pid < 0)
    return -1; // Online room full (4/4 players)

  for (auto& kv : m_pending_joins)
  {
    if (!kv.second.approved && !kv.second.rejected && kv.second.pin_4digit == clean_pin)
    {
      kv.second.approved = true;
      kv.second.assigned_player_id = free_pid;
      out_nickname = kv.second.nickname;

      ConnectedClientSession sess;
      sess.token = kv.second.token;
      sess.nickname = kv.second.nickname;
      sess.player_id = free_pid;
      sess.kicked = false;
      sess.last_seen_ms = now_ms();
      m_sessions[sess.token] = sess;
      m_pending_joins.erase(kv.first);
      return free_pid;
    }
  }

  return -1;
}

bool
LocalHttpTunnelServer::kick_player(int player_id)
{
  std::lock_guard<std::mutex> lock(m_mutex);
  bool found = false;
  for (auto& kv : m_sessions)
  {
    if (!kv.second.kicked && kv.second.player_id == player_id)
    {
      kv.second.kicked = true;
      found = true;
    }
  }
  return found;
}

std::vector<LocalHttpTunnelServer::PendingJoin>
LocalHttpTunnelServer::get_pending_joins() const
{
  std::lock_guard<std::mutex> lock(m_mutex);
  const uint64_t tnow = now_ms();
  std::vector<PendingJoin> res;
  for (const auto& kv : m_pending_joins)
  {
    if (!kv.second.approved && !kv.second.rejected && (tnow - kv.second.last_poll_ms) < 15000ULL)
      res.push_back(kv.second);
  }
  return res;
}

std::vector<LocalHttpTunnelServer::ConnectedClientSession>
LocalHttpTunnelServer::pull_client_updates()
{
  std::lock_guard<std::mutex> lock(m_mutex);
  const uint64_t tnow = now_ms();
  std::vector<ConnectedClientSession> res;

  for (auto it = m_sessions.begin(); it != m_sessions.end(); )
  {
    if (it->second.kicked && (tnow - it->second.last_seen_ms) > 5000ULL)
    {
      it = m_sessions.erase(it);
      continue;
    }
    if (!it->second.kicked && (tnow - it->second.last_seen_ms) > 15000ULL)
    {
      it = m_sessions.erase(it);
      continue;
    }
    if (!it->second.kicked)
    {
      res.push_back(it->second);
      it->second.latest_client_packet.clear();
      it->second.incoming_reliable_packets.clear();
    }
    ++it;
  }
  return res;
}

// ============================================================================
// TunnelHttpClient
// ============================================================================

TunnelHttpClient::TunnelHttpClient() :
  m_running(false),
  m_ping_ms(0),
  m_worker(),
  m_mutex(),
  m_phase(Phase::DISCONNECTED),
  m_slug(),
  m_token(),
  m_pin_4digit(),
  m_assigned_player_id(-1),
  m_status_text("Offline"),
  m_outgoing_input(),
  m_outgoing_reliable(),
  m_has_new_snapshot(false),
  m_latest_snapshot(),
  m_incoming_reliable()
{
}

TunnelHttpClient::~TunnelHttpClient()
{
  disconnect();
}

bool
TunnelHttpClient::connect_to_slug(const std::string& slug_or_url, const std::string& nickname)
{
  disconnect();
  std::string base_url = CloudflareTunnelHelper::build_base_url(slug_or_url);
  std::string clean_slug = CloudflareTunnelHelper::normalize_slug(slug_or_url);
  if (base_url.empty())
    return false;

  {
    std::lock_guard<std::mutex> lock(m_mutex);
    m_phase = Phase::REQUESTING_PIN;
    m_slug = clean_slug;
    m_token.clear();
    m_pin_4digit.clear();
    m_assigned_player_id = -1;
    m_status_text = "Connecting to " + base_url + "...";
    m_outgoing_input.clear();
    m_outgoing_reliable.clear();
    m_has_new_snapshot = false;
    m_latest_snapshot.clear();
    m_incoming_reliable.clear();
  }

  m_ping_ms.store(0);
  m_running.store(true);
  m_worker = std::thread(&TunnelHttpClient::worker_loop, this, base_url, nickname);
  return true;
}

void
TunnelHttpClient::disconnect()
{
  m_running.store(false);
  if (m_worker.joinable())
    m_worker.join();

  m_ping_ms.store(0);
  std::lock_guard<std::mutex> lock(m_mutex);
  m_phase = Phase::DISCONNECTED;
  m_token.clear();
  m_pin_4digit.clear();
  m_assigned_player_id = -1;
}

TunnelHttpClient::Phase
TunnelHttpClient::get_phase() const
{
  std::lock_guard<std::mutex> lock(m_mutex);
  return m_phase;
}

std::string
TunnelHttpClient::get_4digit_pin() const
{
  std::lock_guard<std::mutex> lock(m_mutex);
  return m_pin_4digit;
}

std::string
TunnelHttpClient::get_slug() const
{
  std::lock_guard<std::mutex> lock(m_mutex);
  return m_slug;
}

int
TunnelHttpClient::get_assigned_player_id() const
{
  std::lock_guard<std::mutex> lock(m_mutex);
  return m_assigned_player_id;
}

std::string
TunnelHttpClient::get_status_text() const
{
  std::lock_guard<std::mutex> lock(m_mutex);
  return m_status_text;
}

int
TunnelHttpClient::get_ping_ms() const
{
  return m_ping_ms.load();
}

void
TunnelHttpClient::set_outgoing_input(const std::vector<uint8_t>& pkt)
{
  std::lock_guard<std::mutex> lock(m_mutex);
  m_outgoing_input = pkt;
}

void
TunnelHttpClient::queue_outgoing_reliable(const std::vector<uint8_t>& pkt)
{
  std::lock_guard<std::mutex> lock(m_mutex);
  m_outgoing_reliable.push_back(pkt);
}

bool
TunnelHttpClient::pop_latest_snapshot(std::vector<uint8_t>& out_snapshot)
{
  std::lock_guard<std::mutex> lock(m_mutex);
  if (!m_has_new_snapshot)
    return false;
  out_snapshot = m_latest_snapshot;
  m_has_new_snapshot = false;
  return true;
}

std::vector<std::vector<uint8_t>>
TunnelHttpClient::pop_reliable_packets()
{
  std::lock_guard<std::mutex> lock(m_mutex);
  std::vector<std::vector<uint8_t>> out(m_incoming_reliable.begin(), m_incoming_reliable.end());
  m_incoming_reliable.clear();
  return out;
}

bool
TunnelHttpClient::http_post(void* curl_handle, const std::string& url, const std::string& body, std::string& out_response)
{
  out_response.clear();

  // Fast direct TCP socket path for plain http://host:port (localhost/LAN/unit test)
  if (url.rfind("http://", 0) == 0)
  {
    std::string rest = url.substr(7);
    size_t slash = rest.find('/');
    std::string hostport = (slash == std::string::npos) ? rest : rest.substr(0, slash);
    std::string path = (slash == std::string::npos) ? "/" : rest.substr(slash);
    std::string host = hostport;
    uint16_t port = 80;
    size_t colon = hostport.find(':');
    if (colon != std::string::npos)
    {
      host = hostport.substr(0, colon);
      try { port = static_cast<uint16_t>(std::stoi(hostport.substr(colon + 1))); } catch (...) { return false; }
    }
    if (host == "localhost")
      host = "127.0.0.1";
    return direct_http_post_socket(host, port, path, body, out_response);
  }

#ifdef HAVE_CURL
  CURL* curl = static_cast<CURL*>(curl_handle);
  bool owns_handle = false;
  if (!curl)
  {
    curl = curl_easy_init();
    owns_handle = true;
  }
  if (!curl)
    return false;

  curl_easy_setopt(curl, CURLOPT_URL, url.c_str());
  curl_easy_setopt(curl, CURLOPT_POST, 1L);
  curl_easy_setopt(curl, CURLOPT_POSTFIELDS, body.c_str());
  curl_easy_setopt(curl, CURLOPT_POSTFIELDSIZE, static_cast<long>(body.size()));
  curl_easy_setopt(curl, CURLOPT_WRITEFUNCTION, &curl_string_write_cb);
  curl_easy_setopt(curl, CURLOPT_WRITEDATA, &out_response);
  curl_easy_setopt(curl, CURLOPT_USERAGENT, "SuperTux-P2P/1.0");
  curl_easy_setopt(curl, CURLOPT_FOLLOWLOCATION, 1L);
  curl_easy_setopt(curl, CURLOPT_NOSIGNAL, 1L);
  curl_easy_setopt(curl, CURLOPT_TCP_KEEPALIVE, 1L);
#  ifdef CURLOPT_TCP_NODELAY
  curl_easy_setopt(curl, CURLOPT_TCP_NODELAY, 1L);
#  endif
  curl_easy_setopt(curl, CURLOPT_CONNECTTIMEOUT_MS, 3500L);
  curl_easy_setopt(curl, CURLOPT_TIMEOUT_MS, 4500L);

  CURLcode res = curl_easy_perform(curl);
  long http_code = 0;
  curl_easy_getinfo(curl, CURLINFO_RESPONSE_CODE, &http_code);
  if (owns_handle)
    curl_easy_cleanup(curl);
  return (res == CURLE_OK && http_code == 200);
#else
  (void)curl_handle;
  return false;
#endif
}

void
TunnelHttpClient::worker_loop(std::string base_url, std::string nickname)
{
#ifdef HAVE_CURL
  struct PersistentCurlGuard final
  {
    CURL* handle = nullptr;
    PersistentCurlGuard() : handle(curl_easy_init()) {}
    ~PersistentCurlGuard()
    {
      if (handle)
        curl_easy_cleanup(handle);
    }
  } curl_guard;
  void* persistent_curl = curl_guard.handle;
#else
  void* persistent_curl = nullptr;
#endif

  // Step 1: Request 4-digit PIN from Host via POST /join
  std::string join_resp;
  bool joined = false;
  for (int attempt = 0; attempt < 8 && m_running.load(); ++attempt)
  {
    const uint64_t req_t0 = now_ms();
    if (http_post(persistent_curl, base_url + "/join", nickname, join_resp))
    {
      const int rtt = static_cast<int>(now_ms() - req_t0);
      m_ping_ms.store(std::max(1, rtt));
      std::istringstream iss(join_resp);
      std::string line, pin, tok;
      while (std::getline(iss, line))
      {
        line = trim_str(line);
        if (line.rfind("PIN:", 0) == 0) pin = line.substr(4);
        else if (line.rfind("TOKEN:", 0) == 0) tok = line.substr(6);
      }
      if (!pin.empty() && !tok.empty())
      {
        std::lock_guard<std::mutex> lock(m_mutex);
        m_pin_4digit = pin;
        m_token = tok;
        m_phase = Phase::WAITING_HOST_APPROVAL;
        m_status_text = "Give this 4-digit code to Host: " + pin;
        joined = true;
        break;
      }
    }
    std::this_thread::sleep_for(std::chrono::milliseconds(400));
  }

  if (!joined)
  {
    std::lock_guard<std::mutex> lock(m_mutex);
    m_phase = Phase::FAILED;
    m_status_text = "Could not reach tunnel '" + m_slug + "'. Check the code!";
    return;
  }

  // Step 2: Poll Host over persistent Keep-Alive TLS/TCP (zero repeated TLS handshakes!)
  int consecutive_failures = 0;
  float smoothed_ping = static_cast<float>(m_ping_ms.load());
  while (m_running.load())
  {
    const uint64_t tick_t0 = now_ms();
    std::string token;
    Phase cur_phase;
    std::vector<uint8_t> out_in;
    std::deque<std::vector<uint8_t>> out_rel;
    {
      std::lock_guard<std::mutex> lock(m_mutex);
      token = m_token;
      cur_phase = m_phase;
      out_in = m_outgoing_input;
      out_rel.swap(m_outgoing_reliable);
    }

    std::ostringstream req_body;
    req_body << "TOKEN:" << token << "\n"
             << "PING:" << m_ping_ms.load() << "\n";
    if (!out_in.empty())
      req_body << "INPUT:" << hex_encode(out_in) << "\n";
    for (const auto& r : out_rel)
      req_body << "REL:" << hex_encode(r) << "\n";

    std::string poll_resp;
    const uint64_t rtt_start = now_ms();
    if (!http_post(persistent_curl, base_url + "/poll", req_body.str(), poll_resp))
    {
      // Re-queue reliable packets so nothing is lost across a transient network hiccup
      if (!out_rel.empty())
      {
        std::lock_guard<std::mutex> lock(m_mutex);
        for (auto it = out_rel.rbegin(); it != out_rel.rend(); ++it)
          m_outgoing_reliable.push_front(*it);
      }
      ++consecutive_failures;
      if (consecutive_failures > 25)
      {
        std::lock_guard<std::mutex> lock(m_mutex);
        m_phase = Phase::FAILED;
        m_status_text = "Lost connection to Host tunnel.";
        return;
      }
      std::this_thread::sleep_for(std::chrono::milliseconds(150));
      continue;
    }

    const int sample_rtt = std::max(1, static_cast<int>(now_ms() - rtt_start));
    smoothed_ping = (smoothed_ping <= 0.0f)
      ? static_cast<float>(sample_rtt)
      : (smoothed_ping * 0.75f + static_cast<float>(sample_rtt) * 0.25f);
    m_ping_ms.store(std::max(1, static_cast<int>(smoothed_ping + 0.5f)));

    consecutive_failures = 0;
    std::istringstream iss(poll_resp);
    std::string line;
    std::string status;
    int pid = -1;
    std::vector<uint8_t> snap;
    std::vector<std::vector<uint8_t>> rels;

    while (std::getline(iss, line))
    {
      line = trim_str(line);
      if (line.rfind("STATUS:", 0) == 0) status = line.substr(7);
      else if (line.rfind("PID:", 0) == 0)
      {
        try { pid = std::stoi(line.substr(4)); } catch (...) {}
      }
      else if (line.rfind("SNAP:", 0) == 0)
        snap = hex_decode(line.substr(5));
      else if (line.rfind("REL:", 0) == 0)
      {
        auto d = hex_decode(line.substr(4));
        if (!d.empty())
          rels.push_back(std::move(d));
      }
    }

    if (status == "KICKED")
    {
      std::lock_guard<std::mutex> lock(m_mutex);
      m_phase = Phase::KICKED;
      m_status_text = "You were kicked by the Host.";
      return;
    }
    else if (status == "WAITING")
    {
      std::this_thread::sleep_for(std::chrono::milliseconds(180));
    }
    else if (status == "APPROVED")
    {
      {
        std::lock_guard<std::mutex> lock(m_mutex);
        m_assigned_player_id = pid;
        m_phase = Phase::CONNECTED;
        m_status_text = "Connected as Player " + std::to_string(pid + 1);
        if (!snap.empty())
        {
          m_latest_snapshot = std::move(snap);
          m_has_new_snapshot = true;
        }
        for (auto& r : rels)
          m_incoming_reliable.push_back(std::move(r));
      }
      // Adaptive frame pacing targeting ~60 Hz (16 ms) without busy-spinning if RTT already took >= 16 ms
      const uint64_t elapsed_ms = now_ms() - tick_t0;
      if (elapsed_ms < 16ULL)
        std::this_thread::sleep_for(std::chrono::milliseconds(16ULL - elapsed_ms));
      else
        std::this_thread::sleep_for(std::chrono::milliseconds(1));
    }
    else
    {
      std::lock_guard<std::mutex> lock(m_mutex);
      m_phase = Phase::FAILED;
      m_status_text = "Session ended by Host.";
      return;
    }
    (void)cur_phase;
  }
}
