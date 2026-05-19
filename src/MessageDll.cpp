#include "MessageDll.h"

#include <winsock2.h>
#include <ws2tcpip.h>

#include <algorithm>
#include <atomic>
#include <cctype>
#include <mutex>
#include <optional>
#include <sstream>
#include <string>
#include <string_view>
#include <thread>

namespace {

constexpr std::size_t kMaxRequestBytes = 64 * 1024;

std::mutex g_state_mutex;
std::thread g_server_thread;
std::atomic<bool> g_stop_requested{false};
SOCKET g_listen_socket = INVALID_SOCKET;
bool g_wsa_started = false;
std::string g_last_error;

void SetLastErrorMessage(std::string message)
{
    std::lock_guard<std::mutex> lock(g_state_mutex);
    g_last_error = std::move(message);
}

std::string SocketErrorMessage(std::string_view action)
{
    std::ostringstream oss;
    oss << action << " failed with WSA error " << WSAGetLastError() << ".";
    return oss.str();
}

std::string ToLower(std::string_view text)
{
    std::string result(text);
    std::transform(result.begin(), result.end(), result.begin(), [](unsigned char ch) {
        return static_cast<char>(std::tolower(ch));
    });
    return result;
}

std::string Trim(std::string_view text)
{
    auto begin = text.begin();
    auto end = text.end();

    while (begin != end && std::isspace(static_cast<unsigned char>(*begin))) {
        ++begin;
    }

    while (begin != end) {
        const auto previous = end - 1;
        if (!std::isspace(static_cast<unsigned char>(*previous))) {
            break;
        }
        end = previous;
    }

    return std::string(begin, end);
}

std::optional<std::size_t> ParseContentLength(std::string_view headers)
{
    std::size_t line_start = 0;

    while (line_start < headers.size()) {
        const auto line_end = headers.find("\r\n", line_start);
        const auto length = line_end == std::string_view::npos
            ? headers.size() - line_start
            : line_end - line_start;
        const auto line = headers.substr(line_start, length);
        const auto colon = line.find(':');

        if (colon != std::string_view::npos) {
            const auto name = ToLower(line.substr(0, colon));
            if (name == "content-length") {
                const auto value = Trim(line.substr(colon + 1));
                try {
                    return static_cast<std::size_t>(std::stoull(value));
                } catch (...) {
                    return std::nullopt;
                }
            }
        }

        if (line_end == std::string_view::npos) {
            break;
        }
        line_start = line_end + 2;
    }

    return 0;
}

std::string JsonEscape(std::string_view text)
{
    std::ostringstream oss;

    for (const unsigned char ch : text) {
        switch (ch) {
        case '\\':
            oss << "\\\\";
            break;
        case '"':
            oss << "\\\"";
            break;
        case '\b':
            oss << "\\b";
            break;
        case '\f':
            oss << "\\f";
            break;
        case '\n':
            oss << "\\n";
            break;
        case '\r':
            oss << "\\r";
            break;
        case '\t':
            oss << "\\t";
            break;
        default:
            if (ch < 0x20) {
                oss << "\\u";
                constexpr char kHex[] = "0123456789abcdef";
                oss << '0' << '0' << kHex[(ch >> 4) & 0x0f] << kHex[ch & 0x0f];
            } else {
                oss << static_cast<char>(ch);
            }
            break;
        }
    }

    return oss.str();
}

std::string BuildHttpResponse(int status_code, std::string_view reason, std::string_view content_type, std::string_view body)
{
    std::ostringstream oss;
    oss << "HTTP/1.1 " << status_code << ' ' << reason << "\r\n";
    oss << "Access-Control-Allow-Origin: *\r\n";
    oss << "Access-Control-Allow-Methods: GET, POST, OPTIONS\r\n";
    oss << "Access-Control-Allow-Headers: Content-Type\r\n";
    oss << "Connection: close\r\n";
    oss << "Content-Type: " << content_type << "\r\n";
    oss << "Content-Length: " << body.size() << "\r\n";
    oss << "\r\n";
    oss << body;
    return oss.str();
}

bool SendAll(SOCKET client_socket, std::string_view data)
{
    const char* cursor = data.data();
    int remaining = static_cast<int>(data.size());

    while (remaining > 0) {
        const int sent = send(client_socket, cursor, remaining, 0);
        if (sent == SOCKET_ERROR) {
            return false;
        }
        cursor += sent;
        remaining -= sent;
    }

    return true;
}

bool ReceiveHttpRequest(SOCKET client_socket, std::string& request)
{
    char buffer[4096];
    std::size_t header_end = std::string::npos;
    std::size_t expected_size = 0;

    while (request.size() < kMaxRequestBytes) {
        const int received = recv(client_socket, buffer, static_cast<int>(sizeof(buffer)), 0);
        if (received <= 0) {
            return false;
        }

        request.append(buffer, received);

        if (header_end == std::string::npos) {
            const auto marker = request.find("\r\n\r\n");
            if (marker != std::string::npos) {
                header_end = marker + 4;
                const auto content_length = ParseContentLength(std::string_view(request).substr(0, marker));
                if (!content_length.has_value()) {
                    return true;
                }

                if (*content_length > kMaxRequestBytes) {
                    return true;
                }

                expected_size = header_end + *content_length;
            }
        }

        if (header_end != std::string::npos && request.size() >= expected_size) {
            return true;
        }
    }

    return true;
}

void HandleClient(SOCKET client_socket)
{
    std::string request;
    if (!ReceiveHttpRequest(client_socket, request)) {
        return;
    }

    const auto first_line_end = request.find("\r\n");
    if (first_line_end == std::string::npos) {
        const auto response = BuildHttpResponse(400, "Bad Request", "text/plain; charset=utf-8", "Bad request");
        SendAll(client_socket, response);
        return;
    }

    std::istringstream first_line(request.substr(0, first_line_end));
    std::string method;
    std::string path;
    std::string version;
    first_line >> method >> path >> version;

    const auto header_marker = request.find("\r\n\r\n");
    const auto body = header_marker == std::string::npos
        ? std::string_view()
        : std::string_view(request).substr(header_marker + 4);

    if (method == "OPTIONS") {
        const auto response = BuildHttpResponse(204, "No Content", "text/plain; charset=utf-8", "");
        SendAll(client_socket, response);
        return;
    }

    if (method == "GET" && path == "/health") {
        const auto response = BuildHttpResponse(200, "OK", "application/json; charset=utf-8", "{\"ok\":true,\"status\":\"listening\"}");
        SendAll(client_socket, response);
        return;
    }

    if (method == "POST" && path == "/message") {
        const std::string reply = "DLL received: " + std::string(body);
        const std::string json = "{\"ok\":true,\"reply\":\"" + JsonEscape(reply) + "\"}";
        const auto response = BuildHttpResponse(200, "OK", "application/json; charset=utf-8", json);
        SendAll(client_socket, response);
        return;
    }

    const auto response = BuildHttpResponse(404, "Not Found", "application/json; charset=utf-8", "{\"ok\":false,\"error\":\"Not found\"}");
    SendAll(client_socket, response);
}

void ServerLoop(SOCKET listen_socket)
{
    while (!g_stop_requested.load()) {
        fd_set read_set;
        FD_ZERO(&read_set);
        FD_SET(listen_socket, &read_set);

        timeval timeout{};
        timeout.tv_sec = 0;
        timeout.tv_usec = 250000;

        const int selected = select(0, &read_set, nullptr, nullptr, &timeout);
        if (selected == SOCKET_ERROR) {
            if (!g_stop_requested.load()) {
                SetLastErrorMessage(SocketErrorMessage("select"));
            }
            break;
        }

        if (selected == 0) {
            continue;
        }

        sockaddr_in client_address{};
        int client_address_length = sizeof(client_address);
        const SOCKET client_socket = accept(listen_socket, reinterpret_cast<sockaddr*>(&client_address), &client_address_length);
        if (client_socket == INVALID_SOCKET) {
            if (!g_stop_requested.load()) {
                SetLastErrorMessage(SocketErrorMessage("accept"));
            }
            continue;
        }

        HandleClient(client_socket);
        shutdown(client_socket, SD_BOTH);
        closesocket(client_socket);
    }
}

bool CloseSocket(SOCKET socket)
{
    if (socket == INVALID_SOCKET) {
        return true;
    }

    shutdown(socket, SD_BOTH);
    return closesocket(socket) != SOCKET_ERROR;
}

} // namespace

