#pragma once

#include <atomic>
#include <chrono>
#include <string>

namespace platform::networking
{
    /** @brief How a request went. */
    struct HttpResult
    {
        bool        ok     = false; // a 2xx response
        long        status = 0;     // HTTP status, 0 when no response came
        std::string error;          // why it failed (transport error or "HTTP <status>"); empty when ok, or out of memory
    };

    /**
     * @brief POSTs body as application/json to url (http or https only) and
     * waits at most timeout for the whole exchange. Blocking: call it off the
     * UI thread. Redirects are not followed; TLS certificates are verified
     * against the system's trust store. When abort is given and turns true,
     * the transfer stops within about a second (error "aborted"). Never throws.
     */
    [[nodiscard]] HttpResult postJson(const std::string&        url,
                                      const std::string&        body,
                                      std::chrono::milliseconds timeout,
                                      const std::atomic<bool>*  abort = nullptr) noexcept;
} // namespace platform::networking
