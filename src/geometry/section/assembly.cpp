#include "geometry/section/assembly.hpp"

#include "geometry/section/numbered.hpp"

#include <algorithm>
#include <functional>
#include <map>
#include <utility>

namespace geometry::section
{
    namespace
    {
        // Things put together two at a time.
        class Groups
        {
          public:
            explicit Groups(std::size_t count)
                : parent_(numbered<std::size_t>(count))
            {
            }

            [[nodiscard]] std::size_t of(std::size_t item)
            {
                while (parent_[item] != item)
                    item = parent_[item] = parent_[parent_[item]];
                return item;
            }

            // The group is named after its first item.
            void join(std::size_t a, std::size_t b)
            {
                const std::size_t first  = std::min(of(a), of(b));
                const std::size_t second = std::max(of(a), of(b));
                parent_[second]          = first;
            }

          private:
            std::vector<std::size_t> parent_;
        };

        // Puts the parts together, one cut after the other.
        class Assembler
        {
          public:
            Assembler(std::size_t parts, std::span<const Connection> connections)
                : connections_(connections)
                , made_(parts)
                , done_(parts)
            {
                for (std::size_t part = 0; part < parts; ++part)
                    made_[part].parts = {part};
            }

            // Undoes a cut, which those connections cross.
            void undo(std::size_t cut, const std::vector<std::size_t>& across)
            {
                Groups touching = done_;
                for (const auto c : across)
                    touching.join(connections_[c].below, connections_[c].above);

                // Pieces that touch across the cut make one: a table's legs are put on together.
                std::map<std::size_t, AssemblyStep> together;
                std::vector<char>                   seen(made_.size(), 0);
                const auto                          add = [&](AssemblyStep& step, std::size_t part, bool above) {
                    const std::size_t piece = done_.of(part);
                    if (std::exchange(seen[piece], 1) != 0)
                        return;
                    step.pieces.push_back(made_[piece]);
                    step.pieces.back().above = above;
                };
                for (const auto c : across)
                {
                    const Connection& connection = connections_[c];
                    AssemblyStep&     step       = together[touching.of(connection.below)];
                    step.cut                     = cut;
                    step.apart                   = connection.apart;
                    if (connection.joints > 0)
                        step.slide = connection.slide;
                    add(step, connection.below, false);
                }
                for (const auto c : across)
                {
                    AssemblyStep& step = together[touching.of(connections_[c].below)];
                    step.connections.push_back(c);
                    add(step, connections_[c].above, true);
                }
                for (auto& [group, step] : together)
                    finish(std::move(step));
            }

            [[nodiscard]] std::vector<AssemblyStep> take()
            {
                return std::move(steps_);
            }

          private:
            void finish(AssemblyStep step)
            {
                Groups held = done_;
                for (const auto c : step.connections)
                    if (connections_[c].joints > 0)
                        held.join(connections_[c].below, connections_[c].above);
                const auto all = step.parts();
                step.glue      = std::ranges::any_of(all, [&](std::size_t part) { return held.of(part) != held.of(all.front()); });

                for (const auto part : all)
                    done_.join(all.front(), part);
                made_[done_.of(all.front())] = {all, steps_.size(), false};
                steps_.push_back(std::move(step));
            }

            std::span<const Connection>      connections_;
            std::vector<AssemblyStep::Piece> made_; // what each part is in, by the first part of it
            Groups                           done_;
            std::vector<AssemblyStep>        steps_;
        };
    } // namespace

    std::vector<std::size_t> AssemblyStep::parts() const
    {
        std::vector<std::size_t> all;
        for (const auto& piece : pieces)
            all.insert(all.end(), piece.parts.begin(), piece.parts.end());
        std::ranges::sort(all);
        return all;
    }

    std::vector<AssemblyStep> assemblySteps(std::size_t parts, std::span<const Connection> connections)
    {
        std::map<std::size_t, std::vector<std::size_t>, std::greater<>> byCut; // the last cut first
        for (std::size_t i = 0; i < connections.size(); ++i)
            byCut[connections[i].cut].push_back(i);

        Assembler assembler(parts, connections);
        for (const auto& [cut, across] : byCut)
            assembler.undo(cut, across);
        return assembler.take();
    }
} // namespace geometry::section
