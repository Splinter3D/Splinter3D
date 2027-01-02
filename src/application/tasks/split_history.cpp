#include "split_history.hpp"

#include "application/service/part_colours.hpp"
#include "geometry/section/assembly.hpp"
#include "geometry/section/joint.hpp"
#include "geometry/section/mesh.hpp"

#include <algorithm>
#include <cstddef>
#include <functional>
#include <optional>
#include <set>
#include <string>
#include <utility>

namespace application::tasks
{
    void SplitHistory::add(const SectionReport& report)
    {
        if (report.assembly)
            splits_.push_back({report.source, report.models, report.dowels, report.assembly});
    }

    void SplitHistory::adopt(const SplitHistory& other)
    {
        splits_.insert(splits_.end(), other.splits_.begin(), other.splits_.end());
    }

    std::vector<char> SplitHistory::areThere(const std::vector<service::ModelId>& models) const
    {
        std::set<service::ModelId> there(models.begin(), models.end());
        std::vector<char>          are(splits_.size(), 0);
        for (std::size_t i = splits_.size(); i > 0; --i) // a part is cut after the model it is a part of
        {
            const Split& split = splits_[i - 1];
            if (std::ranges::any_of(split.parts, [&](service::ModelId part) { return there.contains(part); }))
            {
                are[i - 1] = 1;
                there.insert(split.source);
            }
        }
        return are;
    }

    AssemblyPlans SplitHistory::plans(const std::vector<service::ModelId>& models) const
    {
        std::vector<char>                      left = areThere(models);
        AssemblyPlans                          plans;
        const std::function<void(std::size_t)> follow = [&](std::size_t i) {
            left[i] = 0;
            for (const auto part : splits_[i].parts)
                for (std::size_t other = i + 1; other < splits_.size(); ++other)
                    if (left[other] != 0 && splits_[other].source == part)
                        follow(other);
            plans.push_back(splits_[i].plan);
        };
        for (std::size_t i = 0; i < splits_.size(); ++i)
            if (left[i] != 0)
                follow(i);
        return plans;
    }

    // Lists the parts of a split and of its parts, and the steps that undo it, last cut first.
    class SplitHistory::Assembler
    {
      public:
        Assembler(const std::vector<Split>& splits, std::vector<char> left, const std::vector<service::ModelId>& models)
            : splits_(&splits)
            , left_(std::move(left))
            , there_(models.begin(), models.end())
        { }

        std::vector<service::Assembly> run()
        {
            std::vector<service::Assembly> all;
            for (std::size_t i = 0; i < splits_->size(); ++i)
                if (left_[i] != 0)
                {
                    service::Assembly made;
                    made.name    = (*splits_)[i].plan->name;
                    made.whole   = (*splits_)[i].plan->model;
                    made.wholeAt = (*splits_)[i].plan->source;
                    touching_.clear();
                    add(made, i);
                    if (made.parts.empty())
                        continue;
                    const auto colours = service::coloursOf(touching_);
                    for (std::size_t part = 0; part < colours.size(); ++part)
                        made.parts[part].colour = colours[part];
                    all.push_back(std::move(made));
                }
            return all;
        }

      private:
        using Parts = std::vector<std::size_t>; // of the assembly

        // The split of a part, if it was cut again and still fits in the model.
        [[nodiscard]] std::optional<std::size_t> splitOf(service::ModelId part, std::size_t after) const
        {
            for (std::size_t i = after + 1; i < splits_->size(); ++i)
                if (left_[i] != 0 && (*splits_)[i].source == part)
                    return (*splits_)[i].plan->isScaled ? std::nullopt : std::optional(i);
            return std::nullopt;
        }

        // A split whose parts are being listed.
        struct Open
        {
            std::size_t        which = 0;
            service::Placement frame; // brings what was where the split model was to where it is in the whole
            std::string        prefix;
            std::vector<Parts> of;       // what each part of the plan is now
            std::size_t        next = 0; // the part to look at
        };

        Open open(std::size_t which, const service::Placement& frame, const std::string& prefix)
        {
            left_[which] = 0;
            return {which, frame, prefix, std::vector<Parts>((*splits_)[which].plan->parts.size()), 0};
        }

        // Down into the parts that were cut again, and back up: their steps come first.
        void add(service::Assembly& made, std::size_t first)
        {
            std::vector<Open> opened{open(first, {}, "")};
            while (!opened.empty())
            {
                Open&        now   = opened.back();
                const Split& split = (*splits_)[now.which];
                if (now.next < std::min(now.of.size(), split.parts.size()))
                {
                    const std::size_t        i      = now.next++;
                    const auto&              part   = split.plan->parts[i];
                    const service::Placement where  = now.frame.after(part.assembled);
                    const std::string        number = now.prefix + part.number;
                    if (const auto again = splitOf(split.parts[i], now.which))
                        opened.push_back(open(*again, where.after(inverse((*splits_)[*again].plan->source)), number + "-"));
                    else if (there_.contains(split.parts[i]))
                    {
                        now.of[i] = {made.parts.size()};
                        touching_.emplace_back();
                        made.parts.push_back({split.parts[i], number, where, part.box});
                    }
                    else
                        made.isWhole = false;
                    continue;
                }
                addSteps(made, split, now.frame, now.of);
                Parts all;
                for (const Parts& parts : now.of)
                    all.insert(all.end(), parts.begin(), parts.end());
                opened.pop_back();
                if (!opened.empty())
                    opened.back().of[opened.back().next - 1] = std::move(all);
            }
        }

