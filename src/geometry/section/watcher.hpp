#pragma once

#include "geometry/section/math.hpp"

#include <cstddef>
#include <cstdint>
#include <vector>

namespace geometry::section
{
    struct Mesh;

    /** @brief What a split is busy with, in order. */
    enum class Stage : std::uint8_t
    {
        Reading,   // the model
        Cutting,   // choosing where, and doing it
        Joining,   // the joints
        Finishing, // turning the parts and laying them out
    };

    struct Segment
    {
        Vec3 from;
        Vec3 to;
    };

    /**
     * @brief Who looks on while a model is split, to show it: told what is
     * done as soon as it is. Everything is where it is in the model.
     *
     * Called from any thread, from several at once. Changes nothing to the result.
     */
    class Watcher
    {
      public:
        Watcher()          = default;
        virtual ~Watcher() = default;

        Watcher(const Watcher&)            = delete;
        Watcher& operator=(const Watcher&) = delete;
        Watcher(Watcher&&)                 = delete;
        Watcher& operator=(Watcher&&)      = delete;

        virtual void entered(Stage stage) = 0;
        /** @brief A part was cut in two: the outline of the section. */
        virtual void cut(const std::vector<Segment>& outline) = 0;
        /** @brief Every joint, once they are made. */
        virtual void joined(const std::vector<Vec3>& at) = 0;
    };

    /** @brief The edges around the faces a cut made on one of its halves (see split()). */
    [[nodiscard]] std::vector<Segment> outlineOf(const Mesh& half, std::int32_t cut);
} // namespace geometry::section
