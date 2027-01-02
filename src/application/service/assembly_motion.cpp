#include "assembly_motion.hpp"

#include <algorithm>
#include <array>
#include <cmath>
#include <iterator>
#include <numeric>
#include <utility>

namespace application::service
{
    namespace
    {
        // Seconds, at the usual pace.
        constexpr double kOpening = 0.4;
        constexpr double kFly     = 1.2; // a part, from where it lies
        constexpr double kGaps    = 0.5; // between the first and the last of those that leave together
        constexpr double kPlace   = 0.9; // a loose piece
        constexpr double kJoin    = 0.9; // two sides
        constexpr double kLock    = 0.45;
        constexpr double kBlend   = 0.3; // of a move: how long before it is over the next one starts, for parts never to stop on their way
        constexpr double kSettle  = 1.2;
        constexpr double kEnd     = 0.8;
        constexpr double kLongest = 90.0; // all of it: with more steps, each is faster

        // Starts and stops without a jolt: neither its speed nor how fast that changes jumps.
        double eased(double share)
        {
            const double s = std::clamp(share, 0.0, 1.0);
            return s * s * s * (s * (6.0 * s - 15.0) + 10.0);
        }

        // The same, leaving sooner and landing softly.
        double landed(double share)
        {
            const double s = std::clamp(share, 0.0, 1.0);
            return eased(s * (1.5 - 0.5 * s));
        }

        // The box around a box once placed.
        Box3 placed(const Box3& box, const Placement& where)
        {
            Box3 all;
            for (const double x : {box.min.x, box.max.x})
                for (const double y : {box.min.y, box.max.y})
                    for (const double z : {box.min.z, box.max.z})
                        all.add(where(Vec3{x, y, z}));
            return all;
        }

        Placement moved(Placement where, const Vec3& by)
        {
            where.move = where.move + by;
            return where;
        }

        // From one place to another, over what is between.
        Placement flown(const Placement& from, const Placement& to, double share)
        {
            constexpr double kArc = 0.12; // of the way
            const double     s    = landed(share);
            return moved(between(from, to, s), {0.0, 0.0, 4.0 * s * (1.0 - s) * kArc * length(to.move - from.move)});
        }

        std::string listed(const Assembly& assembly, const std::vector<std::size_t>& parts)
        {
            constexpr std::size_t kMost = 4;
            std::string           text;
            for (std::size_t i = 0; i < std::min(parts.size(), kMost); ++i)
                text += (i == 0 ? "" : ", ") + assembly.parts[parts[i]].number;
            if (parts.size() > kMost)
                text += " (+" + std::to_string(parts.size() - kMost) + ")";
            return text;
        }
    } // namespace

    StepNames namesOf(const Assembly& assembly, std::size_t step)
    {
        const auto& at = assembly.steps.at(step);
        return {listed(assembly, at.above), listed(assembly, at.below)};
    }

    AssemblyMotion::AssemblyMotion(Assembly assembly, std::vector<Placement> from, std::vector<Placement> looseFrom)
        : assembly_(std::move(assembly))
        , from_(std::move(from))
        , looseFrom_(std::move(looseFrom))
        , stepsOver_(assembly_.parts.size())
        , stepOf_(assembly_.loose.size(), 0)
    {
        for (std::size_t step = 0; step < assembly_.steps.size(); ++step)
        {
            for (const auto part : assembly_.steps[step].above)
                stepsOver_[part].push_back(step);
            for (const auto loose : assembly_.steps[step].loose)
                stepOf_[loose] = step;
        }
        inPlace_ = isInPlace();
        schedule();
        follow();
        measure();
    }

    bool AssemblyMotion::isInPlace() const
    {
        if (assembly_.parts.empty())
            return true;
        constexpr double kSlack = 0.5; // mm
        const auto       whole  = from_.front().after(inverse(assembly_.parts.front().assembled));
        for (std::size_t i = 1; i < assembly_.parts.size(); ++i)
        {
            const auto&     part = assembly_.parts[i];
            const Placement as   = whole.after(part.assembled);
            for (const Vec3& corner : {part.box.min, part.box.max})
                if (length(as(corner) - from_[i](corner)) > kSlack)
                    return false;
        }
        return true;
    }

    void AssemblyMotion::schedule()
    {
        leave_.assign(assembly_.parts.size(), -1.0);
        placed_.assign(assembly_.loose.size(), 0.0);
        double     now   = kOpening;
        const auto leave = [&](const std::vector<std::size_t>& parts) {
            std::vector<std::size_t> waiting;
            std::ranges::copy_if(parts, std::back_inserter(waiting), [&](std::size_t part) { return leave_[part] < 0.0; });
            if (waiting.empty())
                return;
            const double gap = waiting.size() > 1 && !inPlace_ ? kGaps / static_cast<double>(waiting.size() - 1) : 0.0;
            for (std::size_t i = 0; i < waiting.size(); ++i)
                leave_[waiting[i]] = now + gap * static_cast<double>(i);
            now = leave_[waiting.back()] + kFly * (1.0 - kBlend); // nearly there
        };
        std::vector<std::size_t> all(assembly_.parts.size());
        std::iota(all.begin(), all.end(), std::size_t{0});
        if (inPlace_)
            leave(all);
        for (const auto& step : assembly_.steps)
        {
            auto both = step.below;
            both.insert(both.end(), step.above.begin(), step.above.end());
            leave(both);
            Times times{.place = now};
            if (!step.loose.empty())
            {
                const double gap = step.loose.size() > 1 ? kGaps / static_cast<double>(step.loose.size() - 1) : 0.0;
                for (std::size_t i = 0; i < step.loose.size(); ++i)
                    placed_[step.loose[i]] = now + gap * static_cast<double>(i);
                now = placed_[step.loose.back()] + kPlace * (1.0 - 0.5 * kBlend);
            }
            times.join = now;
            now += kJoin;
            times.lock = now - 0.5 * kBlend * kLock; // all but closed
            if (length(step.slide) > 0.0)
                now = times.lock + kLock;
            times_.push_back(times);
            marks_.push_back(now);
        }
        leave(all); // those that touch no other
        now       = std::accumulate(leave_.begin(), leave_.end(), now, [](double last, double left) { return std::max(last, left + kFly); });
        settle_   = now;
        duration_ = now + (inPlace_ ? 0.0 : kSettle) + kEnd;
        pace_     = std::min(1.0, kLongest / duration_);
        duration_ *= pace_;
        std::ranges::transform(marks_, marks_.begin(), [this](double mark) { return mark * pace_; });
    }

