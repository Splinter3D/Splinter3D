#pragma once

#include "geometry/occt/shape.hpp"
#include "geometry/section/loads.hpp"
#include "geometry/section/mesh.hpp"
#include "geometry/section/monitor.hpp"
#include "geometry/section/placement.hpp"
#include "geometry/section/stress.hpp"

#include <vector>

namespace geometry::section
{
    /**
     * @brief How hard loads work a model, everywhere: 1 where the stress is
     * all that is allowed.
     *
     * Allowed is what holds one printed layer to the next, divided by the
     * safety asked for: parts can be printed any way up, so any stress may pull
     * layers apart.
     */
    class Strain
    {
      public:
        struct Options
        {
            double      safety = 3.0;                // how many times less than it breaks at is allowed
            Rotation    frame{};                     // what was applied to the model: the way cuts are aligned
            std::size_t cells = StressField::kCells; // how finely it is worked out
        };

        /**
         * @param mesh The model, with Options::frame already applied to it.
         * @param loads In the model's own axes, before that.
         * @throws Cancelled if the monitor says so.
         */
        Strain(const Mesh& mesh, const Loads& loads, const Material& material, const Options& options, const Monitor& monitor = {});

        /** @brief At a point of the model, in its own axes. */
        [[nodiscard]] double at(const Vec3& p) const
        {
            return field_.at(frame_ * p) / allowed_;
        }

        /** @brief The highest around a point of the model (see StressField::around()). */
        [[nodiscard]] double around(const Vec3& p) const
        {
            return field_.around(frame_ * p) / allowed_;
        }

        /** @brief The highest there is, away from where loads and holds are: how these are spread is not known. */
        [[nodiscard]] double worst() const noexcept
        {
            return field_.worst() / allowed_;
        }

        /**
         * @brief What a drawing should show in its strongest colour: 1, or the
         * worst there is if that is less, for the most strained places to stand
         * out all the same.
         */
        [[nodiscard]] double scale() const noexcept;

        /** @brief Where that is, in the model's own axes. */
        [[nodiscard]] Vec3 worstAt() const;

        /** @brief MPa. */
        [[nodiscard]] double allowed() const noexcept
        {
            return allowed_;
        }

        /** @brief The stresses, in the axes of the cuts. */
        [[nodiscard]] const StressField& field() const noexcept
        {
            return field_;
        }

      private:
        Rotation    frame_;
        double      allowed_;
        StressField field_;
    };

    /** @brief How strained a shape is, to draw it. */
    struct StrainDrawing
    {
        occt::Shape        shape;  // what to draw: triangles too large to show where the strain changes are cut
        std::vector<float> shades; // the strain at each of its nodes, over the scale asked for, up to 1; where it is high, the highest around
    };

    /**
     * @brief Works out how to draw the strain in a shape. Empty if it is not
     * a mesh.
     *
     * @param placement Where the shape is, in the model's axes.
     */
    [[nodiscard]] StrainDrawing drawStrain(const Strain& strain, const occt::Shape& shape, const Placement& placement, double scale,
                                           const Monitor& monitor = {});
} // namespace geometry::section
