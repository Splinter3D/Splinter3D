#pragma once

#include "platform/utils/singleton.hpp"

#include <fstream>
#include <iostream>
#include <mutex>
#include <optional>
#include <ostream>
#include <sstream>
#include <string>
#include <string_view>
#include <thread>
#include <utility>

namespace platform::logger
{

    /**
     * @brief A simple logger class.
     *
     * This class is a Singleton, so there can only be one instance of it.
     * It provides two methods, `cout` and `cerr`, which are thread-safe
     * versions of `std::cout` and `std::cerr`.
     */
    class Logger : public platform::utils::Singleton<Logger>
    {
      public:
        /**
         * @brief Prints a message to standard output.
         * @param args The arguments to print.
         */
        template <typename... Args>
        void cout(Args&&... args)
        {
            _printHelper(std::cout, std::forward<Args>(args)...);
        }

        /**
         * @brief Prints a message to standard output.
         * @param args The arguments to print.
         */
        template <typename... Args>
        void clog([[maybe_unused]] Args&&... args)
        {
#if defined(SPLINTER3D_DEBUG)
            _printHelper(std::clog, std::forward<Args>(args)...);
#else
            if (_debug)
            {
                _printHelper(std::clog, std::forward<Args>(args)...);
            }
#endif
        }

        /**
         * @brief Prints a message to standard error.
         * @param args The arguments to print.
         */
        template <typename... Args>
        void cerr(Args&&... args)
        {
            _printHelper(std::cerr, std::forward<Args>(args)...);
        }

        void setOutFile(const std::string& filename)
        {
            _outFile = std::ofstream(filename);
        }

        void setOutFile()
        {
            _outFile.reset();
        }

        void setDebug(bool debug)
        {
            _debug = debug;
        }

        Logger(const Logger&)            = delete;
        Logger& operator=(const Logger&) = delete;
        Logger(Logger&&)                 = delete;
        Logger& operator=(Logger&&)      = delete;

      protected:
        constexpr explicit Logger() noexcept = default;
        ~Logger() noexcept                   = default;

      private:
        bool                         _debug = false;
        std::mutex                   _fileMtx;
        std::mutex                   _consoleMtx;
        std::optional<std::ofstream> _outFile;

        template <typename... Args>
        void _printHelper(std::ostream& os, Args&&... args)
        {
            std::ostringstream buffer;
            (buffer << ... << std::forward<Args>(args));
            const std::string msg = buffer.str();

            _maybeStartThreads(os, msg);
        }

        void _maybeStartThreads(std::ostream& os, const std::string& msg);
        void _printToFile(const std::string& msg);
        void _printToConsole(std::ostream& os, const std::string& msg);

        friend class platform::utils::Singleton<Logger>;
    };

/**
 * @brief Defines platform::logger::FNAME(args...), forwarding to the
 * Logger instance's method of the same name.
 */
#define __S3D_LOGGER_FUNCS_FACTORY(FNAME)                                                                                 \
    template <typename... Args>                                                                                           \
    static inline void FNAME(Args&&... args) noexcept(noexcept(Logger::getInstance().FNAME(std::forward<Args>(args)...))) \
    {                                                                                                                     \
        Logger::getInstance().FNAME(std::forward<Args>(args)...);                                                         \
    }

    __S3D_LOGGER_FUNCS_FACTORY(cout)
    __S3D_LOGGER_FUNCS_FACTORY(cerr)
    __S3D_LOGGER_FUNCS_FACTORY(clog)

#undef __S3D_LOGGER_FUNCS_FACTORY

    /**
     * @brief For a catch block that deliberately goes on after a failure: logs
     * "`context` failed: `what()`" on the error stream for the exception being
     * handled. Call it only inside a catch block. Never throws: if logging
     * fails too (e.g. out of memory), the message is lost.
     */
    void reportIgnored(std::string_view context) noexcept;

    namespace logger
    {

        static inline void setOutFile(const std::string& filename)
        {
            Logger::getInstance().setOutFile(filename);
        }

        static inline void setOutFile()
        {
            Logger::getInstance().setOutFile();
        }

        static inline void setDebug(bool debug)
        {
            Logger::getInstance().setDebug(debug);
        }

    } // namespace logger

} // namespace platform::logger
