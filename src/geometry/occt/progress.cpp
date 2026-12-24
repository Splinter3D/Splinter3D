#include "progress.hpp"

#include <Message_ProgressScope.hxx>
#include <utility>

namespace geometry::occt
{
    // Forwards OCCT progress to onProgress, and cancelled to OCCT.
    class ProgressReporter::Indicator final : public Message_ProgressIndicator
    {
      public:
        Indicator(std::function<void(double)> onProgress, std::function<bool()> cancelled)
            : _onProgress(std::move(onProgress)), _cancelled(std::move(cancelled))
        { }

      protected:
        bool UserBreak() override
        {
            return _cancelled && _cancelled();
        }

        void Show(const Message_ProgressScope& /*scope*/, const bool /*force*/) override
        {
            if (_onProgress)
                _onProgress(GetPosition());
        }

      private:
        std::function<void(double)> _onProgress;
        std::function<bool()>       _cancelled;
    };

    ProgressReporter::ProgressReporter(std::function<void(double)> onProgress, std::function<bool()> cancelled)
        : _indicator(new Indicator(std::move(onProgress), std::move(cancelled)))
    { }

    ProgressReporter::~ProgressReporter() = default;

    ProgressRange ProgressReporter::start()
    {
        return _indicator->Start();
    }
} // namespace geometry::occt
