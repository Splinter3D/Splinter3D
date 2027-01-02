#include "assembly_show.hpp"

#include <algorithm>
#include <iterator>
#include <utility>

namespace application::service
{
    namespace
    {
        constexpr double kMoment = 1e-3; // seconds: closer than that is the same moment
    }

    AssemblyShow::AssemblyShow(std::vector<AssemblyMotion> motions)
        : motions_(std::move(motions))
    {
        for (std::size_t model = 0; model < motions_.size(); ++model)
        {
            const auto& marks = motions_[model].marks();
            for (std::size_t i = 0; i < marks.size(); ++i)
                steps_.push_back({model, i, duration_ + marks[i]});
            starts_.push_back(duration_);
            duration_ += motions_[model].duration();
        }
    }

    const std::vector<AssemblyMotion>& AssemblyShow::motions() const noexcept
    {
        return motions_;
    }

    const std::vector<AssemblyShow::Step>& AssemblyShow::steps() const noexcept
    {
        return steps_;
    }

    double AssemblyShow::duration() const noexcept
    {
        return duration_;
    }

    double AssemblyShow::time() const noexcept
    {
        return time_;
    }

    double AssemblyShow::shown() const noexcept
    {
        if (!isStepped_ || isOver())
            return time_;
        const auto next = std::ranges::upper_bound(steps_, time_ + kMoment, {}, &Step::over);
        return next == steps_.begin() ? 0.0 : std::prev(next)->over;
    }

    double AssemblyShow::timeOf(std::size_t model) const
    {
        return std::clamp(shown() - starts_.at(model), 0.0, motions_.at(model).duration());
    }

    std::size_t AssemblyShow::step() const noexcept
    {
        const auto at = std::ranges::lower_bound(steps_, time_ - kMoment, {}, &Step::over);
        return at == steps_.end() ? std::max<std::size_t>(steps_.size(), 1) - 1 : static_cast<std::size_t>(std::distance(steps_.begin(), at));
    }

    bool AssemblyShow::isOver() const noexcept
    {
        return time_ >= duration_ - kMoment;
    }

    bool AssemblyShow::isPlaying() const noexcept
    {
        return isPlaying_;
    }

    double AssemblyShow::speed() const noexcept
    {
        return speed_;
    }

    bool AssemblyShow::isLooping() const noexcept
    {
        return isLooping_;
    }

    void AssemblyShow::play()
    {
        if (isOver())
            time_ = 0.0;
        isPlaying_ = true;
        waited_    = 0.0;
    }

    void AssemblyShow::pause() noexcept
    {
        isPlaying_ = false;
    }

    void AssemblyShow::seek(double moment) noexcept
    {
        time_   = std::clamp(moment, 0.0, duration_);
        waited_ = 0.0;
    }

    void AssemblyShow::toNext() noexcept
    {
        const auto next = std::ranges::upper_bound(steps_, time_ + kMoment, {}, &Step::over);
        // The last one: to where the model is whole, and down.
        seek(next == steps_.end() || std::next(next) == steps_.end() ? duration_ : next->over);
        pause();
    }

    void AssemblyShow::toPrevious() noexcept
    {
        const auto at = std::ranges::lower_bound(steps_, time_ - kMoment, {}, &Step::over);
        // From after the last one, the one before it: both show the whole model.
        const auto before = at == steps_.end() && at != steps_.begin() ? std::prev(at) : at;
        seek(before == steps_.begin() ? 0.0 : std::prev(before)->over);
        pause();
    }

    void AssemblyShow::setSpeed(double times) noexcept
    {
        speed_ = times;
    }

    void AssemblyShow::setLooping(bool on) noexcept
    {
        isLooping_ = on;
    }

    void AssemblyShow::setStepped(bool on) noexcept
    {
        isStepped_ = on;
    }

    bool AssemblyShow::advance(double seconds) noexcept
    {
        constexpr double kWait = 1.5; // before it starts again
        if (!isPlaying_)
            return false;
        if (!isOver())
            time_ = std::min(duration_, time_ + seconds * speed_);
        else if (!isLooping_)
            isPlaying_ = false;
        else if (waited_ + seconds >= kWait)
            seek(0.0);
        else
            waited_ += seconds;
        return isPlaying_;
    }
} // namespace application::service