    void AssemblyMotion::follow()
    {
        Box3 whole;
        Box3 lying;
        for (std::size_t i = 0; i < assembly_.parts.size(); ++i)
        {
            whole.add(placed(assembly_.parts[i].box, assembly_.parts[i].assembled));
            lying.add(placed(assembly_.parts[i].box, from_[i]));
        }
        if (assembly_.parts.empty())
            return;
        const double size = length(whole.size());
        gap_              = 10.0 + 0.12 * size;
        if (inPlace_)
        {
            end_ = from_.front().after(inverse(assembly_.parts.front().assembled));
            return;
        }
        const Vec3 to = lying.center();
        const Vec3 of = whole.center();
        end_.move     = {to.x - of.x, to.y - of.y, lying.min.z - whole.min.z};

        // Over the highest of what lies there, however far apart the parts are.
        Box3 open;
        for (std::size_t i = 0; i < assembly_.parts.size(); ++i)
            open.add(placed(assembly_.parts[i].box, targetAt(i, 0.0)));
        lift_ = std::max(0.0, lying.max.z + 0.06 * size - open.min.z);
    }

    void AssemblyMotion::measure()
    {
        for (std::size_t i = 0; i < assembly_.parts.size(); ++i)
        {
            const Box3& box = assembly_.parts[i].box;
            resting_.add(placed(box, from_[i]));
            resting_.add(placed(box, targetAt(i, duration_)));
            bounds_.add(placed(box, targetAt(i, 0.0)));
        }
        bounds_.add(resting_);
    }

    Vec3 AssemblyMotion::offsetAt(std::size_t part, double time) const
    {
        const double now = time / pace_;
        Vec3         all{};
        for (const auto step : stepsOver_[part])
        {
            const auto& at    = assembly_.steps[step];
            const auto& times = times_[step];
            all               = all + at.apart * (gap_ * (1.0 - eased((now - times.join) / kJoin))) - at.slide * (1.0 - eased((now - times.lock) / kLock));
        }
        return all;
    }

    Placement AssemblyMotion::targetAt(std::size_t part, double time) const
    {
        const double up = lift_ * (1.0 - eased((time / pace_ - settle_) / kSettle));
        return moved(end_.after(moved(assembly_.parts[part].assembled, offsetAt(part, time))), {0.0, 0.0, up});
    }

    Placement AssemblyMotion::partAt(std::size_t part, double time) const
    {
        return flown(from_[part], targetAt(part, time), (time / pace_ - leave_[part]) / kFly);
    }

    double AssemblyMotion::wayOf(std::size_t part, double time) const
    {
        return std::clamp((time / pace_ - leave_[part]) / kFly, 0.0, 1.0);
    }

    bool AssemblyMotion::isLying(std::size_t part, double time) const
    {
        return time / pace_ <= leave_[part];
    }

    std::optional<Placement> AssemblyMotion::looseAt(std::size_t loose, double time) const
    {
        constexpr double kOver = 0.7; // of the time it takes to be in front of its hole
        const auto&      piece = assembly_.loose[loose];
        const double     share = (time / pace_ - placed_[loose]) / kPlace;
        if (share <= 0.0)
            return piece.isMagnet ? std::nullopt : std::optional(looseFrom_[loose]);
        const double in    = eased((share - kOver * (1.0 - kBlend)) / (1.0 - kOver * (1.0 - kBlend)));
        const auto&  part  = assembly_.parts[piece.part];
        const auto   there = targetAt(piece.part, time).after(inverse(part.assembled)).after(moved(piece.assembled, piece.out * (0.5 * gap_ * (1.0 - in))));
        return piece.isMagnet ? there : flown(looseFrom_[loose], there, share / kOver);
    }

    const Assembly& AssemblyMotion::assembly() const noexcept
    {
        return assembly_;
    }

    double AssemblyMotion::duration() const noexcept
    {
        return duration_;
    }

    const std::vector<double>& AssemblyMotion::marks() const noexcept
    {
        return marks_;
    }

    const Box3& AssemblyMotion::bounds() const noexcept
    {
        return bounds_;
    }

    const Box3& AssemblyMotion::restingBounds() const noexcept
    {
        return resting_;
    }

    Placement modelPlacement(const Assembly::Part& part, const Placement& shown)
    {
        return shown.after(inverse(part.assembled));
    }
} // namespace application::service