MESSAGE_DLL_API bool __cdecl StartMessageServer(std::uint16_t port)
{
    std::lock_guard<std::mutex> lock(g_state_mutex);

    if (g_server_thread.joinable()) {
        g_last_error = "Message server is already running.";
        return false;
    }

    g_last_error.clear();
    g_stop_requested.store(false);

    WSADATA wsa_data{};
    const int wsa_result = WSAStartup(MAKEWORD(2, 2), &wsa_data);
    if (wsa_result != 0) {
        std::ostringstream oss;
        oss << "WSAStartup failed with error " << wsa_result << ".";
        g_last_error = oss.str();
        return false;
    }
    g_wsa_started = true;

    const SOCKET listen_socket = socket(AF_INET, SOCK_STREAM, IPPROTO_TCP);
    if (listen_socket == INVALID_SOCKET) {
        g_last_error = SocketErrorMessage("socket");
        WSACleanup();
        g_wsa_started = false;
        return false;
    }

    sockaddr_in address{};
    address.sin_family = AF_INET;
    address.sin_port = htons(port);
    inet_pton(AF_INET, "127.0.0.1", &address.sin_addr);

    if (bind(listen_socket, reinterpret_cast<const sockaddr*>(&address), sizeof(address)) == SOCKET_ERROR) {
        g_last_error = SocketErrorMessage("bind");
        CloseSocket(listen_socket);
        WSACleanup();
        g_wsa_started = false;
        return false;
    }

    if (listen(listen_socket, SOMAXCONN) == SOCKET_ERROR) {
        g_last_error = SocketErrorMessage("listen");
        CloseSocket(listen_socket);
        WSACleanup();
        g_wsa_started = false;
        return false;
    }

    try {
        g_listen_socket = listen_socket;
        g_server_thread = std::thread(ServerLoop, listen_socket);
    } catch (const std::exception& ex) {
        g_last_error = std::string("Failed to start server thread: ") + ex.what();
        g_listen_socket = INVALID_SOCKET;
        CloseSocket(listen_socket);
        WSACleanup();
        g_wsa_started = false;
        return false;
    }

    return true;
}

MESSAGE_DLL_API void __cdecl StopMessageServer()
{
    std::thread server_thread;
    SOCKET listen_socket = INVALID_SOCKET;

    {
        std::lock_guard<std::mutex> lock(g_state_mutex);
        g_stop_requested.store(true);
        listen_socket = g_listen_socket;
        g_listen_socket = INVALID_SOCKET;

        if (g_server_thread.joinable()) {
            server_thread = std::move(g_server_thread);
        }
    }

    CloseSocket(listen_socket);

    if (server_thread.joinable()) {
        server_thread.join();
    }

    std::lock_guard<std::mutex> lock(g_state_mutex);
    g_stop_requested.store(false);
    if (g_wsa_started) {
        WSACleanup();
        g_wsa_started = false;
    }
}

MESSAGE_DLL_API const char* __cdecl GetLastErrorMessage()
{
    std::lock_guard<std::mutex> lock(g_state_mutex);
    return g_last_error.c_str();
}