        static void addBonds(service::Assembly& made, const service::AssemblyPlan& plan, const service::Placement& frame, const std::vector<Parts>& of)
        {
            for (const auto& connection : plan.connections)
                if (!of[connection.below].empty() && !of[connection.above].empty())
                    made.bonds.push_back({of[connection.below], of[connection.above], frame.after(connection.plane), connection.seams});
        }

        void addSteps(service::Assembly& made, const Split& split, const service::Placement& frame, const std::vector<Parts>& of)
        {
            const auto& plan = *split.plan;
            addBonds(made, plan, frame, of);
            for (const auto& connection : plan.connections)
                for (const auto below : of[connection.below])
                    for (const auto above : of[connection.above])
                    {
                        touching_[below].push_back(above);
                        touching_[above].push_back(below);
                    }
            const auto                              steps = geometry::section::assemblySteps(plan.parts.size(), plan.connections);
            const auto                              first = made.steps.size();
            std::vector<std::optional<std::size_t>> kept; // for each step of the plan, which it is
            for (const auto& step : steps)
            {
                service::Assembly::Step joined{.below = {}, .above = {}, .apart = frame.rotation * step.apart, .slide = frame.rotation * step.slide, .loose = {}, .glue = step.glue};
                for (const auto& piece : step.pieces)
                    for (const auto part : piece.parts)
                    {
                        auto& side = piece.above ? joined.above : joined.below;
                        side.insert(side.end(), of[part].begin(), of[part].end());
                    }
                const bool isStep = !joined.below.empty() && !joined.above.empty(); // else what it joined is gone
                kept.push_back(isStep ? std::optional(made.steps.size()) : std::nullopt);
                if (isStep)
                    made.steps.push_back(std::move(joined));
            }
            if (made.steps.size() > first)
                addLoose(made, split, frame, of, steps, kept);
        }

        void addLoose(service::Assembly& made, const Split& split, const service::Placement& frame, const std::vector<Parts>& of, const std::vector<geometry::section::AssemblyStep>& steps,
                      const std::vector<std::optional<std::size_t>>& kept) const
        {
            using geometry::section::LoosePiece;
            const auto& plan = *split.plan;
            for (const auto id : split.dowels)
                if (there_.contains(id))
                    made.looseModels.push_back(id);
            for (std::size_t i = 0; i < plan.loose.size(); ++i)
            {
                const auto& item = plan.loose[i];
                const auto  at   = std::ranges::find_if(steps, [&](const auto& step) { return step.cut == item.cut && std::ranges::any_of(step.pieces, [&](const auto& piece) { return std::ranges::contains(piece.parts, item.below); }); });
                const auto  step = at != steps.end() ? kept[static_cast<std::size_t>(at - steps.begin())] : std::nullopt;
                if (!step || of[item.below].empty() || of[item.above].empty())
                    continue;
                const auto           where = frame.after(item.assembled);
                const service::Vec3& apart = made.steps[*step].apart;
                const auto           shape = geometry::section::toShape(geometry::section::meshOf(item.piece));
                const auto           place = [&](service::Assembly::Loose piece) {
                    made.steps[*step].loose.push_back(made.loose.size());
                    made.loose.push_back(std::move(piece));
                };
                if (item.piece.kind == LoosePiece::Kind::Magnet)
                {
                    const service::Vec3 half = where.rotation * service::Vec3{0.0, 0.0, item.piece.length / 2.0};
                    const service::Vec3 up   = dot(half, apart) < 0.0 ? -half : half;
                    place({.shape = shape, .isMagnet = true, .part = of[item.below].front(), .assembled = {where.rotation, where.move - up}, .out = apart, .model = 0, .inModel = {}});
                    place({.shape = shape, .isMagnet = true, .part = of[item.above].front(), .assembled = {where.rotation, where.move + up}, .out = -apart, .model = 0, .inModel = {}});
                }
                else if (i < plan.dowels.size() && plan.dowels[i].model < split.dowels.size() && there_.contains(split.dowels[plan.dowels[i].model]))
                    place({.shape = shape, .isMagnet = false, .part = of[item.below].front(), .assembled = where, .out = apart, .model = split.dowels[plan.dowels[i].model], .inModel = plan.dowels[i].inModel});
            }
        }

        const std::vector<Split>*  splits_;
        std::vector<char>          left_;
        std::set<service::ModelId> there_;
        std::vector<Parts>         touching_; // for each part of the assembly under way
    };

    std::vector<service::Assembly> SplitHistory::assemblies(const std::vector<service::ModelId>& models) const
    {
        return Assembler(splits_, areThere(models), models).run();
    }

    void SplitHistory::prune(const std::vector<service::ModelId>& models)
    {
        const auto         are = areThere(models);
        std::vector<Split> kept;
        for (std::size_t i = 0; i < splits_.size(); ++i)
            if (are[i] != 0)
                kept.push_back(std::move(splits_[i]));
        splits_ = std::move(kept);
    }
} // namespace application::tasks
