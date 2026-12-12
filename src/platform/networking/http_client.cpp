#include "http_client.hpp"

#include <algorithm>
#include <array>
// <curl/curl.h> includes <winsock2.h>, hence <windows.h>: keep its min/max macros out of std::min.
#if defined(_WIN32)
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#endif
#include <curl/curl.h>
#include <filesystem>
#include <memory>
#include <mutex>

namespace platform::networking
{
    namespace
    {
        bool initialized()
        {
            static std::once_flag once;
            static bool           ok = false;
            std::call_once(once, [] { ok = curl_global_init(CURL_GLOBAL_DEFAULT) == CURLE_OK; });
            return ok;
        }

        // Called by curl during the transfer (at least once a second): non-zero
        // stops it. data points at the const std::atomic<bool>* to watch.
        int abortCheck(const void* data, curl_off_t /*dltotal*/, curl_off_t /*dlnow*/, curl_off_t /*ultotal*/, curl_off_t /*ulnow*/)
        {
            return (*static_cast<const std::atomic<bool>* const*>(data))->load() ? 1 : 0;
        }

        // The response body is not used: drop it.
        std::size_t discard(char* /*data*/, std::size_t size, std::size_t count, void* /*user*/)
        {
            return size * count;
        }

#if defined(__linux__)
        // vcpkg's OpenSSL looks in /etc/ssl (cert.pem, certs/), which is not where
        // every distribution keeps its CA bundle (Fedora/RHEL use /etc/pki): use the one found.
        const char* systemCaBundle()
        {
            static constexpr std::array kBundles{
                "/etc/ssl/certs/ca-certificates.crt",                // Debian, Ubuntu, Arch, Gentoo
                "/etc/pki/tls/certs/ca-bundle.crt",                  // Fedora, RHEL
                "/etc/ssl/ca-bundle.pem",                            // openSUSE
                "/etc/pki/ca-trust/extracted/pem/tls-ca-bundle.pem", // RHEL 7+
                "/etc/ssl/cert.pem",                                 // Alpine
            };
            for (const char* bundle : kBundles)
            {
                std::error_code ec;
                if (std::filesystem::is_regular_file(bundle, ec))
                    return bundle;
            }
            return nullptr;
        }
#endif
    } // namespace

    HttpResult postJson(const std::string&        url,
                        const std::string&        body,
                        std::chrono::milliseconds timeout,
                        const std::atomic<bool>*  abort) noexcept
    {
        HttpResult result;
        try
        {
            if (!initialized())
            {
                result.error = "curl initialisation failed";
                return result;
            }
            const std::unique_ptr<CURL, decltype(&curl_easy_cleanup)> curl(curl_easy_init(), &curl_easy_cleanup);
            if (!curl)
            {
                result.error = "curl_easy_init failed";
                return result;
            }
            const std::unique_ptr<curl_slist, decltype(&curl_slist_free_all)> headers(
                curl_slist_append(curl_slist_append(nullptr, "Content-Type: application/json"), "Expect:"),
                &curl_slist_free_all);

            const long timeoutMs = static_cast<long>(std::max<std::chrono::milliseconds::rep>(timeout.count(), 1));
            CURL*      handle    = curl.get();
            curl_easy_setopt(handle, CURLOPT_URL, url.c_str());
            curl_easy_setopt(handle, CURLOPT_PROTOCOLS_STR, "http,https");
            curl_easy_setopt(handle, CURLOPT_POST, 1L);
            curl_easy_setopt(handle, CURLOPT_POSTFIELDS, body.data());
            curl_easy_setopt(handle, CURLOPT_POSTFIELDSIZE_LARGE, static_cast<curl_off_t>(body.size()));
            curl_easy_setopt(handle, CURLOPT_HTTPHEADER, headers.get());
            curl_easy_setopt(handle, CURLOPT_USERAGENT, "Splinter3D");
            curl_easy_setopt(handle, CURLOPT_TIMEOUT_MS, timeoutMs);
            curl_easy_setopt(handle, CURLOPT_CONNECTTIMEOUT_MS, (std::min) (timeoutMs, 5000L));
            curl_easy_setopt(handle, CURLOPT_NOSIGNAL, 1L);
            curl_easy_setopt(handle, CURLOPT_FOLLOWLOCATION, 0L);
            curl_easy_setopt(handle, CURLOPT_SSL_VERIFYPEER, 1L);
            curl_easy_setopt(handle, CURLOPT_SSL_VERIFYHOST, 2L);
            curl_easy_setopt(handle, CURLOPT_WRITEFUNCTION, &discard);
#if defined(_WIN32)
            // Schannel fails the handshake when it cannot reach the revocation server (common
            // behind corporate proxies); still check revocation when it can.
            curl_easy_setopt(handle, CURLOPT_SSL_OPTIONS, static_cast<long>(CURLSSLOPT_REVOKE_BEST_EFFORT));
#endif
            // curl wants a void*: it gets the address of this pointer, which
            // outlives the transfer, rather than abort with its const cast away.
            const std::atomic<bool>* watched = abort;
            if (abort != nullptr)
            {
                curl_easy_setopt(handle, CURLOPT_XFERINFOFUNCTION, &abortCheck);
                curl_easy_setopt(handle, CURLOPT_XFERINFODATA, static_cast<void*>(&watched));
                curl_easy_setopt(handle, CURLOPT_NOPROGRESS, 0L);
            }
#if defined(__linux__)
            if (const char* bundle = systemCaBundle())
                curl_easy_setopt(handle, CURLOPT_CAINFO, bundle);
            curl_easy_setopt(handle, CURLOPT_CAPATH, "/etc/ssl/certs");
#endif

            const CURLcode code = curl_easy_perform(handle);
            if (code != CURLE_OK)
            {
                result.error = code == CURLE_ABORTED_BY_CALLBACK ? "aborted" : curl_easy_strerror(code);
                return result;
            }
            curl_easy_getinfo(handle, CURLINFO_RESPONSE_CODE, &result.status);
            result.ok = result.status >= 200 && result.status < 300;
            if (!result.ok)
                result.error = "HTTP " + std::to_string(result.status);
        }
        catch (...)
        {
            // Out of memory: no room for a message either (see HttpResult::error).
            result.ok = false;
            result.error.clear();
        }
        return result;
    }
} // namespace platform::networking
