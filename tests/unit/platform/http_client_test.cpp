#include "platform/networking/http_client.hpp"

#include <atomic>
#include <catch2/catch_test_macros.hpp>
#include <chrono>
#include <string>
#include <thread>

#if defined(_WIN32)
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <winsock2.h>
#include <ws2tcpip.h>
#else
#include <arpa/inet.h>
#include <netinet/in.h>
#include <sys/socket.h>
#include <unistd.h>
#endif

using namespace std::chrono_literals;

TEST_CASE("HttpClient: postJson to a closed local port fails fast", "[platform][networking]")
{
    const auto start  = std::chrono::steady_clock::now();
    const auto result = platform::networking::postJson("http://127.0.0.1:9/", R"({"a":1})", 2000ms);
    const auto took   = std::chrono::steady_clock::now() - start;

    CHECK_FALSE(result.ok);
    CHECK(result.status == 0);
    CHECK_FALSE(result.error.empty());
    CHECK(took < 2500ms);
}

TEST_CASE("HttpClient: a malformed URL fails", "[platform][networking]")
{
    const auto result = platform::networking::postJson("not a url", "{}", 1000ms);

    CHECK_FALSE(result.ok);
    CHECK_FALSE(result.error.empty());
}

TEST_CASE("HttpClient: only http and https are allowed", "[platform][networking]")
{
    const auto result = platform::networking::postJson("file:///etc/passwd", "{}", 1000ms);

    CHECK_FALSE(result.ok);
    CHECK_FALSE(result.error.empty());
}

namespace
{
    // A local TCP server that accepts connections (through the backlog) and never answers.
    class SilentServer
    {
      public:
        SilentServer()
        {
#if defined(_WIN32)
            WSADATA data;
            WSAStartup(MAKEWORD(2, 2), &data);
#endif
            _socket = ::socket(AF_INET, SOCK_STREAM, 0);
            sockaddr_in address{};
            address.sin_family      = AF_INET;
            address.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
            address.sin_port        = 0;
            ::bind(_socket, reinterpret_cast<sockaddr*>(&address), sizeof(address));
            ::listen(_socket, 4);
            socklen_t length = sizeof(address);
            ::getsockname(_socket, reinterpret_cast<sockaddr*>(&address), &length);
            _port = ntohs(address.sin_port);
        }

        ~SilentServer()
        {
#if defined(_WIN32)
            closesocket(_socket);
            WSACleanup();
#else
            ::close(_socket);
#endif
        }

        SilentServer(const SilentServer&)            = delete;
        SilentServer& operator=(const SilentServer&) = delete;

        [[nodiscard]] std::string url() const
        {
            return "http://127.0.0.1:" + std::to_string(_port) + "/";
        }

      private:
#if defined(_WIN32)
        SOCKET _socket = INVALID_SOCKET;
#else
        int _socket = -1;
#endif
        unsigned short _port = 0;
    };
} // namespace

TEST_CASE("HttpClient: abort stops a request waiting on a silent server", "[platform][networking]")
{
    SilentServer      server;
    std::atomic<bool> abort{false};
    std::thread       trigger([&abort] {
        std::this_thread::sleep_for(300ms);
        abort = true;
    });

    const auto start  = std::chrono::steady_clock::now();
    const auto result = platform::networking::postJson(server.url(), "{}", 10s, &abort);
    const auto took   = std::chrono::steady_clock::now() - start;
    trigger.join();

    CHECK_FALSE(result.ok);
    CHECK(result.error == "aborted");
    CHECK(took < 2s);
}
