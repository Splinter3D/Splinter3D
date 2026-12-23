#include "logger.hpp"

#include <exception>

namespace platform::logger
{

    void reportIgnored(std::string_view context) noexcept
    {
        try
        {
            const std::exception_ptr current = std::current_exception();
            if (!current)
                return;
            try
            {
                std::rethrow_exception(current);
            }
            catch (const std::exception& error)
            {
                cerr(context, " failed: ", error.what());
            }
            catch (...)
            {
                cerr(context, " failed: unknown exception");
            }
        }
        catch (...) // NOLINT(bugprone-empty-catch): logging failed as well; nothing left to report to
        {
        }
    }

    void Logger::_maybeStartThreads(std::ostream& os, const std::string& msg)
    {
        if (!_outFile.has_value())
        {
            _printToConsole(os, msg);
            return;
        }
        std::thread t1(&Logger::_printToFile, this, std::cref(msg));
        std::thread t2(&Logger::_printToConsole, this, std::ref(os), std::cref(msg));

        t1.join();
        t2.join();
    }

    void Logger::_printToFile(const std::string& msg)
    {
        if (_outFile.has_value())
        {
            const std::scoped_lock lock(_fileMtx);
            _outFile.value() << msg << '\n'
                             << std::flush; // flushed: a crash must not lose it
        }
    }

    void Logger::_printToConsole(std::ostream& os, const std::string& msg)
    {
        const std::scoped_lock lock(_consoleMtx);
        os << msg << '\n'
           << std::flush;
    }

} // namespace platform::logger
